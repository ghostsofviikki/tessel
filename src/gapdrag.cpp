#include "gapdrag.h"
#include "app.h"
#include "editor.h"
#include "snap.h"

namespace {

constexpr UINT WM_GAP_MOVE = WM_APP + 1, WM_GAP_END = WM_APP + 2, WM_GAP_HOVER = WM_APP + 3;
constexpr BYTE kHoverAlpha = 110, kDragAlpha = 230;  // faint bar = "you can grab here", solid = dragging

struct Tracked {
    HWND w;
    Span x, y;      // cells of its combination; the grid shape doesn't change while dragging
    RECT margins;   // window rect minus visible frame (invisible resize borders)
};

// Everything needed to drag one divider (or two, at a four-zone corner).
struct Grab {
    size_t mon = SIZE_MAX;
    GapHit hit;
    GridInfo grid;
    std::vector<Tracked> wins;
};

HINSTANCE s_inst;
HHOOK s_hook;
HWND s_msg;         // message-only window: the hook posts here and returns at once
HWND s_bars[2];     // highlight over the column / row divider
bool s_active, s_movePending, s_hoverPending, s_eatRightUp;
Grab s_drag;        // while s_active
GridInfo s_grid;    // s_drag.grid with the divider moved
POINT s_offset;     // press point minus divider position, so the line doesn't jump to the pointer
POINT s_last;
bool s_hovering;    // faint bar shown over a grabbable gap
size_t s_hoverMon = SIZE_MAX;
GapHit s_hoverHit;

bool IsDesktop(HWND w) {
    wchar_t cls[32];
    GetClassNameW(w, cls, 32);
    return wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0;
}

// EnumWindows goes front to back, so the order tells which windows are on top.
struct EnumCtx { const MonCtx* m; std::vector<Tracked>* out; HWND under; int order = 0, underOrder = -1, firstTracked = -1; };

BOOL CALLBACK CollectProc(HWND w, LPARAM lp) {
    auto* c = (EnumCtx*)lp;
    int order = c->order++;
    if (w == c->under) c->underOrder = order;
    if (IsZoomed(w) || !IsSnappable(w, g_cfg.excluded) || MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST) != c->m->h) return TRUE;
    int k = CurrentCombo(w, *c->m);
    if (k < 0) return TRUE;
    RECT wr, vr = VisualRect(w);
    GetWindowRect(w, &wr);
    if (c->firstTracked < 0) c->firstTracked = order;
    c->out->push_back(Tracked{ w, c->m->grid.combos[k].x, c->m->grid.combos[k].y,
                               RECT{ vr.left - wr.left, vr.top - wr.top, wr.right - vr.right, wr.bottom - vr.bottom } });
    return TRUE;
}

// Cheap part: is p in a gap of a draggable grid layout at all?
bool QuickHit(POINT p, size_t& mi, GapHit& hit, const CustomLayout*& layout) {
    if (!g_cfg.enabled || !g_cfg.gapDrag || EditorOpen()) return false;
    HMONITOR h = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    mi = SIZE_MAX;
    for (size_t i = 0; i < g_mons.size(); ++i)
        if (g_mons[i].h == h) mi = i;
    if (mi == SIZE_MAX || !g_mons[mi].ok || g_mons[mi].spacing <= 0) return false;
    layout = AppliedCustom(g_mons[mi]);
    if (!layout || !layout->isGrid) return false;
    hit = HitGap(layout->grid, g_mons[mi].work, g_mons[mi].spacing, p);
    return hit.col || hit.row;
}

// Full check: a gap with snapped windows on this monitor, and nothing in front covering the point.
bool FindGrab(POINT p, Grab& out) {
    size_t mi;
    GapHit hit;
    const CustomLayout* layout = nullptr;
    if (!QuickHit(p, mi, hit, layout)) return false;
    const MonCtx& m = g_mons[mi];
    HWND under = GetAncestor(WindowFromPoint(p), GA_ROOT);
    std::vector<Tracked> wins;
    EnumCtx ctx{ &m, &wins, under };
    EnumWindows(CollectProc, (LPARAM)&ctx);
    if (wins.empty()) return false;  // nothing snapped here: an ordinary desktop click
    // A window that visibly covers the point and sits in front of the snapped windows (floating
    // on top, or maximized over them) keeps the click. One behind them, seen through the gap,
    // doesn't; nor do the snapped windows' invisible resize borders reaching into the gap.
    if (under && !IsDesktop(under)) {
        RECT v = VisualRect(under);
        if (PtInRect(&v, p) && ctx.underOrder >= 0 && ctx.underOrder < ctx.firstTracked) return false;
    }
    out = Grab{ mi, hit, layout->grid, std::move(wins) };
    return true;
}

void HideBars() {
    for (HWND b : s_bars) ShowWindow(b, SW_HIDE);
}

void ShowBars(size_t mi, const GridInfo& grid, GapHit hit, BYTE alpha) {
    const MonCtx& m = g_mons[mi];
    for (int i = 0; i < 2; ++i) {
        int idx = i == 0 ? hit.col : hit.row;
        if (!idx) { ShowWindow(s_bars[i], SW_HIDE); continue; }
        RECT r = DividerRect(grid, m.work, m.spacing, i == 0, idx);
        SetLayeredWindowAttributes(s_bars[i], 0, alpha, LWA_ALPHA);
        SetWindowPos(s_bars[i], HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(s_bars[i], nullptr, TRUE);  // picks up a changed zone color
    }
}

void ClearHover() {
    if (s_hovering && !s_active) HideBars();
    s_hovering = false;
    s_hoverMon = SIZE_MAX;
    s_hoverHit = GapHit{};
}

// Faint bar while the pointer is over a gap that a press would grab.
void Hover(POINT p) {
    if (s_active) return;
    bool buttons = (GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000;
    size_t mi;
    GapHit hit;
    const CustomLayout* layout = nullptr;
    if (buttons || !QuickHit(p, mi, hit, layout)) { ClearHover(); return; }
    if (s_hovering && mi == s_hoverMon && hit.col == s_hoverHit.col && hit.row == s_hoverHit.row) return;
    Grab g;  // the full check only runs when the pointer reaches a new divider
    if (!FindGrab(p, g)) { ClearHover(); return; }
    s_hovering = true;
    s_hoverMon = mi;
    s_hoverHit = hit;
    ShowBars(mi, g.grid, hit, kHoverAlpha);
}

// Lays the tracked windows out on s_grid. Async while dragging so a slow app can't stall the mouse.
void Apply(bool async) {
    const MonCtx& m = g_mons[s_drag.mon];
    ComboGrid g = BuildCombos(GridZones(s_grid, m.work, m.spacing), g_cfg.maxSpan);
    for (auto& t : s_drag.wins) {
        int k = FindCombo(g, t.x, t.y);
        if (k < 0 || !IsWindow(t.w)) continue;
        const RECT& a = g.combos[k].actual;
        if (!async) { PlaceWindow(t.w, a); continue; }
        SetWindowPos(t.w, nullptr, a.left - t.margins.left, a.top - t.margins.top, (a.right - a.left) + t.margins.left + t.margins.right,
                     (a.bottom - a.top) + t.margins.top + t.margins.bottom,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS);
    }
}

bool Begin(POINT p) {
    if (s_active) return false;
    Grab g;
    if (!FindGrab(p, g)) return false;
    const MonCtx& m = g_mons[g.mon];
    s_offset = POINT{ 0, 0 };
    if (g.hit.col) { RECT r = DividerRect(g.grid, m.work, m.spacing, true, g.hit.col); s_offset.x = p.x - (r.left + r.right) / 2; }
    if (g.hit.row) { RECT r = DividerRect(g.grid, m.work, m.spacing, false, g.hit.row); s_offset.y = p.y - (r.top + r.bottom) / 2; }
    s_drag = std::move(g);
    s_grid = s_drag.grid;
    s_active = true;
    s_hovering = false;
    s_last = p;
    ShowBars(s_drag.mon, s_grid, s_drag.hit, kDragAlpha);
    return true;
}

void Move(POINT p) {
    if (!s_active) return;
    s_grid = s_drag.grid;
    MoveDivider(s_grid, s_drag.hit, g_mons[s_drag.mon].work, POINT{ p.x - s_offset.x, p.y - s_offset.y });
    Apply(true);
    ShowBars(s_drag.mon, s_grid, s_drag.hit, kDragAlpha);
}

void Finish(bool cancel) {
    if (!s_active) return;
    s_active = false;
    HideBars();
    if (cancel) s_grid = s_drag.grid;
    Apply(false);  // final, exact placement
    bool changed = !cancel && !SameGrid(s_grid, s_drag.grid);
    size_t mon = s_drag.mon;
    GridInfo grid = s_grid;
    s_drag = Grab{};
    ClearHover();   // the next mouse move shows the faint bar again where the divider is now
    if (changed) SaveLayoutGrid(mon, grid);
}

LRESULT CALLBACK MouseProc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION) {
        auto* m = (MSLLHOOKSTRUCT*)lp;
        if (s_active) {
            if (wp == WM_MOUSEMOVE) {
                s_last = m->pt;
                if (!s_movePending) { s_movePending = true; PostMessageW(s_msg, WM_GAP_MOVE, 0, 0); }
            } else if (wp == WM_LBUTTONUP) {
                s_last = m->pt;
                PostMessageW(s_msg, WM_GAP_END, 0, 0);
                return 1;
            } else if (wp == WM_RBUTTONDOWN) {
                s_eatRightUp = true;
                PostMessageW(s_msg, WM_GAP_END, 1, 0);
                return 1;
            }
        } else if (wp == WM_RBUTTONUP && s_eatRightUp) {
            s_eatRightUp = false;
            return 1;
        } else if (wp == WM_LBUTTONDOWN && Begin(m->pt)) {
            return 1;  // the desktop never sees this press (or its release)
        } else if (wp == WM_MOUSEMOVE) {
            s_last = m->pt;
            if (!s_hoverPending) { s_hoverPending = true; PostMessageW(s_msg, WM_GAP_HOVER, 0, 0); }
        }
    }
    return CallNextHookEx(s_hook, code, wp, lp);
}

LRESULT CALLBACK BarProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND) {
        RECT r;
        GetClientRect(w, &r);
        SetDCBrushColor((HDC)wp, g_cfg.overlayColor);
        FillRect((HDC)wp, &r, (HBRUSH)GetStockObject(DC_BRUSH));
        return 1;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

LRESULT CALLBACK MsgProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_GAP_MOVE:
        s_movePending = false;  // coalesced: only the latest position is applied
        Move(s_last);
        return 0;
    case WM_GAP_HOVER:
        s_hoverPending = false;
        Hover(s_last);
        return 0;
    case WM_GAP_END:
        if (!wp) Move(s_last);
        Finish(wp != 0);
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

}  // namespace

void GapDragInit(HINSTANCE inst) {
    s_inst = inst;
    WNDCLASSW mc{};
    mc.lpfnWndProc = MsgProc;
    mc.hInstance = inst;
    mc.lpszClassName = L"Tessel.GapDragMsg";
    RegisterClassW(&mc);
    s_msg = CreateWindowExW(0, mc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, inst, nullptr);
    WNDCLASSW bc{};
    bc.lpfnWndProc = BarProc;
    bc.hInstance = inst;
    bc.lpszClassName = L"Tessel.GapBar";
    RegisterClassW(&bc);
    for (HWND& b : s_bars)
        b = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, bc.lpszClassName, L"",
                            WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    // Always on: a press in a gap starts a drag, and moves update the hover bar (coalesced, off the hook).
    s_hook = SetWindowsHookExW(WH_MOUSE_LL, MouseProc, inst, 0);
}

void GapDragShutdown() {
    if (s_hook) UnhookWindowsHookEx(s_hook);
    s_hook = nullptr;
}

bool GapDragActive() { return s_active; }

void GapDragCancel() { Finish(true); }

bool GapDragTest(int phase, POINT p) {
    switch (phase) {
    case 0: return Begin(p);
    case 1: Move(p); break;
    case 2: Move(p); Finish(false); break;
    case 3: Finish(true); break;
    case 4: Hover(p); return s_hovering;
    case 5: return IsWindowVisible(s_bars[0]) || IsWindowVisible(s_bars[1]);
    }
    return s_active;
}
