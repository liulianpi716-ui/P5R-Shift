#pragma once

namespace p5r {
inline unsigned fusion_help_action(const char* name, unsigned action) {
    // 95CE80 builds each mouse entry independently. RD is labelled Back even
    // on the status page where RR is absent. Only correct the original masks.
    if (action == 0x2000 && !__builtin_strcmp(name, "FCL_CMB_BTNHELP_BTN_RD")) return 0x4000;
    if (action == 0x4000 && !__builtin_strcmp(name, "FCL_CMB_BTNHELP_BTN_RR")) return 0x2000;
    return action;
}
}
