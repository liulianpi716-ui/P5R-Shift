#include "../games/p5r/keyboard_native_prompt.h"
#include "../games/p5r/pad_descriptor_pool.h"
#include "../runtime/src/keyboard_input.h"
#include "../games/p5r/keyboard_actions.h"

#if defined(__wasm__)
extern "C" void* memset(void* dst, int value, __SIZE_TYPE__ n) {
    auto p = static_cast<volatile unsigned char*>(dst);
    while (n--) *p++ = static_cast<unsigned char>(value);
    return dst;
}
extern "C" void* memcpy(void* dst, const void* src, __SIZE_TYPE__ n) {
    auto d = static_cast<volatile unsigned char*>(dst);
    auto s = static_cast<const volatile unsigned char*>(src);
    while (n--) *d++ = *s++;
    return dst;
}
#endif

extern "C" int keyboard_actions_test() {
    using namespace p5r::keyboard;
    int fail = 0;
    using p5r::keyboard::native_prompt_key;
    // First full key IDs from the Steam default table, including their device tag.
    constexpr int expected_keys[83] = {
        0x2002c,0x20006,0x2002b,0x20011,-1,0x2001a,0x20016,0x20004,0x20007,-1,
        0x2001a,0x20016,-1,0x20004,0x20007,-1,0x20014,0x20008,0x20005,0x2000b,
        0x200f1,0x2001b,0x20009,0x200e2,0x20009,0x2001d,0x2001b,-1,0x2000c,0x2000e,
        0x2000d,0x2000f,0x20011,0x200f0,0x20010,0x200f1,0x20015,0x200e2,0x2000a,0x2002c,
        0x2002b,0x20011,0x20011,0x2002b,0x2001a,0x2000d,0x2002b,0x20011,0x20014,0x200f0,
        0x200f1,0x2002c,0x200e2,0x2001e,0x2001f,0x20020,0x20021,0x20052,0x20019,0x2000b,
        0x200e2,0x2001a,-1,0x20004,0x20007,0x20016,0x2002c,0x20006,0x20008,0x20015,
        0x20014,0x20017,0x20009,0x20005,0x2002b,0x2001d,0x2000a,0x20028,0x20052,0x20051,
        -1,0x20050,0x2004f,
    };
    for (unsigned i = 0; i < 83; ++i)
        if (native_prompt_key(i) != expected_keys[i]) fail |= 32768;
    if (native_prompt_key(83) != -1) fail |= 32768;
    if (!keyboard_category_candidate(4, 0xf1deb0) || keyboard_category_candidate(2, 0xf1deb0) ||
        keyboard_category_candidate(4, 0xf1deac) || keyboard_category_candidate(4, 0xf1deb4)) fail |= 32768;
    if (!keyboard_resource_state(1, 4, true) || !keyboard_resource_state(3, 5, false) ||
        keyboard_resource_state(3, 4, false) || keyboard_resource_state(1, 5, true) ||
        keyboard_resource_state(3, 5, true)) fail |= 32768;
    using p5r::descriptor_pool_contains;
    if (!descriptor_pool_contains(0x1000, 0x60, 0x1000) ||
        !descriptor_pool_contains(0x1000, 0x60, 0x1040) ||
        descriptor_pool_contains(0, 0x60, 0) ||
        descriptor_pool_contains(0x1000, 0x60, 0xfff) ||
        descriptor_pool_contains(0x1000, 0x60, 0x1041) ||
        descriptor_pool_contains(0x1000, 0x60, 0x1060) ||
        descriptor_pool_contains(0x1000, 0x1f, 0x1000)) fail |= 16384;
    nx::plat::KeyboardKeys keys;
    if (nx::plat::keyboard_slot(38) != 28 || nx::plat::keyboard_slot(39) != 29 ||
        nx::plat::keyboard_slot(49) != -1 || nx::plat::keyboard_slot(37) != 25) fail |= 1;
    if (!keys.press(59, false) || keys.press(59, true) || !keys.press(60, false) ||
        !keys.release(59) || keys.sample() != (1ull << 9) || !keys.release(60) || keys.sample()) fail |= 2;
    keys.press(38, false); keys.release(38);
    if (keys.sample() != (1ull << 28) || keys.sample()) fail |= 4;
    keys.press(113, false); keys.press(114, false); keys.cancel(113);
    if (keys.sample() != (1ull << 14)) fail |= 8192;
    keys.cancel(114);
    if (keys.sample()) fail |= 8192;
    nx::plat::TouchKeys touch;
    touch.move(0); touch.move(-1); touch.move(1);
    if (touch.sample() != 3 || touch.sample() != 2) fail |= 8;
    unsigned char mem[0x73]{};
    mem[0] = 91; mem[0x72] = 92;
    for (int i = 0x6d; i <= 0x70; ++i) mem[i] = 128;
    Actions a;
    a.merge(mem + 1, kb(4) | kb(7), 100);
    if (mem[1 + 0x18 + 2] != 7 || mem[1 + 0x18 + 68] != 7 ||
        mem[1 + 0x6b] != 1 || mem[1 + 0x6c] != 1) fail |= 16;
    mem[1 + 0x18 + 2] = 0;
    a.merge(mem + 1, kb(4) | kb(7), 100 + 233333333ull);
    if (mem[1 + 0x18 + 2] != 5) fail |= 32;
    unsigned char axes[0x71]{};
    for (int i = 0x6d; i <= 0x70; ++i) axes[i] = 128;
    Actions b;
    b.merge(axes, kb(10) | kb(6), 0);
    if (axes[0x6d] != 38 || axes[0x6e] != 38) fail |= 64;
    unsigned char saved = axes[0x6d];
    b.merge(axes, 0, 1);
    if (axes[0x6d] != saved || mem[0] != 91 || mem[0x72] != 92) fail |= 128;
    if (prompt_tile(2) != 4 || prompt_tile(68) != 7 || prompt_tile(57) != 37 ||
        prompt_tile(80) != -1 || prompt_tile(83) != -1 || prompt_tile(4) != -1) fail |= 256;
    if (kBindings[21].mask != kb(16) || kBindings[22].mask != kb(13) ||
        kBindings[24].mask != kb(13) || kBindings[63].mask != (kb(10) | kb(33)) ||
        kBindings[64].mask != (kb(12) | kb(36)) || kBindings[80].mask || kBindings[80].hint != -1)
        fail |= 16384;
    nx::plat::KeyboardKeys one, two;
    one.press(29, false); two.press(29, false);
    one.sample(); two.sample(); one.release(29);
    if ((one.sample() | two.sample()) != kb(10)) fail |= 512;
    unsigned char native[0x71]{};
    native[0x18 + 68] = 1; native[0x6d] = 240; native[0x6e] = 128;
    native[0x6f] = native[0x70] = 128;
    Actions c;
    c.merge(native, kb(10) | kb(12), 1); // opposing left/right
    if (native[0x18 + 68] != 1 || native[0x6d] != 240) fail |= 1024;
    for (int i = 0x18; i <= 0x70; ++i) native[i] = 0;
    for (int i = 0x6d; i <= 0x70; ++i) native[i] = 128;
    c.merge(native, 0, 2);
    c.merge(native, kb(7), 3);
    for (int i = 0x18; i <= 0x6c; ++i) native[i] = 0;
    c.merge(native, kb(7), 4);
    if (native[0x18 + 68] != 1) fail |= 2048;
    for (int i = 0x18; i <= 0x6c; ++i) native[i] = 0;
    c.merge(native, kb(7), 3 + 233333333ull);
    if (native[0x18 + 68] != 5) fail |= 4096;
    Actions rapid;
    nx::plat::TouchKeys taps;
    unsigned char frame[0x71]{};
    taps.move(17);
    rapid.merge(frame, taps.sample(), 0);
    taps.move(-1);
    taps.move(17);
    frame[0x19] = 0;
    const auto edges = taps.pending;
    rapid.merge(frame, taps.sample(), 16000000, edges);
    if ((frame[0x19] & 2) == 0) fail |= 65536;
    frame[0x19] = 0;
    rapid.merge(frame, taps.sample(), 32000000);
    if (frame[0x19] != 1) fail |= 65536;
    if (native_name_index(0x20006) != 6 || native_name_index(0x200f0) != 0xe0 ||
        native_name_index(0x200f1) != 0xe1 || native_name_index(0x200f2) != 0xe2 ||
        native_name_index(0x2002c) != -1 || native_name_index(0x30106) != -1 ||
        kBindings[1].mask != (kb(17) | kb(27))) fail |= 131072;
    return fail;
}
