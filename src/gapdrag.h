// Gap dragging: press in the empty gap between snapped windows and drag to move that divider
// of the layout. The windows on both sides resize live; letting go saves the layout.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

void GapDragInit(HINSTANCE inst);
void GapDragShutdown();
// Monitors were rebuilt (display hot-plug, work-area change): drop cached window snapshots and
// monitor indices. An unfinished drag is cancelled, since its monitor may be gone.
void GapDragReload();
bool GapDragActive();
// Resizing a snapped window by its edge moves the zone divider under that edge instead
// (EVENT_SYSTEM_MOVESIZESTART / END). Does nothing for moves or windows not in a zone.
void GapResizeStart(HWND w);
void GapResizeEnd(HWND w);
void GapDragCancel();  // Esc: puts the windows and the layout back
// Test entry without real mouse input. phase 0 = press at p, 1 = move to p, 2 = release, 3 = cancel,
// 4 = hover at p (returns whether the faint bar shows), 5 = whether any bar is visible.
// Otherwise returns whether a gap drag is (or was, for phase 0) under way.
int GapDragTest(int phase, POINT p);
