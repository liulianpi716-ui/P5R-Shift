// Hardware watchpoints through perf_event_open (Linux/Android's answer to Cheat Engine's "find out what writes to
// this address").
//
// Why this exists: the page-protection route in write_watch.cpp cannot be used on a camera object. mprotect works on
// 4 KB pages, so watching 64 bytes still protects the whole page the camera lives in, and the game rewrites dozens of
// fields in that page every frame. Each store becomes a signal plus an mprotect, the fault rate is thousands a second,
// and the game stops dead (measured twice on 2026-12-03: 60 fps -> 0 fps).
//
// A hardware breakpoint costs nothing per store: the CPU compares the address itself and only traps when it matches,
// so the game runs at full speed and the trap names the exact instruction. This is what Cheat Engine does with the
// x86 debug registers (DBGBVR/DBGWCR on AArch64); perf_event_open is the Linux interface to the same hardware.
//
// The device allows it: /proc/sys/kernel/perf_event_paranoid is -1 and the kernel is built with
// CONFIG_HAVE_HW_BREAKPOINT=y (measured 2026-12-03, Dimensity / Android 16).
//
// Limits: AArch64 has 4 data breakpoint slots, and the kernel does not give a process more than that. A watch covers
// 1, 2, 4 or 8 bytes and must be naturally aligned.
#include "hw_bp.h"

#if defined(__ANDROID__) || defined(__linux__)
#include <cerrno>
#include <cstdio>
#include <cstring>

#include <linux/hw_breakpoint.h>
#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "platform.h"
#include <nx/runtime.h>

namespace nx::plat {
namespace {

#ifndef __NR_perf_event_open
#if defined(__aarch64__)
#define __NR_perf_event_open 241
#else
#define __NR_perf_event_open 298
#endif
#endif

int perf_event_open(perf_event_attr* attr, pid_t pid, int cpu, int group_fd, unsigned long flags) {
    return int(syscall(__NR_perf_event_open, attr, pid, cpu, group_fd, flags));
}

struct HwBp {
    int fd = -1;
    uint64_t addr = 0;
    uint32_t len = 0;
    bool used = false;
};
constexpr int kMaxBp = 4;   // AArch64 data breakpoint slots, the kernel's own limit
HwBp g_bp[kMaxBp];

}  // namespace

// Arm a write watchpoint on [addr, addr+len). pid 0 = this process, any thread. len must be 1, 2, 4 or 8 and the
// address naturally aligned for it. Returns the slot (>= 0), or a negative errno.
int hw_bp_arm(uint64_t addr, uint32_t len) {
    if (!addr || !len) return -EINVAL;
    if (len > 8 || (len & (len - 1)) != 0) return -EINVAL;   // 1, 2, 4, 8 only
    if (addr & (len - 1)) return -EINVAL;                    // must be aligned to its own size
    int slot = -1;
    for (int k = 0; k < kMaxBp; k++)
        if (!g_bp[k].used) { slot = k; break; }
    if (slot < 0) return -ENOSPC;

    perf_event_attr attr;
    std::memset(&attr, 0, sizeof attr);
    attr.type = PERF_TYPE_BREAKPOINT;
    attr.size = sizeof attr;
    attr.config = 0;
    attr.bp_type = HW_BREAKPOINT_W;                       // a store into the address
    attr.bp_addr = addr;
    attr.bp_len = len;
    attr.sample_period = 1;
    attr.sample_type = PERF_SAMPLE_IP | PERF_SAMPLE_TID;
    attr.exclude_kernel = 1;                              // guest code is user space
    attr.exclude_hv = 1;
    attr.disabled = 0;

    const int fd = perf_event_open(&attr, 0, -1, -1, 0);
    if (fd < 0) {
        const int e = errno;
        nx::log("hw_bp: perf_event_open(%llx, %u) failed: %d (%s)", (unsigned long long)addr, len, e, std::strerror(e));
        return -e;
    }
    g_bp[slot] = {fd, addr, len, true};
    nx::log("hw_bp: armed slot %d on %llx (+%u) fd=%d", slot, (unsigned long long)addr, len, fd);
    return slot;
}

void hw_bp_disarm(int slot) {
    if (slot < 0 || slot >= kMaxBp || !g_bp[slot].used) return;
    close(g_bp[slot].fd);
    nx::log("hw_bp: disarmed slot %d on %llx", slot, (unsigned long long)g_bp[slot].addr);
    g_bp[slot] = HwBp{};
}

// Read the samples the kernel has recorded since the last call: one line per trap, with the instruction that did the
// store and the thread. This is the whole point -- the IP is the store site, no decoding of the fault needed.
int hw_bp_read(int slot, HwBpSample* out, int max) {
    if (slot < 0 || slot >= kMaxBp || !g_bp[slot].used) return 0;
    // A small buffer: the records are 16 bytes (IP + TID) and a short window is all a diagnostic needs.
    alignas(8) char buf[4096];
    const ssize_t n = read(g_bp[slot].fd, buf, sizeof buf);
    if (n <= 0) return 0;
    int count = 0;
    const char* p = buf;
    const char* end = buf + n;
    while (p + sizeof(perf_event_header) <= end && count < max) {
        perf_event_header hdr;
        std::memcpy(&hdr, p, sizeof hdr);
        if (hdr.size < sizeof hdr || p + hdr.size > end) break;
        if (hdr.type == PERF_RECORD_SAMPLE) {
            const char* q = p + sizeof hdr;
            uint64_t ip = 0;
            uint32_t tid = 0;
            if (q + 8 <= p + hdr.size) { std::memcpy(&ip, q, 8); q += 8; }
            if (q + 4 <= p + hdr.size) { std::memcpy(&tid, q, 4); q += 4; }
            out[count].ip = ip;
            out[count].tid = tid;
            out[count].slot = slot;
            count++;
        }
        p += hdr.size;
    }
    return count;
}

int hw_bp_slots() { return kMaxBp; }

}  // namespace nx::plat

#else   // not Linux/Android: the watchpoints are a Linux feature

namespace nx::plat {
int hw_bp_arm(uint64_t, uint32_t) { return -ENOSYS; }
void hw_bp_disarm(int) {}
int hw_bp_read(int, HwBpSample*, int) { return 0; }
int hw_bp_slots() { return 0; }
}  // namespace nx::plat

#endif

