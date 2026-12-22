#include "../runtime/src/prompt_input.h"
#include "../runtime/src/touch_layout_data.h"

// Return independent failures so the freestanding test can run under Node.
extern "C" int touch_layout_test() {
    using namespace nx::plat;
    int failures = 0;
    for (int style=SwitchPad; style<PromptCount; ++style) {
        if (resolve_prompt(-1,style,true)!=XboxPad || resolve_prompt(-1,style,false)!=style ||
            resolve_prompt(style,SwitchPad,true)!=style) return 32768;
    }
    for (int style = SwitchPad; style < Keycaps; ++style)
        if (touch_panel_count(style) != 16) failures |= 1;
    if (touch_panel_count(Keycaps) != 28) failures |= 2;
    for (int style = SwitchPad; style < PromptCount; ++style)
        for (unsigned slot = 0; slot < (style == Keycaps ? 28u : 16u); ++slot)
            if (touch_label_id(style, slot) != 1024u + 64u * unsigned(style) + slot)
                failures |= 4;
    if (touch_panel_count(Keycaps) <= 16) failures |= 8; // slot 16
    if (touch_panel_count(Keycaps) <= 22) failures |= 16;
    if (touch_panel_count(Keycaps) <= 26) failures |= 32;
    if (kScreenKeys != 28 || kScreenSlots[26] != 31 || touch_keyboard_button(27).key_slot != 27) failures |= 16;
    for (unsigned i = 0; i < kScreenKeys; ++i) {
        const auto b = touch_keyboard_button(i);
        if (b.button || b.key_slot != int(kScreenSlots[i]) || b.profile != Keycaps || b.r <= 0 ||
            b.x <= 0 || b.x >= 1 || b.y <= 0 || b.y >= 1 ||
            b.label != touch_label_id(Keycaps, i)) failures |= 64;
        for (unsigned j = 0; j < i; ++j) {
            const auto other = touch_keyboard_button(j);
            if (b.key_slot == other.key_slot || b.x == other.x && b.y == other.y) failures |= 128;
            const float dx = (b.x-other.x)*16/9, dy = b.y-other.y;
            if (dx > -touch_width(b)-touch_width(other) && dx < touch_width(b)+touch_width(other) &&
                dy > -b.r-other.r && dy < b.r+other.r) failures |= 256;
        }
    }
    // Physical keyboard order, independent of screen order. Each extra SDF page
    // skips slot 9 (reserved for Alt by the built-in shader).
    unsigned extras=0;
    for (unsigned code=0; code<104; ++code) {
        const auto key=deck_key(code);
        const auto usage=kTouchKeyUsage[code];
        if (!usage || usage>=256) return 1024;
        for (unsigned j=0; j<code; ++j) if (kTouchKeyUsage[j]==usage) return 1024;
        if (key.profile!=Keycaps || (code<37 && key.key_slot!=int(code))) return 2048;
        unsigned screen=0;
        while (screen<kScreenKeys && kScreenSlots[screen]!=code) ++screen;
        if (screen<kScreenKeys) {
            if (key.label!=touch_label_id(Keycaps,screen)) return 4096;
        } else {
            const unsigned tile=extras%21;
            if (key.label!=touch_label_id(5+extras/21,tile+(tile>=9))) return 8192;
            ++extras;
        }
    }
    if (extras!=76 || deck_key(104).label) return 16384;
    return failures;
}
