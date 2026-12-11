// Stress-test helper: creates N visible, resizable top-level windows (StressWin0..N-1)
// scattered over the primary monitor and keeps them alive until killed. Writes their HWNDs
// to stress-hwnds.txt. Usage: stresswin.exe <count> [width] [height]
#include <windows.h>
#include <cstdio>

static LRESULT CALLBACK Proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(w, m, wp, lp);
}

int WINAPI wWinMain(HINSTANCE h, HINSTANCE, LPWSTR cmd, int) {
    int n = 4, ww = 0, wh = 0;
    if (swscanf_s(cmd, L"%d %d %d", &n, &ww, &wh) < 1) n = 4;
    if (n < 1) n = 1;
    if (n > 64) n = 64;
    WNDCLASSW wc{};
    wc.lpfnWndProc = Proc;
    wc.hInstance = h;
    wc.lpszClassName = L"StressWin";
    RegisterClassW(&wc);
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi);
    RECT mon = mi.rcWork;
    int cols = 4, rows = (n + cols - 1) / cols;
    int cw = (mon.right - mon.left) / cols, ch = (mon.bottom - mon.top) / rows;
    if (ww <= 0) ww = cw - 40;
    if (wh <= 0) wh = ch - 40;
    HWND wins[64];
    int got = 0;
    for (int i = 0; i < n; ++i) {
        wchar_t title[32];
        swprintf(title, 32, L"StressWin%d", i);
        HWND w = CreateWindowExW(0, L"StressWin", title, WS_OVERLAPPEDWINDOW,
                                 mon.left + (i % cols) * cw + (cw - ww) / 2, mon.top + (i / cols) * ch + (ch - wh) / 2,
                                 ww, wh, nullptr, nullptr, h, nullptr);
        if (w) { ShowWindow(w, SW_SHOW); wins[got++] = w; }
    }
    if (FILE* f = nullptr; _wfopen_s(&f, L"stress-hwnds.txt", L"w") == 0 && f) {
        for (int i = 0; i < got; ++i) fprintf(f, "%llu\n", (unsigned long long)(uintptr_t)wins[i]);
        fclose(f);
    }
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    return 0;
}
