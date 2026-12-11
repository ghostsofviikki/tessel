#include "combos.h"
#include <algorithm>
#include <climits>
#include <cmath>

static long long Area(const RECT& r) {
    return (long long)std::max(0L, r.right - r.left) * std::max(0L, r.bottom - r.top);
}

static RECT Intersect(const RECT& a, const RECT& b) {
    return RECT{ std::max(a.left, b.left), std::max(a.top, b.top), std::min(a.right, b.right), std::min(a.bottom, b.bottom) };
}

static RECT Union(const RECT& a, const RECT& b) {
    return RECT{ std::min(a.left, b.left), std::min(a.top, b.top), std::max(a.right, b.right), std::max(a.bottom, b.bottom) };
}

double IoU(const RECT& a, const RECT& b) {
    long long i = Area(Intersect(a, b));
    long long u = Area(a) + Area(b) - i;
    return u > 0 ? (double)i / (double)u : 0.0;
}

static int EdgeIndex(const std::vector<int>& v, int val) {
    return (int)(std::lower_bound(v.begin(), v.end(), val) - v.begin());
}

static int Width(Span s) { return s.b - s.a + 1; }

ComboGrid BuildCombos(const std::vector<Zone>& zones, int maxSpan) {
    ComboGrid g;
    if (zones.empty()) return g;
    for (auto& z : zones) {
        g.xs.push_back(z.logical.left);
        g.xs.push_back(z.logical.right);
        g.ys.push_back(z.logical.top);
        g.ys.push_back(z.logical.bottom);
    }
    std::sort(g.xs.begin(), g.xs.end());
    g.xs.erase(std::unique(g.xs.begin(), g.xs.end()), g.xs.end());
    std::sort(g.ys.begin(), g.ys.end());
    g.ys.erase(std::unique(g.ys.begin(), g.ys.end()), g.ys.end());
    int nx = (int)g.xs.size() - 1, ny = (int)g.ys.size() - 1;

    // Every zone on its own is always a valid target, whatever its size.
    for (auto& z : zones) {
        Span sx{ EdgeIndex(g.xs, z.logical.left), EdgeIndex(g.xs, z.logical.right) - 1 };
        Span sy{ EdgeIndex(g.ys, z.logical.top), EdgeIndex(g.ys, z.logical.bottom) - 1 };
        if (FindCombo(g, sx, sy) >= 0) continue;  // overlapping duplicates
        g.combos.push_back(Combo{ sx, sy, { z.id }, z.logical, z.actual });
    }

    // Multi-zone rectangles that are an exact union of whole zones.
    for (int x0 = 0; x0 < nx; ++x0)
        for (int x1 = x0; x1 < nx && x1 - x0 < maxSpan; ++x1)
            for (int y0 = 0; y0 < ny; ++y0)
                for (int y1 = y0; y1 < ny && y1 - y0 < maxSpan; ++y1) {
                    Span sx{ x0, x1 }, sy{ y0, y1 };
                    if (FindCombo(g, sx, sy) >= 0) continue;
                    RECT L{ g.xs[x0], g.ys[y0], g.xs[x1 + 1], g.ys[y1 + 1] };
                    Combo c{ sx, sy, {}, L, {} };
                    long long sum = 0;
                    bool bad = false;
                    for (auto& z : zones) {
                        long long in = Area(Intersect(z.logical, L));
                        if (in == 0) continue;
                        if (in != Area(z.logical)) { bad = true; break; }
                        sum += in;
                        c.actual = c.zones.empty() ? z.actual : Union(c.actual, z.actual);
                        c.zones.push_back(z.id);
                    }
                    if (bad || c.zones.size() < 2 || sum != Area(L)) continue;
                    std::sort(c.zones.begin(), c.zones.end());
                    g.combos.push_back(std::move(c));
                }

    auto order = [](Span l, Span r) {
        if (l.a + l.b != r.a + r.b) return l.a + l.b < r.a + r.b;
        return Width(l) < Width(r);
    };
    for (auto& c : g.combos) {
        if (std::find(g.spansX.begin(), g.spansX.end(), c.x) == g.spansX.end()) g.spansX.push_back(c.x);
        if (std::find(g.spansY.begin(), g.spansY.end(), c.y) == g.spansY.end()) g.spansY.push_back(c.y);
    }
    std::sort(g.spansX.begin(), g.spansX.end(), order);
    std::sort(g.spansY.begin(), g.spansY.end(), order);
    return g;
}

int FindCombo(const ComboGrid& g, Span x, Span y) {
    for (int i = 0; i < (int)g.combos.size(); ++i)
        if (g.combos[i].x == x && g.combos[i].y == y) return i;
    return -1;
}

int NeighborMonitor(const std::vector<RECT>& monitors, int from, Dir d) {
    if (from < 0 || from >= (int)monitors.size()) return -1;
    const RECT& f = monitors[from];
    int best = -1;
    long long bestGap = LLONG_MAX, bestOverlap = 0;
    for (int i = 0; i < (int)monitors.size(); ++i) {
        if (i == from) continue;
        const RECT& m = monitors[i];
        long long gap, overlap;
        switch (d) {
        case Dir::Right:
            gap = (long long)m.left - f.right;
            overlap = (long long)std::min(f.bottom, m.bottom) - std::max(f.top, m.top);
            break;
        case Dir::Left:
            gap = (long long)f.left - m.right;
            overlap = (long long)std::min(f.bottom, m.bottom) - std::max(f.top, m.top);
            break;
        case Dir::Down:
            gap = (long long)m.top - f.bottom;
            overlap = (long long)std::min(f.right, m.right) - std::max(f.left, m.left);
            break;
        default:
            gap = (long long)f.top - m.bottom;
            overlap = (long long)std::min(f.right, m.right) - std::max(f.left, m.left);
            break;
        }
        if (gap < -2) continue;  // not beyond that edge (2 px slack for rounding)
        if (overlap <= 0) continue;  // only the corner touches: not in that direction
        if (gap < bestGap || (gap == bestGap && overlap > bestOverlap)) {
            bestGap = gap;
            bestOverlap = overlap;
            best = i;
        }
    }
    return best;
}

int StepCombo(const ComboGrid& g, int cur, Dir d, bool jump) {
    const Combo& c = g.combos[cur];
    bool horiz = d == Dir::Left || d == Dir::Right;
    bool fwd = d == Dir::Right || d == Dir::Down;
    const auto& spans = horiz ? g.spansX : g.spansY;
    Span mine = horiz ? c.x : c.y;
    Span other = horiz ? c.y : c.x;

    int i = (int)(std::find(spans.begin(), spans.end(), mine) - spans.begin());
    std::vector<Span> ahead;
    if (fwd) for (int k = i + 1; k < (int)spans.size(); ++k) ahead.push_back(spans[k]);
    else for (int k = i - 1; k >= 0; --k) ahead.push_back(spans[k]);
    if (jump) {
        ahead.erase(std::remove_if(ahead.begin(), ahead.end(), [&](Span s) { return fwd ? s.a <= mine.b : s.b >= mine.a; }), ahead.end());
        // Prefer a span of the same width, so a single zone jumps to the next single zone.
        std::stable_partition(ahead.begin(), ahead.end(), [&](Span s) { return Width(s) == Width(mine); });
    }
    auto find = [&](Span s, Span o) { return horiz ? FindCombo(g, s, o) : FindCombo(g, o, s); };

    for (Span s : ahead) {
        int r = find(s, other);
        if (r >= 0) return r;
    }
    // Merged cells can make the exact cross span unavailable; take the closest one.
    for (Span s : ahead) {
        int best = -1, bestCost = INT_MAX;
        for (int k = 0; k < (int)g.combos.size(); ++k) {
            const Combo& o = g.combos[k];
            if (!((horiz ? o.x : o.y) == s)) continue;
            Span os = horiz ? o.y : o.x;
            int cost = std::abs(os.a - other.a) + std::abs(os.b - other.b);
            if (cost < bestCost) { bestCost = cost; best = k; }
        }
        if (best >= 0) return best;
    }
    return -1;
}

void CrossSpan(const ComboGrid& g, int cur, Dir d, double& n0, double& n1) {
    const Combo& c = g.combos[cur];
    bool horiz = d == Dir::Left || d == Dir::Right;
    const auto& e = horiz ? g.ys : g.xs;
    double lo = e.front(), len = std::max(1, e.back() - e.front());
    n0 = ((horiz ? c.logical.top : c.logical.left) - lo) / len;
    n1 = ((horiz ? c.logical.bottom : c.logical.right) - lo) / len;
}

int EntryCombo(const ComboGrid& g, Dir travel, double n0, double n1) {
    if (g.combos.empty()) return -1;
    bool horiz = travel == Dir::Left || travel == Dir::Right;
    bool fwd = travel == Dir::Right || travel == Dir::Down;
    const auto& spans = horiz ? g.spansX : g.spansY;
    Span entry = fwd ? spans.front() : spans.back();
    const auto& e = horiz ? g.ys : g.xs;
    double lo = e.front(), len = std::max(1, e.back() - e.front());

    int best = -1;
    double bestScore = -1e9;
    for (int k = 0; k < (int)g.combos.size(); ++k) {
        const Combo& c = g.combos[k];
        if (!((horiz ? c.x : c.y) == entry)) continue;
        double c0 = ((horiz ? c.logical.top : c.logical.left) - lo) / len;
        double c1 = ((horiz ? c.logical.bottom : c.logical.right) - lo) / len;
        double inter = std::max(0.0, std::min(n1, c1) - std::max(n0, c0));
        double uni = std::max(n1, c1) - std::min(n0, c0);
        double score = uni > 0 ? inter / uni : 0;
        score -= std::fabs((c0 + c1) - (n0 + n1)) * 1e-3;  // tie-break on center distance
        if (score > bestScore) { bestScore = score; best = k; }
    }
    return best;
}

int MatchCombo(const ComboGrid& g, const RECT& r, double* iou) {
    int best = -1;
    double bestIoU = 0;
    for (int k = 0; k < (int)g.combos.size(); ++k) {
        double v = IoU(g.combos[k].actual, r);
        if (v > bestIoU) { bestIoU = v; best = k; }
    }
    if (iou) *iou = bestIoU;
    return best;
}

double SizeFit(const RECT& a, const RECT& b) {
    long long aw = std::max(0LL, (long long)a.right - a.left), ah = std::max(0LL, (long long)a.bottom - a.top);
    long long bw = std::max(0LL, (long long)b.right - b.left), bh = std::max(0LL, (long long)b.bottom - b.top);
    long long iw = std::min(aw, bw), ih = std::min(ah, bh);
    long long inter = iw * ih;
    long long uni = aw * ah + bw * bh - inter;
    return uni > 0 ? (double)inter / (double)uni : 0.0;
}

bool RectsOverlap(const RECT& a, const RECT& b) {
    long long w = (long long)std::min(a.right, b.right) - (long long)std::max(a.left, b.left);
    long long h = (long long)std::min(a.bottom, b.bottom) - (long long)std::max(a.top, b.top);
    return w > 0 && h > 0;
}

std::vector<int> AssignToGrid(const ComboGrid& g, const std::vector<WindowTarget>& windows, bool singleOnly) {
    std::vector<int> out(windows.size(), -1);
    if (g.combos.empty()) return out;
    // The actual rects placed so far. Combinations overlap each other (a 2x2 block covers the zones
    // inside it), so a window may only take a combination whose rect is free of these — otherwise two
    // windows would land on top of each other even though they hold different combination indices.
    std::vector<RECT> placed;
    auto isFree = [&](const RECT& r) {
        for (const RECT& p : placed) if (RectsOverlap(r, p)) return false;
        return true;
    };
    // The free single zone a window that has to give up zones shrinks into: the one it covers the
    // most (so it stays where it was), then the one whose centre is nearest, so the choice is
    // deterministic.
    auto bestSingle = [&](const RECT& wr) {
        int best = -1;
        long long bestCover = -1;
        long long bestDist = LLONG_MAX;
        POINT wc{ (wr.left + wr.right) / 2, (wr.top + wr.bottom) / 2 };
        for (int k = 0; k < (int)g.combos.size(); ++k) {
            if (g.combos[k].zones.size() != 1) continue;
            const RECT& r = g.combos[k].actual;
            if (!isFree(r)) continue;
            long long iw = (long long)std::min(wr.right, r.right) - (long long)std::max(wr.left, r.left);
            long long ih = (long long)std::min(wr.bottom, r.bottom) - (long long)std::max(wr.top, r.top);
            long long cover = (iw > 0 && ih > 0) ? iw * ih : 0;
            long long dx = (long long)((r.left + r.right) / 2) - wc.x, dy = (long long)((r.top + r.bottom) / 2) - wc.y;
            long long dist = dx * dx + dy * dy;
            if (cover > bestCover || (cover == bestCover && dist < bestDist)) { bestCover = cover; bestDist = dist; best = k; }
        }
        return best;
    };
    // Another free combination with the same span as the window's current one: a wide window keeps its
    // width when a neighbour already took its combination, by moving to an equivalent free one instead of
    // collapsing. Best match to where it sits, then nearest, so the choice is deterministic.
    auto bestMulti = [&](const RECT& wr, int wantZones) {
        int best = -1;
        double bestIoU = -1;
        long long bestDist = LLONG_MAX;
        POINT wc{ (wr.left + wr.right) / 2, (wr.top + wr.bottom) / 2 };
        for (int k = 0; k < (int)g.combos.size(); ++k) {
            if ((int)g.combos[k].zones.size() != wantZones) continue;
            const RECT& r = g.combos[k].actual;
            if (!isFree(r)) continue;
            double v = IoU(r, wr);
            long long dx = (long long)((r.left + r.right) / 2) - wc.x, dy = (long long)((r.top + r.bottom) / 2) - wc.y;
            long long dist = dx * dx + dy * dy;
            if (v > bestIoU || (v == bestIoU && dist < bestDist)) { bestIoU = v; bestDist = dist; best = k; }
        }
        return best;
    };
    // Biggest first: it finds room for its size before the small ones take what is left.
    std::vector<size_t> order(windows.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return Area(windows[a].rect) > Area(windows[b].rect); });

    // 1. Windows spanning two or more zones claim their combination — and their size — first, while its
    //    rect is still free: the desktop has room for them. Claiming their space before the compact
    //    windows means a window that sits in a single zone yields when it overlaps one of these, instead
    //    of the wide one shrinking. When a neighbour already took this combination, the wide window moves
    //    to another free combination of the same span to keep its width, and shrinks into a single zone
    //    only when no equivalent is left. Skipped when every window has to take a single zone.
    for (size_t i : order) {
        if (singleOnly) break;
        int k = windows[i].keep;
        if (k >= 0 && k < (int)g.combos.size() && g.combos[k].zones.size() > 1) {
            if (isFree(g.combos[k].actual)) {
                out[i] = k;
                placed.push_back(g.combos[k].actual);
            } else {
                int m = bestMulti(windows[i].rect, (int)g.combos[k].zones.size());  // keep the width: another free combination of the same span
                if (m >= 0) { out[i] = m; placed.push_back(g.combos[m].actual); }
                else {
                    int s = bestSingle(windows[i].rect);  // no equivalent left: shrink into the zone it covers most
                    if (s >= 0) { out[i] = s; placed.push_back(g.combos[s].actual); }
                }
            }
        }
    }
    // 2. Windows already in a single zone keep it when it is still free.
    for (size_t i : order) {
        if (out[i] >= 0) continue;
        int k = windows[i].keep;
        if (k >= 0 && k < (int)g.combos.size() && g.combos[k].zones.size() == 1 && isFree(g.combos[k].actual)) {
            out[i] = k;
            placed.push_back(g.combos[k].actual);
        }
    }
    // 3. The rest — floating windows, and the ones that could neither keep nor shrink — take the
    //    free single zone that matches their rect best.
    for (size_t i : order) {
        if (out[i] >= 0) continue;
        int best = -1;
        double bestIoU = -1;
        for (int k = 0; k < (int)g.combos.size(); ++k) {
            if (g.combos[k].zones.size() != 1) continue;
            const RECT& r = g.combos[k].actual;
            if (!isFree(r)) continue;
            double v = IoU(r, windows[i].rect);
            if (v > bestIoU) { bestIoU = v; best = k; }
        }
        if (best < 0) continue;  // no free combination: this window stays where it is
        out[i] = best;
        placed.push_back(g.combos[best].actual);
    }
    return out;
}

void FillEmptyZones(const ComboGrid& g, const std::vector<WindowTarget>& windows, std::vector<int>& plan) {
    if (g.combos.empty() || plan.size() != windows.size()) return;
    // Which window owns each zone id, -1 for a zone that is still free.
    int maxId = -1;
    for (const Combo& c : g.combos)
        for (int z : c.zones) maxId = std::max(maxId, z);
    if (maxId < 0) return;
    std::vector<int> owner(maxId + 1, -1);
    for (size_t i = 0; i < plan.size(); ++i) {
        int k = plan[i];
        if (k < 0 || k >= (int)g.combos.size()) continue;
        for (int z : g.combos[k].zones) owner[z] = (int)i;
    }
    // Largest window first: it claims the space it needs before the small ones take what is left.
    std::vector<size_t> order(windows.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return Area(windows[a].rect) > Area(windows[b].rect); });
    // One zone per step at most, so the loop always ends: every growth takes at least one free zone.
    bool grew = true;
    while (grew) {
        grew = false;
        for (size_t i : order) {
            int k = plan[i];
            if (k < 0) continue;
            // The neighbouring combination that adds the most zones, as long as every zone it adds is
            // free; on a tie the tightest one, so a window never jumps over a zone it does not need.
            int best = -1;
            size_t bestAdded = 0;
            long long bestArea = LLONG_MAX;
            for (int c = 0; c < (int)g.combos.size(); ++c) {
                const Combo& cand = g.combos[c];
                if (cand.zones.size() <= g.combos[k].zones.size()) continue;
                if (!std::includes(cand.zones.begin(), cand.zones.end(), g.combos[k].zones.begin(), g.combos[k].zones.end())) continue;
                bool free = true;
                for (int z : cand.zones)
                    if (owner[z] != -1 && owner[z] != (int)i) { free = false; break; }
                if (!free) continue;
                size_t added = cand.zones.size() - g.combos[k].zones.size();
                long long area = Area(cand.actual);
                if (added > bestAdded || (added == bestAdded && area < bestArea)) { best = c; bestAdded = added; bestArea = area; }
            }
            if (best < 0) continue;
            plan[i] = best;
            for (int z : g.combos[best].zones) owner[z] = (int)i;
            grew = true;
        }
    }
}

// Every zone covered by one of the windows, so the layout fills the desktop. Growing the windows
// cannot always reach that: a window only grows up to the max span, and the zones left over may sit
// where no single window can take them. Then the zones are split into one combination per window
// instead, handed to the windows they match best so they stay as close to where they were as the
// split allows. Returns false when the layout cannot be split into that many combinations; the plan
// is then left as it was.
bool FillAllZones(const ComboGrid& g, const std::vector<WindowTarget>& windows, std::vector<int>& plan) {
    const int n = (int)windows.size();
    if (g.combos.empty() || plan.size() != windows.size() || n <= 0) return false;
    // Zone ids in a dense range, so "covered" is a simple array.
    std::vector<int> zoneIds;
    for (const Combo& c : g.combos)
        for (int z : c.zones)
            if (std::find(zoneIds.begin(), zoneIds.end(), z) == zoneIds.end()) zoneIds.push_back(z);
    std::sort(zoneIds.begin(), zoneIds.end());
    const int zoneCount = (int)zoneIds.size();
    auto indexOf = [&](int z) { return (int)(std::lower_bound(zoneIds.begin(), zoneIds.end(), z) - zoneIds.begin()); };
    // What the current plan already covers. When it is everything, there is nothing to do.
    std::vector<char> covered(zoneCount, 0);
    int coveredCount = 0;
    for (int k : plan) {
        if (k < 0 || k >= (int)g.combos.size()) continue;
        for (int z : g.combos[k].zones) {
            int i = indexOf(z);
            if (!covered[i]) { covered[i] = 1; ++coveredCount; }
        }
    }
    if (coveredCount == zoneCount) return true;
    // The plan is rebuilt from nothing: every combination the search picks replaces the current one.
    std::fill(covered.begin(), covered.end(), (char)0);
    coveredCount = 0;
    // How well each combination matches the best window: used to try the combinations the windows
    // already sit in first, and to hand the chosen ones out afterwards.
    std::vector<double> fit(g.combos.size(), 0.0);
    int maxZones = 0;
    for (int c = 0; c < (int)g.combos.size(); ++c) {
        for (const WindowTarget& w : windows) fit[c] = std::max(fit[c], IoU(g.combos[c].actual, w.rect));
        maxZones = std::max(maxZones, (int)g.combos[c].zones.size());
    }
    if ((long long)n * maxZones < zoneCount) return false;  // not enough windows to cover the zones
    // For every zone, the combinations that contain it, the ones the windows sit in first.
    std::vector<std::vector<int>> combosOfZone(zoneCount);
    for (int c = 0; c < (int)g.combos.size(); ++c)
        for (int z : g.combos[c].zones) combosOfZone[indexOf(z)].push_back(c);
    for (auto& list : combosOfZone)
        std::stable_sort(list.begin(), list.end(), [&](int a, int b) {
            if (fit[a] != fit[b]) return fit[a] > fit[b];
            return g.combos[a].zones.size() > g.combos[b].zones.size();
        });
    // Split the zones into exactly n combinations: take the first uncovered zone, try every
    // combination that holds it, and recurse. Bounded, because a layout can be far too irregular for
    // the split to exist and the search must not run away.
    std::vector<int> chosen;
    int nodes = 0;
    auto search = [&](auto&& self) -> bool {
        if (++nodes > 20000) return false;
        if (coveredCount == zoneCount) return (int)chosen.size() == n;
        int left = n - (int)chosen.size();
        if (left <= 0) return false;
        if (zoneCount - coveredCount > left * maxZones) return false;
        int z = 0;
        while (z < zoneCount && covered[z]) ++z;
        if (z == zoneCount) return false;
        for (int c : combosOfZone[z]) {
            bool clash = false;
            for (int zz : g.combos[c].zones)
                if (covered[indexOf(zz)]) { clash = true; break; }
            if (clash) continue;
            for (int zz : g.combos[c].zones) covered[indexOf(zz)] = 1;
            coveredCount += (int)g.combos[c].zones.size();
            chosen.push_back(c);
            if (self(self)) return true;
            chosen.pop_back();
            coveredCount -= (int)g.combos[c].zones.size();
            for (int zz : g.combos[c].zones) covered[indexOf(zz)] = 0;
        }
        return false;
    };
    if (!search(search)) return false;
    // Hand the combinations to the windows they match best, so a window keeps its place when the
    // split allows it.
    std::vector<int> out(n, -1);
    for (size_t k = 0; k < chosen.size(); ++k) {
        int best = -1;
        double bestFit = -1;
        for (int i = 0; i < n; ++i) {
            if (out[i] >= 0) continue;
            double v = IoU(g.combos[chosen[k]].actual, windows[i].rect);
            if (v > bestFit) { bestFit = v; best = i; }
        }
        if (best < 0) break;
        out[best] = chosen[k];
    }
    for (int i = 0; i < n; ++i)
        if (out[i] < 0) return false;  // should not happen: the split has one combination per window
    plan = std::move(out);
    return true;
}

RECT CascadeRect(const RECT& work, const RECT& zone, int n, int i, int step, int minW, int minH) {
    const int workW = std::max(1, (int)(work.right - work.left));
    const int workH = std::max(1, (int)(work.bottom - work.top));
    int w = std::clamp((int)(zone.right - zone.left), 1, workW);
    int h = std::clamp((int)(zone.bottom - zone.top), 1, workH);
    const int left = std::clamp((int)zone.left, (int)work.left, (int)work.right - w);
    const int top = std::clamp((int)zone.top, (int)work.top, (int)work.bottom - h);
    if (n < 1) n = 1;
    i = std::clamp(i, 0, n - 1);
    step = std::max(1, step);
    minW = std::clamp(minW, 1, w);
    minH = std::clamp(minH, 1, h);
    // The step that keeps the last window inside the work area, and never longer than a title bar.
    // The first window steps in once, so the zone underneath keeps showing its title bar.
    auto axisStep = [&](int size, int from, int to) {
        return std::max(1, std::min(step, (to - from - size) / n));
    };
    int sx = axisStep(w, left, (int)work.right), sy = axisStep(h, top, (int)work.bottom);
    if (sx < step || sy < step) {
        // No room for the full step: shrink the window (keeping the zone's shape) so that every title
        // bar still shows, down to minW x minH.
        int maxW = std::max(minW, (int)work.right - left - n * step);
        int maxH = std::max(minH, (int)work.bottom - top - n * step);
        if (w > maxW || h > maxH) {
            double s = std::min((double)maxW / (double)w, (double)maxH / (double)h);
            w = std::clamp((int)(w * s), minW, maxW);
            h = std::clamp((int)(h * s), minH, maxH);
        }
        sx = axisStep(w, left, (int)work.right);
        sy = axisStep(h, top, (int)work.bottom);
    }
    int x = std::min(left + (i + 1) * sx, (int)work.right - w);
    int y = std::min(top + (i + 1) * sy, (int)work.bottom - h);
    x = std::max(x, (int)work.left);
    y = std::max(y, (int)work.top);
    return RECT{ x, y, x + w, y + h };
}

int MapCombo(const ComboGrid& from, int idx, const ComboGrid& to) {
    if (to.combos.empty()) return -1;
    const Combo& c = from.combos[idx];
    if (from.xs.size() == to.xs.size() && from.ys.size() == to.ys.size()) {
        int k = FindCombo(to, c.x, c.y);
        if (k >= 0 && to.combos[k].zones == c.zones) return k;
    }
    // Compare in layout-relative coordinates (0..1), so a different work area size doesn't matter.
    auto norm = [](const ComboGrid& g, const RECT& r, double out[4]) {
        double x0 = g.xs.front(), y0 = g.ys.front();
        double w = std::max(1, g.xs.back() - g.xs.front()), h = std::max(1, g.ys.back() - g.ys.front());
        out[0] = (r.left - x0) / w;
        out[1] = (r.top - y0) / h;
        out[2] = (r.right - x0) / w;
        out[3] = (r.bottom - y0) / h;
    };
    double a[4], b[4];
    norm(from, c.logical, a);
    int best = -1;
    double bestIoU = -1;
    for (int k = 0; k < (int)to.combos.size(); ++k) {
        norm(to, to.combos[k].logical, b);
        double iw = std::max(0.0, std::min(a[2], b[2]) - std::max(a[0], b[0]));
        double ih = std::max(0.0, std::min(a[3], b[3]) - std::max(a[1], b[1]));
        double inter = iw * ih;
        double uni = (a[2] - a[0]) * (a[3] - a[1]) + (b[2] - b[0]) * (b[3] - b[1]) - inter;
        double v = uni > 0 ? inter / uni : 0;
        if (v > bestIoU) { bestIoU = v; best = k; }
    }
    return best;
}

int ComboAtPoint(const ComboGrid& g, POINT p, int reach) {
    RECT bound{};
    int picked = 0;
    for (auto& c : g.combos) {
        if (c.zones.size() != 1) continue;
        const RECT& r = c.actual;
        long dx = std::max({ r.left - p.x, 0L, p.x - r.right }), dy = std::max({ r.top - p.y, 0L, p.y - r.bottom });
        if (std::max(dx, dy) > reach) continue;
        bound = picked++ ? Union(bound, c.logical) : c.logical;
    }
    if (picked == 0) return ZoneComboAt(g, p);
    Span sx{ EdgeIndex(g.xs, bound.left), EdgeIndex(g.xs, bound.right) - 1 };
    Span sy{ EdgeIndex(g.ys, bound.top), EdgeIndex(g.ys, bound.bottom) - 1 };
    int k = FindCombo(g, sx, sy);
    return k >= 0 ? k : ZoneComboAt(g, p);
}

int SnapResize(const ComboGrid& g, int cur, const RECT& before, const RECT& after, int spacing) {
    if (cur < 0 || cur >= (int)g.combos.size()) return cur;
    const Combo& c = g.combos[cur];
    int half = spacing / 2;  // visible frame edge <-> zone boundary (the middle of the gap)
    // Index of the edge in e[lo..hi] nearest to pos.
    auto nearest = [](const std::vector<int>& e, int lo, int hi, int pos) {
        int best = lo;
        for (int i = lo; i <= hi; ++i)
            if (std::abs(e[i] - pos) < std::abs(e[best] - pos)) best = i;
        return best;
    };
    int nx = (int)g.xs.size() - 1, ny = (int)g.ys.size() - 1;
    Span x = c.x, y = c.y;
    if (after.left != before.left) x.a = nearest(g.xs, 0, x.b, after.left - half);
    if (after.right != before.right) x.b = nearest(g.xs, x.a + 1, nx, after.right + half) - 1;
    if (after.top != before.top) y.a = nearest(g.ys, 0, y.b, after.top - half);
    if (after.bottom != before.bottom) y.b = nearest(g.ys, y.a + 1, ny, after.bottom + half) - 1;
    int k = FindCombo(g, x, y);
    return k >= 0 ? k : cur;
}

int ZoneComboAt(const ComboGrid& g, POINT p) {
    int best = -1;
    long long bestArea = LLONG_MAX, bestDist = LLONG_MAX;
    for (int k = 0; k < (int)g.combos.size(); ++k) {
        const Combo& c = g.combos[k];
        if (c.zones.size() != 1) continue;
        const RECT& r = c.actual;
        if (PtInRect(&r, p)) {
            if (Area(r) < bestArea) { bestArea = Area(r); best = k; bestDist = -1; }
        } else if (bestDist >= 0) {
            long long dx = (r.left + r.right) / 2 - p.x, dy = (r.top + r.bottom) / 2 - p.y;
            if (dx * dx + dy * dy < bestDist) { bestDist = dx * dx + dy * dy; best = k; }
        }
    }
    return best;
}
