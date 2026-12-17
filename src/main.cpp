// Tes — zone snapping with Win+Arrow half steps through zone combinations.
#include "app.h"
#include "admin.h"
#include "crash.h"
#include "dragsnap.h"
#include "editor.h"
#include "gapdrag.h"
#include "icon.h"
#include "layout.h"
#include "preview.h"
#include "settings.h"
#include "snap.h"
#include "store.h"
#include "version.h"
#include "winmove.h"
#include <shellapi.h>
#include <shlobj.h>
#include <shellscalingapi.h>
#include <dwmapi.h>
#include <UIAutomation.h>
#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
#include <climits>
#include <cstdio>
#include <cwctype>
#include <mutex>
#include <sstream>

static constexpr UINT WM_APP_SNAP = WM_APP + 1;
static constexpr UINT WM_APP_TRAY = WM_APP + 2;
static constexpr UINT WM_APP_FSCHANGE = WM_APP + 3;
static constexpr UINT WM_APP_SNAP_WINDOW = WM_APP + 4;  // test entry: wParam = dir | jump << 8, lParam = HWND
static constexpr UINT WM_APP_DRAG_TEST = WM_APP + 5;    // test entry: wParam = x | y << 16 | keepOpen << 31, lParam = HWND
static constexpr UINT WM_APP_GAP_TEST = WM_APP + 6;     // test entry: wParam = x | y << 16, lParam = phase; returns 1 if active
static constexpr UINT WM_APP_RESIZE_TEST = WM_APP + 7;  // test entry: wParam = 0 start / 1 end of an edge resize, lParam = HWND
static constexpr UINT WM_APP_HITTEST = WM_APP + 8;      // test entry: lParam = HWND; returns 1 when the cursor is on an edge
static constexpr UINT WM_APP_AUTOSNAP_TEST = WM_APP + 9;  // test entry: a move ended without the right button, lParam = HWND
static constexpr UINT WM_APP_ADMIN_HINT = WM_APP + 10; // an elevated window got Win+Arrow while Tes runs normally
static constexpr UINT WM_APP_ORGANIZE = WM_APP + 11;   // the organize hotkey fired from the keyboard hook
static constexpr UINT_PTR TIMER_RELOAD = 1, TIMER_OVERLAY = 2;
enum { ID_SETTINGS = 100, ID_ORGANIZE, ID_ADMIN, ID_EXIT, ID_ABOUT };
static constexpr int HOTKEY_EDITOR = 1, HOTKEY_ORGANIZE = 2;

HINSTANCE g_inst;
static HWND g_hwnd, g_overlay;
static HHOOK g_hook;
Config g_cfg;
static CRITICAL_SECTION g_dirCs;      // guards g_watchDir: Reload writes, the watch thread reads
static std::wstring g_watchDir;       // the layouts dir the file watcher follows
LayoutDB g_db;
static std::string g_dbError;
std::vector<MonCtx> g_mons;
static std::string g_vd;
static std::wstring g_exeDir;
std::wstring g_iniPath;
static UINT WM_TASKBARCREATED;
static HICON g_icon;

// ---------- config ----------

static const char* kDefaultIni =
    "; Tes settings. Saved changes are picked up automatically.\r\n"
    "[tes]\r\n"
    "; Win+Arrow snapping on (1) or off (0)\r\n"
    "enabled=1\r\n"
    "; What Win+Left/Right does at the edge of a monitor: monitor (hop to the next monitor), wrap, stop\r\n"
    "edge_horizontal=monitor\r\n"
    "; Win+Up/Down follow the display arrangement the same way: monitor hops to the monitor above/below;\r\n"
    "; off keeps them on this monitor\r\n"
    "edge_vertical=monitor\r\n"
    "; With no monitor above/below: Win+Up maximizes / stops, Win+Down minimizes / stops\r\n"
    "up_at_top=maximize\r\n"
    "down_at_bottom=minimize\r\n"
    "; Largest combination, in cells per axis. 2 = singles, pairs and 2x2 blocks. 3 also allows full rows of 3.\r\n"
    "max_span=2\r\n"
    "; Win+Alt+Arrow jumps a whole zone at a time instead of a half step\r\n"
    "alt_jump=1\r\n"
    "; When a layout changes (gap, sizes, rows/columns), move snapped windows into the new zones\r\n"
    "reflow_windows=1\r\n"
    "; Move newly opened windows into the grid: the zone the app used last, otherwise the closest empty\r\n"
    "; zone; when no zone is free, cascade over the zone it would have taken\r\n"
    "snap_new_windows=1\r\n"
    "remember_app_zones=1\r\n"
    "; While dragging a window, the right mouse button shows the zones; drop to snap\r\n"
    "drag_snap=1\r\n"
    "; Letting go of a dragged window snaps it into the closest zone (no right-click needed)\r\n"
    "snap_on_release=0\r\n"
    "; Zone snapping: the area that snaps to two zones (gap) or four (corner) reaches this many px into the zones\r\n"
    "snap_area=1\r\n"
    "snap_area_px=20\r\n"
    "; Drag the gap (or the seam, when spacing is off) between snapped windows to resize them;\r\n"
    "; moves that divider of the layout\r\n"
    "gap_drag=1\r\n"
    "; Dragging a snapped window's edge: snap (grows/shrinks by whole zones, past half a zone takes it),\r\n"
    "; line (moves the zone line, resizing the neighbours too), off (free resize). Shift swaps snap and line.\r\n"
    "edge_resize=snap\r\n"
    "; Middle-click a window's title bar to close it: 0 off, 1 normal title bars only (a browser with\r\n"
    "; its tab strip then keeps closing the tab you middle-click), 2 every window - on a browser tab\r\n"
    "; the tab closes instead of the window (Tes asks UI Automation where the click landed)\r\n"
    "middle_click_close=2\r\n"
    "; Alt + press & drag on a window moves it; any mouse button can start the drag\r\n"
    "alt_drag_move=1\r\n"
    "; Briefly highlight the target rectangle\r\n"
    "overlay=1\r\n"
    "overlay_ms=200\r\n"
    "; Zone color, used by the snap highlight and the layout editor (also settable from the tray menu)\r\n"
    "overlay_color=#0078D7\r\n"
    "overlay_alpha=90\r\n"
    "; Apps to ignore, ';'-separated, matched as part of the exe name (e.g. notepad;game.exe)\r\n"
    "excluded=\r\n"
    "; Folder with applied-layouts.json / custom-layouts.json (FancyZones format).\r\n"
    "; Empty = %LOCALAPPDATA%\\Tes\\layouts. Set it to PowerToys' FancyZones folder to share layouts with FancyZones.\r\n"
    "layouts_dir=\r\n"
    "; Opens the layout editor on the monitor under the mouse. Modifiers win/ctrl/alt/shift + a key (letter, digit, `, f1-f12).\r\n"
    "editor_hotkey=win+shift+z\r\n"
    "; One press puts every open window into the zones of its monitor\r\n"
    "organize_hotkey=ctrl+win+o\r\n";

static std::wstring IniStr(const wchar_t* key, const wchar_t* def) {
    wchar_t buf[2048];
    GetPrivateProfileStringW(L"tes", key, def, buf, 2048, g_iniPath.c_str());
    return buf;
}

static std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

static std::wstring Trim(const std::wstring& s) {
    size_t a = s.find_first_not_of(L" \t"), b = s.find_last_not_of(L" \t");
    return a == std::wstring::npos ? std::wstring() : s.substr(a, b - a + 1);
}

static void LoadConfig() {
    if (GetFileAttributesW(g_iniPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        HANDLE f = CreateFileW(g_iniPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD n;
            WriteFile(f, kDefaultIni, (DWORD)strlen(kDefaultIni), &n, nullptr);
            CloseHandle(f);
        }
    }
    Config c;
    c.enabled = GetPrivateProfileIntW(L"tes", L"enabled", 1, g_iniPath.c_str()) != 0;
    c.edgeH =Lower(IniStr(L"edge_horizontal", L"monitor"));
    c.edgeV = Lower(IniStr(L"edge_vertical", L"monitor"));
    c.upAtTop = Lower(IniStr(L"up_at_top", L"maximize"));
    c.downAtBottom = Lower(IniStr(L"down_at_bottom", L"minimize"));
    c.maxSpan = std::max(1, (int)GetPrivateProfileIntW(L"tes", L"max_span", 2, g_iniPath.c_str()));
    c.altJump = GetPrivateProfileIntW(L"tes", L"alt_jump", 1, g_iniPath.c_str()) != 0;
    c.overlay = GetPrivateProfileIntW(L"tes", L"overlay", 1, g_iniPath.c_str()) != 0;
    // A 0 ms timer never fires, which would leave the flash overlay on screen for good.
    c.overlayMs = std::clamp((int)GetPrivateProfileIntW(L"tes", L"overlay_ms", 200, g_iniPath.c_str()), 50, 5000);
    c.overlayAlpha = std::min(255, std::max(10, (int)GetPrivateProfileIntW(L"tes", L"overlay_alpha", 90, g_iniPath.c_str())));
    std::wstring col = IniStr(L"overlay_color", L"#0078D7");
    if (col.size() == 7 && col[0] == L'#') {
        unsigned v = wcstoul(col.c_str() + 1, nullptr, 16);
        c.overlayColor = RGB((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
    }
    std::wstringstream ex(Lower(IniStr(L"excluded", L"")));
    std::wstring item;
    while (std::getline(ex, item, L';'))
        if (!Trim(item).empty()) c.excluded.push_back(Trim(item));
    c.layoutsDir = Trim(IniStr(L"layouts_dir", L""));
    if (c.layoutsDir.empty()) c.layoutsDir = TesLayoutsDir();
    c.editorHotkey = Lower(Trim(IniStr(L"editor_hotkey", L"win+shift+z")));
    c.organizeHotkey = Lower(Trim(IniStr(L"organize_hotkey", L"ctrl+win+o")));
    c.reflow = GetPrivateProfileIntW(L"tes", L"reflow_windows", 1, g_iniPath.c_str()) != 0;
    c.snapNew = GetPrivateProfileIntW(L"tes", L"snap_new_windows", 1, g_iniPath.c_str()) != 0;
    c.rememberZones = GetPrivateProfileIntW(L"tes", L"remember_app_zones", 1, g_iniPath.c_str()) != 0;
    c.adminTask = GetPrivateProfileIntW(L"tes", L"run_as_admin", 0, g_iniPath.c_str()) != 0;
    c.startWithWindows = GetPrivateProfileIntW(L"tes", L"start_with_windows", RunEntryExists() ? 1 : 0, g_iniPath.c_str()) != 0;
    c.dragSnap = GetPrivateProfileIntW(L"tes", L"drag_snap", 1, g_iniPath.c_str()) != 0;
    c.snapOnRelease = GetPrivateProfileIntW(L"tes", L"snap_on_release", 0, g_iniPath.c_str()) != 0;
    c.snapArea = GetPrivateProfileIntW(L"tes", L"snap_area", 1, g_iniPath.c_str()) != 0;
    c.gapDrag = GetPrivateProfileIntW(L"tes", L"gap_drag", 1, g_iniPath.c_str()) != 0;
    c.middleClickClose = std::clamp((int)GetPrivateProfileIntW(L"tes", L"middle_click_close", 2, g_iniPath.c_str()), 0, 2);
    c.altDragMove = GetPrivateProfileIntW(L"tes", L"alt_drag_move", 1, g_iniPath.c_str()) != 0;
    std::wstring edge = Lower(Trim(IniStr(L"edge_resize", L"")));
    if (edge.empty())  // older setting: zone_resize=0 meant free resizing
        edge = GetPrivateProfileIntW(L"tes", L"zone_resize", 1, g_iniPath.c_str()) ? L"snap" : L"off";
    c.edgeResize = edge == L"off" ? 0 : edge == L"line" ? 2 : 1;
    c.snapAreaPx = std::clamp((int)GetPrivateProfileIntW(L"tes", L"snap_area_px", 20, g_iniPath.c_str()), 0, 200);
    g_cfg = c;
}

// "win+shift+z" -> MOD_WIN | MOD_SHIFT, 'Z'
static bool ParseHotkey(const std::wstring& s, UINT& mods, UINT& vk) {
    mods = MOD_NOREPEAT;
    vk = 0;
    std::wstringstream ss(s);
    std::wstring part;
    while (std::getline(ss, part, L'+')) {
        part = Trim(part);
        if (part == L"win") mods |= MOD_WIN;
        else if (part == L"ctrl") mods |= MOD_CONTROL;
        else if (part == L"alt") mods |= MOD_ALT;
        else if (part == L"shift") mods |= MOD_SHIFT;
        else if (part.size() == 1 && iswalnum(part[0])) vk = towupper(part[0]);
        else if (part == L"`") vk = VK_OEM_3;
        else if (part.size() >= 2 && part[0] == L'f' && _wtoi(part.c_str() + 1) >= 1 && _wtoi(part.c_str() + 1) <= 12) vk = VK_F1 + _wtoi(part.c_str() + 1) - 1;
        else return false;
    }
    return vk != 0;
}

static std::wstring g_hotkeyRegistered;

static void RegisterEditorHotkey() {
    if (g_hotkeyRegistered == g_cfg.editorHotkey) return;
    UnregisterHotKey(g_hwnd, HOTKEY_EDITOR);
    g_hotkeyRegistered = g_cfg.editorHotkey;
    UINT mods, vk;
    if (!g_cfg.editorHotkey.empty() && ParseHotkey(g_cfg.editorHotkey, mods, vk)) RegisterHotKey(g_hwnd, HOTKEY_EDITOR, mods, vk);
}

static std::wstring g_organizeRegistered;
static UINT g_orgHookMods, g_orgHookVk;  // set when RegisterHotKey can't claim the combination
static bool g_orgKeyHeld;                // this key-down was already handled (no auto-repeat)

static void RegisterOrganizeHotkey() {
    if (g_organizeRegistered == g_cfg.organizeHotkey) return;
    UnregisterHotKey(g_hwnd, HOTKEY_ORGANIZE);
    g_organizeRegistered = g_cfg.organizeHotkey;
    g_orgHookMods = g_orgHookVk = 0;
    g_orgKeyHeld = false;
    UINT mods, vk;
    if (g_cfg.organizeHotkey.empty() || !ParseHotkey(g_cfg.organizeHotkey, mods, vk)) return;
    // Win+O and the other reserved shell shortcuts fail RegisterHotKey (error 1409); catch
    // those in the keyboard hook instead, so the combination works anyway.
    if (!RegisterHotKey(g_hwnd, HOTKEY_ORGANIZE, mods, vk)) {
        g_orgHookMods = mods & ~MOD_NOREPEAT;
        g_orgHookVk = vk;
        CrashLog(L"organize hotkey %s: RegisterHotKey failed (%lu), using the keyboard hook", g_cfg.organizeHotkey.c_str(), GetLastError());
    }
}

// ---------- tray ----------

static void UpdateTray(DWORD msg) {
    NOTIFYICONDATAW nid{ sizeof(nid) };
    nid.hWnd = g_hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    nid.uCallbackMessage = WM_APP_TRAY;
    if (g_icon) DestroyIcon(g_icon);
    g_icon = CreateMarkIcon(GetSystemMetrics(SM_CXSMICON), g_cfg.enabled ? TaskbarMarkColor() : RGB(128, 128, 128));
    nid.hIcon = g_icon;
    int ok = 0;
    for (auto& m : g_mons) ok += m.ok;
    std::wstring tip = !g_cfg.enabled ? L"Tes (snapping off)" : L"Tes - " + std::to_wstring(ok) + L" of " + std::to_wstring(g_mons.size()) + L" monitors zoned";
    if (IsSelfElevated()) tip += L" (administrator)";
    wcsncpy_s(nid.szTip, tip.c_str(), _TRUNCATE);
    Shell_NotifyIconW(msg, &nid);
}

static std::wstring ExePath() {
    std::wstring p(32768, L'\0');  // long enough for any path, howsoever deep the install folder is
    DWORD n = GetModuleFileNameW(nullptr, p.data(), (DWORD)p.size());
    if (n == 0 || n >= (DWORD)p.size()) return {};
    p.resize(n);
    return p;
}

bool AutostartEnabled() { return g_cfg.startWithWindows; }

// The exe can be renamed or moved after the setting was saved; Windows then quietly starts
// nothing at logon. When the saved target is gone, point the value at this exe again.
// (With administrator rights the logon task is the autostart instead; it is recreated when
// administrator mode is turned on.)
static void HealAutostart() {
    if (g_cfg.adminTask || !g_cfg.startWithWindows) return;
    wchar_t buf[MAX_PATH * 2];
    DWORD size = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"Tes", RRF_RT_REG_SZ, nullptr,
                     buf, &size) != ERROR_SUCCESS)
        return;
    std::wstring stored = buf;
    if (stored.size() >= 2 && stored.front() == L'"' && stored.back() == L'"') stored = stored.substr(1, stored.size() - 2);
    if (stored == ExePath()) return;
    if (GetFileAttributesW(stored.c_str()) != INVALID_FILE_ATTRIBUTES) return;  // a copy somewhere else, on purpose
    SetRunEntry(ExePath(), true);
}

void SetAutostart(bool on) {
    if (on == g_cfg.startWithWindows) return;
    if (!on && g_cfg.adminTask) {
        // While Tes starts elevated the logon task is the autostart; removing it also ends that mode.
        WritePrivateProfileStringW(L"tes", L"start_with_windows", L"0", g_iniPath.c_str());
        if (!RunSelfElevated(ExePath(), L"--admin-setup disable")) {
            WritePrivateProfileStringW(L"tes", L"start_with_windows", L"1", g_iniPath.c_str());
            Reload();
            return;  // the UAC prompt was refused; leave everything as it was
        }
        CrashMarkIntentionalExit();
        DestroyWindow(g_hwnd);
        return;
    }
    if (on && IsSelfElevated()) {
        // Elevated now: keep it that way at logon (a Run entry would start without rights).
        std::wstring err;
        if (!CreateAdminLogonTask(ExePath(), err)) {
            MessageBoxW(nullptr, (L"Tes could not register the elevated startup task (" + err + L").").c_str(), L"Tes", MB_ICONERROR);
            return;
        }
        WritePrivateProfileStringW(L"tes", L"run_as_admin", L"1", g_iniPath.c_str());
        WritePrivateProfileStringW(L"tes", L"start_with_windows", L"1", g_iniPath.c_str());
        SetRunEntry(ExePath(), false);
        Reload();
        return;
    }
    if (!SetRunEntry(ExePath(), on)) {
        MessageBoxW(nullptr, L"Tes could not save the Start with Windows setting.", L"Tes", MB_ICONERROR);
        return;
    }
    SetSetting(L"start_with_windows", on ? L"1" : L"0");
}

void SetAdminMode(bool on) {
    if (on == IsSelfElevated()) return;
    if (on) {
        HWND owner = GetForegroundWindow();
        if (!owner) owner = g_hwnd;
        if (MessageBoxW(owner,
                        L"Restart Tes with administrator rights?\n\n"
                        L"Windows asks for permission once. Tes then starts with administrator rights at every logon "
                        L"(through a scheduled task, so there is no prompt at logon), and windows that run as "
                        L"administrator, such as Task Manager, can be snapped into zones.",
                        L"Tes", MB_OKCANCEL | MB_ICONINFORMATION) != IDOK)
            return;
        std::wstring args = L"--admin-setup enable auto=" + std::wstring(AutostartEnabled() ? L"1" : L"0");
        if (!RunSelfElevated(ExePath(), args)) return;  // permission refused: nothing changes
    } else if (!RunSelfElevated(ExePath(), L"--admin-setup disable")) {
        return;
    }
    // The elevated copy changes the logon task and starts Tes again once this instance has exited.
    CrashMarkIntentionalExit();
    DestroyWindow(g_hwnd);
}

// ---------- state ----------

struct SnappedWindow { HWND w; size_t mon; int combo; };  // mon / combo index into the layout before a reload
static std::vector<SnappedWindow> CaptureSnapped();
static void Reflow(const std::vector<SnappedWindow>& before, const std::vector<MonCtx>& oldMons);
struct CascadeMetrics { int step, minW, minH; };  // how far a cascade window steps, and how small it may get
static CascadeMetrics CascadeFor(HMONITOR h, const RECT& zone);

void Reload() {
    GapDragReload();   // a display change can reorder or remove monitors: drop cached indices
    DragSnapReload();  // same for a drag in progress: the zone target may no longer exist
    std::vector<MonCtx> oldMons = g_mons;
    std::vector<SnappedWindow> snapped = g_cfg.reflow ? CaptureSnapped() : std::vector<SnappedWindow>{};
    LoadConfig();
    g_dbError.clear();
    LoadLayoutDB(g_cfg.layoutsDir, g_db, g_dbError);
    g_vd = CurrentVirtualDesktop();
    g_mons = BuildMonitors(g_db, g_vd, g_cfg.maxSpan);
    {
        EnterCriticalSection(&g_dirCs);
        g_watchDir = g_cfg.layoutsDir;  // the file watcher follows the setting, not the start-up value
        LeaveCriticalSection(&g_dirCs);
    }
    if (!snapped.empty()) Reflow(snapped, oldMons);
    if (g_hwnd) {
        UpdateTray(NIM_MODIFY);
        RegisterEditorHotkey();
        RegisterOrganizeHotkey();
        SettingsRefresh();
    }
    int ok = 0;
    for (auto& m : g_mons) ok += m.ok;
    CrashLog(L"reload: %zu monitors, %d zoned%s", g_mons.size(), ok, g_dbError.empty() ? L"" : L", layout db error");
}

void SetSetting(const wchar_t* key, const std::wstring& value) {
    WritePrivateProfileStringW(L"tes", key, value.c_str(), g_iniPath.c_str());
    Reload();
}

// ---------- layout editing ----------

std::wstring Widen(const std::string& s) {
    std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), (int)w.size());
    return w;
}

void SaveZoneColor(COLORREF c) {
    wchar_t v[16];
    swprintf_s(v, L"#%02X%02X%02X", GetRValue(c), GetGValue(c), GetBValue(c));
    WritePrivateProfileStringW(L"tes", L"overlay_color", v, g_iniPath.c_str());
    g_cfg.overlayColor = c;
}

const CustomLayout* AppliedCustom(const MonCtx& m) {
    if (m.type != "custom") return nullptr;
    for (auto& l : g_db.custom)
        if (l.uuid == m.uuid) return &l;
    return nullptr;
}

static std::string FreshLayoutName() {
    for (int n = (int)g_db.custom.size() + 1;; ++n) {
        std::string name = "Tes layout " + std::to_string(n);
        bool taken = false;
        for (auto& l : g_db.custom) taken |= l.name == name;
        if (!taken) return name;
    }
}

void OpenEditorFor(size_t mi, bool fresh) {
    if (mi >= g_mons.size()) return;
    const MonCtx& m = g_mons[mi];
    EditorRequest req;
    req.mon = m;
    req.spacing = m.spacing;
    req.color = g_cfg.overlayColor;
    const CustomLayout* cur = fresh ? nullptr : AppliedCustom(m);
    if (cur && !cur->isGrid) {
        MessageBoxW(nullptr, L"This monitor uses a free-form (canvas) layout, which Tes can't edit.\nPick a grid layout or a template in Tes settings instead.",
                    L"Tes", MB_ICONINFORMATION);
        return;
    }
    if (cur) {
        req.uuid = cur->uuid;
        req.name = cur->name;
        req.grid = cur->grid;
    } else {
        // New layout: start from the current template's shape, or a 2x2 grid.
        req.name = FreshLayoutName();
        int n = (int)m.zones.size();
        if (!fresh && m.type == "columns" && n > 0) req.grid = EvenGrid(1, n);
        else if (!fresh && m.type == "rows" && n > 0) req.grid = EvenGrid(n, 1);
        else req.grid = EvenGrid(2, 2);
        if (fresh || !m.ok) req.spacing = 16;
    }
    std::string vd = g_vd;
    OpenEditor(g_inst, req, [vd](const EditorRequest& r) {
        if (r.color != g_cfg.overlayColor) SaveZoneColor(r.color);
        std::string uuid = r.uuid, err;
        if (!SaveGridLayout(g_cfg.layoutsDir, r.mon, vd, uuid, r.name, r.grid, r.spacing, err))
            MessageBoxW(nullptr, (L"Could not save the layout: " + Widen(err)).c_str(), L"Tes", MB_ICONERROR);
        Reload();
    });
}

void ApplyLayoutFor(size_t mi, size_t li) {
    if (mi >= g_mons.size() || li >= g_db.custom.size()) return;
    std::string err;
    if (!ApplyCustomLayout(g_cfg.layoutsDir, g_mons[mi], g_vd, g_db.custom[li].uuid, err))
        MessageBoxW(nullptr, (L"Could not apply the layout: " + Widen(err)).c_str(), L"Tes", MB_ICONERROR);
    Reload();
}

void SaveLayoutGrid(size_t mi, const GridInfo& g) {
    if (mi >= g_mons.size()) return;
    const CustomLayout* cur = AppliedCustom(g_mons[mi]);
    if (!cur || !cur->isGrid) return;
    std::string uuid = cur->uuid, err;
    if (!SaveGridLayout(g_cfg.layoutsDir, g_mons[mi], g_vd, uuid, cur->name, g, g_mons[mi].spacing, err))
        MessageBoxW(nullptr, (L"Could not save the layout: " + Widen(err)).c_str(), L"Tes", MB_ICONERROR);
    Reload();
}

// Applies a ready-made layout: reuses an unchanged copy made earlier, otherwise saves a new custom layout.
void ApplyTemplateFor(size_t mi, size_t ti) {
    const auto& templates = LayoutTemplates();
    if (mi >= g_mons.size() || ti >= templates.size()) return;
    const LayoutTemplate& t = templates[ti];
    for (size_t li = 0; li < g_db.custom.size(); ++li)
        if (g_db.custom[li].isGrid && g_db.custom[li].name == t.name && SameGrid(g_db.custom[li].grid, t.grid)) {
            ApplyLayoutFor(mi, li);
            return;
        }
    std::string name = t.name;
    for (int n = 2;; ++n) {
        bool taken = false;
        for (auto& l : g_db.custom) taken |= l.name == name;
        if (!taken) break;
        name = t.name + " " + std::to_string(n);
    }
    const MonCtx& m = g_mons[mi];
    std::string uuid, err;
    if (!SaveGridLayout(g_cfg.layoutsDir, m, g_vd, uuid, name, t.grid, m.ok ? m.spacing : 16, err))
        MessageBoxW(nullptr, (L"Could not apply the layout: " + Widen(err)).c_str(), L"Tes", MB_ICONERROR);
    Reload();
}

void DeleteLayout(size_t li, HWND owner) {
    if (li >= g_db.custom.size()) return;
    std::wstring name = Widen(g_db.custom[li].name);
    if (MessageBoxW(owner, (L"Delete the layout \"" + name + L"\"?").c_str(), L"Tes", MB_ICONQUESTION | MB_OKCANCEL) != IDOK) return;
    std::string err;
    if (!DeleteCustomLayout(g_cfg.layoutsDir, g_db.custom[li].uuid, err))
        MessageBoxW(owner, (L"Could not delete \"" + name + L"\": " + Widen(err) + L".").c_str(), L"Tes", MB_ICONINFORMATION);
    Reload();
}

size_t MonitorUnderCursor() {
    POINT p;
    GetCursorPos(&p);
    HMONITOR h = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    for (size_t i = 0; i < g_mons.size(); ++i)
        if (g_mons[i].h == h) return i;
    return 0;
}

static MonCtx* CtxFor(HMONITOR h) {
    std::string vd = CurrentVirtualDesktop();
    if (vd != g_vd) {
        g_vd = vd;
        g_mons = BuildMonitors(g_db, g_vd, g_cfg.maxSpan);
    }
    for (auto& m : g_mons)
        if (m.h == h) return &m;
    return nullptr;
}

static MonCtx* CtxForWindow(HWND w) {
    MonCtx* m = CtxFor(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST));
    return m && m->ok ? m : nullptr;
}

static bool ShouldHandle(HWND w) {
    return IsSnappable(w, g_cfg.excluded) && CtxForWindow(w) != nullptr;
}

// ---------- overlay ----------

static LRESULT CALLBACK OverlayProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        RECT r;
        GetClientRect(w, &r);
        HBRUSH fill = CreateSolidBrush(g_cfg.overlayColor);
        FillRect(dc, &r, fill);
        DeleteObject(fill);
        HBRUSH border = CreateSolidBrush(RGB(255, 255, 255));
        for (int i = 0; i < 3; ++i) {
            FrameRect(dc, &r, border);
            InflateRect(&r, -1, -1);
        }
        DeleteObject(border);
        EndPaint(w, &ps);
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static void Flash(const RECT& r) {
    if (!g_cfg.overlay || !g_overlay) return;
    SetLayeredWindowAttributes(g_overlay, 0, (BYTE)g_cfg.overlayAlpha, LWA_ALPHA);
    SetWindowPos(g_overlay, HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_overlay, nullptr, TRUE);
    SetTimer(g_hwnd, TIMER_OVERLAY, g_cfg.overlayMs, nullptr);
}

// ---------- snapping ----------

static const wchar_t* kPropCombo = L"Tes.Combo";
static const wchar_t* kPropMon = L"Tes.Monitor";

static INT_PTR PackCombo(const Combo& c) {
    return (INT_PTR)((c.x.a & 0x7F) | (c.x.b & 0x7F) << 7 | (c.y.a & 0x7F) << 14 | (c.y.b & 0x7F) << 21 | 1 << 28);
}

// ---------- per-app zone history ----------
// history.ini in %LOCALAPPDATA%\Tes: exe name = monitor|instance|layout uuid|zone ids

static std::wstring g_historyPath;
static std::map<std::wstring, std::wstring> g_historyCache;  // skips rewriting unchanged entries

// The exe name, not the path: Store apps live in versioned folders that change with every update.
static std::wstring HistoryKey(HWND w) { return Lower(ProcessName(w)); }

static void RecordZone(HWND w, const MonCtx& m, const Combo& c) {
    std::wstring key = HistoryKey(w);
    if (key.empty() || g_historyPath.empty()) return;
    std::wstring v = Widen(m.name) + L"|" + Widen(m.instance) + L"|" + Widen(m.uuid) + L"|";
    for (size_t i = 0; i < c.zones.size(); ++i) v += (i ? L"," : L"") + std::to_wstring(c.zones[i]);
    auto it = g_historyCache.find(key);
    if (it != g_historyCache.end() && it->second == v) return;
    g_historyCache[key] = v;
    WritePrivateProfileStringW(L"history", key.c_str(), v.c_str(), g_historyPath.c_str());
}

// The zone combination this app was last in, if that monitor still shows the same layout.
static bool LastZone(HWND w, MonCtx*& mon, int& combo) {
    std::wstring key = HistoryKey(w);
    if (key.empty()) return false;
    wchar_t buf[512];
    GetPrivateProfileStringW(L"history", key.c_str(), L"", buf, 512, g_historyPath.c_str());
    std::vector<std::wstring> parts;
    std::wstringstream ss(buf);
    std::wstring part;
    while (std::getline(ss, part, L'|')) parts.push_back(part);
    if (parts.size() != 4) return false;
    std::vector<int> ids;
    std::wstringstream zs(parts[3]);
    while (std::getline(zs, part, L',')) ids.push_back(_wtoi(part.c_str()));
    for (auto& m : g_mons) {
        if (!m.ok || Widen(m.name) != parts[0] || Widen(m.instance) != parts[1] || Widen(m.uuid) != parts[2]) continue;
        for (int k = 0; k < (int)m.grid.combos.size(); ++k)
            if (m.grid.combos[k].zones == ids) {
                mon = &m;
                combo = k;
                return true;
            }
    }
    return false;
}

// Remembers where a window was put: as a hint for the next keypress, and for the app's next window.
static void MarkSnapped(HWND w, const MonCtx& m, const Combo& c) {
    SetPropW(w, kPropCombo, (HANDLE)PackCombo(c));
    SetPropW(w, kPropMon, (HANDLE)m.h);
    RecordZone(w, m, c);
}

// A drop's real work: place the window into the combo, confirm with the flash, remember it.
// Runs both from the drag-snap callback and from the deferred drop message (WM_TES_SNAP_PLACE),
// which exists so a snap decided inside the mouse hook never blocks the hook chain.
static void SnapPlaceDrop(HWND w, const MonCtx& m, int combo) {
    if (combo < 0 || combo >= (int)m.grid.combos.size()) return;  // a stale target must never index past the end
    const Combo& c = m.grid.combos[combo];
    PlaceWindow(w, c.actual);
    MarkSnapped(w, m, c);
    Flash(c.actual);  // brief zone-colour flash: confirms the window snapped into the zone
}

// Which combination the window is in now. Geometry wins over the stored hint,
// so a window moved by mouse is picked up correctly.
int CurrentCombo(HWND w, const MonCtx& m) {
    RECT vis = VisualRect(w);
    double bestIoU = 0;
    int best = MatchCombo(m.grid, vis, &bestIoU);
    int hint = -1;
    double hintIoU = 0;
    INT_PTR v = (INT_PTR)GetPropW(w, kPropCombo);
    if (v && (HMONITOR)GetPropW(w, kPropMon) == m.h) {
        Span x{ (int)(v & 0x7F), (int)((v >> 7) & 0x7F) }, y{ (int)((v >> 14) & 0x7F), (int)((v >> 21) & 0x7F) };
        hint = FindCombo(m.grid, x, y);
        if (hint >= 0) hintIoU = IoU(m.grid.combos[hint].actual, vis);
    }
    // A window with a minimum size larger than its zone only matches through the hint.
    if (hint >= 0 && hintIoU >= 0.5 && hintIoU >= bestIoU - 0.05) return hint;
    if (bestIoU >= 0.85) return best;
    if (hint >= 0 && hintIoU >= 0.5) return hint;
    return -1;
}

// ---------- is the middle-clicked strip a tab strip? ----------
// Mode 2 also covers the strip of a window that draws its own title bar - a browser's tab strip, a
// terminal's tab row - but middle-clicking a tab should close the tab, not the app, and only UI
// Automation can tell which of the two a press landed on. The hook cannot ask there: a
// cross-process UIA call can take arbitrarily long, and Windows removes a low-level hook that
// stays busy. So the hook consumes the press and hands the point to a worker thread, which asks
// UI Automation where the click landed. On a tab the middle click is sent back to the app (the
// two button messages at the same spot), and the app closes its own tab; anywhere else on the
// strip Tes closes the window. Because the app never sees the press before the verdict, the UIA
// tree is still in its pre-click state when it is asked - no race with the app closing the tab
// and re-laying the strip out from under the point. When UI Automation cannot answer at all
// (busy browser, call failed), the click goes back to the app as well: a tab then closes itself
// and a bare strip does nothing, which beats guessing and killing the window.
struct TabCheck { HWND w; POINT p; };
std::mutex s_tabMu;
std::deque<TabCheck> s_tabQ;
HANDLE s_tabWake;

// 1 when the point is on a tab (or inside a tab strip), 0 when UI Automation says it plainly is
// not one, -1 when it could not answer.
int PointOnTab(IUIAutomation* uia, IUIAutomationTreeWalker* walker, POINT p) {
    if (!uia || !walker) return -1;
    IUIAutomationElement* el = nullptr;
    if (FAILED(uia->ElementFromPoint(p, &el)) || !el) return -1;
    int tab = 0;
    for (int depth = 0; el && depth < 12; ++depth) {  // the tab itself, or a strip holding it
        CONTROLTYPEID ct = 0;
        if (SUCCEEDED(el->get_CurrentControlType(&ct)) &&
            (ct == UIA_TabControlTypeId || ct == UIA_TabItemControlTypeId)) { tab = 1; break; }
        IUIAutomationElement* next = nullptr;
        if (FAILED(walker->GetParentElement(el, &next))) break;  // reached the top of the tree
        el->Release();
        el = next;
    }
    if (el) el->Release();
    return tab;
}

// The press the hook consumed, delivered after the verdict: the two button messages the app
// expects, at the same screen point, so its own handler closes the tab under it.
void RedeliverMiddleClick(HWND w, POINT p) {
    if (!IsWindow(w)) return;
    POINT c = p;
    ScreenToClient(w, &c);  // mouse messages carry client coordinates
    LPARAM lp = MAKELPARAM((short)c.x, (short)c.y);
    PostMessageW(w, WM_MBUTTONDOWN, 0, lp);
    PostMessageW(w, WM_MBUTTONUP, 0, lp);
}

DWORD WINAPI TabCheckThread(LPVOID) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);  // the thread lives as long as the process
    IUIAutomation* uia = nullptr;
    IUIAutomationTreeWalker* walker = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_IUIAutomation, (void**)&uia)) && uia)
        uia->get_RawViewWalker(&walker);
    for (;;) {
        WaitForSingleObject(s_tabWake, INFINITE);
        for (;;) {
            TabCheck t;
            {
                std::lock_guard<std::mutex> lock(s_tabMu);
                if (s_tabQ.empty()) break;
                t = s_tabQ.front();
                s_tabQ.pop_front();
            }
            if (!IsWindow(t.w) || !IsSnappable(t.w, g_cfg.excluded)) continue;
            RECT vr = VisualRect(t.w);
            if (!PtInRect(&vr, t.p)) continue;  // the window moved away from the click
            int onTab = PointOnTab(uia, walker, t.p);
            if (onTab == 0) PostMessageW(t.w, WM_CLOSE, 0, 0);  // bare strip: close the window
            else RedeliverMiddleClick(t.w, t.p);                // a tab (or no answer): the app decides
        }
    }
}

void QueueTabCheck(HWND w, POINT p) {
    static std::once_flag once;
    std::call_once(once, [] {
        s_tabWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        CreateThread(nullptr, 0, TabCheckThread, nullptr, 0, nullptr);
    });
    {
        std::lock_guard<std::mutex> lock(s_tabMu);
        for (const TabCheck& t : s_tabQ)
            if (t.w == w) return;  // one pending check per window is enough
        s_tabQ.push_back(TabCheck{ w, p });
    }
    SetEvent(s_tabWake);
}

// Middle-click on a title bar closes the window (middle_click_close). A normal title bar is the
// strip between the top of the visible frame and the client area. A window that draws its own -
// a browser with its tab strip - has client area up to the top; mode 2 then takes a strip-height
// estimate (scaled by the monitor's DPI) so the whole strip is covered - unless the click landed
// on a tab, which closes just the tab (see the tab-check thread above) - while mode 1 leaves such
// windows to their app entirely. Excluded, shell and elevation-mismatched windows are left alone,
// like everywhere else in Tes. On a custom strip the press is always consumed: the app only sees
// it again when the verdict was "a tab", so it never reacts to a click Tes is about to turn into
// a window close (no middle-click paste, no double reaction).
bool MiddleClickClose(POINT p) {
    HWND w = GetAncestor(WindowFromPoint(p), GA_ROOT);
    if (!w || !IsSnappable(w, g_cfg.excluded)) return false;
    if (!(GetWindowLongW(w, GWL_STYLE) & WS_CAPTION)) return false;  // no title bar at all
    RECT v = VisualRect(w);
    POINT o{ 0, 0 };
    ClientToScreen(w, &o);  // where the client area starts
    RECT band{ v.left, v.top, v.right, o.y };
    if (o.y - v.top < 4) {  // custom title bar: the client area reaches the top of the frame
        if (g_cfg.middleClickClose < 2) return false;
        UINT dpi = 96, dy = 96;
        HMONITOR hm = MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST);
        if (hm && FAILED(GetDpiForMonitor(hm, MDT_EFFECTIVE_DPI, &dpi, &dy))) dpi = 96;
        // A browser's tab strip is taller than a system caption (Edge measures ~40 px at 100%),
        // so the strip gets a fixed estimate scaled by the monitor's DPI: it covers the whole
        // strip of Edge, Firefox, Windows Terminal & co, with a few px into the toolbar at worst.
        band.bottom = v.top + MulDiv(42, (int)dpi, 96);
        if (!PtInRect(&band, p)) return false;
        QueueTabCheck(w, p);  // the verdict decides: a tab goes back to the app, bare strip closes
        return true;          // the press is consumed until then, so the app cannot react first
    }
    if (!PtInRect(&band, p)) return false;
    PostMessageW(w, WM_CLOSE, 0, 0);
    return true;
}

// Index of the monitor next to `m` in direction d, from the real display arrangement.
static int NeighborIndex(const MonCtx& m, Dir d) {
    std::vector<RECT> rects;
    rects.reserve(g_mons.size());
    int index = -1;
    for (size_t i = 0; i < g_mons.size(); ++i) {
        rects.push_back(g_mons[i].full);
        if (&g_mons[i] == &m) index = (int)i;
    }
    return NeighborMonitor(rects, index, d);
}

static int MapCoord(int v, int f0, int f1, int t0, int t1) {
    return t0 + MulDiv(v - f0, std::max(1, t1 - t0), std::max(1, f1 - f0));
}

// Keeps the window's relative position and size inside another monitor's work area.
static RECT MapToWork(const RECT& r, const RECT& from, const RECT& to) {
    int w = MulDiv(r.right - r.left, std::max(1L, to.right - to.left), std::max(1L, from.right - from.left));
    int h = MulDiv(r.bottom - r.top, std::max(1L, to.bottom - to.top), std::max(1L, from.bottom - from.top));
    w = std::clamp(w, 120, (int)(to.right - to.left));
    h = std::clamp(h, 90, (int)(to.bottom - to.top));
    int x = MapCoord(r.left, from.left, from.right, to.left, to.right);
    int y = MapCoord(r.top, from.top, from.bottom, to.top, to.bottom);
    x = std::clamp(x, (int)to.left, (int)(to.right - w));
    y = std::clamp(y, (int)to.top, (int)(to.bottom - h));
    return RECT{ x, y, x + w, y + h };
}

// Moves the window to the monitor next to `m` in direction d, when the display arrangement has
// one. n0..n1 is the window's normalized span across the direction of travel.
static bool HopMonitor(HWND w, const MonCtx& m, Dir d, double n0, double n1) {
    bool horiz = d == Dir::Left || d == Dir::Right;
    if (horiz ? g_cfg.edgeH != L"monitor" : g_cfg.edgeV != L"monitor") return false;
    int next = NeighborIndex(m, d);
    if (next < 0) return false;
    const MonCtx& nm = g_mons[next];
    if (nm.ok) {
        int t = EntryCombo(nm.grid, d, n0, n1);
        if (t >= 0) {
            const Combo& c = nm.grid.combos[t];
            PlaceWindow(w, c.actual);
            MarkSnapped(w, nm, c);
            Flash(c.actual);
            return true;
        }
    }
    // That monitor has no layout: move the window there as a plain window instead of swallowing
    // the key. A maximized window stays maximized on the new monitor.
    bool maximized = IsZoomed(w) != 0;
    if (maximized) ShowWindow(w, SW_RESTORE);
    PlaceWindow(w, MapToWork(VisualRect(w), m.work, nm.work));
    if (maximized) ShowWindow(w, SW_MAXIMIZE);
    return true;
}

static void SendDummyKey() {
    // Without this, releasing Win after a swallowed arrow opens the Start menu.
    INPUT in[2]{};
    in[0].type = in[1].type = INPUT_KEYBOARD;
    in[0].ki.wVk = in[1].ki.wVk = 0xE8;  // unassigned VK
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}

static void HandleSnap(HWND w, Dir d, bool jump) {
    if (!ShouldHandle(w)) return;
    MonCtx* m = CtxForWindow(w);
    int cur = CurrentCombo(w, *m);
    int target = -1;

    if (IsZoomed(w)) {
        // A maximized window touches every edge of its monitor, whatever the layout shape.
        if (d == Dir::Up) {
            HopMonitor(w, *m, d, 0.0, 1.0);  // to a monitor above, if there is one; else stay maximized
            return;
        }
        if (d == Dir::Down) {
            if (HopMonitor(w, *m, d, 0.0, 1.0)) return;
            if (g_cfg.downAtBottom == L"minimize") ShowWindow(w, SW_MINIMIZE);
            return;
        }
        if (g_cfg.edgeH == L"stop") return;
        if (g_cfg.edgeH == L"monitor" && HopMonitor(w, *m, d, 0.0, 1.0)) return;
        target = EntryCombo(m->grid, d, 0.0, 1.0);  // no monitor there: the outermost zone of this layout
    } else if (cur < 0) {
        RECT r = VisualRect(w);
        target = ZoneComboAt(m->grid, POINT{ (r.left + r.right) / 2, (r.top + r.bottom) / 2 });
    } else {
        target = StepCombo(m->grid, cur, d, jump);
        if (target < 0) {
            bool horiz = d == Dir::Left || d == Dir::Right;
            double n0, n1;
            CrossSpan(m->grid, cur, d, n0, n1);
            if (horiz && g_cfg.edgeH == L"wrap") {
                target = EntryCombo(m->grid, d, n0, n1);
            } else if (HopMonitor(w, *m, d, n0, n1)) {
                return;
            } else if (d == Dir::Up && g_cfg.upAtTop == L"maximize") {
                ShowWindow(w, SW_MAXIMIZE);
                return;
            } else if (d == Dir::Down && g_cfg.downAtBottom == L"minimize") {
                ShowWindow(w, SW_MINIMIZE);
                return;
            }
        }
    }
    if (target < 0) return;
    const Combo& c = m->grid.combos[target];
    PlaceWindow(w, c.actual);
    MarkSnapped(w, *m, c);
    Flash(c.actual);
}

// ---------- reflow after layout changes ----------

static BOOL CALLBACK CaptureProc(HWND w, LPARAM lp) {
    auto* out = (std::vector<SnappedWindow>*)lp;
    if (IsZoomed(w) || !IsSnappable(w, g_cfg.excluded)) return TRUE;
    HMONITOR h = MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST);
    for (size_t i = 0; i < g_mons.size(); ++i) {
        if (g_mons[i].h != h || !g_mons[i].ok) continue;
        int c = CurrentCombo(w, g_mons[i]);
        if (c >= 0) out->push_back(SnappedWindow{ w, i, c });
        break;
    }
    return TRUE;
}

// Windows that sit in a zone or combination right now, on the current layout.
static std::vector<SnappedWindow> CaptureSnapped() {
    std::vector<SnappedWindow> out;
    if (!g_mons.empty()) EnumWindows(CaptureProc, (LPARAM)&out);
    return out;
}

static bool SameZones(const MonCtx& a, const MonCtx& b) {
    if (a.zones.size() != b.zones.size()) return false;
    for (size_t i = 0; i < a.zones.size(); ++i)
        if (a.zones[i].id != b.zones[i].id || !EqualRect(&a.zones[i].actual, &b.zones[i].actual)) return false;
    return true;
}

// Moves windows captured before a reload into the matching zones of the new layout.
static void Reflow(const std::vector<SnappedWindow>& before, const std::vector<MonCtx>& oldMons) {
    for (auto& s : before) {
        if (!IsWindow(s.w) || IsZoomed(s.w) || IsIconic(s.w)) continue;
        const MonCtx& om = oldMons[s.mon];
        const MonCtx* nm = nullptr;
        for (auto& m : g_mons)
            if (m.ok && m.device == om.device && m.name == om.name && m.instance == om.instance) nm = &m;
        if (!nm || SameZones(om, *nm)) continue;
        int t = MapCombo(om.grid, s.combo, nm->grid);
        if (t < 0) continue;
        const Combo& c = nm->grid.combos[t];
        RECT cur = VisualRect(s.w);
        if (!EqualRect(&cur, &c.actual)) PlaceWindow(s.w, c.actual);  // e.g. a gap drag already put it there
        MarkSnapped(s.w, *nm, c);
    }
}

// ---------- new windows ----------

static const wchar_t* kPropSeen = L"Tes.Seen";
static constexpr UINT kNewWindowDelayMs = 250;  // let the app finish placing itself first

struct OccData { HMONITOR mon; HWND exclude; std::vector<RECT>* rects; };
static BOOL CALLBACK CollectOccProc(HWND w, LPARAM lp) {
    auto* d = (OccData*)lp;
    if (w == d->exclude) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId()) return TRUE;         // Tes's own windows
    // Only a window Tes could snap takes up room. The desktop (Progman, WorkerW) and the taskbar
    // cover the whole monitor: counting them would make every zone look taken and no new window
    // would ever find an empty one. Tool windows, fixed-size popups and fullscreen games are not
    // what the zones are for either. Hidden, minimized and cloaked windows are filtered out here too.
    if (!IsSnappable(w, g_cfg.excluded, false, false, false)) return TRUE;
    if (MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST) != d->mon) return TRUE;
    d->rects->push_back(VisualRect(w));
    return TRUE;
}
// Rectangles of every other window on the monitor - what a newly opened window must not overlap.
static void CollectOccupiedRects(const MonCtx& m, HWND exclude, std::vector<RECT>& out) {
    OccData d{ m.h, exclude, &out };
    EnumWindows(CollectOccProc, (LPARAM)&d);
}

static void HandleNewWindow(HWND w) {
    if (!g_cfg.enabled || !g_cfg.snapNew || !IsWindow(w) || GetPropW(w, kPropSeen)) return;
    BOOL cloaked = FALSE;
    DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    if (!IsWindowVisible(w) || cloaked) return;  // shown for real later (uncloak) - check again then
    SetPropW(w, kPropSeen, (HANDLE)1);           // only ever adjust a window once
    // Dialogs are owned by their app window; maximized windows keep their choice.
    if (IsZoomed(w) || GetWindow(w, GW_OWNER) || !IsSnappable(w, g_cfg.excluded)) return;

    MonCtx* m = CtxForWindow(w);
    if (!m) return;  // no layout on this monitor

    // Where the other windows on this monitor are, so the new one lands in a free combination.
    std::vector<RECT> occupied;
    CollectOccupiedRects(*m, w, occupied);
    auto isFree = [&](const RECT& cr) {
        for (const RECT& o : occupied) if (RectsOverlap(cr, o)) return false;
        return true;
    };

    RECT r = VisualRect(w);
    // A window that already sits in a zone nothing else is in stays there: the app reopened it
    // where it was, or Windows Snap put it there. Apps that open their next window cascaded from
    // the last one (most of them do, a title bar down and to the right) land on the zone their
    // other window is in, and a window that only lines up with a zone because it is sitting on
    // top of another window is not in a zone: it has to take an empty one like any other.
    const int cur = CurrentCombo(w, *m);
    if (cur >= 0 && isFree(m->grid.combos[cur].actual)) {
        const Combo& c = m->grid.combos[cur];
        if (!EqualRect(&r, &c.actual)) PlaceWindow(w, c.actual);  // opened a title bar off the zone
        MarkSnapped(w, *m, c);
        return;
    }

    int target = -1;
    // The app's remembered zone, when it is on this monitor and still empty.
    if (g_cfg.rememberZones) {
        MonCtx* rm = nullptr;
        int rt = -1;
        if (LastZone(w, rm, rt) && rm == m && rt >= 0 && rt < (int)m->grid.combos.size() && isFree(m->grid.combos[rt].actual))
            target = rt;
    }
    // Otherwise the empty combination closest in size to the window, so it opens without overlapping.
    if (target < 0) {
        double best = -1;
        for (int k = 0; k < (int)m->grid.combos.size(); ++k) {
            if (!isFree(m->grid.combos[k].actual)) continue;
            double fit = SizeFit(m->grid.combos[k].actual, r);
            if (fit > best) { best = fit; target = k; }
        }
    }
    if (target < 0) {
        // No empty combination anywhere: the window cascades over the one it would have taken - the
        // combination's size, stepped down-right by a title bar so the window underneath keeps its
        // title bar visible, the new window in front.
        double iou = 0;
        target = MatchCombo(m->grid, r, &iou);
        if (iou < 0.05) target = ZoneComboAt(m->grid, POINT{ (r.left + r.right) / 2, (r.top + r.bottom) / 2 });
        if (target < 0) return;
        const Combo& c = m->grid.combos[target];
        const CascadeMetrics cm = CascadeFor(m->h, c.actual);
        PlaceWindow(w, CascadeRect(m->work, c.actual, 1, 0, cm.step, cm.minW, cm.minH));
        return;
    }
    const Combo& c = m->grid.combos[target];
    PlaceWindow(w, c.actual);
    MarkSnapped(w, *m, c);
}

// ---------- organize every window ----------

struct OrganizeWindow { HWND w; size_t mon; RECT rect; int keep; };

static bool g_organizing;   // the restore wait pumps messages; a second press must not re-enter

// Win+D does not minimize every window at once: the shell walks them one by one, with animation,
// and with a handful of windows the wave takes a few hundred milliseconds. Organizing in the middle
// of it finds the windows not yet iconic, restores nothing, and the wave then lands on the already
// organized windows and minimizes them again - the press looks like it did nothing. So wait until
// the set of iconic windows has stopped changing before organizing anything.
struct WinIconicState { HWND w; bool iconic;
    bool operator==(const WinIconicState& o) const { return w == o.w && iconic == o.iconic; } };

static void SampleIconicStates(std::vector<WinIconicState>& out) {
    out.clear();
    EnumWindows([](HWND w, LPARAM lp) -> BOOL {
        if (IsWindowVisible(w))
            ((std::vector<WinIconicState>*)lp)->push_back(WinIconicState{ w, IsIconic(w) != FALSE });
        return TRUE;
    }, (LPARAM)&out);
    std::sort(out.begin(), out.end(), [](const WinIconicState& a, const WinIconicState& b) { return a.w < b.w; });
}

static void WaitForMinimizeWave() {
    std::vector<WinIconicState> prev, now;
    SampleIconicStates(prev);
    int stable = 0;
    for (int i = 0; i < 20 && stable < 2; ++i) {   // two identical samples in a row, up to ~2 s
        Sleep(100);
        MSG msg;                                    // keep the message loop alive while waiting
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        SampleIconicStates(now);
        if (now == prev) ++stable;
        else { stable = 0; prev = std::move(now); }
    }
}

// Which minimized windows the organizer will bring out: the same filter as the placement pass,
// with the cloak check set aside, because a minimized UWP window is always cloaked.
static BOOL CALLBACK RestoreProc(HWND w, LPARAM lp) {
    auto* out = (std::vector<HWND>*)lp;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId()) return TRUE;
    if (!IsIconic(w)) return TRUE;
    if (!IsSnappable(w, g_cfg.excluded, true, true, true)) return TRUE;
    out->push_back(w);
    return TRUE;
}

// Every minimized window comes out before the organizing starts. When all windows are minimized
// this is the whole show: without it the minimized ones would be filtered out (a minimized UWP
// window is cloaked, and cloaked windows do not pass IsSnappable) and the press would do nothing.
// The wait gives DWM time to replace the minimized geometry with the window's real one, so the
// zones are picked from real rects instead of the -32000 parked position.
static int RestoreMinimized() {
    std::vector<HWND> iconic;
    EnumWindows(RestoreProc, (LPARAM)&iconic);
    for (HWND w : iconic) {
        ShowWindow(w, SW_SHOWNOACTIVATE);                             // ...without stealing focus from the others
        if (IsIconic(w)) ShowWindow(w, SW_RESTORE);                   // some windows only restore when activated
    }
    for (int pass = 0; pass < 30 && !iconic.empty(); ++pass) {       // up to ~900 ms for them to come out
        bool allOut = true;
        for (HWND w : iconic) {
            if (!IsWindow(w)) continue;
            if (IsIconic(w)) { allOut = false; ShowWindow(w, SW_RESTORE); }
        }
        if (allOut) break;
        Sleep(30);
        MSG msg;                                                      // keep the message loop alive while waiting
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    int out = 0;
    for (HWND w : iconic)
        if (IsWindow(w) && !IsIconic(w)) ++out;
    return out;  // how many actually came out, for the log line
}

static BOOL CALLBACK OrganizeProc(HWND w, LPARAM lp) {
    auto* out = (std::vector<OrganizeWindow>*)lp;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId()) return TRUE;                    // Tes's own windows
    if (IsIconic(w)) {                                                // a minimized window: unminimize it and bring it out
        ShowWindow(w, SW_SHOWNOACTIVATE);                             // ...without stealing focus from the others
        if (IsIconic(w)) ShowWindow(w, SW_RESTORE);                   // some windows only restore when activated
    }
    // The snappable check runs after the restore attempt: a window that is still cloaked or still
    // iconic while minimized is skipped here, but the restore pass above has already dealt with them.
    if (!IsSnappable(w, g_cfg.excluded, true, true)) return TRUE;     // hidden, dialogs, excluded... (minimized and maximized allowed)
    if (IsIconic(w)) return TRUE;                                     // it refused to restore
    HMONITOR h = MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST);
    size_t mi = SIZE_MAX;
    for (size_t i = 0; i < g_mons.size(); ++i)
        if (g_mons[i].h == h) { mi = i; break; }
    // A maximized window covers its whole monitor, so it is not in a zone: it takes one like a
    // floating window instead of claiming every zone at once.
    int keep = -1;
    if (!IsZoomed(w) && mi != SIZE_MAX && g_mons[mi].ok) keep = CurrentCombo(w, g_mons[mi]);
    out->push_back(OrganizeWindow{ w, mi, VisualRect(w), keep });
    return TRUE;
}

static long long RectArea(const RECT& r) {
    return (long long)std::max(0L, r.right - r.left) * std::max(0L, r.bottom - r.top);
}

// The monitor the leftover windows cascade on: the main display, or the first one with a layout.
static size_t CascadeMonitor() {
    for (size_t mi = 0; mi < g_mons.size(); ++mi)
        if (g_mons[mi].primary) return mi;
    for (size_t mi = 0; mi < g_mons.size(); ++mi)
        if (g_mons[mi].ok) return mi;
    return g_mons.empty() ? SIZE_MAX : 0;
}

// The zone the cascade starts from: the single zone nearest the top-left corner of the work area,
// which the first cascade window covers. Without a layout, a third of the work area stands in for it.
static RECT CascadeZone(size_t mon) {
    const MonCtx& m = g_mons[mon];
    RECT best{};
    bool found = false;
    long long bestDist = LLONG_MAX;
    if (m.ok) {
        for (const Combo& c : m.grid.combos) {
            if (c.zones.size() != 1) continue;
            long long dx = (long long)c.actual.left - m.work.left, dy = (long long)c.actual.top - m.work.top;
            long long dist = dx * dx + dy * dy;
            if (!found || dist < bestDist) { found = true; bestDist = dist; best = c.actual; }
        }
    }
    if (!found) {
        best = RECT{ m.work.left, m.work.top,
                     m.work.left + std::max(1, (int)(m.work.right - m.work.left) / 3),
                     m.work.top + std::max(1, (int)(m.work.bottom - m.work.top) / 2) };
    }
    return best;
}

// A title bar plus a small margin: the step that keeps every title bar visible. The smallest
// cascade window is 240x160 (at 100% scaling), or the zone itself when that is smaller.
static CascadeMetrics CascadeFor(HMONITOR h, const RECT& zone) {
    UINT dpiX = 96, dpiY = 96;
    if (FAILED(GetDpiForMonitor(h, MDT_EFFECTIVE_DPI, &dpiX, &dpiY))) dpiX = 96;
    const int dpi = (int)dpiX;
    return CascadeMetrics{ (int)GetSystemMetricsForDpi(SM_CYCAPTION, (UINT)dpi) + MulDiv(4, dpi, 96),
                           std::min((int)(zone.right - zone.left), MulDiv(240, dpi, 96)),
                           std::min((int)(zone.bottom - zone.top), MulDiv(160, dpi, 96)) };
}

// Bring a window to the front of the normal z-order. A background process may not reorder another
// process's window with HWND_TOP (the shell ignores the call and reports success), but the topmost
// band is fair game, so the window is raised there and dropped out of it again straight away.
static void RaiseWindow(HWND w) {
    SetWindowPos(w, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    SetWindowPos(w, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

// Windows that found no zone: every one of them a single zone in size, stepped down-right from the
// top-left corner of the main monitor so each title bar stays visible, with the active window in
// front so it is easy to pick out.
static void CascadeLeftovers(const std::vector<size_t>& ids, const std::vector<OrganizeWindow>& wins) {
    size_t mon = CascadeMonitor();
    if (ids.empty() || mon == SIZE_MAX) return;
    const RECT work = g_mons[mon].work;
    const RECT zone = CascadeZone(mon);
    const CascadeMetrics cm = CascadeFor(g_mons[mon].h, zone);
    // wins[] comes from EnumWindows, so it is in z-order, front first. Place the back of the stack
    // first and raise each window as it goes and the stacking survives; the active window is placed
    // last, so it ends up in front.
    std::vector<size_t> order = ids;
    std::stable_sort(order.begin(), order.end(), [](size_t a, size_t b) { return a > b; });
    HWND fg = GetForegroundWindow();
    for (size_t k = 0; k < order.size(); ++k) {
        if (wins[order[k]].w != fg) continue;
        size_t front = order[k];
        order.erase(order.begin() + k);
        order.push_back(front);
        break;
    }
    const int n = (int)order.size();
    for (int k = 0; k < n; ++k) {
        HWND w = wins[order[k]].w;
        PlaceWindow(w, CascadeRect(work, zone, n, k, cm.step, cm.minW, cm.minH));
        RaiseWindow(w);
    }
}

// One press: every open window goes into the zones, and no two windows ever share one.
//
// - Fewer windows than zones: a window spanning several zones keeps them when there is room for it,
//   a window in a single zone keeps it, and the rest take the free zone that fits them best. Then the
//   windows grow into the zones that are still empty — and a monitor with a layout but no window at
//   all gets the smallest window of the busiest one — so the layout fills the desktop, not just part
//   of it. Windows keep their own monitor when it has a layout and room for them; the rest — the ones
//   that did not fit, or sit on a monitor without a layout — spread over the other monitors, largest
//   first, into the free zone that fits their size best.
// - More windows than zones: every window shrinks into a single zone, which frees the zones the wide
//   ones covered, and those freed zones take the windows that did not fit before.
// - A window that still has no zone: the wide windows yield to it. A window spanning several zones
//   shrinks into the single zone it sits in most, which frees the zones it covered, and the window
//   without a zone takes one of the freed combinations. Only as much yields as is needed: the
//   shrinking stops as soon as every window without a zone has one.
// - Whatever still has no zone when no wide window is left to yield is cascaded on the main monitor,
//   all of it one zone in size, stepped so that every title bar stays visible and with the active
//   window in front.
void OrganizeAll() {
    if (g_organizing) return;   // the restore wait below can deliver another press
    g_organizing = true;
    std::string vd = CurrentVirtualDesktop();
    if (vd != g_vd) {  // the virtual desktop changed since the last reload
        g_vd = vd;
        g_mons = BuildMonitors(g_db, vd, g_cfg.maxSpan);
    }
    WaitForMinimizeWave();   // a Win+D minimize wave may still be landing; wait it out first
    int restored = RestoreMinimized();
    std::vector<OrganizeWindow> wins;
    EnumWindows(OrganizeProc, (LPARAM)&wins);
    // How many windows fit in a zone of their own: every single zone of every monitor with a layout.
    size_t zonesTotal = 0;
    for (const MonCtx& m : g_mons)
        if (m.ok)
            for (const Combo& c : m.grid.combos)
                if (c.zones.size() == 1) ++zonesTotal;
    // More windows than zones: single zones for everyone, so as many windows as possible stay on the
    // desktop and only the rest has to cascade.
    const bool tooMany = wins.size() > zonesTotal;
    // The actual rect of every window placed so far, per monitor. Combinations overlap each other
    // (a 2x2 block covers the zones inside it), so a combination is only free when its rect does not
    // overlap one of these — tracking used combination indices alone would let two windows overlap.
    std::vector<std::vector<RECT>> placed(g_mons.size());
    struct Placement { size_t mon = SIZE_MAX; int combo = -1; };
    std::vector<Placement> plan(wins.size());

    // First pass: each window is placed on its own monitor, best fit by AssignToGrid. A window that
    // spans several zones keeps its combination when there is room for it, and gives up the extra
    // zones only when a window that sits in a single zone needs the space.
    for (size_t mi = 0; mi < g_mons.size(); ++mi) {
        if (!g_mons[mi].ok || g_mons[mi].grid.combos.empty()) continue;
        std::vector<WindowTarget> targets;
        std::vector<size_t> index;
        for (size_t i = 0; i < wins.size(); ++i) {
            if (wins[i].mon != mi) continue;
            targets.push_back(WindowTarget{ wins[i].rect, wins[i].keep });
            index.push_back(i);
        }
        if (targets.empty()) continue;
        std::vector<int> p = AssignToGrid(g_mons[mi].grid, targets, tooMany);
        for (size_t j = 0; j < p.size(); ++j) {
            if (p[j] < 0) continue;
            plan[index[j]] = Placement{ mi, p[j] };
            placed[mi].push_back(g_mons[mi].grid.combos[p[j]].actual);
        }
    }

    // Second pass: the windows that did not fit take a free combination on another monitor — at
    // their own size when one fits them. The best size match wins; on a tie, the combination closest
    // to where the window is now. Largest windows first, so they find room before the small ones
    // take what is left. Runs again whenever a wide window yields its zones below, so the freed
    // combinations go to the windows that need them.
    auto assignOverflow = [&](const std::vector<size_t>& ids) {
        std::vector<size_t> order = ids;
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            return RectArea(wins[a].rect) > RectArea(wins[b].rect);
        });
        for (size_t i : order) {
            if (plan[i].combo >= 0) continue;
            POINT wc{ (wins[i].rect.left + wins[i].rect.right) / 2, (wins[i].rect.top + wins[i].rect.bottom) / 2 };
            double bestFit = -1;
            long long bestDist = LLONG_MAX;
            size_t bestMon = SIZE_MAX;
            int bestCombo = -1;
            for (size_t mi = 0; mi < g_mons.size(); ++mi) {
                if (!g_mons[mi].ok) continue;
                for (int k = 0; k < (int)g_mons[mi].grid.combos.size(); ++k) {
                    if (tooMany && g_mons[mi].grid.combos[k].zones.size() != 1) continue;  // more windows than zones: one zone each
                    const RECT& r = g_mons[mi].grid.combos[k].actual;
                    bool clash = false;
                    for (const RECT& p : placed[mi]) if (RectsOverlap(r, p)) { clash = true; break; }
                    if (clash) continue;  // would overlap a window already placed on this monitor
                    double fit = SizeFit(wins[i].rect, r);
                    long long dx = (long long)((r.left + r.right) / 2) - wc.x, dy = (long long)((r.top + r.bottom) / 2) - wc.y;
                    long long dist = dx * dx + dy * dy;
                    if (fit > bestFit || (fit == bestFit && dist < bestDist)) {
                        bestFit = fit; bestDist = dist; bestMon = mi; bestCombo = k;
                    }
                }
            }
            if (bestCombo >= 0) {
                plan[i] = Placement{ bestMon, bestCombo };
                placed[bestMon].push_back(g_mons[bestMon].grid.combos[bestCombo].actual);
            }
        }
    };
    std::vector<size_t> overflow;
    for (size_t i = 0; i < wins.size(); ++i)
        if (plan[i].combo < 0) overflow.push_back(i);
    assignOverflow(overflow);

    // Fewer windows than zones: the layout should fill the desktop, not just part of it.
    if (!tooMany) {
        // A monitor with a layout but no window at all takes the smallest window of the busiest one,
        // which then grows into its zones, instead of staying empty.
        for (size_t guard = 0; guard < g_mons.size(); ++guard) {
            size_t empty = SIZE_MAX, donor = SIZE_MAX, donorCount = 0;
            for (size_t mi = 0; mi < g_mons.size(); ++mi) {
                if (!g_mons[mi].ok) continue;
                size_t count = 0;
                for (size_t i = 0; i < wins.size(); ++i)
                    if (plan[i].combo >= 0 && plan[i].mon == mi) ++count;
                if (count == 0 && empty == SIZE_MAX) empty = mi;
                if (count >= 2 && count > donorCount) { donorCount = count; donor = mi; }
            }
            if (empty == SIZE_MAX || donor == SIZE_MAX) break;
            size_t pick = SIZE_MAX;
            for (size_t i = 0; i < wins.size(); ++i) {
                if (plan[i].combo < 0 || plan[i].mon != donor) continue;
                if (pick == SIZE_MAX || RectArea(wins[i].rect) < RectArea(wins[pick].rect)) pick = i;
            }
            if (pick == SIZE_MAX) break;
            std::vector<int> p = AssignToGrid(g_mons[empty].grid, { WindowTarget{ wins[pick].rect, -1 } }, false);
            if (p.empty() || p[0] < 0) break;
            plan[pick] = Placement{ empty, p[0] };
        }
        // Then the windows grow into the zones that are still empty, so no hole is left.
        for (size_t mi = 0; mi < g_mons.size(); ++mi) {
            if (!g_mons[mi].ok) continue;
            std::vector<WindowTarget> targets;
            std::vector<size_t> index;
            for (size_t i = 0; i < wins.size(); ++i) {
                if (plan[i].combo < 0 || plan[i].mon != mi) continue;
                targets.push_back(WindowTarget{ wins[i].rect, plan[i].combo });
                index.push_back(i);
            }
            if (targets.empty()) continue;
            std::vector<int> p(targets.size());
            for (size_t j = 0; j < p.size(); ++j) p[j] = targets[j].keep;
            FillEmptyZones(g_mons[mi].grid, targets, p);
            FillAllZones(g_mons[mi].grid, targets, p);
            for (size_t j = 0; j < p.size(); ++j) plan[index[j]].combo = p[j];
        }
    }

    // The windows that still have no zone — every free combination is taken, or none of them fits
    // their size — are placed by making the wide windows yield: a window spanning several zones
    // shrinks into the single zone it covers most, which frees the zones it covered, and a window
    // without a zone takes one of the freed combinations. Only as much yields as is needed: the
    // shrinking stops as soon as every window without a zone has one. Whatever still has no zone
    // when no wide window is left to yield cascades on the main monitor.
    for (;;) {
        std::vector<size_t> left;
        for (size_t i = 0; i < wins.size(); ++i)
            if (plan[i].combo < 0) left.push_back(i);
        if (left.empty()) break;
        std::stable_sort(left.begin(), left.end(), [&](size_t a, size_t b) {
            return RectArea(wins[a].rect) > RectArea(wins[b].rect);
        });
        // The wide window that yields: the one whose shrink frees a combination for the largest
        // window without a zone. Scored by how well the best freed combination fits it; on a tie,
        // the wide window that gives up the least — the smallest combination — shrinks first.
        double bestScore = -1;
        long long bestGiveUp = LLONG_MAX;
        size_t bestYield = SIZE_MAX;
        int bestInto = -1;
        for (size_t y = 0; y < wins.size(); ++y) {
            if (plan[y].combo < 0 || plan[y].mon == SIZE_MAX) continue;
            const MonCtx& my = g_mons[plan[y].mon];
            const Combo& cy = my.grid.combos[plan[y].combo];
            if (cy.zones.size() < 2) continue;  // already a single zone: nothing to yield
            // The single zone of the combination the window covers most: where it shrinks into, the
            // same rule a window follows when it gives up zones in AssignToGrid.
            int into = -1;
            long long bestCover = -1, bestDist = LLONG_MAX;
            POINT wc{ (wins[y].rect.left + wins[y].rect.right) / 2, (wins[y].rect.top + wins[y].rect.bottom) / 2 };
            for (int k = 0; k < (int)my.grid.combos.size(); ++k) {
                const Combo& s = my.grid.combos[k];
                if (s.zones.size() != 1) continue;
                if (std::find(cy.zones.begin(), cy.zones.end(), s.zones[0]) == cy.zones.end()) continue;
                long long iw = std::max(0LL, (long long)std::min(wins[y].rect.right, s.actual.right) - (long long)std::max(wins[y].rect.left, s.actual.left));
                long long ih = std::max(0LL, (long long)std::min(wins[y].rect.bottom, s.actual.bottom) - (long long)std::max(wins[y].rect.top, s.actual.top));
                long long cover = iw * ih;
                long long dx = (long long)((s.actual.left + s.actual.right) / 2) - wc.x;
                long long dy = (long long)((s.actual.top + s.actual.bottom) / 2) - wc.y;
                long long dist = dx * dx + dy * dy;
                if (cover > bestCover || (cover == bestCover && dist < bestDist)) {
                    bestCover = cover; bestDist = dist; into = k;
                }
            }
            if (into < 0) continue;
            // Would the shrink free a combination? The placed rects of this monitor with the
            // combination replaced by the single zone; a combination is free when it overlaps none
            // of them. The largest window without a zone scores the candidate by how well the best
            // freed combination fits it.
            std::vector<RECT> sim = placed[plan[y].mon];
            for (RECT& p : sim)
                if (EqualRect(&p, &cy.actual)) { p = my.grid.combos[into].actual; break; }
            bool helps = false;
            double score = -1;
            for (size_t mi = 0; mi < g_mons.size(); ++mi) {
                if (!g_mons[mi].ok) continue;
                const std::vector<RECT>& pr = (mi == plan[y].mon) ? sim : placed[mi];
                for (int k = 0; k < (int)g_mons[mi].grid.combos.size(); ++k) {
                    if (tooMany && g_mons[mi].grid.combos[k].zones.size() != 1) continue;
                    const RECT& r = g_mons[mi].grid.combos[k].actual;
                    bool clash = false;
                    for (const RECT& p : pr) if (RectsOverlap(r, p)) { clash = true; break; }
                    if (clash) continue;
                    helps = true;  // a combination is free now that was not before the shrink
                    double fit = SizeFit(wins[left[0]].rect, r);
                    if (fit > score) score = fit;
                }
            }
            if (!helps) continue;
            long long giveUp = RectArea(cy.actual);
            if (score > bestScore || (score == bestScore && giveUp < bestGiveUp)) {
                bestScore = score; bestGiveUp = giveUp; bestYield = y; bestInto = into;
            }
        }
        if (bestYield == SIZE_MAX) break;  // no wide window can help: the rest cascades
        // The wide window yields: it shrinks into the single zone, and the combination it frees goes
        // to the windows that did not have one.
        plan[bestYield].combo = bestInto;
        // Rebuild the placed rects from the plan: the grow step above changes combinations without
        // touching them, and this shrink just did.
        for (auto& v : placed) v.clear();
        for (size_t i = 0; i < wins.size(); ++i)
            if (plan[i].combo >= 0)
                placed[plan[i].mon].push_back(g_mons[plan[i].mon].grid.combos[plan[i].combo].actual);
        assignOverflow(left);
    }

    for (size_t i = 0; i < wins.size(); ++i) {
        if (plan[i].combo < 0) continue;  // no zone for it: cascaded below
        const MonCtx& m = g_mons[plan[i].mon];
        const Combo& c = m.grid.combos[plan[i].combo];
        if (plan[i].mon == wins[i].mon && plan[i].combo == wins[i].keep && EqualRect(&wins[i].rect, &c.actual)) continue;  // already there
        PlaceWindow(wins[i].w, c.actual);
        MarkSnapped(wins[i].w, m, c);
    }

    // Windows that still have no zone: they cascade on the main monitor, stepped so that every title
    // bar stays visible. That happens when even the wide windows have yielded their extra zones and
    // no free combination fits them - a monitor with more windows than it has zones, or a window
    // wider than any zone anywhere, for instance. It must never float in the middle of the screen:
    // a window the layout cannot hold is placed somewhere visible, exactly like any other leftover.
    std::vector<size_t> leftover;
    for (size_t i = 0; i < wins.size(); ++i)
        if (plan[i].combo < 0) leftover.push_back(i);
    if (!leftover.empty()) CascadeLeftovers(leftover, wins);
    // Safety net: a slow wave, or a window minimized mid-organize, can leave windows iconic after
    // the placement. They are already in their zone, so bringing them back out is all they need.
    int late = RestoreMinimized();
    if (late) CrashLog(L"organize: %d window(s) restored after a late minimize wave", late);
    CrashLog(L"organize: %d windows, %d restored, %d without a zone", (int)wins.size(), restored, (int)leftover.size());
    g_organizing = false;
}

static void CALLBACK WinEventProc(HWINEVENTHOOK, DWORD ev, HWND w, LONG obj, LONG child, DWORD, DWORD) {
    if (!w || obj != OBJID_WINDOW || child != CHILDID_SELF || GetAncestor(w, GA_ROOT) != w) return;
    if (ev == EVENT_SYSTEM_MOVESIZESTART) {
        if (WinMoveActive()) return;  // Tes itself is moving the window (alt-drag): winmove owns
                                      // the drag-snap state, a stray move event must not re-arm it
        // Only the one that applies, so a resize doesn't carry the drag-snap mouse hook around
        // (and a move doesn't carry the resize tracking). A maximized window can't be edge-resized,
        // and its title bar sits right at the screen edge, so a grab there is always a move.
        if (!IsZoomed(w) && PointerOnEdge(w)) GapResizeStart(w);
        else if (g_cfg.enabled) DragSnapStart(w);
        return;
    }
    if (ev == EVENT_SYSTEM_MOVESIZEEND) {
        if (WinMoveActive()) return;  // alt-drag: winmove ends the snap itself on the button release
        DragSnapEnd(w);     // snaps if the zones were up (a move)
        GapResizeEnd(w);    // moves the zone divider (a resize)
        // A window dragged into a zone by mouse counts as that app's last zone too.
        if (MonCtx* m = CtxForWindow(w)) {
            int c = CurrentCombo(w, *m);
            if (c >= 0) MarkSnapped(w, *m, m->grid.combos[c]);
        }
        return;
    }
    if (g_cfg.snapNew && !GetPropW(w, kPropSeen)) SetTimer(g_hwnd, (UINT_PTR)w, kNewWindowDelayMs, nullptr);  // timer id = window
}

static LRESULT CALLBACK KeyboardProc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION) {
        auto* k = (KBDLLHOOKSTRUCT*)lp;
        // The organize hotkey when RegisterHotKey couldn't claim it (Win+O is reserved by the
        // shell): swallow the key-down and fire once per press; the key-up just re-arms it.
        if (g_orgHookVk && !(k->flags & LLKHF_INJECTED)) {
            if ((wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN) && k->vkCode == g_orgHookVk) {
                auto down = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
                UINT held = (down(VK_LWIN) || down(VK_RWIN) ? MOD_WIN : 0) | (down(VK_CONTROL) ? MOD_CONTROL : 0) |
                            (down(VK_MENU) ? MOD_ALT : 0) | (down(VK_SHIFT) ? MOD_SHIFT : 0);
                if (held == g_orgHookMods) {
                    if (!g_orgKeyHeld) {
                        g_orgKeyHeld = true;
                        PostMessageW(g_hwnd, WM_APP_ORGANIZE, 0, 0);
                    }
                    return 1;
                }
            } else if ((wp == WM_KEYUP || wp == WM_SYSKEYUP) && k->vkCode == g_orgHookVk) {
                g_orgKeyHeld = false;
            }
        }
    }
    // Esc ends an Alt + drag move and drops the window where it is. Checked before the Win+Arrow
    // gate, so the gesture works even with snapping switched off.
    if (code == HC_ACTION && WinMoveActive() && (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN) &&
        ((KBDLLHOOKSTRUCT*)lp)->vkCode == VK_ESCAPE) {
        WinMoveCancel();
        return 1;
    }

    if (code == HC_ACTION && g_cfg.enabled && (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN)) {
        auto* k = (KBDLLHOOKSTRUCT*)lp;
        if (k->vkCode == VK_ESCAPE) {
            if (GapDragActive()) {
                PostMessageW(g_hwnd, WM_APP_GAP_TEST, 0, 3);  // cancel the gap drag; the key goes nowhere else
                return 1;
            }
            DragSnapCancel();  // a drop after Escape doesn't snap; a stale Escape state before the drag doesn't matter
        }
        auto down = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
        int dir = -1;
        switch (k->vkCode) {
        case VK_LEFT: dir = (int)Dir::Left; break;
        case VK_RIGHT: dir = (int)Dir::Right; break;
        case VK_UP: dir = (int)Dir::Up; break;
        case VK_DOWN: dir = (int)Dir::Down; break;
        }
        if (dir >= 0 && !(k->flags & LLKHF_INJECTED) && (down(VK_LWIN) || down(VK_RWIN)) && !down(VK_SHIFT) && !down(VK_CONTROL)) {
            bool alt = down(VK_MENU);
            if (!alt || g_cfg.altJump) {
                HWND fg = GetForegroundWindow();
                if (ShouldHandle(fg)) {
                    // Carry the window the key landed on: focus can move before the message runs,
                    // and snapping whatever is foreground then would move the wrong window.
                    PostMessageW(g_hwnd, WM_APP_SNAP, (WPARAM)(dir | (alt ? 1 << 8 : 0)), (LPARAM)fg);
                    return 1;
                }
                // An elevated window can only be moved by an elevated Tes. Point that out once.
                if (!IsSelfElevated() && IsWindowElevated(fg) && CtxForWindow(fg)) PostMessageW(g_hwnd, WM_APP_ADMIN_HINT, 0, 0);
            }
        }
    }
    return CallNextHookEx(g_hook, code, wp, lp);
}

// ---------- organize hotkey on its own thread ----------

// A WH_KEYBOARD_LL callback runs on the thread that installed it, and Windows drops the hook
// when that thread does not service it in time (the low-level hook timeout). OrganizeAll runs
// on the main thread and moves windows with cross-thread SetWindowPos calls that can block on
// a busy app, so with the hook on the main thread a key event during that busy stretch could
// get the hook removed and Win+O would silently stop working until Tes restarts. The hotkey
// therefore lives on a thread that only pumps messages and posts the organize message, so it
// never blocks. The main hook keeps an identical block as a fallback for the case where this
// thread's hook could not be installed; whichever hook sees the key first swallows it.
static HHOOK g_orgHook;
static HANDLE g_orgHookThread;
static DWORD g_orgHookThreadId;

static LRESULT CALLBACK OrganizeHookProc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && g_orgHookVk && !(((KBDLLHOOKSTRUCT*)lp)->flags & LLKHF_INJECTED)) {
        auto* k = (KBDLLHOOKSTRUCT*)lp;
        if (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN) {
            if (k->vkCode == g_orgHookVk) {
                auto down = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
                UINT held = (down(VK_LWIN) || down(VK_RWIN) ? MOD_WIN : 0) | (down(VK_CONTROL) ? MOD_CONTROL : 0) |
                            (down(VK_MENU) ? MOD_ALT : 0) | (down(VK_SHIFT) ? MOD_SHIFT : 0);
                if (held == g_orgHookMods) {
                    if (!g_orgKeyHeld) {
                        g_orgKeyHeld = true;
                        PostMessageW(g_hwnd, WM_APP_ORGANIZE, 0, 0);
                    }
                    return 1;
                }
            }
        } else if ((wp == WM_KEYUP || wp == WM_SYSKEYUP) && k->vkCode == g_orgHookVk) {
            g_orgKeyHeld = false;
        }
    }
    return CallNextHookEx(g_orgHook, code, wp, lp);
}

static DWORD WINAPI OrganizeHookThread(LPVOID inst) {
    g_orgHook = SetWindowsHookExW(WH_KEYBOARD_LL, OrganizeHookProc, (HINSTANCE)inst, 0);
    if (!g_orgHook) {
        CrashLog(L"organize hotkey: the dedicated keyboard hook failed (%lu), the main hook covers it", GetLastError());
        return 1;
    }
    for (MSG m; GetMessageW(&m, nullptr, 0, 0) > 0;) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    UnhookWindowsHookEx(g_orgHook);
    g_orgHook = nullptr;
    return 0;
}

// ---------- dump ----------

static std::string RectStr(const RECT& r) {
    char b[96];
    sprintf_s(b, "(%ld,%ld)-(%ld,%ld) %ldx%ld", r.left, r.top, r.right, r.bottom, r.right - r.left, r.bottom - r.top);
    return b;
}

static std::string DumpText() {
    std::ostringstream o;
    std::string dir;
    for (wchar_t c : g_cfg.layoutsDir) dir += (char)c;
    o << "Tes zone dump\r\nlayouts: " << dir << "\r\n";
    if (!g_dbError.empty()) o << "error: " << g_dbError << "\r\n";
    o << "virtual desktop: " << g_vd << "\r\ncustom layouts: " << g_db.custom.size() << ", applied entries: " << g_db.applied.size() << "\r\n";
    o << "elevated: " << (IsSelfElevated() ? "yes" : "no") << ", admin_task: " << (g_cfg.adminTask ? "yes" : "no")
      << ", max_span: " << g_cfg.maxSpan << "\r\n\r\n";
    for (auto& m : g_mons) {
        std::string dev;
        for (wchar_t c : m.device) dev += (char)c;
        o << "monitor " << dev << "  " << m.name << " / " << m.instance << "\r\n";
        o << "  work area " << RectStr(m.work) << "\r\n";
        auto nb = [&](Dir d) -> std::string {
            int i = NeighborIndex(m, d);
            return i < 0 ? "-" : g_mons[i].name + " (" + std::to_string(g_mons[i].number) + ")";
        };
        o << "  neighbours: left " << nb(Dir::Left) << ", right " << nb(Dir::Right) << ", up " << nb(Dir::Up)
          << ", down " << nb(Dir::Down) << "\r\n";
        o << "  layout: " << (m.layoutName.empty() ? "-" : m.layoutName) << "  [" << m.status << "]\r\n";
        for (auto& z : m.zones) o << "  zone " << z.id << ": " << RectStr(z.actual) << "\r\n";
        o << "  " << m.grid.combos.size() << " combinations:\r\n";
        for (auto& c : m.grid.combos) {
            o << "    x" << c.x.a << "-" << c.x.b << " y" << c.y.a << "-" << c.y.b << "  zones {";
            for (size_t i = 0; i < c.zones.size(); ++i) o << (i ? "," : "") << c.zones[i];
            o << "}  " << RectStr(c.actual) << "\r\n";
        }
        o << "\r\n";
    }
    return o.str();
}

static std::wstring WriteDump() {
    std::wstring path = g_exeDir + L"\\tes-dump.txt";
    std::string text = DumpText();
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD n;
        WriteFile(f, text.data(), (DWORD)text.size(), &n, nullptr);
        CloseHandle(f);
    }
    return path;
}

// ---------- window ----------

static DWORD WINAPI WatchThread(LPVOID) {
    const DWORD filter = FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME;
    std::wstring watched;
    HANDLE hLay = INVALID_HANDLE_VALUE;
    HANDLE hExe = FindFirstChangeNotificationW(g_exeDir.c_str(), FALSE, filter);
    for (;;) {
        std::wstring dir;
        EnterCriticalSection(&g_dirCs);
        dir = g_watchDir;
        LeaveCriticalSection(&g_dirCs);
        if (dir != watched) {  // the user can point layouts_dir somewhere else at any time
            watched = dir;
            if (hLay != INVALID_HANDLE_VALUE) FindCloseChangeNotification(hLay);
            hLay = dir.empty() ? INVALID_HANDLE_VALUE : FindFirstChangeNotificationW(dir.c_str(), FALSE, filter);
        }
        std::vector<HANDLE> hs;
        if (hLay != INVALID_HANDLE_VALUE) hs.push_back(hLay);
        if (hExe != INVALID_HANDLE_VALUE) hs.push_back(hExe);
        if (hs.empty()) { Sleep(500); continue; }
        DWORD r = WaitForMultipleObjects((DWORD)hs.size(), hs.data(), FALSE, 5000);
        if (r == WAIT_TIMEOUT) continue;  // wake up now and then, also to pick up a changed layouts_dir
        if (r >= WAIT_OBJECT_0 + hs.size()) return 0;
        PostMessageW(g_hwnd, WM_APP_FSCHANGE, 0, 0);
        FindNextChangeNotification(hs[r - WAIT_OBJECT_0]);
    }
}

static bool g_adminHintShown;

// Tray notification (once per run) when Win+Arrow lands on an elevated window while Tes runs
// without administrator rights: the key goes to Windows Snap, and this points at the fix.
static void ShowAdminHint() {
    if (g_adminHintShown) return;
    g_adminHintShown = true;
    NOTIFYICONDATAW nid{ sizeof(nid) };
    nid.hWnd = g_hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO;
    nid.uTimeout = 10000;
    wcscpy_s(nid.szInfoTitle, L"Tes - administrator window");
    wcscpy_s(nid.szInfo,
             L"Task Manager and other elevated windows need Tes to run as administrator. Click here to restart it that way.");
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

static void ShowAbout() {
    MessageBoxW(g_hwnd,
        L"Tes " TES_VERSION L"\n\n"
        L"Tes keeps your windows arranged by snapping them into customizable zones.\n\n"
        L"- Organize all windows: right-click the tray icon (or use the hotkey) to arrange every window into the grid.\n"
        L"- Win+Arrow snaps the focused window, stepping through zone combinations.\n"
        L"- Drag a window to a screen edge to snap it into the nearest zone.\n"
        L"- Settings lets you edit layouts, zones, and gaps.\n\n"
        L"Tes lives in the system tray and keeps working in the background.",
        L"About Tes", MB_OK | MB_ICONINFORMATION);
}

static void ShowMenu() {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | MF_DEFAULT, ID_SETTINGS, L"Settings");
    AppendMenuW(menu, MF_STRING, ID_ORGANIZE, L"Organize all windows");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_ADMIN, IsSelfElevated() ? L"Restart without administrator rights" : L"Run as administrator...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_ABOUT, L"About Tes");
    AppendMenuW(menu, MF_STRING, ID_EXIT, L"Exit");
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(g_hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, p.x, p.y, 0, g_hwnd, nullptr);
    DestroyMenu(menu);
}

static LRESULT CALLBACK WndProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_APP_SNAP:
        SendDummyKey();
        HandleSnap((HWND)lp, (Dir)(wp & 0xFF), (wp >> 8) != 0);
        return 0;
    case WM_APP_SNAP_WINDOW:
        HandleSnap((HWND)lp, (Dir)(wp & 0xFF), (wp >> 8) != 0);
        return 0;
    case WM_APP_DRAG_TEST:
        DragSnapTest((HWND)lp, POINT{ (LONG)(wp & 0x7FFF), (LONG)((wp >> 16) & 0x7FFF) }, (wp >> 31) & 1);
        return 0;
    case WM_APP_RESIZE_TEST:
        if (wp == 0) GapResizeStart((HWND)lp);
        else GapResizeEnd((HWND)lp);
        return 0;
    case WM_APP_HITTEST:
        return PointerOnEdge((HWND)lp) ? 1 : 0;
    case WM_APP_AUTOSNAP_TEST:
        DragSnapReleaseTest((HWND)lp);
        return 0;
    case WM_APP_GAP_TEST:
        return GapDragTest((int)lp, POINT{ (LONG)(wp & 0x7FFF), (LONG)((wp >> 16) & 0x7FFF) });
    case WM_APP_ADMIN_HINT:
        ShowAdminHint();
        return 0;
    case WM_APP_FSCHANGE:
        SetTimer(w, TIMER_RELOAD, 400, nullptr);  // debounce bursts of writes
        return 0;
    case WM_DISPLAYCHANGE:
        GapDragReload();  // a monitor may be gone: don't keep a drag alive with a stale index
        SetTimer(w, TIMER_RELOAD, 400, nullptr);
        return 0;
    case WM_SETTINGCHANGE:
        if (wp == SPI_SETWORKAREA) SetTimer(w, TIMER_RELOAD, 400, nullptr);
        if (lp && wcscmp((const wchar_t*)lp, L"ImmersiveColorSet") == 0) {  // light/dark theme switched
            UpdateTray(NIM_MODIFY);
            SettingsRefresh();
        }
        return 0;
    case WM_TIMER:
        KillTimer(w, wp);
        if (wp == TIMER_RELOAD) Reload();
        else if (wp == TIMER_OVERLAY) ShowWindow(g_overlay, SW_HIDE);
        else HandleNewWindow((HWND)wp);
        return 0;
    case WM_APP_TRAY:
        if (LOWORD(lp) == WM_LBUTTONUP) ShowSettings();
        else if (LOWORD(lp) == WM_RBUTTONUP) ShowMenu();
        else if (LOWORD(lp) == NIN_BALLOONUSERCLICK) SetAdminMode(true);
        return 0;
    case WM_APP_ORGANIZE:
        OrganizeAll();
        return 0;
    case WM_TES_SNAP_PLACE: {
        // A drop deferred from the low-level mouse hook (Alt+drag release or Esc): applying it
        // here in the message loop is what keeps the hook chain free of cross-process waits.
        auto* p = reinterpret_cast<SnapPlace*>(lp);
        if (p) {
            if (IsWindow(p->w) && p->mon < g_mons.size()) SnapPlaceDrop(p->w, g_mons[p->mon], p->combo);
            delete p;
        }
        return 0;
    }
    case WM_HOTKEY:
        if (wp == HOTKEY_EDITOR && g_cfg.enabled) OpenEditorFor(MonitorUnderCursor(), false);
        else if (wp == HOTKEY_ORGANIZE) OrganizeAll();
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_SETTINGS: ShowSettings(); break;
        case ID_ORGANIZE: OrganizeAll(); break;
        case ID_ADMIN: SetAdminMode(!IsSelfElevated()); break;
        case ID_ABOUT: ShowAbout(); break;
        case ID_EXIT:
            CrashMarkIntentionalExit();
            CrashLog(L"exit: tray menu (intentional)");
            DestroyWindow(w);
            break;
        }
        return 0;
    case WM_DESTROY: {
        CloseSettings();
        NOTIFYICONDATAW nid{ sizeof(nid) };
        nid.hWnd = w;
        nid.uID = 1;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        PostQuitMessage(0);
        return 0;
    }
    }
    if (msg == WM_TASKBARCREATED) {
        UpdateTray(NIM_ADD);
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR cmd, int) {
    g_inst = inst;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    std::wstring exe = ExePath();
    g_exeDir = exe.substr(0, exe.find_last_of(L'\\'));
    g_iniPath = g_exeDir + L"\\tes.ini";
    // Kept out of the watched exe folder: it changes on every snap.
    if (wchar_t* local = nullptr; SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) {
        std::wstring dir = std::wstring(local) + L"\\Tes";
        CreateDirectoryW(dir.c_str(), nullptr);
        g_historyPath = dir + L"\\history.ini";
        CoTaskMemFree(local);
    }

    CrashInit();
    InitializeCriticalSection(&g_dirCs);
    bool autostart = RunEntryExists() || GetPrivateProfileIntW(L"tes", L"run_as_admin", 0, g_iniPath.c_str()) != 0;
    CrashLog(L"start: pid=%lu exe=%s autostart=%s elevated=%s", (unsigned long)GetCurrentProcessId(), exe.c_str(),
             autostart ? L"on" : L"off", IsSelfElevated() ? L"yes" : L"no");

    // Started by the "Run as administrator" action: change the logon task, then start Tes again.
    if (wcsstr(cmd, L"--admin-setup")) {
        RunAdminSetup(cmd, exe, g_iniPath);
        return 0;
    }

    if (wcsstr(cmd, L"--dump")) {
        Reload();
        std::wstring path = WriteDump();
        CrashLog(L"dump: %s", path.c_str());
        std::string text = DumpText();
        HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
        if (!out || out == INVALID_HANDLE_VALUE) {
            if (AttachConsole(ATTACH_PARENT_PROCESS)) out = GetStdHandle(STD_OUTPUT_HANDLE);
        }
        DWORD n;
        if (out && out != INVALID_HANDLE_VALUE) WriteFile(out, text.data(), (DWORD)text.size(), &n, nullptr);
        return 0;
    }

    // Run by the uninstaller before the files are removed: drop the autostart value,
    // but only when it starts this copy, so a Tes in another folder stays untouched.
    if (wcsstr(cmd, L"--cleanup-uninstall")) {
        wchar_t buf[MAX_PATH * 2];
        DWORD size = sizeof(buf);
        if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"Tes", RRF_RT_REG_SZ, nullptr,
                         buf, &size) == ERROR_SUCCESS) {
            std::wstring stored = buf;
            if (stored.size() >= 2 && stored.front() == L'"' && stored.back() == L'"') stored = stored.substr(1, stored.size() - 2);
            if (CompareStringOrdinal(stored.c_str(), -1, exe.c_str(), -1, TRUE) == CSTR_EQUAL) SetRunEntry(exe, false);
        }
        std::wstring taskError;
        DeleteAdminTask(taskError);  // an elevated startup task would outlive the uninstall
        return 0;
    }

    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\Tes.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(nullptr, L"Tes is already running (see the tray).", L"Tes", MB_ICONINFORMATION);
        return 0;
    }

    CrashClearIntentionalExit();  // Tes was started on purpose; the "quit" mark no longer applies
    Reload();

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"Tes.Main";
    RegisterClassW(&wc);
    WNDCLASSW oc{};
    oc.lpfnWndProc = OverlayProc;
    oc.hInstance = inst;
    oc.lpszClassName = L"Tes.Overlay";
    oc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&oc);

    WM_TASKBARCREATED = RegisterWindowMessageW(L"TaskbarCreated");
    g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"Tes", 0, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    g_overlay = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
                                oc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    UpdateTray(NIM_ADD);
    RegisterEditorHotkey();
    RegisterOrganizeHotkey();
    HealAutostart();  // a moved folder would otherwise leave Windows starting nothing

    g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardProc, inst, 0);
    if (!g_hook) {
        CrashLog(L"fatal: could not install the keyboard hook");
        MessageBoxW(nullptr, L"Could not install the keyboard hook.", L"Tes", MB_ICONERROR);
        return 1;
    }
    g_orgHookThread = CreateThread(nullptr, 0, OrganizeHookThread, inst, 0, &g_orgHookThreadId);
    CloseHandle(CreateThread(nullptr, 0, WatchThread, nullptr, 0, nullptr));
    const DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, WinEventProc, 0, 0, flags);
    SetWinEventHook(EVENT_OBJECT_UNCLOAKED, EVENT_OBJECT_UNCLOAKED, nullptr, WinEventProc, 0, 0, flags);
    SetWinEventHook(EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND, nullptr, WinEventProc, 0, 0, flags);
    GapDragInit(inst);
    DragSnapInit(inst, [](HWND w, const MonCtx& m, int combo) { SnapPlaceDrop(w, m, combo); }, g_hwnd);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    CrashLog(L"exit: message loop ended");
    UnhookWindowsHookEx(g_hook);
    if (g_orgHookThread) {  // let the hotkey thread unhook itself before the process goes away
        PostThreadMessageW(g_orgHookThreadId, WM_QUIT, 0, 0);
        WaitForSingleObject(g_orgHookThread, 2000);
        CloseHandle(g_orgHookThread);
        g_orgHookThread = nullptr;
    }
    GapDragShutdown();
    if (mutex) CloseHandle(mutex);
    return 0;
}
