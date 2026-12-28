// Memory guard (Android), as memguard_mac.cpp: the process's memory is checked every 2500 ms, logged every 30 s, and
// past the limit the process ends at once, before the low-memory killer takes it (or the phone thrashes). The limit is
// NX_MEM_LIMIT_GB (config.txt), else 60% of the phone's RAM.
//
// What it reads (NX_MEMGUARD, docs/nvn/android-perf/PHASE4.md H0/H1):
//   statm (default)  resident pages from /proc/self/statm: the kernel's counters, no page-table walk. Resident >= Pss,
//                    so the guard stays on the safe side.
//   smaps            Pss from /proc/self/smaps_rollup, as before. That read walks every page-table entry of the
//                    multi-GB guest heap under the mm lock: 38-63 ms on a Galaxy S23, and every mprotect, mmap,
//                    munmap and page fault of the game waits behind it. It was the course's 45-60 ms main-thread
//                    hitch every ~300 ms. Never read it periodically on Android; this mode is for memory studies.
//   ab               alternates smaps and statm every 160 reads (~40 s), for an A/B inside one run.
//   off              no guard.
// Each read is timed; memguard_overlap_ns tells how much of a time window a read covered (the hitch lines).
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include <nx/runtime.h>

#include "platform.h"

namespace nx::plat {

namespace {

uint64_t smaps_pss_bytes() {
    FILE* f = std::fopen("/proc/self/smaps_rollup", "r");
    if (!f) return 0;
    char line[256];
    uint64_t kb = 0;
    while (std::fgets(line, sizeof line, f))
        if (std::strncmp(line, "Pss:", 4) == 0) {
            kb = std::strtoull(line + 4, nullptr, 10);
            break;
        }
    std::fclose(f);
    return kb << 10;
}

uint64_t statm_resident_bytes() {
    FILE* f = std::fopen("/proc/self/statm", "r");
    if (!f) return 0;
    unsigned long long size = 0, resident = 0;
    if (std::fscanf(f, "%llu %llu", &size, &resident) != 2) resident = 0;
    std::fclose(f);
    return uint64_t(resident) * uint64_t(sysconf(_SC_PAGESIZE));
}

// Cheap counters (no page-table walk): VmSwap/RssAnon/RssFile from /proc/self/status, MemAvailable/SwapFree from
// /proc/meminfo. Logged every 30 s next to the resident figure (MEMORY.md item 11).
uint64_t kb_field(const char* path, const char* key) {
    FILE* f = std::fopen(path, "r");
    if (!f) return 0;
    char line[256];
    size_t n = std::strlen(key);
    uint64_t kb = 0;
    while (std::fgets(line, sizeof line, f))
        if (std::strncmp(line, key, n) == 0) {
            kb = std::strtoull(line + n, nullptr, 10);
            break;
        }
    std::fclose(f);
    return kb;
}

struct Read {
    std::atomic<uint64_t> begin{0}, end{0};
};
Read g_reads[16];
std::atomic<uint32_t> g_read_next{0};

}  // namespace

uint64_t memguard_overlap_ns(uint64_t from, uint64_t to) {
    uint64_t total = 0;
    for (Read& r : g_reads) {
        uint64_t b = r.begin.load(std::memory_order_relaxed), e = r.end.load(std::memory_order_relaxed);
        if (!e || e <= from || b >= to) continue;
        total += (e < to ? e : to) - (b > from ? b : from);
    }
    return total;
}

// The game thread only publishes transitions. Coalesce bursts on the guard thread.
static std::atomic<uint32_t> scene_epoch{0};
static std::atomic<bool> trim_pending{false};

void notify_scene_memory() { scene_epoch.fetch_add(1, std::memory_order_relaxed); }

bool take_scene_cache_trim() { return trim_pending.exchange(false, std::memory_order_relaxed); }

void start_memory_guard() {
    const char* e = std::getenv("NX_MEM_LIMIT_GB");
    double ram = double(sysconf(_SC_PHYS_PAGES)) * double(sysconf(_SC_PAGESIZE)) / double(1ull << 30);
    double gb = e ? std::atof(e) : 0.0;
    if (gb <= 0) gb = ram > 0 ? ram * 0.6 : 6.0;
    const uint64_t limit = uint64_t(gb * double(1ull << 30));
    const char* m = std::getenv("NX_MEMGUARD");
    const std::string mode = m ? m : "statm";
    if (mode == "off") {
        log("memory: guard off (NX_MEMGUARD=off)");
        return;
    }
    log("memory: guard at %.1f GB (the phone has %.1f GB), source %s", gb, ram, mode.c_str());
    std::thread([limit, gb, mode, ram] {
        const uint64_t low_kib = std::max<uint64_t>(768 * 1024, uint64_t(ram * 131072));
        uint64_t previous = 0, next_trim = 0;
        uint32_t last_scene = 0;
        bool follow_up = false;
        uint64_t ticks = 0, peak = 0, read_ns = 0, read_max = 0;
        bool smaps = mode == "smaps" || mode == "ab";
        for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2500));
            if (mode == "ab" && ticks && ticks % 16 == 0) {
                smaps = !smaps;
                log("memory: guard source %s -> %s", smaps ? "statm" : "smaps", smaps ? "smaps" : "statm");
            }
            Read& r = g_reads[g_read_next.fetch_add(1) % 16];
            uint64_t t0 = monotonic_ns();
            r.end = 0, r.begin = t0;
            uint64_t f = smaps ? smaps_pss_bytes() : statm_resident_bytes();
            uint64_t t1 = monotonic_ns();
            r.end = t1;
            read_ns += t1 - t0, read_max = std::max(read_max, t1 - t0);
            if (f > peak) peak = f;
            const uint32_t scene = scene_epoch.load(std::memory_order_relaxed);
            const bool changed = scene != last_scene;
            // Reuse the periodic system sample even without a scene change.
            const bool periodic = (ticks + 1) % 12 == 0;
            const bool high_rss = f >= limit * 4 / 5;
            uint64_t avail = 0;
            if (changed || follow_up || periodic || (high_rss && ticks >= next_trim)) {
                avail = kb_field("/proc/meminfo", "MemAvailable:");
                const bool pressure = (avail && avail < low_kib) || high_rss;
                const bool request = pressure && ticks >= next_trim;
                if (request) {
                    trim_pending.store(true, std::memory_order_relaxed);
                    next_trim = ticks + 4;  // 4 x 2.5 seconds
                }
                log("memory: scene=%u changes=%u %s MiB prev=%llu now=%llu peak=%llu available=%llu trim=%d",
                    scene, scene - last_scene, smaps ? "pss" : "rss", (unsigned long long)(previous >> 20),
                    (unsigned long long)(f >> 20), (unsigned long long)(peak >> 20),
                    (unsigned long long)(avail >> 10), int(request));
                last_scene = scene;
                follow_up = changed;
            }
            previous = f;
            if (++ticks % 12 == 0) {
                log("memory: %.2f GB %s (peak %.2f GB, limit %.1f GB), read avg %.2f ms, max %.2f ms",
                    double(f) / double(1ull << 30), smaps ? "Pss (smaps)" : "resident (statm)",
                    double(peak) / double(1ull << 30), gb, double(read_ns) / 12e6, double(read_max) / 1e6);
                read_ns = read_max = 0;
                log("memory: anon %llu MB, file %llu MB, swapped %llu MB (VmSwap) | system: MemAvailable %llu MB, SwapFree %llu MB",
                    (unsigned long long)(kb_field("/proc/self/status", "RssAnon:") >> 10),
                    (unsigned long long)(kb_field("/proc/self/status", "RssFile:") >> 10),
                    (unsigned long long)(kb_field("/proc/self/status", "VmSwap:") >> 10),
                    (unsigned long long)(avail >> 10),
                    (unsigned long long)(kb_field("/proc/meminfo", "SwapFree:") >> 10));
            }
            if (f > limit) {
                log("memory: %.2f GB is over the %.1f GB limit (NX_MEM_LIMIT_GB): stopping",
                    double(f) / double(1ull << 30), gb);
                _exit(3);
            }
        }
    }).detach();
}

}  // namespace nx::plat
