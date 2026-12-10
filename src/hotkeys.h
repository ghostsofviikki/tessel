// Hotkey strings: "win+shift+z" for a full shortcut, "win+alt" for a modifier-only one
// (the arrow keys are added by the caller). Shared by the app, the settings UI and the tests.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <string>
#include <sstream>
#include <cwctype>

namespace hotkeys {

inline std::wstring Trim(const std::wstring& s) {
    size_t a = s.find_first_not_of(L" \t"), b = s.find_last_not_of(L" \t");
    return a == std::wstring::npos ? std::wstring() : s.substr(a, b - a + 1);
}

// "win", "ctrl+alt", "shift" -> MOD_* mask. Empty, unknown or repeated tokens -> false.
inline bool ParseMods(const std::wstring& s, UINT& mods) {
    mods = 0;
    std::wstringstream ss(s);
    std::wstring part;
    bool any = false;
    while (std::getline(ss, part, L'+')) {
        part = Trim(part);
        UINT m = 0;
        if (part == L"win") m = MOD_WIN;
        else if (part == L"ctrl") m = MOD_CONTROL;
        else if (part == L"alt") m = MOD_ALT;
        else if (part == L"shift") m = MOD_SHIFT;
        else return false;
        if (mods & m) return false;
        mods |= m;
        any = true;
    }
    return any;
}

// A key part of a hotkey: letter, digit, ` or f1-f12. Returns the VK, or 0 when unsupported.
inline UINT KeyFromName(const std::wstring& part) {
    if (part.size() == 1 && iswalnum(part[0])) return (UINT)towupper(part[0]);
    if (part == L"`") return VK_OEM_3;
    if (part.size() >= 2 && (part[0] == L'f' || part[0] == L'F')) {
        int n = 0;
        for (size_t i = 1; i < part.size(); ++i) {
            if (!iswdigit((wchar_t)part[i])) return 0;
            n = n * 10 + (part[i] - L'0');
        }
        if (n >= 1 && n <= 12) return VK_F1 + n - 1;
    }
    return 0;
}

// "win+shift+z" -> MOD_* mask (with MOD_NOREPEAT, for RegisterHotKey) + VK. Empty or
// unknown -> false. A bare key without modifiers parses too; the settings UI rejects those.
inline bool ParseHotkey(const std::wstring& s, UINT& mods, UINT& vk) {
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
        else {
            vk = KeyFromName(part);
            if (!vk) return false;
        }
    }
    return vk != 0;
}

// MOD_* mask -> "win+ctrl+alt+shift" (fixed order, lowercase). 0 -> empty.
inline std::wstring ModsToString(UINT mods) {
    std::wstring s;
    auto add = [&](UINT m, const wchar_t* name) {
        if (!(mods & m)) return;
        if (!s.empty()) s += L"+";
        s += name;
    };
    add(MOD_WIN, L"win");
    add(MOD_CONTROL, L"ctrl");
    add(MOD_ALT, L"alt");
    add(MOD_SHIFT, L"shift");
    return s;
}

// VK -> its hotkey part (lowercase letter/digit, ` or f1-f12), or empty when the key
// can't be written in a hotkey string.
inline std::wstring KeyToName(UINT vk) {
    if (vk >= 'A' && vk <= 'Z') return std::wstring(1, (wchar_t)('a' + vk - 'A'));
    if (vk >= '0' && vk <= '9') return std::wstring(1, (wchar_t)vk);
    if (vk == VK_OEM_3) return L"`";
    if (vk >= VK_F1 && vk <= VK_F12) return L"f" + std::to_wstring(vk - VK_F1 + 1);
    return L"";
}

// Mask + VK -> "win+shift+z". Unmappable key -> empty.
inline std::wstring HotkeyToString(UINT mods, UINT vk) {
    std::wstring key = KeyToName(vk);
    if (key.empty()) return L"";
    std::wstring m = ModsToString(mods);
    return m.empty() ? key : m + L"+" + key;
}

// VK of a modifier key -> its MOD_ bit, or 0 for any other key. Window messages report the
// generic VK_CONTROL / VK_MENU / VK_SHIFT for those keys (and VK_MENU for Alt in
// WM_SYSKEYDOWN), next to the left/right-specific codes, so accept both.
inline UINT ModBitFromVk(UINT vk) {
    switch (vk) {
    case VK_LWIN: case VK_RWIN: return MOD_WIN;
    case VK_LCONTROL: case VK_RCONTROL: case VK_CONTROL: return MOD_CONTROL;
    case VK_LMENU: case VK_RMENU: case VK_MENU: return MOD_ALT;
    case VK_LSHIFT: case VK_RSHIFT: case VK_SHIFT: return MOD_SHIFT;
    default: return 0;
    }
}

// Modifier keys held right now (Win, Ctrl, Alt, Shift), as a MOD_* mask.
inline UINT HeldMods() {
    auto down = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
    UINT m = 0;
    if (down(VK_LWIN) || down(VK_RWIN)) m |= MOD_WIN;
    if (down(VK_CONTROL)) m |= MOD_CONTROL;
    if (down(VK_MENU)) m |= MOD_ALT;
    if (down(VK_SHIFT)) m |= MOD_SHIFT;
    return m;
}

// What an arrow keydown with these modifiers held means, given the configured shortcuts:
// snap_hotkey alone is a half step, snap_hotkey + jump_hotkey (the union) is a whole-zone
// jump, and anything else - Win+Shift+Arrow by default - is left to Windows' own Snap.
enum ArrowAction { ArrowNone = 0, ArrowHalf = 1, ArrowJump = 2 };

inline ArrowAction ClassifyArrow(UINT held, const std::wstring& snapKeys, const std::wstring& jumpKeys, bool jumpOn) {
    UINT snapMods = 0, jumpMods = 0;
    if (!ParseMods(snapKeys, snapMods)) return ArrowNone;  // no snap shortcut: arrows stay with Windows
    if (ParseMods(jumpKeys, jumpMods) && jumpOn && held == (snapMods | jumpMods)) return ArrowJump;
    if (held == snapMods) return ArrowHalf;
    return ArrowNone;
}

}  // namespace hotkeys
