#pragma once
#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

// P5M1: Java settings followed by a virtual CPK prefix, source ids and sorted byte ranges.
// Source paths are fixed, never supplied by the archive. Open handles survive index replacement.
namespace nx::p5r_patch {
struct Overlay {
    struct Range { uint64_t start, offset, length; uint32_t source; };
    std::vector<Range> ranges;
    using Stream = std::unique_ptr<FILE, decltype(&std::fclose)>;
    std::vector<Stream> files;
    std::vector<unsigned char> prefix;
    uint64_t size = 0;

    bool load(const std::string& root) {
        const auto dir = root + "/mods/_P5RP/";
        Stream in(plat::fopen_utf8(dir + "active.idx", "rb"), std::fclose);
        if (!in) return false;
        auto number = [&](int bytes) -> uint64_t {
            uint64_t v = 0;
            while (bytes--) v = (v << 8) | uint8_t(std::getc(in.get()));
            return v;
        };
        if (number(4) != 0x50354d31) return false;
        const auto at = number(4);
        if (at < 12 || plat::fseek64(in.get(), at, SEEK_SET)) return false;
        auto count = number(4), len = number(4);
        if (count > 4096 || len > 48*1024*1024 || (count > 1 ? len < 2048 : len != 0)) return false;
        prefix.resize(len);
        if (len && std::fread(prefix.data(), 1, len, in.get()) != len) return false;
        std::vector<uint64_t> sizes;
        for (size_t i = 0; i < count; i++) {
            auto id = number(8), bytes = number(8);
            auto path = id ? dir + std::to_string(id) + ".cpk" : root + "/mods/translation/romfs/CPK/PATCH1.CPK";
            Stream src(plat::fopen_utf8(path, "rb"), std::fclose);
            if (!src || plat::fseek64(src.get(), 0, SEEK_END) || bytes < 16 ||
                uint64_t(plat::ftell64(src.get())) != bytes) return false;
            sizes.push_back(bytes);
            files.push_back(std::move(src));
        }
        if (count == 1) {
            size = sizes[0];
            ranges.push_back({0, 0, size, 0});
        } else if (count > 1) {
            size = len;
            auto n = number(4);
            if (!n || n > 100000) return false;
            for (size_t i = 0; i < n; i++) {
                Range r{number(8), number(8), number(8), uint32_t(number(4))};
                if (r.source >= count || r.start != size || r.offset > sizes[r.source] ||
                    r.length > UINT32_MAX || r.length > sizes[r.source] - r.offset) return false;
                size += (r.length + 511) & ~uint64_t(511);
                if (r.length) ranges.push_back(r);
            }
        }
        return !std::feof(in.get()) && !std::ferror(in.get());
    }

    uint64_t read(uint64_t pos, void* dst, uint64_t bytes) const {
        if (pos >= size || !bytes || bytes > INT64_MAX) return 0;
        bytes = std::min(bytes, size - pos);
        auto* out = static_cast<unsigned char*>(dst);
        const auto end = pos + bytes;
        auto it = std::lower_bound(ranges.begin(), ranges.end(), pos,
                [](const Range& r, uint64_t off) { return r.start + r.length <= off; });
        for (auto p = pos; p < end;) {
            auto* buf = out + (p - pos);
            if (p < prefix.size()) {
                auto n = std::min<uint64_t>(end, prefix.size()) - p;
                std::memcpy(buf, prefix.data() + p, n);
                p += n;
            } else if (it == ranges.end() || p < it->start) {
                auto n = (it == ranges.end() ? end : std::min(end, it->start)) - p;
                std::memset(buf, 0, n);
                p += n;
            } else {
                auto n = std::min(end, it->start + it->length) - p;
                auto got = plat::read_at(files[it->source].get(), it->offset + (p - it->start), buf, n);
                if (got != n) return p - pos + got;
                p += n;
                ++it;
            }
        }
        return bytes;
    }
};
} // namespace nx::p5r_patch
