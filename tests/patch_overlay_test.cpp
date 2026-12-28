// Run after PatchModsTest with its temporary root and a destination file.
#include <cassert>
#include <fstream>
#include <string>
#include <cstdio>
#include <cstdint>
namespace nx::plat {
FILE* fopen_utf8(const std::string& p, const char* m) { return std::fopen(p.c_str(), m); }
int fseek64(FILE* f, uint64_t at, int mode) { return std::fseek(f, long(at), mode); }
long ftell64(FILE* f) { return std::ftell(f); }
size_t read_at(FILE* f, uint64_t at, void* data, size_t n) {
    assert(!fseek64(f, at, SEEK_SET));
    return std::fread(data, 1, n, f);
}
}
#include "../games/p5r/patch_overlay.h"
int main(int argc, char** argv) {
    assert(argc == 3);
    nx::p5r_patch::Overlay patch;
    assert(patch.load(argv[1]));
    std::vector<char> all(patch.size);
    assert(patch.read(0, all.data(), all.size()) == all.size());
    char buf[733];
    for (size_t pos = 0; pos < all.size(); pos += 317) {
        size_t n = std::min(sizeof buf, all.size() - pos);
        assert(patch.read(pos, buf, sizeof buf) == n && !std::memcmp(buf, all.data() + pos, n));
    }
    assert(!patch.read(patch.size, buf, 1));
    assert(!patch.read(0, buf, UINT64_MAX));
    std::ofstream(argv[2], std::ios::binary).write(all.data(), all.size());
}
