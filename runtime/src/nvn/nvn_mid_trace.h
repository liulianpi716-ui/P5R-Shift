// nvn_mid_trace.h — NX_WALL_MID_TRACE=1, batch 40 (default off). CPU-only, read-only observer.
//
// One question: in the triple pre(f3f+f36) -> mid(f25 2560x1440) -> world(f3d), find ONE consumption
// that proves which image was read.  Batch-40 changes vs 39 (GPT 40 section 1/2):
//   * scene quota: nothing is recorded or counted until the ordinary-A marker opened the scene window;
//     menu work only bumps its own counters.  A new RF settles the previous one; a tail without evidence
//     is reported incomplete.
//   * acquisition table lookup takes the LATEST valid seq (A->B->C chains keep pred=B); attach carries
//     real start/end recording seqs and the source seq.
//   * triple detection: same RF, adjacent passes pre(c0 f3f, depth f36) -> mid(c0 f25 2560x1440, depth
//     f36) -> world(c0 f3d); the mid pass's attach becomes the target; reads whose logical guest equals
//     the target mid guest are the target role (other f25 reads are counted, not cross-paired).
//   * independent descriptor evidence: `set-update` lines record what was actually written into set 2
//     before the descriptor update call clears the writes (set/gen/binding/index/view/layout).
//   * per-draw attribution: build intent is staged, the real graphics draw commits it with final
//     RF/pass/draw/FS; early returns never inherit.
//   * view provenance from the branch already taken: real / cached / no_image / incompatible /
//     create_fallback / placeholder / unknown.
//   * every output line is reachable; totals have their own quota so a noisy menu cannot hide the summary.
// No GPU command, no wait, no copy, no barrier, no timestamp, no read-back, no per-draw logging, no
// image_of/sampled_view/view_of/attachment_view call, no cache invalidation. Switch is exactly "1".
#ifndef NVN_MID_TRACE_H
#define NVN_MID_TRACE_H

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace nx::nvn::midtrace {

// ---- limits -------------------------------------------------------------------------------------
constexpr unsigned kSrcMax = 32;
constexpr unsigned kAttMax = 32;
constexpr unsigned kFwMax = 32;
constexpr unsigned kRdMax = 32;
constexpr unsigned kReuseMax = 16;
constexpr unsigned kSetSnapMax = 64;
constexpr unsigned kFrameMax = 64;
constexpr unsigned kFailMax = 8;
constexpr unsigned kOutputQuota = 256;
constexpr unsigned kTotalQuota = 64;

using Sink = void (*)(const char* line, void* user);
struct SinkState {
    Sink fn = nullptr;
    void* user = nullptr;
};
inline SinkState& sink() {
    static SinkState s;
    return s;
}
inline void set_sink(Sink fn, void* user) {
    sink().fn = fn;
    sink().user = user;
}
inline int g_out_lines = 0, g_out_dropped = 0, g_total_lines = 0;

inline void emit(const char* fmt, ...) {
    char buf[1200];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (g_out_lines >= int(kOutputQuota)) {
        g_out_dropped++;
        return;
    }
    g_out_lines++;
    if (sink().fn) sink().fn(buf, sink().user);
}
inline void emit_total(const char* fmt, ...) {
    char buf[1200];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (g_total_lines >= int(kTotalQuota)) return;
    g_total_lines++;
    if (sink().fn) sink().fn(buf, sink().user);
}

inline bool enabled() {
    static const bool on = [] {
        const char* e = std::getenv("NX_WALL_MID_TRACE");
        return e && std::strcmp(e, "1") == 0;
    }();
    return on;
}
inline bool is_target_class(unsigned nvn_format, unsigned w, unsigned h) {
    return nvn_format == 0x25 && w == 2560 && h == 1440;
}

// ---- scene window ------------------------------------------------------------------------------
struct SceneState {
    int open = 0;          // opened by the ordinary-A marker
    uint64_t marker_rf = 0;
    uint64_t last_rf = 0;
    uint64_t first_rf = 0, last_recorded_rf = 0;
    unsigned rfs = 0, settled = 0;
    uint64_t mid_guest = 0, mid_vkimg = 0;
    uint64_t mid_pass = 0;
};
inline SceneState g_scene;

// ---- A: acquisition table ----------------------------------------------------------------------
struct SrcRec {
    uint64_t seq = 0;
    uint64_t guest = 0, mem = 0, vkimg = 0;
    const void* obj = nullptr;
    char path[16] = {};
    uint64_t pred = 0;
    int rendered = 0, retired = 0, pool = 0;
};
struct SrcTable {
    SrcRec rec[kSrcMax];
    unsigned n = 0;
    uint64_t seq = 0;
    unsigned evicted = 0, lost = 0, repeat_existing = 0;
    unsigned fail_count[4] = {};
    unsigned fail_lines = 0;
};
inline SrcTable g_src;

inline const SrcRec* find_src_latest(uint64_t guest, const void* obj, uint64_t vkimg) {
    const SrcRec* best = nullptr;
    for (unsigned k = 0; k < g_src.n; k++) {
        const SrcRec& r = g_src.rec[k];
        if (r.guest == guest && r.obj == obj && r.vkimg == vkimg)
            if (!best || r.seq > best->seq) best = &r;
    }
    return best;
}
inline const SrcRec* find_src_obj_latest(const void* obj, uint64_t vkimg) {
    const SrcRec* best = nullptr;
    for (unsigned k = 0; k < g_src.n; k++) {
        const SrcRec& r = g_src.rec[k];
        if (r.obj == obj && r.vkimg == vkimg)
            if (!best || r.seq > best->seq) best = &r;
    }
    return best;
}
inline void src_evict_one() {
    if (g_src.n == 0) return;
    unsigned drop = 0;
    for (unsigned k = 1; k < g_src.n; k++)
        if (g_src.rec[k].seq < g_src.rec[drop].seq) drop = k;
    for (unsigned k = drop; k + 1 < g_src.n; k++) g_src.rec[k] = g_src.rec[k + 1];
    g_src.n--;
    g_src.evicted++;
}

inline void acquire(const char* path, uint64_t guest, uint64_t mem, const void* obj, uint64_t vkimg,
                    unsigned nvn_format, unsigned w, unsigned h, int rendered, int retired, int pool) {
    if (!enabled() || !is_target_class(nvn_format, w, h)) return;
    const bool is_fail = std::strncmp(path, "fail_", 5) == 0;
    if (!is_fail && !obj) return;
    if (is_fail) {
        const int cause = std::strcmp(path, "fail_supported") == 0 ? 0 : std::strcmp(path, "fail_create") == 0 ? 1 : 2;
        g_src.fail_count[cause]++;
        if (g_src.fail_lines < kFailMax) {
            g_src.fail_lines++;
            emit_total("wall mid trace: fail path=%s guest=%llx mem=%llx fmt=%#x size=%ux%u count=%u", path,
                       (unsigned long long)guest, (unsigned long long)mem, nvn_format, w, h, g_src.fail_count[cause]);
        }
        return;
    }
    const bool handover = std::strcmp(path, "new") == 0 || std::strcmp(path, "pool") == 0 ||
                          std::strcmp(path, "reuse") == 0;
    if (find_src_latest(guest, obj, vkimg) && !handover) {
        g_src.repeat_existing++;
        return;
    }
    if (g_src.n >= kSrcMax) {
        src_evict_one();
        g_src.lost++;
    }
    const SrcRec* owner = find_src_obj_latest(obj, vkimg);
    SrcRec& r = g_src.rec[g_src.n++];
    r = SrcRec{};
    r.seq = ++g_src.seq;
    r.guest = guest, r.mem = mem, r.obj = obj, r.vkimg = vkimg;
    std::snprintf(r.path, sizeof r.path, "%s", path);
    r.pred = owner ? owner->seq : 0;
    r.rendered = rendered, r.retired = retired, r.pool = pool;
    emit_total("wall mid trace: acquire seq=%llu path=%s guest=%llx mem=%llx obj=%p vkimg=%llx pred=%llu "
               "rendered=%d retired=%d pool=%d n=%u evicted=%u lost=%u rep=%u",
               (unsigned long long)r.seq, r.path, (unsigned long long)guest, (unsigned long long)mem, obj,
               (unsigned long long)vkimg, (unsigned long long)r.pred, rendered, retired, pool, g_src.n,
               g_src.evicted, g_src.lost, g_src.repeat_existing);
}

// ---- per-RF frames ------------------------------------------------------------------------------
struct FrameRec {
    uint64_t rf = 0;
    int pre = 0, mid = 0, world = 0;
    uint64_t pre_pass = 0, mid_pass = 0, world_pass = 0;
    uint64_t pre_depth = 0, mid_depth = 0, world_depth = 0;
    unsigned lights0 = 0, lights1 = 0, inputs = 0, consumers = 0;
    unsigned passes = 0, anomaly = 0;
    int incomplete = 0, settled = 0;
};
struct FrameTable {
    FrameRec f[kFrameMax];
    unsigned n = 0, overflow = 0;
};
inline FrameTable g_frames;

inline FrameRec* frame_for(uint64_t rf) {
    if (!g_scene.open) return nullptr;
    for (unsigned k = 0; k < g_frames.n; k++)
        if (g_frames.f[k].rf == rf) return &g_frames.f[k];
    if (g_frames.n >= kFrameMax) {
        g_frames.overflow++;
        for (unsigned k = 0; k + 1 < g_frames.n; k++) g_frames.f[k] = g_frames.f[k + 1];
        g_frames.n--;
    }
    FrameRec& r = g_frames.f[g_frames.n++];
    r = FrameRec{};
    r.rf = rf;
    g_scene.rfs++;
    if (!g_scene.first_rf) g_scene.first_rf = rf;
    g_scene.last_recorded_rf = rf;
    return &r;
}

inline void begin_scene(uint64_t rf) {
    if (!enabled() || g_scene.open) return;
    g_scene.open = 1;
    g_scene.marker_rf = rf;
    g_scene.last_rf = rf;
    emit_total("wall mid trace: marker rf=%llu scene-start src=%u evicted=%u lost=%u", (unsigned long long)rf,
               g_src.n, g_src.evicted, g_src.lost);
}

inline void settle_frame(uint64_t rf) {
    for (unsigned k = g_frames.n; k > 0; k--) {
        FrameRec& f = g_frames.f[k - 1];
        if (f.rf != rf) continue;
        if (f.settled) return;
        f.settled = 1;
        if (!f.mid) f.incomplete = 1;
        emit_total("wall mid trace: frame rf=%llu pre=%d mid=%d world=%d lights=%u,%u inputs=%u consumers=%u "
                   "passes=%u anomaly=%u incomplete=%d",
                   (unsigned long long)f.rf, f.pre, f.mid, f.world, f.lights0, f.lights1, f.inputs, f.consumers,
                   f.passes, f.anomaly, f.incomplete);
        return;
    }
}


// A new RF settles the previous one (repeated submits of the same RF only accumulate).
inline void rf_enter(uint64_t rf) {
    if (!enabled() || !g_scene.open) return;
    if (g_scene.last_rf && rf != g_scene.last_rf) {
        settle_frame(g_scene.last_rf);
        g_scene.settled++;
    }
    g_scene.last_rf = rf;
}

inline void frame_end(uint64_t rf, unsigned passes, unsigned anomaly, unsigned overflow) {
    if (!enabled() || !g_scene.open) return;
    FrameRec* f = frame_for(rf);
    if (f) {
        f->passes = passes;
        f->anomaly = anomaly ^ overflow;
    }
    settle_frame(rf);
}

// ---- B: attachment records + triple detection ---------------------------------------------------
struct AttRec {
    uint64_t rf = 0, pass = 0;
    uint64_t start_seq = 0, end_seq = 0;
    unsigned k = 0;
    uint64_t guest = 0, vkimg = 0;
    const void* obj = nullptr;
    const void* view = nullptr;
    int whole = 0;
    unsigned level = 0, layer = 0;
    unsigned fresh_bit = 0, cleared_bit = 0;
    char load = '-';
    uint64_t layout_before = 0, rendered_at_before = 0;
    int write_known = 0;
    uint64_t first_write_draw = 0;
    uint64_t src_seq = 0;
    int target = 0;
};
inline AttRec g_att[kAttMax];
inline unsigned g_att_n = 0, g_att_ov = 0;
// recording sequence (counts scene events in order; attach carries start/end)
inline uint64_t g_rec_seq = 0;

inline AttRec* find_att(uint64_t rf, uint64_t pass, uint64_t vkimg) {
    for (unsigned i = 0; i < g_att_n; i++) {
        AttRec& a = g_att[i];
        if (a.rf == rf && a.pass == pass && a.vkimg == vkimg) return &a;
    }
    return nullptr;
}

inline void attach(uint64_t rf, uint64_t pass, uint64_t start_seq, uint64_t end_seq, unsigned k, uint64_t guest,
                   const void* obj, uint64_t vkimg, char load, unsigned fresh_bit, unsigned cleared_bit,
                   const void* view, int whole, unsigned level, unsigned layer, uint64_t layout_before,
                   uint64_t rendered_at_before, unsigned nvn_format, unsigned w, unsigned h) {
    (void)start_seq;
    (void)end_seq;
    if (!enabled() || !g_scene.open) return;
    if (!is_target_class(nvn_format, w, h) || !obj) return;
    if (g_att_n >= kAttMax) {
        g_att_ov++;
        return;
    }
    AttRec& a = g_att[g_att_n++];
    a = AttRec{};
    a.rf = rf, a.pass = pass, a.start_seq = ++g_rec_seq, a.end_seq = 0;
    a.k = k, a.guest = guest, a.obj = obj, a.vkimg = vkimg, a.view = view, a.whole = whole;
    a.level = level, a.layer = layer, a.load = load, a.fresh_bit = fresh_bit, a.cleared_bit = cleared_bit;
    a.layout_before = layout_before, a.rendered_at_before = rendered_at_before;
    const SrcRec* s = find_src_latest(guest, obj, vkimg);
    a.src_seq = s ? s->seq : 0;
    frame_for(rf);  // every RF after the marker has a frame record
    emit("wall mid trace: attach rf=%llu pass=%llu seq_start=%llu seq_end=0 k=%u guest=%llx obj=%p vkimg=%llx "
         "layout_before=%llu rendered_at_before=%llu fresh=%u cleared=%u load=%c view=%p whole=%d level=%u "
         "layer=%u src=%llu",
         (unsigned long long)rf, (unsigned long long)pass, (unsigned long long)a.start_seq, k,
         (unsigned long long)guest, obj, (unsigned long long)vkimg, (unsigned long long)layout_before,
         (unsigned long long)rendered_at_before, fresh_bit, cleared_bit, load, view, whole, level, layer,
         (unsigned long long)a.src_seq);
}

// Per-RF recent pass shapes, to detect pre(f3f+f36) -> mid(f25 2560x1440) -> world(f3d) by adjacency.
struct PassShape {
    uint64_t rf = 0, pass = 0;
    unsigned c0 = 0, depth = 0, w = 0, h = 0;
};
inline PassShape g_shape[8];
inline unsigned g_shape_n = 0;

inline void pass_shape(uint64_t rf, uint64_t pass, unsigned c0_nvn, unsigned depth_nvn, unsigned w, unsigned h) {
    if (!enabled() || !g_scene.open) return;
    frame_for(rf);  // account the RF even when no triple closes
    // keep the last 8 (rf, pass)
    if (g_shape_n >= 8) {
        for (unsigned k = 0; k + 1 < 8; k++) g_shape[k] = g_shape[k + 1];
        g_shape_n = 7;
    }
    g_shape[g_shape_n++] = PassShape{rf, pass, c0_nvn, depth_nvn, w, h};
    // world pass (c0 f3d) closes a triple: previous pass is mid f25 2560x1440, one before is pre f3f + depth f36
    if (c0_nvn == 0x3d && g_shape_n >= 3) {
        const PassShape& mid = g_shape[g_shape_n - 2];
        const PassShape& pre = g_shape[g_shape_n - 3];
        if (mid.rf == rf && mid.pass + 1 == pass && pre.rf == rf && pre.pass + 1 == mid.pass &&
            mid.c0 == 0x25 && mid.w == 2560 && mid.h == 1440 && pre.c0 == 0x3f && pre.depth == 0x36) {
            // mark the mid attach as the target of this RF
            for (unsigned i = 0; i < g_att_n; i++) {
                AttRec& a = g_att[i];
                if (a.rf == rf && a.pass == mid.pass && !a.target) {
                    a.target = 1;
                    a.end_seq = ++g_rec_seq;
                    g_scene.mid_guest = a.guest;
                    g_scene.mid_vkimg = a.vkimg;
                    g_scene.mid_pass = mid.pass;
                    FrameRec* fr = frame_for(rf);
                    if (fr) {
                        fr->mid = 1;
                        fr->mid_pass = mid.pass;
                        fr->mid_depth = 1;
                        fr->pre = 1;
                        fr->pre_pass = pre.pass;
                        fr->world = 1;
                        fr->world_pass = pass;
                    }
                    emit("wall mid trace: triple rf=%llu pre=%llu mid=%llu world=%llu ok=1 mid_guest=%llx "
                         "mid_vkimg=%llx mid_pass=%llu",
                         (unsigned long long)rf, (unsigned long long)pre.pass, (unsigned long long)mid.pass,
                         (unsigned long long)pass, (unsigned long long)a.guest, (unsigned long long)a.vkimg,
                         (unsigned long long)mid.pass);
                    return;
                }
            }
        }
    }
}

// First RGB write candidate: real draw, colour mask != 0, target pass only.
inline void first_write(uint64_t rf, uint64_t pass, unsigned k, uint64_t guest, const void* obj,
                        uint64_t vkimg, uint64_t draw_id, const char* fs, unsigned color_mask) {
    if (!enabled() || !g_scene.open) return;
    if (!obj || color_mask == 0) return;
    AttRec* a = find_att(rf, pass, vkimg);
    if (!a || a->guest != guest || a->write_known || !a->target) return;
    a->write_known = 1;
    a->first_write_draw = draw_id;
    if (g_att_n > 0) g_rec_seq++;
    emit("wall mid trace: first-write rf=%llu pass=%llu k=%u guest=%llx vkimg=%llx draw=%llu fs=%s mask=%x",
         (unsigned long long)rf, (unsigned long long)pass, k, (unsigned long long)guest,
         (unsigned long long)vkimg, (unsigned long long)draw_id, fs ? fs : "-", color_mask);
}

// ---- C: read records (target role only; other f25 counted) --------------------------------------
struct ReadInfo {
    uint64_t rf = 0, pass = 0, draw = 0;
    unsigned bind = 0;
    uint64_t handle = 0, guest = 0, vkimg = 0;
    const void* obj = nullptr;
    const void* view = nullptr;
    const char* proof = "none";
    const char* view_src = "unknown";
    unsigned req_level = 0, req_leveln = 0, req_layer = 0, req_layern = 0;
    unsigned act_level = 0, act_leveln = 0, act_layer = 0, act_layern = 0;
    uint64_t set = 0, gen = 0, serial = 0, cgen = 0, cserial = 0;
    const char* set_src = "none";
    const char* fs = "-";
    int reuse = 0, slot = 0, global = 0;
    unsigned nvn_format = 0, w = 0, h = 0;
};
inline unsigned g_rd_n = 0, g_rd_ov = 0, g_rd_other = 0;
inline uint64_t g_set_written_view = 0;

inline void read_record(const ReadInfo& q) {
    if (!enabled() || !g_scene.open) return;
    if (!q.obj || !is_target_class(q.nvn_format, q.w, q.h)) return;
    if (q.guest != g_scene.mid_guest) {
        g_rd_other++;  // another f25: kept out of the target chain on purpose
        return;
    }
    if (g_rd_n >= kRdMax) {
        g_rd_ov++;
        return;
    }
    g_rd_n++;
    g_rec_seq++;
    emit("wall mid trace: read rf=%llu pass=%llu draw=%llu bind=%u handle=%llx guest=%llx obj=%p vkimg=%llx "
         "view=%p proof=%s view_src=%s req=%u+%u/%u+%u act=%u+%u/%u+%u set_src=%s set=%llx gen=%llu serial=%llu "
         "cgen=%llu cserial=%llu fs=%s role=target reuse=%d slot=%d global=%d",
         (unsigned long long)q.rf, (unsigned long long)q.pass, (unsigned long long)q.draw, q.bind,
         (unsigned long long)q.handle, (unsigned long long)q.guest, q.obj, (unsigned long long)q.vkimg, q.view,
         q.proof, q.view_src, q.req_level, q.req_leveln, q.req_layer, q.req_layern, q.act_level, q.act_leveln,
         q.act_layer, q.act_layern, q.set_src, (unsigned long long)q.set, (unsigned long long)q.gen,
         (unsigned long long)q.serial, (unsigned long long)q.cgen, (unsigned long long)q.cserial,
         q.fs ? q.fs : "-", q.reuse, q.slot, q.global);
}

// Whole-set reuse event (after the marker only).
inline unsigned g_reuse_n = 0, g_reuse_ov = 0;
inline void read_set2_reuse(uint64_t rf, uint64_t pass, int slot_hit, int global_hit, uint64_t serial,
                            uint64_t gen, uint64_t cserial, uint64_t cgen, uint64_t set, uint64_t layout) {
    if (!enabled() || !g_scene.open) return;
    if (g_reuse_n >= kReuseMax) {
        g_reuse_ov++;
        return;
    }
    g_reuse_n++;
    g_rec_seq++;
    emit("wall mid trace: read-set2-reuse rf=%llu pass=%llu slot=%d global=%d serial=%llu gen=%llu cserial=%llu "
         "cgen=%llu set=%llx layout=%llx n=%u",
         (unsigned long long)rf, (unsigned long long)pass, slot_hit, global_hit, (unsigned long long)serial,
         (unsigned long long)gen, (unsigned long long)cserial, (unsigned long long)cgen,
         (unsigned long long)set, (unsigned long long)layout, g_reuse_n);
}

// Independent descriptor evidence: what was really written into set 2 (before the update, after resolve).
inline unsigned g_set_n = 0, g_set_ov = 0;
inline void set_update(uint64_t rf, uint64_t set, uint64_t gen, unsigned bind, unsigned index, uint64_t view,
                       uint64_t layout, uint64_t vkimg, uint64_t guest) {
    if (!enabled() || !g_scene.open) return;
    if (g_set_n >= kSetSnapMax) {
        g_set_ov++;
        return;
    }
    g_set_n++;
    g_rec_seq++;
    emit("wall mid trace: set-update rf=%llu set=%llx gen=%llu bind=%u index=%u view=%llx layout=%llu "
         "vkimg=%llx guest=%llx n=%u",
         (unsigned long long)rf, (unsigned long long)set, (unsigned long long)gen, bind, index,
         (unsigned long long)view, (unsigned long long)layout, (unsigned long long)vkimg,
         (unsigned long long)guest, g_set_n);
}

// ---- summary ------------------------------------------------------------------------------------
inline void summary() {
    if (!enabled() || !g_scene.open) return;
    emit_total("wall mid trace: summary marker_rf=%llu rfs=%u first_rf=%llu last_rf=%llu settled=%u src=%u "
               "evicted=%u lost=%u rep=%u att=%u att_ov=%u fw=%u rd=%u rd_ov=%u rd_other=%u reuse=%u reuse_ov=%u "
               "set=%u set_ov=%u frames=%u fov=%u lines=%d dropped=%d",
               (unsigned long long)g_scene.marker_rf, g_scene.rfs, (unsigned long long)g_scene.first_rf,
               (unsigned long long)g_scene.last_recorded_rf, g_scene.settled, g_src.n, g_src.evicted,
               g_src.lost, g_src.repeat_existing, g_att_n, g_att_ov, g_att_ov, g_rd_n, g_rd_ov, g_rd_other,
               g_reuse_n, g_reuse_ov, g_set_n, g_set_ov, g_frames.n, g_frames.overflow, g_out_lines,
               g_out_dropped);
}

inline void reset_for_test() {
    g_src = SrcTable{};
    g_scene = SceneState{};
    g_frames = FrameTable{};
    g_att_n = 0, g_att_ov = 0;
    g_rd_n = 0, g_rd_ov = 0, g_rd_other = 0;
    g_reuse_n = 0, g_reuse_ov = 0;
    g_set_n = 0, g_set_ov = 0;
    g_shape_n = 0;
    g_rec_seq = 0;
    g_out_lines = 0, g_out_dropped = 0, g_total_lines = 0;
}

}  // namespace nx::nvn::midtrace

#endif  // NVN_MID_TRACE_H
