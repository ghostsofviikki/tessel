#include "winmove.h"
#include "app.h"
#include "crash.h"
#include "dragsnap.h"
#include "snap.h"

namespace {

HWND s_win;      // window being moved. Main thread only: the mouse hook runs there.
UINT s_startVk;  // the button that started the drag; only its release ends the move
POINT s_grab{};  // offset from the window's top-left corner to the press point
bool s_eatUp;    // cancel swallowed the press; the release must not reach the app either

// A window Tes may move: a normal top-level window that is not Tes itself. IsSnappable already
// rules out the desktop and taskbar, cloaked, minimized, tool and fixed-size windows, fullscreen
// apps, excluded apps and windows at another elevation level; maximized windows are added here.
bool Movable(HWND w) {
    if (!g_cfg.altDragMove || !w) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId()) return false;
    return IsSnappable(w, g_cfg.excluded) && !IsZoomed(w);
}

void Stop() {
    s_win = nullptr;
}

void Apply(POINT pt) {
    if (!s_win || !IsWindow(s_win)) { Stop(); return; }
    // ASYNC so a busy app never holds up the mouse hook; NOACTIVATE so a background window can
    // be moved without taking focus.
    SetWindowPos(s_win, nullptr, pt.x - s_grab.x, pt.y - s_grab.y, 0, 0,
        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
}

// Is a button held down, other than the one just pressed (it is down by definition)?
// Another button already held means a native move/resize loop or a gap drag is under way;
// that gesture keeps its meaning (the right button during a drag still picks zones).
bool Held(UINT vk, UINT skip) {
    return vk != skip && (GetAsyncKeyState(vk) & 0x8000) != 0;
}

// The move ends: the window lands where the pointer is, then drag-snap takes over the drop —
// snapping into the zone the right button picked (or the snap-on-release zone), and clearing
// the zone display. Stop() afterwards drops the move state. Reached only from the release of
// the button that started the drag; other releases are swallowed instead (see WinMoveMouse).
void EndMove(POINT pt) {
    if (!s_win) return;
    HWND w = s_win;
    Apply(pt);
    DragSnapEnd(w);
    Stop();
}

}  // namespace

bool WinMoveActive() { return s_win != nullptr; }
UINT WinMoveStartVk() { return s_win ? s_startVk : 0; }

void WinMoveCancel() {
    if (!s_win) return;
    HWND w = s_win;
    DragSnapCancel();  // Esc: drop where it is — the zone display clears and no snap happens
    DragSnapEnd(w);
    Stop();
    s_eatUp = true;
}

int WinMoveMouse(WPARAM wp, POINT pt) {
    if (s_win) {  // a move is under way
        switch (wp) {
        case WM_MOUSEMOVE: {
            static int s_n = 0;
            if (++s_n <= 3) CrashLog(L"winmove: move #%d pt=(%d,%d)", s_n, pt.x, pt.y);
            if (s_n == 4) s_n = 0;
            // Moved directly, NOT consumed: a suppressed move never reaches the system, so the
            // physical cursor would freeze in place. SWP_ASYNCWINDOWPOS never waits for the
            // target app (always another process — Tes's own windows are excluded), so this is
            // safe inside the hook and the window tracks the pointer 1:1, with no queue and no
            // coalescing lag.
            Apply(pt);
            return 0;
        }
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
                CrashLog(L"winmove: MOVE-END vk=%u pt=(%d,%d)", upVk, pt.x, pt.y);
                EndMove(pt);  // final position, then the snap decision (zones up, or snap-on-release)
            }
            return 1;
        }
        case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN:
            return 1;  // extra presses during a move do nothing
        }
        return 0;  // wheel and the rest go on to whatever is under the pointer
    }
    if (s_eatUp) {
        if (wp == WM_LBUTTONUP || wp == WM_RBUTTONUP || wp == WM_MBUTTONUP) { s_eatUp = false; return 1; }
        return 0;
    }
    if (!g_cfg.altDragMove) { CrashLog(L"winmove: cfg off"); return 0; }
    UINT vk = 0;
    switch (wp) {
    case WM_LBUTTONDOWN: vk = VK_LBUTTON; break;
    case WM_RBUTTONDOWN: vk = VK_RBUTTON; break;
    case WM_MBUTTONDOWN: vk = VK_MBUTTON; break;
    default: return 0;
    }
    if (!(GetAsyncKeyState(VK_MENU) & 0x8000)) { CrashLog(L"winmove: press wp=%u no-alt", wp); return 0; }  // Alt not held: a normal press
    if (Held(VK_LBUTTON, vk) || Held(VK_RBUTTON, vk) || Held(VK_MBUTTON, vk)) { CrashLog(L"winmove: press wp=%u other button held", wp); return 0; }
    HWND w = WindowFromPoint(pt);
    if (!w) { CrashLog(L"winmove: press wp=%u no window under point", wp); return 0; }
    w = GetAncestor(w, GA_ROOT);
    if (!Movable(w)) { CrashLog(L"winmove: press wp=%u hwnd=%p not movable", wp, w); return 0; }
    CrashLog(L"winmove: ARMED hwnd=%p vk=%u", w, vk);
    s_win = w;
    s_startVk = vk;
    RECT r;
    GetWindowRect(w, &r);
    s_grab = { pt.x - r.left, pt.y - r.top };
    // The zones work during the move too: the other button (VK_RBUTTON) toggles the zone display
    // exactly like in a normal title-bar drag, and the drop snaps — drag-snap only ever arms on
    // the MOVESIZE event, which a SetWindowPos move never raises, so arm it here.
    DragSnapStart(s_win);
    return 1;  // the press is consumed: no native move loop starts and the app never sees it
}
