#include "../runtime/src/prompt_input.h"
#if defined(__wasm__)
#define assert(condition) do { if (!(condition)) __builtin_trap(); } while (0)
#else
#include <cassert>
#endif

extern "C" int prompt_input_test() {
    using namespace nx::plat;
    assert(!pad_profile(-1) && !pad_profile(PromptCount));
    for (int fixed = SwitchPad; fixed < PromptCount; ++fixed)
        for (int active = -1; active < PromptCount; ++active) {
            assert(resolve_prompt(active, PS5Pad, false, fixed) == fixed);
            assert(resolve_prompt(active, SwitchPad, true, fixed) == fixed);
        }
    assert(resolve_prompt(-1, PS4Pad, false, -1) == PS4Pad);
    assert(resolve_prompt(-1, PS4Pad, true, -1) == XboxPad);
    assert(resolve_prompt(Keycaps, PS4Pad, true, -1) == Keycaps);
    for (int profile = SwitchPad; profile < PromptCount; ++profile) {
        for (unsigned slot = 0; slot < 4; ++slot) {
            unsigned game = profile_face(profile, slot);
            assert(profile_face(profile, game) == slot);
            if (profile != SwitchPad) assert(android_face(profile, slot) == game);
        }
    }
    assert(profile_face(SwitchPad, 2) == 2 && android_face(SwitchPad, 3) == 2);
    assert(profile_face(XboxPad, 3) == 2 && profile_face(XboxPad, 2) == 3);
    assert(profile_face(PS4Pad, 3) == 2 && profile_face(PS5Pad, 3) == 2);
    assert(profile_face(Keycaps, 2) == 2);
    assert(profile_face(XboxPad, 0) == 0 && profile_face(XboxPad, 1) == 1);
    assert(android_face(SwitchPad, 1) == 0 && android_face(XboxPad, 0) == 0);
    struct TestPad { unsigned buttons; int lx, ly, rx, ry; };
    TestPad first{1, 20000, -15000, 0, 0}, second{4, 0, 0, -20000, 25000}, merged{};
    merge_pad(merged, first);
    merge_pad(merged, second);
    merge_pad(merged, TestPad{});
    assert(merged.buttons == 5 && merged.lx == 20000 && merged.ly == -15000);
    assert(merged.rx == -20000 && merged.ry == 25000);
    merged = {};
    merge_pad(merged, first);
    assert(merged.buttons == 1 && merged.rx == 0);
    PromptAxes axes;
    float values[8]{};
    assert(!axes.update(values));
    values[0] = 0.54f;
    assert(!axes.update(values));
    values[0] = 0.7f;
    assert(axes.update(values));
    assert(!axes.update(values));
    values[0] = 0.4f;
    assert(!axes.update(values));
    values[6] = 0.8f;
    assert(axes.update(values));
    values[0] = 0.2f;
    values[6] = 0.0f;
    assert(!axes.update(values));
    values[0] = -0.8f;
    assert(axes.update(values));
    values[0] = __builtin_nanf("");
    assert(!axes.update(values));
    assert(!axes.update(values));
    assert(!prompt_touch_motion(0.19f, 0.1f, false));
    assert(!prompt_touch_motion(0.5f, 0.01f, false));
    assert(prompt_touch_motion(0.21f, 0.1f, false));
    assert(prompt_touch_motion(0.15f, 0.1f, true));
    assert(!prompt_touch_motion(0.1f, 0.1f, true));
    assert(!prompt_touch_motion(__builtin_nanf(""), 0.1f, false));
    return 0;
}
#if !defined(__wasm__)
int main() { return prompt_input_test(); }
#endif
