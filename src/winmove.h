// Alt + press & drag moves a window: hold Alt and press any mouse button on a window, and
// dragging moves that window under the pointer without activating it. The gapdrag mouse hook
// feeds every low-level event to WinMoveMouse. During the move the other button still picks
// zones (drag-snap is armed with the move and snaps the drop), and Esc drops without snapping.
// A maximized window is restored on the first movement (like a title-bar drag), so it can be
// dragged to another monitor too; a press and release with no movement leaves it maximized.
// Positions are applied by a latest-wins worker thread, synchronously, so the window chases the
// pointer 1:1 even when the target app is slow to process moves.
#pragma once
#include <windows.h>
#include <string>
#include <vector>

// One event from the low-level mouse hook (wp = message, pt = cursor position).
// Returns 1 when the event was consumed: an Alt + drag move is under way, or its press just
// started. Anything else returns 0 and the event keeps its normal meaning.
int WinMoveMouse(WPARAM wp, POINT pt);
bool WinMoveActive();
// The button that started the current move, or 0 when no move is under way. The drag-snap hook
// uses this to recognise the other button (the zone toggle) and the release that must be
// passed on instead of swallowed (only the release of the starting button can end the move —
// see dragsnap.cpp).
UINT WinMoveStartVk();
void WinMoveCancel();  // Esc: drop the window where it is; the release that follows is swallowed
// Test-only (sandbox tests, see tests/winmove_test.cpp): inject virtual key states instead of
// reading the hardware. Each argument: 0 up, 1 down, -1 read the real state. The app never calls
// this; with the defaults (-1) the key state comes from GetAsyncKeyState exactly as before.
void WinMoveTestKeys(int alt, int lbutton, int rbutton, int mbutton);
// Test-only: override the window Tes moves and the excluded-window check for sandbox tests.
// Pass nullptr (or an empty vector) to fall back to the real lookup. Never called by the app.
void WinMoveTestTarget(HWND w, const std::vector<std::wstring>* excluded);
// Test-only: drop any move state (window under move, swallowed-release flag) so a new gesture
// starts clean. Never called by the app; the app's state machine never needs it.
void WinMoveTestReset();
// Test-only: wait until the mover thread has applied every stored move and queued drop, so a
// test can assert the window position right after feeding moves. Pumps messages while waiting
// (the test's target window lives on the calling thread). Never called by the app.
void WinMoveTestFlush();
