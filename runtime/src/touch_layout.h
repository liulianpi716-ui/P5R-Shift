// Drawn touch controls: the per-game button layout (touch_layout.cpp).
#pragma once

#include <cstddef>
#include <cstdint>

#include "platform.h"
#include "prompt_input.h"
#include "touch_layout_data.h"

namespace nx::plat {

// Labels drawn on the buttons: glyphs of kFont in nvn/nvn_present.cpp (read by tools/shaders/present/overlay.frag).
enum Glyph : uint32_t {
    kGlyphNone, kGlyphA, kGlyphB, kGlyphX, kGlyphY, kGlyphL, kGlyphR, kGlyphZ, kGlyphPlus, kGlyphMinus,
    kGlyphUp, kGlyphDown, kGlyphLeft, kGlyphRight, kGlyph3, kGlyphDigit0,  // ..kGlyphDigit0 + 9
};
constexpr uint32_t touch_label(Glyph first, Glyph second = kGlyphNone) { return first | uint32_t(second) << 5; }

// The game's layout (count 0: the game handles touch its own way).
void refresh_touch_layout();
const TouchButton* touch_buttons(size_t& count);
#ifdef NX_P5R
extern "C" const uint8_t p5r_control_masks[9][8192];
#endif
const uint8_t* touch_icons(unsigned page);
int prompt_input_style();
void set_prompt_input_style(int style);
int touch_prompt_style();
#if defined(__ANDROID__) && defined(NX_P5R)
uint64_t take_keyboard_sample(uint64_t& edges, uint64_t* extra, uint64_t* taps);
#endif
// Launcher settings (config.txt NX_TOUCH_*): drawn and accepted at all, stick on the right half, brightness scale.
bool touch_enabled();
bool touch_hidden();
bool touch_mirrored();
float touch_opacity_scale();
// The button under (x, y) (0..1 across the screen; aspect = width / height), or 0.
const TouchButton* touch_hit(float x, float y, float aspect);
// The other half of the screen (not the stick's), where no button is, drags the right stick (P5R: the camera).
bool touch_right_stick();
constexpr float kStickRing = 0.12f;  // the stick ring's radius at rest, a fraction of the screen height
// Where the stick's ring is drawn at rest (x, y across the screen, r a fraction of its height). The left stick takes
// the touches of that half of the screen that miss the buttons.
void touch_stick_rest(float& x, float& y, float& r);
float touch_stick_opacity();
struct StickZone {
    int left=0, top=0, right=350, bottom=1000, fixed=0, show=0, travel=120;
    bool custom=false;
    bool contains(float x,float y) const {
        return x*1000>=left && x*1000<=right && y*1000>=top && y*1000<=bottom;
    }
};
void set_touch_action_masks(unsigned eye, unsigned run, unsigned assist);
uint64_t touch_action_button(unsigned action);
bool stick_only_layout();
const StickZone& stick_zone();
bool touch_stick_side(float x);  // x (0..1 across the screen) is on the stick's half
// What the left stick pushed nearly all the way also holds (Wonder: Y, dash), or 0.
uint64_t touch_stick_full_button();

}  // namespace nx::plat
