// Alt+drag-to-move tests (tests/winmove_test.cpp). Runs in a sandbox: no hooks, no real mouse.
// winmove.cpp is compiled in directly; its few externals (g_cfg, IsSnappable, DragSnap*) are
// stubbed here so the test can record what the move code does to drag-snap. The window being
// moved is a real window created in this process and injected via WinMoveTestTarget, so the
// geometry math (grab offset, 1:1 tracking, final landing) is exercised for real.
#include "../src/winmove.h"
#include "../src/app.h"
#include <cstdio>
#include <string>
#include <vector>

static int g_fail = 0, g_pass = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (cond) ++g_pass;                                             \
        else { ++g_fail; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)

// --- stubs for winmove.cpp's externals ---------------------------------------------

Config g_cfg;  // defined here instead of main.cpp

// Recorded drag-snap interactions.
static int g_snapStart = 0, g_snapCancel = 0, g_snapEnd = 0, g_snapPost = 0;
static bool g_snapWants = false;   // what the next drop decides: snap, or a plain drop
static HWND g_lastEndWnd = nullptr;
static RECT g_rectAtPost{};        // the window rect at the moment the snap was posted
static std::vector<std::wstring> g_lastExcluded;  // what IsSnappable was called with

bool IsSnappable(HWND w, const std::vector<std::wstring>& excluded, bool, bool, bool) {
    g_lastExcluded = excluded;
    // The real one rules out excluded apps by process name; here the class name stands in.
    wchar_t cls[64] = {};
    GetClassNameW(w, cls, 63);
    for (const auto& e : excluded)
        if (e == cls) return false;
    return true;
}
void DragSnapStart(HWND) { ++g_snapStart; }
void DragSnapCancel() { ++g_snapCancel; }
bool DragSnapEndSplit(HWND w, POINT, size_t& mon, int& combo) {
    ++g_snapEnd;
    g_lastEndWnd = w;
    mon = 0;
    combo = 0;
    return g_snapWants;
}
void DragSnapPostPlace(HWND w, size_t, int) {
    ++g_snapPost;
    // Called by the mover thread after it has landed the final position: record where the
    // window is at that moment, so the test can check the snap was the last word.
    GetWindowRect(w, &g_rectAtPost);
}

// --- helpers ------------------------------------------------------------------------

static HWND g_wnd = nullptr;
static const wchar_t* kCls = L"WinMoveTestClass";

static void Pump() {  // let the window process its position changes
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

static RECT Rect(HWND w) {
    RECT r;
    GetWindowRect(w, &r);
    Pump();
    GetWindowRect(w, &r);
    return r;
}

static void Reset() {
    g_snapStart = g_snapCancel = g_snapEnd = g_snapPost = 0;
    g_snapWants = false;
    g_lastEndWnd = nullptr;
    WinMoveTestKeys(0, 0, 0, 0);  // no keys/buttons held, nothing injected beyond that
    WinMoveTestReset();           // no move left armed / no swallowed release from the last test
    g_cfg.altDragMove = true;
    g_cfg.excluded.clear();
    if (g_wnd) {  // back to the start rect, so every test's grab offsets are the same
        SetWindowPos(g_wnd, nullptr, 200, 200, 400, 300, SWP_NOACTIVATE | SWP_NOZORDER);
        Pump();
    }
    WinMoveTestTarget(g_wnd, nullptr);
}

static void MakeWindow() {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kCls;
    RegisterClassW(&wc);
    g_wnd = CreateWindowExW(0, kCls, L"winmove test", WS_OVERLAPPEDWINDOW,
        200, 200, 400, 300, nullptr, nullptr, wc.hInstance, nullptr);
    SetWindowPos(g_wnd, nullptr, 200, 200, 400, 300, SWP_NOACTIVATE | SWP_NOZORDER);
    Pump();
}

// --- tests --------------------------------------------------------------------------

// No Alt: a press is a normal press, the move code stays out.
static void TestNoAlt() {
    Reset();
    POINT pt = { 300, 250 };
    CHECK(WinMoveMouse(WM_LBUTTONDOWN, pt) == 0);
    CHECK(!WinMoveActive());
    CHECK(g_snapStart == 0);
    WinMoveTestKeys(-1, -1, -1, -1);  // back to real key state (none held in CI)
}

// Alt + left press on a window: consumed, move armed, drag-snap started.
static void TestAltPressStarts() {
    Reset();
    WinMoveTestKeys(1, 1, 0, 0);
    POINT pt = { 300, 250 };
    CHECK(WinMoveMouse(WM_LBUTTONDOWN, pt) == 1);
    CHECK(WinMoveActive());
    CHECK(WinMoveStartVk() == VK_LBUTTON);
    CHECK(g_snapStart == 1);
    CHECK(g_snapCancel == 0 && g_snapEnd == 0);
}

// Moving tracks the pointer 1:1 with the grab offset preserved, and the move is NOT consumed
// (a consumed move would freeze the physical cursor). Positions land via the mover thread, so
// each move is flushed before the window position is asserted.
static void TestMoveTracks() {
    Reset();
    WinMoveTestKeys(1, 1, 0, 0);
    POINT press = { 300, 250 };  // window at (200,200): grab = (100,50)
    CHECK(WinMoveMouse(WM_LBUTTONDOWN, press) == 1);
    CHECK(WinMoveMouse(WM_MOUSEMOVE, { 600, 450 }) == 0);
    WinMoveTestFlush();
    RECT r = Rect(g_wnd);
    CHECK(r.left == 500 && r.top == 400);  // (600,450) - grab(100,50)
    CHECK(WinMoveMouse(WM_MOUSEMOVE, { 601, 451 }) == 0);
    WinMoveTestFlush();
    r = Rect(g_wnd);
    CHECK(r.left == 501 && r.top == 401);
}

// Another button during the move: press and release are both swallowed, the move continues.
static void TestOtherButtonSwallowed() {
    Reset();
    WinMoveTestKeys(1, 1, 0, 0);
    CHECK(WinMoveMouse(WM_LBUTTONDOWN, { 300, 250 }) == 1);
    CHECK(WinMoveMouse(WM_RBUTTONDOWN, { 320, 260 }) == 1);  // swallowed, move continues
    CHECK(WinMoveActive());
    CHECK(WinMoveMouse(WM_RBUTTONUP, { 320, 260 }) == 1);    // swallowed too
    CHECK(WinMoveActive());
    CHECK(g_snapEnd == 0);
    // The starting button's release ends it: final position applied, snap unwound.
    CHECK(WinMoveMouse(WM_LBUTTONUP, { 500, 400 }) == 1);
    CHECK(!WinMoveActive());
    CHECK(g_snapEnd == 1 && g_lastEndWnd == g_wnd);
    CHECK(g_snapCancel == 0);  // a normal drop snaps, it is not cancelled
    WinMoveTestFlush();        // the drop lands on the mover thread
    RECT r = Rect(g_wnd);
    CHECK(r.left == 400 && r.top == 350);  // (500,400) - grab(100,50)
}

// Swapped-button start: the right button starts the move, left press/release are swallowed.
static void TestRightButtonStarts() {
    Reset();
    WinMoveTestKeys(1, 0, 1, 0);
    CHECK(WinMoveMouse(WM_RBUTTONDOWN, { 300, 250 }) == 1);
    CHECK(WinMoveActive());
    CHECK(WinMoveStartVk() == VK_RBUTTON);
    CHECK(WinMoveMouse(WM_LBUTTONDOWN, { 310, 255 }) == 1);  // swallowed
    CHECK(WinMoveActive());
    CHECK(WinMoveMouse(WM_LBUTTONUP, { 310, 255 }) == 1);    // swallowed
    CHECK(WinMoveActive());
    CHECK(WinMoveMouse(WM_RBUTTONUP, { 400, 300 }) == 1);    // ends it
    CHECK(!WinMoveActive());
    CHECK(g_snapEnd == 1);
}

// Middle button can start a move too.
static void TestMiddleButton() {
    Reset();
    WinMoveTestKeys(1, 0, 0, 1);
    CHECK(WinMoveMouse(WM_MBUTTONDOWN, { 300, 250 }) == 1);
    CHECK(WinMoveStartVk() == VK_MBUTTON);
    CHECK(WinMoveMouse(WM_MBUTTONUP, { 400, 300 }) == 1);
    CHECK(!WinMoveActive());
    CHECK(g_snapEnd == 1);
}

// Another button already held when Alt+press arrives: not ours (native move/resize loop or
// gap drag), the press keeps its normal meaning.
static void TestOtherButtonHeldFirst() {
    Reset();
    WinMoveTestKeys(1, 1, 1, 0);  // Alt + left AND right held
    POINT pt = { 300, 250 };
    CHECK(WinMoveMouse(WM_RBUTTONDOWN, pt) == 0);
    CHECK(!WinMoveActive());
    WinMoveTestKeys(1, 1, 0, 0);
    CHECK(WinMoveMouse(WM_LBUTTONDOWN, pt) == 1);  // only Alt+left now: ours
    CHECK(WinMoveActive());
}

// Esc cancels: drag-snap unwound with cancel, and the release that follows is swallowed so the
// app never sees an orphan release. After that, gestures work again.
static void TestEscCancel() {
    Reset();
    WinMoveTestKeys(1, 1, 0, 0);
    CHECK(WinMoveMouse(WM_LBUTTONDOWN, { 300, 250 }) == 1);
    WinMoveCancel();
    CHECK(!WinMoveActive());
    CHECK(g_snapCancel == 1);
    CHECK(g_snapEnd == 1);
    // The swallowed release: consumed once, then the flag clears.
    CHECK(WinMoveMouse(WM_LBUTTONUP, { 300, 250 }) == 1);
    CHECK(WinMoveMouse(WM_LBUTTONUP, { 300, 250 }) == 0);
    // A fresh gesture still arms.
    WinMoveTestKeys(1, 1, 0, 0);
    CHECK(WinMoveMouse(WM_LBUTTONDOWN, { 300, 250 }) == 1);
    CHECK(WinMoveActive());
    WinMoveCancel();
}

// A lost release must not freeze Alt+drag: pressing the same button again while a move is
// under way heals it (cancel, no snap) and arms a fresh move from that press.
static void TestStuckMoveHeals() {
    Reset();
    WinMoveTestKeys(1, 1, 0, 0);
    CHECK(WinMoveMouse(WM_LBUTTONDOWN, { 300, 250 }) == 1);
    CHECK(WinMoveMouse(WM_MOUSEMOVE, { 350, 280 }) == 0);
    // Same button "pressed" again with no release in between (the release was dropped).
    CHECK(WinMoveMouse(WM_LBUTTONDOWN, { 360, 290 }) == 1);
    CHECK(WinMoveActive());                      // fresh move armed from this press
    CHECK(g_snapCancel == 1);                    // stale one cancelled, not snapped
    CHECK(g_snapStart == 2);                     // and a fresh drag-snap started
    CHECK(g_snapEnd == 0);
    CHECK(WinMoveMouse(WM_LBUTTONUP, { 400, 300 }) == 1);
    CHECK(!WinMoveActive());
    CHECK(g_snapEnd == 1 && g_snapCancel == 1);
}

// The window dying mid-move unwinds drag-snap with a cancel instead of leaving it armed.
static void TestWindowDies() {
    Reset();
    WinMoveTestKeys(1, 1, 0, 0);
    CHECK(WinMoveMouse(WM_LBUTTONDOWN, { 300, 250 }) == 1);
    DestroyWindow(g_wnd);
    g_wnd = nullptr;
    WinMoveTestTarget(nullptr, nullptr);
    // Any event at all must notice the death and clean up.
    WinMoveTestKeys(1, 1, 0, 0);
    POINT pt = { 300, 250 };
    CHECK(WinMoveMouse(WM_MOUSEMOVE, pt) == 0);
    CHECK(!WinMoveActive());
    CHECK(g_snapCancel == 1);
    CHECK(g_snapEnd == 1);
    MakeWindow();  // rebuild the window: the tests after this one move a real window again
}

// altDragMove off: every press is a normal press.
static void TestDisabled() {
    Reset();
    g_cfg.altDragMove = false;
    WinMoveTestKeys(1, 1, 0, 0);
    CHECK(WinMoveMouse(WM_LBUTTONDOWN, { 300, 250 }) == 0);
    CHECK(!WinMoveActive());
    g_cfg.altDragMove = true;
}

// The excluded list is honoured: a window whose class is excluded is not movable, and the
// override list (not g_cfg.excluded) is what the filter sees.
static void TestExcluded() {
    Reset();
    std::vector<std::wstring> excl = { kCls };
    WinMoveTestTarget(g_wnd, &excl);
    WinMoveTestKeys(1, 1, 0, 0);
    POINT pt = { 300, 250 };
    CHECK(WinMoveMouse(WM_LBUTTONDOWN, pt) == 0);
    CHECK(!WinMoveActive());
    CHECK(g_lastExcluded == excl);  // the override reached IsSnappable
    // Not excluded: movable again.
    excl.clear();
    WinMoveTestTarget(g_wnd, &excl);
    CHECK(WinMoveMouse(WM_LBUTTONDOWN, pt) == 1);
    CHECK(WinMoveActive());
    WinMoveCancel();
}

// Wheel and other events during a move pass through; WinMoveStartVk is 0 when idle.
static void TestPassThrough() {
    Reset();
    CHECK(WinMoveStartVk() == 0);
    WinMoveTestKeys(1, 1, 0, 0);
    CHECK(WinMoveMouse(WM_LBUTTONDOWN, { 300, 250 }) == 1);
    CHECK(WinMoveMouse(WM_MOUSEWHEEL, { 300, 250 }) == 0);
    CHECK(WinMoveActive());
    WinMoveCancel();
}

// The snap placement is posted only after the final position has landed: the snap must be the
// last word on where the window goes. Posting it straight from the hook let a move that was
// still in flight land after the snap and push the window back out to the drop point, which
// left a snapped window floating. A move stored right before the release makes that race real.
static void TestSnapPostedAfterFinalPosition() {
    Reset();
    g_snapWants = true;  // the drop decides to snap
    WinMoveTestKeys(1, 1, 0, 0);
    CHECK(WinMoveMouse(WM_LBUTTONDOWN, { 300, 250 }) == 1);
    CHECK(WinMoveMouse(WM_MOUSEMOVE, { 650, 480 }) == 0);  // in flight when the drop arrives
    CHECK(WinMoveMouse(WM_LBUTTONUP, { 700, 500 }) == 1);
    CHECK(g_snapEnd == 1);
    WinMoveTestFlush();  // let the mover thread land the position and post the snap
    CHECK(g_snapPost == 1);
    // At the moment the snap was posted the window was already at the drop position.
    CHECK(g_rectAtPost.left == 600 && g_rectAtPost.top == 450);  // (700,500) - grab(100,50)
    RECT r = Rect(g_wnd);
    CHECK(r.left == 600 && r.top == 450);  // and the stale move did not land after it
    g_snapWants = false;
}

// A plain drop (no snap) still lands the window where the pointer let go.
static void TestPlainDropLands() {
    Reset();
    WinMoveTestKeys(1, 1, 0, 0);
    CHECK(WinMoveMouse(WM_LBUTTONDOWN, { 300, 250 }) == 1);
    CHECK(WinMoveMouse(WM_MOUSEMOVE, { 500, 400 }) == 0);
    CHECK(WinMoveMouse(WM_LBUTTONUP, { 520, 420 }) == 1);
    CHECK(g_snapEnd == 1 && g_snapPost == 0);
    WinMoveTestFlush();
    RECT r = Rect(g_wnd);
    CHECK(r.left == 420 && r.top == 370);  // (520,420) - grab(100,50)
}

int main() {
    MakeWindow();
    TestNoAlt();
    TestAltPressStarts();
    TestMoveTracks();
    TestOtherButtonSwallowed();
    TestRightButtonStarts();
    TestMiddleButton();
    TestOtherButtonHeldFirst();
    TestEscCancel();
    TestStuckMoveHeals();
    TestWindowDies();
    TestDisabled();
    TestExcluded();
    TestPassThrough();
    TestSnapPostedAfterFinalPosition();
    TestPlainDropLands();
    if (g_wnd) DestroyWindow(g_wnd);
    printf("winmove_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
