#include "../runtime/src/nvn/gpu_compat.h"
#include <cassert>

int main() {
    using namespace nx::nvn::compat;
    static_assert(format_list(true, false) == Mode::core);
    static_assert(format_list(true, true) == Mode::core);
    static_assert(format_list(false, true) == Mode::extension);
    static_assert(format_list(false, false) == Mode::fallback);
    assert(anisotropy(8, true, 16) == 8);
    assert(anisotropy(16, true, 4) == 4);
    assert(anisotropy(16, false, 16) == 1);
    assert(lod_bias(-0.75f, 2) == -0.75f);
    assert(lod_bias(3, 2) == 2 && lod_bias(-4, 2) == -2);
    assert(texture(true, 0xf, 0xf));
    assert(!texture(false, 0xf, 0xf));
    for (unsigned missing : {1u, 2u, 4u, 8u}) assert(!texture(true, 0xf ^ missing, 0xf));
}
