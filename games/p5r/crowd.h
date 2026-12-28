#pragma once

#include "pad_test_source.h"

namespace p5r_crowd {
constexpr uint64_t offset = 0x1ca63ae00ull;
constexpr size_t packed_size = 24904;

// CRILAYLA stores the first 256 bytes verbatim, then decodes from the end.
// Reuse the original allocation so the archive TOC and adjacent files stay intact.
inline bool repack(std::vector<uint8_t>& packed, const std::vector<uint8_t>& raw) {
    std::copy_n(raw.begin(), 256, packed.end() - 256);
    std::fill(packed.begin() + 16, packed.end() - 256, 0);
    size_t bit = 0;
    auto put = [&](unsigned value, unsigned width) {
        while (width--) {
            if (bit >= (packed.size() - 272) * 8) return false;
            packed[packed.size() - 257 - bit / 8] |= ((value >> width) & 1) << (7 - bit % 8);
            ++bit;
        }
        return true;
    };

    // Link matching byte pairs, nearest first. The 13-bit distance starts at 3.
    std::vector<int> head(65536, -1), next(raw.size(), -1);
    for (int i = int(raw.size()) - 1; i > 256; --i) {
        int key = raw[i] * 256 + raw[i - 1];
        next[i] = head[key];
        head[key] = i;
    }
    for (int i = int(raw.size()) - 1; i >= 256;) {
        int best = 2, distance = 0;
        for (int j = next[i]; j >= 0 && j - i <= 8194; j = next[j]) {
            if (j - i < 3) continue;
            int length = 2;
            while (i - length >= 256 && raw[i - length] == raw[j - length]) ++length;
            if (length > best) {
                best = length;
                distance = j - i;
                if (i - best < 256) break;
            }
        }
        if (!distance) {
            if (!put(raw[i--], 9)) return false;
            continue;
        }
        if (!put(1, 1) || !put(distance - 3, 13)) return false;
        i -= best;
        unsigned extra = best - 3;
        for (unsigned width = 2;; width = std::min(width * 2 - 1, 8u)) {
            const unsigned limit = (1u << width) - 1;
            if (!put(std::min(extra, limit), width)) return false;
            if (extra < limit) break;
            extra -= limit;
        }
    }
    return p5r_pad_test::unpack(packed, raw.size()) == raw;
}

inline std::vector<uint8_t> prepare(const nxi::GameImage::Entry& entry) {
    // Only the known Asia 1.0 RESRCCROWDUNIT.BIN has this layout.
    constexpr uint8_t digest[32] = {
        0x1b,0x1c,0xea,0xe4,0x9f,0xc6,0x2d,0xf1,0x06,0x85,0xc1,0xa0,0x62,0x4f,0xbe,0x67,
        0x89,0xf3,0x82,0x18,0x6b,0xe6,0xe1,0x66,0xd3,0x5d,0xca,0xd9,0xf3,0x84,0x3f,0x73};
    std::vector<uint8_t> packed(packed_size);
    if (nx::game_image()->read(entry, offset, packed.data(), packed.size()) != packed.size() ||
        !p5r_pad_test::sha_is(packed.data(), packed.size(), digest)) return {};
    auto raw = p5r_pad_test::unpack(packed, 198176);
    size_t pos = 16;
    for (unsigned group = 0; group < 1000; ++group) {
        if (pos + 16 > raw.size() || raw[pos] * 256u + raw[pos + 1] != group) return {};
        unsigned count = raw[pos + 2];
        pos += 16;
        if (pos + 176 * count > raw.size()) return {};
        // The loader expects the group members. Move their Y below the field
        // (-10000.0, big endian) without deleting groups or changing quest NPCs.
        for (unsigned k = 0; k < count; ++k, pos += 176)
            std::memcpy(raw.data() + pos + 100, "\xc6\x1c\x40\x00", 4);
    }
    if (pos != raw.size() || !repack(packed, raw)) return {};
    return packed;
}
}  // namespace p5r_crowd
