#pragma once
#include "prompt_input.h"
#include <stdint.h>

namespace nx::plat {
constexpr unsigned touch_label_id(int style, unsigned slot) {
    return 1024u + 64u * unsigned(style) + slot;
}
constexpr unsigned touch_panel_count(int style) { return style == Keycaps ? 28 : 16; }
inline constexpr const char* kTouchKeys[] = {
    "1","2","3","4","Tab","Q","W","E","R","Shift","A","S","D","F","Ctrl",
    "Z","X","C","V","T","G","B","H","M","N","I","Enter","Esc","J","K",
    "L","Space","Alt","Left","Up","Down","Right"
};
// USB HID keyboard usage in the v6 custom-layout wire order. Zero marks non-key entries.
inline constexpr unsigned kTouchKeyUsage[] = {
    30,31,32,33,43,20,26,8,21,225,4,22,7,9,224,29,27,6,25,23,10,5,11,16,17,12,40,41,13,14,15,44,226,80,82,81,79,
    39,34,35,36,37,38,18,19,24,28,58,59,60,61,62,63,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,42,57,83,84,85,86,87,88,99,98,89,90,91,92,93,94,95,96,97,227,101,228,229,230,231,45,46,47,48,49,51,52,53,54,55,56
};
inline constexpr unsigned kTouchKeyCount = sizeof(kTouchKeyUsage) / sizeof(kTouchKeyUsage[0]);
struct KeyPosition { float x, y, r; };
// Screen order is independent of the 37 physical input slots and the prompt atlas.
inline constexpr unsigned kScreenSlots[] = {15,16,18,20,23,21,22,13,19,32,5,6,7,10,11,12,8,25,24,28,29,30,14,9,4,17,31,27};
inline constexpr unsigned kScreenKeys = sizeof(kScreenSlots) / sizeof(kScreenSlots[0]);
constexpr KeyPosition touch_key_position(unsigned i) {
    if (i < 10) return {(i < 5 ? .055f : .677f) + (i % 5)*.067f, .11f, .05f};
    if (i < 16) return {.085f + ((i-10)%3)*.079f, i < 13 ? .46f : .61f, .05f};
    if (i < 22) return {.757f + ((i-16)%3)*.079f, i < 19 ? .435f : .58f, .05f};
    if (i == 22 || i == 23) return {i == 22 ? .115f : .215f,.76f,.05f};
    if (i == 24 || i == 25) return {i == 24 ? .79f : .89f,.725f,.05f};
    if (i == 26) return {.84f,.874f,.058f};
    if (i == 27) return {.055f,.265f,.05f};
    return {};
}
struct TouchButton {
    float x, y, r;
    uint64_t button;
    uint32_t label = 0;
    int profile = SwitchPad;
    int key_slot = -1;
    float opacity = 1.0f;
    unsigned usage = 0;
};
constexpr TouchButton touch_keyboard_button(unsigned slot) {
    if (slot >= kScreenKeys) return {};
    const auto p = touch_key_position(slot);
    return {p.x, p.y, p.r, 0, touch_label_id(Keycaps, slot), Keycaps, int(kScreenSlots[slot])};
}
constexpr TouchButton deck_key(unsigned code) {
    if (code >= kTouchKeyCount) return {};
    unsigned tile = code;
    for (unsigned i = 0; i < kScreenKeys; ++i) {
        if (kScreenSlots[i] == code) return touch_keyboard_button(i);
        if (kScreenSlots[i] < code) --tile;
    }
    const auto usage = kTouchKeyUsage[code];
    const int slot = code < 37 ? int(code) : usage == 228 ? 14 : usage == 229 ? 9 :
                     usage == 230 ? 32 : usage == 88 ? 26 : -1;
    const unsigned cell = tile % 21;
    return {0,0,0,0,touch_label_id(5 + tile/21, cell + (cell >= 9)), Keycaps, slot, 1, usage};
}
static_assert(kTouchKeyCount == 104 && deck_key(37).usage == 39 && deck_key(103).usage == 56);
constexpr float touch_width(const TouchButton& b) { return b.profile == Keycaps && b.key_slot == 31 ? b.r * 2.5f : b.r; }
}
