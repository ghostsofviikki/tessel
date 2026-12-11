// Zone combinations and half-step navigation. Pure geometry, no window access.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <vector>

enum class Dir { Left, Right, Up, Down };

// logical: rect without spacing (cells line up exactly); actual: rect a window is placed in.
struct Zone { int id; RECT logical; RECT actual; };

struct Span { int a, b; };  // inclusive cell range
inline bool operator==(Span l, Span r) { return l.a == r.a && l.b == r.b; }

struct Combo {
    Span x, y;
    std::vector<int> zones;  // sorted zone ids
    RECT logical, actual;
};

struct ComboGrid {
    std::vector<int> xs, ys;           // logical cell edges
    std::vector<Combo> combos;
    std::vector<Span> spansX, spansY;  // half-step order along each axis
};

ComboGrid BuildCombos(const std::vector<Zone>& zones, int maxSpan);
int FindCombo(const ComboGrid& g, Span x, Span y);
// The monitor in direction d from `from`, using the real display arrangement (rects in screen
// pixels). A monitor is a neighbour only when it lies beyond that edge and overlaps `from` on the
// perpendicular axis; touching at a corner does not count. Returns -1 when there is none.
int NeighborMonitor(const std::vector<RECT>& monitors, int from, Dir d);
// Next combo in direction d, or -1 at the edge. jump: skip to the next non-overlapping span.
int StepCombo(const ComboGrid& g, int cur, Dir d, bool jump);
// Combo at the edge a window enters from when travelling in d (used for wrap and monitor hops).
// n0..n1 is the window's normalized span (0..1) on the other axis.
int EntryCombo(const ComboGrid& g, Dir travel, double n0, double n1);
// Normalized span of a combo on the axis perpendicular to d.
void CrossSpan(const ComboGrid& g, int cur, Dir d, double& n0, double& n1);
int MatchCombo(const ComboGrid& g, const RECT& r, double* iou = nullptr);
// How well two rects match in size alone, ignoring position (0..1): the overlap of their sizes
// over their union. Used when a window is placed on a different monitor than it is now, where the
// position-based IoU would always be ~0.
double SizeFit(const RECT& a, const RECT& b);
// True when two rects share more than an edge — a positive-area overlap.
bool RectsOverlap(const RECT& a, const RECT& b);
// One-press organize of every open window: each window gets a combination of its own, and no two
// windows' combinations overlap. Combinations overlap each other (a 2x2 block covers the zones
// inside it), so a window only takes a combination whose rect is free of the ones already placed.
// A window that already sits in one (keep >= 0) keeps it when that is still possible: a window
// spanning two or more zones keeps its size when the desktop has room for it, and shrinks into the
// single zone it sits in most only when the space it covers is needed by a window that sits in a
// single zone. The rest are matched largest first into the free single zone that fits best. The
// result has one combo index per window, -1 for a window that is left as it is (no combination is
// free without overlapping one already taken).
// singleOnly makes every window take a single zone and never a combination of several: used when
// there are more windows than zones, so the zones hold as many windows as possible.
struct WindowTarget { RECT rect; int keep = -1; };
std::vector<int> AssignToGrid(const ComboGrid& g, const std::vector<WindowTarget>& windows, bool singleOnly = false);
// Grows the placed windows into the zones that are still empty, so the layout fills the desktop
// instead of leaving holes. Largest window first: each one takes the neighbouring combination that
// adds the most zones while staying a valid combination (max span), then the next one does, until no
// window can grow. Windows that cannot grow keep their combination. plan holds one combination
// index per window, -1 for a window that is not placed.
void FillEmptyZones(const ComboGrid& g, const std::vector<WindowTarget>& windows, std::vector<int>& plan);
// Every zone covered by one of the windows, so the layout fills the desktop. Growing the windows
// cannot always reach that: a window only grows up to the max span, and the zones left over may sit
// where no single window can take them. Then the zones are split into one combination per window
// instead, handed to the windows they match best so they stay as close to where they were as the
// split allows. Returns false when the layout cannot be split into that many combinations (the max
// span is too small, or the cells do not form rectangles); the plan is then left as it was.
bool FillAllZones(const ComboGrid& g, const std::vector<WindowTarget>& windows, std::vector<int>& plan);
// The rect of window i in a cascade of n windows, stepped down-right by `step` from the zone at the
// top-left of the work area: every window is the size of that zone, and the first one steps in once
// so the title bar of the window in the zone underneath stays visible. When the full step would run
// past the monitor the step shrinks; when that is still too much, the windows shrink too (keeping
// their shape, down to minW x minH), so every title bar stays visible and the last window stays
// inside the work area.
RECT CascadeRect(const RECT& work, const RECT& zone, int n, int i, int step, int minW, int minH);
// The combination in `to` that corresponds to combination idx of `from` after a layout change:
// the same cells and zones when the grid shape is unchanged, otherwise the closest by relative position.
int MapCombo(const ComboGrid& from, int idx, const ComboGrid& to);
int ZoneComboAt(const ComboGrid& g, POINT p);
// Drag snapping: every zone within `reach` px of the point (reach = gap + overlap into the zones),
// as one combination. In a gap that's both zones, at a corner all four. Falls back to the zone
// under (or nearest) the point when the picked zones don't form a valid combination.
int ComboAtPoint(const ComboGrid& g, POINT p, int reach);
// Edge resize snapping: the window was in combination cur with visible frame before, and has been
// resized to after. Each edge that moved snaps to the nearest zone boundary (so past the middle of
// a zone it takes that zone, short of it it gives it back); edges that didn't move stay. Returns
// cur when the result isn't a valid combination (e.g. wider than max_span).
int SnapResize(const ComboGrid& g, int cur, const RECT& before, const RECT& after, int spacing);
double IoU(const RECT& a, const RECT& b);
