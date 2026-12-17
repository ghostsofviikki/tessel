#include "dragsnap.h"
#include "app.h"
#include "crash.h"
#include "snap.h"
#include "winmove.h"
#include <shellscalingapi.h>
#include <mutex>
#include <vector>

namespace {

constexpr COLORREF kKey = RGB(255, 0, 255);  // transparent background of the overlay

HINSTANCE s_inst;
HWND s_placeWnd;  // the main thread's hidden window: drops decided inside the mouse hook are
                  // posted to it instead of running inline (a hook must never block)
std::function<void(HWND, const MonCtx&, int)> s_onSnap;
HWND s_drag;          // window being dragged
bool s_zones;         // right button toggled the zones on
bool s_usedZones;     // the right button was used during this drag (so auto-snap stays out)
bool s_cancelled;     // Escape was pressed during this drag: drop without snapping
HHOOK s_mouse;
HWND s_overlay;
size_t s_mon = SIZE_MAX;
int s_combo = -1;

COLORREF Mix(COLORREF a, COLORREF b, double t) {
    auto ch = [&](int x, int y) { return (BYTE)(x + (y - x) * t + 0.5); };
    return RGB(ch(GetRValue(a), GetRValue(b)), ch(GetGValue(a), GetGValue(b)), ch(GetBValue(a), GetBValue(b)));
}

void Fill(HDC dc, const RECT& r, COLORREF c) {
    SetDCBrushColor(dc, c);
    FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
}

// The zones display has its own thread: painting a monitor-sized layered window takes several ms,
// and the mouse hook (on the main thread) must never wait for it. The main thread only updates
// this view and asks for a repaint, without waiting.
struct View {
    RECT work{};
    std::vector<RECT> zones;
    bool hasTarget = false;
    RECT target{};
    COLORREF color = 0;
};
std::mutex s_viewMu;
View s_view;
bool s_overlayOn;     // main thread's idea of whether the display is up
HANDLE s_overlayReady;

void Paint(HDC dc) {
    View v;
    {
        std::lock_guard<std::mutex> lock(s_viewMu);
        v = s_view;
    }
    RECT client;
    GetClientRect(s_overlay, &client);
    Fill(dc, client, kKey);
    POINT o{ v.work.left, v.work.top };
    // Other zones are outlines only (see-through inside), so the target is the one solid block.
    COLORREF outline = Mix(v.color, RGB(0, 0, 0), 0.25), border = RGB(255, 255, 255);
    for (RECT r : v.zones) {
        OffsetRect(&r, -o.x, -o.y);
        Fill(dc, r, outline);
        InflateRect(&r, -4, -4);
        Fill(dc, r, kKey);
    }
    if (v.hasTarget) {
        RECT r = v.target;
        OffsetRect(&r, -o.x, -o.y);
        Fill(dc, r, border);
        InflateRect(&r, -4, -4);
        Fill(dc, r, v.color);
    }
}

LRESULT CALLBACK OverlayProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        Paint(dc);
        EndPaint(w, &ps);
        return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;
    return DefWindowProcW(w, msg, wp, lp);
}

DWORD WINAPI OverlayThread(LPVOID) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = OverlayProc;
    wc.hInstance = s_inst;
    wc.lpszClassName = L"Tes.DragZones";
    RegisterClassW(&wc);
    // Click-through, never activated: the drag keeps going underneath.
    s_overlay = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, s_inst, nullptr);
    SetLayeredWindowAttributes(s_overlay, kKey, 150, LWA_COLORKEY | LWA_ALPHA);
    SetEvent(s_overlayReady);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) DispatchMessageW(&m);
    return 0;
}

void Hide() {
    if (s_overlayOn) ShowWindowAsync(s_overlay, SW_HIDE);
    s_overlayOn = false;
    s_mon = SIZE_MAX;
    s_combo = -1;
}

// Picks the target under the cursor and asks the display thread to show it when it changes.
void Update(POINT p) {
    HMONITOR h = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    size_t mi = SIZE_MAX;
    for (size_t i = 0; i < g_mons.size(); ++i)
        if (g_mons[i].h == h && g_mons[i].ok) mi = i;
    if (mi == SIZE_MAX) { Hide(); return; }
    const MonCtx& m = g_mons[mi];
    int combo = ComboAtPoint(m.grid, p, m.spacing + SnapReach(m));
    if (mi == s_mon && combo == s_combo && s_overlayOn) return;
    bool full = mi != s_mon || !s_overlayOn;
    int old = s_combo;
    s_mon = mi;
    s_combo = combo;
    {
        std::lock_guard<std::mutex> lock(s_viewMu);
        s_view.work = m.work;
        s_view.color = g_cfg.overlayColor;
        if (full) {
            s_view.zones.clear();
            for (auto& z : m.zones) s_view.zones.push_back(z.actual);
        }
        s_view.hasTarget = combo >= 0 && combo < (int)m.grid.combos.size();
        if (s_view.hasTarget) s_view.target = m.grid.combos[combo].actual;
    }
    if (full) {
        SetWindowPos(s_overlay, HWND_TOPMOST, m.work.left, m.work.top, m.work.right - m.work.left, m.work.bottom - m.work.top,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_ASYNCWINDOWPOS);
        InvalidateRect(s_overlay, nullptr, FALSE);
        s_overlayOn = true;
        return;
    }
    // Only the old and the new target change, so only they are repainted.
    for (int k : { old, combo }) {
        if (k < 0 || k >= (int)m.grid.combos.size()) continue;
        RECT r = m.grid.combos[k].actual;
        OffsetRect(&r, -m.work.left, -m.work.top);
        InvalidateRect(s_overlay, &r, FALSE);
    }
}
// Which press toggles the zone display during this drag. In a normal drag that is the right
// button, as always. In an Alt+drag the drag button can be any of the three, so the OTHER
// button toggles - the one not held down to drag. For a left-button drag that is the right
// button (as before); for a right-button drag (swapped mouse buttons) it is the left button,
// which used to do nothing at all, so those drags could never pick a zone.
bool TogglePress(WPARAM wp) {
    if (!WinMoveActive()) return wp == WM_RBUTTONDOWN;  // a native drag: the right button
    UINT start = WinMoveStartVk();
    if (wp == WM_RBUTTONDOWN) return start != VK_RBUTTON;
    if (wp == WM_LBUTTONDOWN) return start == VK_RBUTTON;
    return false;
}
bool ToggleRelease(WPARAM wp) {
    if (!WinMoveActive()) return wp == WM_RBUTTONUP;
    UINT start = WinMoveStartVk();
    if (wp == WM_RBUTTONUP) return start != VK_RBUTTON;
    if (wp == WM_LBUTTONUP) return start == VK_RBUTTON;
    return false;
}

LRESULT CALLBACK MouseProc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && s_drag) {
        auto* m = (MSLLHOOKSTRUCT*)lp;
        if (TogglePress(wp)) {
            // The toggle button is ours during a drag; the app and the move loop never see it.
            s_usedZones = true;
            s_zones = !s_zones;
            if (s_zones) Update(m->pt);
            else Hide();
            return 1;
        }
        if (ToggleRelease(wp)) {
            // An Alt+drag started with the button that just came up needs this release:
            // WinMoveMouse ends the move on it and the drop snaps. Pass it on; otherwise the
            // release stays swallowed — the app and the move loop never see a stray button up.
            if (WinMoveActive() && WinMoveStartVk() == (UINT)(wp == WM_RBUTTONUP ? VK_RBUTTON : VK_LBUTTON))
                return CallNextHookEx(s_mouse, code, wp, lp);
            return 1;
        }
        if (wp == WM_MOUSEMOVE && s_zones) Update(m->pt);
    }
    return CallNextHookEx(s_mouse, code, wp, lp);
}

void Stop() {
    if (s_mouse) UnhookWindowsHookEx(s_mouse);
    s_mouse = nullptr;
    s_drag = nullptr;
    s_zones = false;
    s_usedZones = false;
    s_cancelled = false;
    Hide();
}

}  // namespace

int SnapReach(const MonCtx& m) {
    if (!g_cfg.snapArea) return 0;
    UINT dx = 96, dy = 96;
    GetDpiForMonitor(m.h, MDT_EFFECTIVE_DPI, &dx, &dy);
    return MulDiv(g_cfg.snapAreaPx, (int)dx, 96);
}

void DragSnapInit(HINSTANCE inst, std::function<void(HWND, const MonCtx&, int)> onSnap, HWND placeWnd) {
    s_inst = inst;
    s_placeWnd = placeWnd;
    s_onSnap = std::move(onSnap);
    s_overlayReady = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    CloseHandle(CreateThread(nullptr, 0, OverlayThread, nullptr, 0, nullptr));
    WaitForSingleObject(s_overlayReady, 5000);
}

void DragSnapStart(HWND w) {
    Stop();
    if (!g_cfg.dragSnap && !g_cfg.snapOnRelease) return;
    if (!IsSnappable(w, g_cfg.excluded)) {
        CrashLog(L"dragsnap: hwnd=%p is not snappable", w);
        return;
    }
    s_drag = w;
    s_usedZones = false;
    s_cancelled = false;
    // The mouse hook is only needed for the right-click zone picker; a plain release is
    // handled by EVENT_SYSTEM_MOVESIZEEND alone.
    if (g_cfg.dragSnap) {
        s_mouse = SetWindowsHookExW(WH_MOUSE_LL, MouseProc, s_inst, 0);
        if (!s_mouse) CrashLog(L"dragsnap: mouse hook failed, error %lu", GetLastError());
    }
}

void DragSnapCancel() {
    if (s_drag) s_cancelled = true;
}

void DragSnapReload() {
    // A layout reload can reorder or empty the monitors under a running drag. Drop the stale
    // target so the drop cannot snap into a zone that is no longer there; the next right-click
    // shows the zones again, resolved against the new layout.
    if (!s_drag) return;
    s_zones = false;
    s_mon = SIZE_MAX;
    s_combo = -1;
    Hide();
}

void DragSnapTest(HWND w, POINT p, bool keepOpen) {
    if (w != s_drag) DragSnapStart(w);
    if (w != s_drag) return;
    s_zones = true;
    Update(p);
    if (!keepOpen) DragSnapEnd(w);
}

void DragSnapReleaseTest(HWND w) {
    DragSnapStart(w);
    if (w == s_drag) DragSnapEnd(w);
}

// Index of the monitor under h that has a usable layout, or SIZE_MAX.
static size_t MonitorWithLayout(HMONITOR h) {
    for (size_t i = 0; i < g_mons.size(); ++i)
        if (g_mons[i].h == h && g_mons[i].ok && !g_mons[i].grid.combos.empty()) return i;
    return SIZE_MAX;
}

// The single zone a released window should take: the one it overlaps most, or the nearest
// one to its centre when it was dropped outside every zone. Only used as a fallback when the
// pointer is not over a monitor with a layout.
static int ClosestZone(const ComboGrid& g, const RECT& r) {
    int best = -1;
    long long bestArea = 0;
    for (int k = 0; k < (int)g.combos.size(); ++k) {
        const Combo& c = g.combos[k];
        if (c.zones.size() != 1) continue;
        RECT isect;
        if (!IntersectRect(&isect, &r, &c.actual)) continue;
        long long area = (long long)(isect.right - isect.left) * (isect.bottom - isect.top);
        if (area > bestArea) {
            bestArea = area;
            best = k;
        }
    }
    if (best >= 0) return best;
    POINT center{ (r.left + r.right) / 2, (r.top + r.bottom) / 2 };
    return ZoneComboAt(g, center);
}

// The drop decision: does the drop of w snap, and into which combination? cur is the pointer
// at the drop (the hook's own release point for an Alt+drag: inside a low-level hook
// GetCursorPos still reports the previous sample, which is how a fast drop could pick the
// zone next door, or none at all). Reads the drag state only.
static bool Decide(HWND w, POINT cur, size_t& mon, int& combo) {
    bool snap = s_zones && s_mon < g_mons.size() && s_combo >= 0 && !s_cancelled;
    size_t m = s_mon;
    int c = s_combo;
    if (!snap && g_cfg.snapOnRelease && !s_zones && !s_usedZones && !s_cancelled) {
        // A plain drop: the zone under the pointer — where the title bar was dragged to — decides,
        // not how much of the window body hangs over a neighbour. So the window always lands in the
        // zone the user pointed at, as soon as the title bar is in it; a gap or corner still takes
        // both / all four zones, exactly like the right-button picker.
        size_t pm = MonitorWithLayout(MonitorFromPoint(cur, MONITOR_DEFAULTTONEAREST));
        int k = -1;
        if (pm != SIZE_MAX) {
            k = ComboAtPoint(g_mons[pm].grid, cur, g_mons[pm].spacing + SnapReach(g_mons[pm]));
        } else {
            // The pointer is over a monitor without a layout: fall back to the window's own monitor.
            pm = MonitorWithLayout(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST));
            if (pm != SIZE_MAX) k = ClosestZone(g_mons[pm].grid, VisualRect(w));
        }
        if (k >= 0) {
            m = pm;
            c = k;
            snap = true;
        }
    }
    if (s_zones && !snap)
        CrashLog(L"dragsnap: drop without snap: mon=%d combo=%d cancelled=%d", (int)s_mon, s_combo, s_cancelled);
    mon = m;
    combo = c;
    return snap;
}

void DragSnapEnd(HWND w) {
    if (w != s_drag) return;
    POINT cur;
    GetCursorPos(&cur);
    size_t mon = 0;
    int combo = -1;
    bool snap = Decide(w, cur, mon, combo);
    Stop();
    if (snap && s_onSnap) s_onSnap(w, g_mons[mon], combo);
}

bool DragSnapEndSplit(HWND w, POINT pt, size_t& mon, int& combo) {
    if (w != s_drag) return false;
    // The zone picker follows the pointer right up to the release: the last mouse move can be
    // a few pixels behind where the button came up (a whole zone, on a fast flick).
    if (s_zones) Update(pt);
    bool snap = Decide(w, pt, mon, combo);
    Stop();
    // A placement needs the place window to be posted to (winmove posts it once the final
    // position has landed). Without one the drop cannot snap, so say so.
    return snap && s_onSnap && s_placeWnd;
}

void DragSnapPostPlace(HWND w, size_t mon, int combo) {
    if (!s_placeWnd) return;
    // Posted, never run inline: this may be called from the mover thread, and the placement
    // itself (a cross-process SetWindowPos, the flash, the bookkeeping) belongs on the main
    // thread's message loop.
    auto* p = new SnapPlace{ w, mon, combo };
    if (!PostMessageW(s_placeWnd, WM_TES_SNAP_PLACE, 0, (LPARAM)p)) delete p;
}
