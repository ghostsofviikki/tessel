#include "gapdrag.h"
#include "app.h"
#include "editor.h"
#include "snap.h"
#include <dwmapi.h>
#include <climits>
#include <mutex>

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

// ---------- preview thread ----------
// While dragging, only Tessel's own small windows move: outlines show where each window will go,
// plus the divider bar. Resizing other apps live holds the window manager's lock for milliseconds
// per window (which stalls the pointer for everyone) and shows half-painted frames, so the real
// windows are resized once, on release. Each outline is four thin edge windows: moving and resizing
// those is cheap, unlike a zone-sized layered window that DWM recomposites on every resize. A worker
// thread owns them, so the main thread, which runs the mouse hook, never waits for them.

struct Frame {
    std::vector<RECT> outlines;        // empty hides them
    int edge = 4;                      // outline thickness in px
    RECT bars[2]{};
    bool barOn[2]{};
    BYTE alpha = kDragAlpha;
};

std::mutex s_mu;
Frame s_frame;
bool s_frameQueued;
// Signals a new frame. A kernel event rather than PostMessage, which takes the window manager's lock.
HANDLE s_frameEvent;
HANDLE s_moverReady;
HINSTANCE s_inst;
HWND s_bars[2];                // owned by the worker
std::vector<HWND> s_edges;     // owned by the worker, created as needed (4 per outline)
BYTE s_barAlpha[2] = { 0, 0 };

void Submit(Frame f) {
    {
        std::lock_guard<std::mutex> lock(s_mu);
        s_frame = std::move(f);  // only the newest frame matters
        s_frameQueued = true;
    }
    SetEvent(s_frameEvent);
}

// Bars and outline edges: a solid fill in the zone color.
LRESULT CALLBACK SolidProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND) {
        RECT r;
        GetClientRect(w, &r);
        SetDCBrushColor((HDC)wp, g_cfg.overlayColor);
        FillRect((HDC)wp, &r, (HBRUSH)GetStockObject(DC_BRUSH));
        return 1;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

HWND MakeSolid(BYTE alpha) {
    HWND w = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Tessel.GapSolid", L"",
                             WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, s_inst, nullptr);
    SetLayeredWindowAttributes(w, 0, alpha, LWA_ALPHA);
    return w;
}

void TakeFrame() {
    Frame f;
    {
        std::lock_guard<std::mutex> lock(s_mu);
        if (!s_frameQueued) return;
        f = std::move(s_frame);
        s_frame = Frame{};
        s_frameQueued = false;
    }
    for (int i = 0; i < 2; ++i)
        if (f.barOn[i] && s_barAlpha[i] != f.alpha) {
            SetLayeredWindowAttributes(s_bars[i], 0, f.alpha, LWA_ALPHA);
            s_barAlpha[i] = f.alpha;
        }
    std::vector<RECT> edges;
    for (const RECT& r : f.outlines) {
        int e = f.edge;
        edges.push_back(RECT{ r.left, r.top, r.right, r.top + e });          // top
        edges.push_back(RECT{ r.left, r.bottom - e, r.right, r.bottom });    // bottom
        edges.push_back(RECT{ r.left, r.top + e, r.left + e, r.bottom - e }); // left
        edges.push_back(RECT{ r.right - e, r.top + e, r.right, r.bottom - e });// right
    }
    while (s_edges.size() < edges.size()) s_edges.push_back(MakeSolid(kDragAlpha));
    // Everything moves in one step, so outlines and bar never drift apart.
    HDWP dwp = BeginDeferWindowPos((int)s_edges.size() + 2);
    const UINT show = SWP_NOACTIVATE | SWP_SHOWWINDOW, hide = SWP_NOACTIVATE | SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER;
    auto place = [&](HWND w, bool on, const RECT& r) {
        if (!dwp) return;
        if (on) dwp = DeferWindowPos(dwp, w, HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top, show);
        else if (IsWindowVisible(w)) dwp = DeferWindowPos(dwp, w, nullptr, 0, 0, 0, 0, hide);
    };
    for (size_t i = 0; i < s_edges.size(); ++i) place(s_edges[i], i < edges.size(), i < edges.size() ? edges[i] : RECT{});
    for (int i = 0; i < 2; ++i) place(s_bars[i], f.barOn[i], f.bars[i]);
    if (dwp) EndDeferWindowPos(dwp);
}

DWORD WINAPI MoverThread(LPVOID) {
    WNDCLASSW sc{};
    sc.lpfnWndProc = SolidProc;
    sc.hInstance = s_inst;
    sc.lpszClassName = L"Tessel.GapSolid";
    RegisterClassW(&sc);
    for (HWND& b : s_bars) b = MakeSolid(kDragAlpha);
    SetEvent(s_moverReady);
    for (;;) {
        DWORD r = MsgWaitForMultipleObjects(1, &s_frameEvent, FALSE, INFINITE, QS_ALLINPUT);
        if (r == WAIT_OBJECT_0) TakeFrame();  // auto-reset event: one wake per burst of frames
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) return 0;
            DispatchMessageW(&m);
        }
    }
}
// ---------- main thread ----------

HHOOK s_hook;
HWND s_msg;         // main thread's message-only window: the hook posts here and returns at once
bool s_active, s_movePending, s_hoverPending, s_eatRightUp;
Grab s_drag;        // while s_active
GridInfo s_grid;    // s_drag.grid with the divider moved
POINT s_offset;     // press point minus divider position, so the line doesn't jump to the pointer
POINT s_last;
bool s_hovering;    // faint bar shown over a grabbable gap
GapHit s_shown;     // which dividers it shows
// The snapped windows of the monitor under the pointer, collected when the pointer reaches a divider
// and reused on every move along it and by a press, so neither runs EnumWindows each time.
// What is visible where: the visible top-level windows front to back, with their visible frames.
struct Shown { HWND w; RECT r; };
struct Snapshot { std::vector<Tracked> wins; std::vector<Shown> shown; };
struct HoverCache { bool valid = false; size_t mon = SIZE_MAX; GapHit hit; ULONGLONG at = 0; Snapshot snap; };
HoverCache s_cache;
constexpr ULONGLONG kCacheMs = 1000;  // pick up windows snapped or moved while the pointer rests on a divider

struct EnumCtx { const MonCtx* m; Snapshot* out; };

bool Track(HWND w, const MonCtx& m, Tracked& t) {
    int k = CurrentCombo(w, m);
    if (k < 0) return false;
    RECT wr, vr = VisualRect(w);
    GetWindowRect(w, &wr);
    t = Tracked{ w, m.grid.combos[k].x, m.grid.combos[k].y, RECT{ vr.left - wr.left, vr.top - wr.top, wr.right - vr.right, wr.bottom - vr.bottom } };
    return true;
}

// EnumWindows goes front to back, so "shown" comes out in z-order.
BOOL CALLBACK CollectProc(HWND w, LPARAM lp) {
    auto* c = (EnumCtx*)lp;
    if (!IsWindowVisible(w) || IsIconic(w)) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    BOOL cloaked = FALSE;
    DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    // Tessel's own bars and outlines, and click-through overlays, don't hide anything you can click.
    if (cloaked || pid == GetCurrentProcessId() || (GetWindowLongW(w, GWL_EXSTYLE) & WS_EX_TRANSPARENT)) return TRUE;
    RECT v = VisualRect(w), on;
    if (!IntersectRect(&on, &v, &c->m->work)) return TRUE;
    c->out->shown.push_back(Shown{ w, v });
    if (IsZoomed(w) || !IsSnappable(w, g_cfg.excluded) || MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST) != c->m->h) return TRUE;
    Tracked t;
    if (Track(w, *c->m, t)) c->out->wins.push_back(t);
    return TRUE;
}

Snapshot Collect(size_t mi) {
    Snapshot s;
    EnumCtx ctx{ &g_mons[mi], &s };
    EnumWindows(CollectProc, (LPARAM)&ctx);
    return s;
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

// The dividers of hit where the pointer is in a gap you can actually see between two snapped
// windows: a snapped window is what shows just beside the gap on both sides, and no snapped window
// (one spanning the divider, or overflowing its zone) covers the pointer. A window behind the tiles
// that shows through the gap doesn't matter; one in front of them hides the tiles beside the gap.
GapHit VisibleHit(const MonCtx& m, const GridInfo& grid, const Snapshot& s, POINT p, GapHit hit) {
    auto tracked = [&](HWND w) {
        for (auto& t : s.wins)
            if (t.w == w) return true;
        return false;
    };
    // The window you see at q, as its front-to-back position: the frontmost whose visible frame
    // contains it. Invisible resize borders reaching into the gap don't count.
    auto shownAt = [&](POINT q) -> int {
        for (int i = 0; i < (int)s.shown.size(); ++i)
            if (PtInRect(&s.shown[i].r, q)) return i;
        return INT_MAX;  // nothing: as far back as it gets
    };
    int atPointer = shownAt(p);
    // A visible gap: two different snapped windows are what you see on either side, and what you
    // see at the pointer is behind both of them, i.e. seen through the gap. A window spanning the
    // line is the same on both sides or in front at the pointer; a floating one is in front.
    auto gapBetween = [&](POINT q1, POINT q2) {
        int a = shownAt(q1), b = shownAt(q2);
        if (a == INT_MAX || b == INT_MAX || a == b) return false;
        if (!tracked(s.shown[a].w) || !tracked(s.shown[b].w)) return false;
        return atPointer > a && atPointer > b;
    };
    int d = m.spacing / 2 + std::max(2, m.spacing / 4);  // probe distance into each side, past the gap
    GapHit out;
    if (hit.col) {
        RECT g = DividerRect(grid, m.work, m.spacing, true, hit.col);
        for (int y : { p.y, p.y - m.spacing, p.y + m.spacing })  // at a corner the row gap is at p.y itself
            if (gapBetween(POINT{ g.left - d, y }, POINT{ g.right + d, y })) { out.col = hit.col; break; }
    }
    if (hit.row) {
        RECT g = DividerRect(grid, m.work, m.spacing, false, hit.row);
        for (int x : { p.x, p.x - m.spacing, p.x + m.spacing })
            if (gapBetween(POINT{ x, g.top - d }, POINT{ x, g.bottom + d })) { out.row = hit.row; break; }
    }
    return out;
}

void ShowBars(size_t mi, const GridInfo& grid, GapHit hit, BYTE alpha, Frame f = Frame{}) {
    const MonCtx& m = g_mons[mi];
    f.alpha = alpha;
    for (int i = 0; i < 2; ++i) {
        int idx = i == 0 ? hit.col : hit.row;
        f.barOn[i] = idx != 0;
        if (idx) f.bars[i] = DividerRect(grid, m.work, m.spacing, i == 0, idx);
    }
    Submit(std::move(f));
}

void HideBars(Frame f = Frame{}) {
    f.barOn[0] = f.barOn[1] = false;
    Submit(std::move(f));
}

void HideHover() {
    if (s_hovering && !s_active) HideBars();
    s_hovering = false;
    s_shown = GapHit{};
}

void ClearHover() {
    HideHover();
    s_cache = HoverCache{};
}

// The snapped windows for this divider: from the cache when the pointer is still on it.
const Snapshot& WindowsFor(size_t mi, GapHit hit) {
    ULONGLONG now = GetTickCount64();
    if (!s_cache.valid || s_cache.mon != mi || s_cache.hit.col != hit.col || s_cache.hit.row != hit.row || now - s_cache.at > kCacheMs)
        s_cache = HoverCache{ true, mi, hit, now, Collect(mi) };
    return s_cache.snap;
}

// Faint bar while the pointer is over a gap that a press would grab.
void Hover(POINT p) {
    if (s_active) return;
    bool buttons = (GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000;
    size_t mi;
    GapHit hit;
    const CustomLayout* layout = nullptr;
    if (buttons || !QuickHit(p, mi, hit, layout)) { ClearHover(); return; }
    const Snapshot& snap = WindowsFor(mi, hit);
    GapHit vis = snap.wins.empty() ? GapHit{} : VisibleHit(g_mons[mi], layout->grid, snap, p, hit);
    if (!vis.col && !vis.row) { HideHover(); return; }
    if (s_hovering && vis.col == s_shown.col && vis.row == s_shown.row) return;
    s_hovering = true;
    s_shown = vis;
    ShowBars(mi, layout->grid, vis, kHoverAlpha);
}

struct Placement { HWND w; RECT r; };  // visible frame rect; PlaceWindow adds the invisible borders

// Where each tracked window goes on s_grid (its zone combination's rect).
std::vector<Placement> Layout() {
    std::vector<Placement> out;
    const MonCtx& m = g_mons[s_drag.mon];
    ComboGrid g = BuildCombos(GridZones(s_grid, m.work, m.spacing), g_cfg.maxSpan);
    for (auto& t : s_drag.wins) {
        int k = FindCombo(g, t.x, t.y);
        if (k >= 0) out.push_back(Placement{ t.w, g.combos[k].actual });
    }
    return out;
}

std::vector<RECT> Outlines() {
    std::vector<RECT> out;
    for (auto& p : Layout()) out.push_back(p.r);
    return out;
}

// Called from the mouse hook on a left press: must be quick. When the pointer got here by moving
// (the usual case) the snapped windows are already cached, so no EnumWindows runs in the hook.
bool Begin(POINT p) {
    if (s_active) return false;
    size_t mi;
    GapHit hit;
    const CustomLayout* layout = nullptr;
    if (!QuickHit(p, mi, hit, layout)) return false;
    // Cached windows may have moved since; keep the ones still in their zones.
    const Snapshot& snap = WindowsFor(mi, hit);
    std::vector<Tracked> wins;
    for (auto& t : snap.wins) {
        Tracked now;
        if (IsWindow(t.w) && !IsZoomed(t.w) && Track(t.w, g_mons[mi], now)) wins.push_back(now);
    }
    if (wins.empty()) return false;
    GapHit vis = VisibleHit(g_mons[mi], layout->grid, snap, p, hit);
    if (!vis.col && !vis.row) return false;  // no visible gap between windows here: an ordinary click
    Grab g{ mi, vis, layout->grid, std::move(wins) };
    const MonCtx& m = g_mons[g.mon];
    s_offset = POINT{ 0, 0 };
    if (g.hit.col) { RECT r = DividerRect(g.grid, m.work, m.spacing, true, g.hit.col); s_offset.x = p.x - (r.left + r.right) / 2; }
    if (g.hit.row) { RECT r = DividerRect(g.grid, m.work, m.spacing, false, g.hit.row); s_offset.y = p.y - (r.top + r.bottom) / 2; }
    s_drag = std::move(g);
    s_grid = s_drag.grid;
    s_active = true;
    s_hovering = false;
    s_shown = GapHit{};
    s_last = p;
    ShowBars(s_drag.mon, s_grid, s_drag.hit, kDragAlpha);
    return true;
}

// Only the outlines and the bar follow the pointer; the windows stay put until release.
void Move(POINT p) {
    if (!s_active) return;
    s_grid = s_drag.grid;
    MoveDivider(s_grid, s_drag.hit, g_mons[s_drag.mon].work, POINT{ p.x - s_offset.x, p.y - s_offset.y });
    Frame f;
    f.outlines = Outlines();
    f.edge = std::max(3, g_mons[s_drag.mon].spacing / 3);  // scales with the gap, so with DPI too
    ShowBars(s_drag.mon, s_grid, s_drag.hit, kDragAlpha, std::move(f));
}

void Finish(bool cancel) {
    if (!s_active) return;
    s_active = false;
    bool changed = !cancel && !SameGrid(s_grid, s_drag.grid);
    HideBars();  // outlines and bar go away; a cancelled drag never moved the windows
    // One resize per window, one after another, here: then the layout save finds every window
    // already in its new zone and doesn't move it again. (Two resizes racing each other, from
    // the worker and from the save, left some apps drawing their content offset in the frame.)
    if (changed)
        for (auto& p : Layout())
            if (IsWindow(p.w)) PlaceWindow(p.w, p.r);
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

LRESULT CALLBACK MsgProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_GAP_MOVE:
        s_movePending = false;  // coalesced: only the latest position is used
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
    WNDCLASSW mc{};
    mc.lpfnWndProc = MsgProc;
    mc.hInstance = inst;
    mc.lpszClassName = L"Tessel.GapDragMsg";
    RegisterClassW(&mc);
    s_msg = CreateWindowExW(0, mc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, inst, nullptr);
    s_moverReady = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    s_frameEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    s_inst = inst;
    CloseHandle(CreateThread(nullptr, 0, MoverThread, nullptr, 0, nullptr));
    WaitForSingleObject(s_moverReady, 5000);
    // Always on: a press in a gap starts a drag, and moves update the hover bar (coalesced, off the hook).
    s_hook = SetWindowsHookExW(WH_MOUSE_LL, MouseProc, inst, 0);
}

void GapDragShutdown() {
    if (s_hook) UnhookWindowsHookEx(s_hook);
    s_hook = nullptr;
}

bool GapDragActive() { return s_active; }

void GapDragCancel() { Finish(true); }

int GapDragTest(int phase, POINT p) {
    switch (phase) {
    case 0: return Begin(p);
    case 1: Move(p); break;
    case 2: Move(p); Finish(false); break;
    case 3: Finish(true); break;
    case 4: Hover(p); return s_hovering;
    case 5: return IsWindowVisible(s_bars[0]) || IsWindowVisible(s_bars[1]);
    case 7: {  // TEMP diagnostic: snapshot at p
        size_t mi;
        GapHit hit;
        const CustomLayout* layout = nullptr;
        if (!QuickHit(p, mi, hit, layout)) return -1;
        s_cache = HoverCache{};
        const Snapshot& snap = WindowsFor(mi, hit);
        GapHit vis = VisibleHit(g_mons[mi], layout->grid, snap, p, hit);
        return (int)snap.wins.size() | (int)snap.shown.size() << 8 | (vis.col ? 1 : 0) << 16 | (vis.row ? 1 : 0) << 17 | (hit.col ? 1 : 0) << 18;
    }    }
    return s_active;
}
