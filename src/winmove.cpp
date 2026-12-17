#include "winmove.h"
#include "app.h"
#include "dragsnap.h"
#include "snap.h"
#include <mmsystem.h>

namespace {

HWND s_win;      // window being moved. Main thread only: the mouse hook runs there.
UINT s_startVk;  // the button that started the drag; only its release ends the move
POINT s_grab{};  // offset from the window's top-left corner to the press point
bool s_eatUp;    // cancel swallowed the press; the release must not reach the app either

// Latest-wins mover (mirrors the gapdrag overlay thread): the mouse hook only stores the
// pointer and signals; the worker thread applies just the most recent position, so a slow
// target app never builds a backlog of one posted position per raw input sample. All
// unwinding stays on the hook thread; the worker never touches the drag-snap state.
HANDLE s_moveEv = nullptr;     // auto-reset event: signalled for every stored move
HANDLE s_worker = nullptr;     // the mover thread, created on the first move; null = apply inline
volatile LONG64 s_lastPt = 0;  // packed cursor point: x in the low dword, y in the high
volatile LONG s_seq = 0;       // bumped for every stored move ...
volatile LONG s_done = 0;      // ... and mirrored by the worker once that move is applied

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
// apps, excluded apps and windows at another elevation level; maximized windows are added here.
bool Movable(HWND w) {
    if (!g_cfg.altDragMove || !w) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    // The self-exclusion applies to real lookups only: sandbox tests inject a window created in
    // this very process (WinMoveTestTarget), which must stay movable for the test.
    if (!s_testTarget && pid == GetCurrentProcessId()) return false;
    return IsSnappable(w, s_testExcluded ? *s_testExcluded : g_cfg.excluded) && !IsZoomed(w);
}

void Stop() {
    s_win = nullptr;
}

// Land the drag-snap state for w and drop the move state. cancel: the drop never happens (the
// window died or Esc was pressed), so the zone display clears where the window is.
void Unwind(HWND w, bool cancel) {
    Stop();
    if (cancel) DragSnapCancel();
    DragSnapEndHooked(w);
}

void Apply(POINT pt) {
    if (!s_win) return;
    // ASYNC so a busy app never holds up the mouse hook; NOACTIVATE so a background window can
    // be moved without taking focus. The caller has verified the window is alive.
    SetWindowPos(s_win, nullptr, pt.x - s_grab.x, pt.y - s_grab.y, 0, 0,
        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
}

// Same, but for a window already detached from the move state: EndMove stops the move before
// its final placement (a paced worker mid-sleep must not apply after the drop), and
// Apply reads s_win, which is gone by then.
void ApplyTo(HWND w, POINT pt) {
    SetWindowPos(w, nullptr, pt.x - s_grab.x, pt.y - s_grab.y, 0, 0,
        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
}

LONG64 Pack(POINT pt) { return ((LONG64)pt.y << 32) | (LONG64)(DWORD)pt.x; }
POINT Unpack(LONG64 v) { POINT pt; pt.x = (LONG)(DWORD)v; pt.y = (LONG)(v >> 32); return pt; }

// Worker-side placement. Death is noticed by the hook thread (which owns the unwind), never
// here: a move stored for a window that has since died simply finds s_win gone or the HWND dead.
//
// Pacing is what makes the drag feel 1:1 AND keeps the rest of the desktop smooth. A gaming
// mouse produces 500-1000 raw samples per second; applying every one floods the target's
// message queue (a busy app drains it slower than it fills, so the window trails the cursor,
// then jumps to catch up) and marks the window dirty hundreds of times per second, which
// stutters DWM and every other app on the screen. The worker therefore lands at most one
// position per kApplyMs - latest wins, points stored in between are simply superseded - far
// above anything visibly redrawable, yet the target's queue stays shallow and the compositor's
// load stays normal. (An earlier version sent the target WM_SYNCPAINT after every move, the
// AltDrag backpressure trick - but that cross-process send hammers the target thread and the
// kernel at the raw mouse rate and stuttered every app on the PC.)
constexpr ULONGLONG kApplyMs = 4;  // at most ~250 positions per second

void ApplyPt(POINT pt) {
    HWND w = s_win;
    if (!w || !IsWindow(w)) return;
    // ASYNC: this must never wait on the target's message pump - the target is always another
    // process (Tes's own windows are excluded), and a busy one would stall the worker.
    SetWindowPos(w, nullptr, pt.x - s_grab.x, pt.y - s_grab.y, 0, 0,
        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
}

DWORD WINAPI WorkerThread(LPVOID) {
    ULONGLONG lastApply = 0;  // when the previous position landed (0 = none yet)
    LONG lastDone = 0;
    for (;;) {
        WaitForSingleObject(s_moveEv, INFINITE);
        // Sequence read first: a move stored while this one applies leaves done < seq, and the
        // loop runs again with the newer point (the event is still signalled), so the newest
        // position always lands last.
        LONG seq = InterlockedCompareExchange(&s_seq, 0, 0);
        // Pacing: never land faster than kApplyMs apart. Wait out the remainder, then re-read -
        // a point stored during the wait is picked up by this very pass, so nothing queues up.
        if (lastApply) {
            ULONGLONG age = GetTickCount64() - lastApply;
            if (age < kApplyMs) {
                Sleep((DWORD)(kApplyMs - age));
                seq = InterlockedCompareExchange(&s_seq, 0, 0);
            }
        }
        if (seq != lastDone) {  // a wake with nothing new since the last apply changes nothing
            ApplyPt(Unpack(s_lastPt));
            lastApply = GetTickCount64();
            lastDone = seq;
            InterlockedExchange(&s_done, seq);
        }
    }
}

// Hook thread: wait until the worker has applied everything it was handed, so the final
// position (or the unwind) always lands after the worker's last move. Bounded: a wedged
// worker must never freeze the mouse hook.
void Drain() {
    if (!s_worker) return;
    const ULONGLONG t0 = GetTickCount64();
    while (InterlockedCompareExchange(&s_done, 0, 0) != InterlockedCompareExchange(&s_seq, 0, 0)) {
        if (GetTickCount64() - t0 > 100) break;
        Sleep(0);
    }
}

void EnsureWorker() {
    if (s_worker) return;
    s_moveEv = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!s_moveEv) return;  // no event: the inline-apply path stays in charge
    s_worker = CreateThread(nullptr, 0, WorkerThread, nullptr, 0, nullptr);
    if (!s_worker) { CloseHandle(s_moveEv); s_moveEv = nullptr; return; }
    // The pacing sleeps must be truthful: the default system timer tick is ~15.6ms, so Sleep(4)
    // would stretch to ~16ms and the window would visibly trail the cursor. Raising the timer
    // resolution to 1ms for the session is the standard trade for pointer-driven utilities.
    timeBeginPeriod(1);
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
    s_win = w;
    s_startVk = vk;
    RECT r;
    GetWindowRect(w, &r);
    s_grab = { pt.x - r.left, pt.y - r.top };
    // The zones work during the move too: the other button (VK_RBUTTON) toggles the zone display
    // exactly like in a normal title-bar drag, and the drop snaps — drag-snap only ever arms on
    // the MOVESIZE event, which a SetWindowPos move never raises, so arm it here.
    DragSnapStart(s_win);
    EnsureWorker();  // first move of the session: start the latest-wins mover thread
    return 1;  // the press is consumed: no native move loop starts and the app never sees it
}

// The move ends: the window lands where the pointer is, then drag-snap takes over the drop —
// snapping into the zone the right button picked (or the snap-on-release zone), and clearing
// the zone display. Stop() afterwards drops the move state. Reached only from the release of
// the button that started the drag; other releases are swallowed instead (see WinMoveMouse).
void EndMove(POINT pt) {
    if (!s_win) return;
    HWND w = s_win;
    Stop();   // the worker must not apply anything more: a paced sleep it is still in could
              // land an older point AFTER this final position and undo the drop
    Drain();  // the worker's last move lands before this final position, never after it
    if (!IsWindow(w)) {
        // The window died mid-move: unwound here because no further event is guaranteed to
        // arrive — without this, drag-snap stays armed and its hook swallows every right-button
        // click on the desktop until the next gesture. Cancelled, not snapped.
        Unwind(w, true);
        return;
    }
    ApplyTo(w, pt);  // the final position under the pointer
    // The drag-snap state must be unwound either way, or its mouse hook stays armed forever and
    // swallows every right-button click on the desktop. End goes through DragSnapEndHooked:
    // this runs inside the mouse hook, so a snap placement is posted to the message loop
    // instead of executed here.
    Unwind(w, false);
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
    Drain();  // any move a previous test left pending is applied before the state drops
    s_win = nullptr;
    s_startVk = 0;
    s_eatUp = false;
}

void WinMoveTestFlush() { Drain(); }  // tests: wait until the worker has applied the stored move

void WinMoveCancel() {
    if (!s_win) return;
    HWND w = s_win;
    Stop();   // before the drain: a paced worker mid-sleep must not apply after the drop
    Drain();  // pending moves land first: Esc drops the window exactly where the worker left it
    Unwind(w, true);  // Esc: drop where it is — the zone display clears and no snap happens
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
            // instead of trailing a backlog. (SWP_ASYNCWINDOWPOS never waits for the target:
            // it is always another process — Tes's own windows are excluded.)
            if (!IsWindow(s_win)) {
                // Died mid-move: unwind here, and drain first so the worker is idle before the
                // move state drops (no further event is guaranteed to arrive).
                Drain();
                Unwind(s_win, true);
                return 0;
            }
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
            // No DragSnapEndHooked here: the fresh Arm below re-arms drag-snap through
            // DragSnapStart, which stops and hides the stale drag first — a deferred end would
            // only post a drop that the fresh start supersedes anyway.
            Stop();   // before the drain: a paced worker mid-sleep must not apply after Stop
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
