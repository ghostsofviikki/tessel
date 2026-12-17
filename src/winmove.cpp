#include "winmove.h"
#include "app.h"
#include "dragsnap.h"
#include "snap.h"

namespace {

HWND s_win;      // window being moved. Main thread only: the mouse hook runs there.
UINT s_startVk;  // the button that started the drag; only its release ends the move
POINT s_grab{};  // offset from the window's top-left corner to the press point
bool s_moved;    // the pointer moved during this drag (a press and release without movement is a click)
bool s_eatUp;    // cancel swallowed the press; the release must not reach the app either

// Latest-wins mover (mirrors the gapdrag overlay thread): the mouse hook only stores the
// pointer and signals; the worker thread applies just the most recent position, and it applies
// it synchronously, so the target has really moved before the worker looks at the next point.
// A slow target can therefore never build up a queue of pending positions: the window is
// always at the newest point the target could take. All unwinding stays on the hook thread;
// the worker never touches the drag-snap state.
HANDLE s_moveEv = nullptr;     // auto-reset event: signalled for every stored move and drop
HANDLE s_worker = nullptr;     // the mover thread, created on the first move; null = apply inline
volatile LONG64 s_lastPt = 0;  // packed cursor point: x in the low dword, y in the high
volatile LONG s_seq = 0;       // bumped for every stored move ...
volatile LONG s_done = 0;      // ... and mirrored by the worker once that move is applied

// The end of a drag: the final position, and the snap the drop decided. The hook queues it
// and the worker lands the position first and then posts the snap placement - in that order,
// so a move still in flight can never land after the snap and push the window back out of its
// zone (which left a snapped window floating at the drop point).
struct Drop {
    SLIST_ENTRY link;   // first member: the slist entry is the drop
    HWND w;
    int x, y;           // final top-left corner, grab offset already applied
    size_t mon;
    int combo;
    bool snap;
    bool moved;         // the pointer moved: a maximized window must be restored at (x, y)
};
SLIST_HEADER s_drops;
volatile LONG s_dropsPending = 0;  // queued or being processed; Drain waits for it to reach 0

// Sandbox-test seams: tests inject virtual key states instead of reading the hardware (see
// WinMoveTestKeys in winmove.h). -1 means "read the real key state"; the app never injects.
int s_altT = -1, s_lT = -1, s_rT = -1, s_mT = -1;
HWND s_testTarget = nullptr;                       // sandbox override for the window under the point
const std::vector<std::wstring>* s_testExcluded;   // sandbox override for the excluded list

bool Down(int injected, UINT vk) {
    return injected >= 0 ? injected != 0 : (GetAsyncKeyState(vk) & 0x8000) != 0;
}
int Injected(UINT vk) {
    if (vk == VK_LBUTTON) return s_lT;
    if (vk == VK_RBUTTON) return s_rT;
    if (vk == VK_MBUTTON) return s_mT;
    return -1;
}

// A window Tes may move: a normal top-level window that is not Tes itself. IsSnappable already
// rules out the desktop and taskbar, cloaked, minimized, tool and fixed-size windows, fullscreen
// apps, excluded apps and windows at another elevation level. Maximized windows are movable:
// the first movement restores them (see RestoreZoomed), exactly like dragging a maximized
// window's title bar does.
bool Movable(HWND w) {
    if (!g_cfg.altDragMove || !w) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    // The self-exclusion applies to real lookups only: sandbox tests inject a window created in
    // this very process (WinMoveTestTarget), which must stay movable for the test.
    if (!s_testTarget && pid == GetCurrentProcessId()) return false;
    return IsSnappable(w, s_testExcluded ? *s_testExcluded : g_cfg.excluded);
}

void Stop() {
    s_win = nullptr;
    s_moved = false;
}

// The drop never happens (the window died or Esc was pressed): the zone display clears where
// the window is and nothing snaps.
void UnwindCancelled(HWND w) {
    Stop();
    DragSnapCancel();
    size_t mon = 0;
    int combo = -1;
    DragSnapEndSplit(w, POINT{}, mon, combo);  // cancelled: never snaps, only ends the drag state
}

// A maximized window is pinned to its monitor: Windows ignores moves of it, so a drag that
// starts on one has to restore it to its normal size first - the same thing that happens when
// a maximized window's title bar is dragged, and what lets a maximized window travel to
// another monitor. It is restored with its top-left corner at (x, y) - the pointer minus the
// grab offset - so the window appears under the pointer at the size it keeps for the rest of
// the drag. The grab offset was taken proportionally at the press (see Arm): the pointer keeps
// its relative place on the smaller restored window instead of jumping to a corner.
// SW_SHOWNOACTIVATE restores without activating: an Alt+drag never takes the focus (SW_RESTORE
// would). The SetWindowPos the callers do next pins the restored window's exact position (the
// invisible DWM borders can differ between the maximized and the restored state, so the rect
// the restore alone lands on is not guaranteed to be pixel-exact).
void RestoreZoomed(HWND w, int x, int y) {
    WINDOWPLACEMENT wp{ sizeof(wp) };
    if (!GetWindowPlacement(w, &wp)) return;
    LONG nw = wp.rcNormalPosition.right - wp.rcNormalPosition.left;
    LONG nh = wp.rcNormalPosition.bottom - wp.rcNormalPosition.top;
    if (nw <= 0 || nh <= 0) return;
    wp.showCmd = SW_SHOWNOACTIVATE;
    wp.rcNormalPosition.left = x;
    wp.rcNormalPosition.top = y;
    wp.rcNormalPosition.right = x + nw;
    wp.rcNormalPosition.bottom = y + nh;
    SetWindowPlacement(w, &wp);
}

void Apply(POINT pt) {
    if (!s_win) return;
    // ASYNC so a busy app never holds up the mouse hook; NOACTIVATE so a background window can
    // be moved without taking focus. The caller has verified the window is alive. (Only the
    // no-worker fallback gets here: the mover thread applies its moves synchronously.)
    if (IsZoomed(s_win)) RestoreZoomed(s_win, pt.x - s_grab.x, pt.y - s_grab.y);  // first move of a maximized window
    SetWindowPos(s_win, nullptr, pt.x - s_grab.x, pt.y - s_grab.y, 0, 0,
        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
}

// Same, but for a window already detached from the move state (the no-worker fallback).
void ApplyTo(HWND w, POINT pt) {
    SetWindowPos(w, nullptr, pt.x - s_grab.x, pt.y - s_grab.y, 0, 0,
        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
}

LONG64 Pack(POINT pt) { return ((LONG64)pt.y << 32) | (LONG64)(DWORD)pt.x; }
POINT Unpack(LONG64 v) { POINT pt; pt.x = (LONG)(DWORD)v; pt.y = (LONG)(v >> 32); return pt; }

// Worker-side placement. Death is noticed by the hook thread (which owns the unwind), never
// here: a move stored for a window that has since died simply finds s_win gone or the HWND dead.
//
// Synchronous on purpose: the worker waits until the target has moved the window before it
// looks at the next point. That is what makes the drag track the pointer with no delay at all -
// the target's queue never holds more than the move being applied, and the window is always at
// the newest position the target could take. (An async post, or a fixed pace, queues one
// request per point behind whatever else the app is doing, so a busy app trails the cursor by
// the backlog and then jumps to catch up.) The hook never waits on this: the worker is a
// thread of its own, so a slow target stalls nothing but the next position.
void ApplyPt(POINT pt) {
    HWND w = s_win;
    if (!w || !IsWindow(w)) return;
    // Still maximized: the drag started on a maximized window and this is the first movement
    // that reached the window. Restore it under the pointer, then move it as usual.
    if (IsZoomed(w)) RestoreZoomed(w, pt.x - s_grab.x, pt.y - s_grab.y);
    SetWindowPos(w, nullptr, pt.x - s_grab.x, pt.y - s_grab.y, 0, 0,
        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

DWORD WINAPI WorkerThread(LPVOID) {
    LONG lastDone = 0;
    for (;;) {
        WaitForSingleObject(s_moveEv, INFINITE);
        // Sequence read first: a move stored while this one applies leaves done < seq, and the
        // loop runs again with the newer point (the event is still signalled), so the newest
        // position always lands last.
        LONG seq = InterlockedCompareExchange(&s_seq, 0, 0);
        if (seq != lastDone) {  // a wake with nothing new since the last apply changes nothing
            ApplyPt(Unpack(s_lastPt));
            lastDone = seq;
            InterlockedExchange(&s_done, seq);
        }
        // Drops come after the moves: the final position of the drag is on the window before
        // the snap placement is posted (see Drop).
        for (;;) {
            auto* e = InterlockedPopEntrySList(&s_drops);
            if (!e) break;
            Drop* d = reinterpret_cast<Drop*>(e);
            Drop drop = *d;
            delete d;
            if (IsWindow(drop.w)) {
                // Still maximized at the drop: either the drag never moved (a press and release
                // on a maximized window: a click - the window stays maximized where it is,
                // SetWindowPos would only shift the maximized frame off its monitor) or the
                // release came right behind the first movement, before this thread got to
                // apply it: then the window is restored here, at the drop position.
                // A snap placement (posted below) restores the window itself.
                if (IsZoomed(drop.w) && drop.moved) RestoreZoomed(drop.w, drop.x, drop.y);
                if (!IsZoomed(drop.w))
                    SetWindowPos(drop.w, nullptr, drop.x, drop.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
            if (drop.snap) DragSnapPostPlace(drop.w, drop.mon, drop.combo);
            InterlockedDecrement(&s_dropsPending);
        }
    }
}

// Hook thread: wait until the worker has applied everything it was handed (stored moves and
// queued drops), so the move state can be dropped without a late placement landing after it.
// Bounded: a wedged worker must never freeze the mouse hook.
void Drain() {
    if (!s_worker) return;
    const ULONGLONG t0 = GetTickCount64();
    while (InterlockedCompareExchange(&s_done, 0, 0) != InterlockedCompareExchange(&s_seq, 0, 0) ||
           InterlockedCompareExchange(&s_dropsPending, 0, 0) != 0) {
        if (GetTickCount64() - t0 > 100) break;
        Sleep(0);
    }
}

void EnsureWorker() {
    if (s_worker) return;
    s_moveEv = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!s_moveEv) return;  // no event: the inline-apply path stays in charge
    InitializeSListHead(&s_drops);
    s_worker = CreateThread(nullptr, 0, WorkerThread, nullptr, 0, nullptr);
    if (!s_worker) { CloseHandle(s_moveEv); s_moveEv = nullptr; }
}

// Is a button held down, other than the one just pressed (it is down by definition)?
// Another button already held means a native move/resize loop or a gap drag is under way;
// that gesture keeps its meaning (the right button during a drag still picks zones).
bool Held(UINT vk, UINT skip) {
    return vk != skip && Down(Injected(vk), vk);
}

// Arm a move on the window under the pointer and consume the press. All the guards live here,
// so both the normal path and the stuck-move recovery below check exactly the same conditions.
int Arm(UINT vk, POINT pt) {
    if (!g_cfg.altDragMove) return 0;
    if (!Down(s_altT, VK_MENU)) return 0;  // Alt not held: a normal press
    if (Held(VK_LBUTTON, vk) || Held(VK_RBUTTON, vk) || Held(VK_MBUTTON, vk)) return 0;
    HWND w = s_testTarget ? s_testTarget : WindowFromPoint(pt);
    if (!w) return 0;
    w = GetAncestor(w, GA_ROOT);
    if (!Movable(w)) return 0;
    RECT r;
    GetWindowRect(w, &r);
    POINT grab{ pt.x - r.left, pt.y - r.top };
    if (IsZoomed(w)) {
        // Maximized: pinned to its monitor, restored on the first movement (RestoreZoomed).
        // Until then the grab offset is proportional - the press point's relative place across
        // the maximized window is kept on the smaller restored window, so the window appears
        // around the pointer instead of jumping out from under it.
        WINDOWPLACEMENT wp{ sizeof(wp) };
        if (!GetWindowPlacement(w, &wp)) return 0;
        LONG nw = wp.rcNormalPosition.right - wp.rcNormalPosition.left;
        LONG nh = wp.rcNormalPosition.bottom - wp.rcNormalPosition.top;
        LONG mw = r.right - r.left;
        LONG mh = r.bottom - r.top;
        if (nw <= 0 || nh <= 0) return 0;
        if (mw < 1) mw = 1;
        if (mh < 1) mh = 1;
        grab.x = MulDiv(pt.x - r.left, nw, mw);
        grab.y = MulDiv(pt.y - r.top, nh, mh);
        if (grab.x < 0) grab.x = 0;
        if (grab.y < 0) grab.y = 0;
        if (grab.x > nw - 1) grab.x = nw - 1;
        if (grab.y > nh - 1) grab.y = nh - 1;
    }
    s_win = w;
    s_startVk = vk;
    s_grab = grab;
    s_moved = false;
    // The zones work during the move too: the other button toggles the zone display exactly
    // like in a normal title-bar drag, and the drop snaps — drag-snap only ever arms on the
    // MOVESIZE event, which a SetWindowPos move never raises, so arm it here.
    DragSnapStart(s_win);
    EnsureWorker();  // first move of the session: start the latest-wins mover thread
    return 1;  // the press is consumed: no native move loop starts and the app never sees it
}

// The move ends: the window lands where the pointer is, and drag-snap decides the drop —
// snapping into the zone the right button picked (or the snap-on-release zone) and clearing
// the zone display. Reached only from the release of the button that started the drag; other
// releases are swallowed instead (see WinMoveMouse).
void EndMove(POINT pt) {
    if (!s_win) return;
    HWND w = s_win;
    const bool moved = s_moved;
    Stop();  // the worker must not apply anything more to this window
    if (!IsWindow(w)) {
        // The window died mid-move: unwound here because no further event is guaranteed to
        // arrive — without this, drag-snap stays armed and its hook swallows every right-button
        // click on the desktop until the next gesture. Cancelled, not snapped.
        UnwindCancelled(w);
        return;
    }
    // The drop decision and the end of the drag-snap state (its mouse hook must not stay
    // armed: it would swallow every right-button click on the desktop). pt is the release
    // point: inside this hook GetCursorPos still reports the previous sample.
    size_t mon = 0;
    int combo = -1;
    bool snap = DragSnapEndSplit(w, pt, mon, combo);
    if (s_worker) {
        // The final position and the snap both go through the mover thread: it lands the
        // position first, synchronously, and only then posts the snap placement. Posting the
        // snap from here (inside the hook) let a move that was still in flight land after it
        // and push the snapped window back out to the drop point - left floating.
        auto* d = new Drop{};
        d->w = w;
        d->x = pt.x - s_grab.x;
        d->y = pt.y - s_grab.y;
        d->mon = mon;
        d->combo = combo;
        d->snap = snap;
        d->moved = moved;
        InterlockedIncrement(&s_dropsPending);
        InterlockedPushEntrySList(&s_drops, &d->link);
        SetEvent(s_moveEv);
    } else {
        // No mover thread: land the position inline, then the snap. A press and release with
        // no movement leaves a maximized window maximized (a click is not a drag).
        if (moved) {
            if (IsZoomed(w)) RestoreZoomed(w, pt.x - s_grab.x, pt.y - s_grab.y);
            ApplyTo(w, pt);
        }
        if (snap) DragSnapPostPlace(w, mon, combo);
    }
}

}  // namespace

bool WinMoveActive() { return s_win != nullptr; }
UINT WinMoveStartVk() { return s_win ? s_startVk : 0; }

void WinMoveTestKeys(int alt, int l, int r, int m) { s_altT = alt; s_lT = l; s_rT = r; s_mT = m; }

void WinMoveTestTarget(HWND w, const std::vector<std::wstring>* excluded) {
    s_testTarget = w;
    s_testExcluded = excluded;
}

void WinMoveTestReset() {
    WinMoveTestFlush();  // any move a previous test left pending is applied before the state drops
    s_win = nullptr;
    s_startVk = 0;
    s_moved = false;
    s_eatUp = false;
}

void WinMoveTestFlush() {
    // Tests: wait until the mover thread has applied every stored move and queued drop. The
    // test's target window lives on this thread, so messages are pumped while waiting - the
    // worker's synchronous SetWindowPos needs this thread to process it.
    const ULONGLONG t0 = GetTickCount64();
    for (;;) {
        bool idle = InterlockedCompareExchange(&s_done, 0, 0) == InterlockedCompareExchange(&s_seq, 0, 0) &&
                    InterlockedCompareExchange(&s_dropsPending, 0, 0) == 0;
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if (idle || GetTickCount64() - t0 > 2000) break;
        Sleep(0);
    }
}

void WinMoveCancel() {
    if (!s_win) return;
    HWND w = s_win;
    Stop();   // the worker must not apply anything more to this window
    Drain();  // pending moves land first: Esc drops the window exactly where the worker left it
    UnwindCancelled(w);  // Esc: drop where it is — the zone display clears and no snap happens
    s_eatUp = true;   // Esc arrives inside the keyboard hook: the release must not block it either
}

int WinMoveMouse(WPARAM wp, POINT pt) {
    if (s_win) {  // a move is under way
        switch (wp) {
        case WM_MOUSEMOVE:
            // Moved directly, NOT consumed: a suppressed move never reaches the system, so the
            // physical cursor would freeze in place. Latest wins: the point is stored and the
            // worker thread applies it, so the hook never queues one position per raw sample and
            // a slow target only ever sees the newest point — the window chases the pointer 1:1
            // instead of trailing a backlog.
            if (!IsWindow(s_win)) {
                // Died mid-move: unwind here (no further event is guaranteed to arrive).
                UnwindCancelled(s_win);
                return 0;
            }
            s_moved = true;
            if (s_worker) {
                InterlockedExchange64(&s_lastPt, Pack(pt));
                InterlockedIncrement(&s_seq);
                SetEvent(s_moveEv);
            } else {
                Apply(pt);  // mover thread unavailable: apply inline (the old, slower path)
            }
            return 0;
        case WM_LBUTTONUP: case WM_RBUTTONUP: case WM_MBUTTONUP: {
            // Only the button that started the drag ends it. The other buttons' presses were
            // swallowed above, so their releases are swallowed here too and the move continues —
            // the hook chain must only ever see clean press/release pairs. A right-button
            // release reaches this hook even while the drag-snap hook is armed: dragsnap.cpp
            // passes it on whenever the move under way was started with the right button.
            // (No GetAsyncKeyState fallback: with remapped/swapped buttons the reported state
            // disagrees with what the hook chain reports, and that disagreement used to kill
            // every drag on its very first move.)
            const UINT upVk = wp == WM_LBUTTONUP ? VK_LBUTTON : (wp == WM_RBUTTONUP ? VK_RBUTTON : VK_MBUTTON);
            if (upVk == s_startVk) {
                EndMove(pt);  // final position, then the snap decision (zones up, or snap-on-release)
            }
            return 1;
        }
        case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: {
            const UINT pressVk = wp == WM_LBUTTONDOWN ? VK_LBUTTON : (wp == WM_RBUTTONDOWN ? VK_RBUTTON : VK_MBUTTON);
            // Another button while the move runs: the move continues and this press is swallowed.
            if (pressVk != s_startVk && Down(Injected(s_startVk), s_startVk)) return 1;
            // Same button pressed again — or the starting button is physically up although its
            // release never reached the hook (dropped event): the move is stuck with a button
            // nobody holds. Heal it without a snap (the gesture starts over) and arm a fresh move
            // from this press, so one lost release can never freeze Alt+drag for the session.
            // No drag-snap end here: the fresh Arm below re-arms drag-snap through
            // DragSnapStart, which stops and hides the stale drag first.
            Stop();   // the worker must not apply anything more to this window
            Drain();  // pending moves land before the fresh grab offset is computed
            DragSnapCancel();
            return Arm(pressVk, pt);
        }
        }
        return 0;  // wheel and the rest go on to whatever is under the pointer
    }
    if (s_eatUp) {
        if (wp == WM_LBUTTONUP || wp == WM_RBUTTONUP || wp == WM_MBUTTONUP) { s_eatUp = false; return 1; }
        return 0;
    }
    if (!g_cfg.altDragMove) return 0;
    UINT vk = 0;
    switch (wp) {
    case WM_LBUTTONDOWN: vk = VK_LBUTTON; break;
    case WM_RBUTTONDOWN: vk = VK_RBUTTON; break;
    case WM_MBUTTONDOWN: vk = VK_MBUTTON; break;
    default: return 0;
    }
    return Arm(vk, pt);
}
