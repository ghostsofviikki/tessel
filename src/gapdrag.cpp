#include "gapdrag.h"
#include "app.h"
#include "editor.h"
#include "snap.h"

namespace {

constexpr UINT WM_GAP_MOVE = WM_APP + 1, WM_GAP_END = WM_APP + 2;

struct Tracked {
    HWND w;
    Span x, y;      // cells of its combination; the grid shape doesn't change while dragging
    RECT margins;   // window rect minus visible frame (invisible resize borders)
};

HINSTANCE s_inst;
HHOOK s_hook;
HWND s_msg;         // message-only window: the hook posts here and returns at once
HWND s_bars[2];     // highlight over the dragged column / row divider
bool s_active, s_movePending, s_eatRightUp;
size_t s_mon;
GapHit s_hit;
GridInfo s_start, s_grid;
std::vector<Tracked> s_wins;
POINT s_last;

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

void ShowBars() {
    const MonCtx& m = g_mons[s_mon];
    for (int i = 0; i < 2; ++i) {
        int idx = i == 0 ? s_hit.col : s_hit.row;
        if (!idx) { ShowWindow(s_bars[i], SW_HIDE); continue; }
        RECT r = DividerRect(s_grid, m.work, m.spacing, i == 0, idx);
        SetWindowPos(s_bars[i], HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(s_bars[i], nullptr, TRUE);  // picks up a changed zone color
    }
}

// Lays the tracked windows out on s_grid. Async while dragging so a slow app can't stall the mouse.
void Apply(bool async) {
    const MonCtx& m = g_mons[s_mon];
    ComboGrid g = BuildCombos(GridZones(s_grid, m.work, m.spacing), g_cfg.maxSpan);
    for (auto& t : s_wins) {
        int k = FindCombo(g, t.x, t.y);
        if (k < 0 || !IsWindow(t.w)) continue;
        const RECT& a = g.combos[k].actual;
        if (!async) { PlaceWindow(t.w, a); continue; }
        SetWindowPos(t.w, nullptr, a.left - t.margins.left, a.top - t.margins.top, (a.right - a.left) + t.margins.left + t.margins.right,
                     (a.bottom - a.top) + t.margins.top + t.margins.bottom,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS);
    }
    ShowBars();
}

// Starts a drag if p is in the gap of a grid layout with snapped windows and nothing else is there.
bool Begin(POINT p) {
    if (!g_cfg.enabled || !g_cfg.gapDrag || s_active || EditorOpen()) return false;
    HMONITOR h = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    size_t mi = SIZE_MAX;
    for (size_t i = 0; i < g_mons.size(); ++i)
        if (g_mons[i].h == h) mi = i;
    if (mi == SIZE_MAX || !g_mons[mi].ok || g_mons[mi].spacing <= 0) return false;
    const MonCtx& m = g_mons[mi];
    const CustomLayout* layout = AppliedCustom(m);
    if (!layout || !layout->isGrid) return false;
    GapHit hit = HitGap(layout->grid, m.work, m.spacing, p);
    if (!hit.col && !hit.row) return false;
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
    s_active = true;
    s_mon = mi;
    s_hit = hit;
    s_start = s_grid = layout->grid;
    s_wins = std::move(wins);
    s_last = p;
    ShowBars();
    return true;
}

void Move(POINT p) {
    if (!s_active) return;
    s_grid = s_start;
    MoveDivider(s_grid, s_hit, g_mons[s_mon].work, p);
    Apply(true);
}

void Finish(bool cancel) {
    if (!s_active) return;
    s_active = false;
    for (HWND b : s_bars) ShowWindow(b, SW_HIDE);
    if (cancel) s_grid = s_start;
    Apply(false);  // final, exact placement
    if (!cancel && !SameGrid(s_grid, s_start)) SaveLayoutGrid(s_mon, s_grid);
    s_wins.clear();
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
    if (msg == WM_GAP_MOVE) {
        s_movePending = false;  // coalesced: only the latest position is applied
        Move(s_last);
        return 0;
    }
    if (msg == WM_GAP_END) {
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
    for (HWND& b : s_bars) {
        b = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, bc.lpszClassName, L"",
                            WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
        SetLayeredWindowAttributes(b, 0, 220, LWA_ALPHA);
    }
    // Always on, but it only does work on a left press, and only while a gap drag runs after that.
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
    }
    return s_active;
}
