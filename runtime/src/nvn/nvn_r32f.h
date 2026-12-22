// H batch (GPT 09 02_下一步实验.md §1): the local R32F clear barrier without the G observation record.
// NX_R32F_CLEAR_BARRIER: only the exact value "1" inserts the one local barrier between the zero init clear and the
// game's full-image clear of the same 1x1 R32F subresource. "0", unset and any other value leave the original
// rendering path untouched (no record, no barrier, no extra per-clear work). No candidate table, no bind128
// matching, no logs, no GPU readback: an unrecorded package has no runtime hit count.
#pragma once

#include <cstdint>
#include <cstdlib>

namespace nx::nvn::r32f {

inline bool insert() {
    const char* e = std::getenv("NX_R32F_CLEAR_BARRIER");
    return e && e[0] == '1' && e[1] == 0;
}

// What fill_target reports about the zero initialisation it issued in THIS call (local return info, no global
// write record): whether the zero clear command was really recorded, on which image/command buffer, and whether
// ensure_contents returned the same image and left it in TRANSFER_DST_OPTIMAL (no other clear or layout change).
struct InitClear {
    bool issued = false;
    void* img = nullptr;
    uint64_t cb = 0;
    bool ensure_same = false;       // ensure_contents returned the same image
    bool ensure_layout_dst = false; // layout after ensure is still TRANSFER_DST_OPTIMAL
    bool ensure_wrote = false;      // ensure_contents itself issued a write (upload / texel writes / zero clear)
};

// Eligibility inputs evaluated at the game's full-image clear, after transition() to TRANSFER_DST_OPTIMAL.
struct Inputs {
    bool init_issued = false;       // a zero clear really was recorded in this call
    bool ensure_same = false;       // ensure_contents did not swap the image
    bool ensure_layout_dst = false; // ensure_contents left the image in TRANSFER_DST_OPTIMAL
    bool ensure_no_write = false;   // ensure_contents itself issued no write (upload / texel writes / zero clear)
    bool one_by_one = false;        // texture and image are 1x1
    bool r32_sfloat = false;        // image format is R32_SFLOAT
    bool color = false;             // colour aspect
    bool whole = false;             // the clear covers the whole image rectangle
    bool all_channels = false;      // mask & 15 == 15 (all four channels)
    bool same_image = false;        // the cleared image is the image the zero clear went to
    bool same_subresource = false;  // same mip level and layer as the zero clear (0 / 0)
    bool same_cb = false;           // same command buffer
    bool no_existing_dep = false;   // pre-clear layout was already TRANSFER_DST_OPTIMAL: transition() added no barrier
};

inline bool eligible(const Inputs& in) {
    return in.init_issued && in.ensure_same && in.ensure_layout_dst && in.ensure_no_write && in.one_by_one &&
           in.r32_sfloat && in.color && in.whole && in.all_channels && in.same_image && in.same_subresource &&
           in.same_cb && in.no_existing_dep;
}

}  // namespace nx::nvn::r32f
