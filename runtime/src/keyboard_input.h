#pragma once
#include "prompt_input.h"

namespace nx::plat {
constexpr unsigned kKeyboardSlots = 37;
// Android physical keycodes. Aliases share a slot but have independent lifetimes.
constexpr int keyboard_slot(int key) {
    constexpr int codes[kKeyboardSlots] = {
        8,9,10,11,61,45,51,33,46,59,29,47,32,34,113,
        54,52,31,50,48,35,30,36,41,42,37,66,111,38,39,
        40,62,57,21,19,20,22
    };
    for (unsigned i = 0; i < kKeyboardSlots; ++i) {
        if (key == codes[i] || (i == 9 && key == 60) || (i == 14 && key == 114) ||
            (i == 26 && key == 160) || (i == 32 && key == 58)) return int(i);
    }
    return -1;
}
struct KeyboardKeys {
    bool down[161]{};
    bool pending[161]{};
    bool press(int key, bool repeat) {
        const int slot = keyboard_slot(key);
        if (slot < 0 || repeat || down[key]) return false;
        down[key] = true;
        pending[key] = true;
        return true;
    }
    bool release(int key) {
        if (keyboard_slot(key) < 0 || !down[key]) return false;
        down[key] = false;
        return true;
    }
    void cancel(int key) {
        if (keyboard_slot(key) < 0) return;
        down[key] = pending[key] = false;
    }
    unsigned long long sample() {
        unsigned long long result = 0;
        for (unsigned key = 0; key <= 160; ++key) {
            if (down[key] || pending[key]) result |= 1ull << keyboard_slot(int(key));
            pending[key] = false;
        }
        return result;
    }
    bool held() const {
        for (bool b : down) if (b) return true;
        return false;
    }
};
struct TouchKeys {
    int slot = -1;
    unsigned long long pending = 0;
    bool move(int next) {
        if (next == slot) return false;
        slot = next;
        if (next >= 0 && next < int(kKeyboardSlots)) pending |= 1ull << next;
        return true;
    }
    unsigned long long sample() {
        auto result = pending | (slot >= 0 ? 1ull << slot : 0);
        pending = 0;
        return result;
    }
};
}
