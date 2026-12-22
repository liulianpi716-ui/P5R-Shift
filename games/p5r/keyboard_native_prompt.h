#pragma once
#include "keyboard_defaults.h"

namespace p5r::keyboard {
// F20B70 normalizes generic modifiers before consulting the game's 256 names.
constexpr int native_name_index(unsigned key) {
    if (key < 0x20001 || key > 0x200ff || key == 0x2002c) return -1;
    return int(key & 255) - (key >= 0x200f0 && key <= 0x200f2 ? 16 : 0);
}
// Only the native keyboard initialization call may admit category 4.
constexpr bool keyboard_category_candidate(unsigned request, unsigned long long lr) {
    return request == 4 && lr == 0xf1deb0;
}
constexpr bool keyboard_resource_state(unsigned state, unsigned category, bool loading) {
    return loading ? state == 1 && category == 4 : state == 3 && category == 5;
}
// Native keyboard IDs retain the device tag from the Steam default table.
constexpr int native_prompt_key(unsigned action) {
    constexpr int usage[kSlots] = {
        0x1e,0x1f,0x20,0x21,0x2b,0x14,0x1a,0x08,0x15,0xf1,0x04,0x16,0x07,0x09,
        0xf0,0x1d,0x1b,0x06,0x19,0x17,0x0a,0x05,0x0b,0x10,0x11,0x0c,0x28,0x29,
        0x0d,0x0e,0x0f,0x2c,0xe2,0x50,0x52,0x51,0x4f
    };
    return action < kActions && kBindings[action].hint >= 0 &&
           unsigned(kBindings[action].hint) < kSlots ? (0x20000 | usage[kBindings[action].hint]) : -1;
}
}
