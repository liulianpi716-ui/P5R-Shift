// C diagnostic probe (GPT third/fourth-round plan + fifth-round v3 revision). Default OFF; modes via NX_CDIAG:
//   0/unset: off (no allocation, no wait, no extra log, no ledger updates)
//   1: path only (window starts at first combine hit): present lines, combine begin/commit/abort, final bindings
//      (set2 E/A/C/8/14 + set0 c14/c13/c15/c1), capped post/copy details, 1x1 texture lifecycle.
//   2: path + snapshots. Old sparse full crops (NX_CDIAG_SNAP_EVERY, full crop of scene/output/E) plus, with
//      NX_CDIAG_BLOCK=1, tiny centered blocks for hits in [NX_CDIAG_BLOCK_FROM, NX_CDIAG_BLOCK_TO] and paired hits
//      outside (n, n+1 every NX_CDIAG_SNAP_EVERY). E is always a 1x1 raw (NX_SNAP_RAW=1).
// NX_CDIAG_RUN=<tag>: log is <data root>/cdiag_<tag>.log; every snapshot file is named <tag>_<kind>_<hit>.*.
// NX_CDIAG_FRAMES=<n>: window length in replay frames after the first combine hit (default 600).
// NX_CDIAG_CROP=x,y,w,h: sparse full-crop fractions (default 0.30,0.30,0.15,0.15).
// NX_CDIAG_BLOCK_CROP=x,y,w,h: tiny block fractions (default 0.485,0.485,0.03,0.03).
// NX_CDIAG_SNAP_FULL=0: disable the old sparse full-crop snapshots (block mode only).
// NX_CDIAG_AB=1 (v4, E batch): B arm. One local image barrier (transfer-write -> transfer-write, this colour
//   mip/layer, TRANSFER_DST_OPTIMAL unchanged) before a clear_texture lands on a 1x1 image that just received an init
//   clear with no write in between. Unset/0 = A arm (identical commands to v3). The condition is evaluated and logged
//   in both arms (`ab inserted=0/1`, ledger kind=ab); A never records a barrier.
//
// v4 (GPT 06 E batch): independent 1x1 lifecycle ledger (`e1` lines: create / alias / init_clear / clear /
//   clear_reject / write / consume / destroy / ab) keyed by VkImage + real generation, not by the 2048-entry version
//   ring (startup writes expired there in D2/D3). Trace: sampled-source slots 8 (was 4), a same-target prev base link
//   is followed only 3 hops per branch (history no longer fills the queue), and when the BFS finds no combine a ring
//   scan reports found=ring ring_combine=<seq> while the verdict stays unknown. combine_commit logs indexed/occl
//   honestly (conditional occlusion draw) with indirect=0 (no indirect draw path exists).
//
// v3 (GPT fifth round): hit is uint32 (no 255 truncation), every begin closes to a commit/abort (unclosed attempts
// abort at present), draws record the source versions they sample, present tracing follows copy sources, partial
// overwrites (prev) and sampled sources, and reports queue/chain/ring truncation explicitly. Role is deprecated in
// favour of the path verdict (direct/visible/overwritten/partial_overwrite/bypassed/unknown); a missing path is
// "unknown", never "overwritten". "full" for draws means "no scissor" only (cover=no_scissor), not proof every
// pixel was written.
//
// Revision (fourth round): every target subresource's last write is kept in a bounded version ledger independent of
// the capped post/copy log lines. A version is added only after the command is actually recorded (draw/copy/clear/
// buffer-copy success). Copies lock the source version that was current when the copy was recorded; every write also
// keeps the previous version link (partial overwrites keep the old version reachable). At present the source version
// is traced through copy sources and previous versions, so a combine output that was overwritten or copied to a
// rotating window target is still recoverable. One inline instance; every hook is a no-op when NX_CDIAG is unset.
#pragma once

#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "platform.h"

namespace nx::nvn::cdiag {

struct B2 {
    uint64_t handle = 0, tex = 0;
    void* img = nullptr;
    void* view = nullptr;
    uint64_t vkimg = 0;
    uint32_t gen = 0;
    int vkfmt = 0, nfmt = 0;
    uint32_t w = 0, h = 0;
    uint64_t rend = 0;
    uint32_t bl = 0, lv = 0, ml = 0, ly = 0, vfmt = 0;
    uint64_t sampler = 0;
    bool has = false, proven = false;
};

enum VerKind : uint8_t { K_NONE = 0, K_DRAW = 1, K_COPY = 2, K_CLEAR = 3, K_FILL = 4, K_BUFCOPY = 5 };

struct Key {
    uint64_t tex = 0, img = 0, vkimg = 0;
    uint32_t level = 0, layer = 0;
};

struct Ver {
    uint32_t seq = 0, prev = 0, src_ver = 0;
    uint8_t kind = K_NONE, full = 0;
    uint32_t hit = 0;  // uint32 since v3: hits over 255 are no longer truncated
    int32_t x = 0, y = 0, w = 0, h = 0;
    uint64_t rf = 0, submit = 0, draw = 0;
    uint64_t tex = 0, img = 0, vkimg = 0;
    uint64_t src_tex = 0, src_img = 0, src_vkimg = 0;
    uint32_t gen = 0, src_gen = 0;
    uint32_t level = 0, layer = 0, src_level = 0, src_layer = 0;
    // v3: versions this draw's sampled set-2 textures had at record time (draw -> sampled source edges).
    // v4 (GPT 06 §1.3): 8 sampled-source slots instead of 4 (the set-2 list can have more than 4 samples).
    uint32_t sample_ver[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    uint64_t sample_tex[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    uint8_t sample_n = 0;
    char fs[24] = {0};
};

struct SrcRef {
    uint64_t tex = 0;
    void* img = nullptr;
    uint64_t vkimg = 0;
    uint32_t level = 0, layer = 0;
};

// v4 (GPT 06 E batch): 1x1 lifecycle ledger, independent of the 2048-entry version ring (startup writes expire there).
// Records creation, init clear (zero), real clear, other writes and the first consumer, keyed by VkImage + real
// creation gen. kE1Ring covers the startup window with room to spare.
enum E1Kind : uint8_t { E1_CREATE = 1, E1_INIT_CLEAR = 2, E1_CLEAR = 3, E1_CLEAR_REJECT = 4, E1_WRITE = 5,
                        E1_CONSUME = 6, E1_DESTROY = 7, E1_ALIAS = 8, E1_AB = 9, E1_POSTREAD = 10 };
constexpr int E1_KINDS = 11;
struct E1 {
    uint32_t seq = 0;
    uint8_t kind = 0, applied = 0;
    uint32_t w = 0, h = 0, level = 0, layer = 0;
    uint64_t rf = 0, submit = 0, cb = 0, tex = 0, img = 0, vkimg = 0, gen = 0;
    float val = 0.0f;
    char note[40] = {0};
};

struct LastEntry {
    Key key;
    uint32_t seq = 0;
    bool used = false;
};

struct ImgGen {
    uint64_t img = 0, vkimg = 0;
    uint32_t gen = 0;
};

struct Cfg {
    static constexpr uint32_t kVerRing = 2048;
    static constexpr uint32_t kLastSlots = 2048;
    static constexpr uint32_t kImgSlots = 256;
    static constexpr int kPostLogCap = 24;
    static constexpr int kCopyLogCap = 12;
    int m = -1;
    std::string run;
    FILE* f = nullptr;
    bool started = false, ended = false;
    uint64_t first_rf = 0, frames = 600, snap_every = 16;
    int hit_total = 0, frame_hits = 0, snaps = 0;
    float crop[4] = {0.30f, 0.30f, 0.15f, 0.15f};
    float block_crop[4] = {0.485f, 0.485f, 0.03f, 0.03f};
    bool block_mode = false, full_snap = true;
    int block_from = 60, block_to = 135, block_snaps = 0, block_cap = 400;
    bool block_present_pending = false;
    int present_snaps = 0, present_snap_cap = 200;
    bool last_block = false;
    int snap_cap = 60;
    int trunc_queue = 0, trunc_chain = 0, trunc_ver = 0, trunc_last = 0, trunc_img = 0;
    std::string buf;
    bool in_combine = false;
    bool attempt_active = false;
    uint64_t att_rf = 0, att_submit = 0, att_draw = 0;
    uint64_t att_tex = 0, att_img = 0, att_vkimg = 0, att_rend = 0, att_pass = 0;
    uint32_t att_gen = 0, att_levels = 0, att_layers = 0, att_w = 0, att_h = 0;
    uint32_t att_vkfmt = 0, att_nfmt = 0;
    uint32_t cur_hit = 0;
    SrcRef draw_src[8];
    int draw_src_n = 0;
    bool snap_hit = false, snap_pending_out = false;
    bool block_hit = false, block_pending_out = false;
    uint64_t block_seq = 0;  // unique snapshot tag: run tag is baked into the file name by the snapshot helpers
    B2 b2[5];
    bool fresh_b2[5] = {false, false, false, false, false};
    uint64_t window_tex = 0;
    int post_this_frame = 0, copy_this_frame = 0;
    char post_seen[16][20] = {};
    int post_n = 0;
    uint64_t scene_img = 0, e_img = 0, tgt_img = 0;
    uint64_t scene_tex = 0, e_tex = 0, tgt_tex = 0;
    uint64_t win_rf = UINT64_MAX, win_draw = 0;
    char win_fs[24] = {0};
    // Version ledger (revision). Kept in-place; no heap allocation.
    Ver vers[kVerRing];
    LastEntry last[kLastSlots];
    ImgGen imgs[kImgSlots];
    uint32_t next_seq = 1, img_next = 0, img_cursor = 0;
    uint32_t trunc_prev = 0;  // v4: a same-target prev link skipped by the hop cap in trace_present_source
    // v4 (GPT 06 E batch): independent 1x1 lifecycle ledger and the opt-in A/B write-dependency switch.
    E1 e1[256];
    int e1_n = 0;
    uint32_t e1_seq = 0;
    uint64_t e1_consumed[8] = {};
    int e1_consumed_n = 0;
    uint64_t e1_postclear[8] = {};
    int e1_postclear_n = 0;  // v4: one post-clear readback per 1x1 vkimg (both arms identical)
    bool ab_on = false;              // NX_CDIAG_AB=1 (B); off = A (original logic, no barrier)
    bool e1_pending = false;         // an init clear armed this vkimg/level/layer for the next clear
    uint64_t e1_pending_vkimg = 0;
    uint32_t e1_pending_level = 0, e1_pending_layer = 0;
    int ab_hits = 0, ab_skipped = 0, ab_cond_seq = 0;
    bool ab_cond_same_cb = false;
    int ab_cond_between = 0;
    bool e1_track = false;           // record 1x1 lifecycle (mode>=1); independent of the window
};

inline Cfg& cfg() {
    static Cfg c;
    if (c.m < 0) {
        const char* e = std::getenv("NX_CDIAG");
        c.m = (e && e[0] >= '1' && e[0] <= '2') ? (e[0] - '0') : 0;
        const char* r = std::getenv("NX_CDIAG_RUN");
        c.run = (r && r[0]) ? r : "run";
        if (const char* fr = std::getenv("NX_CDIAG_FRAMES"); fr && fr[0]) c.frames = std::strtoull(fr, nullptr, 10);
        if (const char* sn = std::getenv("NX_CDIAG_SNAP_EVERY"); sn && sn[0])
            c.snap_every = std::max<uint64_t>(1, std::strtoull(sn, nullptr, 10));
        if (const char* cr = std::getenv("NX_CDIAG_CROP"); cr && cr[0])
            std::sscanf(cr, "%f,%f,%f,%f", &c.crop[0], &c.crop[1], &c.crop[2], &c.crop[3]);
        if (const char* bc = std::getenv("NX_CDIAG_BLOCK_CROP"); bc && bc[0])
            std::sscanf(bc, "%f,%f,%f,%f", &c.block_crop[0], &c.block_crop[1], &c.block_crop[2], &c.block_crop[3]);
        if (const char* bm = std::getenv("NX_CDIAG_BLOCK"); bm && bm[0] == '1') c.block_mode = true;
        if (const char* bf = std::getenv("NX_CDIAG_BLOCK_FROM"); bf && bf[0]) c.block_from = std::atoi(bf);
        if (const char* bt = std::getenv("NX_CDIAG_BLOCK_TO"); bt && bt[0]) c.block_to = std::atoi(bt);
        if (const char* fs = std::getenv("NX_CDIAG_SNAP_FULL"); fs && fs[0] == '0') c.full_snap = false;
        if (const char* ab = std::getenv("NX_CDIAG_AB"); ab && ab[0] == '1') c.ab_on = true;
        c.e1_track = c.m >= 1;
        if (c.m) {
            std::string p = plat::data_root() + "/cdiag_" + c.run + ".log";
            c.f = plat::fopen_utf8(p, "wb");
        }
    }
    return c;
}
inline int mode() { return cfg().m; }
inline bool on() { return mode() > 0; }
inline bool verbose() { return mode() >= 2; }
inline bool active_now() { Cfg& c = cfg(); return c.started && !c.ended; }
inline bool combine_active() { return cfg().in_combine; }
inline bool attempt_active() { return cfg().attempt_active; }
inline bool attempt_matches(uint64_t rf, uint64_t submit, uint64_t draw) {
    Cfg& c = cfg();
    return c.attempt_active && c.att_rf == rf && c.att_submit == submit && c.att_draw == draw;
}

inline void flush() {
    Cfg& c = cfg();
    if (c.f && !c.buf.empty()) {
        std::fwrite(c.buf.data(), 1, c.buf.size(), c.f);
        std::fflush(c.f);
        c.buf.clear();
    }
}
inline void line(const char* fmt, ...) {
    if (!on()) return;
    Cfg& c = cfg();
    char b[3000];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n > 0) {
        if (size_t(n) >= sizeof b) n = int(sizeof b) - 1;
        c.buf.append(b, size_t(n));
        c.buf.push_back('\n');
        if (c.buf.size() > 262144) flush();
    }
}

inline bool window_ok(uint64_t rf) {
    Cfg& c = cfg();
    if (!c.started || c.ended) return false;
    if (rf - c.first_rf >= c.frames) {
        c.ended = true;
        line("window end rf=%llu first=%llu frames=%llu hits=%d", (unsigned long long)rf,
             (unsigned long long)c.first_rf, (unsigned long long)c.frames, c.hit_total);
        return false;
    }
    return true;
}
// Side-effect-free window test (for per-draw relations such as post draws / window-target writers).
inline bool in_window(uint64_t rf) { Cfg& c = cfg(); return c.started && !c.ended && rf - c.first_rf < c.frames; }

// ---- version ledger --------------------------------------------------------------------------------------------

inline uint64_t key_hash(const Key& k) {
    uint64_t h = k.tex * 0x9E3779B97F4A7C15ull;
    h ^= (k.img + 0x9E3779B97F4A7C15ull) + (h << 6) + (h >> 2);
    h ^= (k.vkimg + 0x517CC1B727220A95ull) + (h << 6) + (h >> 2);
    h ^= (uint64_t(k.level) << 32) | k.layer;
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdull;
    h ^= h >> 33;
    return h;
}
inline bool key_eq(const Key& a, const Key& b) {
    return a.tex == b.tex && a.img == b.img && a.vkimg == b.vkimg && a.level == b.level && a.layer == b.layer;
}
inline uint32_t image_gen(void* img, uint64_t vkimg) {
    Cfg& c = cfg();
    if (!on()) return 0;
    const uint64_t u = uint64_t(reinterpret_cast<uintptr_t>(img));
    if (!u) return 0;
    for (uint32_t k = 0; k < Cfg::kImgSlots; k++)
        if (c.imgs[k].img == u && c.imgs[k].vkimg == vkimg) return c.imgs[k].gen;
    const uint32_t gen = ++c.img_next;
    if (uint32_t(c.img_cursor) >= Cfg::kImgSlots) c.trunc_img++;
    ImgGen& g = c.imgs[c.img_cursor++ % Cfg::kImgSlots];
    g.img = u, g.vkimg = vkimg, g.gen = gen;
    return gen;
}
inline uint32_t last_get(const Key& k) {
    Cfg& c = cfg();
    if (!on()) return 0;
    uint32_t h = uint32_t(key_hash(k)) & (Cfg::kLastSlots - 1);
    for (uint32_t probe = 0; probe < Cfg::kLastSlots; probe++) {
        LastEntry& e = c.last[(h + probe) & (Cfg::kLastSlots - 1)];
        if (!e.used) return 0;
        if (key_eq(e.key, k)) return e.seq;
    }
    return 0;
}
inline void last_put(const Key& k, uint32_t seq) {
    Cfg& c = cfg();
    if (!on()) return;
    uint32_t h = uint32_t(key_hash(k)) & (Cfg::kLastSlots - 1);
    for (uint32_t probe = 0; probe < Cfg::kLastSlots; probe++) {
        LastEntry& e = c.last[(h + probe) & (Cfg::kLastSlots - 1)];
        if (!e.used || key_eq(e.key, k)) {
            e.used = true, e.key = k, e.seq = seq;
            return;
        }
    }
    // Table full (cannot normally happen): overwrite the home slot.
    LastEntry& e = c.last[h];
    e.used = true, e.key = k, e.seq = seq;
    c.trunc_last++;
}
inline Ver* ver_get(uint32_t seq) {
    Cfg& c = cfg();
    if (!seq || seq >= c.next_seq || seq + Cfg::kVerRing <= c.next_seq) return nullptr;
    Ver& v = c.vers[seq % Cfg::kVerRing];
    return v.seq == seq ? &v : nullptr;
}
inline const char* kind_name(uint8_t k) {
    switch (k) {
        case K_DRAW: return "draw";
        case K_COPY: return "copy";
        case K_CLEAR: return "clear";
        case K_FILL: return "fill";
        case K_BUFCOPY: return "bufcopy";
        default: return "none";
    }
}
// Add a recorded write version. Returns its sequence (0 when not tracked). The previous version of the target is
// always linked; for copies src_seq/src_* lock the source version that was current when the copy was recorded.
inline uint32_t add_version(uint8_t kind, uint64_t rf, uint64_t submit, uint64_t draw, uint32_t hit, const char* fs,
                            uint64_t tex, void* img, uint64_t vkimg, uint32_t gen, uint32_t level, uint32_t layer,
                            uint8_t full, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t src_seq,
                            uint64_t src_tex, void* src_img, uint64_t src_vkimg, uint32_t src_gen,
                            uint32_t src_level, uint32_t src_layer) {
    Cfg& c = cfg();
    if (!on() || c.ended) return 0;
    Key dk{tex, uint64_t(reinterpret_cast<uintptr_t>(img)), vkimg, level, layer};
    const uint32_t prev = last_get(dk);
    if (c.next_seq == 0) c.next_seq = 1;
    const uint32_t seq = c.next_seq++;
    if (seq + Cfg::kVerRing <= c.next_seq) c.trunc_ver++;
    Ver& v = c.vers[seq % Cfg::kVerRing];
    v = Ver{};
    v.seq = seq, v.kind = kind, v.full = full, v.hit = hit;  // v3: uint32, no 255 truncation    v.x = x, v.y = y, v.w = w, v.h = h;
    v.rf = rf, v.submit = submit, v.draw = draw;
    v.tex = tex, v.img = dk.img, v.vkimg = vkimg, v.gen = gen, v.level = level, v.layer = layer;
    v.prev = prev, v.src_ver = src_seq;
    v.src_tex = src_tex, v.src_img = uint64_t(reinterpret_cast<uintptr_t>(src_img)), v.src_vkimg = src_vkimg;
    v.src_gen = src_gen, v.src_level = src_level, v.src_layer = src_layer;
    std::snprintf(v.fs, sizeof v.fs, "%s", fs ? fs : "-");
    last_put(dk, seq);
    return seq;
}

// ---- draw -> sampled source edges (v3) --------------------------------------------------------------------
// Declared before bind_set2 (which fills them); used by record_draw/combine_commit to lock source versions.
inline void clear_draw_sources() { cfg().draw_src_n = 0; }
inline void add_draw_source(uint64_t tex, void* img, uint64_t vkimg, uint32_t level, uint32_t layer) {
    Cfg& c = cfg();
    if (c.draw_src_n >= 8) return;
    SrcRef& s = c.draw_src[c.draw_src_n++];
    s.tex = tex, s.img = img, s.vkimg = vkimg, s.level = level, s.layer = layer;
}

// ---- combine lifecycle ----------------------------------------------------------------------------------------

inline int combine_begin(uint64_t rf, uint64_t submit, uint64_t draw, uint64_t tgt_tex, void* tgt_img,
                         uint64_t tgt_vkimg, uint32_t levels, uint32_t layers, uint32_t w, uint32_t h, uint32_t vkfmt,
                         uint32_t nfmt, uint64_t rend, uint64_t pass_serial) {
    Cfg& c = cfg();
    if (!on()) return 0;
    if (!c.started && !c.ended) {
        c.started = true;
        c.first_rf = rf;
        line("window start rf=%llu frames=%llu snap_every=%llu ver=v4 block=%d ab=%d",
             (unsigned long long)rf, (unsigned long long)c.frames, (unsigned long long)c.snap_every, int(c.block_mode),
             int(c.ab_on));
    }
    if (!window_ok(rf)) return 0;
    // v3: a new combine while the previous attempt is still open means the previous one never closed.
    if (c.attempt_active) {
        line("combine_abort rf=%llu submit=%llu draw=%llu hit=%u reason=unclosed", (unsigned long long)c.att_rf,
             (unsigned long long)c.att_submit, (unsigned long long)c.att_draw, c.cur_hit);
        c.attempt_active = false;
        c.snap_hit = false;
        c.snap_pending_out = false;
        c.block_hit = false;
        c.block_pending_out = false;
    }
    c.hit_total++;
    c.frame_hits++;
    c.cur_hit = uint32_t(c.hit_total);
    c.scene_img = c.e_img = c.tgt_img = 0;
    c.scene_tex = c.e_tex = c.tgt_tex = 0;
    for (int k = 0; k < 5; k++) c.b2[k] = B2{}, c.fresh_b2[k] = false;
    c.attempt_active = true;
    c.att_rf = rf, c.att_submit = submit, c.att_draw = draw;
    c.att_tex = tgt_tex, c.att_img = uint64_t(reinterpret_cast<uintptr_t>(tgt_img)), c.att_vkimg = tgt_vkimg;
    c.att_gen = image_gen(tgt_img, tgt_vkimg);
    c.att_levels = levels, c.att_layers = layers, c.att_w = w, c.att_h = h, c.att_vkfmt = vkfmt, c.att_nfmt = nfmt;
    c.att_rend = rend, c.att_pass = pass_serial;
    c.tgt_img = c.att_img, c.tgt_tex = tgt_tex;
    // v3 snapshots: sparse old full crops (unless disabled) + tiny per-hit blocks in the guard window and paired hits.
    c.snap_hit = verbose() && c.full_snap && (c.hit_total <= 2 || c.hit_total % c.snap_every == 0) && c.snaps < c.snap_cap;
    if (c.snap_hit) c.snaps++;
    c.block_hit = verbose() && c.block_mode && c.block_snaps < c.block_cap &&
                  ((c.hit_total >= c.block_from && c.hit_total <= c.block_to) ||
                   (c.hit_total < c.block_from && (c.hit_total % c.snap_every == 0 || c.hit_total % c.snap_every == 1)));
    if (c.block_hit) c.block_snaps++;
    c.block_present_pending = c.block_hit;
    c.last_block = c.block_hit;
    line("combine rf=%llu submit=%llu draw=%llu hit=%u framefit=%d tgt=%llx img=%p vkimg=%llx gen=%u %ux%u vkfmt=%x nfmt=%x rend=%llu pass=%llu snap=%d block=%d",
         (unsigned long long)rf, (unsigned long long)submit, (unsigned long long)draw, c.cur_hit, c.frame_hits,
         (unsigned long long)tgt_tex, tgt_img, (unsigned long long)tgt_vkimg, c.att_gen, w, h, vkfmt, nfmt,
         (unsigned long long)rend, (unsigned long long)pass_serial, int(c.snap_hit), int(c.block_hit));
    c.in_combine = true;
    return c.hit_total;
}
// End of binding capture (build_sets is done); the draw itself may still abort.
inline void combine_end() { cfg().in_combine = false; }

inline void combine_abort(const char* reason) {
    Cfg& c = cfg();
    if (!c.attempt_active) return;
    line("combine_abort rf=%llu submit=%llu draw=%llu hit=%u reason=%s", (unsigned long long)c.att_rf,
         (unsigned long long)c.att_submit, (unsigned long long)c.att_draw, c.cur_hit, reason ? reason : "unknown");
    c.attempt_active = false;
    c.in_combine = false;
    c.snap_hit = false;
    c.snap_pending_out = false;
    c.block_hit = false;
    c.block_pending_out = false;
    c.draw_src_n = 0;
}

// Called only after the combine draw command was actually recorded. v4: parameters are `indexed` (an indexed draw)
// and `conditional` (an occlusion-counted conditional draw); the old names mislabelled indexed as indirect and
// hard-coded occl to 0. Both are evidence only; the write is still recorded.
inline void combine_commit(uint64_t rf, uint64_t submit, uint64_t draw, int indexed = 0, int conditional = 0) {
    Cfg& c = cfg();
    if (!c.attempt_active) return;
    if (!(c.att_rf == rf && c.att_submit == submit && c.att_draw == draw)) return;
    const uint32_t ver = add_version(K_DRAW, rf, submit, draw, c.cur_hit, "74e2802b9f66764b", c.att_tex,
                                     reinterpret_cast<void*>(uintptr_t(c.att_img)), c.att_vkimg, c.att_gen, 0, 0, 1, 0,
                                     0, int32_t(c.att_w), int32_t(c.att_h), 0, 0, nullptr, 0, 0, 0, 0);
    if (Ver* v = ver_get(ver)) {
        for (int k = 0; k < 8 && k < c.draw_src_n; k++) {
            const SrcRef& s = c.draw_src[k];
            Key sk{s.tex, uint64_t(reinterpret_cast<uintptr_t>(s.img)), s.vkimg, s.level, s.layer};
            v->sample_ver[k] = last_get(sk);
            v->sample_tex[k] = s.tex;
        }
        v->sample_n = uint8_t(std::min(8, c.draw_src_n));
    }
    line("combine_commit rf=%llu submit=%llu draw=%llu hit=%u tgt=%llx vkimg=%llx ver=%u indexed=%d occl=%d indirect=0",
         (unsigned long long)rf, (unsigned long long)submit, (unsigned long long)draw, c.cur_hit,
         (unsigned long long)c.att_tex, (unsigned long long)c.att_vkimg, ver, indexed, conditional);
    c.attempt_active = false;
    c.in_combine = false;
}
inline void combine_reset() { cfg().draw_src_n = 0; }

// v3: the set-2 textures a draw samples are captured (add_draw_source, bind_set2) so record_draw can link them.
inline void record_draw(uint64_t rf, uint64_t submit, uint64_t draw, const char* fs, const char* vs, uint64_t tex,
                        void* img, uint64_t vkimg, uint32_t w, uint32_t h, uint32_t levels, uint32_t layers, int vkfmt,
                        uint8_t full, int32_t x, int32_t y, int32_t cw, int32_t ch) {
    (void)vs;
    (void)w;
    (void)h;
    (void)levels;
    (void)layers;
    (void)vkfmt;
    Cfg& c = cfg();
    if (!on() || c.ended) return;
    const uint32_t gen = image_gen(img, vkimg);
    const uint32_t seq = add_version(K_DRAW, rf, submit, draw, 0, fs, tex, img, vkimg, gen, 0, 0, full, x, y, cw, ch, 0,
                                     0, nullptr, 0, 0, 0, 0);
    if (Ver* v = ver_get(seq)) {
        for (int k = 0; k < 8 && k < c.draw_src_n; k++) {
            const SrcRef& s = c.draw_src[k];
            Key sk{s.tex, uint64_t(reinterpret_cast<uintptr_t>(s.img)), s.vkimg, s.level, s.layer};
            v->sample_ver[k] = last_get(sk);
            v->sample_tex[k] = s.tex;
        }
        v->sample_n = uint8_t(std::min(8, c.draw_src_n));
    }
}

inline void record_copy(uint64_t rf, uint64_t submit, uint64_t draw, uint64_t src_tex, void* src_img,
                        uint64_t src_vkimg, uint32_t src_level, uint32_t src_layer, int32_t sx, int32_t sy, int32_t sw,
                        int32_t sh, uint64_t dst_tex, void* dst_img, uint64_t dst_vkimg, uint32_t dst_level,
                        uint32_t dst_layer, int32_t dx, int32_t dy, int32_t dw, int32_t dh, uint8_t full) {
    Cfg& c = cfg();
    if (!on() || c.ended) return;
    Key sk{src_tex, uint64_t(reinterpret_cast<uintptr_t>(src_img)), src_vkimg, src_level, src_layer};
    const uint32_t src_seq = last_get(sk);
    const uint32_t src_gen = image_gen(src_img, src_vkimg);
    const uint32_t dst_gen = image_gen(dst_img, dst_vkimg);
    const uint32_t seq = add_version(K_COPY, rf, submit, draw, 0, "-", dst_tex, dst_img, dst_vkimg, dst_gen, dst_level,
                                     dst_layer, full, dx, dy, dw, dh, src_seq, src_tex, src_img, src_vkimg, src_gen,
                                     src_level, src_layer);
    if (c.copy_this_frame < Cfg::kCopyLogCap) {
        c.copy_this_frame++;
        line("copy rf=%llu submit=%llu draw=%llu src=%llx vkimg=%llx l%u/%u %d,%d %dx%d -> dst=%llx vkimg=%llx l%u/%u %d,%d %dx%d src_ver=%u src_gen=%u dst_ver=%u %s",
             (unsigned long long)rf, (unsigned long long)submit, (unsigned long long)draw, (unsigned long long)src_tex,
             (unsigned long long)src_vkimg, src_level, src_layer, sx, sy, sw, sh, (unsigned long long)dst_tex,
             (unsigned long long)dst_vkimg, dst_level, dst_layer, dx, dy, dw, dh, src_seq, src_gen, seq,
             full ? "full" : "partial");
    }
}

inline void record_clear(uint64_t rf, uint64_t submit, uint64_t draw, const char* why, uint64_t tex, void* img,
                         uint64_t vkimg, uint32_t level, uint32_t layer, int32_t x, int32_t y, int32_t w, int32_t h,
                         uint8_t full) {
    Cfg& c = cfg();
    if (!on() || c.ended) return;
    const uint32_t gen = image_gen(img, vkimg);
    add_version(K_CLEAR, rf, submit, draw, 0, why ? why : "-", tex, img, vkimg, gen, level, layer, full, x, y, w, h, 0,
                0, nullptr, 0, 0, 0, 0);
}
inline void record_fill(uint64_t rf, uint64_t submit, uint64_t draw, uint64_t tex, void* img, uint64_t vkimg,
                        uint32_t level, uint32_t layer, int32_t w, int32_t h) {
    Cfg& c = cfg();
    if (!on() || c.ended) return;
    const uint32_t gen = image_gen(img, vkimg);
    add_version(K_FILL, rf, submit, draw, 0, "init_clear", tex, img, vkimg, gen, level, layer, 1, 0, 0, w, h, 0, 0,
                nullptr, 0, 0, 0, 0);
}
inline void record_buf_copy(uint64_t rf, uint64_t submit, uint64_t draw, uint64_t buf_addr, uint64_t tex, void* img,
                            uint64_t vkimg, uint32_t level, uint32_t layer, int32_t x, int32_t y, int32_t w, int32_t h,
                            uint8_t full) {
    Cfg& c = cfg();
    if (!on() || c.ended) return;
    const uint32_t gen = image_gen(img, vkimg);
    char label[32];
    std::snprintf(label, sizeof label, "buf=%llx", (unsigned long long)buf_addr);
    add_version(K_BUFCOPY, rf, submit, draw, 0, label, tex, img, vkimg, gen, level, layer, full, x, y, w, h, 0, 0,
                nullptr, 0, 0, 0, 0);
}

// ---- binding capture ------------------------------------------------------------------------------------------

inline void e1_consume_once(uint64_t vkimg, uint32_t gen, uint64_t rf, uint64_t submit, uint64_t tex, void* img,
                            uint32_t level, uint32_t layer, const char* note);

inline void bind_set2(uint32_t bind, uint64_t handle, uint64_t tex, void* img, void* view, uint64_t vkimg,
                      uint32_t gen, int vkfmt, int nfmt, uint32_t w, uint32_t h, uint64_t rend, uint32_t bl,
                      uint32_t lv, uint32_t ml, uint32_t ly, uint32_t vfmt, uint64_t sampler, const char* proof,
                      uint32_t set_gen) {
    Cfg& c = cfg();
    if (!combine_active()) return;
    if (bind < 128 || bind > 132) return;
    const bool proven = proof && (std::strcmp(proof, "built_view") == 0 || std::strcmp(proof, "cached_view") == 0);
    const bool valid = img != nullptr && view != nullptr && proven;
    line("bind hit=%u set=2 bind=%u handle=%llx tex=%llx img=%p vkimg=%llx gen=%u view=%p vkfmt=%d nfmt=%x %ux%u rend=%llu level=%u+%u layer=%u+%u vfmt=%x sampler=%llx set_gen=%u proof=%s",
         c.cur_hit, bind, (unsigned long long)handle, (unsigned long long)tex, img, (unsigned long long)vkimg, gen, view,
         vkfmt, nfmt, w, h, (unsigned long long)rend, bl, lv, ml, ly, vfmt, (unsigned long long)sampler, set_gen,
         proof ? proof : "none");
    if (bind == 128) {
        Key ek{tex, uint64_t(reinterpret_cast<uintptr_t>(img)), vkimg, bl, ml};
        const uint32_t ev = last_get(ek);
        if (ev) {
            const Ver* v = ver_get(ev);
            line("bind hit=%u e_last ver=%u kind=%s rf=%llu draw=%llu full=%u", c.cur_hit, ev,
                 v ? kind_name(v->kind) : "expired", v ? (unsigned long long)v->rf : 0ull,
                 v ? (unsigned long long)v->draw : 0ull, v ? unsigned(v->full) : 0u);
        } else {
            line("bind hit=%u e_last ver=none", c.cur_hit);
        }
    }
    B2& b = c.b2[bind - 128];
    b = B2{};
    b.handle = handle, b.tex = tex, b.img = img, b.view = view, b.vkimg = vkimg, b.gen = gen, b.vkfmt = vkfmt,
    b.nfmt = nfmt, b.w = w, b.h = h, b.rend = rend, b.bl = bl, b.lv = lv, b.ml = ml, b.ly = ly, b.vfmt = vfmt,
    b.sampler = sampler, b.has = valid, b.proven = proven;
    c.fresh_b2[bind - 128] = valid;
    if (bind == 128 && valid) {
        c.e_img = uint64_t(reinterpret_cast<uintptr_t>(img)), c.e_tex = tex;
        if (w == 1 && h == 1)
            e1_consume_once(vkimg, gen, c.att_rf, c.att_submit, tex, img, 0, 0, "set2 bind128 combine");
    }
    if (bind == 131 && valid) c.scene_img = uint64_t(reinterpret_cast<uintptr_t>(img)), c.scene_tex = tex;
}
inline void bind_set2_reuse(uint32_t set_gen) {
    Cfg& c = cfg();
    if (!combine_active()) return;
    for (uint32_t k = 0; k < 5; k++) {
        const B2& b = c.b2[k];
        if (!b.has) continue;
        // The old cached set is still bound, but this hit did not build a fresh view; mark it unproven for sampling.
        c.fresh_b2[k] = false;
        c.b2[k].proven = false;
        line("bind hit=%u set=2 bind=%u handle=%llx tex=%llx img=%p vkimg=%llx gen=%u view=%p vkfmt=%d nfmt=%x %ux%u rend=%llu level=%u+%u layer=%u+%u vfmt=%x sampler=%llx set_gen=%u proof=cached_set",
             c.cur_hit, 128 + k, (unsigned long long)b.handle, (unsigned long long)b.tex, b.img,
             (unsigned long long)b.vkimg, b.gen, b.view, b.vkfmt, b.nfmt, b.w, b.h, (unsigned long long)b.rend, b.bl,
             b.lv, b.ml, b.ly, b.vfmt, (unsigned long long)b.sampler, set_gen);
    }
}
inline bool bindings_proven() {
    Cfg& c = cfg();
    return c.b2[0].has && c.b2[0].proven && c.b2[3].has && c.b2[3].proven;
}
// set 0: 33=c14 (nvn slot 11), 32=c13 (slot 10), 34=c15 (slot 12), 20=c1 ConstantData.
inline void bind_set0(uint32_t bind, const char* how, uint64_t gaddr, uint64_t gsize, uint64_t vkbuf,
                      uint64_t desc_off, uint64_t dyn_off, uint64_t eff_off, uint64_t range, const char* byte_src,
                      const uint8_t* bytes, uint64_t bsize, int valid, int cache_hit, uint32_t type) {
    Cfg& c = cfg();
    if (!combine_active()) return;
    if (bind != 33 && bind != 32 && bind != 34 && bind != 20) return;
    char vals[260];
    int o = 0;
    uint64_t nread = 0;
    if (valid && bytes && bsize) {
        const uint64_t nf = std::min<uint64_t>(bsize, 48);
        nread = nf;
        float f[12] = {};
        std::memcpy(f, bytes, size_t(nf));
        for (int k = 0; k < 12; k++)
            o += std::snprintf(vals + o, sizeof vals - size_t(o), "%s%g", k ? "," : "", f[k]);
    } else {
        o = std::snprintf(vals, sizeof vals, "unread");
    }
    line("bind hit=%u set=0 bind=%u how=%s type=%u guest=%llx gsize=%llu vk=%llx desc_off=%llu dyn_off=%llu eff_off=%llu range=%llu src=%s cache=%d nread=%llu f=%s",
         c.cur_hit, bind, how, type, (unsigned long long)gaddr, (unsigned long long)gsize, (unsigned long long)vkbuf,
         (unsigned long long)desc_off, (unsigned long long)dyn_off, (unsigned long long)eff_off,
         (unsigned long long)range, byte_src ? byte_src : "none", cache_hit, (unsigned long long)nread, vals);
}

// ---- capped path detail lines (the ledger above does not depend on these caps) -------------------------------

inline void note_window_draw(uint64_t rf, uint64_t draw, const char* fs) {
    Cfg& c = cfg();
    if (!on() || !fs) return;
    c.win_rf = rf, c.win_draw = draw;
    std::snprintf(c.win_fs, sizeof c.win_fs, "%s", fs);
}
inline void note_post(uint64_t rf, uint64_t draw, const char* fs, uint64_t tgt, uint32_t w, uint32_t h, uint32_t fmt) {
    Cfg& c = cfg();
    if (!on() || !in_window(rf) || !fs) return;
    for (int k = 0; k < c.post_n; k++)
        if (std::strcmp(c.post_seen[k], fs) == 0) return;
    if (c.post_n >= 16) return;
    std::snprintf(c.post_seen[c.post_n++], sizeof c.post_seen[0], "%.19s", fs);
    line("post rf=%llu draw=%llu fs=%s tgt=%llx %ux%u vkfmt=%x", (unsigned long long)rf, (unsigned long long)draw, fs,
         (unsigned long long)tgt, w, h, fmt);
}

// ---- present trace --------------------------------------------------------------------------------------------

inline void trace_present_source(uint64_t last_seq, const char* crop_desc) {
    Cfg& c = cfg();
    uint32_t combine_seq = 0, combine_hit = 0;
    const Ver* last = ver_get(last_seq);
    // Bounded search over previous versions, copy sources and (v3) the source versions each draw sampled. A source
    // that was later overwritten keeps its old version in the graph (copies lock src; draws lock sample_ver).
    // v4 (GPT 06 §1.3): do NOT stuff all history into one 32-slot queue. Two independent passes:
    //   (a) a bounded BFS that follows copy sources and sampled sources first, and follows a same-target prev link
    //       only up to kMaxPrev hops (the history chain that filled the D2 queue);
    //   (b) a ring scan for the most recent combine version (hit != 0) at or before last_seq, used only when (a)
    //       did not reach a combine. `found` records which pass found it: combine | ring | none | nolast.
    uint32_t q[64];
    int qn = 0, qh = 0;
    bool q_full = false;
    if (last_seq) q[qn++] = last_seq;
    uint32_t first_after_combine = 0, first_partial_after = 0, first_sample_draw = 0;
    uint64_t sample_tex = 0;
    constexpr int kMaxPrev = 3;
    uint8_t prev_hops[64] = {};
    // Visit order: copy/sample sources first (the path that actually produced the pixels), previous versions last
    // (history of the same target).
    while (qh < qn) {
        const uint32_t cur = q[qh];
        const int cidx = qh++;
        const Ver* v = ver_get(cur);
        if (!v) continue;
        if (v->hit && combine_seq == 0) combine_seq = cur, combine_hit = v->hit;
        uint32_t nexts[10];
        int nn = 0;
        if (v->src_ver) nexts[nn++] = v->src_ver;
        for (int k = 0; k < 8 && k < v->sample_n; k++)
            if (v->sample_ver[k]) nexts[nn++] = v->sample_ver[k];
        const bool follow_prev = prev_hops[cidx] < kMaxPrev;
        if (v->prev && follow_prev) nexts[nn++] = v->prev;
        else if (v->prev) cfg().trunc_prev++;
        for (int k = 0; k < nn; k++) {
            bool seen = false;
            for (int i = 0; i < qn; i++) if (q[i] == nexts[k]) { seen = true; break; }
            if (seen) continue;
            if (qn >= 64) { q_full = true; break; }
            if (k == nn - 1 && v->prev && follow_prev && nexts[k] == v->prev) prev_hops[qn] = uint8_t(prev_hops[cidx] + 1);
            else prev_hops[qn] = prev_hops[cidx];
            q[qn++] = nexts[k];
        }
    }
    // (b) ring scan fallback: only when the BFS did not reach a combine, find the latest un-expired combine version.
    const char* found = combine_seq ? "combine" : (last ? "none" : "nolast");
    uint32_t ring_combine = 0;  // v4: a combine found only by the ring fallback (weaker evidence, kept out of the verdict)
    if (!combine_seq && last_seq) {
        // Search backwards over the still-resident ring for the latest combine version at or before last_seq.
        const uint32_t oldest = last_seq > Cfg::kVerRing ? last_seq - Cfg::kVerRing + 1 : 1;
        for (uint32_t s = last_seq; s >= oldest; s--) {
            const Ver* v = ver_get(s);
            if (v && v->hit) { ring_combine = s; found = "ring"; break; }
            if (s == 1) break;
        }
    }
    const Ver* cv = ver_get(combine_seq);
    // Ring scan for the first draw after the combine that sampled it (draws that are not in the BFS path).
    Cfg& cc2 = cfg();
    if (combine_seq) {
        for (uint32_t s = combine_seq + 1; s < cc2.next_seq && s < combine_seq + Cfg::kVerRing; s++) {
            const Ver* v = ver_get(s);
            if (!v || v->kind != K_DRAW || !v->sample_n || !cv) continue;
            for (int k = 0; k < 8 && k < v->sample_n; k++)
                if (v->sample_ver[k] == combine_seq && v->tex != cv->tex)
                    if (!first_sample_draw || v->seq < first_sample_draw) first_sample_draw = v->seq, sample_tex = v->tex;
        }
    }
    // Writes to the combine target after the combine (full/partial), and writes to the present target after combine
    // that are NOT the direct combine->present copy (those are the path itself, not an overwrite).
    uint32_t first_present_full = 0, first_present_partial = 0;
    for (int i = 0; i < qn; i++) {
        const Ver* v = ver_get(q[i]);
        if (!v || v->seq <= combine_seq) continue;
        if (v->kind == K_DRAW && v->sample_n && combine_seq && cv) {
            for (int k = 0; k < 8 && k < v->sample_n; k++)
                if (v->sample_ver[k] == combine_seq && v->tex != cv->tex) {
                    if (!first_sample_draw || v->seq < first_sample_draw) first_sample_draw = v->seq, sample_tex = v->tex;
                }
        }
        if (cv && v->tex == cv->tex && v->vkimg == cv->vkimg && v->level == cv->level && v->layer == cv->layer) {
            if (v->full && (!first_after_combine || v->seq < first_after_combine)) first_after_combine = v->seq;
            if (!v->full && (!first_partial_after || v->seq < first_partial_after)) first_partial_after = v->seq;
        }
        if (last && v->tex == last->tex && v->vkimg == last->vkimg && v->level == last->level &&
            v->layer == last->layer && v->seq != last_seq) {
            if (v->kind == K_COPY && v->src_ver == combine_seq) continue;  // the combine->present copy itself
            if (v->full && (!first_present_full || v->seq < first_present_full)) first_present_full = v->seq;
            if (!v->full && (!first_present_partial || v->seq < first_present_partial)) first_present_partial = v->seq;
        }
    }
    const char* verdict = "unknown";
    int sample_covered = 0;
    if (combine_seq) {
        if (last_seq == combine_seq) {
            verdict = "direct";
        } else if (last && last->kind == K_COPY && last->src_ver == combine_seq) {
            verdict = "via_copy";
            sample_covered = last->full ? 0 : 2;
        } else if (last && last->sample_n) {
            for (int k = 0; k < 8 && k < last->sample_n; k++)
                if (last->sample_ver[k] == combine_seq) verdict = "via_sample";
        }
        if (std::strcmp(verdict, "unknown") == 0) {
            if (first_after_combine) {
                verdict = "overwritten";
                const Ver* w = ver_get(first_after_combine);
                sample_covered = w && w->full ? 1 : 2;
            } else if (last && last->kind == K_COPY && last->prev) {
                // v3: the present target's last write is a partial copy over a version whose chain reaches the
                // combine copy (a full combine->present copy below it). It is partially overwritten, not via_copy.
                const Ver* pv = ver_get(last->prev);
                bool under_combine = false;
                for (int depth = 0; pv && depth < 4; depth++) {
                    if (pv->kind == K_COPY && pv->src_ver == combine_seq) { under_combine = true; break; }
                    pv = pv->prev ? ver_get(pv->prev) : nullptr;
                }
                if (under_combine) verdict = "partial_overwrite", sample_covered = 2;
            }
            if (std::strcmp(verdict, "unknown") == 0) {
                if (first_present_partial) {
                    verdict = "partial_overwrite";
                    sample_covered = 2;
                } else if (first_sample_draw) {
                    verdict = "consumed";
                    sample_covered = 0;
                } else if (first_partial_after) {
                    verdict = "partial_overwrite";
                    sample_covered = 2;
                }
            }
        }
    }
    const char* role = verdict;  // v3: kept for old readers; one of direct/via_copy/via_sample/consumed/overwritten/
                                 // partial_overwrite/unknown. A missing path is "unknown", never "overwritten".
    char chain[700];
    int o = 0;
    chain[0] = 0;
    int shown = 0;
    bool chain_full = false;
    for (int i = 0; i < qn && o < (int)sizeof chain - 120; i++) {
        const Ver* v = ver_get(q[i]);
        if (!v) continue;
        if (shown >= 8) { chain_full = true; break; }
        o += std::snprintf(chain + o, sizeof chain - size_t(o), "%s%u:%s:rf%llu:dr%llu:fs%s:hit%u:f%u:p%u>s%u",
                           i ? " | " : "", v->seq, kind_name(v->kind), (unsigned long long)v->rf,
                           (unsigned long long)v->draw, v->fs, v->hit, unsigned(v->full), v->prev, v->src_ver);
        shown++;
    }
    char lastbuf[180];
    if (last) {
        std::snprintf(lastbuf, sizeof lastbuf, "%u:%s:rf%llu:dr%llu:fs%s:hit%u:f%u:p%u>s%u", last->seq,
                      kind_name(last->kind), (unsigned long long)last->rf, (unsigned long long)last->draw, last->fs,
                      last->hit, unsigned(last->full), last->prev, last->src_ver);
    } else {
        std::snprintf(lastbuf, sizeof lastbuf, "none");
        verdict = "unknown", role = verdict;
    }
    if (q_full) c.trunc_queue++;
    if (chain_full) c.trunc_chain++;
    line("trace last=%s combine_hit=%u combine_seq=%u ring_combine=%u role=%s verdict=%s sample_covered=%d sample_draw=%u sample_tex=%llx chain_n=%d chain_full=%d q_full=%d found=%s chain=[%s]%s",
         lastbuf, combine_hit, combine_seq, ring_combine, role, verdict, sample_covered, first_sample_draw,
         (unsigned long long)sample_tex, qn, int(chain_full), int(q_full),
         found, chain, crop_desc ? crop_desc : "");
}

inline void note_present(uint64_t rf, uint64_t pres, uint64_t tex, void* img, uint64_t vkimg, uint32_t w, uint32_t h,
                         int vkfmt, int nfmt, uint64_t rend, int drawn, const int32_t* crop) {
    Cfg& c = cfg();
    if (!on()) return;
    // v3: a combine attempt still open at present never closed (the draw path returned before commit/abort).
    if (c.attempt_active) {
        line("combine_abort rf=%llu submit=%llu draw=%llu hit=%u reason=unclosed_at_present",
             (unsigned long long)c.att_rf, (unsigned long long)c.att_submit, (unsigned long long)c.att_draw,
             c.cur_hit);
        c.attempt_active = false;
        c.in_combine = false;
        c.snap_hit = false;
        c.snap_pending_out = false;
        c.block_hit = false;
        c.block_pending_out = false;
    }
    if (tex) c.window_tex = tex;
    if (c.started && !c.ended) {
        if (rf - c.first_rf >= c.frames) {
            c.ended = true;
            line("window end rf=%llu first=%llu frames=%llu hits=%d", (unsigned long long)rf,
                 (unsigned long long)c.first_rf, (unsigned long long)c.frames, c.hit_total);
        } else {
            const uint32_t gen = image_gen(img, vkimg);
            Key pk{tex, uint64_t(reinterpret_cast<uintptr_t>(img)), vkimg, 0, 0};
            const uint32_t lv = last_get(pk);
            char crop_desc[96];
            std::snprintf(crop_desc, sizeof crop_desc, " crop=%d,%d,%d,%d", crop ? crop[0] : 0, crop ? crop[1] : 0,
                          crop ? crop[2] : 0, crop ? crop[3] : 0);
            line("present rf=%llu pres=%llu tex=%llx img=%p vkimg=%llx gen=%u %ux%u vkfmt=%d nfmt=%x rend=%llu drawn=%d combine_hits=%d last_ver=%u",
                 (unsigned long long)rf, (unsigned long long)pres, (unsigned long long)tex, img,
                 (unsigned long long)vkimg, gen, w, h, vkfmt, nfmt, (unsigned long long)rend, drawn, c.frame_hits, lv);
            trace_present_source(lv, crop_desc);
        }
    }
    flush();
    c.frame_hits = 0;
    c.copy_this_frame = 0;
    c.post_this_frame = 0;
    c.post_n = 0;
}

inline void trunc_log() {
    Cfg& c = cfg();
    if (!on()) return;
    line("trunc ver=%d last=%d img=%d prev=%d queue=%d chain=%d post_cap=16 post_n=%d copy_cap=%d snaps=%d block_snaps=%d snap_cap=%d block_cap=%d",
         c.trunc_ver, c.trunc_last, c.trunc_img, c.trunc_prev, c.trunc_queue, c.trunc_chain, c.post_n, Cfg::kCopyLogCap,
         c.snaps, c.block_snaps, c.snap_cap, c.block_cap);
    c.trunc_ver = c.trunc_last = c.trunc_img = c.trunc_prev = c.trunc_queue = c.trunc_chain = 0;
}

// v3 snapshot tags: "<run>_<kind>_<hit>" (e.g. D1_e_0007, D1_scene_0064, D1_out_0064). The round tag guarantees
// two rounds with the same hit never share a file; a missing file then means "not captured", never "old".
inline void snap_tag(char* out, size_t n, const char* kind, uint32_t hit) {
    std::snprintf(out, n, "%s_%s_%04u", cfg().run.c_str(), kind, hit);
}
inline void snap_tag(char* out, size_t n, const char* kind) { std::snprintf(out, n, "%s_%s", cfg().run.c_str(), kind); }

// ---- v4: 1x1 lifecycle ledger + A/B write-dependency switch (GPT 06 E batch) -----------------------------------
// Enabled only in diagnostic mode; A (default, NX_CDIAG_AB unset/0) never records a barrier. The 1x1 ledger is
// independent of the 2048-entry version ring, so startup writes survive to the first combine.
inline void e1_run(uint8_t kind, uint64_t rf, uint64_t submit, uint64_t cb, uint64_t tex, void* img, uint64_t vkimg,
                   uint32_t gen, uint32_t level, uint32_t layer, uint32_t w, uint32_t h, float val, uint8_t applied,
                   const char* note) {
    Cfg& c = cfg();
    if (!c.e1_track || !on()) return;  // never changes commands; recording only
    E1& e = c.e1[c.e1_n++ % (int)(sizeof c.e1 / sizeof c.e1[0])];
    e = E1{};
    e.seq = ++c.e1_seq, e.kind = kind, e.applied = applied;
    e.rf = rf, e.submit = submit, e.cb = cb, e.tex = tex;
    e.img = uint64_t(reinterpret_cast<uintptr_t>(img)), e.vkimg = vkimg, e.gen = gen;
    e.level = level, e.layer = layer, e.w = w, e.h = h, e.val = val;
    std::snprintf(e.note, sizeof e.note, "%s", note ? note : "");
    static const char* kn[] = {"", "create", "init_clear", "clear", "clear_reject", "write", "consume", "destroy",
                               "alias", "ab", "postread"};
    line("e1 seq=%u kind=%s rf=%llu submit=%llu cb=%llx tex=%llx img=%p vkimg=%llx gen=%u %ux%u l%u/%u val=%g applied=%u %s",
         e.seq, kn[kind < E1_KINDS ? kind : 0], (unsigned long long)rf, (unsigned long long)submit,
         (unsigned long long)cb, (unsigned long long)tex, img, (unsigned long long)vkimg, gen, w, h, level, layer,
         double(val), unsigned(applied), e.note);
}

// v4: A/B decision, evaluated in BOTH arms (CPU metadata only; no command changes). B (NX_CDIAG_AB=1) inserts ONE
// local image barrier before the second clear when, and only when, the LATEST event for this 1x1 image in the
// independent ledger is an applied init clear on the SAME vkimg/level/layer and nothing was written or cleared in
// between. Returns 1 only when the caller must insert the barrier (B); 0 in A or when the condition does not hold.
// The ledger scan (rather than an arm flag) makes any intervening write, upload, rejected clear or earlier clear break
// the pair, which is exactly the "no equivalent dependency, consecutive two writes" precondition.
inline int e1_ab_clear_needed(uint64_t vkimg, uint32_t level, uint32_t layer, uint64_t cb, uint64_t submit) {
    Cfg& c = cfg();
    const int n = std::min(c.e1_n, int(sizeof c.e1 / sizeof c.e1[0]));
    const E1* last = nullptr;
    for (int i = c.e1_n - 1; i >= c.e1_n - n; i--) {
        const E1& e = c.e1[i % int(sizeof c.e1 / sizeof c.e1[0])];
        // Only write-like events count: bookkeeping (ab), create/alias/consume/destroy are not writes to the subresource.
        // An init_clear with applied=0 issued no command: it is not a write either (fill_target records them before a
        // real clear or a buffer copy; without this skip every clear_texture would mask its own init clear).
        if (e.kind != E1_INIT_CLEAR && e.kind != E1_CLEAR && e.kind != E1_CLEAR_REJECT && e.kind != E1_WRITE) continue;
        if (!e.applied) continue;
        if (e.vkimg == vkimg) { last = &e; break; }
    }
    // Same submit: only then are the two commands in one queued stream with no dependency between them. (The init
    // clear and the 0.15 clear are often recorded into different command buffers of the same submit; the barrier in
    // the second buffer still orders against the first in submission order.) `same_cb` is logged as evidence.
    const bool match = last && last->kind == E1_INIT_CLEAR && last->applied && last->level == level &&
                       last->layer == layer && last->submit == submit;
    int between = 0;
    if (match) {
        // informational: non-write ledger events recorded after the init clear and before this clear (e.g. the
        // fill_target "ensure same image/layout" check). By construction none of them is a write or a clear.
        for (int i = c.e1_n - 1; i >= 0; i--) {
            const E1& e = c.e1[i % int(sizeof c.e1 / sizeof c.e1[0])];
            if (e.seq <= last->seq) break;
            between++;
        }
        c.ab_cond_seq = int(last->seq), c.ab_cond_same_cb = last->cb == cb, c.ab_cond_between = between;
    }
    if (!match)
        line("ab_skip vkimg=%llx level=%u layer=%u cur_submit=%llu last=%s seq=%u last_submit=%llu last_level=%u last_layer=%u applied=%u",
             (unsigned long long)vkimg, level, layer, (unsigned long long)submit, last ? "found" : "none",
             last ? last->seq : 0u, last ? (unsigned long long)last->submit : 0ull, last ? last->level : 0u,
             last ? last->layer : 0u, last ? unsigned(last->applied) : 0u);
    return match ? 1 : 0;
}
inline void e1_ab_disarm() {}  // kept for callers; the decision scans the ledger instead of an arm flag
inline void e1_ab_reset() {}

inline void e1_ab_log(int cond_seq, uint64_t vkimg, uint32_t level, uint32_t layer, int inserted, const char* why,
                      uint64_t rf, uint64_t submit) {
    if (inserted) cfg().ab_hits++;
    else cfg().ab_skipped++;
    e1_run(E1_AB, rf, submit, 0, 0, nullptr, vkimg, 0, level, layer, 1, 1, 0.0f,
           uint8_t(inserted), why);
    line("ab cond=%d vkimg=%llx level=%u layer=%u same_cb=%d between_meta=%d inserted=%d hits=%d skipped=%d %s", cond_seq,
         (unsigned long long)vkimg, level, layer, int(cfg().ab_cond_same_cb), cfg().ab_cond_between, inserted,
         cfg().ab_hits, cfg().ab_skipped, why ? why : "");
}
inline bool ab_on() { return cfg().ab_on; }
// v4 (GPT 06 §1.1): after both clears ended and the original sampled layout transition completed, one small readback
// of the 1x1 image (4 bytes) is taken to get the first value that is safe to read. Returns the snapshot ordinal
// (0..7) the first time for this vkimg, -1 afterwards (one read per image, both arms identical, recorded).
inline int e1_postclear_once(uint64_t vkimg) {
    Cfg& c = cfg();
    if (!c.e1_track || !on() || !verbose()) return -1;
    for (int k = 0; k < c.e1_postclear_n; k++)
        if (c.e1_postclear[k] == vkimg) return -1;
    if (c.e1_postclear_n >= 8) return -1;
    c.e1_postclear[c.e1_postclear_n] = vkimg;
    return c.e1_postclear_n++;
}
// v4: record the first consumer of a 1x1 image once per vkimg (bind of front-end E or a sampled use).
inline void e1_consume_once(uint64_t vkimg, uint32_t gen, uint64_t rf, uint64_t submit, uint64_t tex, void* img,
                            uint32_t level, uint32_t layer, const char* note) {
    Cfg& c = cfg();
    if (!c.e1_track || !on()) return;
    for (int k = 0; k < c.e1_consumed_n; k++)
        if (c.e1_consumed[k] == vkimg) return;
    if (c.e1_consumed_n < 8) c.e1_consumed[c.e1_consumed_n++] = vkimg;
    e1_run(E1_CONSUME, rf, submit, 0, tex, img, vkimg, gen, level, layer, 1, 1, 0.0f, 1, note);
}
inline void ab_note_skip(const char* why) {
    cfg().ab_skipped++;
    line("ab_skip %s", why ? why : "");
}
inline void e1_ab_arm(uint64_t, uint32_t, uint32_t) {}  // compatibility no-op; see e1_ab_clear_needed

inline void life(const char* ev, uint64_t tex, void* img, uint64_t mem, uint32_t fmt, uint32_t w, uint32_t h,
                 uint64_t val, const char* extra) {
    if (!on()) return;
    line("life ev=%s tex=%llx img=%p mem=%llx fmt=%x %ux%u val=%llu %s", ev, (unsigned long long)tex, img,
         (unsigned long long)mem, fmt, w, h, (unsigned long long)val, extra ? extra : "");
}

}  // namespace nx::nvn::cdiag
