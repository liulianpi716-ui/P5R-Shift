#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <array>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "game_image.h"
#include "nxcrypto.h"

namespace p5r_pad_test {
inline uint32_t le32(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
inline bool sha_is(const void* p, size_t n, const uint8_t (&expected)[32]) {
    uint8_t hash[32];
    nxi::sha256(p, n, hash);
    return std::memcmp(hash, expected, sizeof hash) == 0;
}
constexpr uint8_t nx_hash[32] = {0xfb,0x48,0x57,0xc6,0xa6,0xe6,0xcb,0x10,0x4d,0x5b,0x1f,0xb9,0x0a,0x17,0x8e,0x3a,
                                0xaa,0x94,0x56,0xdd,0x1f,0xef,0xb6,0x0f,0xc2,0xf8,0x79,0x76,0xa3,0xa9,0xb2,0x58};
constexpr uint8_t rt_hash[32] = {0x90,0xea,0x3e,0x09,0xa6,0x82,0x2d,0xcd,0xdc,0xaf,0x5c,0x77,0x2c,0x11,0x71,0xf1,
                                0x2e,0xb7,0x96,0xec,0xaa,0x7b,0xbb,0x2a,0x78,0x69,0xf6,0xcf,0x7a,0x3e,0x27,0x0d};

// CRILAYLA is read only from the player's image. Reject incomplete streams.
inline std::vector<uint8_t> unpack(const std::vector<uint8_t>& src, size_t expected) {
    constexpr size_t max_pack_bytes = 13517248;  // BUTTON_PS4.PAK, largest supported family
    if (src.size() < 0x110 || std::memcmp(src.data(), "CRILAYLA", 8) ||
        expected < 0x100 || expected > max_pack_bytes || le32(src.data() + 8) != expected - 0x100) return {};
    const uint32_t head = le32(src.data() + 12);
    if (uint64_t(head) + 0x110 > src.size()) return {};
    std::vector<uint8_t> out(expected);
    std::memcpy(out.data(), src.data() + 0x10 + head, 0x100);
    int64_t pos = int64_t(src.size()) - 0x101, w = int64_t(out.size()) - 1;
    unsigned bits = 0, left = 0;
    bool ok = true;
    auto get = [&](unsigned n) {
        unsigned value = 0;
        while (n) {
            if (!left) {
                if (pos < 0x10) { ok = false; return 0u; }
                bits = src[size_t(pos--)]; left = 8;
            }
            unsigned take = std::min(n, left);
            value = (value << take) | ((bits >> (left - take)) & ((1u << take) - 1));
            left -= take; n -= take;
        }
        return value;
    };
    while (w >= 0x100 && ok) {
        if (!get(1)) { out[size_t(w--)] = uint8_t(get(8)); continue; }
        const int64_t back = get(13) + 3;
        uint32_t length = 3;
        bool more = true;
        for (unsigned n : {2u, 3u, 5u, 8u}) {
            unsigned v = get(n); length += v;
            if (v != (1u << n) - 1) { more = false; break; }
        }
        while (more && ok) { unsigned v = get(8); length += v; more = v == 255; }
        if (!ok || length > uint64_t(w - 0xff) || w + back >= int64_t(out.size())) return {};
        while (length--) { out[size_t(w)] = out[size_t(w + back)]; --w; }
    }
    return ok && w == 0xff ? out : std::vector<uint8_t>{};
}
inline std::vector<uint8_t> read_rt() {
    const auto* image = nx::game_image();
    if (!image) return {};
    const auto* cpk = image->find("CPK/ALL_ASIA.CPK");
    constexpr uint64_t offset = 0x33d2dc00, size = 1133376;
    if (!cpk || cpk->dir || cpk->size != 13639759552ull || offset + size > cpk->size) return {};
    std::vector<uint8_t> packed(size);
    if (image->read(*cpk, offset, packed.data(), size) != size) return {};
    auto pak = unpack(packed, 12182336);
    constexpr size_t data = 0xa0c3c0, bytes = 114960;
    if (pak.size() != 12182336 || data < 0x100 || data + bytes > pak.size() ||
        std::memcmp(pak.data() + data - 0x100, "rt_w.dds", 9) || le32(pak.data() + data - 4) != bytes ||
        std::memcmp(pak.data() + data, "DDS ", 4) || !sha_is(pak.data() + data, bytes, rt_hash)) return {};
    return {pak.begin() + data, pak.begin() + data + bytes};
}
inline std::vector<uint8_t> read_pack(uint64_t offset, size_t size, size_t expanded) {
    const auto* image = nx::game_image();
    const auto* cpk = image ? image->find("CPK/ALL_ASIA.CPK") : nullptr;
    if (!cpk || cpk->dir || cpk->size != 13639759552ull || offset > cpk->size || size > cpk->size - offset) return {};
    std::vector<uint8_t> packed(size);
    if (image->read(*cpk, offset, packed.data(), size) != size) return {};
    return unpack(packed, expanded);
}
struct Sprite {
    size_t offset = 0, size = 0;
    std::array<uint32_t, 4> crop{};
};
using Sprites = std::map<std::string, Sprite>;
inline bool parse(const std::vector<uint8_t>& pak, const std::vector<uint8_t>& dat, Sprites& out, unsigned count = 146) {
    if (!count || count > 146 || !out.empty() || dat.size() != 4 + count * 0x90 || le32(dat.data()) != count) return false;
    std::map<std::string, std::array<uint32_t, 4>> crops;
    for (unsigned i = 0; i < count; ++i) {
        const uint8_t* r = dat.data() + 4 + i * 0x90;
        const auto* end = static_cast<const uint8_t*>(std::memchr(r, 0, 0x80));
        if (!end || end == r) return false;
        std::array<uint32_t, 4> box{};
        for (unsigned j = 0; j < 4; ++j) box[j] = le32(r + 0x80 + j * 4);
        if (!crops.emplace(std::string(reinterpret_cast<const char*>(r), size_t(end - r)), box).second) return false;
    }
    size_t pos = 0;
    for (unsigned i = 0; i < count; ++i) {
        if (pos > pak.size() || pak.size() - pos < 0x100) return false;
        const uint8_t* r = pak.data() + pos;
        const auto* end = static_cast<const uint8_t*>(std::memchr(r, 0, 0xfc));
        if (!end || end - r < 5 || std::memcmp(end - 4, ".dds", 4)) return false;
        std::string name(reinterpret_cast<const char*>(r), size_t(end - r - 4));
        const size_t n = le32(r + 0xfc), data = pos + 0x100;
        auto crop = crops.find(name);
        if (crop == crops.end() || n < 0x80 || n > pak.size() - data) return false;
        const uint8_t* d = pak.data() + data;
        if (std::memcmp(d, "DDS ", 4) || std::memcmp(d + 0x54, "DXT5", 4)) return false;
        const uint32_t width = le32(d + 0x10), height = le32(d + 0x0c);
        const auto& b = crop->second;
        if (!width || !height || b[0] > width || b[1] > height || !b[2] || !b[3] ||
            b[2] > width - b[0] || b[3] > height - b[1] || !out.emplace(name, Sprite{data, n, b}).second) return false;
        pos = (data + n + 0x3f) & ~size_t(0x3f);
    }
    if (pos > pak.size() || pak.size() - pos > 0x100) return false;
    for (; pos < pak.size(); ++pos) if (pak[pos]) return false;
    return out.size() == count;
}
// The keyboard package has seven main variants and seventeen auxiliary slots.
// Keep the original texture names and crop rectangles from the player's image.
struct KeyboardSlot { const char* name; unsigned id, variant; bool extra; };
inline constexpr KeyboardSlot keyboard_slots[] = {
    {"keyboard",0,0,false}, {"keyboard_w",0,1,false}, {"keyboard_b",0,2,false},
    {"keyboard_wg",0,3,false}, {"keyboard_bwg",0,4,false}, {"keyboard_wgb",0,5,false},
    {"keyboard_wf",0,6,false},
    {"num1_retro_0",40,0,true}, {"num1_retro_1",41,0,true},
    {"num2_retro_0",42,0,true}, {"num2_retro_1",43,0,true},
    {"num3_retro_0",44,0,true}, {"num3_retro_1",45,0,true},
    {"num4_retro_0",46,0,true}, {"num4_retro_1",47,0,true},
    {"keyboard_retro_0",48,0,true}, {"keyboard_retro_1",49,0,true},
    {"keyboard_sp",50,0,true}, {"keyboard_bs",51,0,true}, {"keyboard_ag",52,0,true},
    {"keyboard_up",53,0,true}, {"keyboard_dw",54,0,true},
    {"keyboard_rt",55,0,true}, {"keyboard_lt",56,0,true}
};
struct KeyboardPack { uint64_t base = 0; Sprites sprites; };
inline bool prepare_keyboard(KeyboardPack& pack, uint64_t (*allocate)(uint64_t, uint64_t)) {
    auto pak = read_pack(0x3396c800, 81680, 1339840);
    auto dat = read_pack(0x3396a400, 572, 3748);
    Sprites sprites;
    if (!parse(pak, dat, sprites, 26)) return false;
    for (const auto& slot : keyboard_slots)
        if (!sprites.count(slot.name)) return false;
    const uint64_t base = allocate(pak.size(), 0x1000);
    if (!base) return false;
    std::memcpy(reinterpret_cast<void*>(base), pak.data(), pak.size());
    pack.base = base;
    pack.sprites = std::move(sprites);
    return true;
}
inline std::string xbox_name(const std::string& name, bool physical) {
    const size_t split = name.find('_');
    const std::string base = name.substr(0, split), suffix = split == std::string::npos ? "" : name.substr(split);
    std::string target = base;
    if (base == "lbutton") target = "lb";
    else if (base == "rbutton") target = "rb";
    else if (base == "zl") target = "lt";
    else if (base == "zr") target = "rt";
    else if (base == "plus") target = "start";
    else if (base == "minus") target = "back";
    else if (physical && base == "y") target = "x";
    else if (physical && base == "x") target = "y";
    else if (physical && base == "a") target = "b";
    else if (physical && base == "b") target = "a";
    return target + suffix;
}
inline std::string ps_name(const std::string& name) {
    const auto base = name.substr(0, name.find('_'));
    static const std::map<std::string, std::string> names = {
        {"a","x"}, {"b","circle"}, {"x","square"}, {"y","triangle"},
        {"lbutton","l1"}, {"rbutton","r1"}, {"zl","l2"}, {"zr","r2"},
        {"ls","l3"}, {"rs","r3"}, {"plus","option"}, {"minus","tpb"}
    };
    const auto it = names.find(base);
    return it == names.end() ? name : it->second + name.substr(base.size());
}
struct Pair { Sprite nx, xbox, ps[2]{}; };
struct View {
    std::vector<uint8_t> nx_pak;
    std::map<std::string, Pair> pairs;
    uint64_t xbox_base = 0, ps_base[2]{};
};
inline const char* prepare_ps(View& view, unsigned i, uint64_t (*allocate)(uint64_t, uint64_t)) {
    auto pak = i ? read_pack(0x33bf2000, 1292952, 13105600) : read_pack(0x33aa6600, 1358112, 13517248);
    auto dat = i ? read_pack(0x3396b800, 1716, 21028) : read_pack(0x3396b000, 1744, 21028);
    Sprites sprites;
    if (pak.empty()) return "PAK read/unpack";
    if (dat.empty()) return "DAT read/unpack";
    if (!parse(pak, dat, sprites)) return "PAK/DAT parse";
    for (const auto& pair : view.pairs) if (!sprites.count(ps_name(pair.first))) return "name mismatch";
    const uint64_t base = allocate(pak.size(), 0x1000);
    if (!base) return "allocation";
    std::memcpy(reinterpret_cast<void*>(base), pak.data(), pak.size());
    view.ps_base[i] = base;
    for (auto& pair : view.pairs) pair.second.ps[i] = sprites.at(ps_name(pair.first));
    return nullptr;
}
inline bool prepare(View& view, bool physical, uint64_t (*allocate)(uint64_t, uint64_t)) {
    auto nx = read_pack(0x33980800, 1203628, 12149568);
    auto nd = read_pack(0x3396a800, 1696, 21028);
    auto xb = read_pack(0x33d2dc00, 1133376, 12182336);
    auto xd = read_pack(0x3396c000, 1696, 21028);
    Sprites ns, xs;
    if (!parse(nx, nd, ns) || !parse(xb, xd, xs)) return false;
    std::set<std::string> used;
    for (const auto& entry : ns) {
        const auto name = xbox_name(entry.first, physical);
        auto it = xs.find(name);
        if (it == xs.end() || !used.insert(name).second) return false;
        view.pairs.emplace(entry.first, Pair{entry.second, it->second});
    }
    const uint64_t base = allocate(xb.size(), 0x1000);
    if (!base) return false;
    std::memcpy(reinterpret_cast<void*>(base), xb.data(), xb.size());
    view.nx_pak = std::move(nx);
    view.xbox_base = base;
    return true;
}
}  // namespace p5r_pad_test
