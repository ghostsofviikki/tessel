// Alt + press & drag moves a window: hold Alt and press any mouse button on a window, and
// dragging moves that window under the pointer without activating it. The gapdrag mouse hook
// feeds every low-level event to WinMoveMouse. During the move the right button still picks
// zones (drag-snap is armed with the move and snaps the drop), and Esc drops without snapping.
#pragma once
#include <windows.h>

// One event from the low-level mouse hook (wp = message, pt = cursor position).
// Returns 1 when the event was consumed: an Alt + drag move is under way, or its press just
// started. Anything else returns 0 and the event keeps its normal meaning.
int WinMoveMouse(WPARAM wp, POINT pt);
bool WinMoveActive();
void WinMoveCancel();  // Esc: drop the window where it is; the release that follows is swallowed
