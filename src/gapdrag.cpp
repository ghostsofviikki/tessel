#include "gapdrag.h"
#include "app.h"
#include "editor.h"
#include "snap.h"
#include <map>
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

// ---------- mover thread ----------
// Moving windows and the bar costs several ms per step (even "async" SetWindowPos), and the mouse
// hook runs on the main thread, so doing it there stalls the pointer. A worker thread owns the bars
// and does all moves; the main thread only hands it the latest frame.

struct Placement { HWND w; RECT r; };  // full window rect
struct Frame {
    bool hasPlaces = false;            // false: bar-only update, keep any window moves still pending
    bool reset = false;                // a new drag starts: forget what was sent before
    std::vector<Placement> places;
    RECT bars[2]{};
    bool barOn[2]{};
    BYTE alpha = kDragAlpha;
};

constexpr UINT_PTR TIMER_RETRY = 1;
constexpr ULONGLONG kCatchUpMs = 120;  // give a slow app this long to apply a size before sending the next

std::mutex s_mu;
Frame s_frame;
bool s_frameQueued;
HWND s_mover;       // worker's message window (retry timer)
HWND s_bars[2];     // owned by the worker
HANDLE s_moverReady;
// Signals a new frame. A kernel event rather than PostMessage: posting takes the window manager's
// lock, which the worker holds while resizing windows, so the main thread (and the mouse hook) would wait.
HANDLE s_frameEvent;

// Worker-only state.
struct Sent { RECT r; ULONGLONG at; };
std::map<HWND, Sent> s_sent;
std::vector<Placement> s_pending;
BYTE s_barAlpha[2] = { 0, 0 };

void Submit(Frame f) {
    {
        std::lock_guard<std::mutex> lock(s_mu);
        if (s_frameQueued) {
            f.reset |= s_frame.reset;  // a newer frame replaces a queued one but keeps its "new drag"
            if (!f.hasPlaces && s_frame.hasPlaces) {  // don't drop window moves still queued
                f.hasPlaces = true;
                f.places = std::move(s_frame.places);
            }
        }
        s_frame = std::move(f);
        s_frameQueued = true;
    }
    SetEvent(s_frameEvent);
}

// Sends each window its newest size, but only once it has applied the previous one, so a slow
// app works on one resize at a time instead of a growing queue.
void Pump() {
    bool waiting = false;
    ULONGLONG now = GetTickCount64();
    for (auto& p : s_pending) {
        if (!IsWindow(p.w)) continue;
        auto it = s_sent.find(p.w);
        if (it != s_sent.end() && EqualRect(&it->second.r, &p.r)) continue;  // already sent
        if (it != s_sent.end()) {
            RECT cur;
            GetWindowRect(p.w, &cur);
            if (!EqualRect(&cur, &it->second.r) && now - it->second.at < kCatchUpMs) { waiting = true; continue; }
        }
        SetWindowPos(p.w, nullptr, p.r.left, p.r.top, p.r.right - p.r.left, p.r.bottom - p.r.top,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS);
        s_sent[p.w] = Sent{ p.r, now };
        waiting = true;  // check again shortly in case the next frame never comes
    }
    if (waiting) SetTimer(s_mover, TIMER_RETRY, 15, nullptr);
    else KillTimer(s_mover, TIMER_RETRY);
}

void ApplyBars(const Frame& f) {
    for (int i = 0; i < 2; ++i) {
        if (!f.barOn[i]) {
            if (IsWindowVisible(s_bars[i])) ShowWindow(s_bars[i], SW_HIDE);
            continue;
        }
        bool wasHidden = !IsWindowVisible(s_bars[i]);
        if (s_barAlpha[i] != f.alpha) {
            SetLayeredWindowAttributes(s_bars[i], 0, f.alpha, LWA_ALPHA);
            s_barAlpha[i] = f.alpha;
        }
        const RECT& r = f.bars[i];
        SetWindowPos(s_bars[i], HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        if (wasHidden) InvalidateRect(s_bars[i], nullptr, TRUE);  // picks up a changed zone color
    }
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

void TakeFrame() {
    Frame f;
    {
        std::lock_guard<std::mutex> lock(s_mu);
        if (!s_frameQueued) return;
        f = std::move(s_frame);
        s_frame = Frame{};
        s_frameQueued = false;
    }
    if (f.reset) s_sent.clear();
    if (f.hasPlaces) s_pending = std::move(f.places);
    ApplyBars(f);
    Pump();
}

LRESULT CALLBACK MoverProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TIMER && wp == TIMER_RETRY) {
        Pump();
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

DWORD WINAPI MoverThread(LPVOID inst) {
    WNDCLASSW mc{};
    mc.lpfnWndProc = MoverProc;
    mc.hInstance = (HINSTANCE)inst;
    mc.lpszClassName = L"Tessel.GapMover";
    RegisterClassW(&mc);
    s_mover = CreateWindowExW(0, mc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, (HINSTANCE)inst, nullptr);
    WNDCLASSW bc{};
    bc.lpfnWndProc = BarProc;
    bc.hInstance = (HINSTANCE)inst;
    bc.lpszClassName = L"Tessel.GapBar";
    RegisterClassW(&bc);
    for (HWND& b : s_bars)
        b = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, bc.lpszClassName, L"",
                            WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, (HINSTANCE)inst, nullptr);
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
Grab s_hoverGrab;   // the full check done when the bar appeared; reused by a press

bool IsDesktop(HWND w) {
    wchar_t cls[32];
    GetClassNameW(w, cls, 32);
    return wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0;
}

// EnumWindows goes front to back, so the order tells which windows are on top.
struct EnumCtx { const MonCtx* m; std::vector<Tracked>* out; HWND under; int order = 0, underOrder = -1, firstTracked = -1; };

bool Track(HWND w, const MonCtx& m, Tracked& t) {
    int k = CurrentCombo(w, m);
    if (k < 0) return false;
    RECT wr, vr = VisualRect(w);
    GetWindowRect(w, &wr);
    t = Tracked{ w, m.grid.combos[k].x, m.grid.combos[k].y, RECT{ vr.left - wr.left, vr.top - wr.top, wr.right - vr.right, wr.bottom - vr.bottom } };
    return true;
}

BOOL CALLBACK CollectProc(HWND w, LPARAM lp) {
    auto* c = (EnumCtx*)lp;
    int order = c->order++;
    if (w == c->under) c->underOrder = order;
    if (IsZoomed(w) || !IsSnappable(w, g_cfg.excluded) || MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST) != c->m->h) return TRUE;
    Tracked t;
    if (!Track(w, *c->m, t)) return TRUE;
    if (c->firstTracked < 0) c->firstTracked = order;
    c->out->push_back(t);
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

void ClearHover() {
    if (s_hovering && !s_active) HideBars();
    s_hovering = false;
    s_hoverGrab = Grab{};
}

// Faint bar while the pointer is over a gap that a press would grab.
void Hover(POINT p) {
    if (s_active) return;
    bool buttons = (GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000;
    size_t mi;
    GapHit hit;
    const CustomLayout* layout = nullptr;
    if (buttons || !QuickHit(p, mi, hit, layout)) { ClearHover(); return; }
    if (s_hovering && mi == s_hoverGrab.mon && hit.col == s_hoverGrab.hit.col && hit.row == s_hoverGrab.hit.row) return;
    Grab g;  // the full check only runs when the pointer reaches a new divider
    if (!FindGrab(p, g)) { ClearHover(); return; }
    s_hovering = true;
    ShowBars(mi, g.grid, hit, kHoverAlpha);
    s_hoverGrab = std::move(g);
}

// The tracked windows' full window rects for s_grid.
std::vector<Placement> Layout() {
    std::vector<Placement> out;
    const MonCtx& m = g_mons[s_drag.mon];
    ComboGrid g = BuildCombos(GridZones(s_grid, m.work, m.spacing), g_cfg.maxSpan);
    for (auto& t : s_drag.wins) {
        int k = FindCombo(g, t.x, t.y);
        if (k < 0) continue;
        const RECT& a = g.combos[k].actual;
        out.push_back(Placement{ t.w, RECT{ a.left - t.margins.left, a.top - t.margins.top, a.right + t.margins.right, a.bottom + t.margins.bottom } });
    }
    return out;
}

// Called from the mouse hook on a left press: must be quick. Reuses the hover check when the
// pointer got here by moving (the usual case); only a press without a hover runs the full check.
bool Begin(POINT p) {
    if (s_active) return false;
    Grab g;
    size_t mi;
    GapHit hit;
    const CustomLayout* layout = nullptr;
    if (s_hovering && QuickHit(p, mi, hit, layout) && mi == s_hoverGrab.mon && hit.col == s_hoverGrab.hit.col && hit.row == s_hoverGrab.hit.row) {
        g = s_hoverGrab;
        g.grid = layout->grid;
        // Windows may have moved since the hover started; keep the ones still in their zones.
        std::vector<Tracked> still;
        for (auto& t : g.wins) {
            Tracked now;
            if (IsWindow(t.w) && !IsZoomed(t.w) && Track(t.w, g_mons[mi], now)) still.push_back(now);
        }
        g.wins = std::move(still);
        if (g.wins.empty()) return false;
    } else if (!FindGrab(p, g)) {
        return false;
    }
    const MonCtx& m = g_mons[g.mon];
    s_offset = POINT{ 0, 0 };
    if (g.hit.col) { RECT r = DividerRect(g.grid, m.work, m.spacing, true, g.hit.col); s_offset.x = p.x - (r.left + r.right) / 2; }
    if (g.hit.row) { RECT r = DividerRect(g.grid, m.work, m.spacing, false, g.hit.row); s_offset.y = p.y - (r.top + r.bottom) / 2; }
    s_drag = std::move(g);
    s_grid = s_drag.grid;
    s_active = true;
    s_hovering = false;
    s_last = p;
    Frame f;
    f.reset = true;
    ShowBars(s_drag.mon, s_grid, s_drag.hit, kDragAlpha, std::move(f));
    return true;
}

void Move(POINT p) {
    if (!s_active) return;
    s_grid = s_drag.grid;
    MoveDivider(s_grid, s_drag.hit, g_mons[s_drag.mon].work, POINT{ p.x - s_offset.x, p.y - s_offset.y });
    Frame f;
    f.hasPlaces = true;
    f.places = Layout();
    ShowBars(s_drag.mon, s_grid, s_drag.hit, kDragAlpha, std::move(f));
}

void Finish(bool cancel) {
    if (!s_active) return;
    s_active = false;
    if (cancel) s_grid = s_drag.grid;
    // Final sizes go through the mover too, after any moves it still has queued.
    Frame f;
    f.hasPlaces = true;
    f.places = Layout();
    HideBars(std::move(f));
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
    CloseHandle(CreateThread(nullptr, 0, MoverThread, inst, 0, nullptr));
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
    case 5: return IsWindowVisible(s_bars[0]) || IsWindowVisible(s_bars[1]);    }
    return s_active;
}
