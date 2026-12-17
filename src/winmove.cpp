#include "winmove.h"
#include "app.h"
#include "dragsnap.h"
#include "snap.h"

namespace {

HWND s_win;      // window being moved. Main thread only: the mouse hook runs there.
UINT s_startVk;  // the button that started the drag; its release ends the move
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
// the zone display. Stop() afterwards drops the move state.
void EndMove(POINT pt) {
    if (!s_win) return;
    HWND w = s_win;
    Apply(pt);
    DragSnapEnd(w);
    Stop();
}

}  // namespace

bool WinMoveActive() { return s_win != nullptr; }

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
        case WM_MOUSEMOVE:
            // Moved directly, NOT consumed: a suppressed move never reaches the system, so the
            // physical cursor would freeze in place. SWP_ASYNCWINDOWPOS never waits for the
            // target app (always another process — Tes's own windows are excluded), so this is
            // safe inside the hook and the window tracks the pointer 1:1, with no queue and no
            // coalescing lag.
            if (!(GetAsyncKeyState(s_startVk) & 0x8000)) {
                // The drag button is no longer down, yet its release never reached us: the
                // drag-snap hook swallows right-button releases while it is armed (e.g. the
                // drag was started with the right button). Stop following at once.
                EndMove(pt);
                return 0;
            }
            Apply(pt);
            return 0;
        case WM_LBUTTONUP: case WM_RBUTTONUP: case WM_MBUTTONUP:
            EndMove(pt);  // final position, then the snap decision (zones up, or snap-on-release)
            return 1;
        case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN:
            return 1;  // extra presses during a move do nothing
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
    if (!(GetAsyncKeyState(VK_MENU) & 0x8000)) return 0;  // Alt not held: a normal press
    if (Held(VK_LBUTTON, vk) || Held(VK_RBUTTON, vk) || Held(VK_MBUTTON, vk)) return 0;
    HWND w = WindowFromPoint(pt);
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
    return 1;  // the press is consumed: no native move loop starts and the app never sees it
}
