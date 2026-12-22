#pragma once

// Steam P5R.exe: 128 x 8 little-endian entries at file offset 0x19005a0.
// First 83 actions, in physical keyboard slot order. Ctrl/Shift mapping is provisional.
namespace p5r::keyboard {
constexpr unsigned kSlots = 37, kActions = 83;
struct Binding { unsigned long long mask; int hint; };
constexpr unsigned long long kb(unsigned slot) { return 1ull << slot; }
inline constexpr Binding kBindings[kActions] = {
    {kb(31) | kb(26), 31}, // 0: Space, Enter
    {kb(17) | kb(27), 17}, // 1: C, Esc
    {kb(4), 4}, // 2: Tab
    {kb(24), 24}, // 3: N
    {0, -1}, // 4: -
    {kb(6), 6}, // 5: W
    {kb(11), 11}, // 6: S
    {kb(10), 10}, // 7: A
    {kb(12), 12}, // 8: D
    {0, -1}, // 9: -
    {kb(6) | kb(34), 6}, // 10: W, Up
    {kb(11) | kb(35), 11}, // 11: S, Down
    {0, -1}, // 12: -
    {kb(10) | kb(33), 10}, // 13: A, Left
    {kb(12) | kb(36), 12}, // 14: D, Right
    {0, -1}, // 15: -
    {kb(5), 5}, // 16: Q
    {kb(7), 7}, // 17: E
    {kb(21), 21}, // 18: B
    {kb(22), 22}, // 19: H
    {kb(9), 9}, // 20: Shift
    {kb(16), 16}, // 21: X
    {kb(13), 13}, // 22: F
    {kb(32), 32}, // 23: Alt
    {kb(13), 13}, // 24: F
    {kb(15), 15}, // 25: Z
    {kb(16), 16}, // 26: X
    {0, -1}, // 27: -
    {kb(25), 25}, // 28: I
    {kb(29), 29}, // 29: K
    {kb(28), 28}, // 30: J
    {kb(30), 30}, // 31: L
    {kb(24), 24}, // 32: N
    {kb(14), 14}, // 33: Ctrl
    {kb(23), 23}, // 34: M
    {kb(9), 9}, // 35: Shift
    {kb(8), 8}, // 36: R
    {kb(32), 32}, // 37: Alt
    {kb(20), 20}, // 38: G
    {kb(31), 31}, // 39: Space
    {kb(4), 4}, // 40: Tab
    {kb(24), 24}, // 41: N
    {kb(24), 24}, // 42: N
    {kb(4), 4}, // 43: Tab
    {kb(6) | kb(10) | kb(11) | kb(12), 6}, // 44: W, A, S, D
    {kb(28) | kb(30), 28}, // 45: J, L
    {kb(4), 4}, // 46: Tab
    {kb(24), 24}, // 47: N
    {kb(5), 5}, // 48: Q
    {kb(14), 14}, // 49: Ctrl
    {kb(9), 9}, // 50: Shift
    {kb(31), 31}, // 51: Space
    {kb(32), 32}, // 52: Alt
    {kb(0), 0}, // 53: 1
    {kb(1), 1}, // 54: 2
    {kb(2), 2}, // 55: 3
    {kb(3), 3}, // 56: 4
    {kb(34) | kb(35) | kb(33) | kb(36), 34}, // 57: Up, Down, Left, Right
    {kb(18), 18}, // 58: V
    {kb(22), 22}, // 59: H
    {kb(32), 32}, // 60: Alt
    {kb(6), 6}, // 61: W
    {0, -1}, // 62: -
    {kb(10) | kb(33), 10}, // 63: A, Left
    {kb(12) | kb(36), 12}, // 64: D, Right
    {kb(11), 11}, // 65: S
    {kb(31), 31}, // 66: Space
    {kb(17), 17}, // 67: C
    {kb(7), 7}, // 68: E
    {kb(8), 8}, // 69: R
    {kb(5), 5}, // 70: Q
    {kb(19), 19}, // 71: T
    {kb(13), 13}, // 72: F
    {kb(21), 21}, // 73: B
    {kb(4), 4}, // 74: Tab
    {kb(15), 15}, // 75: Z
    {kb(20), 20}, // 76: G
    {kb(26), 26}, // 77: Enter
    {kb(34), 34}, // 78: Up
    {kb(35), 35}, // 79: Down
    {0, -1}, // 80: -
    {kb(33), 33}, // 81: Left
    {kb(36), 36}, // 82: Right
};
}
