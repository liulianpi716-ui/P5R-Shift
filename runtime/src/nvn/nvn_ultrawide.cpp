#include "nvn_ultrawide.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "nvn.h"
#include "nvn_pipeline.h"
#include <nx/module.h>
#include <nx/runtime.h>

#include "kernel.h"
#include "platform.h"
#include "hw_bp.h"
#include <fstream>

namespace nx::nvn {


namespace {

constexpr double k169 = 16.0 / 9.0;

float init_factor() {
    const char* e = std::getenv("NX_ULTRAWIDE");
    if (!e || !*e || e[0] == '0') return 1.0f;
    double aspect = 0;
    unsigned w = 0, h = 0;
    if (std::sscanf(e, "%ux%u", &w, &h) == 2 && h) {
        aspect = double(w) / h;
    } else if (std::sscanf(e, "%u:%u", &w, &h) == 2 && h) {
        aspect = double(w) / h;
    } else {  // "1" / "auto": the window's shape
        uint32_t ww = 0, wh = 0;
        plat::window_size(ww, wh);
        if (wh) aspect = double(ww) / wh;
    }
    float k = float(aspect / k169);
    if (k < 1.02f) k = 1.0f;  // 16:9 and narrower: nothing to do
    if (k > 3.0f) k = 3.0f;
    log("nvn: ultrawide: display aspect %.4f, render targets widened by %.4f", aspect, double(k));
    return k;
}

}  // namespace

float uw_factor() {
    static const float k = init_factor();
    return k;
}

uint32_t uw_widen(uint32_t w) {
    uint32_t v = uint32_t(std::lround(double(w) * uw_factor()));
    return v & ~1u;
}

bool uw_widen_texture(Texture& t) {
    // Render targets (flags & 8), window textures (flags & 1), or uncompressed scene colour (flags == 0);
    // strictly exclude pitch-linear targets (t.stride != 0, e.g. P5R's 480x270 R32F CPU occlusion depth pyramid)
    // and plain packaged assets (flags == 4).
    if (!uw_on() || t.target != 1 || t.stride != 0 || ((t.flags & 4) && !(t.flags & 9)) || t.width < 16 || t.height < 9)
        return false;
    double r = double(t.width) / double(t.height);
    if (std::fabs(r - k169) / k169 > 0.03) return false;
    static std::map<std::string, int> seen;  // each distinct widened shape once, for the study log
    char key[64];
    std::snprintf(key, sizeof key, "%ux%u f%x fmt%x", t.width, t.height, t.flags, t.format);
    if (seen[key]++ == 0) log("nvn: ultrawide: widening %s", key);
    t.width = uw_widen(t.width);
    t.uw = true;
    return true;
}

bool uw_crop(int32_t crop[4]) {
    if (!uw_on() || crop[0] != 0 || crop[1] != 0 || crop[2] <= 0 || crop[3] <= 0) return false;
    double r = double(crop[2]) / double(crop[3]);
    if (std::fabs(r - k169) / k169 > 0.03) return false;
    crop[2] = int32_t(uw_widen(uint32_t(crop[2])));
    return true;
}


// NX_UW_SCAN=<present>: once, at that present, lists where guest memory (heap, main's data and bss) holds the numbers
// of the 16:9 picture (aspect 16/9 and 9/16 floats, 1920x1080 and 1280x720 as int and float pairs), with context.
void uw_scan(uint64_t present) {
    static const char* e = std::getenv("NX_UW_SCAN");
    static const uint64_t at = e ? std::strtoull(e, nullptr, 10) : 0;
    static bool done = false;
    if (!e || done || present < at) return;
    done = true;
    auto f32 = [](float f) { uint32_t u; std::memcpy(&u, &f, 4); return u; };
    struct Pat { const char* name; uint32_t a, b; bool pair; };
    const Pat pats[] = {{"f32 16/9", f32(16.f / 9.f), 0, false}, {"f32 9/16", f32(9.f / 16.f), 0, false},
                        {"u32 1920,1080", 1920, 1080, true}, {"f32 1920,1080", f32(1920.f), f32(1080.f), true},
                        {"u32 1280,720", 1280, 720, true}, {"f32 1280,720", f32(1280.f), f32(720.f), true},
                        {"u32 1080,1920", 1080, 1920, true}, {"f32 960,540", f32(960.f), f32(540.f), true}};
    struct Range { uint64_t lo, hi; const char* name; };
    std::vector<Range> ranges{{kHeapBase, kHeapBase + heap_size(), "heap"}};
    if (const LoadedModule* m = module_at(kModuleBase)) {
        const ModuleInfo* mi = m->info;
        ranges.push_back({mi->base + mi->data, mi->base + mi->bss + mi->bss_size, "main data/bss"});
    }
    for (const Range& r : ranges)
        for (const Pat& p : pats) {
            int hits = 0;
            for (uint64_t a = r.lo; a + 8 <= r.hi; a += 4) {
                const uint32_t* w = reinterpret_cast<const uint32_t*>(a);
                if (w[0] != p.a || (p.pair && w[1] != p.b)) continue;
                if (hits++ >= 40) break;
                std::string ctx;
                for (int k = -4; k < 8; k++) {
                    uint64_t q = a + 4 * k;
                    if (q < r.lo || q + 4 > r.hi) continue;
                    uint32_t u = *reinterpret_cast<const uint32_t*>(q);
                    float f;
                    std::memcpy(&f, &u, 4);
                    char b[40];
                    std::snprintf(b, sizeof b, " %s%g/%x", k == 0 ? "[" : "", double(f), u);
                    ctx += b;
                }
                log("uwscan %s %s at %llx (main+%llx):%s", r.name, p.name, (unsigned long long)a,
                    (unsigned long long)(a - kModuleBase), ctx.c_str());
            }
            log("uwscan %s %s: %d hits%s", r.name, p.name, hits, hits > 40 ? "+" : "");
        }
}

// ---- camera aspect -----------------------------------------------------------------------------------------------
// The view matrix sits at the OBJECT base + 0x20, and `a` (the slot address) is the ASPECT float, not the object
// base: 04_閻╁憡婧€缂佹挻鐎?md 鎼?.7 puts aspect at object+0x1AC, and opengfd puts view at object+0x20, so
//   view = object+0x20 = (a - 0x1AC) + 0x20 = a - 0x18C = a - 396.
// Measured confirmation: the angle scan's live, unit-length, every-frame-rewritten pairs land exactly inside that
// window -- (asp-376, asp-372) = view[5],view[6] and (asp-356, asp-360) = view[10],view[9]. A yaw rotation mixes
// view[0]/view[2], view[4]/view[6] and view[8]/view[10], which is precisely those columns.
//
// This constant replaces a wrong `a + 0x20` that read object+0x1CC -- 364 bytes past the end of the 64-byte matrix,
// i.e. heap padding -- and then concluded "the pooled cameras are idle slots, their view matrix is empty"
// (90_鐠愮喖娼扮紒鎾诡啈.md A#15). That conclusion was an artefact of reading the wrong address.
constexpr int64_t kViewFromAspect = -0x18C;  // object+0x20 - object+0x1AC
inline const float* cam_view(const uint64_t a) {
    return reinterpret_cast<const float*>(uint64_t(int64_t(a) + kViewFromAspect));
}
inline float* cam_view_mut(const uint64_t a) { return reinterpret_cast<float*>(uint64_t(int64_t(a) + kViewFromAspect)); }
// Supports both:
//   - P5R's GFD camera structs ({near, far, fov_deg, 16/9, ...}) and global display/camera aspect in main's data/bss
//   - Mario Wonder's {1000.0, 0.785398, 16/9} camera pool
// Setting the 16/9 aspect float to k * 16/9 gives a true Hor+ camera (same vertical FOV, wider horizontal FOV + frustum).
// NX_MOUSE_ENABLE: defined in nvn_mouse_param.cpp. It has to be declared OUTSIDE the anonymous namespace
// below, otherwise the linker looks for an internal-linkage symbol that nvn_mouse_param.cpp cannot provide
// (the first link failed exactly this way: "undefined symbol ... (anonymous namespace)::mouse_param_tick").
void mouse_param_tick();

namespace {
struct CamSlot {
    uint64_t addr = 0;
    uint32_t near_bits = 0;
    uint32_t far_bits = 0;
    uint32_t patch_count = 0;
};
std::mutex g_cam_lock;
std::vector<CamSlot> g_cams;  // tracked camera aspect float addresses + header signatures
std::atomic<uint64_t> g_uw_last_present{0};

inline float bits_to_f32(uint32_t u) {
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

inline bool is_p5r_gfd_cam(const uint32_t* w) {
    // w[0] == 16/9 (0x3fe38e39), w[-3] = near, w[-2] = far, w[-1] = fov_deg
    const float near_z = bits_to_f32(w[-3]);
    const float far_z = bits_to_f32(w[-2]);
    const float fov_deg = bits_to_f32(w[-1]);
    if (!std::isfinite(near_z) || !std::isfinite(far_z) || !std::isfinite(fov_deg)) return false;
    if (near_z < 0.05f || near_z > 100.0f) return false;
    if (far_z < 200.0f || far_z > 10000000.0f || far_z <= near_z * 10.0f) return false;
    if (fov_deg < 1.0f || fov_deg > 150.0f) return false;
    // Verified P5R GFD camera header tail: w[1] == 0, w[2] <= 1, w[5] == 1.
    return w[1] == 0u && w[2] <= 1u && w[5] == 1u;
}

void cam_add_locked(uint64_t a, uint32_t near_b, uint32_t far_b) {
    if (g_cams.size() >= 8192) return;
    for (const CamSlot& s : g_cams)
        if (s.addr == a) return;
    g_cams.push_back({a, near_b, far_b, 0});
}

void cam_scan_bss() {
    const LoadedModule* m = module_at(kModuleBase);
    if (!m || !m->info) return;
    const ModuleInfo* mi = m->info;
    const uint64_t lo = mi->base + mi->data;
    const uint64_t hi = mi->base + mi->bss + mi->bss_size;
    constexpr uint32_t asp_bits = 0x3fe38e39u;
    std::vector<CamSlot> found;
    for (uint64_t a = lo + 12; a + 12 <= hi; a += 4) {
        const uint32_t* w = reinterpret_cast<const uint32_t*>(a);
        if (w[0] != asp_bits) continue;
        // Only patch true global GFD camera structs {near, far, fov, 16/9} --?NEVER patch main+0x2327a8c
        // ({1280, 720, 1920, 16/9}), which P5R's area-transition code (main+104e7d0) reads as its display struct.
        const float near_z = bits_to_f32(w[-3]);
        const float far_z = bits_to_f32(w[-2]);
        const float fov_deg = bits_to_f32(w[-1]);
        const bool is_cam = std::isfinite(near_z) && std::isfinite(far_z) && std::isfinite(fov_deg) &&
                            near_z >= 0.05f && near_z <= 100.0f &&
                            far_z >= 200.0f && far_z <= 10000000.0f && far_z > near_z * 10.0f &&
                            fov_deg >= 1.0f && fov_deg <= 150.0f;
        if (is_cam) found.push_back({a, w[-3], w[-2], 0});
    }
    std::lock_guard lk(g_cam_lock);
    for (const CamSlot& s : found) cam_add_locked(s.addr, s.near_bits, s.far_bits);
}

void cam_probe(const std::vector<CamSlot>& found);  // NX_CAM_SCAN, defined below cam_scan()
void cam_mark_scan();                              // NX_HID_MARK, defined below cam_probe()
void cam_watch();                                  // NX_CAM_WATCH, defined below cam_mark_scan()
void cam_ce_scan(const std::vector<CamSlot>& found);  // NX_CAM_CE, defined below cam_mark_scan()
void cam_angle_scan(const std::vector<CamSlot>& found);  // NX_CAM_ANGLE, defined below cam_ce_scan()
void cam_write_test(const std::vector<CamSlot>& found);  // NX_CAM_WRITE, defined below cam_angle_scan()
void cam_install_view_hook();                      // NX_CAM_HOOK, defined below cam_write_test()
void cam_install_fovy_hook();                      // NX_STICK_NO_ZOOM, defined next to cam_install_view_hook()
void cam_install_probe_angle();                    // NX_STICK_PROBE_ANGLE: read the live camera's heading (read-only)
void cam_install_state_probe();                    // NX_CAM_STATE: read the stick camera's turn/yaw fields (read-only)
void cam_install_acc_probe();                      // NX_CAM_ACC: read the angle accumulator FUN_00a868c0 (read-only)
void cam_task_scan();                              // NX_CAM_TASK, defined below cam_install_view_hook()

void cam_scan() {
    static const bool trace = std::getenv("NX_CAM_TRACE") != nullptr;
    static int calls = 0;
    if (trace) log("camscan: enter #%d", ++calls);
    constexpr uint32_t far_bits = 0x447a0000u, fov_bits = 0x3f490fdbu, asp_bits = 0x3fe38e39u;
    const uint64_t lo = (kHeapBase + 16) & ~7ull;
    const uint64_t hi = (kHeapBase + heap_size() - 24) & ~7ull;
    if (lo >= hi) return;
    std::vector<CamSlot> found;
    auto check_addr = [&](uint64_t a) {
        const uint32_t* w = reinterpret_cast<const uint32_t*>(a);
        if ((w[-2] == far_bits && w[-1] == fov_bits) || is_p5r_gfd_cam(w))
            found.push_back({a, w[-3], w[-2], 0});
    };
    for (uint64_t a = lo; a < hi; a += 8) {
        const uint64_t v = *reinterpret_cast<const uint64_t*>(a);
        if (uint32_t(v) == asp_bits) check_addr(a);
        if (uint32_t(v >> 32) == asp_bits) check_addr(a + 4);
    }
    {
        std::lock_guard lk(g_cam_lock);
        for (const CamSlot& s : found) cam_add_locked(s.addr, s.near_bits, s.far_bits);
    }
    cam_probe(found);  // NX_CAM_SCAN: read-only, independent of the aspect patching
    if (trace) log("camscan: done #%d, %zu found", calls, found.size());
}

// Finds GFD camera objects the same way cam_scan() does, then diffs a window around the aspect anchor between passes
// and logs only the words that changed. Read-only: it never writes guest memory (AGENTS.md rule 9), so it is safe to
// leave running while playing. NX_CAM_SCAN=1 diffs; NX_CAM_SCAN=2 also dumps the first sightings as hex.
constexpr int kCamWinBack = 0x200;  // before the aspect anchor (a view matrix may sit at anchor-0x190 or anchor-0x0CC)
constexpr int kCamWinFwd = 0x230;   // after it (window 0x430 = the object stride)
constexpr int kCamWinSize = kCamWinBack + kCamWinFwd;

struct CamProbeState {
    std::vector<uint32_t> prev;
    int sightings = 0;
};
std::mutex g_probe_lock;
std::map<uint64_t, CamProbeState> g_probes;
int g_probe_pass = 0;

bool cam_probe_on() {
    static const char* e = std::getenv("NX_CAM_SCAN");
    static const bool on = e && *e && e[0] != '0';
    return on;
}

// NX_HID_MARK=<int> (hle_hid.cpp) puts a distinctive value into the right stick. This scan looks for that value in
// guest memory near the camera objects: wherever it lands is a copy of the stick the game made, and the camera's own
// copy is the one a direct touch camera would have to overwrite. Read-only.

// ---- NX_CAM_ANGLE: list every angle-shaped word in the camera window, and say what happened to it ---------------
// Confirmed on 2026-12-03: the pairs (asp-376, asp-372) and (asp-244, asp-248) are unit-length sin/cos rows that move
// by exactly the angle the view turns (8.531 deg -> 2.000 deg measured). But writing them left the picture unchanged,
// so they are copies the renderer does not read. What tells a live field from a copy is what happens to it after we
// write: a copy keeps our value, a live field is rewritten by the game on its next update. That is the column this
// scan now prints.
void cam_angle_scan(const std::vector<CamSlot>& found) {
    static const char* e = std::getenv("NX_CAM_ANGLE");
    static const bool on = e && *e && e[0] != '0';
    static int pass = 0;
    static std::map<uint64_t, uint32_t> prev;
    if (!on) return;
    // No lock here: cam_probe already holds g_probe_lock (a second lock self-deadlocks, which is what once made this
    // whole scan look like it produced nothing).
    ++pass;
    const uint64_t heap_lo = kHeapBase, heap_hi = kHeapBase + heap_size();
    log("camangle pass %d: %zu objects", pass, found.size());
    std::map<uint64_t, uint32_t> now;
    for (size_t i = 0; i < std::min<size_t>(found.size(), 16); i++) {
        const uint64_t a = found[i].addr;
        if (a < heap_lo + kCamWinBack || a + kCamWinFwd > heap_hi) continue;
        for (int off = -kCamWinBack; off + 4 <= kCamWinFwd; off += 4) {
            const uint64_t at = a + off;
            const uint32_t u = *reinterpret_cast<const uint32_t*>(at);
            now[at] = u;
            const float f = bits_to_f32(u);
            if (!std::isfinite(f)) continue;
            const bool radian = (f > -7.0f && f < 7.0f) && std::fabs(f) > 1e-6f;
            const bool degrees = (f > -400.0f && f < 400.0f) && std::fabs(f) > 1.0f;
            if (!radian && !degrees) continue;
            auto it = prev.find(at);
            const char* fate = "new";
            if (it != prev.end()) fate = it->second == u ? "kept" : "REWRITTEN";
            if (pass == 1 || std::strcmp(fate, "kept") != 0)
                log("  camangle #%zu asp%+d  %.6g  (0x%08x)  %s", i, off, double(f), u, fate);
        }
    }
    prev.swap(now);
}

// ---- NX_CAM_WRITE: the confirm-by-writing step ----------------------------------------------------------------
// The angle scan proved the camera object holds its view basis at the aspect anchor minus 0x178 and 0x174: the pairs
// (asp-376, asp-372) and (asp-244, asp-248) are unit-length sin/cos rows, and they moved by exactly the angle the view
// turned (8.531 deg -> 2.000 deg, a 6.531 deg turn).
//
// This writes a rotation into one of those pairs and nothing else, which is how a candidate is confirmed: if the
// picture turns by the angle written, that pair is the camera's yaw and the touch camera has its write target.
//
// Safety (AGENTS.md 9.2): one offset, one value, off by default, and the near/far signature is re-checked first so a
// recycled heap slot is never written.
// ---- NX_CAM_TASK: reach the camera the way p5r-freecam does -- by the task's NAME -------------------------------
// p5r-freecam (xrd744-lib/src/fld/camera.rs) does not scan for angles or matrices:
//
//     GfdTask::<GfdAllocator, Self>::find_by_str_mut("field camera CTRL")
//         -> task.get_main_work_mut()     // the Camera struct: pitch, yaw, pitch_rad, eye_pos, ...
//
// and then writes those fields. The task's name is a GFD `Name`, which holds a POINTER to its text (Name::string), and
// that text lives in rodata at a fixed module offset. So the whole route is:
//
//   1. the string "field camera CTRL" is at main+0x15fb365 (verified in this build),
//   2. some heap object holds a pointer to it -- that is the task's Name.string,
//   3. from that pointer back 0x14 bytes is the Task (Name starts at Task+0x10, string at Name+0x04),
//   4. *(task + 0x44) is main_work: the Camera.
//
// This scans the heap for step 2 and reports what it finds, so the layout can be confirmed from real memory instead of
// trusting a computed offset.
void cam_task_scan() {
    static const char* e = std::getenv("NX_CAM_TASK");
    static const bool on = e && *e && e[0] != '0';
    static int done = 0;
    if (!on || done) return;
    done = 1;
    constexpr uint64_t kStrOff = 0x15fb365;  // "field camera CTRL" in nso_main.bin, verified
    const uint64_t str_addr = kModuleBase + kStrOff;
    log("camtask: looking for the text \"field camera CTRL\" in the heap (Name copies it, it does not point to rodata)");
    const uint64_t lo = kHeapBase, hi = kHeapBase + heap_size();
    const char needle[] = "field camera CTRL";
    const size_t nlen = sizeof(needle) - 1;
    int hits = 0;
    // Search 8 bytes at a time on the first character, which is how this stays quick over a large heap.
    for (uint64_t a = lo; a + nlen <= hi && hits < 8; a += 8) {
        bool maybe = false;
        for (int k = 0; k < 8; k++)
            if (reinterpret_cast<const char*>(a)[k] == 'f') maybe = true;
        if (!maybe) continue;
        for (int k = 0; k < 8; k++) {
            const uint64_t p = a + k;
            if (p + nlen > hi) break;
            if (reinterpret_cast<const char*>(p)[0] != 'f') continue;
            if (std::memcmp(reinterpret_cast<const void*>(p), needle, nlen) != 0) continue;
            hits++;
            log("camtask: text at %llx (main+%llx)", (unsigned long long)p, (unsigned long long)(p - kModuleBase));
            int owners = 0;
            for (uint64_t b = lo; b + 8 <= hi && owners < 4; b += 8) {
                if (*reinterpret_cast<const uint64_t*>(b) != p) continue;
                owners++;
                const uint64_t task = b - 0x14;
                const uint32_t* w = reinterpret_cast<const uint32_t*>(task);
                log("  owner ptr at %llx -> task %llx (main+%llx)", (unsigned long long)b, (unsigned long long)task,
                    (unsigned long long)(task - kModuleBase));
                log("    +0x00 status=%u flags=%d uprio=%u rprio=%u", w[0], int(w[1]), w[2], w[3]);
                log("    +0x10 name.flags=%u name.len=%d name.hash=%08x", w[4], int(w[6]), w[7]);
                const uint64_t mw = *reinterpret_cast<const uint64_t*>(task + 0x44);
                log("    +0x44 main_work=%llx (main+%llx)", (unsigned long long)mw,
                    (unsigned long long)(mw - kModuleBase));
            }
            if (owners == 0) log("  (no 8-byte pointer to it in the heap)");
        }
    }
    log("camtask: %d text hit(s)", hits);
    // If "field camera CTRL" is not in the heap at all, this build does not use that task name (it is the PC build's
    // name from p5r-freecam). List the printable task-like strings that ARE in the heap, so the Switch build's own
    // name for the field camera can be found instead of assumed.
    if (hits == 0) {
        log("camtask: listing camera/task-like strings found in the heap:");
        int shown = 0;
        for (uint64_t a = lo; a + 8 <= hi && shown < 60; a += 4) {
            const char* p = reinterpret_cast<const char*>(a);
            if (p[0] < 'A' || p[0] > 'z') continue;
            // A name is a run of printable characters, 4..40 long, NUL-terminated.
            int n = 0;
            while (n < 40 && p[n] >= 32 && p[n] < 127) n++;
            if (n < 4 || p[n] != 0) continue;
            char buf[41];
            std::memcpy(buf, p, n);
            buf[n] = 0;
            const bool interesting = std::strstr(buf, "camera") || std::strstr(buf, "Camera") ||
                                     std::strstr(buf, "CTRL") || std::strstr(buf, "fld_");
            if (!interesting) {
                a += n;  // skip this string's body
                continue;
            }
            log("  heap str %llx: \"%s\"", (unsigned long long)a, buf);
            shown++;
            a += n;
        }
    }
}
// ---- NX_CAM_FLD: find fld::camera::Camera from the GfdCamera we can already locate ----------------------------
// This is the route p5r-freecam actually uses, translated to this build. Its layout
// (xrd744-lib/src/fld/camera.rs, repr(C), pointer = 8 bytes on x86_64 and aarch64 alike) puts:
//
//     +0x050  camera: Option<NonNull<GfdCamera>>     <-- a POINTER to the object::camera::Camera
//     +0x174  pitch: f32
//     +0x178  yaw: f32
//     +0x17C  field18c: f32
//     +0x180  pitch_rad: f32                          <-- the field get_pitch() returns, i.e. the live one
//     +0x184  pitch_mark, +0x188 pitch_min, +0x18C pitch_max
//
// is_p5r_gfd_cam() already finds object::camera::Camera reliably (w[0] == 16/9, near/far/fovy in range, w[5] == 1).
// So instead of hunting for angle-shaped floats -- which is what every earlier attempt did, and which landed inside
// the view MATRIX (an output, recomputed from the angles every frame, which is why writing it changed nothing) -- we
// follow the pointer: scan the heap for a word equal to a known GfdCamera address, and that word minus 0x50 is the
// fld Camera. A pointer is a far stronger anchor than any float pattern.
//
// Every candidate is then checked against the field layout above, so a stray pointer cannot be mistaken for it:
//   pitch_rad must equal pitch * pi/180 (both are the same angle, stored twice)
//   pitch must lie inside [pitch_min, pitch_max]
//   fovy / now_fovy / default_fovy must agree (they are the same value in three states of an interpolation)
// Only a candidate passing all of these is reported, and the report includes the GfdCamera it points at so the pair
// can be confirmed against the aspect anchor we already trust.
void cam_fld_scan(const std::vector<CamSlot>& found) {
    static const char* e = std::getenv("NX_CAM_FLD");
    static const bool on = e && *e && e[0] != '0';
    static int passes = 0;
    if (!on || found.empty()) return;
    if (passes >= 8) return;  // a few passes are enough: the camera objects are stable once the field is loaded
    ++passes;
    const uint64_t lo = kHeapBase, hi = kHeapBase + heap_size();
    constexpr double kPi = 3.14159265358979323846;
    // The GfdCamera addresses this pass knows about (the aspect-anchor objects).
    std::vector<uint64_t> gfd;
    for (size_t i = 0; i < std::min<size_t>(found.size(), 32); i++) gfd.push_back(found[i].addr);
    log("camfld pass %d: %zu gfd cameras to look for", passes, gfd.size());
    int reported = 0;
    // Scan for 8-byte words equal to any of those addresses. One pass over the heap, 8 bytes at a time.
    for (uint64_t a = lo; a + 8 <= hi && reported < 12; a += 8) {
        const uint64_t v = *reinterpret_cast<const uint64_t*>(a);
        if (v < lo || v >= hi) continue;
        bool is_cam = false;
        for (uint64_t g : gfd)
            if (g == v) { is_cam = true; break; }
        if (!is_cam) continue;
        // a is the field holding the GfdCamera pointer. In fld Camera that field is at +0x50.
        const uint64_t fld = a - 0x50;
        if (fld < lo || fld + 0x200 > hi) continue;
        const float* f = reinterpret_cast<const float*>(fld);
        auto at = [&](int off) { return *reinterpret_cast<const float*>(fld + off); };
        const float pitch = at(0x174), yaw = at(0x178), pitch_rad = at(0x180);
        const float pmin = at(0x188), pmax = at(0x18C);
        const float fovy = at(0x128), now_fovy = at(0x130), def_fovy = at(0x138);
        (void)f;
        // Check 1: pitch and pitch_rad are the same angle in degrees and radians. This alone is near-impossible by
        // coincidence over the whole heap.
        const bool angle_ok = std::isfinite(pitch) && std::isfinite(pitch_rad) &&
                              std::fabs(pitch) < 720.0f && std::fabs(pitch_rad) < 13.0f &&
                              std::fabs(pitch * float(kPi) / 180.0f - pitch_rad) < 0.02f;
        // Check 2: pitch sits inside its own limits.
        const bool limits_ok = std::isfinite(pmin) && std::isfinite(pmax) && pmin <= pmax &&
                               std::fabs(pmin) < 720.0f && std::fabs(pmax) < 720.0f &&
                               pitch >= pmin - 0.5f && pitch <= pmax + 0.5f;
        // Check 3: the three fovy fields agree.
        const bool fovy_ok = std::isfinite(fovy) && std::isfinite(now_fovy) && std::isfinite(def_fovy) &&
                             fovy > 5.0f && fovy < 175.0f &&
                             std::fabs(fovy - now_fovy) < 5.0f && std::fabs(fovy - def_fovy) < 30.0f;
        // Check 4: yaw is a sane heading.
        const bool yaw_ok = std::isfinite(yaw) && std::fabs(yaw) < 13.0f;
        const int score = int(angle_ok) + int(limits_ok) + int(fovy_ok) + int(yaw_ok);
        if (score < 3) continue;
        reported++;
        log("  camfld CANDIDATE fld=%llx (main+%llx) -> gfd=%llx  score=%d", (unsigned long long)fld,
            (unsigned long long)(fld - kModuleBase), (unsigned long long)v, score);
        log("    pitch=%.6g yaw=%.6g field18c=%.6g pitch_rad=%.6g", double(pitch), double(yaw), double(at(0x17C)),
            double(pitch_rad));
        log("    pitch_min=%.6g pitch_max=%.6g  [%s]", double(pmin), double(pmax), limits_ok ? "in range" : "OUT");
        log("    fovy=%.6g now=%.6g default=%.6g  [%s]", double(fovy), double(now_fovy), double(def_fovy),
            fovy_ok ? "agree" : "differ");
        log("    deg->rad check: pitch*pi/180=%.6g vs pitch_rad=%.6g  [%s]", double(pitch * float(kPi) / 180.0f),
            double(pitch_rad), angle_ok ? "MATCH" : "no");
    }
    if (reported == 0)
        log("  camfld: no candidate passed 3 of 4 checks this pass (the fld camera may not be alive yet)");
}
// The method that finally works, and the one every freecam uses: do not write the camera's fields (the game rewrites
// them every frame from its own logic), and do not write the matrix after the draw (too late). Hook the function that
// STORES the view matrix, so our value is what the renderer reads.
//
// Disassembly of the getter/setter pair at main+0xfa9460 (verified 2026-12-02 in nso_main.bin):
//
//   0xfa9460  add x0, x0, #0x20     ; gfdCameraGetViewTransform: return &camera->view
//   0xfa9464  ret
//   0xfa9470  ldr w8, [x1]          ; gfdCameraSetViewTransform: copy 16 floats from x1
//             str w8, [x0, #0x20]  ;   into camera+0x20 (the view Mat4)
//
// opengfd's Camera layout agrees: Object is 0x20 bytes, then `view: Mat4` at +0x20, `projection: Mat4` at +0x60,
// and near/far/fovy/aspect at +0x1A0/+0x1A4/+0x1A8/+0x1AC -- which is why is_p5r_gfd_cam's w[-3..0] lands on those
// four floats (aspect - near = 0xC).
//
// So: hook the setter, let the game compute its matrix, then rotate the copy on its way in. The game's own camera
// logic keeps running (it decides position, collision, pitch limits); only the heading is ours. That is the same
// division of labour as BOTWRecompAndroid's rt_cam_stick, one layer later.
namespace {
constexpr uint64_t kSetViewTransform = 0xfa9470;  // module-relative, verified in this build
bool g_view_hook_on = false;
float g_view_yaw = 0.0f;      // radians, added to the game's own heading
uint64_t g_view_calls = 0;

void on_set_view_transform(CPU& c) {
    const uint64_t dst = c.x[0];  // camera object; the view matrix goes at +0x20
    const uint64_t src = c.x[1];  // the incoming Mat4
    if (g_view_yaw != 0.0f && dst >= kHeapBase && dst + 0x60 <= kHeapBase + heap_size()) {
        // Copy first (the game's own values), then rotate the horizontal basis about the camera's up axis.
        std::memcpy(reinterpret_cast<void*>(dst + 0x20), reinterpret_cast<const void*>(src), 64);
        auto* m = reinterpret_cast<float*>(dst + 0x20);
        const float cs = std::cos(g_view_yaw), sn = std::sin(g_view_yaw);
        // Row-major 4x4: rows 0..2 are the basis, column 3 is the translation. Rotating about Y mixes x and z.
        const float x0 = m[0], z0 = m[2];
        const float x1 = m[4], z1 = m[6];
        const float x2 = m[8], z2 = m[10];
        m[0] = cs * x0 + sn * z0;
        m[2] = -sn * x0 + cs * z0;
        m[4] = cs * x1 + sn * z1;
        m[6] = -sn * x1 + cs * z1;
        m[8] = cs * x2 + sn * z2;
        m[10] = -sn * x2 + cs * z2;
    }
    if (g_view_calls++ < 5)
        log("camhook: SetViewTransform #%llu dst=%llx src=%llx yaw=%.2f deg", (unsigned long long)g_view_calls,
            (unsigned long long)dst, (unsigned long long)src, double(g_view_yaw * 57.29577951308232));
}
}  // namespace

// NX_CAM_HOOK=1: install the SetViewTransform hook. It must go in on the very first present, not from the scan
// thread, because the setter runs every frame and the game is already drawing by the time a scan would finish.
void cam_install_view_hook() {
    static const char* e = std::getenv("NX_CAM_HOOK");
    static bool tried = false;
    if (tried || !e || !*e) return;
    tried = true;
    if (const char* y = std::getenv("NX_CAM_YAW")) g_view_yaw = float(std::atof(y) * 3.14159265358979323846 / 180.0);
    const uint64_t addr = kModuleBase + kSetViewTransform;
    const uint64_t orig = hook_function(addr, on_set_view_transform);
    g_view_hook_on = orig != 0;
    log("camhook: SetViewTransform at %llx (main+%llx): %s, yaw offset %.2f deg", (unsigned long long)addr,
        (unsigned long long)kSetViewTransform, g_view_hook_on ? "hooked" : "HOOK FAILED",
        double(g_view_yaw * 57.29577951308232));
}

// ---- NX_STICK_NO_ZOOM: the stick's up/down must not zoom the field camera -------------------------------
// P5R's field camera zooms on the d-pad's up and down (ZOOM IN / ZOOM OUT, the CRI key config's Z and X): the only
// place those two bits are read for it is the camera's fovy setter, main+0xf95b88 -> str s0,[x0,#0x1a8] (04_相机结构
// §3.7). The virtual stick reports kUp/kDown as well, so walking with the thumb rolled to a diagonal zoomed the view
// on every step.
//
// The game cannot tell the two apart (both leave read_pad as the same bit of NpadFullKeyState), so the decision is made
// here, on the input the setter is about to write: when this call is the one the stick's tilt caused, the write is
// skipped and the camera keeps its fovy. A press of the drawn d-pad buttons is not affected -- it still zooms.
//
// Read-only in the sense that matters: nothing but this one field is ever withheld, the game's own value is passed
// through whenever the source is a real press or nothing at all.
namespace {
constexpr uint64_t kSetFovy = 0xf95b88;  // main+0xf95b88: str s0,[x0,#0x1a8]; the fovy setter (04_相机结构 §3.7)
uint64_t g_set_fovy = 0;                 // the original, chained to with call(c, ...)
uint64_t g_fovy_calls = 0, g_fovy_skipped = 0;
float g_fovy_last = 0.0f;

void on_set_fovy(CPU& c) {
    const bool from_stick = plat::dpad_updown_source() == plat::DpadSource::kStick;
    const float v = c.v[0].f32[0];  // the value in s0
    if (from_stick) {
        // The stick only ever meant to walk: drop this zoom step and leave the camera's fovy alone.
        if (g_fovy_skipped++ < 5)
            log("fovyhook: skipped a stick-driven zoom (fovy %.2f -> %.2f kept)", double(g_fovy_last), double(v));
        return;
    }
    g_fovy_last = v;
    if (g_fovy_calls++ < 5) log("fovyhook: pass through fovy %.2f src=%d", double(v), int(plat::dpad_updown_source()));
    call(c, g_set_fovy);  // MUST chain: the setter writes the field and sets the object's dirty bit
}
}  // namespace

// NX_STICK_NO_ZOOM=1: the virtual stick's up/down stop zooming (platform_android_input.cpp records the source).
void cam_install_fovy_hook() {
    static const char* e = std::getenv("NX_STICK_NO_ZOOM");
    static bool tried = false;
    if (tried || !e || !*e || e[0] == '0') return;
    tried = true;
    const uint64_t addr = kModuleBase + kSetFovy;
    g_set_fovy = hook_function(addr, on_set_fovy);
    log("fovyhook: fovy setter at %llx (main+%llx): %s", (unsigned long long)addr, (unsigned long long)kSetFovy,
        g_set_fovy ? "hooked" : "HOOK FAILED");
}

// ---- NX_STICK_PROBE: the camera's heading, read out of the live view matrix each frame --------------------------
// WHY THIS HOOK, AND NOT main+0xfa9470: that one is named SetViewTransform in the archive, but the game never calls
// it (90 A#34: hooked, 0 hits in a whole run). The fovy setter main+0xf95b88 runs every frame and is handed the
// camera object in x0, so it is the reliable place to read the view matrix from.
//
// READ-ONLY: it computes a heading and logs it. It never writes to the camera, and it chains to the original with
// call(c, ...) exactly like on_set_fovy above.
//
// The heading is the same one 04 camera structure 5A.2 uses for camlive: yaw = atan2(basis_row2.x, basis_row2.z),
// pitch = asin(-basis_row2.y) -- the second basis row of the view matrix at +0x20 is the row pointing at the target.
//
// NX_STICK_PROBE_ANGLE=1 turns it on. It pairs with NX_STICK_PROBE in platform_android_input.cpp: that one drives
// the stick, this one reports what the picture did, so the degrees-per-frame rate falls out of the two logs.
namespace {
uint64_t g_angle_fovy_orig = 0;
uint64_t g_angle_calls = 0;
float g_angle_prev_yaw = 0.0f, g_angle_prev_pitch = 0.0f;
bool g_angle_have_prev = false;
uint64_t g_angle_prev_ts = 0;

void on_set_fovy_angle(CPU& c) {
    // Read BEFORE chaining: the object's matrix is what the previous frame produced, and the setter is about to
    // touch the fovy field only, so reading first keeps this frame's heading and the setter independent.
    //
    // ★ THE CAMERA IS IN x0.
    // Ghidra printed the signature as FUN_00f95b80(undefined4 param_1, long param_2) with the body
    // *(float*)(param_2 + 0x1a8) = param_1, which reads as "(fovy in w0, camera in x1)". The device disagrees:
    // the first call logged x0=501d27c0d0, x1=1 -- a heap address in x0 and a small integer in x1. And that
    // address is the render camera the archive already recorded (04 camera structure 5A.1: hook setter x0 =
    // 501d27c0d0, view matrix turns with the picture). So x0 is the camera object; the decompiler split one
    // register into two "parameters" because the float arrives in w0 and the pointer arrives in x0.
    const uint64_t obj = c.x[0];
    const uint64_t lo = kHeapBase, hi = kHeapBase + heap_size();
    // One line no matter what, the first time: "hook fired but the object failed the range test" and "hook never
    // fired" look identical in the log otherwise.
    {
        static bool said = false;
        if (!said) {
            said = true;
            log("angleprobe: first call, x0=%llx x1=%llx heap=[%llx,%llx) usable=%d", (unsigned long long)c.x[0],
                (unsigned long long)c.x[1], (unsigned long long)lo, (unsigned long long)hi,
                (obj >= lo && obj + 0x60 <= hi) ? 1 : 0);
        }
    }
    if (obj >= lo && obj + 0x60 <= hi) {
        const float* m = reinterpret_cast<const float*>(obj + 0x20);
        // Row 2 of the basis (m[8], m[9], m[10]) is the camera's forward axis in world space, negated.
        const float fx = m[8], fy = m[9], fz = m[10];
        const float len = std::sqrt(fx * fx + fy * fy + fz * fz);
        // Dump the matrix once: if this object is not the one carrying the view matrix, the axis length test below
        // silently rejects it and the probe looks dead -- exactly the failure mode that hid the x0/x1 mistake.
        {
            static bool dumped = false;
            if (!dumped) {
                dumped = true;
                log("angleprobe: matrix at +0x20 = [%.4f %.4f %.4f %.4f | %.4f %.4f %.4f %.4f | %.4f %.4f %.4f %.4f] axis_len=%.4f",
                    double(m[0]), double(m[1]), double(m[2]), double(m[3]), double(m[4]), double(m[5]), double(m[6]),
                    double(m[7]), double(m[8]), double(m[9]), double(m[10]), double(m[11]), double(len));
            }
        }
        if (len > 0.5f && std::isfinite(len)) {
            const float yaw = std::atan2(fx, fz) * 57.29577951308232f;
            const float pitch = std::asin(std::fmax(-1.0f, std::fmin(1.0f, -fy / len))) * 57.29577951308232f;
            const uint64_t now = plat::monotonic_ns();
            // NX_STICK_PROBE_ANGLE_EVERY=<n>: log one line every n calls (default 10). Set 1 to see every frame -- that is
            // what gives real per-frame degrees, but it fills the log fast.
            static uint64_t every = 0;
            if (every == 0) {
                const char* e = std::getenv("NX_STICK_PROBE_ANGLE_EVERY");
                every = e ? std::strtoull(e, nullptr, 0) : 10;
                if (every == 0) every = 10;
            }
            if (g_angle_calls++ % every == 0) {
                float dy = 0.0f, dp = 0.0f, dt = 0.0f;
                if (g_angle_have_prev) {
                    dy = yaw - g_angle_prev_yaw;
                    dp = pitch - g_angle_prev_pitch;
                    dt = float(double(now - g_angle_prev_ts) / 1e6);
                    // Unwrap so a crossing of +-180 does not read as a 360 degree jump.
                    if (dy > 180.0f) dy -= 360.0f;
                    if (dy < -180.0f) dy += 360.0f;
                }
                log("angleprobe: obj=%llx yaw=%.3f pitch=%.3f dyaw=%.4f dpitch=%.4f dt=%.1fms", (unsigned long long)obj,
                    double(yaw), double(pitch), double(dy), double(dp), double(dt));
                g_angle_prev_yaw = yaw;
                g_angle_prev_pitch = pitch;
                g_angle_prev_ts = now;
                g_angle_have_prev = true;
            }
        }
    }
    call(c, g_angle_fovy_orig);  // MUST chain: the setter writes fovy and marks the object dirty
}
}  // namespace

void cam_install_probe_angle() {
    static const char* e = std::getenv("NX_STICK_PROBE_ANGLE");
    static bool tried = false;
    if (tried || !e || !*e || e[0] == '0') return;
    tried = true;
    const uint64_t addr = kModuleBase + kSetFovy;
    g_angle_fovy_orig = hook_function(addr, on_set_fovy_angle);
    log("angleprobe: fovy setter at %llx (main+%llx): %s", (unsigned long long)addr, (unsigned long long)kSetFovy,
        g_angle_fovy_orig ? "hooked" : "HOOK FAILED");
}

// ---- NX_CAM_STATE: read the stick camera's own state fields, read-only -----------------------------------------
// WHY: main+0xa82014 is the function that turns the right stick into the camera (04 camera structure 5A.6). Its
// decompilation (private/p5r/ghidra_out/lookat/f_a82014.c) shows the shape:
//     +0x30C = fVar17 * fVar18   // THIS FRAME'S TURN, horizontal   (line 245)
//     +0x318 = fVar17 * fVar20   // THIS FRAME'S TURN, vertical     (line 246)
//     FUN_00a868c0(param_1, cam) // accumulate into the heading     (line 263)
//     FUN_00f95b80(+0x308, ...)  // hand the heading to the camera  (line 264)
//     FUN_00f958d0(...)          // rebuild the look-at            (line 266)
// That makes +0x30C the P5R counterpart of BOTW's rt_cam_stick answer: a per-frame DEGREE amount, not a tilt. The
// archive only recorded the tilt limits (81.0 / 65.0), never how those become degrees, so this reads the fields
// out while a scripted stick is held, and the rate falls out of the numbers.
//
// It is a READER: it chains to the original and only logs. NX_CAM_STATE=1 turns it on; NX_CAM_STATE_EVERY=<n>
// controls how often (default 10 frames).
//
// The camera block is param_2 -> *(param_2 + 0x48) on entry, taken from the decompilation's own first line.
namespace {
constexpr uint64_t kStickCamera = 0xa82014;
uint64_t g_cam_state_orig = 0;
uint64_t g_cam_state_calls = 0;

void on_stick_camera(CPU& c) {
    const uint64_t param_2 = c.x[1];
    const uint64_t lo = kHeapBase, hi = kHeapBase + heap_size();
    // Read the camera pointer BEFORE chaining. The decompilation's first statement is
    //     lVar15 = *(long *)(param_2 + 0x48);
    // and on 2026-12-09 the read was taken AFTER call(), where it came back 0 -- the object is either cleared or
    // the field only holds during the update. Reading on entry matches what the game itself sees.
    uint64_t cam = 0;
    if (param_2 >= lo && param_2 + 0x320 <= hi) cam = *reinterpret_cast<const uint64_t*>(param_2 + 0x48);
    call(c, g_cam_state_orig);  // MUST chain: this is the frame's whole camera update
    if (g_cam_state_calls < 8) {
        log("camstate raw #%llu: param_2=%llx heap=[%llx,%llx) cam(before)=%llx", (unsigned long long)g_cam_state_calls,
            (unsigned long long)param_2, (unsigned long long)lo, (unsigned long long)hi, (unsigned long long)cam);
    }
    // Dump the words around the entry pointer once, so the real camera field can be named by its shape rather than
    // guessed. On the 2026-12-09 run this line showed two heap pointers at +0x08 and +0x20 of a live map object.
    if (g_cam_state_calls == 3 && param_2 >= lo && param_2 + 0x60 <= hi) {
        const uint64_t* w = reinterpret_cast<const uint64_t*>(param_2);
        log("camstate dump param_2=%llx: %llx %llx %llx %llx | %llx %llx %llx %llx", (unsigned long long)param_2,
            (unsigned long long)w[0], (unsigned long long)w[1], (unsigned long long)w[2],
            (unsigned long long)w[3], (unsigned long long)w[4], (unsigned long long)w[5],
            (unsigned long long)w[6], (unsigned long long)w[7]);
    }
    // Walk the entry pointer's words and report every heap pointer found: that is the candidate list for the camera.
    if (g_cam_state_calls == 4 && param_2 >= lo && param_2 + 0xd0 <= hi) {
        const uint64_t* w = reinterpret_cast<const uint64_t*>(param_2);
        int n = 0;
        for (int i = 0; i < 24; i++) {
            const uint64_t v = w[i];
            if (v >= lo && v + 0x330 <= hi) {
                log("camstate hit: param_2+0x%02x -> %llx (heap object)", i * 8, (unsigned long long)v);
                n++;
            }
        }
        if (n == 0)
            log("camstate hit: none of param_2+0x00..0xb8 points into the heap (%llx)", (unsigned long long)param_2);
    }
    // Print +0x30C / +0x318 / +0x308 from every candidate base, so one run names which object owns the turn.
    if (g_cam_state_calls == 5 && param_2 >= lo && param_2 + 0x330 <= hi) {
        const uint64_t* w = reinterpret_cast<const uint64_t*>(param_2);
        auto try_base = [&](uint64_t base, const char* tag, int idx) {
            if (base < lo || base + 0x330 > hi) return;
            const float turn_h = *reinterpret_cast<const float*>(base + 0x30c);
            const float turn_v = *reinterpret_cast<const float*>(base + 0x318);
            const float yaw = *reinterpret_cast<const float*>(base + 0x308);
            log("camstate try %s[%d]=%llx: +30c=%.5f +318=%.5f +308=%.4f", tag, idx, (unsigned long long)base,
                double(turn_h), double(turn_v), double(yaw));
        };
        try_base(param_2, "param_2", 0);
        if (cam) try_base(cam, "cam48", 0);
        for (int i = 0; i < 24; i++) {
            const uint64_t v = w[i];
            if (v >= lo && v + 0x330 <= hi) try_base(v, "hit", i);
        }
    }
    // THE TURN FIELDS LIVE ON param_2 ITSELF.
    // On the 2026-12-09 run the stable call passed param_2 = 501ceb8e90 every frame, and its +0x30C read 0.00000
    // while no stick was pushed -- which is exactly what a "this frame's turn" field must do at rest. The
    // decompiler's (param_2 + 0x48) is not that block on this build (it read 0), so the fields are sampled here.
    // Sampling every `every`-th call is deliberate: the archive records that this function runs several times per
    // frame (90 A#52), and only a repeating read shows whether a value is per-frame or a stale leftover.
    //
    // RECORD ONLY NON-ZERO, on purpose. The first version logged every call and produced 2807 lines of
    // "fc=0.0 104=0.0 ..." that buried the one line that mattered. A stick at rest leaves these fields at zero, so
    // anything non-zero is either a live camera or the moment the player pushed -- exactly the two things worth
    // seeing. `NX_CAM_STATE_QUIET=<n>` still prints every n calls (default 0 = off), for a liveness check.
    if (param_2 >= lo && param_2 + 0x340 <= hi) {
        static uint64_t every = 0;
        if (every == 0) {
            const char* e = std::getenv("NX_CAM_STATE_EVERY");
            every = e ? std::strtoull(e, nullptr, 0) : 200;
            if (every == 0) every = 200;
        }
        auto at = [&](uint64_t off) { return double(*reinterpret_cast<const float*>(param_2 + off)); };
        const double v304 = at(0x304), v308 = at(0x308), v30c = at(0x30c);
        const double v310 = at(0x310), v314 = at(0x314), v318 = at(0x318);
        const bool nonzero = v304 != 0.0 || v308 != 0.0 || v30c != 0.0 || v310 != 0.0 || v314 != 0.0 || v318 != 0.0;
        if (nonzero) {
            log("camstate HOT base=%llx 230=%.4f 234=%.4f | 304=%.4f 308=%.4f 30c=%.5f 310=%.4f 314=%.4f 318=%.5f",
                (unsigned long long)param_2, at(0x230), at(0x234), v304, v308, v30c, v310, v314, v318);
        } else if (g_cam_state_calls % every == 0) {
            // Liveness only: proves the hook still fires while everything reads zero.
            log("camstate COLD base=%llx (all zero)", (unsigned long long)param_2);
        }
    }
    if (cam >= lo && cam + 0x320 <= hi) {
        static uint64_t every = 0;
        if (every == 0) {
            const char* e = std::getenv("NX_CAM_STATE_EVERY");
            every = e ? std::strtoull(e, nullptr, 0) : 10;
            if (every == 0) every = 10;
        }
        if (g_cam_state_calls % every == 0) {
            const float turn_h = *reinterpret_cast<const float*>(cam + 0x30c);
            const float turn_v = *reinterpret_cast<const float*>(cam + 0x318);
            const float yaw = *reinterpret_cast<const float*>(cam + 0x308);
            log("camstate: cam=%llx turn=(%.5f,%.5f) yaw=%.4f", (unsigned long long)cam, double(turn_h),
                double(turn_v), double(yaw));
        }
    }
    g_cam_state_calls++;
}
}  // namespace

void cam_install_state_probe() {
    static const char* e = std::getenv("NX_CAM_STATE");
    static bool tried = false;
    if (tried || !e || !*e || e[0] == '0') return;
    tried = true;
    const uint64_t addr = kModuleBase + kStickCamera;
    g_cam_state_orig = hook_function(addr, on_stick_camera);
    log("camstate: stick camera at %llx (main+%llx): %s", (unsigned long long)addr,
        (unsigned long long)kStickCamera, g_cam_state_orig ? "hooked" : "HOOK FAILED");
}

// ---- NX_CAM_ACC: the angle accumulator, FUN_00a868c0 -----------------------------------------------------------
// WHY THIS ONE AND NOT main+0xa82014: a82014 is ONE camera path. The archive lists another camera system (afca60,
// stride 0x290), the runs of 2026-12-09 returned idle pool slots half the time, and +0x30C is written six times in
// its decompilation, so the field means different things down different branches. FUN_00a868c0 is called by three
// camera functions (a82014, a82ca0, a83000) and holds the frame-time-normalised blend:
//     fVar5 = *(p2 + 0x104) + ((dt / 0.033333335) * fVar5 * fVar13) * (*(p2 + 0x10c) - *(p2 + 0x104));
// where 0.033333335 is 1/30 s. That shape -- base + rate x (target - base) -- is the "how far this frame turns"
// step, closer to a common entry than the stick reader itself.
//
// READ-ONLY: chains to the original, logs the candidate band, never writes.
// NX_CAM_ACC=1 turns it on; NX_CAM_ACC_EVERY=<n> sets the sampling (default 1 = every call).
namespace {
constexpr uint64_t kAngleAccum = 0xa868c0;
uint64_t g_acc_orig = 0;
uint64_t g_acc_calls = 0;

void on_angle_accum(CPU& c) {
    const uint64_t p2 = c.x[1];
    const uint64_t lo = kHeapBase, hi = kHeapBase + heap_size();
    const bool ok = p2 >= lo && p2 + 0x130 <= hi;
    call(c, g_acc_orig);  // MUST chain: this is the frame's camera blend
    if (!ok) return;
    static uint64_t every = 0;
    if (every == 0) {
        const char* e = std::getenv("NX_CAM_ACC_EVERY");
        every = e ? std::strtoull(e, nullptr, 0) : 1;
        if (every == 0) every = 1;
    }
    if (g_acc_calls % every == 0) {
        auto at = [&](uint64_t off) { return double(*reinterpret_cast<const float*>(p2 + off)); };
        log("camacc: p2=%llx fc=%.4f 104=%.4f 108=%.4f 10c=%.4f 110=%.4f 114=%.4f 118=%.4f 11c=%.4f 120=%.4f 124=%.4f",
            (unsigned long long)p2, at(0xfc), at(0x104), at(0x108), at(0x10c), at(0x110), at(0x114), at(0x118),
            at(0x11c), at(0x120), at(0x124));
    }
    g_acc_calls++;
}
}  // namespace

void cam_install_acc_probe() {
    static const char* e = std::getenv("NX_CAM_ACC");
    static bool tried = false;
    if (tried || !e || !*e || e[0] == '0') return;
    tried = true;
    const uint64_t addr = kModuleBase + kAngleAccum;
    g_acc_orig = hook_function(addr, on_angle_accum);
    log("camacc: angle accumulator at %llx (main+%llx): %s", (unsigned long long)addr,
        (unsigned long long)kAngleAccum, g_acc_orig ? "hooked" : "HOOK FAILED");
}




void cam_write_test(const std::vector<CamSlot>& found) {
    static const char* e = std::getenv("NX_CAM_WRITE");
    static const bool on = e && *e;
    static int done = 0;
    if (!on || done) return;
    if (found.empty()) return;
    // NX_CAM_WRITE="<yaw_deg>[:<pitch_deg>][@<index>]" -- index picks which camera object to write (default 0).
    // The REWRITTEN scan showed object #1 carries the live basis: (asp-184, asp-180) = (0.996194, 0.0871617) is
    // (cos 5 deg, sin 5 deg) and the game rewrites it every frame. #0's copies were the ones that did nothing.
    double yaw = 0, pitch = 0;
    int idx = 0;
    {
        char buf[128];
        std::snprintf(buf, sizeof buf, "%s", e);
        if (char* at = std::strchr(buf, '@')) {
            idx = std::atoi(at + 1);
            *at = 0;
        }
        if (std::sscanf(buf, "%lf:%lf", &yaw, &pitch) < 1) return;
    }
    if (idx < 0 || size_t(idx) >= found.size()) return;
    const uint64_t a = found[idx].addr;
    const uint64_t heap_lo = kHeapBase, heap_hi = kHeapBase + heap_size();
    if (a < heap_lo + kCamWinBack || a + kCamWinFwd > heap_hi) return;
    const uint32_t* w = reinterpret_cast<const uint32_t*>(a);
    if (!is_p5r_gfd_cam(w)) return;  // the slot still looks like this camera
    const double yr = yaw * 3.14159265358979323846 / 180.0;
    const double pr = pitch * 3.14159265358979323846 / 180.0;
    auto put = [](uint64_t at, float v) {
        uint32_t u;
        std::memcpy(&u, &v, 4);
        *reinterpret_cast<volatile uint32_t*>(at) = u;
    };
    log("camwrite: object #%d at %llx (main+%llx): yaw=%g deg pitch=%g deg", idx, (unsigned long long)a,
        (unsigned long long)(a - kModuleBase), yaw, pitch);
    // The two live basis rows, written together so the matrix stays a rotation:
    //   (asp-184, asp-180) = (cos, sin) of the yaw
    //   (asp-168, asp-164) = the mirrored row
    const float cy = float(std::cos(yr)), sy = float(std::sin(yr));
    put(a - 184, cy);
    put(a - 180, sy);
    put(a - 168, -cy);
    put(a - 164, sy);
    // The pitch pair, when one was given.
    if (pitch != 0) {
        put(a - 220, float(-std::cos(pr)));
        put(a - 212, float(std::sin(pr)));
        put(a - 204, float(std::cos(pr)));
        put(a - 196, float(std::sin(pr)));
    }
    done = 1;
    log("camwrite: wrote cos=%g sin=%g at asp-184/-180 (one shot)", double(cy), double(sy));
}
// ---- NX_CAM_LIVE: which of the pool's camera objects is actually in use ---------------------------------------
// The pool holds camera objects that exist before anything fills them in: their view matrix is all zeros. Writing
// to those does nothing (the renderer never reads them), which is why earlier attempts at "write the camera and look
// at the picture" kept reporting no change -- the target was an idle slot.
//
// A camera that is really rendering has a rotation basis in its view matrix: three rows of unit length, and a
// translation that is a plausible world position. That is the test this scan applies, and it reports the live one.
//
// Read-only.
void cam_live_scan(const std::vector<CamSlot>& found) {
    static const char* e = std::getenv("NX_CAM_LIVE");
    static const bool on = e && *e && e[0] != '0';
    if (!on) return;
    static int pass = 0;
    if (pass++ > 40) return;  // the live camera changes with the scene; a few passes are enough
    const uint64_t heap_lo = kHeapBase, heap_hi = kHeapBase + heap_size();
    log("camlive pass %d: %zu candidates", pass, found.size());
    for (size_t i = 0; i < std::min<size_t>(found.size(), 32); i++) {
        const uint64_t a = found[i].addr;
        if (a < heap_lo || a + 0x200 > heap_hi) continue;
        const uint32_t* w = reinterpret_cast<const uint32_t*>(a);
        if (!is_p5r_gfd_cam(w)) continue;
        const float* m = cam_view(a);
        auto rowlen = [&](int r) {
            const float* q = m + r * 4;
            return std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
        };
        const float l0 = rowlen(0), l1 = rowlen(1), l2 = rowlen(2);
        const bool basis = l0 > 0.5f && l0 < 1.5f && l1 > 0.5f && l1 < 1.5f && l2 > 0.5f && l2 < 1.5f;
        const float tx = m[3], ty = m[7], tz = m[11];
        const bool pos_ok = std::isfinite(tx) && std::isfinite(ty) && std::isfinite(tz) &&
                            std::fabs(tx) < 1e6f && std::fabs(ty) < 1e6f && std::fabs(tz) < 1e6f;
        log("  camlive #%zu %llx: rowlen=(%.3f,%.3f,%.3f) %s  t=(%.2f,%.2f,%.2f) %s", i, (unsigned long long)a,
            double(l0), double(l1), double(l2), basis ? "BASIS" : "empty", double(tx), double(ty), double(tz),
            pos_ok ? "pos-ok" : "pos-bad");
        if (basis && pos_ok) {
            log("  camlive #%zu IS LIVE: view =", i);
            for (int r = 0; r < 4; r++)
                log("    [% .4f % .4f % .4f % .4f]", double(m[r * 4]), double(m[r * 4 + 1]), double(m[r * 4 + 2]),
                    double(m[r * 4 + 3]));
            // A live view matrix carries the heading: atan2 of the basis rows is the yaw. This is the angle the direct
            // camera needs, read without knowing any field offset.
            const double yaw = std::atan2(double(m[8]), double(m[10])) * 57.29577951308232;
            log("  camlive #%zu yaw from basis = %.3f deg (atan2(m[8],m[10]))", i, yaw);
        }
    }
}
// ---- NX_CAM_MAT: the view matrix IS the camera, so no yaw offset is needed at all -----------------------------
// p5r-freecam never writes a yaw field. It reads the view matrix, converts it to Euler angles, then writes the
// matrix back every frame:
//
//     let inv = cam.get_view_transform().inverse();
//     (pan, pitch, roll) = inv.to_euler(EulerRot::YXZEx);
//     cam.set_view_transform(update_view_matrix());     // every frame
//
// That works on this build too, and it needs no field offset: main+0xfa9460 is "add x0, x0, #0x20; ret", so
// camera+0x20 is the view Mat4, and the camera object itself is already found by is_p5r_gfd_cam(). The angles are
// derived, not stored, so "which offset is yaw" stops being a question.
//
// This is a proof-of-concept for the direct camera: NX_CAM_MAT=<degrees> rotates the view about the world up axis
// by that many degrees, on every frame, by rewriting the matrix's basis rows. Yaw only (the horizontal basis rows
// are the only ones touched), so a turn cannot tilt the horizon.
//
// Read-write, off by default, one effect only. To confirm it: the picture must rotate, and stay rotated (if the game
// overwrote it, the next frame would snap back -- which is exactly the test for "does the game fight us").
float g_mat_yaw_deg = 0.0f;
void cam_mat_scan(const std::vector<CamSlot>& found) {
    static const char* e = std::getenv("NX_CAM_MAT");
    static const bool on = e && *e;
    if (!on) return;
    static bool init = false;
    if (!init) { init = true; g_mat_yaw_deg = float(std::atof(e)); }
    if (found.empty()) return;
    const uint64_t heap_lo = kHeapBase, heap_hi = kHeapBase + heap_size();
    constexpr double kPi = 3.14159265358979323846;
    const float rad = float(g_mat_yaw_deg * kPi / 180.0);
    const float cs = std::cos(rad), sn = std::sin(rad);
    int applied = 0, skipped_empty = 0;
    static int reports = 0;
    for (size_t i = 0; i < std::min<size_t>(found.size(), 16); i++) {
        const uint64_t a = found[i].addr;
        if (a < heap_lo || a + 0x200 > heap_hi) continue;
        const uint32_t* w = reinterpret_cast<const uint32_t*>(a);
        if (!is_p5r_gfd_cam(w)) continue;
        auto* m = cam_view_mut(a);
        // Only rotate a matrix that is actually a rotation basis. A camera object exists in the pool before the
        // scene fills it in, and rotating an all-zero matrix yields NaN, which then poisons the frame (the first run
        // logged "basis now (0,-0) (-nan,-nan)" for exactly this reason). A unit-length row is the test.
        const float len0 = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
        const float len1 = std::sqrt(m[4] * m[4] + m[5] * m[5] + m[6] * m[6]);
        const float len2 = std::sqrt(m[8] * m[8] + m[9] * m[9] + m[10] * m[10]);
        if (!(len0 > 0.5f && len0 < 1.5f) || !(len1 > 0.5f && len1 < 1.5f) || !(len2 > 0.5f && len2 < 1.5f)) {
            skipped_empty++;
            continue;
        }
        // Rotate about the world up axis by a FIXED angle each frame, not by an accumulating one: the game recomputes
        // the matrix from its own heading every frame, so this adds a constant offset to whatever the game produced.
        // (Accumulating was the flicker bug in NX_CAM_YAW_UNIFORM: the offset grew every frame and the view spun.)
        const float x0 = m[0], z0 = m[2];
        const float x1 = m[4], z1 = m[6];
        const float x2 = m[8], z2 = m[10];
        m[0] = cs * x0 + sn * z0;
        m[2] = -sn * x0 + cs * z0;
        m[4] = cs * x1 + sn * z1;
        m[6] = -sn * x1 + cs * z1;
        m[8] = cs * x2 + sn * z2;
        m[10] = -sn * x2 + cs * z2;
        if (reports < 3) {
            reports++;
            log("cammat: object %zu at %llx: rotated %.2f deg; basis now (%.4f,%.4f) (%.4f,%.4f) (%.4f,%.4f)", i,
                (unsigned long long)a, double(g_mat_yaw_deg), double(m[0]), double(m[2]), double(m[4]), double(m[6]),
                double(m[8]), double(m[10]));
        }
        applied++;
    }
    static int n = 0;
    if ((n++ % 120) == 0)
        log("cammat: applied to %d camera(s), %d skipped (empty basis) this frame", applied, skipped_empty);
}
// ---- NX_CAM_SNAP: a real Cheat-Engine pass, driven by a trigger file instead of a timer -----------------------
// Every earlier scan here ran on a 2-5 second timer. That cannot work for this job: the view keeps moving between
// passes, so every field changes and nothing can be told apart. Cheat Engine's whole method is a controlled
// A -> turn -> B comparison, and the rule that makes it work (rust-game-hacking-book, and the RPCS3 Ghost Recon
// writeup) is to turn ONE axis only.
//
// So this scan is driven by files, and the test driver controls the timing exactly:
//
//   <data>/camsnap_mark      touched -> take a snapshot of every camera window now, tag it with a label
//   <data>/camsnap_dump      touched -> compare the last two snapshots and write the result
//
// The driver sequence (no user needed):
//   1. touch camsnap_mark      (baseline, view still)
//   2. press file: 0:RRIGHT:2.0   (turn yaw only, no pitch)
//   3. touch camsnap_mark      (after)
//   4. touch camsnap_dump      -> the log lists, per offset, old -> new -> delta
//
// What makes a hit conclusive: turning yaw by ~90 degrees must move the field by 1.5708 (radians) or 90 (degrees).
// That number cannot be reached by coincidence, so the delta column is the answer, not "looks like an angle".
//
// Read-only. Nothing here writes guest memory.
struct CamSnap {
    std::string label;
    std::map<uint64_t, uint32_t> words;  // absolute address -> raw bits
    std::vector<std::pair<uint64_t, int>> anchors;  // anchor address + its index, for offset reporting
};
std::vector<CamSnap> g_snaps;

void cam_snap_scan(const std::vector<CamSlot>& found) {
    static const char* e = std::getenv("NX_CAM_SNAP");
    static const bool on = e && *e && e[0] != '0';
    if (!on) return;
    const uint64_t heap_lo = kHeapBase, heap_hi = kHeapBase + heap_size();
    const std::string mark = plat::data_root() + "/camsnap_mark";
    const std::string dump = plat::data_root() + "/camsnap_dump";
    static uint64_t last_mark = 0;
    // NX_CAM_NARROW=1: keep every snapshot and report the intersection (Cheat Engine's repeated narrowing) instead
    // of a single pair. Declared here because the snapshot buffer's bound depends on it.
    static const bool narrow = std::getenv("NX_CAM_NARROW") != nullptr;
    // A touched file is a new pass: compare its mtime against the last one consumed.
    std::error_code ec;
    const auto mt = std::filesystem::last_write_time(mark, ec);
    if (!ec) {
        const uint64_t stamp = uint64_t(mt.time_since_epoch().count());
        if (stamp != last_mark) {
            last_mark = stamp;
            CamSnap s;
            s.label = "snap" + std::to_string(g_snaps.size());
            for (size_t i = 0; i < std::min<size_t>(found.size(), 64); i++) {
                const uint64_t a = found[i].addr;
                if (a < heap_lo + kCamWinBack || a + kCamWinFwd > heap_hi) continue;
                s.anchors.push_back({a, int(i)});
                for (int off = -kCamWinBack; off + 4 <= kCamWinFwd; off += 4) {
                    const uint64_t at = a + off;
                    s.words[at] = *reinterpret_cast<const uint32_t*>(at);
                }
            }
            log("camsnap: took %s, %zu words over %zu anchors", s.label.c_str(), s.words.size(), s.anchors.size());
            g_snaps.push_back(std::move(s));
            // NX_CAM_NARROW keeps every snapshot (one intersection over the whole run); the two-snapshot path only
            // needs the last few. 4 is plenty for A->B, and too few for the Cheat-Engine loop.
            if (!narrow && g_snaps.size() > 4) g_snaps.erase(g_snaps.begin());
            if (narrow && g_snaps.size() > 24) g_snaps.erase(g_snaps.begin());
        }
    }
    // NX_CAM_NARROW=1 turns the intersection on; with it the dump reports the survivors instead of one pair.
    if (!narrow && std::filesystem::exists(dump, ec) && g_snaps.size() >= 2) {
        std::filesystem::remove(dump, ec);
        const CamSnap& a = g_snaps[g_snaps.size() - 2];
        const CamSnap& b = g_snaps[g_snaps.size() - 1];
        log("camsnap: === %s -> %s ===", a.label.c_str(), b.label.c_str());
        int printed = 0;
        for (const auto& [addr, nb] : b.words) {
            auto it = a.words.find(addr);
            if (it == a.words.end()) continue;
            const uint32_t ob = it->second;
            if (ob == nb) continue;
            const float of = bits_to_f32(ob), nf = bits_to_f32(nb);
            // Report the offset relative to the nearest anchor, which is how a field is named later.
            long best = 0;
            int best_idx = -1;
            for (const auto& [an, idx] : b.anchors)
                if (std::labs(long(addr) - long(an)) < std::labs(best) || best_idx < 0)
                    best = long(addr) - long(an), best_idx = idx;
            const float d = nf - of;
            // Flag the deltas that would settle it: a 90 degree yaw turn shows up as 1.5708 rad or 90 deg.
            const char* verdict = "";
            if (std::fabs(std::fabs(d) - 1.5708f) < 0.25f) verdict = "  <<< ~pi/2 RADIANS";
            else if (std::fabs(std::fabs(d) - 90.0f) < 12.0f) verdict = "  <<< ~90 DEGREES";
            log("  camsnap #%d asp%+ld  %.6g -> %.6g  delta=%+.6g%s", best_idx, best, double(of), double(nf), double(d),
                verdict);
            if (++printed >= 300) { log("  camsnap: (stopping at 300 changed words)"); break; }
        }
        if (printed == 0) log("  camsnap: nothing changed between the two snapshots");
    }
    // NX_CAM_NARROW: many rounds, keeping only the words that changed in EVERY consecutive pair.
    //
    // This is Cheat Engine's real loop (unknown value -> change it -> "changed value" -> change it back ->
    // "changed value"), not the two-snapshot version above. Two snapshots leave thousands of candidates that happen to
    // move on their own (timers, particles, animation clocks); the intersection over many rounds keeps only what
    // follows the view every single time. A camera that is turned back and forth also rules out anything that only
    // rises or only falls.
    //
    // NX_CAM_NARROW=1 turns the intersection on; with it the dump reports the survivors instead of one pair.
    if (narrow && std::filesystem::exists(dump, ec) && g_snaps.size() >= 2) {
        // Intersect the change sets of every consecutive pair kept in g_snaps.
        std::set<uint64_t> survivors;
        bool first = true;
        for (size_t k = 1; k < g_snaps.size(); k++) {
            const CamSnap& p0 = g_snaps[k - 1];
            const CamSnap& p1 = g_snaps[k];
            std::set<uint64_t> changed_now;
            for (const auto& [addr, nb] : p1.words) {
                auto it = p0.words.find(addr);
                if (it == p0.words.end()) continue;
                if (it->second != nb) changed_now.insert(addr);
            }
            if (first) { survivors = changed_now; first = false; }
            else {
                std::set<uint64_t> keep;
                for (uint64_t x : survivors)
                    if (changed_now.count(x)) keep.insert(x);
                survivors.swap(keep);
            }
            log("camsnap narrow: pair %zu/%zu changed %zu, survivors %zu", k, g_snaps.size() - 1, changed_now.size(),
                survivors.size());
        }
        // Name each survivor by its anchor and offset, and give the value now.
        const CamSnap& last = g_snaps.back();
        log("camsnap narrow: === %zu survivor(s) over %zu snapshots ===", survivors.size(), g_snaps.size());
        int shown = 0;
        for (uint64_t addr : survivors) {
            long best = 0;
            int best_idx = -1;
            for (const auto& [an, idx] : last.anchors)
                if (std::labs(long(addr) - long(an)) < std::labs(best) || best_idx < 0)
                    best = long(addr) - long(an), best_idx = idx;
            auto wit = last.words.find(addr);
            const uint32_t wv = wit != last.words.end() ? wit->second : 0u;
            const float v = bits_to_f32(wv);
            log("  narrow #%d asp%+ld  now=%.6g  (0x%08x)", best_idx, best, double(v), wv);
            if (++shown >= 120) { log("  narrow: (stopping at 120)"); break; }
        }
        if (survivors.empty()) log("  narrow: nothing survived -- no word changed in every pair");
        g_snaps.clear();
    }
}
// ---- NX_CAM_WRITEF: write one float at an exact object offset, and say what happened -------------------------
// The write watch (NX_CAM_WHO) named the camera object and its parameter block: main+0xf95b20..f95ba0 are the
// setters for +0x1A0 / +0x1A4 / +0x1A8 / +0x1AC / +0x1B0, each ending with "orr w8, w8, #1; str w8, [x0, #0x1B4]",
// so +0x1B4 is a dirty-flag word the renderer watches. +0x1B0 is fed through fmul 0.01 then sin/cos, which makes it
// an ANGLE in hundredths of a degree -- the first angle-shaped field inside the camera itself.
//
// This writes that field (or any other) once and reports before/after, so a candidate is settled by the picture and
// not by how the value looks:
//
//   NX_CAM_WRITEF=<offset_hex>:<float>[:<index>]      e.g.  1b0:45.0   1ac:2.4
//
// Safety (AGENTS.md 9.2): one offset, one value, off by default, and the object is re-checked with is_p5r_gfd_cam()
// immediately before the store so a recycled heap slot is never written.
void cam_writef(const std::vector<CamSlot>& found) {
    static const char* e = std::getenv("NX_CAM_WRITEF");
    static bool done = false;
    if (!e || !*e || done || found.empty()) return;
    int off = 0, idx = 0;
    float val = 0;
    char buf[128];
    std::snprintf(buf, sizeof buf, "%s", e);
    if (char* at = std::strchr(buf, '@')) { idx = std::atoi(at + 1); *at = 0; }
    if (std::sscanf(buf, "%x:%f", &off, &val) != 2) { log("camwritef: bad spec \"%s\"", e); done = true; return; }
    if (idx < 0 || size_t(idx) >= found.size()) { log("camwritef: index %d out of range (%zu)", idx, found.size()); return; }
    const uint64_t base = found[idx].addr;
    const uint64_t heap_lo = kHeapBase, heap_hi = kHeapBase + heap_size();
    if (base < heap_lo || base + 0x200 > heap_hi) { log("camwritef: base %llx outside the heap", (unsigned long long)base); return; }
    const uint32_t* w = reinterpret_cast<const uint32_t*>(base);
    if (!is_p5r_gfd_cam(w)) { log("camwritef: %llx is no longer a camera, not writing", (unsigned long long)base); return; }
    done = true;
    auto* p = reinterpret_cast<float*>(base + off);
    const float before = *p;
    log("camwritef: object %d at %llx (main+%llx)  offset +0x%x  %.6g -> %.6g", idx, (unsigned long long)base,
        (unsigned long long)(base - kModuleBase), off, double(before), double(val));
    *p = val;
    const float after = *p;
    log("camwritef: read back %.6g (%s)", double(after), after == val ? "written" : "NOT taken");
}
// ---- NX_CAM_WHO: Cheat Engine's "find out what writes to this address", on the camera windows ------------------
// This is the step that actually names a field. Everything before it looked at values (angle shapes, cos/sin pairs,
// changed words) and could not tell a live field from a copy. Here the page protection does the work: the camera
// window is mapped read-only, the game's own store faults, the signal context gives the faulting PC and registers,
// and the store instruction is decoded to read off (base register, displacement). That pair IS the answer:
// the displacement is the field's offset and the base is the structure.
//
// Setup: NX_WW_WHO=1 (write_watch.cpp) plus NX_CAM_WHO=1. Files drive it, like NX_CAM_SNAP:
//   <data>/camwho_arm    watch the current camera windows (re-arms on each touch)
//   <data>/camwho_report  log the stores seen, then disarm
//
// Safety: this only watches (page protection); it never writes guest memory. The write_watch path is already used in
// production for Wonder's glyph cache, and a store into a watched page is retried after the page is made writable, so
// the game does not crash -- but a watch costs a fault per page per store burst, so it is armed only on request.
void cam_who_scan(const std::vector<CamSlot>& found) {
    static const char* e = std::getenv("NX_CAM_WHO");
    static const bool on = e && *e && e[0] != '0';
    if (!on) return;
    const std::string arm = plat::data_root() + "/camwho_arm";
    const std::string rep = plat::data_root() + "/camwho_report";
    std::error_code ec;
    static uint64_t last_arm = 0;
    static std::vector<uint64_t> watched;
    const auto mt = std::filesystem::last_write_time(arm, ec);
    if (!ec) {
        const uint64_t stamp = uint64_t(mt.time_since_epoch().count());
        if (stamp != last_arm) {
            last_arm = stamp;
            for (uint64_t w : watched) plat::write_watch_remove(w);
            watched.clear();
            plat::write_watch_clear_who();
            const uint64_t lo = kHeapBase, hi = kHeapBase + heap_size();
            // NX_CAM_WHO_VIEW=1: watch ONLY the 64-byte view matrix (anchor-0x18C .. anchor-0x14C), not the whole
            // 0x430-byte window. Watching the window made the game freeze on 2026-12-03: every field in it changes
            // every frame, so each store became a fault plus an mprotect and the picture stopped. The matrix is
            // written once or twice a frame, which keeps the fault rate low enough to play through.
            static const bool view_only = std::getenv("NX_CAM_WHO_VIEW") != nullptr;
            for (size_t i = 0; i < std::min<size_t>(found.size(), 64); i++) {
                const uint64_t a = found[i].addr;
                if (a < lo + kCamWinBack || a + kCamWinFwd > hi) continue;
                // One watch per camera window. write_watch rounds to pages and allows 16 watches.
                const uint64_t base = view_only ? a + kViewFromAspect : a - kCamWinBack;
                const uint64_t size = view_only ? 64ull : uint64_t(kCamWinSize);
                if (plat::write_watch_add(base, size)) watched.push_back(base);
                if (watched.size() >= 8) break;
            }
            log("camwho: armed %zu range(s), %s", watched.size(), view_only ? "64 bytes (view matrix) each" : "a full window each");
        }
    }
    if (std::filesystem::exists(rep, ec)) {
        std::filesystem::remove(rep, ec);
        plat::WriteWho who[64];
        const size_t n = plat::write_watch_who(who, 64);
        log("camwho: === %zu distinct store site(s) ===", n);
        for (size_t k = 0; k < n; k++) {
            const plat::WriteWho& w = who[k];
            const uint64_t modoff = w.pc >= kModuleBase ? w.pc - kModuleBase : 0;
            log("  camwho pc=main+%llx  at=%llx  base=%llx  disp=+0x%x  size=%d  count=%u", (unsigned long long)modoff,
                (unsigned long long)w.at, (unsigned long long)w.base, uint32_t(w.disp), w.size, w.count);
        }
        for (uint64_t a : watched) plat::write_watch_remove(a);
        watched.clear();
        log("camwho: disarmed");
    }
}
// The method that actually finds a camera without symbols is not static disassembly, it is repeated scanning while
// the thing changes (Cheat Engine: unknown initial value -> turn the view -> "changed value" -> repeat; the RPCS3
// Ghost Recon writeup and the rust-game-hacking-book both describe exactly this, and the book adds the rule that
// matters here: turn ONLY horizontally for yaw, ONLY vertically for pitch).
//
// This runs on the device, inside the runtime, so no external process or debugger is needed:
//   NX_CAM_CE=init      record every candidate word in the window around each camera object
//   NX_CAM_CE=changed   keep the ones whose bits differ from the previous pass
//   NX_CAM_CE=increased / decreased   keep the ones that moved one way
//   NX_CAM_CE=unchanged keep the ones that did not move (removes everything that drifts by itself)
// Each pass logs the survivors as "<addr> <u32hex> <f32>", so the log itself is the CE result list and successive
// passes narrow it. Read-only: nothing here writes guest memory.
struct CeState {
    std::map<uint64_t, uint32_t> prev;
};
std::map<uint64_t, CeState> g_ce;

void cam_ce_scan(const std::vector<CamSlot>& found) {
    static const char* e = std::getenv("NX_CAM_CE");
    static const std::string mode = e ? e : "";
    static int pass = 0;
    if (mode.empty()) return;
    // No lock: called from cam_probe, which holds g_probe_lock already (a second lock would self-deadlock).
    ++pass;
    const uint64_t heap_lo = kHeapBase, heap_hi = kHeapBase + heap_size();
    // Candidates: the window around every camera anchor. That is where a camera's own numbers live (04_闂佺儵鏅涢幉鈥斥攦閳ь剛绱撴担瑙勫鞍--?--?).
    std::map<uint64_t, uint32_t> now;
    for (size_t i = 0; i < std::min<size_t>(found.size(), 64); i++) {
        const uint64_t a = found[i].addr;
        if (a < heap_lo + kCamWinBack || a + kCamWinFwd > heap_hi) continue;
        const uint64_t base = a - kCamWinBack;
        for (int off = 0; off + 4 <= kCamWinSize; off += 4) {
            const uint32_t v = *reinterpret_cast<const uint32_t*>(base + off);
            const float f = bits_to_f32(v);
            if (!std::isfinite(f)) continue;
            if (std::fabs(f) > 1e7f) continue;  // pointers and packed data are not angles
            now[base + off] = v;
        }
    }
    // Filter against the previous pass.
    std::map<uint64_t, uint32_t> keep;
    if (mode == "init" || g_ce[0].prev.empty()) {
        keep = now;
    } else {
        const auto& prev = g_ce[0].prev;
        for (const auto& [addr, v] : now) {
            auto it = prev.find(addr);
            if (it == prev.end()) continue;
            const uint32_t o = it->second;
            if (mode == "changed" && v == o) continue;
            if (mode == "unchanged" && v != o) continue;
            if (mode == "increased" && !(bits_to_f32(v) > bits_to_f32(o))) continue;
            if (mode == "decreased" && !(bits_to_f32(v) < bits_to_f32(o))) continue;
            keep[addr] = v;
        }
    }
    g_ce[0].prev = std::move(now);
    log("camce pass %d %s: %zu words, %zu emitted", pass, mode.c_str(), g_ce[0].prev.size(), keep.size());
    int n = 0;
    for (const auto& [addr, v] : keep) {
        if (n++ >= 400) break;  // a pass is bounded so the log stays readable
        log("  camce %llx %08x %.6g", (unsigned long long)addr, v, double(bits_to_f32(v)));
    }
}

// ---- NX_CAM_HWBP: hardware watchpoints on the camera's angle fields (perf_event_open) ---------------------------
// The page-protection route (NX_CAM_WHO) cannot watch a camera object: mprotect covers whole 4 KB pages, every field
// in that page changes every frame, and the fault rate stalls the game (measured twice: 60 fps -> 0 fps). A hardware
// watchpoint traps only on the watched address, costs the game nothing, and gives the exact store instruction.
//
// This is the same thing Cheat Engine does with x86 debug registers; perf_event_open is Linux's interface to the same
// hardware, and this device allows it (perf_event_paranoid -1, CONFIG_HAVE_HW_BREAKPOINT=y).
//
// File driven, like the other probes: touch <data>/hwbp_arm to arm on the current camera anchors, <data>/hwbp_report
// to log what has trapped since. NX_CAM_HWBP_OFF=<hex> watches one specific object offset instead (e.g. 10c).
// ---- NX_CAM_YAWPAIR: rotate the camera's yaw by rewriting its sin/cos pair ------------------------------------
// Found by the SNAP A/B comparison on 2026-12-03 (a real Cheat-Engine pass: still view -> turn one axis -> compare):
//
//   asp-20  -0.999388 -> -0.162781    (cos of the yaw)
//   asp-28  -0.000089 -> -0.986134    (sin of the yaw)
//   asp-24  -0.034989 -> -0.032732    (a third, nearly constant component)
//
// Both snapshots have |(asp-20, asp-24, asp-28)| = 1.0000 exactly, and atan2(asp-28, asp-20) moves 80.62 degrees
// between them -- the angle the view was turned. A stray field cannot hold a unit-length triple that rotates by the
// turn angle, so these three words ARE the camera's heading.
//
// Every earlier write went the wrong way: the view matrix at anchor+0x20 is the RESULT (the game recomputes it), and
// +0x10C / +0xC0 are copies. This one is upstream of the matrix.
//
// The rotation is about the axis the three components span, applied to the CURRENT values each frame, so it adds a
// fixed offset to whatever the game produced rather than accumulating. Absolute, from the game's own numbers.
//
// <data>/yawpair_arm / yawpair_rep drive it; NX_CAM_YAWPAIR_DEG sets the angle. Read-write, off by default.
void cam_yawpair_scan(const std::vector<CamSlot>& found) {
    static const char* e = std::getenv("NX_CAM_YAWPAIR");
    static const bool on = e && *e && e[0] != '0';
    if (!on) return;
    const std::string arm = plat::data_root() + "/yawpair_arm";
    const std::string rep = plat::data_root() + "/yawpair_rep";
    std::error_code ec;
    static uint64_t last_arm = 0;
    static bool armed = false;
    const auto mt = std::filesystem::last_write_time(arm, ec);
    if (!ec) {
        const uint64_t stamp = uint64_t(mt.time_since_epoch().count());
        if (stamp != last_arm) {
            last_arm = stamp;
            armed = true;
            log("camyawpair: armed (offset per pass follows NX_CAM_YAWPAIR_DEG)");
        }
    }
    if (std::filesystem::exists(rep, ec)) {
        std::filesystem::remove(rep, ec);
        armed = false;
        log("camyawpair: disarmed");
    }
    if (!armed || found.empty()) return;
    // The offset is applied to the game's current value each pass, so a still view stays put: this is an absolute
    // rotation of the pair the game just wrote, not a running addition.
    static const float deg = [] {
        const char* d = std::getenv("NX_CAM_YAWPAIR_DEG");
        return d && *d ? float(std::atof(d)) : 20.0f;
    }();
    const float rad = deg * 3.14159265358979323846f / 180.0f;
    const float cs = std::cos(rad), sn = std::sin(rad);
    const uint64_t heap_lo = kHeapBase, heap_hi = kHeapBase + heap_size();
    int done = 0;
    for (size_t i = 0; i < std::min<size_t>(found.size(), 8); i++) {
        const uint64_t a = found[i].addr;
        if (a < heap_lo + 0x40 || a + 0x40 > heap_hi) continue;
        auto* c = reinterpret_cast<float*>(a - 20);   // asp-20
        auto* s = reinterpret_cast<float*>(a - 28);   // asp-28
        const float cv = *c, sv = *s;
        // Only a unit pair: a pooled slot that has not been filled holds zeros, and rotating those yields NaN.
        const float len = std::sqrt(cv * cv + sv * sv);
        if (!(len > 0.9f && len < 1.1f)) continue;
        *c = cs * cv - sn * sv;   // rotate the pair about the yaw axis
        *s = sn * cv + cs * sv;
        if (done < 2) {
            const float nlen = std::sqrt(*c * *c + *s * *s);
            log("camyawpair: anchor %zu  (cos,sin)=(%.4f,%.4f) -> (%.4f,%.4f)  yaw %+.1f -> %+.1f deg  |v|=%.4f",
                i, double(cv), double(sv), double(*c), double(*s),
                double(std::atan2(sv, cv) * 57.29577951308232f),
                double(std::atan2(*s, *c) * 57.29577951308232f), double(nlen));
        }
        done++;
    }
    static int n = 0;
    if ((n++ % 60) == 0) log("camyawpair: rotated %d of %zu camera(s) by %.1f deg", done, found.size(), double(deg));
}

// ---- NX_CAM_ROTATE: rotate selected basis triples, bisecting which one is the live camera ----------------------
// The narrowing run of 2026-12-03 (NX_CAM_NARROW, 12 snapshots, turning the view right then left six times) left 52
// words that change on EVERY turn. Grouped by anchor offset they are seven unit-length triples plus a few position
// floats:
//
//   idx 0: asp-252, asp-248, asp-244   (+0.102, +0.032, +0.994)  |v|=1
//   idx 1: asp-236, asp-232, asp-228   (-0.102, -0.032, -0.994)  |v|=1   (the mirror of 0)
//   idx 2: asp-220, asp-216, asp-212   (-0.700, +0.020, +0.713)  |v|=1
//   idx 3: asp-204, asp-200, asp-196   (+0.831, +0.020, +0.556)  |v|=1
//   idx 4: asp-188, asp-184, asp-180   (+0.040, +0.919, +0.391)  |v|=1
//   idx 5: asp-172, asp-168, asp-164   (+0.046, -0.892, +0.449)  |v|=1
//   idx 6: asp- 28, asp- 24, asp- -20  (-0.102, -0.032, -0.994)  |v|=1   (a copy of 1)
//
// A triple whose length is exactly 1 and that turns with the view is a row of a rotation matrix. Only ONE of these
// groups is the camera the renderer reads; the rest are copies. Rotating all of them at once answers "is any of them
// live" in one run, and then a bit mask bisects which.
//
// The mask is read from <data>/rot_mask as hex, EVERY pass, so a test is a file write: no restart between bisect
// steps. Bit i = rotate triple i. <data>/rot_off disables it (and restores by re-rotating with the opposite sign,
// because the game does not rewrite these every frame -- see below).
//
// A fixed rotation of the CURRENT value, applied each pass: if the game recomputes the group every frame the offset
// is a constant lean; if it does not, the lean accumulates, which is itself the signal that this group is a copy.
void cam_rotate_scan(const std::vector<CamSlot>& found) {
    static const char* e = std::getenv("NX_CAM_ROTATE");
    static const bool on = e && *e && e[0] != '0';
    if (!on) return;
    // The seven triples, relative to the aspect anchor.
    static const int kTriples[7][3] = {
        {-252, -248, -244}, {-236, -232, -228}, {-220, -216, -212}, {-204, -200, -196},
        {-188, -184, -180}, {-172, -168, -164}, {-28, -24, -20},
    };
    const std::string maskf = plat::data_root() + "/rot_mask";
    std::error_code mec;
    uint32_t mask = 0;
    {
        std::ifstream f(maskf);
        if (f) {
            std::string s;
            std::getline(f, s);
            mask = uint32_t(std::strtoul(s.c_str(), nullptr, 16));
        }
    }
    static const float deg = [] {
        const char* d = std::getenv("NX_CAM_ROTATE_DEG");
        return d && *d ? float(std::atof(d)) : 25.0f;
    }();
    static uint32_t last_mask = 0xffffffffu;
    if (mask != last_mask) {
        last_mask = mask;
        log("camrotate: mask 0x%02x (triples 0..6 selected by bit), %.1f deg each pass", mask, double(deg));
    }
    if (!mask || found.empty()) return;
    const float rad = deg * 3.14159265358979323846f / 180.0f;
    const float cs = std::cos(rad), sn = std::sin(rad);
    const uint64_t heap_lo = kHeapBase, heap_hi = kHeapBase + heap_size();
    int cam_done = 0, tri_done = 0;
    for (size_t i = 0; i < std::min<size_t>(found.size(), 8); i++) {
        const uint64_t a = found[i].addr;
        if (a < heap_lo + 0x120 || a + 0x40 > heap_hi) continue;
        bool any = false;
        for (int t = 0; t < 7; t++) {
            if (!(mask & (1u << t))) continue;
            auto* v = reinterpret_cast<float*>(uint64_t(int64_t(a) + kTriples[t][0]));
            const float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (!(len > 0.9f && len < 1.1f)) continue;  // only a real basis row
            const float x = v[0], z = v[2];
            v[0] = cs * x + sn * z;
            v[2] = -sn * x + cs * z;
            any = true;
            tri_done++;
        }
        if (any) cam_done++;
    }
    static int n = 0;
    if ((n++ % 60) == 0)
        log("camrotate: rotated %d triple(s) over %d camera(s) this pass", tri_done, cam_done);
}

void cam_hwbp_scan(const std::vector<CamSlot>& found) {
    static const char* e = std::getenv("NX_CAM_HWBP");
    static const bool on = e && *e && e[0] != '0';
    // One line the first time it is reached, so a scan that never runs can be told from one that runs and finds
    // nothing. Without it a missing switch and a silent function look identical in the log.
    static bool said = false;
    if (!said) {
        said = true;
        log("camhwbp: reached (on=%d, can_arm=%d, %zu anchors)", int(on), plat::hw_bp_slots(), found.size());
    }
    if (!on) return;
    const std::string arm = plat::data_root() + "/hwbp_arm";
    const std::string rep = plat::data_root() + "/hwbp_report";
    std::error_code ec;
    static uint64_t last_arm = 0;
    static int slots[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
    static uint64_t watched[8] = {0};
    static int n_watched = 0;
    const auto mt = std::filesystem::last_write_time(arm, ec);
    // Say what the file check sees, once per distinct state: a trigger that never fires is otherwise invisible.
    {
        static int last_state = -1;
        const int state = ec ? 0 : 1;
        if (state != last_state) {
            last_state = state;
            if (ec) log("camhwbp: %s not present yet (%s)", arm.c_str(), ec.message().c_str());
            else log("camhwbp: %s present, waiting for a new stamp", arm.c_str());
        }
    }
    if (!ec) {
        const uint64_t stamp = uint64_t(mt.time_since_epoch().count());
        if (stamp != last_arm) {
            last_arm = stamp;
            for (int k = 0; k < n_watched; k++)
                if (slots[k] >= 0) plat::hw_bp_disarm(slots[k]);
            n_watched = 0;
            const uint64_t lo = kHeapBase, hi = kHeapBase + heap_size();
            // NX_CAM_HWBP_OFF: one offset relative to the anchor (hex, default 0x10C = the yaw field that correlated
            // with the view on 2026-12-03). One 4-byte watch per camera, up to the 4 slots the hardware has.
            static const int off = [] {
                const char* o = std::getenv("NX_CAM_HWBP_OFF");
                return o && *o ? int(std::strtol(o, nullptr, 16)) : 0x10C;
            }();
            for (size_t i = 0; i < std::min<size_t>(found.size(), 8) && n_watched < plat::hw_bp_slots(); i++) {
                const uint64_t a = found[i].addr;
                const uint64_t at = uint64_t(int64_t(a) + off);
                if (at < lo || at + 4 > hi) continue;
                const int s = plat::hw_bp_arm(at, 4);
                if (s < 0) { log("camhwbp: arm %llx failed (%d)", (unsigned long long)at, s); continue; }
                slots[n_watched] = s;
                watched[n_watched] = at;
                n_watched++;
                log("camhwbp: watching camera %zu at %llx (anchor+0x%x)", i, (unsigned long long)at, off);
            }
            log("camhwbp: armed %d watchpoint(s) of %d slots", n_watched, plat::hw_bp_slots());
        }
    }
    if (std::filesystem::exists(rep, ec)) {
        std::filesystem::remove(rep, ec);
        for (int k = 0; k < n_watched; k++) {
            plat::HwBpSample s[32];
            const int n = plat::hw_bp_read(slots[k], s, 32);
            log("camhwbp: %llx -> %d trap(s)", (unsigned long long)watched[k], n);
            for (int j = 0; j < n; j++)
                log("  camhwbp store pc=main+%llx tid=%u", (unsigned long long)(s[j].ip >= kModuleBase ? s[j].ip - kModuleBase : s[j].ip), s[j].tid);
            plat::hw_bp_disarm(slots[k]);
            slots[k] = -1;
        }
        n_watched = 0;
        log("camhwbp: disarmed");
    }
}

void cam_mark_scan() {
    static const char* mk = std::getenv("NX_HID_MARK");
    static const bool on = mk && *mk;
    // NX_HID_MARK=<rx>[,<ry>]: the same two values hle_hid.cpp writes into the pad. Parsed the same way so the scan
    // and the injection always agree.
    static const int32_t want = on ? int32_t(std::strtol(mk, nullptr, 0)) : 0;
    static const int32_t want_y =
        on ? (std::strchr(mk, ',') ? int32_t(std::strtol(std::strchr(mk, ',') + 1, nullptr, 0)) : want) : 0;
    static int scans = 0;
    if (!on || !cam_probe_on()) return;
    // Scan on a trigger FILE (<data>/markscan_arm), not on a pass number. The mark scan has to run when the game is
    // really in its 3D scene and has read the pad with the mark in place; a pass number cannot know that, and a scan
    // taken during loading enumerates coincidences (40 hits of the raw int, none of the normalised float, all next to
    // unrelated words). Touch the file and the next pass scans. NX_HID_MARK_SCAN_AFTER=<pass> keeps the old timed
    // behaviour for unattended runs.
    static const int after = [] {
        const char* e = std::getenv("NX_HID_MARK_SCAN_AFTER");
        return e && *e ? std::atoi(e) : -1;   // -1: file-driven only
    }();
    static uint64_t last_arm = 0;
    bool armed_now = false;
    if (after >= 0) {
        armed_now = g_probe_pass >= after && scans == 0;
    } else {
        const std::string arm = plat::data_root() + "/markscan_arm";
        std::error_code aec;
        const auto mt = std::filesystem::last_write_time(arm, aec);
        if (!aec) {
            const uint64_t stamp = uint64_t(mt.time_since_epoch().count());
            if (stamp != last_arm) { last_arm = stamp; armed_now = true; }
        }
    }
    // NX_HID_MARK_TRACE: say what each pass sees, so a scan that never fires can be told from one that fires and finds
    // nothing. Without it a silent cam_mark_scan is indistinguishable from a cam_probe that never runs.
    static const bool trace = std::getenv("NX_HID_MARK_TRACE") != nullptr;
    if (trace) {
        const std::string arm = plat::data_root() + "/markscan_arm";
        std::error_code tec;
        const auto mt = std::filesystem::last_write_time(arm, tec);
        log("mark trace: pass=%d armed=%d scans=%d arm_exists=%d arm_stamp=%llu last=%llu", g_probe_pass,
            int(armed_now), scans, int(!tec), tec ? 0ull : (unsigned long long)uint64_t(mt.time_since_epoch().count()),
            (unsigned long long)last_arm);
    }
    if (!armed_now || scans >= 4) return;
    ++scans;
    const uint64_t lo = kHeapBase, hi = kHeapBase + heap_size();
    // The game does not keep the raw int (a scan for 195936478 found nothing), so it is normalised first: look for the
    // float the mark becomes, at both 1/32767 and 1/32768, and for a plain conversion to float.
    const float as_f = float(want);
    const float as_n1 = float(want) / 32767.0f;
    const float as_n2 = float(want) / 32768.0f;
    uint32_t bits[4];
    std::memcpy(&bits[0], &as_f, 4);
    std::memcpy(&bits[1], &as_n1, 4);
    std::memcpy(&bits[2], &as_n2, 4);
    std::memcpy(&bits[3], &want, 4);  // some code does store the raw int
    log("mark scan %d (pass %d): looking for rx=%d ry=%d  int %d / floats %.6g %.6g %.6g", scans, g_probe_pass,
        want, want_y, want, double(as_f), double(as_n1), double(as_n2));
    int hits = 0;
    // Both regions: the pad state the game keeps may live in the module's own data/bss rather than on the heap.
    struct Region {
        uint64_t lo, hi;
        const char* name;
    } regions[2] = {{lo, hi, "heap"}, {kModuleBase + 0x18b9000, kModuleBase + 0x2327000, "bss"}};
    for (const Region& r : regions) {
        if (r.lo >= r.hi) continue;
        int in_region = 0;
        for (uint64_t a = r.lo; a + 8 <= r.hi && hits < 40; a += 4) {
            const uint32_t v = *reinterpret_cast<const uint32_t*>(a);
            int which = -1;
            for (int k = 0; k < 4; k++)
                if (v == bits[k]) which = k;
            if (which < 0) continue;
            // A camera's copy holds both axes next to each other: report whether the neighbouring word is the other
            // axis, which is the strongest signal that this is the pad state rather than a stray constant.
            const int32_t nb = int32_t(*reinterpret_cast<const uint32_t*>(a + 4));
            const int32_t pb = int32_t(*reinterpret_cast<const uint32_t*>(a - 4));
            log("mark hit %llx (%s, main+%llx): form %d  prev=%d next=%d", (unsigned long long)a, r.name,
                (unsigned long long)(a - kModuleBase), which, pb, nb);
            hits++;
            in_region++;
        }
        log("mark scan %d: %s -> %d hits", scans, r.name, in_region);
    }
    log("mark scan %d: %d hits total", scans, hits);
}

// NX_CAM_WATCH=<guest hex addr>: log the floats around that address each pass. It is how a candidate found by the
// mark scan gets confirmed: if the words move when the view turns, that is the camera's own copy of the input.
void cam_watch() {
    static const char* wa = std::getenv("NX_CAM_WATCH");
    static const uint64_t watch = wa ? std::strtoull(wa, nullptr, 16) : 0;
    if (!watch || !cam_probe_on()) return;
    const uint64_t w = watch;
    const uint32_t b0 = *reinterpret_cast<const uint32_t*>(w - 8);
    const uint32_t b1 = *reinterpret_cast<const uint32_t*>(w - 4);
    const uint32_t b2 = *reinterpret_cast<const uint32_t*>(w);
    const uint32_t b3 = *reinterpret_cast<const uint32_t*>(w + 4);
    log("camwatch %llx: %.4g %.4g [%.4g] %.4g  | %08x %08x %08x %08x", (unsigned long long)w,
        double(bits_to_f32(b0)), double(bits_to_f32(b1)), double(bits_to_f32(b2)), double(bits_to_f32(b3)), b0, b1, b2,
        b3);
}

void cam_probe(const std::vector<CamSlot>& found) {
    if (!cam_probe_on()) return;
    static const char* e = std::getenv("NX_CAM_SCAN");
    const bool hex = e && e[0] >= '2';
    std::lock_guard lk(g_probe_lock);
    ++g_probe_pass;
    // NX_CAM_SNAP=<n>: every n-th pass, dump every object's window as hex + floats. Lets a run take a "before" and an
    // "after" picture around a deliberate camera turn, instead of relying on the drift between periodic passes.
    static const char* se = std::getenv("NX_CAM_SNAP");
    static const uint64_t snap_every = se ? std::strtoull(se, nullptr, 10) : 0;
    const bool snap = snap_every && (g_probe_pass % int(snap_every)) == 0;
    if (snap) log("camprobe SNAP pass %d: %zu objects", g_probe_pass, found.size());
    const uint64_t heap_lo = kHeapBase, heap_hi = kHeapBase + heap_size();
    const size_t n = std::min<size_t>(found.size(), 64);
    int active = -1, active_changed = 0;
    for (size_t i = 0; i < n; i++) {
        const uint64_t a = found[i].addr;
        if (a < heap_lo + kCamWinBack || a + kCamWinFwd > heap_hi) continue;
        const uint64_t base = a - kCamWinBack;
        std::vector<uint32_t> cur(size_t(kCamWinSize) / 4);
        std::memcpy(cur.data(), reinterpret_cast<const void*>(base), size_t(kCamWinSize));
        CamProbeState& p = g_probes[a];
        if (snap) {
            // One row per 4 words: offset relative to the aspect anchor, raw hex, and the same words as floats.
            const uint32_t* w = reinterpret_cast<const uint32_t*>(a);
            log("camprobe snap #%zu %llx (main+%llx) near=%g far=%g fovy=%g aspect=%g", i, (unsigned long long)base,
                (unsigned long long)(base - kModuleBase), double(bits_to_f32(w[-3])), double(bits_to_f32(w[-2])),
                double(bits_to_f32(w[-1])), double(bits_to_f32(w[0])));
            // Two candidate camera bases, so the snapshot says which one the object really starts at:
            //   A) opengfd's layout: view at Camera+0x00 and aspect at Camera+0x190  -> anchor - 0x190
            //   B) a compact layout: view matrix ending at the anchor              -> anchor - 0xFC .. anchor - 0xC0
            for (int r = 0; r + 16 <= kCamWinSize; r += 16) {
                const uint32_t* q = reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(base) + r);
                log("  snap asp+%03x  %08x %08x %08x %08x   %.6g %.6g %.6g %.6g", r - kCamWinBack, q[0], q[1], q[2],
                    q[3], double(bits_to_f32(q[0])), double(bits_to_f32(q[1])), double(bits_to_f32(q[2])),
                    double(bits_to_f32(q[3])));
            }
        }
        if (p.prev.empty()) {
            const uint32_t* w = reinterpret_cast<const uint32_t*>(a);
            p.prev = cur;
            p.sightings = 1;
            log("camprobe #%zu %llx (main+%llx) first sight: near=%g far=%g fovy=%g aspect=%g", i,
                (unsigned long long)base, (unsigned long long)(base - kModuleBase), double(bits_to_f32(w[-3])),
                double(bits_to_f32(w[-2])), double(bits_to_f32(w[-1])), double(bits_to_f32(w[0])));
            if (hex && i < 4) {
                const uint8_t* b = reinterpret_cast<const uint8_t*>(base);
                for (int r = 0; r < kCamWinSize; r += 16) {
                    char line[160];
                    int q = std::snprintf(line, sizeof line, "  camprobe hex %llx asp+%03x:", (unsigned long long)base,
                                          r - kCamWinBack);
                    for (int c = 0; c < 16 && q < int(sizeof line) - 4; c++)
                        q += std::snprintf(line + q, sizeof line - q, " %02x", b[r + c]);
                    log("%s", line);
                }
            }
            continue;
        }
        int changed = 0;
        for (size_t k = 0; k < cur.size(); k++)
            if (cur[k] != p.prev[k]) changed++;
        p.sightings++;
        if (changed > active_changed) active_changed = changed, active = int(i);
        if (changed) {
            log("camprobe #%zu %llx (main+%llx) changed=%d words", i, (unsigned long long)base,
                (unsigned long long)(base - kModuleBase), changed);
            int printed = 0;
            for (size_t k = 0; k < cur.size() && printed < 96; k++) {
                if (cur[k] == p.prev[k]) continue;
                log("  camprobe   asp%+d old=%08x/%.6g new=%08x/%.6g", int(k * 4) - kCamWinBack, p.prev[k],
                    double(bits_to_f32(p.prev[k])), cur[k], double(bits_to_f32(cur[k])));
                printed++;
            }
        }
        p.prev = std::move(cur);
    }
    if (g_probe_pass <= 2 || (g_probe_pass % 10) == 0)
        log("camprobe pass %d: %zu objects, most-changed #%d (%d words)", g_probe_pass, n, active, active_changed);
    // NX_CAM_ANGLE does not depend on a previous pass: it just lists the angle-shaped words now.
    cam_angle_scan(found);
    // Bound the map without throwing away what the next pass needs to compare against. The camera objects move as the
    // heap is reused, so the map grows with addresses that are no longer seen. Clearing it wholesale (the old
    // behaviour) made every pass look like a first sighting, which silently killed the change detection and the CE
    // narrowing built on it. Instead: keep only the addresses seen in this pass.
    if (g_probes.size() > 512) {
        std::map<uint64_t, CamProbeState> live;
        for (size_t i = 0; i < n; i++)
            if (auto it = g_probes.find(found[i].addr); it != g_probes.end()) live.insert(*it);
        g_probes.swap(live);
    }
    cam_mark_scan();  // NX_HID_MARK: where the game keeps the right stick
    cam_hwbp_scan(found);  // NX_CAM_HWBP: hardware watchpoints on a camera field (perf_event_open)
    cam_yawpair_scan(found);  // NX_CAM_YAWPAIR: rotate the yaw sin/cos pair at anchor-20/-28 (the source)
    cam_rotate_scan(found);   // NX_CAM_ROTATE: rotate masked basis triples (bisecting which one is live)
    cam_ce_scan(found);  // NX_CAM_CE: Cheat-Engine-style narrowing
    cam_write_test(found);  // NX_CAM_WRITE: confirm a candidate by writing it
    cam_task_scan();  // NX_CAM_TASK: reach the camera by its task name (p5r-freecam's route)
    cam_fld_scan(found);  // NX_CAM_FLD: follow the GfdCamera pointer back to fld::camera::Camera (pitch/yaw live here)
    cam_snap_scan(found);  // NX_CAM_SNAP: A -> turn -> B value comparison, driven by files (a real CE pass)
    cam_who_scan(found);   // NX_CAM_WHO: which instruction writes the camera window (CE's "what writes to this")
    cam_writef(found);     // NX_CAM_WRITEF: write one float at an exact offset and report before/after
    cam_mat_scan(found);   // NX_CAM_MAT: rotate the view matrix itself (no yaw offset needed)
    cam_live_scan(found);  // NX_CAM_LIVE: which pooled camera is actually rendering (non-empty basis)
    cam_watch();      // NX_CAM_WATCH: follow one candidate address
}
}  // namespace

void uw_cameras(uint64_t present) {
    // NX_MOUSE_ENABLE: answer "enable-mouse=true" to the game's parameter accessor (nvn_mouse_param.cpp).
    // It has nothing to do with ultrawide or the camera probes, so it goes in before every gate below.
    mouse_param_tick();
    // NX_STICK_NO_ZOOM goes in before every gate below: it has nothing to do with ultrawide or the probes, and the
    // fovy setter it replaces runs every frame from the field's first draw onwards.
    cam_install_fovy_hook();
    // NX_STICK_PROBE_ANGLE likewise: it only reads the camera's heading, needs no ultrawide, and the setter it hooks
    // runs every frame. It is the reader half of the stick-rate measurement (04 camera structure 5A.6 / 5A.8).
    cam_install_probe_angle();
    // NX_CAM_STATE: the stick camera's own fields (+0x30C / +0x318 / +0x308). Read-only, no ultrawide needed.
    cam_install_state_probe();
    // NX_CAM_ACC: the accumulator three camera paths share (FUN_00a868c0). Read-only.
    cam_install_acc_probe();
    // NX_CAM_SCAN runs the scan thread on its own: the probe only reads, so it needs neither NX_ULTRAWIDE nor the
    // aspect patch (see 90_闁荤姵鍔楅崰鏍ь焽閹殿喚纾奸柟鎹愵嚃--?md A#6 for why uw_on() would otherwise gate it).
    static const bool want_hook = std::getenv("NX_CAM_HOOK") != nullptr;
    if (!uw_on() && !cam_probe_on() && !want_hook) return;
    // The hook must go in on the very first present, not from the scan thread: the setter runs every frame and the
    // game is already drawing by the time a scan would finish.
    cam_install_view_hook();
    g_uw_last_present.store(present, std::memory_order_relaxed);
    static const bool off = std::getenv("NX_UW_CAMERA") && std::getenv("NX_UW_CAMERA")[0] == '0';
    if (off && !cam_probe_on() && !want_hook) return;
    static const bool bss_on = !(std::getenv("NX_UW_CAM_BSS") && std::getenv("NX_UW_CAM_BSS")[0] == '0');
    static const bool heap_on = !(std::getenv("NX_UW_CAM_HEAP") && std::getenv("NX_UW_CAM_HEAP")[0] == '0');
    static std::once_flag once;
    std::call_once(once, [] {
        if (bss_on && uw_on()) cam_scan_bss();  // the bss scan only feeds the aspect patch
        if (!heap_on) return;
        std::thread([] {
            plat::set_thread_name("uw-camscan");
#if defined(__ANDROID__)
            plat::pin_current_thread_to_little_cores("uw-camscan");
#endif
            plat::set_thread_priority(10);
            int scans = 0;
            int idle_skips = 0;
            for (;;) {
                // Skip heap scanning while P5R is stalled or mid-area transition (< 4 presents in 250 ms).
                const uint64_t p0 = g_uw_last_present.load(std::memory_order_relaxed);
                plat::sleep_ns(250'000'000ll);
                const uint64_t p1 = g_uw_last_present.load(std::memory_order_relaxed);
                if (p1 - p0 < 4) {
                    // NX_CAM_SCAN does not need the frame to be moving: a still scene is exactly when a scan is
                    // wanted. Only the aspect patching cares about stalls.
                    if (!cam_probe_on()) {
                        plat::sleep_ns(750'000'000ll);
                        continue;
                    }
                    if (++idle_skips % 8 == 1)
                        log("camprobe: scene idle (presents %llu -> %llu), scanning anyway", (unsigned long long)p0,
                            (unsigned long long)p1);
                }
                uint64_t t0 = plat::monotonic_ns();
                cam_scan();
                size_t count = 0;
                {
                    std::lock_guard lk(g_cam_lock);
                    count = g_cams.size();
                }
                if (scans < 5) {
                    log("nvn: ultrawide: camera scan %.0f ms, %zu cameras",
                        double(plat::monotonic_ns() - t0) / 1e6, count);
                }
                scans++;
                // NX_CAM_SNAP / NX_CAM_WHO are driven by files the test driver touches, so the loop must notice a new
                // file quickly. 100 ms is short enough for an A -> turn -> B sequence (the press file holds the turn
                // for a second or more) and still leaves the scanner idle most of the time.
                const bool file_driven = std::getenv("NX_CAM_SNAP") || std::getenv("NX_CAM_WHO");
                if (file_driven) plat::sleep_ns(100'000'000ll);
                else plat::sleep_ns((scans <= 3 || count == 0) ? 2'000'000'000ll : 5'000'000'000ll);
            }
        }).detach();
    });
    if (!uw_on()) return;  // NX_CAM_SCAN only: the probe is done, nothing to patch
    constexpr uint32_t far_bits = 0x447a0000u, fov_bits = 0x3f490fdbu, asp_bits = 0x3fe38e39u;
    float wide = float(16.0 / 9.0) * uw_factor();
    uint32_t wide_bits;
    std::memcpy(&wide_bits, &wide, 4);
    static std::set<uint64_t> logged;
    static int repatch_logged = 0;
    std::lock_guard lk(g_cam_lock);
    for (auto it = g_cams.begin(); it != g_cams.end();) {
        const uint64_t a = it->addr;
        auto* p = reinterpret_cast<volatile uint32_t*>(a);
        const uint32_t cur = *p;
        if (cur == asp_bits) {
            const uint32_t* w = reinterpret_cast<const uint32_t*>(a);
            const bool is_heap = a >= kHeapBase;
            const bool sig_ok = !is_heap || it->patch_count == 0 ||
                                (w[-3] == it->near_bits && w[-2] == it->far_bits);
            const bool valid = sig_ok && ((w[-2] == far_bits && w[-1] == fov_bits) ||
                                          is_p5r_gfd_cam(w) || !is_heap);
            if (valid) {
                if (logged.size() < 64 && logged.insert(a).second) {
                    log("nvn: ultrawide: patch %s %llx (main+%llx) near=%g far=%g fov=%g w1=%x w2=%x w5=%x",
                        is_heap ? "heap" : "bss", (unsigned long long)a,
                        (unsigned long long)(a - kModuleBase), double(bits_to_f32(w[-3])),
                        double(bits_to_f32(w[-2])), double(bits_to_f32(w[-1])), w[1], w[2], w[5]);
                } else if (it->patch_count > 0 && repatch_logged++ < 16) {
                    log("nvn: ultrawide: re-patch %s %llx at present %llu (near=%g far=%g fov=%g)",
                        is_heap ? "heap" : "bss", (unsigned long long)a, (unsigned long long)present,
                        double(bits_to_f32(w[-3])), double(bits_to_f32(w[-2])), double(bits_to_f32(w[-1])));
                }
                uint32_t expected = asp_bits;
                if (__atomic_compare_exchange_n(reinterpret_cast<uint32_t*>(a), &expected, wide_bits, false,
                                                __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
                    it->patch_count++;
                }
                ++it;
            } else {
                it = g_cams.erase(it);
            }
        } else if (cur == wide_bits) {
            ++it;
        } else {
            // Freed/reused memory after an area transition: stop tracking it.
            it = g_cams.erase(it);
        }
    }
}

bool g_uw_wide = false;

void uw_span(int32_t& x, int32_t& w, uint32_t extent_w) {
    int64_t x0 = std::llround(double(x) * uw_factor());
    // Guard against INT32_MAX / huge scissors so uw_widen() never overflows signed int32_t when extent_w == UINT32_MAX.
    int64_t ww = (w >= 0x3fffffff) ? int64_t(0x3fffffff) : int64_t(uw_widen(uint32_t(std::max(0, w))));
    if (extent_w != UINT32_MAX) {
        if (std::llabs(int64_t(extent_w) - ww) <= 2 && x == 0) ww = extent_w;  // the whole target
        if (x0 + ww > int64_t(extent_w)) ww = std::max<int64_t>(0, int64_t(extent_w) - x0);
    }
    x = int32_t(std::clamp<int64_t>(x0, INT32_MIN, 0x3fffffff));
    w = int32_t(std::clamp<int64_t>(ww, 0, 0x3fffffff));
}

namespace {
std::mutex g_ui_lock;
std::set<const ShaderInfo*> g_ui_vs;
}  // namespace
void uw_ui_vertex_shader(const ShaderInfo* vs) {
    std::lock_guard lk(g_ui_lock);
    if (g_ui_vs.insert(vs).second) log("nvn: ultrawide: UI vertex shader %s", vs->hash.c_str());
}
bool uw_is_ui_vertex_shader(const ShaderInfo* vs) {
    std::lock_guard lk(g_ui_lock);
    return g_ui_vs.count(vs) != 0;
}

bool uw_vs_scaled(const ShaderInfo* vs) {
    static std::map<const ShaderInfo*, bool> cache;
    static const std::string off = std::getenv("NX_UW_NOSCALE") ? std::getenv("NX_UW_NOSCALE") : "";
    static const std::string only = std::getenv("NX_UW_SCALE") ? std::getenv("NX_UW_SCALE") : "";
    auto it = cache.find(vs);
    if (it != cache.end()) return it->second;
    bool scaled = false;
    for (const DescriptorBinding& b : vs->refl.bindings)
        if (b.type == DescriptorType::UniformBuffer && b.name != "support_buffer") scaled = true;
    if (!off.empty() && off.find(vs->hash) != std::string::npos) scaled = false;
    if (!only.empty()) scaled = only.find(vs->hash) != std::string::npos;
    return cache[vs] = scaled;
}


bool uw_stretch_ui() {
    static const bool on = [] {
        if (!uw_on()) return false;
        const char* e = std::getenv("NX_UW_STRETCH_UI");
        return e && e[0] == '1';
    }();
    return on;
}

// ---- gl_Position.x * spec constant (modelled on patch_clip_z, nvn_spirv_clip.cpp) -----------------------------------

namespace {
enum : uint32_t {
    OpEntryPoint = 15, OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23, OpTypePointer = 32, OpSpecConstant = 50,
    OpFunction = 54, OpFunctionEnd = 56, OpVariable = 59, OpLoad = 61, OpStore = 62, OpAccessChain = 65,
    OpDecorate = 71, OpMemberDecorate = 72, OpCompositeExtract = 81, OpCompositeInsert = 82, OpConstant = 43,
    OpFMul = 133, OpReturn = 253, OpStructType = 30,
    DecorationBuiltIn = 11, DecorationSpecId = 1, BuiltInPosition = 0, StorageOutput = 3, ModelVertex = 0,
};
bool is_header_op(uint32_t op) {  // before the types: capabilities .. annotations
    switch (op) {
        case 17: case 10: case 11: case 14: case 15: case 16: case 330: case 3: case 4: case 5: case 6: case 7: case 8:
        case 71: case 72: case 73: case 74: case 75: return true;
        default: return false;
    }
}
}  // namespace

bool patch_x_scale(const std::vector<uint32_t>& in, std::vector<uint32_t>& out) {
    if (in.size() < 5) return false;
    struct Inst { size_t at; uint32_t op, len; };
    std::vector<Inst> insts;
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16;
        if (!len || i + len > in.size()) return false;
        insts.push_back({i, in[i] & 0xffff, len});
        i += len;
    }
    uint32_t bound = in[3], entry = 0, f32 = 0, u32 = 0, v4f = 0, ptr_v4f = 0, zero = 0;
    uint32_t block = 0, member = 0, position_var = 0;
    std::map<uint32_t, uint32_t> struct_ptr;
    size_t first_function = in.size(), first_type = in.size();
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (first_type == in.size() && !is_header_op(n.op)) first_type = n.at;
        if (n.op == OpEntryPoint && n.len >= 3 && w[1] == ModelVertex && !entry) entry = w[2];
        else if (n.op == OpMemberDecorate && n.len >= 5 && w[3] == DecorationBuiltIn && w[4] == BuiltInPosition)
            block = w[1], member = w[2];
        else if (n.op == OpDecorate && n.len >= 4 && w[2] == DecorationBuiltIn && w[3] == BuiltInPosition)
            position_var = w[1];
        else if (n.op == OpTypeFloat && n.len == 3 && w[2] == 32) f32 = w[1];
        else if (n.op == OpTypeInt && n.len == 4 && w[2] == 32 && w[3] == 0) u32 = w[1];
        else if (n.op == OpTypeVector && n.len == 4 && w[2] == f32 && w[3] == 4) v4f = w[1];
        else if (n.op == OpTypePointer && n.len == 4 && w[2] == StorageOutput) {
            if (w[3] == v4f && v4f) ptr_v4f = w[1];
            struct_ptr[w[1]] = w[3];
        } else if (n.op == OpConstant && n.len == 4 && u32 && w[1] == u32 && w[3] == member) {
            zero = w[2];
        } else if (n.op == OpFunction && first_function == in.size()) {
            first_function = n.at;
        }
    }
    if (!entry || !f32 || !v4f || first_type == in.size()) return false;
    uint32_t var = 0;
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (n.op != OpVariable || n.len < 4 || w[3] != StorageOutput) continue;
        auto p = struct_ptr.find(w[1]);
        if (p == struct_ptr.end()) continue;
        if (block && p->second == block) var = w[2];
        if (!block && w[2] == position_var && p->second == v4f) var = w[2];
    }
    if (!var) return false;
    uint32_t spec = bound++;
    std::vector<uint32_t> globals;
    if (!ptr_v4f) ptr_v4f = bound++, globals.insert(globals.end(), {(4u << 16) | OpTypePointer, ptr_v4f, StorageOutput, v4f});
    if (block) {
        if (!u32) u32 = bound++, globals.insert(globals.end(), {(4u << 16) | OpTypeInt, u32, 32, 0});
        if (!zero) zero = bound++, globals.insert(globals.end(), {(4u << 16) | OpConstant, u32, zero, member});
    }
    globals.insert(globals.end(), {(4u << 16) | OpSpecConstant, f32, spec, 0x3f800000u});

    out.assign(in.begin(), in.begin() + 5);
    uint32_t function = 0;
    int returns = 0;
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (n.at == first_type) out.insert(out.end(), {(4u << 16) | OpDecorate, spec, DecorationSpecId, 0u});
        if (n.at == first_function) out.insert(out.end(), globals.begin(), globals.end());
        if (n.op == OpFunction) function = w[2];
        if (n.op == OpReturn && function == entry) {
            uint32_t p = var;
            if (block) {
                p = bound++;
                out.insert(out.end(), {(5u << 16) | OpAccessChain, ptr_v4f, p, var, zero});
            }
            uint32_t v = bound++, x = bound++, m = bound++, r = bound++;
            out.insert(out.end(), {(4u << 16) | OpLoad, v4f, v, p});
            out.insert(out.end(), {(5u << 16) | OpCompositeExtract, f32, x, v, 0});
            out.insert(out.end(), {(5u << 16) | OpFMul, f32, m, x, spec});
            out.insert(out.end(), {(6u << 16) | OpCompositeInsert, v4f, r, m, v, 0});
            out.insert(out.end(), {(3u << 16) | OpStore, p, r});
            returns++;
        }
        if (n.op == OpFunctionEnd) function = 0;
        out.insert(out.end(), w, w + n.len);
    }
    if (!returns) return false;
    out[3] = bound;
    return true;
}

namespace {
std::mutex g_fc_lock;
std::set<const ShaderInfo*> g_fc_fs;
std::map<const ShaderInfo*, bool> g_fc_uses_cache;
}  // namespace

bool uw_fs_uses_fragcoord(const ShaderInfo* fs) {
    static const bool off = std::getenv("NX_UW_FRAGCOORD") && std::getenv("NX_UW_FRAGCOORD")[0] == '0';
    if (off || !fs || fs->stage != ShaderStage::Fragment) return false;
    {
        std::lock_guard lk(g_fc_lock);
        if (auto it = g_fc_uses_cache.find(fs); it != g_fc_uses_cache.end()) return it->second;
    }
    constexpr uint32_t BuiltInFragCoord = 15;
    bool uses = false;
    const auto& in = fs->spirv;
    for (size_t i = 5; i < in.size();) {
        const uint32_t len = in[i] >> 16;
        const uint32_t op = in[i] & 0xffff;
        if (!len || i + len > in.size()) break;
        if (op == OpFunction) break;
        if (op == OpDecorate && len >= 4 && in[i + 2] == DecorationBuiltIn && in[i + 3] == BuiltInFragCoord) {
            uses = true;
            break;
        }
        i += len;
    }
    std::lock_guard lk(g_fc_lock);
    return g_fc_uses_cache[fs] = uses;
}

void uw_mark_fs_fragcoord(const ShaderInfo* fs) {
    if (!fs) return;
    std::lock_guard lk(g_fc_lock);
    g_fc_fs.insert(fs);
}

bool uw_fs_has_fragcoord(const ShaderInfo* fs) {
    if (!fs) return false;
    std::lock_guard lk(g_fc_lock);
    return g_fc_fs.count(fs) != 0;
}

// ---- gl_FragCoord.x * spec constant 0 (fixes 16:9 pixel-width screen-space UVs on widened targets) -----------------
bool patch_frag_coord_x(const std::vector<uint32_t>& in, std::vector<uint32_t>& out) {
    static const bool off = std::getenv("NX_UW_FRAGCOORD") && std::getenv("NX_UW_FRAGCOORD")[0] == '0';
    if (off || in.size() < 5) return false;
    constexpr uint32_t OpInBoundsAccessChain = 66, BuiltInFragCoord = 15, StorageInput = 1;
    struct Inst { size_t at; uint32_t op, len; };
    std::vector<Inst> insts;
    insts.reserve(in.size() / 4);
    for (size_t i = 5; i < in.size();) {
        uint32_t len = in[i] >> 16;
        if (!len || i + len > in.size()) return false;
        insts.push_back({i, in[i] & 0xffff, len});
        i += len;
    }
    uint32_t bound = in[3], f32 = 0, v4f = 0, fc_var = 0;
    std::set<uint32_t> int_types, zero_consts, ptr_input_v4f;
    size_t first_function = in.size(), first_type = in.size();
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (first_type == in.size() && !is_header_op(n.op)) first_type = n.at;
        if (n.op == OpDecorate && n.len >= 4 && w[2] == DecorationBuiltIn && w[3] == BuiltInFragCoord)
            fc_var = w[1];
        else if (n.op == OpTypeFloat && n.len == 3 && w[2] == 32) f32 = w[1];
        else if (n.op == OpTypeInt && n.len == 4 && w[2] == 32) int_types.insert(w[1]);
        else if (n.op == OpTypeVector && n.len == 4 && f32 && w[2] == f32 && w[3] == 4) v4f = w[1];
        else if (n.op == OpTypePointer && n.len == 4 && w[2] == StorageInput && v4f && w[3] == v4f)
            ptr_input_v4f.insert(w[1]);
        else if (n.op == OpConstant && n.len == 4 && int_types.count(w[1]) && w[3] == 0)
            zero_consts.insert(w[2]);
        else if (n.op == OpFunction && first_function == in.size())
            first_function = n.at;
    }
    if (!fc_var || !f32 || !v4f || first_type == in.size() || first_function == in.size()) return false;
    bool var_ok = false;
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (n.op == OpVariable && n.len >= 4 && w[2] == fc_var && w[3] == StorageInput && ptr_input_v4f.count(w[1])) {
            var_ok = true;
            break;
        }
    }
    if (!var_ok) return false;
    uint32_t spec = bound++;
    std::set<uint32_t> fc_x_ptrs;
    int patched_loads = 0;
    out.assign(in.begin(), in.begin() + 5);
    out.reserve(in.size() + 64);
    for (const Inst& n : insts) {
        const uint32_t* w = &in[n.at];
        if (n.at == first_type)
            out.insert(out.end(), {(4u << 16) | OpDecorate, spec, DecorationSpecId, 0u});
        if (n.at == first_function)
            out.insert(out.end(), {(4u << 16) | OpSpecConstant, f32, spec, 0x3f800000u});
        if ((n.op == OpAccessChain || n.op == OpInBoundsAccessChain) && n.len == 5 &&
            w[3] == fc_var && zero_consts.count(w[4])) {
            fc_x_ptrs.insert(w[2]);
            out.insert(out.end(), w, w + n.len);
            continue;
        }
        if (n.op == OpLoad && n.len >= 4 && w[1] == v4f && w[3] == fc_var) {
            const uint32_t res = w[2];
            const uint32_t raw = bound++, x = bound++, m = bound++;
            out.push_back(w[0]);
            out.push_back(w[1]);
            out.push_back(raw);
            out.insert(out.end(), w + 3, w + n.len);
            out.insert(out.end(), {(5u << 16) | OpCompositeExtract, f32, x, raw, 0});
            out.insert(out.end(), {(5u << 16) | OpFMul, f32, m, x, spec});
            out.insert(out.end(), {(6u << 16) | OpCompositeInsert, v4f, res, m, raw, 0});
            patched_loads++;
            continue;
        }
        if (n.op == OpLoad && n.len >= 4 && w[1] == f32 && fc_x_ptrs.count(w[3])) {
            const uint32_t res = w[2];
            const uint32_t raw = bound++;
            out.push_back(w[0]);
            out.push_back(w[1]);
            out.push_back(raw);
            out.insert(out.end(), w + 3, w + n.len);
            out.insert(out.end(), {(5u << 16) | OpFMul, f32, res, raw, spec});
            patched_loads++;
            continue;
        }
        out.insert(out.end(), w, w + n.len);
    }
    if (!patched_loads) return false;
    out[3] = bound;
    return true;
}

}  // namespace nx::nvn
