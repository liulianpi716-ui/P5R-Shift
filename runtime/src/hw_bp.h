// Hardware watchpoints (perf_event_open): the Linux/Android way to ask "which instruction writes to this address",
// which is what Cheat Engine does with the x86 debug registers.
//
// This replaces the page-protection route for camera work: mprotect works on whole 4 KB pages, so a camera object's
// many per-frame stores all fault and the game stalls. A hardware breakpoint traps only on the watched address and
// costs the game nothing.
//
// AArch64 has four data breakpoint slots; a watch covers 1, 2, 4 or 8 bytes and must be naturally aligned.
#pragma once

#include <cstdint>

namespace nx::plat {

struct HwBpSample {
    uint64_t ip = 0;   // the instruction that stored (guest address)
    uint32_t tid = 0;  // the thread that stored
    int slot = 0;
};

// Arm a write watchpoint on [addr, addr+len). Returns the slot (>= 0) or a negative errno (-ENOSPC when all four
// slots are taken, -EINVAL for a length that is not 1/2/4/8 or an unaligned address).
int hw_bp_arm(uint64_t addr, uint32_t len);

void hw_bp_disarm(int slot);

// Read the traps recorded since the previous call. Returns how many were written to `out`.
int hw_bp_read(int slot, HwBpSample* out, int max);

// How many slots the platform has (4 on AArch64, 0 where the feature is missing).
int hw_bp_slots();

}  // namespace nx::plat
