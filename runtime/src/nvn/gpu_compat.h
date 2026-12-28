#pragma once
#include <algorithm>

namespace nx::nvn::compat {
enum class Mode { core, extension, fallback };

constexpr Mode format_list(bool core12, bool advertised) {
    return core12 ? Mode::core : advertised ? Mode::extension : Mode::fallback;
}

constexpr float anisotropy(float requested, bool enabled, float limit) {
    return enabled ? std::min(requested, limit) : 1.0f;
}

constexpr float lod_bias(float bias, float limit) { return std::clamp(bias, -limit, limit); }

constexpr bool texture(bool enabled, unsigned available, unsigned required) {
    return enabled && (available & required) == required;
}
}  // namespace nx::nvn::compat
