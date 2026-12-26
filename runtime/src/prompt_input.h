#pragma once

namespace nx::plat {
// Same order as PadStyle.VALUES. Map a source to Npad only at the game boundary.
enum PromptStyle { SwitchPad, XboxPad, PS4Pad, PS5Pad, Keycaps, PromptCount };
constexpr int resolve_prompt(int active, int preset, bool custom, int fixed = -1) {
    if (fixed >= 0 && fixed < PromptCount) return fixed;
    return active >= 0 ? active : (custom ? XboxPad : preset);
}
constexpr bool pad_profile(int style) { return style >= 0 && style < PromptCount; }
// Face slots: A/B/X/Y, Cross/Circle/Square/Triangle, J/K/U/I.
// This permutation is its own inverse for the game prompt lookup.
constexpr unsigned profile_face(int style, unsigned slot) {
    return (style == XboxPad || style == PS4Pad || style == PS5Pad) && (slot == 2 || slot == 3)
        ? (slot ^ 1u) : slot;
}
// Android reports bottom/right/left/top as A/B/X/Y.
constexpr unsigned android_face(int style, unsigned position) {
    return style == SwitchPad ? (position ^ 1u) : profile_face(style, position);
}
// Merge the two sticks independently. A neutral report from one controller
// must not cancel movement or camera input from another.
template<class Pad>
inline void merge_pad(Pad& output, const Pad& pad) {
    output.buttons |= pad.buttons;
    auto power = [](int x, int y) { return 1LL*x*x + 1LL*y*y; };
    if (power(pad.lx, pad.ly) > power(output.lx, output.ly)) {
        output.lx = pad.lx;
        output.ly = pad.ly;
    }
    if (power(pad.rx, pad.ry) > power(output.rx, output.ry)) {
        output.rx = pad.rx;
        output.ry = pad.ry;
    }
}
// Re-arm only below the release threshold. A held stick or trigger cannot
// steal the prompt from another input source on every motion event.
inline bool prompt_axis_active(float value, bool was_active) {
    return __builtin_isfinite(value) && __builtin_fabsf(value) > (was_active ? 0.35f : 0.55f);
}
inline bool prompt_touch_motion(float displacement, float movement, bool was_active) {
    return __builtin_isfinite(displacement) && __builtin_isfinite(movement) &&
           movement >= 0.08f && displacement > (was_active ? 0.12f : 0.20f);
}
struct PromptAxes {
    bool active[8]{};
    bool update(const float (&values)[8]) {
        bool pressed = false;
        for (unsigned i = 0; i < 8; ++i) {
            const bool next = prompt_axis_active(values[i], active[i]);
            pressed |= next && !active[i];
            active[i] = next;
        }
        return pressed;
    }
};
}  // namespace nx::plat
