#include "winmove.h"
#include "app.h"
#include "snap.h"

namespace {

constexpr UINT WM_WINMOVE = WM_APP + 20;  // coalesced position update, handled on the main thread

HWND s_msg;
HWND s_win;      // window being moved. Main thread only: the mouse hook runs there.
POINT s_grab{};  // offset from the window's top-left corner to the press point
POINT s_last{};
bool s_pending;  // a position update is queued for the message window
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
    s_pending = false;
}

void Apply(POINT pt) {
    if (!s_win || !IsWindow(s_win)) { Stop(); return; }
    // ASYNC so a busy app never holds up the mouse hook; NOACTIVATE so a background window can
    // be moved without taking focus.
    SetWindowPos(s_win, nullptr, pt.x - s_grab.x, pt.y - s_grab.y, 0, 0,
        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
}

LRESULT CALLBACK MsgProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_WINMOVE) {
        s_pending = false;  // coalesced: only the latest position is ever applied
        Apply(s_last);
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

// Is a button held down, other than the one just pressed (it is down by definition)?
// Another button already held means a native move/resize loop or a gap drag is under way;
// that gesture keeps its meaning (the right button during a drag still picks zones).
bool Held(UINT vk, UINT skip) {
    return vk != skip && (GetAsyncKeyState(vk) & 0x8000) != 0;
}

}  // namespace

void WinMoveInit(HINSTANCE inst) {
    WNDCLASSW mc{};
    mc.lpfnWndProc = MsgProc;
    mc.hInstance = inst;
    mc.lpszClassName = L"Tes.WinMoveMsg";
    RegisterClassW(&mc);
    s_msg = CreateWindowExW(0, mc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, inst, nullptr);
}

void WinMoveShutdown() {
    if (s_msg) DestroyWindow(s_msg);
    s_msg = nullptr;
    Stop();
}

bool WinMoveActive() { return s_win != nullptr; }

void WinMoveCancel() {
    if (!s_win) return;
    Stop();
    s_eatUp = true;
}

int WinMoveMouse(WPARAM wp, POINT pt) {
    if (s_win) {  // a move is under way
        switch (wp) {
        case WM_MOUSEMOVE:
            // Tracked but NOT consumed: a suppressed move never reaches the system, so the
            // physical cursor would freeze in place and the window could not follow it.
            s_last = pt;
            if (!s_pending) { s_pending = true; PostMessageW(s_msg, WM_WINMOVE, 0, 0); }
            return 0;
        case WM_LBUTTONUP: case WM_RBUTTONUP: case WM_MBUTTONUP:
            Apply(pt);  // final position, applied at once so the window lands where it was dropped
            Stop();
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
    RECT r;
    GetWindowRect(w, &r);
    s_grab = { pt.x - r.left, pt.y - r.top };
    s_last = pt;
    return 1;  // the press is consumed: no native move loop starts and the app never sees it
}
