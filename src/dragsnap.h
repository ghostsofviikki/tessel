// Mouse snapping: while dragging a window, the right button shows the zones; dropping snaps
// the window to the zone, gap (two zones) or corner (four zones) under the cursor.
#pragma once
#include "layout.h"
#include <functional>
#include <windows.h>

// Posted to the place window when a drop must not run inside the low-level mouse hook (see
// DragSnapEndSplit / DragSnapPostPlace): lParam is a SnapPlace* the receiver owns and must
// delete after use.
#define WM_TES_SNAP_PLACE (WM_APP + 20)
struct SnapPlace { HWND w; size_t mon; int combo; };

// onSnap places the window and records it; it is called when a drop lands on a zone.
// placeWnd receives deferred drops (WM_TES_SNAP_PLACE); with nullptr every drop runs inline.
void DragSnapInit(HINSTANCE inst, std::function<void(HWND, const MonCtx&, int)> onSnap, HWND placeWnd = nullptr);
void DragSnapStart(HWND w);  // EVENT_SYSTEM_MOVESIZESTART
void DragSnapEnd(HWND w);    // EVENT_SYSTEM_MOVESIZEEND
// The drop was decided inside the low-level mouse hook (Alt+drag release), where a placement
// must not run: a hung target app would block the hook chain and Windows would drop Tes's
// hooks silently. DragSnapEndSplit ends the drag and returns true when the drop snaps, with
// the monitor and combination to place w into; pt is the pointer at the drop. The caller
// lands the drop position first and then calls DragSnapPostPlace, so the snap placement is
// always the last word on where the window ends up (a move still in flight can never land
// after it and push the snapped window back out to the drop point).
bool DragSnapEndSplit(HWND w, POINT pt, size_t& mon, int& combo);
void DragSnapPostPlace(HWND w, size_t mon, int combo);  // posts to placeWnd; any thread
void DragSnapCancel();       // Escape pressed while dragging: drop without snapping
void DragSnapReload();       // the layout changed under a drag: drop the stale zone target
// Test entry: runs a drag of w with the zones on, pointing at p, without real mouse input.
// keepOpen leaves the zones on screen (call again with keepOpen = false to drop).
void DragSnapTest(HWND w, POINT p, bool keepOpen);
// Test entry: a move ends with no right-click, so snap_on_release (if on) picks the zone.
void DragSnapReleaseTest(HWND w);
// Pixels the two-zone/four-zone area reaches from a gap into the zones (0 = gap only), at this monitor's DPI.
int SnapReach(const MonCtx& m);
