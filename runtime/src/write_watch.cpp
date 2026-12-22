// Write watches (docs/nvn/android-perf/PLAN.md R4): whether the CPU wrote a range since it was last asked, from page
// protection instead of hashing. A watched range is mapped read-only; the first write into one of its pages faults,
// the crash handler (platform_android.cpp, platform_mac.cpp) hands the address here first, and the page is made
// writable again with the range marked written, so the store retries and succeeds. write_watch_take re-protects the
// range and then reads the mark: a store before the re-protection found the mark already set (its page was writable
// only because a fault set it), one after it faults again.
//
// For Wonder's glyph cache (a 16 MB pitch-linear texture the CPU writes without a flush), which was hashed in full
// every 4th frame (~5 ms on a phone, a spike every 4 frames). Only for game code's stores: the kernel writing into a
// read-only page fails the syscall instead (EFAULT), so it is kept to textures, and dropped with them. POSIX only;
// elsewhere (and with NX_WRITE_WATCH=0) write_watch_add fails and callers hash as before.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <mutex>

#include "platform.h"

#if !defined(_WIN32)
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace nx::plat {

#if !defined(_WIN32)
namespace {

struct Watch {
    std::atomic<uint64_t> addr{0};  // the caller's address (0: a free slot)
    std::atomic<uint64_t> begin{0}, end{0};  // the pages it covers
    uint64_t size = 0;                       // the caller's size
    std::atomic<bool> written{false};
    // The pages written since the last take, as the first and the end of them (UINT64_MAX / 0: none known). Set before
    // `written`, so a take that sees the flag also sees the range; one that races a fault finds the range alone.
    std::atomic<uint64_t> lo{UINT64_MAX}, hi{0};
};
constexpr int kWatches = 16;
Watch g_watches[kWatches];
// Add, remove and take one at a time. A take on the replay thread re-protected a range the game's thread had just
// removed (its texture finalized): the pages stayed read-only with no watch, and the game's next store into them
// was a crash (P5R's video frames: a texture over the same memory made and dropped every frame). The fault handler
// takes no lock: remove makes the pages writable before it forgets the watch, so a fault still finds it.
std::mutex g_watch_lock;
// Ranges whose watch was removed lately. A store can fault on a watched page and reach the handler only after another
// thread removed that watch (pages made writable, watch forgotten): the handler finds no watch, but the address is
// in a retired range, so the store is retried instead of being a crash.
struct Retired {
    std::atomic<uint64_t> begin{0}, end{0};
};
constexpr uint32_t kRetired = 64;
Retired g_retired[kRetired];
std::atomic<uint32_t> g_retired_next{0};

uint64_t page_size() {
    static const uint64_t p = uint64_t(sysconf(_SC_PAGESIZE));
    return p;
}

bool enabled() {
    static const bool on = [] {
        const char* e = std::getenv("NX_WRITE_WATCH");
        return !(e && e[0] == '0');
    }();
    return on;
}

}  // namespace

bool write_watch_add(uint64_t addr, uint64_t size) {
    if (!enabled() || !addr || !size) return false;
    std::lock_guard lk(g_watch_lock);
    uint64_t ps = page_size(), b = addr & ~(ps - 1), e = (addr + size + ps - 1) & ~(ps - 1);
    for (Watch& w : g_watches) {
        uint64_t expected = 0;
        if (!w.addr.compare_exchange_strong(expected, addr)) continue;
        w.begin = b, w.end = e, w.size = size, w.written = true;  // unknown until the first take: written
        w.lo = UINT64_MAX, w.hi = 0;
        if (mprotect(reinterpret_cast<void*>(b), e - b, PROT_READ) != 0) {
            w.addr = 0;
            return false;
        }
        return true;
    }
    return false;
}

void write_watch_remove(uint64_t addr) {
    std::lock_guard lk(g_watch_lock);
    for (Watch& w : g_watches)
        if (w.addr == addr) {
            mprotect(reinterpret_cast<void*>(w.begin.load()), w.end - w.begin, PROT_READ | PROT_WRITE);
            Retired& r = g_retired[g_retired_next++ % kRetired];
            r.begin = 0, r.end = w.end.load(), r.begin = w.begin.load();
            w.begin = w.end = 0;
            w.addr = 0;
        }
}

// The host is about to store into [addr, addr + size) (hle_movie.cpp: a decoded picture copied into the game's
// memory): the watches over it are marked written and those pages made writable with one call each, instead of one
// fault per page (760 for a 1080p NV12 frame, every frame of a film). A take between this and the stores re-protects
// them: the rest of the stores fault as usual.
void write_watch_will_write(uint64_t addr, uint64_t size) {
    if (!enabled() || !addr || !size) return;
    std::lock_guard lk(g_watch_lock);
    uint64_t ps = page_size(), b = addr & ~(ps - 1), e = (addr + size + ps - 1) & ~(ps - 1);
    for (Watch& w : g_watches) {
        if (!w.addr) continue;
        uint64_t lo = std::max<uint64_t>(b, w.begin), hi = std::min<uint64_t>(e, w.end);
        if (lo >= hi) continue;
        for (uint64_t cur = w.lo; lo < cur && !w.lo.compare_exchange_weak(cur, lo);) {}
        for (uint64_t cur = w.hi; hi > cur && !w.hi.compare_exchange_weak(cur, hi);) {}
        w.written = true;
        mprotect(reinterpret_cast<void*>(lo), hi - lo, PROT_READ | PROT_WRITE);
    }
}

bool write_watch_take(uint64_t addr, uint64_t* lo, uint64_t* hi) {
    if (lo) *lo = 0, *hi = UINT64_MAX;  // unknown: all of it
    std::lock_guard lk(g_watch_lock);
    for (Watch& w : g_watches)
        if (w.addr == addr) {
            mprotect(reinterpret_cast<void*>(w.begin.load()), w.end - w.begin, PROT_READ);
            bool was = w.written.exchange(false);
            uint64_t a = w.lo.exchange(UINT64_MAX), b = w.hi.exchange(0);
            if (a < b) {  // the written pages, clipped to the caller's range and made relative to it
                a = a > addr ? a - addr : 0;
                b = std::min<uint64_t>(b - addr, w.size);
                if (lo) *lo = a, *hi = std::max(a, b);
            } else if (lo && !was) {
                *lo = *hi = 0;  // nothing written
            }
            return was || a < b;
        }
    return true;
}

// NX_WW_WHO=1: record the instruction that did each store, which is Cheat Engine's "find out what writes to this
// address". The page-protection fault already tells us the address; the signal context tells us the PC, so the write
// site is a guest address that can be disassembled as main+pc and the structure base read straight off its operand.
//
// This is the step that makes a camera field findable: once the store instruction is known, the offset it uses IS the
// field's offset and the register IS the structure base, with no guessing from value shapes.
namespace {
struct WhoRec {
    std::atomic<uint64_t> pc{0};
    std::atomic<uint64_t> at{0};
    std::atomic<uint64_t> base{0};
    std::atomic<int32_t> disp{0};
    std::atomic<int32_t> size{0};
    std::atomic<uint32_t> count{0};
};
constexpr int kWhoRecs = 64;
WhoRec g_who[kWhoRecs];
std::atomic<uint32_t> g_who_next{0};

void write_watch_decode_store(uint64_t pc, uint64_t at, const uint64_t* regs);
void write_watch_note_who(uint64_t pc, uint64_t at, uint64_t base, int32_t disp, int32_t size);

bool who_enabled() {
    static const bool on = [] {
        const char* e = std::getenv("NX_WW_WHO");
        return e && e[0] == '1';
    }();
    return on;
}

// Decode an AArch64 store to find which register the faulting address was built from, and with what displacement.
// This is a small hand-written decoder for the forms a compiler actually emits for a field store; it is not a general
// disassembler, and it returns nothing (base 0) for anything it does not recognise, which is the safe answer.
//
// Forms handled (the ones that store into a struct field):
//   STR/STRB/STRH (imm, unsigned offset)   31..30=11, 29..27=111, 25..24=01, bit 26=0
//   STR/STRB/STRH (imm, signed/unscaled)   ... 25..24=00, 21..10 = imm9
//   STUR                                   same as above with opc 00
//   STP/STP (signed offset)                29..27=101, 26=0
// The address is base + (imm), and imm is scaled by the access size for the unsigned-offset form, so it is unscaled
// here to report the byte offset.
void decode_store(uint32_t insn, uint64_t pc, uint64_t at, const uint64_t* regs) {
    const uint32_t op0 = (insn >> 25) & 0x3;
    uint32_t rn = 0, rt = 0;
    int64_t imm = 0;
    int32_t bytes = 0;
    bool is_store = false;

    if (((insn >> 27) & 0x7) == 0x7 && ((insn >> 24) & 0x1) == 0x1) {
        // Load/store register (unsigned immediate): size 31..30, opc 23..22, imm12 21..10, Rn 9..5, Rt 4..0
        const uint32_t size = (insn >> 30) & 0x3;
        const uint32_t opc = (insn >> 22) & 0x3;
        const uint32_t imm12 = (insn >> 10) & 0xFFF;
        rn = (insn >> 5) & 0x1F;
        rt = insn & 0x1F;
        bytes = int32_t(1u << size);
        imm = int64_t(imm12) * bytes;
        is_store = (opc == 0x0);  // 00 = store; 01 = load (zero-extend), 10 = load (sign-extend)
    } else if (((insn >> 27) & 0x7) == 0x7 && ((insn >> 24) & 0x1) == 0x0 && ((insn >> 21) & 0x1) == 0x0) {
        // Load/store register (unscaled immediate) / STUR: size 31..30, opc 23..22, imm9 20..12, Rn 9..5, Rt 4..0
        const uint32_t size = (insn >> 30) & 0x3;
        const uint32_t opc = (insn >> 22) & 0x3;
        const int32_t imm9 = int32_t((insn >> 12) & 0x1FF);
        rn = (insn >> 5) & 0x1F;
        rt = insn & 0x1F;
        bytes = int32_t(1u << size);
        imm = (imm9 & 0x100) ? int64_t(imm9) - 0x200 : int64_t(imm9);  // sign-extend 9 bits
        is_store = (opc == 0x0);
    } else if (((insn >> 27) & 0x7) == 0x5 && ((insn >> 26) & 0x1) == 0x0 && ((insn >> 22) & 0x1) == 0x0) {
        // Load/store pair (signed offset): opc 31..30, imm7 21..15, Rt2 14..10, Rn 9..5, Rt 4..0
        const uint32_t opc = (insn >> 30) & 0x3;
        const int32_t imm7 = int32_t((insn >> 15) & 0x7F);
        rn = (insn >> 5) & 0x1F;
        rt = insn & 0x1F;
        const int32_t scale = (opc == 0x2) ? 8 : (opc == 0x1 ? 4 : 8);  // 32-bit pair: 4, 64-bit: 8
        bytes = scale;
        imm = ((imm7 & 0x40) ? int64_t(imm7) - 0x80 : int64_t(imm7)) * scale;
        is_store = ((opc & 0x1) == 0x0);  // bit0 clear = store (STP)
    } else {
        return;  // not a form we recognise: report nothing rather than something wrong
    }
    if (!is_store) return;
    const uint64_t base = regs ? regs[rn] : 0;
    // Only record it when the register actually explains the faulting address; that rules out a store whose address
    // came from a writeback or an indexed form we did not decode.
    if (regs && base && (base + uint64_t(imm)) != at) {
        // Try without the immediate (register-offset form, or a pre/post-index we do not decode): still useful.
        if (base > at || at - base > 0x10000) return;
        write_watch_note_who(pc, at, base, int32_t(at - base), bytes);
        return;
    }
    write_watch_note_who(pc, at, base, int32_t(imm), bytes);
    (void)rt;
}

void write_watch_decode_store(uint64_t pc, uint64_t at, const uint64_t* regs) {
    if (!who_enabled() || !pc) return;
    const uint32_t* p = reinterpret_cast<const uint32_t*>(pc);
    // Reading the faulting instruction is safe: it is code, mapped readable, and this is the instruction that just ran.
    decode_store(*p, pc, at, regs);
}

void write_watch_note_who(uint64_t pc, uint64_t at, uint64_t base, int32_t disp, int32_t size) {
    if (!who_enabled()) return;
    // Reuse the record for the same (pc, at) pair: a store in a loop would otherwise flood the table.
    for (WhoRec& r : g_who)
        if (r.pc.load(std::memory_order_relaxed) == pc && r.at.load(std::memory_order_relaxed) == at) {
            r.count.fetch_add(1, std::memory_order_relaxed);
            return;
        }
    const uint32_t slot = g_who_next.fetch_add(1, std::memory_order_relaxed) % kWhoRecs;
    WhoRec& r = g_who[slot];
    r.pc.store(pc, std::memory_order_relaxed);
    r.at.store(at, std::memory_order_relaxed);
    r.base.store(base, std::memory_order_relaxed);
    r.disp.store(disp, std::memory_order_relaxed);
    r.size.store(size, std::memory_order_relaxed);
    r.count.store(1, std::memory_order_relaxed);
}

}  // namespace

size_t write_watch_who(WriteWho* out, size_t max) {
    size_t n = 0;
    for (const WhoRec& r : g_who) {
        if (n >= max) break;
        const uint32_t c = r.count.load(std::memory_order_relaxed);
        if (!c) continue;
        out[n++] = {r.pc.load(std::memory_order_relaxed), r.at.load(std::memory_order_relaxed),
                    r.base.load(std::memory_order_relaxed), r.disp.load(std::memory_order_relaxed),
                    r.size.load(std::memory_order_relaxed), c};
    }
    return n;
}

void write_watch_clear_who() {
    for (WhoRec& r : g_who) r.count.store(0, std::memory_order_relaxed);
    g_who_next.store(0, std::memory_order_relaxed);
}

bool write_watch_fault(void* at, uint64_t* pc, uint64_t* regs) {
    uint64_t a = reinterpret_cast<uint64_t>(at);
    bool hit = false;
    uint64_t page = a & ~(page_size() - 1);
    for (Watch& w : g_watches)
        if (w.addr && a >= w.begin && a < w.end) {
            for (uint64_t cur = w.lo; page < cur && !w.lo.compare_exchange_weak(cur, page);) {}
            for (uint64_t cur = w.hi; page + page_size() > cur && !w.hi.compare_exchange_weak(cur, page + page_size());) {}
            w.written = true, hit = true;
        }
    if (!hit)
        for (Retired& r : g_retired)
            if (a >= r.begin && a < r.end) hit = true;
    if (hit) {
        // Before making the page writable: record the store's site. Decoding the instruction here is what turns
        // "something wrote here" into "THIS instruction wrote here, from THIS base register at THIS offset".
        if (pc && *pc) write_watch_decode_store(*pc, a, regs);
        mprotect(reinterpret_cast<void*>(a & ~(page_size() - 1)), page_size(), PROT_READ | PROT_WRITE);
        // NX_WW_WHO: put the page back to read-only at once, so the NEXT store into it faults again.
        //
        // Without this the page stays writable and only the first store after each arming is ever seen (the earlier
        // runs logged count=1 for exactly this reason, 90_负面结论.md A#16). The store that just faulted is retried
        // by the kernel as soon as this handler returns, so the order matters: the page must be writable when the
        // handler returns (or the retry faults forever), and read-only again by the time the next store arrives.
        // Doing both here is safe because the retried store completes before the guest executes another instruction.
        if (const char* e = std::getenv("NX_WW_WHO"); e && e[0] == '1')
            mprotect(reinterpret_cast<void*>(a & ~(page_size() - 1)), page_size(), PROT_READ);
    }
    return hit;
}
#else
bool write_watch_add(uint64_t, uint64_t) { return false; }
void write_watch_remove(uint64_t) {}
void write_watch_will_write(uint64_t, uint64_t) {}
bool write_watch_take(uint64_t, uint64_t* lo, uint64_t* hi) {
    if (lo) *lo = 0, *hi = UINT64_MAX;
    return true;
}
bool write_watch_fault(void*, uint64_t*, uint64_t*) { return false; }
size_t write_watch_who(WriteWho*, size_t) { return 0; }
void write_watch_clear_who() {}
void write_watch_note_who(uint64_t, uint64_t, uint64_t, int32_t, int32_t) {}
#endif
}  // namespace nx::plat
