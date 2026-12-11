#include "snap.h"
#include <dwmapi.h>
#include <algorithm>
#include <cwctype>

static bool TokenElevated(HANDLE process, bool assumeIfUnknown) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token)) return assumeIfUnknown;
    TOKEN_ELEVATION e{};
    DWORD size = 0;
    bool elevated = assumeIfUnknown;
    if (GetTokenInformation(token, TokenElevation, &e, sizeof(e), &size)) elevated = e.TokenIsElevated != 0;
    CloseHandle(token);
    return elevated;
}

bool IsSelfElevated() {
    static int cached = -1;
    if (cached < 0) cached = TokenElevated(GetCurrentProcess(), false) ? 1 : 0;
    return cached == 1;
}

static std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

std::wstring ProcessPath(HWND w) {
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return {};
    std::wstring path(32768, L'\0');  // Store apps and deep folders can pass MAX_PATH
    DWORD len = (DWORD)path.size();
    std::wstring out;
    if (QueryFullProcessImageNameW(p, 0, path.data(), &len) && len < (DWORD)path.size()) { path.resize(len); out = path; }
    CloseHandle(p);
    return out;
}

std::wstring ProcessName(HWND w) {
    std::wstring name = ProcessPath(w);
    size_t slash = name.find_last_of(L'\\');
    return slash == std::wstring::npos ? name : name.substr(slash + 1);
}

bool IsWindowElevated(HWND w) {
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (!pid) return false;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return true;  // can't inspect it (e.g. a protected process): assume the worst
    bool elevated = TokenElevated(p, true);
    CloseHandle(p);
    return elevated;
}

// A non-elevated process can't move elevated windows (UIPI); leave those to Windows Snap.
static bool BlockedByElevation(HWND w) {
    return !IsSelfElevated() && IsWindowElevated(w);
}

bool IsSnappable(HWND w, const std::vector<std::wstring>& excluded, bool checkProcess, bool allowMinimized, bool allowCloaked) {
    if (!w || !IsWindowVisible(w) || (!allowMinimized && IsIconic(w))) return false;
    if (GetAncestor(w, GA_ROOT) != w) return false;
    LONG style = GetWindowLongW(w, GWL_STYLE), ex = GetWindowLongW(w, GWL_EXSTYLE);
    if ((style & WS_CHILD) || (ex & WS_EX_TOOLWINDOW)) return false;
    if (!(style & WS_THICKFRAME)) return false;  // not resizable

    // A minimized UWP window is cloaked, so the organize restore pass asks for cloaked windows too.
    BOOL cloaked = FALSE;
    if (!allowCloaked && SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return false;

    wchar_t cls[64];
    GetClassNameW(w, cls, 64);
    static const wchar_t* shell[] = { L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd", L"Windows.UI.Core.CoreWindow", L"XamlExplorerHostIslandWindow" };
    for (auto s : shell)
        if (wcscmp(cls, s) == 0) return false;

    // Borderless fullscreen (games, video players, presentations).
    if (!IsZoomed(w) && !IsIconic(w)) {
        MONITORINFO mi{ sizeof(mi) };
        RECT r;
        GetWindowRect(w, &r);
        if (GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi) && !(style & WS_CAPTION) &&
            r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top && r.right >= mi.rcMonitor.right && r.bottom >= mi.rcMonitor.bottom)
            return false;
    }

    if (!checkProcess) return true;
    if (!excluded.empty()) {
        std::wstring name = Lower(ProcessName(w));
        for (auto& e : excluded)
            if (!e.empty() && name.find(e) != std::wstring::npos) return false;
    }
    return !BlockedByElevation(w);
}

RECT VisualRect(HWND w) {
    RECT r{};
    // An empty rect means DWM has not caught up with the window yet (it does return one, successfully,
    // right after a move); the frame offsets derived from it would be nonsense, so use the window rect.
    if (FAILED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r))) || IsRectEmpty(&r)) GetWindowRect(w, &r);
    return r;
}

bool PointerOnEdge(HWND w) {
    POINT p;
    GetCursorPos(&p);
    RECT v = VisualRect(w);
    if (!PtInRect(&v, p)) return true;  // in the invisible resize border outside the frame
    // Ask the window for its real hit-test code: DWM borders, custom title bars, and resize
    // grips on the top edge all report what the press will do. A window that doesn't answer
    // (e.g. it is busy) falls back to the frame's resize border.
    DWORD_PTR hit = 0;
    if (SendMessageTimeoutW(w, WM_NCHITTEST, 0, MAKELPARAM(p.x, p.y), SMTO_ABORTIFHUNG | SMTO_BLOCK, 50, &hit)) {
        switch (hit & 0xFFFF) {
        case HTLEFT: case HTRIGHT: case HTTOP: case HTTOPLEFT: case HTTOPRIGHT:
        case HTBOTTOM: case HTBOTTOMLEFT: case HTBOTTOMRIGHT: return true;
        default: return false;  // caption, client, or a custom drag region: a move
        }
    }
    int d = MulDiv(6, (int)GetDpiForWindow(w), 96);  // resize grip just inside the frame
    return p.x < v.left + d || p.x >= v.right - d || p.y < v.top + d || p.y >= v.bottom - d;
}

void PlaceWindow(HWND w, const RECT& target) {
    if (IsZoomed(w) || IsIconic(w)) ShowWindow(w, SW_RESTORE);
    HMONITOR before = MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST);
    // A second pass fixes the size after the window crosses to a monitor with another DPI.
    for (int pass = 0; pass < 2; ++pass) {
        RECT wr, fr = VisualRect(w);
        GetWindowRect(w, &wr);
        int l = fr.left - wr.left, t = fr.top - wr.top, r = wr.right - fr.right, b = wr.bottom - fr.bottom;
        SetWindowPos(w, nullptr, target.left - l, target.top - t,
                     (target.right - target.left) + l + r, (target.bottom - target.top) + t + b,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        if (MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST) == before) break;
        before = MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST);
    }
}
