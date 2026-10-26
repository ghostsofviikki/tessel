// Window filtering and placement.
#pragma once
#include "combos.h"
#include <string>

// checkProcess = false skips the excluded-app and elevation checks, which open the window's
// process and are slow when done for every window on screen.
bool IsSnappable(HWND w, const std::vector<std::wstring>& excluded, bool checkProcess = true);
RECT VisualRect(HWND w);  // window rect without the invisible DWM resize border
void PlaceWindow(HWND w, const RECT& target);
bool IsSelfElevated();
std::wstring ProcessName(HWND w);  // e.g. notepad.exe
std::wstring ProcessPath(HWND w);  // full exe path
