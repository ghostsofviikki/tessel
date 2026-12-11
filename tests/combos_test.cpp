// Navigation tests on the real layouts from this machine plus edge cases.
#include "../src/combos.h"
#include "../src/layout.h"
#include "../src/store.h"
#include <cstdio>
#include <string>

static int g_fail = 0, g_pass = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (cond) ++g_pass;                                             \
        else { ++g_fail; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)

static GridInfo Grid(int rows, int cols, std::vector<int> rp, std::vector<int> cp, std::vector<std::vector<int>> map) {
    GridInfo g;
    g.rows = rows;
    g.cols = cols;
    g.rowPct = rp;
    g.colPct = cp;
    g.cellMap = map;
    return g;
}

static std::string Zones(const ComboGrid& g, int i) {
    if (i < 0) return "edge";
    std::string s;
    for (int z : g.combos[i].zones) s += (s.empty() ? "" : ",") + std::to_string(z);
    return s;
}

static int ByZones(const ComboGrid& g, const std::string& z) {
    for (int i = 0; i < (int)g.combos.size(); ++i)
        if (Zones(g, i) == z) return i;
    return -1;
}

static std::string Walk(const ComboGrid& g, const std::string& start, Dir d, int steps, bool jump = false) {
    int cur = ByZones(g, start);
    std::string out = Zones(g, cur);
    for (int i = 0; i < steps && cur >= 0; ++i) {
        cur = StepCombo(g, cur, d, jump);
        out += " > " + Zones(g, cur);
    }
    return out;
}

int main() {
    RECT laptop{ 0, 0, 2880, 1752 };

    // Custom layout 1 (laptop): 2x2, zones 0 2 / 1 3
    {
        auto zones = GridZones(Grid(2, 2, { 4935, 5065 }, { 5840, 4160 }, { { 0, 2 }, { 1, 3 } }), laptop, 21);
        CHECK(zones.size() == 4);
        CHECK(zones[0].actual.left == 21 && zones[0].actual.top == 21);
        CHECK(zones[0].actual.right == 1681 - 10 && zones[2].actual.left == 1681 + 10);
        ComboGrid g = BuildCombos(zones, 2);
        CHECK(g.combos.size() == 9);
        CHECK(Walk(g, "0", Dir::Right, 3) == "0 > 0,2 > 2 > edge");
        CHECK(Walk(g, "2", Dir::Left, 3) == "2 > 0,2 > 0 > edge");
        CHECK(Walk(g, "0", Dir::Down, 3) == "0 > 0,1 > 1 > edge");
        CHECK(Walk(g, "0,1", Dir::Right, 3) == "0,1 > 0,1,2,3 > 2,3 > edge");
        CHECK(Walk(g, "3", Dir::Up, 2) == "3 > 2,3 > 2");
        CHECK(Walk(g, "0", Dir::Right, 2, true) == "0 > 2 > edge");
        CHECK(Walk(g, "0,1", Dir::Right, 1, true) == "0,1 > 2,3");
        // Union rect of a pair spans the gap between zones.
        int top = ByZones(g, "0,2");
        CHECK(top >= 0 && g.combos[top].actual.left == 21 && g.combos[top].actual.right == 2880 - 21);
        // Matching: the zone rect itself matches, a maximized window matches the full combo.
        CHECK(MatchCombo(g, zones[3].actual) == ByZones(g, "3"));
        CHECK(MatchCombo(g, laptop) == ByZones(g, "0,1,2,3"));
        // SizeFit compares sizes only, so it ignores where the rects are (overflow to another monitor).
        CHECK(SizeFit(RECT{ 0, 0, 100, 100 }, RECT{ 0, 0, 100, 100 }) == 1.0);
        CHECK(SizeFit(RECT{ 0, 0, 100, 100 }, RECT{ 900, 900, 1000, 1000 }) == 1.0);
        CHECK(SizeFit(RECT{ 0, 0, 100, 100 }, RECT{ 0, 0, 200, 100 }) == 0.5);
        CHECK(SizeFit(RECT{ 0, 0, 100, 100 }, RECT{ 0, 0, 0, 0 }) == 0.0);
        // Entry from the left edge at the bottom half picks zone 1.
        CHECK(Zones(g, EntryCombo(g, Dir::Right, 0.5, 1.0)) == "1");
        CHECK(Zones(g, EntryCombo(g, Dir::Left, 0.0, 1.0)) == "2,3");
        CHECK(Zones(g, ZoneComboAt(g, POINT{ 2000, 1500 })) == "3");
        // max_span = 1 means single zones only.
        CHECK(BuildCombos(zones, 1).combos.size() == 4);
    }

    // Custom layout 2 (LDN2416): 2x3, zones 0 2 4 / 1 3 5
    {
        auto zones = GridZones(Grid(2, 3, { 4996, 5004 }, { 4398, 2814, 2788 }, { { 0, 2, 4 }, { 1, 3, 5 } }), RECT{ 2880, 0, 4800, 1160 }, 0);
        ComboGrid g = BuildCombos(zones, 2);
        CHECK(g.combos.size() == 15);
        CHECK(Walk(g, "0", Dir::Right, 5) == "0 > 0,2 > 2 > 2,4 > 4 > edge");
        CHECK(Walk(g, "0,1", Dir::Right, 4) == "0,1 > 0,1,2,3 > 2,3 > 2,3,4,5 > 4,5");
        CHECK(Walk(g, "0", Dir::Right, 3, true) == "0 > 2 > 4 > edge");
        CHECK(Walk(g, "0,2", Dir::Right, 2, true) == "0,2 > 4 > edge");
        CHECK(Walk(g, "5", Dir::Up, 3) == "5 > 4,5 > 4 > edge");
        ComboGrid g3 = BuildCombos(zones, 3);
        CHECK(ByZones(g3, "0,2,4") >= 0);
        CHECK(Walk(g3, "0", Dir::Right, 6) == "0 > 0,2 > 2 > 0,2,4 > 2,4 > 4 > edge");
    }

    // Merged cells: zone 0 spans the top row.
    {
        auto zones = GridZones(Grid(2, 2, { 5000, 5000 }, { 5000, 5000 }, { { 0, 0 }, { 1, 2 } }), RECT{ 0, 0, 1000, 1000 }, 10);
        CHECK(zones.size() == 3);
        ComboGrid g = BuildCombos(zones, 2);
        CHECK(g.combos.size() == 5);  // 0, 1, 2, {1,2}, {0,1,2}
        CHECK(ByZones(g, "0,1") < 0);
        CHECK(Walk(g, "1", Dir::Right, 2) == "1 > 1,2 > 2");
        CHECK(Walk(g, "1", Dir::Up, 2) == "1 > 0,1,2 > 0");
        CHECK(Walk(g, "0", Dir::Right, 1) == "0 > 2");  // falls back to the nearest row
    }

    // Drag snapping hit areas: gap 21, overlap 20 px -> reach 41.
    {
        auto zones = GridZones(Grid(2, 2, { 4935, 5065 }, { 5840, 4160 }, { { 0, 2 }, { 1, 3 } }), RECT{ 0, 0, 2880, 1704 }, 21);
        ComboGrid g = BuildCombos(zones, 2);
        auto at = [&](int x, int y, int reach) { return Zones(g, ComboAtPoint(g, POINT{ x, y }, reach)); };
        // Zone 0 spans x 21..1671, zone 2 starts at 1691; rows meet around y 840.
        CHECK(at(800, 400, 41) == "0");
        CHECK(at(1681, 400, 41) == "0,2");          // in the gap: both zones
        CHECK(at(1660, 400, 41) == "0,2");          // 11 px inside zone 0: still both (overlap)
        CHECK(at(1620, 400, 41) == "0");            // 51 px inside: only zone 0
        CHECK(at(1681, 840, 41) == "0,1,2,3");      // where four zones meet
        CHECK(at(1650, 820, 41) == "0,1,2,3");      // near the corner, inside zone 0
        CHECK(at(1660, 400, 21) == "0");            // overlap off: only the gap counts
        CHECK(at(1681, 400, 21) == "0,2");
        CHECK(at(2875, 1700, 41) == "3");           // screen corner outside the zone margin
        // max_span 1: no multi-zone combos, so a gap falls back to the nearest zone.
        ComboGrid singles = BuildCombos(zones, 1);
        CHECK(ComboAtPoint(singles, POINT{ 1681, 400 }, 41) >= 0);
    }

    // Edge-resize snapping on a 2x2 at 50/50, gap 15 (zones end at 1433 / start at 1447; middle of the right column 2156).
    {
        RECT work{ 0, 0, 2880, 1704 };
        ComboGrid g = BuildCombos(GridZones(EvenGrid(2, 2), work, 15), 2);
        auto snap = [&](const std::string& from, RECT after) {
            int cur = ByZones(g, from);
            return Zones(g, SnapResize(g, cur, g.combos[cur].actual, after, 15));
        };
        RECT z0 = g.combos[ByZones(g, "0")].actual, top = g.combos[ByZones(g, "0,1")].actual;
        CHECK(snap("0", RECT{ z0.left, z0.top, 2000, z0.bottom }) == "0");      // right edge short of the middle: stays
        CHECK(snap("0", RECT{ z0.left, z0.top, 2300, z0.bottom }) == "0,1");    // past the middle: takes the next zone
        CHECK(snap("0,1", RECT{ top.left, top.top, 2000, top.bottom }) == "0"); // two zones pulled back past the middle: one
        CHECK(snap("0,1", RECT{ top.left, top.top, 2300, top.bottom }) == "0,1");
        CHECK(snap("0", RECT{ z0.left, z0.top, z0.right, 1300 }) == "0,2");     // bottom edge down past the middle
        CHECK(snap("0,1", RECT{ top.left, top.top, 2300, 1300 }) == "0,1,2,3"); // corner drag: both edges
        CHECK(snap("0", RECT{ z0.left, z0.top, 600, z0.bottom }) == "0");       // can't shrink below one zone
        CHECK(snap("0", RECT{ 300, z0.top, z0.right, z0.bottom }) == "0");      // outer edge pulled in: still one zone
    }

    // Gap dragging: 2x2 at 50/50, gap 15 -> zone 0 ends at x 1433, zone 1 starts at 1447.
    {
        RECT work{ 0, 0, 2880, 1704 };
        GridInfo g = EvenGrid(2, 2);
        auto zones = GridZones(g, work, 15);
        CHECK(zones[0].actual.right == 1433 && zones[1].actual.left == 1447);
        auto hit = [&](const GridInfo& gi, int x, int y) { GapHit h = HitGap(gi, work, 15, POINT{ x, y }, 7); return std::to_string(h.col) + "," + std::to_string(h.row); };
        CHECK(hit(g, 1440, 400) == "1,0");   // vertical gap
        CHECK(hit(g, 1433, 400) == "1,0");   // first gap pixel
        CHECK(hit(g, 1432, 400) == "0,0");   // last pixel of zone 0: belongs to the window
        CHECK(hit(g, 1447, 400) == "0,0");   // first pixel of zone 1
        CHECK(hit(g, 600, 852) == "0,1");    // horizontal gap
        CHECK(hit(g, 1440, 852) == "1,1");   // where four zones meet: both dividers
        CHECK(hit(g, 600, 400) == "0,0");    // inside a zone
        CHECK(HitGap(g, work, 0, POINT{ 1440, 400 }, 0).col == 0);  // no gap and no grab band: nothing to grab
        // Spacing off: the seam itself is the handle, with a few pixels of each neighbor.
        CHECK(HitGap(g, work, 0, POINT{ 1440, 400 }, 4).col == 1);  // exactly on the seam
        CHECK(HitGap(g, work, 0, POINT{ 1436, 400 }, 4).col == 1);  // 4 px into the left zone
        CHECK(HitGap(g, work, 0, POINT{ 1435, 400 }, 4).col == 0);  // 5 px in: a zone, not the handle
        CHECK(HitGap(g, work, 0, POINT{ 1444, 400 }, 4).col == 1);  // 4 px into the right zone
        CHECK(HitGap(g, work, 0, POINT{ 1445, 400 }, 4).col == 0);  // 5 px in: a zone
        CHECK(HitGap(g, work, 0, POINT{ 1440, 852 }, 4).col == 1 && HitGap(g, work, 0, POINT{ 1440, 852 }, 4).row == 1);
        CHECK(HitGap(g, work, 0, POINT{ 1440, 400 }, 4).row == 0);  // not near the row seam
        // Merged top row: the vertical divider only exists in the bottom row.
        GridInfo merged = Grid(2, 2, { 5000, 5000 }, { 5000, 5000 }, { { 0, 0 }, { 1, 2 } });
        CHECK(hit(merged, 1440, 300) == "0,0");
        CHECK(hit(merged, 1440, 1300) == "1,0");
        // Moving: column divider to x=1000, clamped at 5% from the edges.
        GridInfo moved = g;
        MoveDivider(moved, GapHit{ 1, 0 }, work, POINT{ 1000, 0 });
        CHECK(moved.colPct[0] == 3472 && moved.colPct[1] == 6528 && moved.rowPct[0] == 5000);
        MoveDivider(moved, GapHit{ 1, 1 }, work, POINT{ 10, 1700 });
        CHECK(moved.colPct[0] == 500 && moved.rowPct[0] == 9500);
        CHECK(DividerRect(g, work, 15, true, 1).left == 1433 && DividerRect(g, work, 15, true, 1).right == 1447);
    }

    // A second monitor to the left of the primary: negative screen coordinates behave the same.
    {
        RECT work{ -1920, 0, 0, 1080 };
        GridInfo g = EvenGrid(1, 2);
        GapHit h = HitGap(g, work, 16, POINT{ -960, 500 }, 8);
        CHECK(h.col == 1 && h.row == 0);
        GridInfo moved = g;
        MoveDivider(moved, h, work, POINT{ -1200, 0 });
        CHECK(moved.colPct[0] == 3750 && moved.colPct[1] == 6250);
        RECT bar = DividerRect(moved, work, 16, true, 1);
        CHECK(bar.left == -1208 && bar.right == -1192);
    }

    // The 2x3 external layout has spacing off: its seams still need a handle.
    {
        RECT work{ 2880, 0, 4800, 1160 };
        GridInfo g = EvenGrid(2, 3);
        GapHit h = HitGap(g, work, 0, POINT{ 3520, 500 }, 4);  // first column seam, 50% of 1920 = 960
        CHECK(h.col == 1 && h.row == 0);
        GapHit corner = HitGap(g, work, 0, POINT{ 3520, 580 }, 4);  // row seam at 50% of 1160
        CHECK(corner.col == 1 && corner.row == 1);
    }

    // Monitor neighbours follow the real display arrangement: laptop to the left, a taller
    // primary to its right, and a third monitor below the primary, aligned with its left edge.
    {
        std::vector<RECT> mons = {
            RECT{ -2880, 0, 0, 1800 },     // 1: laptop
            RECT{ 0, 0, 3840, 2160 },      // 3: primary
            RECT{ 0, 2160, 2880, 3960 },   // 2: below the primary
        };
        CHECK(NeighborMonitor(mons, 0, Dir::Right) == 1);
        CHECK(NeighborMonitor(mons, 0, Dir::Left) == -1);
        CHECK(NeighborMonitor(mons, 0, Dir::Down) == -1);  // 2 only touches 1 at the corner
        CHECK(NeighborMonitor(mons, 0, Dir::Up) == -1);
        CHECK(NeighborMonitor(mons, 1, Dir::Left) == 0);
        CHECK(NeighborMonitor(mons, 1, Dir::Right) == -1);
        CHECK(NeighborMonitor(mons, 1, Dir::Up) == -1);
        CHECK(NeighborMonitor(mons, 1, Dir::Down) == 2);
        CHECK(NeighborMonitor(mons, 2, Dir::Up) == 1);
        CHECK(NeighborMonitor(mons, 2, Dir::Left) == -1);  // diagonal: corner only
        CHECK(NeighborMonitor(mons, 2, Dir::Right) == -1);
        CHECK(NeighborMonitor(mons, 2, Dir::Down) == -1);

        // A monitor placed partly below another one is a neighbour down, and back up.
        std::vector<RECT> offset = { RECT{ 0, 0, 1920, 1080 }, RECT{ 800, 1080, 2720, 2160 } };
        CHECK(NeighborMonitor(offset, 0, Dir::Down) == 1);
        CHECK(NeighborMonitor(offset, 1, Dir::Up) == 0);
        CHECK(NeighborMonitor(offset, 1, Dir::Left) == -1);

        // Gaps between displays still count, and the nearest monitor wins.
        std::vector<RECT> gap = { RECT{ 0, 0, 1920, 1080 }, RECT{ 1930, 0, 3850, 1080 }, RECT{ 3860, 0, 5780, 1080 } };
        CHECK(NeighborMonitor(gap, 0, Dir::Right) == 1);
        CHECK(NeighborMonitor(gap, 2, Dir::Left) == 1);
        CHECK(NeighborMonitor(gap, 1, Dir::Right) == 2);
        CHECK(NeighborMonitor(gap, 0, Dir::Left) == -1);

        // A 2x2 block: the monitor directly below/right wins over the diagonal one.
        std::vector<RECT> block = { RECT{ 0, 0, 1920, 1080 }, RECT{ 1920, 0, 3840, 1080 },
                                    RECT{ 0, 1080, 1920, 2160 }, RECT{ 1920, 1080, 3840, 2160 } };
        CHECK(NeighborMonitor(block, 0, Dir::Down) == 2);
        CHECK(NeighborMonitor(block, 1, Dir::Down) == 3);
        CHECK(NeighborMonitor(block, 0, Dir::Right) == 1);
        CHECK(NeighborMonitor(block, 2, Dir::Right) == 3);

        // Entering a stacked monitor from above/below keeps the horizontal position.
        ComboGrid lower = BuildCombos(GridZones(EvenGrid(1, 2), RECT{ 0, 1080, 1920, 2160 }, 0), 2);
        CHECK(Zones(lower, EntryCombo(lower, Dir::Up, 0.6, 1.0)) == "1");
        CHECK(Zones(lower, EntryCombo(lower, Dir::Down, 0.0, 0.4)) == "0");
    }

    // Mapping windows from an old layout to a new one.
    {
        RECT work{ 0, 0, 2880, 1704 };
        ComboGrid old = BuildCombos(GridZones(Grid(2, 2, { 4935, 5065 }, { 5840, 4160 }, { { 0, 2 }, { 1, 3 } }), work, 21), 2);
        auto map = [&](const ComboGrid& to, const std::string& z) { return Zones(to, MapCombo(old, ByZones(old, z), to)); };
        // Only the gap and a divider changed: every window keeps its zones, even when the zone shrank a lot.
        ComboGrid dragged = BuildCombos(GridZones(Grid(2, 2, { 4935, 5065 }, { 3000, 7000 }, { { 0, 2 }, { 1, 3 } }), work, 8), 2);
        CHECK(map(dragged, "0") == "0");
        CHECK(map(dragged, "0,2") == "0,2");
        CHECK(map(dragged, "2,3") == "2,3");
        // A column added (zones renumbered row by row): windows go where they were on screen.
        ComboGrid three = BuildCombos(GridZones(Grid(2, 3, { 4935, 5065 }, { 2920, 2920, 4160 }, { { 0, 1, 2 }, { 3, 4, 5 } }), work, 21), 2);
        CHECK(map(three, "2,3") == "2,5");  // right half -> right column
        CHECK(map(three, "1") == "3,4");    // bottom-left -> bottom of the first two columns
        CHECK(map(three, "0,1,2,3") != "edge");
        // A different work area size (taskbar moved) keeps the same zones.
        ComboGrid shorter = BuildCombos(GridZones(Grid(2, 2, { 4935, 5065 }, { 5840, 4160 }, { { 0, 2 }, { 1, 3 } }), RECT{ 0, 0, 2880, 1600 }, 21), 2);
        CHECK(map(shorter, "1,3") == "1,3");
    }

    // One press organize: every window gets a combination of its own, and no two windows overlap.
    {
        RECT work{ 0, 0, 2880, 1704 };
        ComboGrid g = BuildCombos(GridZones(EvenGrid(2, 2), work, 15), 2);  // zones 0 1 / 2 3
        CHECK(g.combos.size() == 9);
        int q0 = ByZones(g, "0"), q1 = ByZones(g, "1"), q2 = ByZones(g, "2"), q3 = ByZones(g, "3");
        RECT z0 = g.combos[q0].actual, z1 = g.combos[q1].actual, z2 = g.combos[q2].actual, z3 = g.combos[q3].actual;
        RECT top = g.combos[ByZones(g, "0,1")].actual;
        int topIdx = ByZones(g, "0,1");
        // No two placed combinations may overlap (a block covers the zones inside it).
        auto noOverlap = [&](const std::vector<int>& plan) {
            for (size_t a = 0; a < plan.size(); ++a) {
                if (plan[a] < 0) continue;
                for (size_t b = a + 1; b < plan.size(); ++b)
                    if (plan[b] >= 0) CHECK(!RectsOverlap(g.combos[plan[a]].actual, g.combos[plan[b]].actual));
            }
        };
        // Nothing to place.
        CHECK(AssignToGrid(g, {}).empty());
        // A window that is already snapped keeps its combination...
        auto plan = AssignToGrid(g, { { z0, q0 } });
        CHECK(plan.size() == 1 && plan[0] == q0);
        // ...and a floating window takes the zone it sits on.
        plan = AssignToGrid(g, { { z2, -1 } });
        CHECK(plan.size() == 1 && plan[0] == q2);
        // A window spanning two zones keeps its combination when there is room for it, alongside
        // the windows that sit in single zones — it is not shrunk into one.
        plan = AssignToGrid(g, { { top, topIdx }, { z2, q2 }, { z3, q3 } });
        CHECK(plan.size() == 3 && plan[0] == topIdx && plan[1] == q2 && plan[2] == q3);
        noOverlap(plan);
        // Ten windows on four zones: only four fit without overlapping, the rest are left alone.
        std::vector<WindowTarget> many;
        for (int i = 0; i < 10; ++i) many.push_back({ RECT{ 10 + i, 10 + i, 200 + i, 200 + i }, -1 });
        plan = AssignToGrid(g, many);
        int placedCount = 0;
        for (int k : plan) placedCount += k >= 0 ? 1 : 0;
        CHECK(plan.size() == 10 && placedCount == 4);
        noOverlap(plan);
        // Two windows claiming the same combination: the second one moves to a free one.
        plan = AssignToGrid(g, { { z0, q0 }, { z3, q0 } });
        CHECK(plan[0] == q0 && plan[1] >= 0 && plan[1] != q0);
        noOverlap(plan);
        // A wide window claims the zones it spans first: a window that sits in a single zone inside
        // them yields — it moves to another free zone rather than the wide one shrinking.
        plan = AssignToGrid(g, { { top, topIdx }, { z1, q1 } });
        CHECK(plan[0] == topIdx && plan[1] >= 0 && plan[1] != q1 && g.combos[plan[1]].zones.size() == 1);
        noOverlap(plan);
        // Two windows claiming the top pair: one keeps it, the other moves to another free combination
        // of the same span (the bottom pair) rather than collapsing into a single zone.
        plan = AssignToGrid(g, { { top, topIdx }, { top, topIdx } });
        CHECK(plan[0] == topIdx && plan[1] >= 0 && plan[1] != topIdx);
        CHECK(g.combos[plan[1]].zones.size() == 2);
        noOverlap(plan);
        // A wide floating window takes a single zone, never the pair.
        plan = AssignToGrid(g, { { top, -1 } });
        CHECK(plan[0] >= 0 && g.combos[plan[0]].zones.size() == 1);
        // The same ten windows: only the four single zones fit, the rest are left as -1.
        plan = AssignToGrid(g, many);
        placedCount = 0;
        for (int k : plan) placedCount += k >= 0 ? 1 : 0;
        CHECK(plan.size() == 10 && placedCount == 4);
        for (int k : plan) if (k >= 0) CHECK(g.combos[k].zones.size() == 1);
        noOverlap(plan);
    }

    // More windows than zones: every window takes a single zone, so the zones hold as many windows as
    // possible — even a window that spans several zones gives them up.
    {
        RECT work{ 0, 0, 2880, 1704 };
        ComboGrid g = BuildCombos(GridZones(EvenGrid(2, 2), work, 15), 2);
        int pair = ByZones(g, "0,1");
        std::vector<WindowTarget> many;
        for (int i = 0; i < 10; ++i) many.push_back({ RECT{ 10 + i, 10 + i, 200 + i, 200 + i }, pair });
        auto plan = AssignToGrid(g, many, true);
        int placed = 0;
        for (int k : plan) placed += k >= 0 ? 1 : 0;
        CHECK(plan.size() == 10 && placed == 4);
        for (int k : plan) if (k >= 0) CHECK(g.combos[k].zones.size() == 1);
    }

    // Fewer windows than zones: the windows grow into the empty zones until the layout fills the
    // desktop, and no two of them overlap.
    {
        RECT work{ 0, 0, 2880, 1704 };
        auto covered = [](const ComboGrid& g, const std::vector<int>& plan) {
            std::vector<bool> seen;
            for (int k : plan) {
                if (k < 0) continue;
                for (int z : g.combos[k].zones) {
                    if ((int)seen.size() <= z) seen.resize(z + 1, false);
                    seen[z] = true;
                }
            }
            int n = 0;
            for (bool b : seen) n += b ? 1 : 0;
            return n;
        };
        // 2 rows x 3 columns, zones numbered row by row: 0 1 2 / 3 4 5.
        ComboGrid six = BuildCombos(GridZones(EvenGrid(2, 3), work, 15), 2);
        std::vector<int> plan{ ByZones(six, "0"), ByZones(six, "5") };
        std::vector<WindowTarget> two{ { six.combos[plan[0]].actual, plan[0] }, { six.combos[plan[1]].actual, plan[1] } };
        FillEmptyZones(six, two, plan);
        CHECK(covered(six, plan) == 6);
        CHECK(!RectsOverlap(six.combos[plan[0]].actual, six.combos[plan[1]].actual));
        // One window on four zones grows as far as the max span allows: the whole 2x2 block.
        ComboGrid four = BuildCombos(GridZones(EvenGrid(2, 2), work, 15), 2);
        std::vector<int> one{ ByZones(four, "0") };
        FillEmptyZones(four, { { four.combos[one[0]].actual, one[0] } }, one);
        CHECK(four.combos[one[0]].zones.size() == 4);
        // Five windows on six zones: one of them takes the last zone, the rest keep theirs.
        std::vector<int> five;
        std::vector<WindowTarget> fiveWins;
        for (int z = 0; z < 5; ++z) {
            int k = ByZones(six, std::to_string(z));
            five.push_back(k);
            fiveWins.push_back({ six.combos[k].actual, k });
        }
        FillEmptyZones(six, fiveWins, five);
        CHECK(covered(six, five) == 6);
        for (size_t a = 0; a < five.size(); ++a)
            for (size_t b = a + 1; b < five.size(); ++b)
                CHECK(!RectsOverlap(six.combos[five[a]].actual, six.combos[five[b]].actual));
        // A window that is not placed stays unplaced.
        std::vector<int> gap{ -1, ByZones(six, "0") };
        FillEmptyZones(six, { { RECT{ 0, 0, 10, 10 }, -1 }, { six.combos[gap[1]].actual, gap[1] } }, gap);
        CHECK(gap[0] == -1 && gap[1] >= 0);
        // Growing cannot always cover the last zones: two windows on a 2x3 layout, one in each of the
        // left two columns, can never reach the right column — that would need a third column, past the
        // max span. The zones are then split between them instead, and everything is covered.
        std::vector<int> stuck{ ByZones(six, "0,1"), ByZones(six, "3,4") };
        std::vector<WindowTarget> stuckWins{ { six.combos[stuck[0]].actual, stuck[0] }, { six.combos[stuck[1]].actual, stuck[1] } };
        FillEmptyZones(six, stuckWins, stuck);
        CHECK(covered(six, stuck) == 4);  // growth alone leaves the right column empty
        CHECK(FillAllZones(six, stuckWins, stuck));
        CHECK(covered(six, stuck) == 6);
        CHECK(!RectsOverlap(six.combos[stuck[0]].actual, six.combos[stuck[1]].actual));
        // One window cannot cover six zones with a max span of two: nothing changes.
        std::vector<int> solo{ ByZones(six, "0") };
        std::vector<WindowTarget> soloWins{ { six.combos[solo[0]].actual, solo[0] } };
        CHECK(!FillAllZones(six, soloWins, solo));
        CHECK(solo[0] == ByZones(six, "0"));
        // A plan that already covers every zone is left exactly as it is.
        std::vector<int> whole{ ByZones(six, "0,1"), ByZones(six, "2,5"), ByZones(six, "3,4") };
        std::vector<WindowTarget> wholeWins{ { six.combos[whole[0]].actual, whole[0] },
                                             { six.combos[whole[1]].actual, whole[1] },
                                             { six.combos[whole[2]].actual, whole[2] } };
        CHECK(FillAllZones(six, wholeWins, whole));
        CHECK(whole[0] == ByZones(six, "0,1") && whole[1] == ByZones(six, "2,5") && whole[2] == ByZones(six, "3,4"));
    }

    // Cascade: every window the size of the zone it starts from, stepped down-right so each title
    // bar — including the one of the window in that zone — stays visible, and never past the edge of
    // the work area.
    {
        RECT work{ 0, 0, 2880, 1704 };
        RECT zone{ 6, 6, 1406, 806 };   // the zone at the top-left of the work area
        RECT a = CascadeRect(work, zone, 1, 0, 40, 300, 200);
        CHECK(a.left == zone.left + 40 && a.top == zone.top + 40);
        CHECK((a.right - a.left) == (zone.right - zone.left) && (a.bottom - a.top) == (zone.bottom - zone.top));
        RECT b0 = CascadeRect(work, zone, 5, 0, 40, 300, 200);
        RECT b1 = CascadeRect(work, zone, 5, 1, 40, 40, 40);
        CHECK(b1.left - b0.left == 40 && b1.top - b0.top == 40);
        RECT b4 = CascadeRect(work, zone, 5, 4, 40, 300, 200);
        CHECK(b4.right <= work.right && b4.bottom <= work.bottom);
        CHECK((b4.right - b4.left) == (b0.right - b0.left) && (b4.bottom - b4.top) == (b0.bottom - b0.top));
        // Too little room for a full step: the step shrinks so the last window still fits.
        RECT small{ 0, 0, 1000, 700 };
        RECT szone{ 0, 0, 600, 400 };
        RECT c0 = CascadeRect(small, szone, 8, 0, 40, 200, 120);
        RECT c7 = CascadeRect(small, szone, 8, 7, 40, 200, 120);
        CHECK(c0.left > 0 && c0.top > 0);
        CHECK(c7.right <= 1000 && c7.bottom <= 700 && c7.left > c0.left && c7.top > c0.top);
        // Far too many windows: they shrink down to the floor, and every one still stays on the monitor.
        RECT tight{ 0, 0, 800, 600 };
        RECT tzone{ 0, 0, 400, 300 };
        for (int i = 0; i < 30; ++i) {
            RECT r = CascadeRect(tight, tzone, 30, i, 40, 100, 80);
            CHECK(r.left >= 0 && r.top >= 0 && r.right <= 800 && r.bottom <= 600);
            CHECK(r.right - r.left >= 100 && r.bottom - r.top >= 80);
        }
        // A zone bigger than the work area is cut down to it.
        RECT big = CascadeRect(tight, RECT{ 0, 0, 2000, 1500 }, 1, 0, 40, 100, 80);
        CHECK(big.left >= 0 && big.top >= 0 && big.right <= 800 && big.bottom <= 600);
        CHECK((big.right - big.left) <= 800 && (big.bottom - big.top) <= 600);
    }

    // Save / apply round trip on a temp copy of FancyZones-style files.
    {
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        std::wstring dir = std::wstring(tmp) + L"tes-store-test";
        CreateDirectoryW(dir.c_str(), nullptr);
        DeleteFileW((dir + L"\\custom-layouts.json.tes-backup").c_str());
        DeleteFileW((dir + L"\\applied-layouts.json.tes-backup").c_str());
        auto put = [&](const wchar_t* name, const char* text) {
            HANDLE f = CreateFileW((dir + L"\\" + name).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
            DWORD n;
            WriteFile(f, text, (DWORD)strlen(text), &n, nullptr);
            CloseHandle(f);
        };
        put(L"custom-layouts.json", R"({"custom-layouts":[{"uuid":"{39588577-4466-4035-9643-D9BE8E8DA2F7}","name":"Custom layout 1","type":"grid",
            "info":{"rows":2,"columns":2,"rows-percentage":[4935,5065],"columns-percentage":[5840,4160],"cell-child-map":[[0,2],[1,3]],
            "show-spacing":true,"spacing":21,"sensitivity-radius":69}}]})");
        put(L"applied-layouts.json", R"({"applied-layouts":[{"device":{"monitor":"SDC419D","monitor-instance":"4&2ac30c55&0&UID8388688",
            "monitor-number":1,"serial-number":"0","virtual-desktop":"{B27700A4-93F7-4759-A833-32C06719D5E2}"},
            "applied-layout":{"uuid":"{39588577-4466-4035-9643-D9BE8E8DA2F7}","type":"custom","show-spacing":true,"spacing":21,"zone-count":3,"sensitivity-radius":69}}]})");

        MonCtx m;
        m.name = "SDC419D";
        m.instance = "4&2AC30C55&0&UID8388688";
        m.instanceRaw = "4&2ac30c55&0&UID8388688";
        m.number = 1;
        std::string vd = "{B27700A4-93F7-4759-A833-32C06719D5E2}", err;

        // Edit the existing layout: 3 columns, gap 8.
        std::string uuid = "{39588577-4466-4035-9643-D9BE8E8DA2F7}";
        GridInfo g = Grid(2, 3, { 5000, 5000 }, { 3000, 4000, 3000 }, { { 0, 1, 2 }, { 3, 4, 5 } });
        CHECK(SaveGridLayout(dir, m, vd, uuid, "Custom layout 1", g, 8, err));
        LayoutDB db;
        CHECK(LoadLayoutDB(dir, db, err));
        CHECK(db.custom.size() == 1 && db.custom[0].grid.cols == 3 && db.custom[0].grid.colPct[1] == 4000);
        CHECK(db.applied.size() == 1 && db.applied[0].spacing == 8 && db.applied[0].showSpacing && db.applied[0].zoneCount == 6);
        CHECK(db.applied[0].instance == m.instance);
        CHECK(GetFileAttributesW((dir + L"\\custom-layouts.json.tes-backup").c_str()) != INVALID_FILE_ATTRIBUTES);

        // Gap 0 turns spacing off but keeps the last gap stored.
        CHECK(SaveGridLayout(dir, m, vd, uuid, "Custom layout 1", g, 0, err));
        CHECK(LoadLayoutDB(dir, db, err) && !db.applied[0].showSpacing && db.applied[0].spacing == 8);

        // New layout on another virtual desktop gets its own uuid and applied entry.
        std::string fresh;
        CHECK(SaveGridLayout(dir, m, "{00000000-0000-0000-0000-000000000001}", fresh, "Tes layout 2", EvenGrid(2, 2), 16, err));
        CHECK(!fresh.empty() && fresh != uuid);
        CHECK(LoadLayoutDB(dir, db, err) && db.custom.size() == 2 && db.applied.size() == 2);

        // Apply the first layout back onto that desktop.
        CHECK(ApplyCustomLayout(dir, m, "{00000000-0000-0000-0000-000000000001}", uuid, err));
        CHECK(LoadLayoutDB(dir, db, err) && db.applied.size() == 2 && db.applied[1].uuid == uuid && db.applied[1].zoneCount == 6);
    }

    // ---- stress: malformed layout files must be rejected, never trusted ----
    {
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        std::wstring dir = std::wstring(tmp) + L"tes-stress-" + std::to_wstring(GetCurrentProcessId());
        CreateDirectoryW(dir.c_str(), nullptr);
        auto write = [&](const wchar_t* name, const std::string& text) {
            HANDLE f = CreateFileW((dir + L"\\" + name).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (f == INVALID_HANDLE_VALUE) { CHECK(!"create temp file"); return; }
            DWORD n;
            WriteFile(f, text.data(), (DWORD)text.size(), &n, nullptr);
            CloseHandle(f);
        };
        auto load = [&](LayoutDB& db, std::string& err) {
            err.clear();
            return LoadLayoutDB(dir, db, err);
        };
        std::string err;
        LayoutDB db;
        // A valid grid file loads.
        write(L"custom-layouts.json", R"({"custom-layouts":[{"uuid":"{AAA}","name":"ok","type":"grid","info":{"rows":2,"columns":2,"rows-percentage":[5000,5000],"columns-percentage":[5000,5000],"cell-child-map":[[0,1],[2,3]]}}]})");
        write(L"applied-layouts.json", R"({"applied-layouts":[]})");
        CHECK(load(db, err) && db.custom.size() == 1);
        // Negative percentage: rejected.
        write(L"custom-layouts.json", R"({"custom-layouts":[{"uuid":"{AAA}","name":"neg","type":"grid","info":{"rows":2,"columns":2,"rows-percentage":[-5000,15000],"columns-percentage":[5000,5000],"cell-child-map":[[0,1],[2,3]]}}]})");
        CHECK(load(db, err) && db.custom.empty());
        // Percentages that do not sum to 10000: rejected.
        write(L"custom-layouts.json", R"({"custom-layouts":[{"uuid":"{AAA}","name":"sum","type":"grid","info":{"rows":2,"columns":2,"rows-percentage":[4000,4000],"columns-percentage":[5000,5000],"cell-child-map":[[0,1],[2,3]]}}]})");
        CHECK(load(db, err) && db.custom.empty());
        // Zero percentage: rejected.
        write(L"custom-layouts.json", R"({"custom-layouts":[{"uuid":"{AAA}","name":"zero","type":"grid","info":{"rows":2,"columns":2,"rows-percentage":[0,10000],"columns-percentage":[5000,5000],"cell-child-map":[[0,1],[2,3]]}}]})");
        CHECK(load(db, err) && db.custom.empty());
        // Zone id out of range: rejected.
        write(L"custom-layouts.json", R"({"custom-layouts":[{"uuid":"{AAA}","name":"id","type":"grid","info":{"rows":2,"columns":2,"rows-percentage":[5000,5000],"columns-percentage":[5000,5000],"cell-child-map":[[0,9],[2,3]]}}]})");
        CHECK(load(db, err) && db.custom.empty());
        // Zone id that is not one rectangular block: rejected.
        write(L"custom-layouts.json", R"({"custom-layouts":[{"uuid":"{AAA}","name":"diag","type":"grid","info":{"rows":2,"columns":2,"rows-percentage":[5000,5000],"columns-percentage":[5000,5000],"cell-child-map":[[0,1],[1,0]]}}]})");
        CHECK(load(db, err) && db.custom.empty());
        // Canvas layout with a zero-size zone: rejected.
        write(L"custom-layouts.json", R"({"custom-layouts":[{"uuid":"{BBB}","name":"canvas","type":"canvas","info":{"ref-width":100,"ref-height":100,"zones":[{"X":0,"Y":0,"width":0,"height":50}]}}]})");
        CHECK(load(db, err) && db.custom.empty());
        // Truncated / garbage JSON: rejected without crashing.
        write(L"custom-layouts.json", R"({"custom-layouts":[{"uuid":"{AAA}","name":"ok","type":"grid","info":)");
        CHECK(load(db, err) && db.custom.empty());
        // Deeply nested JSON must not blow the stack.
        write(L"custom-layouts.json", std::string(50000, '[') + std::string(50000, ']'));
        CHECK(load(db, err) && db.custom.empty());
        DeleteFileW((dir + L"\\custom-layouts.json").c_str());
        DeleteFileW((dir + L"\\applied-layouts.json").c_str());
        RemoveDirectoryW(dir.c_str());
    }

    // ---- stress: MoveDivider on a grid with tiny columns must stay sane (clamp bounds) ----
    {
        RECT work{ 0, 0, 1000, 1000 };
        GridInfo g = Grid(1, 3, { 10000 }, { 100, 100, 9800 }, { { 0, 1, 2 } });
        GridInfo m = g;
        MoveDivider(m, GapHit{ 1, 0 }, work, POINT{ 500, 0 }, 500);  // neighbours only 1% apart: no room to move
        long long sum = 0;
        for (int v : m.colPct) { CHECK(v > 0); sum += v; }
        CHECK(sum == 10000);
        // A normal grid still moves.
        GridInfo n = EvenGrid(1, 2);
        MoveDivider(n, GapHit{ 1, 0 }, work, POINT{ 300, 0 }, 500);
        CHECK(n.colPct[0] == 3000 && n.colPct[1] == 7000);
    }

    // ---- stress: a gap wider than the zones must not invert zone rects ----
    {
        RECT work{ 0, 0, 200, 100 };
        auto zones = GridZones(EvenGrid(1, 2), work, 300);  // spacing far bigger than the work area
        CHECK(zones.size() == 2);
        for (auto& z : zones) {
            CHECK(z.actual.right > z.actual.left);
            CHECK(z.actual.bottom > z.actual.top);
            CHECK(z.actual.left >= z.logical.left && z.actual.right <= z.logical.right);
        }
        ComboGrid g = BuildCombos(zones, 2);
        CHECK(!g.combos.empty());
        for (auto& c : g.combos) {
            CHECK(c.actual.right > c.actual.left);
            CHECK(c.actual.bottom > c.actual.top);
        }
    }

    // ---- stress: SnapResize never returns an invalid index or an inverted rect ----
    {
        RECT work{ 0, 0, 2880, 1704 };
        ComboGrid g = BuildCombos(GridZones(EvenGrid(2, 2), work, 15), 2);
        CHECK(SnapResize(g, -1, RECT{ 0, 0, 10, 10 }, RECT{ 5, 5, 50, 50 }, 15) == -1);
        int cur = ByZones(g, "0");
        RECT z0 = g.combos[cur].actual;
        CHECK(SnapResize(g, cur, z0, z0, 15) == cur);                       // unchanged
        CHECK(SnapResize(g, cur, z0, RECT{ z0.left - 5000, z0.top - 5000, z0.right + 5000, z0.bottom + 5000 }, 15) >= 0);  // dragged far outside
        CHECK(SnapResize(g, cur, z0, RECT{ z0.right + 100, z0.top, z0.left - 100, z0.bottom }, 15) >= 0);                  // inverted rect
        CHECK(SnapResize(g, cur, z0, RECT{ 0, 0, 1, 1 }, 15) >= 0);          // collapsed to nothing
    }

    // ---- stress: a single-zone grid walks nowhere but stays valid ----
    {
        ComboGrid g = BuildCombos(GridZones(EvenGrid(1, 1), RECT{ 0, 0, 1920, 1080 }, 0), 2);
        CHECK(g.combos.size() == 1);
        CHECK(StepCombo(g, 0, Dir::Right, false) == -1);
        CHECK(StepCombo(g, 0, Dir::Down, true) == -1);
        CHECK(EntryCombo(g, Dir::Left, 0.0, 1.0) == 0);
        CHECK(MatchCombo(g, RECT{ 100, 100, 500, 500 }) == 0);
    }

    // ---- stress: organize with far more windows than zones places every one somewhere sane ----
    {
        RECT work{ 0, 0, 2880, 1704 };
        ComboGrid g = BuildCombos(GridZones(EvenGrid(2, 2), work, 15), 2);
        std::vector<WindowTarget> wins;
        for (int i = 0; i < 12; ++i) wins.push_back(WindowTarget{ RECT{ i * 10, i * 10, i * 10 + 400, i * 10 + 300 }, -1 });
        auto plan = AssignToGrid(g, wins);
        CHECK(plan.size() == wins.size());
        int placed = 0;
        std::vector<RECT> used;
        for (size_t i = 0; i < plan.size(); ++i) {
            if (plan[i] < 0) continue;
            ++placed;
            CHECK(plan[i] < (int)g.combos.size());
            RECT r = g.combos[plan[i]].actual;
            CHECK(r.right > r.left && r.bottom > r.top);
            for (RECT& u : used) CHECK(!RectsOverlap(r, u));  // no two windows in the same spot
            used.push_back(r);
        }
        CHECK(placed == 4);  // a 2x2 grid with max_span 2 fits exactly four windows
    }

    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
