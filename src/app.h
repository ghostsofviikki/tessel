// State and actions shared by the tray app, the settings window and the editor glue (defined in main.cpp).
#pragma once
#include "layout.h"
#include <string>
#include <vector>

struct Config {
    bool enabled = true;                     // Win+Arrow snapping on/off
    std::wstring edgeH = L"monitor";         // monitor | wrap | stop
    std::wstring edgeV = L"monitor";         // monitor | off: Win+Up/Down at the top/bottom edge
    std::wstring upAtTop = L"maximize";      // no monitor above: maximize | stop
    std::wstring downAtBottom = L"minimize"; // no monitor below: minimize | stop
    int maxSpan = 2;
    bool altJump = true;
    bool overlay = true;
    int overlayMs = 200;
    COLORREF overlayColor = RGB(0x00, 0x78, 0xD7);  // zone color
    int overlayAlpha = 90;
    std::vector<std::wstring> excluded;
    std::wstring layoutsDir;
    std::wstring editorHotkey = L"win+shift+z";
    std::wstring organizeHotkey = L"win+shift+o";  // one press: every open window into the zones
    std::wstring snapHotkey = L"win";   // modifiers held for arrow snapping; empty turns it off
    std::wstring jumpHotkey = L"alt";   // extra modifiers for a whole-zone jump; empty turns it off
    bool reflow = true;
    bool snapNew = true;        // move newly opened windows into the grid
    bool rememberZones = true;  // ...into the zone that app used last
    bool adminTask = false;      // the run-elevated logon task is registered
    bool startWithWindows = false; // Start with Windows wanted (Run entry, or the admin task while elevated)
    bool dragSnap = true;       // drag + right button shows zones, drop snaps
    bool snapOnRelease = false; // letting go of a dragged window snaps it into the closest zone
    bool snapArea = true;       // zone snapping: the two/four-zone area reaches into the zones...
    int snapAreaPx = 20;        // ...by this many pixels (at 100% scaling)
    bool gapDrag = true;        // drag the gap between snapped windows to resize them
    int edgeResize = 1;         // dragging a snapped window's edge: 0 free, 1 snap to whole zones, 2 move the zone line
};

extern HINSTANCE g_inst;
extern Config g_cfg;
extern LayoutDB g_db;
extern std::vector<MonCtx> g_mons;
extern std::wstring g_iniPath;

void Reload();
void OpenEditorFor(size_t mon, bool fresh);
void ApplyLayoutFor(size_t mon, size_t layout);
void ApplyTemplateFor(size_t mon, size_t tmpl);
void DeleteLayout(size_t layout, HWND owner);
// Writes one tes.ini value and reloads.
void SetSetting(const wchar_t* key, const std::wstring& value);
// While the settings window captures a new shortcut: stop the registered hotkeys and the
// keyboard hook, so the pressed keys reach the capture instead of doing something else.
void SuspendHotkeys();
void ResumeHotkeys();
void SaveZoneColor(COLORREF c);
bool AutostartEnabled();
void SetAutostart(bool on);
// Restarts Tes with administrator rights (needed for elevated windows) or without them.
void SetAdminMode(bool on);
size_t MonitorUnderCursor();
const CustomLayout* AppliedCustom(const MonCtx& m);
std::wstring Widen(const std::string& s);
// The combination a window sits in on this monitor's layout, or -1.
int CurrentCombo(HWND w, const MonCtx& m);
// Saves a changed grid for the monitor's current custom layout and reloads.
void SaveLayoutGrid(size_t mon, const GridInfo& g);
