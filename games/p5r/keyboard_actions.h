#pragma once
#include "keyboard_defaults.h"

namespace p5r::keyboard {
constexpr int prompt_tile(unsigned action) {
    return action >= kActions ? -1 : action == 57 ? 37 : kBindings[action].hint;
}
struct Actions {
    unsigned long long previous = 0, next_repeat = 0;
    static unsigned char axis(int direction, bool diagonal) {
        if (!direction) return 128;
        if (diagonal) return direction < 0 ? 38 : 218;
        return direction < 0 ? 0 : 255;
    }
    static void merge_stick(unsigned char* dst, int x, int y) {
        const bool diagonal = x && y;
        const int a = axis(x, diagonal), b = axis(y, diagonal);
        const int dx = a - 128, dy = b - 128;
        const int ox = int(dst[0]) - 128, oy = int(dst[1]) - 128;
        if (dx * dx + dy * dy > ox * ox + oy * oy) {
            dst[0] = static_cast<unsigned char>(a);
            dst[1] = static_cast<unsigned char>(b);
        }
    }
    void merge(unsigned char* state, unsigned long long held, unsigned long long now, unsigned long long edges = 0) {
        held &= (1ull << kSlots) - 1;
        // A release and a new touch can both arrive between two game samples.
        const auto pressed = held & (~previous | edges);
        unsigned long long repeat = pressed;
        if (pressed || held != previous) next_repeat = now + 233333333ull;
        else if (held && now >= next_repeat) {
            repeat = held;
            next_repeat = now + 100000000ull;
        }
        previous = held;
        if (!held) return;  // Preserve the native controller sample verbatim.
        bool any_held = false, any_pressed = false;
        bool action_held[kActions]{};
        for (unsigned i = 0; i < kActions; ++i) {
            const auto mask = kBindings[i].mask;
            const bool h = (mask & held) != 0, p = (mask & pressed) != 0, r = (mask & repeat) != 0;
            action_held[i] = h;
            if (h || p || r) state[0x18 + i] |= (h ? 1 : 0) | (p ? 2 : 0) | (r ? 4 : 0);
            any_held |= h;
            any_pressed |= p;
        }
        if (any_held) state[0x6b] = 1;
        if (any_pressed) state[0x6c] = 1;
        auto direction = [&](unsigned negative, unsigned positive) {
            return int(action_held[positive]) - int(action_held[negative]);
        };
        merge_stick(state + 0x6d, direction(7, 8), direction(5, 6));
        merge_stick(state + 0x6f, direction(30, 31), direction(28, 29));
    }
};
}
