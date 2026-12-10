// Hotkey string parsing and formatting (src/hotkeys.h).
#include "../src/hotkeys.h"
#include <cstdio>

static int g_fail = 0, g_pass = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (cond) ++g_pass;                                             \
        else { ++g_fail; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)

int main() {
    UINT mods = 0, vk = 0;

    // Full hotkeys.
    CHECK(hotkeys::ParseHotkey(L"win+shift+z", mods, vk));
    CHECK(vk == 'Z' && (mods & MOD_WIN) && (mods & MOD_SHIFT) && (mods & MOD_NOREPEAT));
    CHECK(hotkeys::ParseHotkey(L"ctrl+alt+1", mods, vk) && vk == '1' && (mods & MOD_CONTROL) && (mods & MOD_ALT));
    CHECK(hotkeys::ParseHotkey(L"win+`", mods, vk) && vk == VK_OEM_3);
    CHECK(hotkeys::ParseHotkey(L"f5", mods, vk) && vk == VK_F5 && (mods & MOD_NOREPEAT) && !(mods & (MOD_WIN | MOD_ALT | MOD_CONTROL | MOD_SHIFT)));
    CHECK(hotkeys::ParseHotkey(L"F12", mods, vk) && vk == VK_F12);
    CHECK(hotkeys::ParseHotkey(L"  win + shift + z  ", mods, vk) && vk == 'Z');  // spaces are trimmed
    CHECK(!hotkeys::ParseHotkey(L"", mods, vk));
    CHECK(!hotkeys::ParseHotkey(L"win+", mods, vk));
    CHECK(!hotkeys::ParseHotkey(L"win++z", mods, vk));
    CHECK(!hotkeys::ParseHotkey(L"ctrl+alt+del", mods, vk));   // unsupported key
    CHECK(!hotkeys::ParseHotkey(L"f13", mods, vk));
    CHECK(!hotkeys::ParseHotkey(L"f0", mods, vk));
    CHECK(!hotkeys::ParseHotkey(L"f1x", mods, vk));
    CHECK(!hotkeys::ParseHotkey(L"space", mods, vk));

    // Modifier lists.
    CHECK(hotkeys::ParseMods(L"win", mods) && mods == MOD_WIN);
    CHECK(hotkeys::ParseMods(L"ctrl+alt", mods) && mods == (MOD_CONTROL | MOD_ALT));
    CHECK(hotkeys::ParseMods(L"shift+win", mods) && mods == (MOD_SHIFT | MOD_WIN));
    CHECK(!hotkeys::ParseMods(L"", mods));
    CHECK(!hotkeys::ParseMods(L"win+win", mods));   // repeated
    CHECK(!hotkeys::ParseMods(L"win+space", mods));
    CHECK(!hotkeys::ParseMods(L"z", mods));

    // Formatting.
    CHECK(hotkeys::ModsToString(MOD_WIN | MOD_SHIFT) == L"win+shift");
    CHECK(hotkeys::ModsToString(MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_WIN) == L"win+ctrl+alt+shift");  // fixed order
    CHECK(hotkeys::ModsToString(0).empty());
    CHECK(hotkeys::HotkeyToString(MOD_WIN | MOD_SHIFT, 'Z') == L"win+shift+z");
    CHECK(hotkeys::HotkeyToString(MOD_WIN, VK_OEM_3) == L"win+`");
    CHECK(hotkeys::HotkeyToString(0, VK_F12) == L"f12");
    CHECK(hotkeys::HotkeyToString(MOD_CONTROL, '5') == L"ctrl+5");
    CHECK(hotkeys::HotkeyToString(MOD_WIN, VK_SPACE).empty());  // unmappable key

    // Round trips.
    CHECK(hotkeys::ParseHotkey(hotkeys::HotkeyToString(MOD_CONTROL | MOD_ALT, 'A'), mods, vk) && vk == 'A'
          && (mods & MOD_CONTROL) && (mods & MOD_ALT));
    CHECK(hotkeys::ParseMods(hotkeys::ModsToString(MOD_SHIFT | MOD_WIN), mods) && mods == (MOD_SHIFT | MOD_WIN));

    // Modifier VKs as window messages report them: generic and left/right-specific codes.
    CHECK(hotkeys::ModBitFromVk(VK_MENU) == MOD_ALT);
    CHECK(hotkeys::ModBitFromVk(VK_CONTROL) == MOD_CONTROL);
    CHECK(hotkeys::ModBitFromVk(VK_SHIFT) == MOD_SHIFT);
    CHECK(hotkeys::ModBitFromVk(VK_LMENU) == MOD_ALT);
    CHECK(hotkeys::ModBitFromVk(VK_RCONTROL) == MOD_CONTROL);
    CHECK(hotkeys::ModBitFromVk(VK_RWIN) == MOD_WIN);
    CHECK(hotkeys::ModBitFromVk('A') == 0);
    CHECK(hotkeys::ModBitFromVk(VK_RETURN) == 0);
    CHECK(hotkeys::ModBitFromVk(VK_F5) == 0);

    // Arrow classification with the default win / alt shortcuts.
    using hotkeys::ArrowAction;
    CHECK(hotkeys::ClassifyArrow(MOD_WIN, L"win", L"alt", true) == ArrowAction::ArrowHalf);
    CHECK(hotkeys::ClassifyArrow(MOD_WIN | MOD_ALT, L"win", L"alt", true) == ArrowAction::ArrowJump);
    CHECK(hotkeys::ClassifyArrow(MOD_WIN | MOD_ALT, L"win", L"alt", false) == ArrowAction::ArrowNone);  // jump disabled
    CHECK(hotkeys::ClassifyArrow(MOD_WIN | MOD_SHIFT, L"win", L"alt", true) == ArrowAction::ArrowNone);  // to Windows
    CHECK(hotkeys::ClassifyArrow(MOD_WIN | MOD_CONTROL, L"win", L"alt", true) == ArrowAction::ArrowNone);
    CHECK(hotkeys::ClassifyArrow(MOD_WIN | MOD_ALT | MOD_SHIFT, L"win", L"alt", true) == ArrowAction::ArrowNone);
    CHECK(hotkeys::ClassifyArrow(0, L"win", L"alt", true) == ArrowAction::ArrowNone);
    CHECK(hotkeys::ClassifyArrow(MOD_ALT, L"win", L"alt", true) == ArrowAction::ArrowNone);  // alt alone is not a jump
    CHECK(hotkeys::ClassifyArrow(MOD_WIN, L"", L"alt", true) == ArrowAction::ArrowNone);     // snap off
    CHECK(hotkeys::ClassifyArrow(MOD_WIN, L"banana", L"alt", true) == ArrowAction::ArrowNone);  // invalid snap
    // Custom shortcuts.
    CHECK(hotkeys::ClassifyArrow(MOD_CONTROL | MOD_ALT, L"ctrl+alt", L"shift", true) == ArrowAction::ArrowHalf);
    CHECK(hotkeys::ClassifyArrow(MOD_CONTROL | MOD_ALT | MOD_SHIFT, L"ctrl+alt", L"shift", true) == ArrowAction::ArrowJump);
    // A jump captured as the full combination (win+alt) still jumps when win+alt is held.
    CHECK(hotkeys::ClassifyArrow(MOD_WIN | MOD_ALT, L"win", L"win+alt", true) == ArrowAction::ArrowJump);
    // An empty jump shortcut never jumps.
    CHECK(hotkeys::ClassifyArrow(MOD_WIN | MOD_ALT, L"win", L"", true) == ArrowAction::ArrowNone);

    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
