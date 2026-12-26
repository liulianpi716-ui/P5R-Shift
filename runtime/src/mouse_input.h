#pragma once

namespace nx::plat {
// Preserve presses shorter than a game frame, without repeating a held button.
struct MouseInput {
    int device = -1;
    bool cancel = false, menuRight = false;
    unsigned held = 0, pending = 0;
    float dx = 0, dy = 0, scroll = 0;
    void buttons(unsigned bits, bool menu = false) {
        // Load ignores the secondary bit. Route a menu press through the game's
        // keyboard cancel action, suppressing the mouse bit until release.
        if (!(bits & 2)) menuRight = false;
        else if (!(held & 2) && menu) menuRight = cancel = true;
        pending |= bits & ~held & (menuRight ? 1u : 3u);
        held = bits;
    }
    unsigned sample() {
        const unsigned bits = pending | (held & (menuRight ? 1u : 3u));
        pending = 0;
        return bits;
    }
    void move(float x, float y) {
        dx += x;
        dy += y;
    }
    static int take(float& value) {
        const int n = int(__builtin_fminf(32767, __builtin_fmaxf(-32768, value)));
        value -= n;
        return n;
    }
};
}
