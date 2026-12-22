#pragma once

namespace p5r {
constexpr bool descriptor_pool_contains(unsigned long long base, unsigned long long bytes, unsigned long long p) {
    return base && bytes >= 0x20 && p >= base && (p - base) % 0x20 == 0 &&
           p - base <= bytes - 0x20;
}
}
