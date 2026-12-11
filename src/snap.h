// Window filtering and placement.
#pragma once
#include "combos.h"
#include <string>

// checkProcess = false skips the excluded-app and elevation checks, which open the window's
// process and are slow when done for every window on screen.
// allowMinimized lets a minimized (iconic) window through, so the organizer can restore and place it.
bool IsSnappable(HWND w, const std::vector<std::wstring>& excluded, bool checkProcess = true, bool allowMinimized = false, bool allowCloaked = false);
RECT VisualRect(HWND w);  // window rect without the invisible DWM resize border
// At the start of a move/size loop: is the pointer on the window's edge (a resize) rather than
// inside it, e.g. on the title bar (a move)?
bool PointerOnEdge(HWND w);
void PlaceWindow(HWND w, const RECT& target);
bool IsSelfElevated();
// Whether the window's process runs with administrator rights (true when it can't be inspected).
bool IsWindowElevated(HWND w);
std::wstring ProcessName(HWND w);  // e.g. notepad.exe
std::wstring ProcessPath(HWND w);  // full exe path
