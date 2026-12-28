// Persona 5 Royal (01005CA01580E000, 1.0.0, BID 708BCACA873EA32B): what the shared runtime needs to know about the
// game, and what only P5R needs. The game draws through NVN (Atlus' GFD engine); its shaders live in the GFD shader
// caches BASE/GFDNXHHPRESET*.GSC of ALL_USEU.CPK (tools/gsc_shaders.py). Notes: games/p5r/PROGRESO.md.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>
#if !defined(_WIN32)
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "action_bindings.h"
#include "pad_test_source.h"
#include "touch_layout.h"
#include "keyboard_actions.h"
#include "keyboard_native_prompt.h"
#include "fusion_help.h"
#include "pad_descriptor_pool.h"

#include <nx/game.h>
#include <nx/runtime.h>

#include "platform.h"

namespace nx {

namespace nvn {
uint64_t presents_recorded();  // runtime nvn_state.cpp: nvnQueuePresentTexture calls so far
void linear_write_back_pause(bool paused);  // runtime nvn_draw.cpp: no copies of linear targets back to memory
void register_p5r_button(const uint8_t* dds, size_t size);
}

const game::Info game::kInfo = {"p5r", "Persona 5 Royal", 0x01005CA01580E000ull, "io.github.p5rrecomp",
                                "private/p5r", 0 /* main.npdm: no system resource (SDK 13) */,
                                "708BCACA873EA32B" /* 1.0.0, the base game without the update */};

// The interval setter and QueuePresentTexture run on the presenting guest thread.
thread_local bool p5r_high_rate = false;
static void key_refresh_ready(CPU& c);
uint64_t system_read_begin(uint64_t buffer, uint64_t capacity);
std::string system_read_end(uint64_t sequence);
namespace {

#if defined(__ANDROID__) && defined(NX_P5R)
static bool assert_readable(uint64_t p, uint64_t size);
static uint64_t g_keyboard_sample_original = 0;
static std::mutex g_keyboard_lock;
static p5r::keyboard::Actions g_keyboard_actions;
static void keyboard_sample_hook(CPU& c) {
    const uint64_t s = c.x[0], m = c.x[1];
    call(c, g_keyboard_sample_original);
    if (!assert_readable(m, 0x38) || !assert_readable(s, 0x71)) return;
    const uint64_t slot = kModuleBase + 0x2214390;
    if (!assert_readable(slot, 8) || ld<uint64_t>(slot) != m || ld<uint64_t>(m + 0x30) != s ||
        ld<uint32_t>(m + 0x20) != 2) return;
    const VmInfo v = vm_query(s);
    if (!(v.perm & 2) || s < v.addr || v.size < 0x71 || s - v.addr > v.size - 0x71) return;
    std::lock_guard<std::mutex> lock(g_keyboard_lock);
    uint64_t edges = 0;
    uint64_t extra[4], taps[4];
    const auto held = plat::take_keyboard_sample(edges, extra, taps);
    const auto pressed = held & (~g_keyboard_actions.previous | edges);
    g_keyboard_actions.merge(reinterpret_cast<unsigned char*>(s), held, plat::monotonic_ns(), edges);
    static uint64_t previous_extra[4]{};
    bool new_key = false;
    for (unsigned i=0;i<4;i++) {
        taps[i] |= extra[i] & ~previous_extra[i];
        previous_extra[i] = extra[i];
        new_key |= taps[i] != 0;
    }
    if (extra[0] || extra[1] || extra[2] || extra[3]) {
        const auto bindings = ld<uint64_t>(m + 0x28);
        auto* state = reinterpret_cast<unsigned char*>(s);
        if (assert_readable(bindings, 0x118+83*0x40)) {
            for (unsigned i=0;i<83;i++) {
                const auto row = bindings + 0x118 + i*0x40;
                const auto data = ld<uint64_t>(row), count = ld<uint64_t>(row+8);
                if (!count || count>8 || !assert_readable(data,count*4)) continue;
                for (unsigned j=0;j<count;j++) {
                    const auto code = ld<uint32_t>(data+j*4);
                    if ((code & 0xffffff00u)!=0x20000u) continue;
                    const auto word=(code & 255)/64;
                    const uint64_t bit=1ull << (code%64);
                    if (!(extra[word]&bit)) continue;
                    state[0x18+i] |= (taps[word]&bit) ? 7 : 1;
                    state[0x6b]=1;
                    if (taps[word]&bit) state[0x6c]=1;
                }
            }
        }
    }
    if (pressed || new_key) {
        // CE153C chooses the active device before our keyboard sample. F25CF4 switches
        // menu listeners on changes at +24. Leave the pad binding table (+20) intact.
        const auto active = ld<uint32_t>(m + 0x24);
        if (active == 2) {
            const VmInfo manager = vm_query(m);
            if ((manager.perm & 2) && m >= manager.addr && manager.size >= 0x28 &&
                m - manager.addr <= manager.size - 0x28) {
                const uint32_t keyboard = 1;
                std::memcpy(reinterpret_cast<void*>(m + 0x24), &keyboard, sizeof(keyboard));
            }
        }
        log("p5r keyboard press: active=%u->%u enabled=%u",
            active, ld<uint32_t>(m + 0x24),
            assert_readable(m, 0x185) ? unsigned(ld<uint8_t>(m + 0x184)) : 0u);
    }
}
#endif

// glslc, NVN's run-time GLSL compiler, is linked against but the game ships its shaders precompiled (the GSC
// caches). Initialize fails, so nothing is ever compiled.
void glslc_fail(CPU& c) {
    log("p5r: %s called: run-time shader compilation is not supported", hle_current_name());
    c.x[0] = 0;
}

void glslc_nop(CPU& c) { c.x[0] = 0; }

// The engine's assertion handler (main+1028d70, "needle" Rsdx and friends) formats its message and fputs it to
// stderr right before it traps; the SDK's stdio goes nowhere. Copy every fputs line into the log, then do the real
// one.
void fputs_logged(CPU& c) {
    static const uint64_t real = find_symbol("fputs");
    const char* s = reinterpret_cast<const char*>(c.x[0]);
    if (s) {
        std::string line(s, strnlen(s, 1024));
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        log("[guest fputs] %s", line.c_str());
    }
    if (real) call(c, real);
    else c.x[0] = 0;
}

static uint64_t g_assert_original = 0;
static bool assert_readable(uint64_t p, uint64_t size) {
    if (!p) return false;
    const VmInfo v = vm_query(p);
    return v.state != kMemFree && (v.perm & 1) && p >= v.addr && size <= v.size && p - v.addr <= v.size - size;
}
static void assertion_trace(CPU& c) {
    static std::atomic<unsigned> count{0};
    if (count.fetch_add(1, std::memory_order_relaxed) < 8) {
        log("p5r assertion: file=%llx line=%d function=%llx condition=%llx lr=%llx",
            (unsigned long long)c.x[0], int32_t(c.x[1]), (unsigned long long)c.x[2],
            (unsigned long long)c.x[3], (unsigned long long)c.x[30]);
        const LoadedModule* m = module_at(c.x[30]);
        if (m && c.x[30] == m->base + 0x10245e4 && uint32_t(c.x[1]) == 3319) {
            const uint64_t object = c.x[19], slot = m->base + 0x232d2b8;
            const uint64_t manager = assert_readable(slot, 8) ? ld<uint64_t>(slot) : 0;
            const bool object_readable = assert_readable(object, 0x38);
            const uint64_t result = object_readable ? ld<uint64_t>(object + 0x30) : 0;
            if (assert_readable(manager, 0x5298))
                log("p5r gfx allocation assertion: readable=%u result=%llx size=%llu align=%llu type=%u ranges=%llx+%llx,%llx+%llx",
                    unsigned(object_readable), (unsigned long long)result, (unsigned long long)c.x[20], (unsigned long long)c.x[21],
                    unsigned(c.x[22]), (unsigned long long)ld<uint64_t>(manager + 0x5278),
                    (unsigned long long)ld<uint64_t>(manager + 0x5288),
                    (unsigned long long)ld<uint64_t>(manager + 0x5280),
                    (unsigned long long)ld<uint64_t>(manager + 0x5290));
        }
    }
    call(c, g_assert_original);
}

// The frame rate. The game's target frame rate is [[main+0x2209f50]+0x84]: 30 on the Switch, read through main+f73730
// all over the game and set by main+f73740(fps), which also resets the engine's frame timer ([[main+0x220a9c0]]).
// Every frame the game's main thread (main+fd4140) sets the engine's frame interval to 60 / it through a virtual setter
// (main+1048ee0: vsyncs per frame, 1..4, stored at obj+0x30), which the present (main+1025c9c) hands to
// nvnWindowSetPresentInterval. The launcher's 60 fps (NX_FPS_CAP=60) raises the cap to 60 from that setter: on the PC
// the game then ran at 45-60 fps instead of 30. (The Atmosphere cheat that ships with the dump writes
// [[[[main+0x2327B60]+0x10]+0x60]+0x8]+0xF14, a chain that is empty in this port.)
//
// Most of the game steps 1 / target per frame, so under the target it runs slow: at ~10 fps the ATLUS logos took 35 s
// instead of 15 (with a target of 10, 17 s). On the Adreno 610 (~8-13 fps in the 3D title and the casino's cutscenes)
// Joker's fall to the title menu and the police corner played at 30-45 % speed while their music and voices kept real
// time: the sound "ahead". A target that follows the device's frame rate (paced_target) keeps real time, but the game
// is made for steps of 1/30 and 1/60 s: with targets of 19-21 the casino battle where Violet joins never reached its
// command menu (shadows idle, buttons dead; no thread blocked, the battle's logic waited for good), twice. (Running
// the task update more than once per frame drawn instead was worse: PROGRESO 62.) So the target follows the device
// only in scenes (scan_tasks): while the engine runs TITLE_DRAW (the 3D title: Joker's fall to the menu) or event_proc
// (the 3D cutscenes, EVT), and no battle task; the floor there is NX_P5R_SCENE_FPS (10). Everywhere else it stays
// between NX_P5R_MIN_FPS (30 by default: the Switch's own steps) and the cap, which only moves it with the launcher's
// 60 fps (30..60). The casino's scripted field scenes (D00_*_START, with EventSkip and General_* inside, no event_proc) played at
// ~52 % speed there (5.2 s of steps per 10 s at 15 fps: the music ahead, the user's "ambush"). They move Joker to points
// (covers), the kind of wait that hung the battle with targets of 19-21, so there the target only takes the Switch's
// own step and its multiples, the cap, a half and a third of it (30, 15, 10: steps of 1, 2 or 3 thirtieths), mixed
// frame by frame so they add up to real time (paced_target). NX_P5R_FIELD_SCENES=0: they stay at 30 as before.
// The present interval stays the cap's. A file named p5r_fps in the
// data folder holding a number overrides the floor everywhere while it exists (read every ~2 s; to test).
// NX_P5R_AUTO_FPS=0: the target is the cap. NX_P5R_FPS=<5..60>: a fixed target with its own interval, to study.
// NX_P5R_TRACE_INTERVAL=1: the setter's calls are logged.
uint64_t g_interval_setter = 0;  // the original setter (call(c, it))
uint64_t g_main_base = 0;
bool g_scene_boot = false;
bool g_scene_loading = false;
enum BookmarkPhase : unsigned { Other, Title, Movie, Logo, Network, Event, Battle, Camp, Skip };
struct BookmarkRun {
    uint64_t buttons;
    int32_t lx, ly, rx, ry;
    uint32_t phase, reads;
};
std::mutex bookmark_mutex;
std::vector<BookmarkRun> bookmark_runs;
unsigned bookmark_phase = Other;
int bookmark_mode = 0;
int bookmark_origin = 0;
size_t bookmark_index = 0;
uint32_t bookmark_used = 0, bookmark_wait = 0;
constexpr unsigned kMovieSkipDelay = 480;
constexpr unsigned kMovieSkipInterval = 120;
constexpr unsigned kMovieSkipAttempts = 3;
unsigned movie_reads = 0;
size_t bookmark_mark_size = 0;
uint32_t bookmark_mark_reads = 0;
std::atomic<bool> bookmark_active{false};
std::atomic<bool> bookmark_started{false};
std::string bookmark_path;

bool same_pad(const BookmarkRun& a, const BookmarkRun& b) {
    return a.buttons == b.buttons && a.lx == b.lx && a.ly == b.ly && a.rx == b.rx && a.ry == b.ry &&
           a.phase == b.phase;
}
void bookmark_stop(const char* reason) {
    bookmark_active = false;
    log("p5r bookmark: %s at run %zu", reason, bookmark_index);
}
void bookmark_observe(plat::PadState& p) {
    if (!bookmark_active && (bookmark_origin != 12 || bookmark_started)) return;
    std::lock_guard<std::mutex> lock(bookmark_mutex);
    if (!bookmark_active) {
        // Only skip the opening movie, before the first title draw.
        if (bookmark_origin == 12 && !bookmark_started && bookmark_phase == Movie) {
            if (p.buttons || p.lx || p.ly || p.rx || p.ry) {
                movie_reads = kMovieSkipDelay + kMovieSkipInterval * kMovieSkipAttempts;
                return;
            }
            const unsigned n = movie_reads++;
            if (n >= kMovieSkipDelay && n < kMovieSkipDelay + kMovieSkipInterval * kMovieSkipAttempts
                && (n - kMovieSkipDelay) % kMovieSkipInterval < 7) {
                p.buttons |= plat::kA;
                if ((n - kMovieSkipDelay) % kMovieSkipInterval == 0)
                    log("p5r bookmark: opening movie skip attempt %u", (n - kMovieSkipDelay) / kMovieSkipInterval + 1);
            }
        } else {
            movie_reads = 0;
        }
        return;
    }
    BookmarkRun current{p.buttons, p.lx, p.ly, p.rx, p.ry, bookmark_phase, 1};
    if (bookmark_mode != 13) {
        if (!bookmark_runs.empty() && same_pad(bookmark_runs.back(), current) && bookmark_runs.back().reads < 1000000)
            ++bookmark_runs.back().reads;
        else if (bookmark_runs.size() < 200000) {
            bookmark_runs.push_back(current);
            if (bookmark_runs.size() == 1 || bookmark_runs[bookmark_runs.size() - 2].buttons != current.buttons)
                log("p5r bookmark: record buttons=%llx", (unsigned long long)current.buttons);
        } else bookmark_stop("record limit");
        return;
    }
    if (current.buttons || current.lx || current.ly || current.rx || current.ry) {
        bookmark_stop("manual input");
        return;
    }
    while (bookmark_index < bookmark_runs.size() && bookmark_runs[bookmark_index].phase != bookmark_phase) {
        const auto& r = bookmark_runs[bookmark_index];
        if (!r.buttons && !r.lx && !r.ly && !r.rx && !r.ry && bookmark_used &&
            bookmark_index + 1 < bookmark_runs.size() && bookmark_runs[bookmark_index + 1].phase == bookmark_phase) {
            bookmark_used = 0;
            ++bookmark_index;
            continue;
        }
        if (++bookmark_wait > 1200) bookmark_stop("phase timeout");
        return;
    }
    if (bookmark_index >= bookmark_runs.size()) {
        bookmark_stop("saved point reached");
        return;
    }
    const auto& r = bookmark_runs[bookmark_index];
    bookmark_wait = 0;
    p.buttons = r.buttons; p.lx = r.lx; p.ly = r.ly; p.rx = r.rx; p.ry = r.ry;
    if (!bookmark_used && (bookmark_index == 0 || bookmark_runs[bookmark_index - 1].buttons != r.buttons))
        log("p5r bookmark: play buttons=%llx", (unsigned long long)r.buttons);
    if (++bookmark_used >= r.reads) {
        bookmark_used = 0;
        if (++bookmark_index == bookmark_runs.size()) bookmark_stop("saved point reached");
    }
}
constexpr double kTicks = 19.2e6;  // the system tick the engine times its frames with

namespace {
enum Trainer { Ammo, Fishing, Hp, Sp, SkillCost, Items, MaxXp, XpRate, Speed, Knockout, Damage, Defense, Count };
std::atomic<double> trainer[Count]{};
uint64_t hp_fn, sp_fn, item_fn, xp_fn;
static double rate(Trainer id) {
    double n = trainer[id].load(std::memory_order_relaxed);
    return n ? n : 1.0;
}
// f73090 converts the current frame to seconds and tail-calls the task dispatcher.
// Scale only that frame's input. Keep presentation, touch gain and timer reads unchanged.
static uint64_t dispatch_fn;
static std::atomic<int> guide_mode{0};
static uint64_t panel_draw_fn;
static void draw_field_panel(CPU& c) {
    const int mode = guide_mode.load(std::memory_order_relaxed);
    const uint64_t work = c.x[1];
    if (!mode || !work || !(ld<uint8_t>(work + 0xb4) & 1)) {
        call(c, panel_draw_fn);
        return;
    }
    // Only override guide visibility during this draw. Script checks must see
    // the original flags, and per-action availability checks still apply.
    const uint16_t fade = ld<uint16_t>(work + 0x71c);
    const uint16_t mask = ld<uint16_t>(work + 0x71e);
    st<uint16_t>(work + 0x71c, mode == 2 ? 4 : 0);
    st<uint16_t>(work + 0x71e, mode == 2 ? 0xffff : 0);
    call(c, panel_draw_fn);
    st<uint16_t>(work + 0x71c, fade);
    st<uint16_t>(work + 0x71e, mask);
}
static void speed_dispatch(CPU& c) {
    if (c.x[30] == g_main_base + 0xfe76b4) {
        const double speed = rate(Speed);
        const float raw = c.v[0].f32[0];
        if (speed != 1.0) c.v[0].f32[0] = float(raw * speed);
        if (plat::kDiagnostics) {
            static thread_local double last = 0;
            if (last != speed && raw > 0) {
                log("p5r speed: x%.12g dispatch %.3f -> %.3f ms", speed, raw * 1000.0, c.v[0].f32[0] * 1000.0);
                last = speed;
            }
        }
    }
    call(c, dispatch_fn);
}

static void adjust_hp(CPU& c) {
    const int32_t delta = int32_t(c.x[1]);
    if (delta < 0) {
        const bool party = (ld<uint8_t>(c.x[0]+3) & 8) != 0;
        const uint64_t lr = c.x[30]-g_main_base;
        const bool cost = lr == 0x9c320 || lr == 0x6fab4c;
        if (party && (trainer[Hp] || (cost && trainer[SkillCost]))) c.x[1] = 0;
        else if (!cost) {
            double loss = -double(delta);
            if (party) loss = std::max(1.0,loss/rate(Defense));
            else if (trainer[Knockout]) loss = ld<uint32_t>(c.x[0]+12);
            else loss *= rate(Damage);
            c.x[1] = uint32_t(-int32_t(std::min<double>(loss,INT32_MAX)));
        }
    }
    call(c,hp_fn);
}
static void adjust_sp(CPU& c) {
    if (trainer[Sp] && int32_t(c.x[1])<0 && (ld<uint8_t>(c.x[0]+3)&8)) c.x[1]=0;
    call(c,sp_fn);
}
static void adjust_item(CPU& c) {
    // Preserve existing inventory when consuming, not on scripted removals or key item updates.
    if (trainer[Items] && (c.x[0]>>12 & 15)==3) {
        CPU query=c;
        call(query,g_main_base+0x88bfc0);
        if (uint8_t(c.x[1]) < uint8_t(query.x[0])) return;
    }
    call(c,item_fn);
}
static void adjust_xp(CPU& c) {
    // Only battle settlement. Leave fusion, scripted rewards and the reward summary intact.
    if ((trainer[MaxXp] || trainer[XpRate]) && c.x[0]) {
        const uint64_t rewards=c.x[0]+4;
        const auto amount=ld<uint32_t>(rewards);
        if (amount && amount <= 9999999) {
            const auto scaled=trainer[MaxXp] ? 9999999u : uint32_t(std::min(9999999.0,amount*rate(XpRate)));
            st<uint32_t>(rewards,scaled);
            call(c,xp_fn);
            if (ld<uint32_t>(rewards)==scaled) st<uint32_t>(rewards,amount);
            return;
        }
    }
    call(c,xp_fn);
}
}

int target_fps() {
    uint64_t p = ld<uint64_t>(g_main_base + 0x2209f50);
    return p ? int(ld<uint32_t>(p + 0x84)) : 0;
}

void set_target_fps(CPU& c, int fps) {
    CPU saved = c;
    c.x[0] = uint32_t(fps);
    call(c, g_main_base + 0xf73740);
    c = saved;
}

int env_int(const char* name, int fallback) {
    const char* e = std::getenv(name);
    return e && *e ? std::atoi(e) : fallback;
}

int forced_fps() {
    static const int fps = [] {
        const int v = env_int("NX_P5R_FPS", 0);
        return v >= 5 && v <= 60 ? v : 0;
    }();
    return fps;
}

bool high_rate_requested() {
    static const bool enabled = env_int("NX_P5R_AUTO_FPS", 1) != 0 && !forced_fps();
    return enabled && env_int("NX_FPS_CAP", 30) == 120;
}

int cap_fps() {
    if (p5r_high_rate) return 120;
    const int fps = env_int("NX_FPS_CAP", 30) >= 60 ? 60 : 30;
    return fps;
}

bool auto_fps() {
    static const bool on = env_int("NX_P5R_AUTO_FPS", 1) != 0;
    return on;
}

bool g_scene = false;  // scan_tasks: the title or a cutscene is running, and no battle
bool g_field_scene = false;  // scan_tasks: a scripted field scene (EventSkip, no event_proc, no battle): steps only
bool g_touch_mouse_ui = false;  // scan_tasks: title and camp menus receive touchscreen mouse input
bool g_touch_mouse_event_or_battle = false;  // scan_tasks: cursor is allowed while a dialogue or battle UI is open

// The lowest target: in scenes NX_P5R_SCENE_FPS (10), in field scenes a third of the cap, elsewhere NX_P5R_MIN_FPS
// (30); the number in the data folder's
// p5r_fps file overrides both (looked at every 64 calls).
int min_fps() {
    static const int base = std::clamp(env_int("NX_P5R_MIN_FPS", 30), 5, cap_fps());
    static const int scene = std::clamp(env_int("NX_P5R_SCENE_FPS", 10), 5, cap_fps());
    static int live = 0, calls = 0;
    if (calls++ % 64 == 0) {
        int v = 0;
        if (FILE* f = plat::kDiagnostics ? plat::fopen_utf8(plat::data_root() + "/p5r_fps", "rb") : nullptr) {
            if (std::fscanf(f, "%d", &v) != 1) v = 0;
            std::fclose(f);
        }
        v = v ? std::clamp(v, 5, cap_fps()) : 0;
        if (v != live) log("p5r: lowest target frame rate %s (%s)", v ? std::to_string(v).c_str() : "back to the default",
                           v ? "p5r_fps file" : "file removed");
        live = v;
    }
    return live ? live : g_scene ? scene : g_field_scene ? cap_fps() / 3 : base;
}

// The target for the frames the device makes, chosen every frame so the game's steps (1 / target each) add up to the
// real time. A debt (real time minus steps; a frame counts at most the slowest step, 1 / min_fps(), so a load's
// hitch is not made up) and the expected frame period (smoothed) give the next step: period + debt / 4, as a whole
// frame rate between min_fps() and the cap. The first version (a half-second window's mean with a dead band)
// left the target 0.5-1 fps over the device's on the tablet: the game ran at 94-97 % of real time at 15-24 fps and the
// sound still drifted ahead through a scene. `period`: the frame that just ended, in ticks; `used`: its target.
int paced_target(uint64_t period, int used) {
    const int cap = cap_fps(), lo = min_fps();
    static double debt = 0, expect = 0;
    static int slow_streak = 0;
    static int previous_cap = cap;
    if (previous_cap != cap) {
        previous_cap = cap;
        debt = expect = 0;
        slow_streak = 0;
    }
    const double raw_s = double(period) / kTicks;
    const bool is_slow = raw_s > 1.25 / double(cap);
    slow_streak = is_slow ? (slow_streak + 1) : 0;
    // Ignore isolated 1-2 frame asset/menu load hitches during field exploration so opening Quick Travel or entering
    // a room does not falsely step the target frame rate from 30 down to 15 fps for a second.
    if (g_field_scene && !g_scene && used >= cap && slow_streak > 0 && slow_streak < 3) {
        return cap;
    }
    const double r = std::min(raw_s, 1.0 / lo);
    expect = expect > 0 ? expect + (r - expect) * 0.25 : r;
    if (used > 0) debt = std::clamp(debt + r - 1.0 / used, -0.15, 0.15);
    if (lo >= cap) debt = 0;  // pinned (outside scenes): a scene does not start by making up for it
    const double step = std::max(expect + debt * 0.25, 1.0 / cap);
    if (g_field_scene && !g_scene) {  // only the cap, a half or a third of it: the nearest step
        const int a = cap, b = cap / 2, c = cap / 3;
        const double s = step * cap;  // in steps of the cap
        return s < 1.5 ? a : s < 2.5 ? b : c;
    }
    return std::clamp(int(1.0 / step + 0.5), lo, cap);
}

// The game clock. The engine's loop (main+fe75ac) times each frame with the system tick, clamps it to the frame
// timer's [[main+0x220a9c0]+0x34] seconds (0.05, set at boot by main+ce39ac) and stores it in [[main+0x2209f50]+0x50]
// (ticks; +0x48 is the frame's start), which main+f730c0 hands to the game's update as seconds. The parts of the game
// that use it run slow under 20 fps whatever the target. With a floor under 30 (the sync experiment) the clamp goes up
// with it, 1.5 / floor (150 ms at 10); NX_P5R_MAX_FRAME_MS=<ms> sets it. The log's `p5r: game clock` says when the game
// ran under real time: by that clock, and by its steps (frames / target). NX_P5R_SLOW_MS=<ms>: every frame sleeps that
// long (a slow phone on the PC). Returns the real length of the frame that just started, in ticks, once per frame (0
// otherwise).
uint64_t last_start = 0, prev_start = 0;  // the engine's last two frame starts ([[main+0x2209f50]+0x48], ticks)

float max_frame_s() {
    static const int ms = env_int("NX_P5R_MAX_FRAME_MS", 0);
    if (ms > 0) return float(std::clamp(ms, 50, 500)) / 1000.0f;
    return std::max(0.05f, 1.5f / float(min_fps()));
}

uint64_t game_clock() {
    if (uint64_t t = ld<uint64_t>(ld<uint64_t>(g_main_base + 0x220a9c0))) {
        uint32_t bits;
        const float want = max_frame_s();
        std::memcpy(&bits, &want, 4);
        if (const uint32_t old = ld<uint32_t>(t + 0x34); old != bits) {
            float was;
            std::memcpy(&was, &old, 4);
            log("p5r: longest frame the game clock follows %.0f -> %.0f ms", double(was) * 1e3, double(want) * 1e3);
            st<uint32_t>(t + 0x34, bits);
        }
    }
    static const int slow_ms = env_int("NX_P5R_SLOW_MS", 0);
    if (slow_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(slow_ms));

    // A frame is a new start in +0x48: its real length is the step between starts, the game's is +0x50.
    const uint64_t g = ld<uint64_t>(g_main_base + 0x2209f50);
    if (!g) return 0;
    static uint64_t real = 0, game = 0, frames = 0, cut = 0, longest = 0;
    static double steps = 0;
    static int lowest = 0, highest = 0;
    const uint64_t start = ld<uint64_t>(g + 0x48);
    if (start == last_start) return 0;
    prev_start = last_start;
    uint64_t r = 0;
    if (last_start && start > last_start) {
        const uint64_t d = ld<uint64_t>(g + 0x50);
        r = start - last_start;
        real += r, game += d, frames++;
        if (const int fps = target_fps(); fps > 0) {
            steps += kTicks / fps;
            lowest = lowest ? std::min(lowest, fps) : fps, highest = std::max(highest, fps);
        }
        if (d + 19200 < r) cut++;
        longest = std::max(longest, r);
    }
    last_start = start;
    if (real < 3 * uint64_t(kTicks)) return r;
    // Logged when the game is off real time or the device under the cap (the target then moves).
    const double fps = double(frames) * kTicks / double(real);
    if ((plat::kDiagnostics && high_rate_requested()) || game * 100 < real * 97 || std::abs(steps / double(real) - 1.0) > 0.02 || fps < cap_fps() * 0.95)
        log("p5r: game clock %.1f s, steps %.1f s in %.1f s real, %.1f fps (target %d-%d), %llu of %llu frames cut "
            "(longest %.0f ms)", double(game) / kTicks, steps / kTicks, double(real) / kTicks, fps, lowest, highest,
            (unsigned long long)cut, (unsigned long long)frames, double(longest) * 1e3 / kTicks);
    real = game = frames = cut = longest = 0, steps = 0, lowest = highest = 0;
    return r;
}


// The engine's running tasks by name (update list [[main+0x2209f50]+0x2c40], next at +0x80; name at [task+0x18],
// its length in the low half of +0x20). Seen on the tablet (2026-10-23, a trace from the title to Violet's battle):
// TITLE_DRAW on the title, MOVIE_DRAW in films, event_proc (with EventCtrlFade, EventCtrlPostEffect, EventSkip) in the
// 3D cutscenes, General_<field>_<n> with EventSkip in the scripted field scenes, battle (and BTL_<n>_EVENT) in battles.
// Every 4 frames g_scene says whether the target may follow the device (TITLE_DRAW or event_proc, and no battle).
// While a file named trace_tasks exists in the data folder (looked at every ~2 s), every change of the list is logged
// with the wall clock: `p5r: tasks HH:MM:SS (count) +added -removed`.
bool name_is(uint64_t name, uint32_t len, const char* want) {
    const size_t n = std::strlen(want);
    if (len != n || !name) return false;
    for (size_t k = 0; k < n; k++)
        if (char(ld<uint8_t>(name + k)) != want[k]) return false;
    return true;
}

#if defined(__ANDROID__) && defined(NX_P5R)
// main+406dbc asks main+5bcd44 whether action 74 will start or stop RUSH.
// It searches the battle controller's live effects for type 5 (main+651d9c).
static bool battle_rush_active(uint64_t work) {
    if (!assert_readable(work, 0x340)) return false;
    const uint64_t controller = ld<uint64_t>(work + 0x338);
    if (!assert_readable(controller, 0x30)) return false;
    const uint64_t effects = ld<uint64_t>(controller + 0x28);
    if (!assert_readable(effects, 8)) return false;
    uint64_t node = ld<uint64_t>(effects);
    for (int i = 0; node && i < 64; ++i) {
        if (!assert_readable(node, 0x38)) break;
        const uint64_t effect = ld<uint64_t>(node + 0x10);
        if (assert_readable(effect, 12) && ld<uint32_t>(effect + 8) == 5) return true;
        node = ld<uint64_t>(node + 0x30);
    }
    return false;
}

// KeyHelpMouseControl keeps disabled entries, including LB/RB in the casino.
// Identify the command group by its members, but only offer optional shortcuts
// with a live hit rectangle. The attack wheel itself isn't a key-help entry.
static unsigned battle_touch_page(uint64_t w) {
    constexpr unsigned battle = 0x200000;
    if (!assert_readable(w,0x1b0)) return battle;
    const uint64_t list = ld<uint64_t>(w+0x198), count = ld<uint64_t>(w+0x1a0);
    if (!count || count > 32 || !assert_readable(list,count*16)) return battle;
    bool commands = false, skills = false, target = false, ok = false, cancel = false;
    unsigned flags = 0;
    for (unsigned i=0; i<count; ++i) {
        const uint64_t entry = ld<uint64_t>(list+i*16+8);
        if (!assert_readable(entry,0x54)) continue;
        const uint64_t text = ld<uint64_t>(entry+0x18);
        const unsigned len = ld<uint32_t>(entry+0x20);
        if (!len || len > 48 || !assert_readable(text,len)) continue;
        const auto is = [&](const char* key){ return name_is(text,len,key); };
        commands |= is("KHELP_RUSH") || is("KHELP_INTEL") || is("KHELP_ASSIST_BATTLE");
        skills |= is("KHELP_PERSONA_STATE") || is("KHELP_PERSONA_PREV") || is("KHELP_PERSONA_NEXT");
        target |= is("KHELP_TARGET_L") || is("KHELP_TARGET_R");
        // Casino target OK and RUSH still accept clicks with state 2.
        const auto state = ld<uint8_t>(entry+0x40);
        if (state && !(state == 2 && (is("KHELP_OK") || is("KHELP_RUSH")))) continue;
        if (!(ld<float>(entry+0x4c)>0 && ld<float>(entry+0x50)>0)) continue;
        ok |= is("KHELP_OK");
        cancel |= is("KHELP_CANCEL");
        if (is("KHELP_ANALYZE")) flags |= 1;
        if (is("KHELP_INTEL")) flags |= 2;
        if (is("KHELP_ASSIST_BATTLE")) flags |= 4;
        if (is("KHELP_RUSH")) flags |= 8;
        if (is("KHELP_PERSONA_PREV")) flags |= 16;
        if (is("KHELP_PERSONA_NEXT")) flags |= 32;
        if (is("KHELP_TARGET_L")) flags |= 64;
        if (is("KHELP_TARGET_R")) flags |= 128;
        if (is("KHELP_PERSONA_STATE")) flags |= 256;
    }
    return battle | flags | (commands ? 0x400 : skills ? 0x800 : target ? 0x1000 : 0) |
           (ok ? 0x2000 : 0) | (cancel ? 0x4000 : 0);
}
#endif

// A scenario event's task: D<nn>_..._START (D00_01_e100_102_START, D00_01_e100_305_af_START; the whole scene, where
// EventSkip and General_* come and go: the cover runs and the wire swing run without them).
bool scenario_event(uint64_t name, uint32_t len) {
    if (!name || len < 10 || len > 63) return false;
    const auto* b = reinterpret_cast<const uint8_t*>(name);
    return b[0] == 'D' && b[1] >= '0' && b[1] <= '9' && b[2] >= '0' && b[2] <= '9' && b[3] == '_' &&
           std::memcmp(b + len - 6, "_START", 6) == 0;
}

// The scenario's own tasks between and around its events: the map's script (General_0150_003_100), which runs through a
// scene's events and the seconds between them, and the talking portraits' lip animation (bustupLipAnim00209600).
bool name_starts(uint64_t name, uint32_t len, const char* want) {
    const size_t n = std::strlen(want);
    if (len < n || !name) return false;
    for (size_t k = 0; k < n; k++)
        if (char(ld<uint8_t>(name + k)) != want[k]) return false;
    return true;
}

static std::string g_current_field_task;
static std::atomic<bool> g_intro_skip_active{false};
static bool g_intro_skip = false;
static void intro_skip_observe(plat::PadState& p) {
    if (!g_intro_skip_active || p.buttons || p.lx || p.ly || p.rx || p.ry) return;
    // Short pulses let the game handle its own skip prompt.
    if (plat::monotonic_ns() % 600'000'000ull < 180'000'000ull) p.buttons |= plat::kA;
}

void scan_tasks() {
    static int calls = 0;
    static bool trace = false;
    if (calls % 64 == 0) {
        bool now = false;
        if (const char* env = std::getenv("NX_P5R_TRACE_TASKS"); env && (env[0] == '1' || std::strcmp(env, "true") == 0))
            now = true;
        else if (FILE* f = plat::kDiagnostics ? plat::fopen_utf8(plat::data_root() + "/trace_tasks", "rb") : nullptr)
            now = true, std::fclose(f);
        if (now != trace) log("p5r: task trace %s", now ? "on" : "off");
        trace = now;
    }
    const bool request_high_rate = high_rate_requested();
    if (calls++ % 4 && !p5r_high_rate && !request_high_rate && !g_scene_boot && !g_scene_loading && !(bookmark_mode && (bookmark_active || !bookmark_started))) return;
    t_fast_load = FastLoad::Off;
    const bool was_high = p5r_high_rate;
    p5r_high_rate = false;
    const uint64_t g = ld<uint64_t>(g_main_base + 0x2209f50);
    if (!g) return;
    static std::vector<std::string> last;
    std::vector<std::string> cur;
    bool title = false, event = false, battle = false, skip = false, movie = false, logo = false;
    bool network = false, net_login = false, camp_main = false;
#if defined(__ANDROID__) && defined(NX_P5R)
    // Reuse the existing task walk. Only the touch deck needs subpage fields.
    static uint64_t next_page_sample = 0;
    const bool sample_page = plat::stick_only_layout() && plat::monotonic_ns() >= next_page_sample;
    unsigned step = 0, help = 0, map_page = 0, field_page = 0, title_step = 0;
    unsigned tutorial = 0, playback = 0, overlay_page = 0;
    bool simple_menu = false, panel_window = false, expanded_map = false;
    bool cover_filter = false, cover_run = false;
    unsigned field_action = 0;
    uint64_t key_help = 0;
    bool rush = false;
    bool script_movie = false;
    const uint64_t message = sample_page ? ld<uint64_t>(g_main_base + 0x22c1890) : 0;
#endif
    bool field_pad = false, field_camera = false, field_fade = false, general_script = false;
    bool event_skip = false, scenario_battle_01 = false;
    bool event_post_effect = false, event_ctrl_fade = false, map_scenario = false;
    std::string active_scenario_task, active_general_task;
    int n = 0;
    for (uint64_t t = ld<uint64_t>(g + 0x2c40); t && n < 400; t = ld<uint64_t>(t + 0x80), n++) {
        const uint64_t name = ld<uint64_t>(t + 0x18);
        const uint32_t len = ld<uint32_t>(t + 0x20);
        if (g_scene_boot && name_is(name, len, "GAME_SEQUENCE")) {
            // This build's sequence dispatcher reads task->work[0] at main+CB3B64.
            // State 9 starts the movie loading path; 14 handles New Game.
            const uint64_t work = ld<uint64_t>(t + 0x48);
            if (work) {
                const uint32_t state = ld<uint32_t>(work);
                if (state == 7) {
                    st<uint32_t>(work, bookmark_origin == 12 ? 9 : 14);
                    log("p5r: scene test boot: GAME_SEQUENCE 7 -> %d", bookmark_origin == 12 ? 9 : 14);
                }
                if (state > 7) g_scene_loading = false;
                if (state >= 7) g_scene_boot = false;
            }
        }
        if (request_high_rate) field_fade |= name_is(name, len, "fld_fade_sync");
        field_pad |= name_is(name, len, "fld Pad LOG");
        field_camera |= name_is(name, len, "field camera CTRL");
        event_skip |= name_is(name, len, "EventSkip");
        scenario_battle_01 |= name_is(name, len, "D00_SCENARIO_BATTLE_01") ||
                              name_is(name, len, "D00_03_SCENARIO_BATTLE_01");
        event_post_effect |= name_is(name, len, "EventCtrlPostEffect");
        event_ctrl_fade |= name_is(name, len, "EventCtrlFade");
        const bool scenario = scenario_event(name, len);
        map_scenario |= scenario;
        title = title || name_is(name, len, "TITLE_DRAW");
        event = event || name_is(name, len, "event_proc");
        if (g_scene_loading && name_is(name, len, "EventSkip")) {
            g_scene_loading = false;
            log("p5r: scene test ready: normal pacing");
        }
        if (name_is(name, len, "battle")) {
            battle = true;
#if defined(__ANDROID__) && defined(NX_P5R)
            if (sample_page) rush = battle_rush_active(ld<uint64_t>(t + 0x48));
#endif
        }
        camp_main = camp_main || name_is(name, len, "CAMP_MAIN");
#if defined(__ANDROID__) && defined(NX_P5R)
        // EventSkip: eligibility +8fde60, Auto +8fdf20, fast on/off +8fbb6c/+8fbca4.
        if (message && ld<uint64_t>(t + 0xb8) == message) {
            const uint64_t w = ld<uint64_t>(t + 0x48);
            if (assert_readable(w,0x90)) {
                const unsigned flags = ld<uint32_t>(w + 0x38);
                const uint64_t modal = ld<uint64_t>(g_main_base + 0x22c8f78);
                if (flags & 4) playback |= 0x100000;
                else if ((flags & 0xa0000020) == 0x20 && ld<uint8_t>(w + 0x34) &&
                         ld<uint8_t>(w + 0x35) && ld<int32_t>(w + 0x40) > 0 && !ld<uint8_t>(w + 0x8f) &&
                         (!modal || (assert_readable(modal,4) && ld<int32_t>(modal) <= 2)))
                    playback |= 0x40000 | ((flags & 0x40000000) ? 0x80000 : 0);
            }
        }
        if (sample_page && len == 16) {
            cover_filter |= name_is(name,len,"fld_cover_filter");
            cover_run |= name_is(name,len,"fld_pc_cover_run");
        }
        if (sample_page && (len == 9 || len == 19 || len == 8 || len == 10 || len == 21 || len == 16 || len == 17 || len == 14)) {
            const uint64_t w = ld<uint64_t>(t + 0x48);
            if (name_is(name,len,"name_entry") && assert_readable(w,0xa9)) {
                // RT cycles both alphabets. +a8 fades in with the name confirmation prompt.
                const auto alphabet = ld<uint32_t>(w+0x20);
                overlay_page = alphabet == 0x10002 ? 19 : alphabet == 0x20001 ? 20 : 21;
                if (ld<uint8_t>(w+0xa8) == 0xff) overlay_page += 3;
            } else if (name_is(name,len,"CMP_DIFFICULT_SETTING")) overlay_page = 18;
            else if (name_is(name,len,"itfBacklogDraw") && assert_readable(w,16) &&
                     ld<uint32_t>(w+0xc) == 12) overlay_page = 17;
            else if (name_is(name,len,"FLD_PANEL_WIRE_TARGET") && assert_readable(w,0x22)) {
                // Target draw at +c60cc8 is gated by bit zero.
                if (ld<uint16_t>(w + 0x20) & 1) playback |= 0x400000;
            } else if (name_is(name,len,"CMP_SYSTEM_SIMPLE")) simple_menu = true;
            else if (name_is(name,len,"fld_panel_window")) panel_window = true;
            else if (name_is(name,len,"scrMoviePlayProc")) script_movie = true;
            else if (name_is(name,len,"fld_main") && assert_readable(w,0x1f4) &&
                     ld<uint32_t>(w) == 0x464d574b && ld<uint16_t>(w+0x1f0) == 150) {
                const auto area = ld<uint16_t>(w+0x1f2);
                if (area == 2 || area == 3) tutorial = 9 + area;
            } else if (name_is(name,len,"TITLE_DRAW") && assert_readable(w,4))
                title_step = ld<uint16_t>(w + 2);
            else if (name_is(name,len,"CAMP_MAIN") && assert_readable(w,8))
                step = ld<uint32_t>(w + 4) & 255;
            else if (name_is(name,len,"KeyHelpMouseControl") && assert_readable(w,0x28)) {
                key_help = w;
                help = ld<uint32_t>(w + 0x24) & 255;
            }
            else if (name_is(name,len,"fld_lmap") && assert_readable(w,0x24)) {
                const unsigned mode = ld<uint32_t>(w + 0x1c);
                map_page = mode == 320 ? 7 : mode == 1016 ? 8 : 9;
            } else if (name_is(name,len,"fld_panel") && assert_readable(w,0x140)) {
                unsigned kind = ld<uint32_t>(w + 0x138);
                expanded_map = assert_readable(w,0x244) && ld<uint32_t>(w + 0x240) == 8;
                if (ld<uint32_t>(w + 0xb4) & 1) {
                    field_page = kind == 5 ? 3 : kind ? 4 : 2;
                    const unsigned prompt = ld<uint32_t>(w + 0x13c);
                    // Active fld_panel ACTION prompts. A door and cover both use kind 4.
                    field_action = kind == 4 && prompt == 16 ? 0x4000000u :
                                   kind == 4 && prompt == 61 ? 0x2000000u :
                                   kind == 5 ? 0x800000u : kind ? 0x1000000u : 0u;
                }
            }
        }
#endif
        logo = logo || name_is(name, len, "LOGO_DRAW");
        network = network || name_is(name, len, "GAME_SEQUENCE_NEWTORK");
        net_login = net_login || name_is(name, len, "netLoginProc");
        const bool general = name_starts(name, len, "General_");
        general_script |= general;
        if (scenario && active_scenario_task.empty() && name && len && len < 64)
            for (uint32_t k = 0; k < len; k++) active_scenario_task += char(ld<uint8_t>(name + k));
        if (general && active_general_task.empty() && name && len && len < 64)
            for (uint32_t k = 0; k < len; k++) active_general_task += char(ld<uint8_t>(name + k));
        skip = skip || event_skip || scenario || general ||
               name_starts(name, len, "bustupLipAnim");
        movie = movie || name_is(name, len, "MOVIE_DRAW");
        if (!trace) continue;
        std::string str;
        if (name && len && len < 64)
            for (uint32_t k = 0; k < len; k++) str += char(ld<uint8_t>(name + k));
        for (char& ch : str) if (ch == ' ') ch = '_';
        cur.push_back(str.empty() ? "?" : str);
    }
    const std::string& active_script = active_scenario_task.empty() ? active_general_task : active_scenario_task;
    if (active_script != g_current_field_task) {
        g_current_field_task = active_script;
        log("p5r: active field map script: %s", g_current_field_task.c_str());
    }
    // Only the resource initialization before New Game can run unpaced. Keep the normal
    // cap from the scheduler onward, including the very first frame of the event.
    if (g_scene_loading) {
        static const auto started = plat::monotonic_ns();
        if (title || movie || battle || network || net_login || logo || plat::monotonic_ns() - started > 20'000'000'000ull)
            g_scene_loading = false;
        else if (g_scene_boot) t_fast_load = FastLoad::Boot;
        else if (event) t_fast_load = FastLoad::Shaders;
    }
    if (bookmark_mode && (bookmark_active || !bookmark_started)) {
        unsigned phase = title ? Title : movie ? Movie : logo ? Logo : (network || net_login) ? Network :
                         battle ? Battle : camp_main ? Camp : event ? Event : skip ? Skip : Other;
        std::lock_guard<std::mutex> lock(bookmark_mutex);
        if (bookmark_phase != phase) log("p5r bookmark: phase %u -> %u", bookmark_phase, phase);
        bookmark_phase = phase;
        if (phase != Movie) movie_reads = 0;
        // Fast title recording begins on the first title draw.
        if (bookmark_origin == 12 && !bookmark_active && title && !bookmark_started) {
            bookmark_active = true;
            bookmark_started = true;
            log("p5r bookmark: title started");
        }
    }
    static bool title_seen = false;
    const bool startup_ui = !title_seen && (network || net_login || logo || movie);
    title_seen = title_seen || title;
    if (g_intro_skip) {
        static uint64_t first = 0;
        const uint64_t now = plat::monotonic_ns();
        const bool eligible = !title_seen && !network && !net_login && !title && (logo || movie);
        if (eligible && !first) first = now;
        const bool active = eligible && now - first < 45'000'000'000ull;
        if (active != g_intro_skip_active) log("p5r intro skip: %s", active ? "active" : "inactive");
        g_intro_skip_active = active;
    }
    const bool touch_mouse_ui = title || camp_main || startup_ui;
    if (touch_mouse_ui != g_touch_mouse_ui) (void)plat::take_touch_mouse_delta();
    g_touch_mouse_ui = touch_mouse_ui;
    g_touch_mouse_event_or_battle = event || battle;
    plat::set_touch_mouse_ui_open(g_touch_mouse_ui);
#ifdef __ANDROID__
    bool camera_controls = field_pad && field_camera && !touch_mouse_ui && !event && !battle && !skip;
#ifdef NX_P5R
    static bool map_open = false;
    if (sample_page) {
        next_page_sample = plat::monotonic_ns() + 65000000;
        if (!map_page && panel_window && expanded_map) map_page = 14;
        map_open = map_page != 0 || simple_menu || overlay_page != 0;
        // 150/003 keeps the filter during scripted transfers, before B is available.
        const bool can_leave_cover = tutorial == 12 && field_pad && field_page == 2 && cover_filter && !cover_run;
        plat::set_touch_page(battle ? (battle_touch_page(key_help) | (rush ? 0x8000u : 0u)) : overlay_page ? overlay_page : playback | (camp_main ? (0x10000u | (step << 8) | help) :
            title ? (0x20000u | title_step) : simple_menu ? 15 : map_page ? map_page :
            (!title_seen || startup_ui) && !field_pad && !event && !script_movie ? 1 :
            (movie || script_movie) ? 13 : event ? 6 :
            can_leave_cover ? 16 :
            tutorial ? tutorial | field_action :
            field_pad && field_page ? ((scenario_battle_01 || skip ? 10 : field_page) | (field_action & 0x6000000u)) : 0));
    }
    camera_controls &= !map_open;
#endif
    plat::set_touch_field_camera(camera_controls);
#endif
    const bool scene = (title || event) && !battle;
    static const bool field_on = env_int("NX_P5R_FIELD_SCENES", 1) != 0;
    // Restrict discrete step pacing (cap, cap/2, cap/3 = 30, 15, 10) strictly to scripted field scenes (with EventSkip/General_*)
    // so free-roam palace exploration runs at full native 30 fps without artificial 15/10 fps clamping cliffs.
    const bool field = field_on && skip && !event && !title && !battle && !movie;
    if (scene != g_scene)
        log("p5r: scene %s (%s%s%s): the target %s", scene ? "starts" : "ends", title ? "title " : "", event ? "event " : "",
            battle ? "battle" : "", scene ? "follows the device" : "stays at 30 or more");
    if (field != g_field_scene)
        log("p5r: field scene %s: the target %s", field ? "starts" : "ends",
            field ? "follows the device in steps of the cap, a half or a third of it" : "stays at 30 or more");
#if defined(__ANDROID__)
    static bool previous_battle = false, have_memory_state = false;
    if (!have_memory_state || scene != g_scene || field != g_field_scene || battle != previous_battle)
        plat::notify_scene_memory();
    have_memory_state = true;
    previous_battle = battle;
#endif
    g_scene = scene, g_field_scene = field;
    // Allow the casino battle intros as soon as their scenario tasks are present.
    const bool battle_01_event = scenario_battle_01 && event && !battle;
    const bool eligible = request_high_rate && n < 400 && !g_scene_boot && !g_scene_loading &&
        !title && !movie && !logo && !network && !net_login;
    const bool realtime_event = event && event_post_effect && event_ctrl_fade && event_skip && !battle;
    const bool map_camera_script = map_scenario && field_pad && field_camera && !event;
    const bool known_scene = (!event || battle_01_event || realtime_event) && !field_fade &&
        (battle || (!skip && (camp_main || (field_pad && field_camera))) ||
         (general_script && event_skip && field_pad && field_camera) || battle_01_event || realtime_event || map_camera_script);
    // Bridge short task gaps and fades between realtime scenes. Never renew from a bridged frame.
    static uint64_t last_gate_ns = 0;
    if (eligible) {
        const uint64_t now = plat::monotonic_ns();
        if (known_scene) last_gate_ns = now;
        p5r_high_rate = known_scene || (was_high && ((!event && (!skip || general_script || field_fade || map_scenario || (field_pad && field_camera))) ||
            (event && !battle && ((event_post_effect && event_ctrl_fade) || map_scenario))) &&
            last_gate_ns && now - last_gate_ns <= 2'500'000'000ull);
    }
    if (!p5r_high_rate) last_gate_ns = 0;
    if (was_high != p5r_high_rate)
        log("p5r: adaptive cap %d (field=%d camp=%d)", cap_fps(), field_pad && field_camera, camp_main);
    if (plat::kDiagnostics && request_high_rate) {
        static bool have_gate = false, prev_battle = false, prev_event = false, prev_skip = false;
        static bool prev_movie = false, prev_camp = false, prev_field = false, prev_fade = false, prev_high = false;
        const bool field_gate = field_pad && field_camera;
        if (!have_gate || battle != prev_battle || event != prev_event || skip != prev_skip || movie != prev_movie ||
            camp_main != prev_camp || field_gate != prev_field || field_fade != prev_fade || p5r_high_rate != prev_high) {
            log("p5r: fps gate battle=%d event=%d skip=%d movie=%d camp=%d field=%d fade=%d high=%d cap=%d",
                battle, event, skip, movie, camp_main, field_gate, field_fade, p5r_high_rate, cap_fps());
            have_gate = true;
            prev_battle = battle, prev_event = event, prev_skip = skip, prev_movie = movie;
            prev_camp = camp_main, prev_field = field_gate, prev_fade = field_fade, prev_high = p5r_high_rate;
        }
    }
    // Films hide the 3D: the depth pyramid the culling reads need not come back to memory meanwhile (runtime).
    static bool paused = false;
    if (movie != paused) {
        paused = movie;
        nvn::linear_write_back_pause(movie);
        log("p5r: film %s: linear render target copies %s", movie ? "starts" : "ends", movie ? "paused" : "resume");
    }
    if (!trace) return;
    std::string added, removed;
    for (const std::string& x : cur) if (std::find(last.begin(), last.end(), x) == last.end()) added += " +" + x;
    for (const std::string& x : last) if (std::find(cur.begin(), cur.end(), x) == cur.end()) removed += " -" + x;
    if (added.empty() && removed.empty()) return;
    const std::time_t wall = std::time(nullptr);
    char hms[16] = "?";
    if (const std::tm* tm = std::localtime(&wall)) std::strftime(hms, sizeof hms, "%H:%M:%S", tm);
    log("p5r: tasks %s (%d)%s%s", hms, n, added.c_str(), removed.c_str());
    last = std::move(cur);
}

// A/V sync (the runtime's av_sync): the logic time of the frame this thread is about to present. The setter runs on
// the render thread right before the present (main+1025c9c); the main thread hands a frame over and starts the next
// one, so the frame being presented is usually the one before the last start. When the last start is old (over 80 % of
// a frame ago: the main thread waited for this one) it is the last.
void frame_origin() {
    if (!last_start) return;
    const uint64_t now = system_tick();
    uint64_t origin = last_start;
    if (prev_start && prev_start < last_start && now > last_start &&
        (now - last_start) * 5 < (last_start - prev_start) * 4)
        origin = prev_start;
    frame_origin_ns(origin * 10000 / 192);  // ticks (19.2 MHz) -> monotonic ns (system_tick())
}

static std::atomic<uint64_t> g_cull_eval{0}, g_cull_hidden{0};

// Bounded, read-only probes for the Switch mouse path. Installed before nnMain only
// when NX_P5R_MOUSE_TRACE=1. Each hook chains to the original exactly once.
static std::atomic<uint32_t> g_mouse_peripheral_lines{0};
static std::atomic<uint32_t> g_mouse_update_lines{0};
static std::atomic<uint32_t> g_mouse_hit_lines{0};
static std::atomic<uint32_t> g_mouse_camera_lines{0};
static std::atomic<bool> g_mouse_test_x_used{false};
static uint64_t g_mouse_peripheral_hook = 0;
static uint64_t g_mouse_update_hook = 0;
static uint64_t g_mouse_hit_hook = 0;
static uint64_t g_mouse_camera_hook = 0;
static uint64_t g_mouse_device_type_hook = 0;
static uint64_t g_mouse_relative_state_hook = 0;
static thread_local bool g_touch_camera_override = false;

bool touch_mouse_mode_enabled();
bool touch_click_enabled() {
    const char* mode = std::getenv("NX_CAMERA_MODE");
    return touch_mouse_mode_enabled() || (mode && (!std::strcmp(mode, "float") || !std::strcmp(mode, "fixed")));
}

void mouse_peripheral_trace(CPU& c) {
    const uint64_t peripheral = c.x[0];
    const uint32_t type_before = peripheral ? ld<uint32_t>(peripheral + 0x20) : 0xffffffffu;
    const uint32_t active_before = peripheral ? ld<uint32_t>(peripheral + 0x24) : 0xffffffffu;
    if (touch_click_enabled() && g_main_base) {
        const auto state = plat::touch_mouse_state();
        static thread_local int previous_x = 0, previous_y = 0;
        const int x = int(uint32_t(state.x) * state.window_width / 65535);
        const int y = int(uint32_t(state.y) * state.window_height / 65535);
        const int16_t dx = int16_t(std::clamp(x - previous_x, -32768, 32767));
        const int16_t dy = int16_t(std::clamp(y - previous_y, -32768, 32767));
        previous_x = x;
        previous_y = y;

        // FB7E70 checks these window deltas when PeripheralManager selects the mouse mode.
        auto* const window_dx = reinterpret_cast<void*>(g_main_base + 0x2326f28);
        auto* const window_dy = reinterpret_cast<void*>(g_main_base + 0x2326f2c);
        const int16_t saved_dx = ld<int16_t>(g_main_base + 0x2326f28);
        const int16_t saved_dy = ld<int16_t>(g_main_base + 0x2326f2c);
        if (dx) std::memcpy(window_dx, &dx, sizeof(dx));
        if (dy) std::memcpy(window_dy, &dy, sizeof(dy));
        call(c, g_mouse_peripheral_hook);
        if (dx) std::memcpy(window_dx, &saved_dx, sizeof(saved_dx));
        if (dy) std::memcpy(window_dy, &saved_dy, sizeof(saved_dy));
    } else {
        call(c, g_mouse_peripheral_hook);
    }
    const uint32_t type_after = peripheral ? ld<uint32_t>(peripheral + 0x20) : 0xffffffffu;
    const uint32_t active_after = peripheral ? ld<uint32_t>(peripheral + 0x24) : 0xffffffffu;
    const uint32_t line = g_mouse_peripheral_lines.fetch_add(1, std::memory_order_relaxed);
    if (line < 160 && (type_before != type_after || active_before != active_after || line < 4))
        log("p5r mouse trace peripheral n=%u p=%llx type=%u->%u active=%u->%u",
            line, (unsigned long long)peripheral, type_before, type_after, active_before, active_after);
}

bool touch_mouse_mode_enabled() {
    const char* mode = std::getenv("NX_CAMERA_MODE");
    const char* legacy = std::getenv("NX_TOUCH_MOUSE");
    return plat::physical_mouse_active() || (mode && (std::strcmp(mode, "touch") == 0 || std::strcmp(mode, "swipe") == 0))
            || (legacy && std::strcmp(legacy, "1") == 0);
}

void mouse_update_trace(CPU& c) {
    const uint64_t manager = c.x[0];
    const uint32_t x = manager ? ld<uint32_t>(manager + 0x58) : 0;
    const uint32_t y = manager ? ld<uint32_t>(manager + 0x5c) : 0;
    const uint32_t count = manager ? ld<uint32_t>(manager + 0x28) : 0;
    bool touch_mouse_click = false;
    static uint8_t touch_mouse_click_frames = 0;
    static bool touch_mouse_click_release_pending = false;
    const bool physical = plat::physical_mouse_active();
    const auto mouse = physical ? plat::take_mouse_buttons() : plat::MouseButtons{};
    static bool was_physical = false;
    if (physical || was_physical) {
        touch_mouse_click_frames = 0;
        touch_mouse_click_release_pending = false;
        // F25DF8 consumes bits 0/1; F25DD8 reads a signed 16-bit scroll delta.
        std::memcpy(reinterpret_cast<void*>(g_main_base + 0x2326f38), &mouse.buttons, sizeof(mouse.buttons));
        std::memcpy(reinterpret_cast<void*>(g_main_base + 0x2326f20), &mouse.wheel, sizeof(mouse.wheel));
        was_physical = physical;
    }
    if (touch_click_enabled()) {
        const bool queued_click = plat::take_touch_mouse_click();
        if (!physical && queued_click && manager && count) touch_mouse_click_frames = 2;
        if (!manager || !count) {
            touch_mouse_click_frames = 0;
            touch_mouse_click_release_pending = false;
            const uint8_t released = 0;
            std::memcpy(reinterpret_cast<void*>(g_main_base + 0x2326f38), &released, sizeof(released));
        }
    }
    if (touch_click_enabled() && manager && count) {
        const auto state = plat::touch_mouse_state();
        const float width = ld<float>(manager + 0x10);
        const float height = ld<float>(manager + 0x14);
        if (width && height) {
            const float window_width = state.window_width ? state.window_width : width;
            const float window_height = state.window_height ? state.window_height : height;
            const float screen_x = float(state.x) * window_width / 65535.0f;
            const float screen_y = float(state.y) * window_height / 65535.0f;
            float viewport_width = window_width, viewport_height = window_height;
            float viewport_x = 0.0f, viewport_y = 0.0f;
            const char* stretch_env = std::getenv("NX_STRETCH");
            const bool stretch = stretch_env && (stretch_env[0] == '1' || std::strcmp(stretch_env, "true") == 0);
            if (!stretch) {
                const float scale = std::min(window_width / width, window_height / height);
                viewport_width = width * scale;
                viewport_height = height * scale;
                viewport_x = (window_width - viewport_width) * 0.5f;
                viewport_y = (window_height - viewport_height) * 0.5f;
            }
            const uint16_t mouse_x = uint16_t(std::clamp((screen_x - viewport_x) * width / viewport_width,
                                                         0.0f, width - 1.0f));
            const uint16_t mouse_y = uint16_t(std::clamp((screen_y - viewport_y) * height / viewport_height,
                                                         0.0f, height - 1.0f));
            touch_mouse_click = touch_mouse_click_frames != 0;
            if (touch_mouse_click_frames) --touch_mouse_click_frames;
            const uint8_t mouse_buttons = physical ? mouse.buttons : (touch_mouse_click ? 1u : 0u);
            std::memcpy(reinterpret_cast<void*>(g_main_base + 0x2326f10), &mouse_x, sizeof(mouse_x));
            std::memcpy(reinterpret_cast<void*>(g_main_base + 0x2326f14), &mouse_y, sizeof(mouse_y));
            std::memcpy(reinterpret_cast<void*>(g_main_base + 0x2326f38), &mouse_buttons, sizeof(mouse_buttons));
            static std::atomic<uint64_t> previous_touch_mouse{~uint64_t(0)};
            const uint64_t packed = (uint64_t(mouse_x) << 33) | (uint64_t(mouse_y) << 1) | uint64_t(mouse_buttons);
            if (!physical && previous_touch_mouse.exchange(packed, std::memory_order_relaxed) != packed)
                log("p5r touch mouse state x=%u y=%u button=%u", mouse_x, mouse_y, mouse_buttons);
            static std::atomic<uint32_t> touch_mouse_updates{0};
            const uint32_t n = touch_mouse_updates.fetch_add(1, std::memory_order_relaxed);
            if (n < 32) log("p5r touch mouse update n=%u raw=%u,%u button=%u size=%.1f,%.1f",
                            n, mouse_x, mouse_y, mouse_buttons, double(width), double(height));
            if (touch_mouse_click)
                log("p5r touch mouse click down update ns=%llu remaining=%u button=%u",
                    (unsigned long long)plat::monotonic_ns(), touch_mouse_click_frames, unsigned(mouse_buttons));
            else if (touch_mouse_click_release_pending)
                log("p5r touch mouse click up update ns=%llu button=%u",
                    (unsigned long long)plat::monotonic_ns(), unsigned(mouse_buttons));
        } else touch_mouse_click_frames = 0;
    }
    static const int test_x = [] {
        const char* e = std::getenv("NX_P5R_MOUSE_TEST_X");
        if (!e || !*e) return -1;
        char* end = nullptr;
        const long value = std::strtol(e, &end, 10);
        return end != e && *end == '\0' && value >= 0 && value < 1920 ? int(value) : -1;
    }();
    uint16_t saved_x = 0;
    bool injected = false;
    bool expected = false;
    if (test_x >= 0 && g_mouse_test_x_used.compare_exchange_strong(expected, true, std::memory_order_relaxed)) {
        const uint64_t input_x_addr = g_main_base + 0x2326f10;
        auto* input_x = reinterpret_cast<void*>(input_x_addr);
        std::memcpy(&saved_x, input_x, sizeof(saved_x));
        const uint16_t value = uint16_t(test_x);
        std::memcpy(input_x, &value, sizeof(value));
        injected = true;
        log("p5r mouse trace test-x injected value=%u saved=%u addr=%llx", value, saved_x,
            (unsigned long long)input_x_addr);
    }
    call(c, g_mouse_update_hook);
    if (mouse.wheel) {
        const int16_t zero = 0;
        std::memcpy(reinterpret_cast<void*>(g_main_base + 0x2326f20), &zero, sizeof(zero));
    }
    if (touch_mouse_click && touch_mouse_click_frames == 0) {
        const uint8_t released = 0;
        std::memcpy(reinterpret_cast<void*>(g_main_base + 0x2326f38), &released, sizeof(released));
        touch_mouse_click_release_pending = true;
        log("p5r touch mouse click release ns=%llu", (unsigned long long)plat::monotonic_ns());
    } else if (!touch_mouse_click && touch_mouse_click_release_pending) {
        touch_mouse_click_release_pending = false;
    }
    if (injected) std::memcpy(reinterpret_cast<void*>(g_main_base + 0x2326f10), &saved_x, sizeof(saved_x));
    const uint32_t line = g_mouse_update_lines.fetch_add(1, std::memory_order_relaxed);
    if (line < 160 && (line < 4 || (x != (manager ? ld<uint32_t>(manager + 0x58) : 0) ||
                                   y != (manager ? ld<uint32_t>(manager + 0x5c) : 0))))
        log("p5r mouse trace update n=%u m=%llx listeners=%u xy=%08x,%08x",
            line, (unsigned long long)manager, count, manager ? ld<uint32_t>(manager + 0x58) : 0,
            manager ? ld<uint32_t>(manager + 0x5c) : 0);
}

// F27810 iterates this listener's entries. Fix the per-entry click action
// (+3C, copied by F22718) before dispatch, leaving pad mappings untouched.
static void fix_fusion_help(uint64_t work) {
    if (!work || ld<uint32_t>(work + 0x20) != 10) return;
    const auto label = ld<uint64_t>(work + 0x18);
    if (!assert_readable(label, 10) || !name_is(label, 10, "fclKeyHelp")) return;
    const auto list = ld<uint64_t>(work + 0x80), count = ld<uint64_t>(work + 0x88);
    if (!count || count > 10 || !assert_readable(list, count * 8)) return;
    for (unsigned i = 0; i < count; ++i) {
        const auto entry = ld<uint64_t>(list + i * 8);
        if (!assert_readable(entry, 0x40) || ld<uint32_t>(entry + 0x20) != 22) continue;
        const auto name = ld<uint64_t>(entry + 0x18);
        if (!assert_readable(name, 23) || ld<uint8_t>(name + 22)) continue;
        const auto original = ld<uint32_t>(entry + 0x3c);
        const uint32_t action = p5r::fusion_help_action(reinterpret_cast<const char*>(name), original);
        if (action != original && (vm_query(entry).perm & 2))
            std::memcpy(reinterpret_cast<void*>(entry + 0x3c), &action, sizeof(action));
    }
}

void mouse_hit_trace(CPU& c) {
    const uint64_t work = c.x[0];
    fix_fusion_help(work);
    call(c, g_mouse_hit_hook);
    if (touch_click_enabled() && work) {
        if (ld<uint64_t>(work + 0x100) || ld<uint64_t>(work + 0x110)) plat::mark_touch_mouse_ui_hit();
        const auto state = plat::touch_mouse_state();
        static std::atomic<uint64_t> previous{~uint64_t(0)};
        static std::atomic<uint32_t> touch_hit_lines{0};
        const uint64_t packed = (uint64_t(state.x) << 33) | (uint64_t(state.y) << 1) | uint64_t(state.left_down);
        if (previous.exchange(packed, std::memory_order_relaxed) != packed) {
            const uint32_t n = touch_hit_lines.fetch_add(1, std::memory_order_relaxed);
            if (n < 96) {
                const uint64_t vtable = ld<uint64_t>(work);
                const uint64_t vtable_offset = g_main_base && vtable >= g_main_base ? vtable - g_main_base : 0;
                log("p5r touch hit n=%u xy=%u,%u down=%u work=%llx vt=%llx flags=%08x hit100=%llx hit110=%llx",
                    n, state.x, state.y, unsigned(state.left_down), (unsigned long long)work,
                    (unsigned long long)vtable_offset, unsigned(ld<uint32_t>(work + 0x0c)),
                    (unsigned long long)ld<uint64_t>(work + 0x100),
                    (unsigned long long)ld<uint64_t>(work + 0x110));
            }
        }
    }
    const uint32_t line = g_mouse_hit_lines.fetch_add(1, std::memory_order_relaxed);
    if (line < 160 && (line < 4 || c.x[0]))
        log("p5r mouse trace hit n=%u work=%llx result=%llx",
            line, (unsigned long long)work, (unsigned long long)c.x[0]);
}

void mouse_camera_trace(CPU& c) {
    const uint64_t holder = c.x[0];
    uint64_t input_x_addr = 0, input_y_addr = 0;
    bool injected = false;
    bool touch_delta_active = false;
    if (touch_mouse_mode_enabled() && g_main_base) {
        const auto delta = plat::take_touch_mouse_delta();
        const uint64_t manager = ld<uint64_t>(g_main_base + 0x22ab7f0);
        const float width = manager ? ld<float>(manager + 0x10) : 0.0f;
        const float height = manager ? ld<float>(manager + 0x14) : 0.0f;
        if (delta.physical && !g_touch_mouse_ui && !g_touch_mouse_event_or_battle && (delta.x || delta.y)) {
            // Captured Android mouse movement is already relative. Leave sensitivity to the game.
            const int16_t dx = int16_t(delta.x), dy = int16_t(delta.y);
            input_x_addr = g_main_base + 0x2326f18;
            input_y_addr = g_main_base + 0x2326f1c;
            std::memcpy(reinterpret_cast<void*>(input_x_addr), &dx, sizeof(dx));
            std::memcpy(reinterpret_cast<void*>(input_y_addr), &dy, sizeof(dy));
            injected = touch_delta_active = true;
        } else if (!g_touch_mouse_ui && delta.window_width && delta.window_height && width > 0.0f && height > 0.0f) {
            const float window_width = delta.window_width, window_height = delta.window_height;
            float viewport_width = window_width, viewport_height = window_height;
            const char* stretch_env = std::getenv("NX_STRETCH");
            const bool stretch = stretch_env && (stretch_env[0] == '1' || std::strcmp(stretch_env, "true") == 0);
            if (!stretch) {
                const float scale = std::min(window_width / width, window_height / height);
                viewport_width = width * scale;
                viewport_height = height * scale;
            }
            // Touch supplies displacement, but the game integrates it as a per-step camera control.
            // Preserve the 60 Hz response. Corridor swipe tests show a smaller gain is needed above 60.
            const int target = target_fps();
            const float hz = target > 0 ? float(std::clamp(target, 30, 120)) : 60.0f;
            const float gain = hz <= 60.0f ? hz / 60.0f : 1.0f + (hz - 60.0f) / 80.0f;
            const float touch_sensitivity = std::clamp(env_int("NX_TOUCH_CAMERA_SENS", 375), 0, 625) / 100.0f * gain;
            const int16_t dx = int16_t(std::clamp(float(delta.x) * window_width / 65535.0f * width / viewport_width *
                                                      touch_sensitivity,
                                                  -32768.0f, 32767.0f));
            const int16_t dy = int16_t(std::clamp(float(delta.y) * window_height / 65535.0f * height / viewport_height *
                                                      touch_sensitivity,
                                                  -32768.0f, 32767.0f));
            input_x_addr = g_main_base + 0x2326f18;
            input_y_addr = g_main_base + 0x2326f1c;
            std::memcpy(reinterpret_cast<void*>(input_x_addr), &dx, sizeof(dx));
            std::memcpy(reinterpret_cast<void*>(input_y_addr), &dy, sizeof(dy));
            injected = true;
            touch_delta_active = dx != 0 || dy != 0;
            if (delta.x || delta.y)
                log("p5r touch camera delta=%d,%d pixels=%d,%d", int(dx), int(dy), delta.x, delta.y);
        }
    }
    g_touch_camera_override = touch_delta_active;
    call(c, g_mouse_camera_hook);
    g_touch_camera_override = false;
    if (injected) {
        static uint32_t probes = 0;
        if (probes++ < 24) {
            const uint64_t camera = holder + 0x48;
            log("p5r mouse camera result relative=%u control=%.3f,%.3f flag=%u",
                unsigned(ld<uint32_t>(g_main_base + 0x2326f48) & 1),
                double(ld<float>(camera + 0x30c)), double(ld<float>(camera + 0x318)),
                unsigned(ld<uint8_t>(camera + 0x5b8)));
        }
        const int16_t zero = 0;
        std::memcpy(reinterpret_cast<void*>(input_x_addr), &zero, sizeof(zero));
        std::memcpy(reinterpret_cast<void*>(input_y_addr), &zero, sizeof(zero));
    }
    const uint32_t line = g_mouse_camera_lines.fetch_add(1, std::memory_order_relaxed);
    if (line < 160 && line < 8)
        log("p5r mouse trace camera n=%u holder=%llx", line, (unsigned long long)holder);
}

void mouse_device_type_trace(CPU& c) {
    call(c, g_mouse_device_type_hook);
    static int last = -1;
    const int actual = int(c.x[0]);
    if (actual != last) {
        log("p5r mouse camera device type=%d", actual);
        last = actual;
    }
    if (g_touch_camera_override) c.x[0] = 4;
}

void mouse_relative_state_trace(CPU& c) {
    call(c, g_mouse_relative_state_hook);
    static int last = -1;
    const int value = int(c.x[0] & 1);
    if (value != last) {
        log("p5r mouse camera relative state=%d", value);
        last = value;
    }
}

struct MeshBoundsSlot {
    uint64_t mesh = 0;
    uint64_t node = 0;
    uint32_t stamp = 0;
    float cx = 0.0f, cy = 0.0f, cz = 0.0f, radius = 0.0f;
    bool structural = false;
    uint8_t static_streak = 0;
};

void interval_setter_hook(CPU& c) {
    key_refresh_ready(c);
    scan_tasks();
    bool cursor_allowed = g_touch_mouse_ui || g_touch_mouse_event_or_battle;
    if (g_main_base && g_mouse_relative_state_hook)
        cursor_allowed = cursor_allowed || (ld<uint8_t>(g_main_base + 0x2326f48) & 1) == 0;
    plat::set_touch_mouse_cursor_allowed(cursor_allowed);
    const uint64_t period = game_clock();
    frame_origin();
    const int now = target_fps();
    int fps = forced_fps();
    const int interval = fps ? std::clamp(60 / fps, 1, 4) : (cap_fps() == 30 ? 2 : 1);
    if (!fps) fps = !auto_fps() ? cap_fps() : period ? paced_target(period, now) : (high_rate_requested() ? std::min(now, cap_fps()) : now);
    if (fps > 0 && now > 0 && now != fps) {
        static int last_logged_fps = 0;
        static uint64_t last_log_ns = 0;
        uint64_t now_ns = plat::monotonic_ns();
        static const bool trace_changes = [] {
            const char* e = std::getenv("NX_P5R_TRACE_PACING_CHANGES");
            return e && e[0] == '1';
        }();
        if ((trace_changes && fps != last_logged_fps) || (now_ns - last_log_ns > 2'000'000'000ull)) {
            log("p5r: target frame rate %d -> %d%s (field=%d scene=%d frame=%.1f ms task=%s)",
                now, fps, auto_fps() && !forced_fps() ? " (paced)" : "",
                g_field_scene, g_scene, double(period) * 1e3 / kTicks,
                g_current_field_task.c_str());
            last_logged_fps = fps;
            last_log_ns = now_ns;
        }
        set_target_fps(c, fps);
    }
    c.x[1] = uint32_t(interval);
    static int traced = 0;
    if (std::getenv("NX_P5R_TRACE_INTERVAL") && traced++ < 40)
        log("p5r: frame interval set to %u on %llx from %s", uint32_t(c.x[1]), (unsigned long long)c.x[0], describe(c.x[30]).c_str());
    call(c, g_interval_setter);

    static uint64_t last_cull_eval = 0, last_cull_hidden = 0;
    static uint64_t cull_log_frame = 0;
    if (++cull_log_frame % 300 == 0) {
        uint64_t ev = g_cull_eval.load(std::memory_order_relaxed);
        uint64_t hd = g_cull_hidden.load(std::memory_order_relaxed);
        uint64_t d_ev = ev - last_cull_eval;
        uint64_t d_hd = hd - last_cull_hidden;
        last_cull_eval = ev;
        last_cull_hidden = hd;
        if (d_ev > 0) {
            static const float s_log_scale = [] {
                const char* e = std::getenv("NX_P5R_DIST_SCALE");
                return e ? std::clamp(float(std::atof(e)), 0.5f, 3.0f) : 1.0f;
            }();
            log("p5r: distance culling: %llu of %llu visible meshes culled (%.1f%%, scale %.2fx) over 300 frames",
                (unsigned long long)d_hd, (unsigned long long)d_ev, 100.0 * double(d_hd) / double(d_ev), s_log_scale);
        }
    }
}

// NX_P5R_CULL_CHECK=1 (PROGRESO 72): P5R's per-model culling job (main+ab0f50(job), job = {model, states}, run by
// the job threads through the table) re-tests each mesh every 8 frames: its bounds (mesh+0x90) are turned into an
// oriented box by main+a92c80 with the mesh's matrix (main+fa9460(mesh[8])), and main+a94870 tests the box against
// the 6 frustum planes ([main+0x22cd268], 32 bytes each: normal, then distance at +0x10); a box outside is hidden
// (bit 14 of mesh+0x20, reason 1 in the low bits of state+0x10). A box inside, for meshes with bit 6 of their state,
// then goes through occlusion (main+ab11d0, reason 2): its screen rectangle against the depth pyramid the GPU drew into
// pitch-linear R32F targets, read from guest memory (main+fdd6e0) - which the runtime never filled until the linear
// render target write-back. Hidden meshes are re-tested every frame. Here: for each mesh that this call newly hid for
// reason 1, the frustum test redone natively from the same box and planes (agreed with the guest code every time), the
// planes before and after the job (never changed during one), how often each model's job runs (every frame), and how
// long meshes stay hidden.
uint64_t g_cull_job = 0;  // the original job

uint64_t guest_fn(CPU& c, uint64_t fn, uint64_t a0, uint64_t a1 = 0, uint64_t a2 = 0) {
    CPU saved = c;
    c.x[0] = a0, c.x[1] = a1, c.x[2] = a2;
    c.x[31] = ((saved.x[31] - 0x400) & ~uint64_t(15));
    call(c, g_main_base + fn);
    const uint64_t r = c.x[0];
    c = saved;
    return r;
}

struct Planes {
    uint64_t ptr = 0;
    float p[6][4] = {};  // normal, distance
};

Planes read_planes(bool all = false) {
    Planes pl;
    pl.ptr = ld<uint64_t>(g_main_base + 0x22cd268);
    if (!pl.ptr) return pl;
    const int max_k = all ? 6 : 1;
    for (int k = 0; k < max_k; k++)
        for (int j = 0; j < 4; j++) {
            const uint32_t w = ld<uint32_t>(pl.ptr + 32 * k + (j < 3 ? 4 * j : 16));
            std::memcpy(&pl.p[k][j], &w, 4);
        }
    return pl;
}

// The plane that rejects the box (b: centre, 3 axes at 4/8/12, half sizes at 16..18), or -1.
int reject_plane(const Planes& pl, const float* b, float* dist = nullptr, float* radius = nullptr) {
    for (int k = 0; k < 6; k++) {
        const float* p = pl.p[k];
        const float r = b[16] * std::fabs(p[0] * b[4] + p[1] * b[5] + p[2] * b[6]) +
                        b[17] * std::fabs(p[0] * b[8] + p[1] * b[9] + p[2] * b[10]) +
                        b[18] * std::fabs(p[0] * b[12] + p[1] * b[13] + p[2] * b[14]);
        const float d = p[0] * b[0] + p[1] * b[1] + p[2] * b[2] - p[3];
        if (d <= -r) {
            if (dist) *dist = d, *radius = r;
            return k;
        }
    }
    return -1;
}

void cull_job_hook(CPU& c) {
    const uint64_t job = c.x[0];
    if (!job) return;
    const uint64_t model = ld<uint64_t>(job), states = ld<uint64_t>(job + 8);
    const uint64_t sp = c.x[31];
    static const bool trace_cull = std::getenv("NX_P5R_CULL_CHECK") != nullptr;
    const Planes before = trace_cull ? read_planes(true) : Planes{};
    call(c, g_cull_job);
    const Planes after = read_planes(trace_cull);
    const uint64_t list = model ? ld<uint64_t>(model + 0x38) : 0;
    if (!list || !states) return;

    static const bool dist_cull_on = [] {
        const char* e = std::getenv("NX_P5R_DIST_CULL");
        return e && e[0] == '1';
    }();
    static const float dist_cull_scale = [] {
        const char* e = std::getenv("NX_P5R_DIST_SCALE");
        if (e) return std::clamp(float(std::atof(e)), 0.5f, 3.0f);
        return 1.0f;  // Default 1.0x for lowend-r50 proven distance curve
    }();

    if (dist_cull_on && after.ptr) {
        const int n = int(ld<uint32_t>(list + 8));
        const int64_t stride = int32_t(ld<uint32_t>(list + 4)), sstride = int32_t(ld<uint32_t>(states + 4));
        const uint64_t arr = ld<uint64_t>(list + 0x10), sarr = ld<uint64_t>(states + 0x10);
        if (arr && sarr && stride > 0 && sstride > 0) {
            const float* p = after.p[0];  // Near plane normal (p[0], p[1], p[2]) and distance (p[3])
            const uint64_t box = (sp - 0x200) & ~uint64_t(15);
            thread_local MeshBoundsSlot tl_bounds_cache[4096];
            const uint64_t cur_p = nvn::presents_recorded();
            uint64_t last_node = 0;
            uint64_t last_matrix = 0;

            for (int i = 0; i < n && i < 4096; i++) {
                const uint64_t mesh = ld<uint64_t>(arr + stride * i);
                if (!mesh) continue;
                uint32_t flags = ld<uint32_t>(mesh + 0x20);
                if ((flags >> 14) & 1) continue;  // Already hidden by engine frustum/occlusion culling

                const uint64_t node = ld<uint64_t>(mesh + 8);
                const uint64_t local_bounds = mesh + 0x90;
                if (!node || !local_bounds) continue;
                g_cull_eval.fetch_add(1, std::memory_order_relaxed);

                MeshBoundsSlot& slot = tl_bounds_cache[((mesh >> 5) ^ (mesh >> 17)) & 4095];
                const uint32_t shift = (slot.mesh == mesh && slot.node == node && slot.static_streak >= 2) ? 9u : 5u;
                const uint32_t cur_stamp = uint32_t((cur_p + (mesh >> 6)) >> shift) + 1u;
                float b0, b1, b2, radius;
                bool structural = false;
                if (slot.mesh == mesh && slot.node == node && slot.stamp == cur_stamp) {
                    b0 = slot.cx;
                    b1 = slot.cy;
                    b2 = slot.cz;
                    radius = slot.radius;
                    structural = slot.structural;
                } else {
                    CPU scratch = c;
                    scratch.x[31] = sp;
                    uint64_t matrix = (node == last_node) ? last_matrix : guest_fn(scratch, 0xfa9460, node);
                    if (!matrix) continue;
                    last_node = node;
                    last_matrix = matrix;
                    guest_fn(scratch, 0xa92c80, box, local_bounds, matrix);

                    b0 = ld<float>(box);
                    b1 = ld<float>(box + 4);
                    b2 = ld<float>(box + 8);
                    const float r16 = std::fabs(ld<float>(box + 16 * 4));
                    const float r17 = std::fabs(ld<float>(box + 17 * 4));
                    const float r18 = std::fabs(ld<float>(box + 18 * 4));
                    if (!std::isfinite(r16) || !std::isfinite(r17) || !std::isfinite(r18)) continue;
                    radius = std::sqrt(r16 * r16 + r17 * r17 + r18 * r18);
                    const float max_e = std::max({r16, r17, r18});
                    const float min_e = std::min({r16, r17, r18});
                    structural = (max_e >= 6.5f) || (max_e >= 2.5f && max_e > 4.5f * std::max(min_e, 0.01f));
                    uint8_t streak = 0;
                    if (slot.mesh == mesh && slot.node == node &&
                        std::fabs(b0 - slot.cx) < 1e-3f && std::fabs(b1 - slot.cy) < 1e-3f &&
                        std::fabs(b2 - slot.cz) < 1e-3f && std::fabs(radius - slot.radius) < 1e-3f) {
                        streak = std::min<uint8_t>(slot.static_streak + 1, 10);
                    }
                    const uint32_t next_shift = (streak >= 2) ? 9u : 5u;
                    const uint32_t next_stamp = uint32_t((cur_p + (mesh >> 6)) >> next_shift) + 1u;
                    slot = {mesh, node, next_stamp, b0, b1, b2, radius, structural, streak};
                }

                // Signed distance of box center and closest surface point from near plane along camera view axis
                const float view_dist = p[0] * b0 + p[1] * b1 + p[2] * b2 - p[3];
                const float near_dist = view_dist - radius;
                if (!std::isfinite(view_dist) || view_dist <= 10.0f || near_dist <= 7.5f) continue;

                // Protect planar structural geometry (walls, floors, ceilings, road slabs) and massive shells
                const float struct_limit = (near_dist < 18.0f) ? 8.0f : (near_dist < 30.0f ? 14.0f : 18.0f);
                if (structural || radius >= struct_limit) continue;

                const float ratio = radius / view_dist;
                bool cull = false;
                if (view_dist < 20.0f) {
                    if (radius < 0.45f * dist_cull_scale || ratio < 0.025f * dist_cull_scale) cull = true;
                } else if (view_dist < 40.0f) {
                    if (radius < 0.85f * dist_cull_scale || ratio < 0.025f * dist_cull_scale) cull = true;
                } else {
                    if (radius < 2.0f * dist_cull_scale || ratio < 0.030f * dist_cull_scale) cull = true;
                }

                if (cull) {
                    g_cull_hidden.fetch_add(1, std::memory_order_relaxed);
                    flags |= (1u << 14);
                    st<uint32_t>(mesh + 0x20, flags);
                    st<uint8_t>(sarr + sstride * i + 0x10, 1);
                }
            }
        }
    }

    if (!trace_cull) return;

    static std::mutex lock;
    static std::unordered_map<uint64_t, bool> hidden_before;
    static std::unordered_map<uint64_t, uint64_t> hidden_since;  // mesh -> frame it was hidden
    struct ModelRuns {
        uint64_t last = 0, runs = 0, max_gap = 0;
    };
    static std::unordered_map<uint64_t, ModelRuns> model_runs;
    static uint64_t next_stats = 0;
    static int logged = 0;
    std::lock_guard lk(lock);
    const uint64_t frame = nvn::presents_recorded();
    ModelRuns& mr = model_runs[model];
    const uint64_t gap = mr.last ? frame - mr.last : 0;
    if (mr.last) mr.max_gap = std::max(mr.max_gap, gap);
    mr.last = frame, mr.runs++;
    if (frame >= next_stats) {  // how often each model's job runs: those that skipped frames
        next_stats = frame + 300;
        int slow = 0;
        std::string list;
        for (auto& [m, r] : model_runs)
            if (r.max_gap > 1 && slow++ < 12) {
                char b[80];
                std::snprintf(b, sizeof b, " %llx:%llu runs, max gap %llu", (unsigned long long)m,
                              (unsigned long long)r.runs, (unsigned long long)r.max_gap);
                list += b;
            }
        log("p5r cull jobs: frame %llu, %zu models, %d with gaps:%s", (unsigned long long)frame, model_runs.size(), slow,
            list.c_str());
        for (auto& [m, r] : model_runs) r.runs = r.max_gap = 0;
    }
    const int n = int(ld<uint32_t>(list + 8));
    const int64_t stride = int32_t(ld<uint32_t>(list + 4)), sstride = int32_t(ld<uint32_t>(states + 4));
    const uint64_t arr = ld<uint64_t>(list + 0x10), sarr = ld<uint64_t>(states + 0x10);
    int hides = 0;
    for (int i = 0; i < n && i < 4096; i++) {
        const uint64_t mesh = ld<uint64_t>(arr + stride * i);
        if (!mesh) continue;
        const bool hidden = ld<uint32_t>(mesh + 0x20) >> 14 & 1;
        const uint32_t reason = ld<uint8_t>(sarr + sstride * i + 0x10) & 3;
        bool& was = hidden_before[mesh];
        const bool newly = hidden && !was;
        if (!hidden && was && frame >= 600 && logged <= 6000) {  // shown again: how long it stayed hidden
            const uint64_t since = hidden_since[mesh];
            if (since && frame - since >= 4) {
                logged++;
                log("p5r cull: frame %llu model %llx mesh %llx shown after %llu frames hidden (job gap %llu)",
                    (unsigned long long)frame, (unsigned long long)model, (unsigned long long)mesh,
                    (unsigned long long)(frame - since), (unsigned long long)gap);
            }
        }
        if (newly) hidden_since[mesh] = frame;
        was = hidden;
        if (!newly || reason != 1 || frame < 600 || logged > 6000) continue;
        // The box, through the game's own code, into a scratch area below the job's stack.
        const uint64_t box = (sp - 0x200) & ~uint64_t(15);
        CPU scratch = c;
        scratch.x[31] = sp;
        const uint64_t matrix = guest_fn(scratch, 0xfa9460, ld<uint64_t>(mesh + 8));
        guest_fn(scratch, 0xa92c80, box, mesh + 0x90, matrix);
        float b[19];
        for (int k = 0; k < 19; k++) {
            const uint32_t w = ld<uint32_t>(box + 4 * k);
            std::memcpy(&b[k], &w, 4);
        }
        float d = 0, r = 0;
        const int kb = reject_plane(before, b, &d, &r), ka = reject_plane(after, b);
        logged++, hides++;
        log("p5r cull: frame %llu model %llx mesh %llx: plane %d (after the job: %d) dist %g radius %g centre %g %g %g "
            "half %g %g %g", (unsigned long long)frame, (unsigned long long)model, (unsigned long long)mesh, kb, ka,
            d, r, b[0], b[1], b[2], b[16], b[17], b[18]);
    }
    if (hides) {
        bool same = before.ptr == after.ptr;
        for (int k = 0; k < 6; k++)
            for (int j = 0; j < 4; j++) same = same && before.p[k][j] == after.p[k][j];
        const auto& p = before.p;
        log("p5r cull planes: frame %llu, %d hidden; planes at %llx%s: near %g %g %g %g far %g %g %g %g | %g %g %g %g "
            "| %g %g %g %g | %g %g %g %g | %g %g %g %g", (unsigned long long)frame, hides, (unsigned long long)before.ptr,
            same ? "" : " (CHANGED during the job)", p[0][0], p[0][1], p[0][2], p[0][3], p[1][0], p[1][1], p[1][2], p[1][3],
            p[2][0], p[2][1], p[2][2], p[2][3], p[3][0], p[3][1], p[3][2], p[3][3], p[4][0], p[4][1], p[4][2], p[4][3],
            p[5][0], p[5][1], p[5][2], p[5][3]);
    }
}

}  // namespace

NX_HLE("fputs", fputs_logged);

NX_HLE("glslcInitialize", glslc_fail);
NX_HLE("glslcCompile", glslc_fail);
NX_HLE("glslcCompilePreSpecialized", glslc_fail);
NX_HLE("glslcCompileSpecialized", glslc_fail);
NX_HLE("glslcFinalize", glslc_nop);
NX_HLE("glslcSetAllocator", glslc_nop);
NX_HLE("glslcGetDefaultOptions", glslc_nop);
NX_HLE("glslcGetVersion", glslc_nop);

static bool prepare_scene_test(const char* build) {
    const int id = env_int("P5R_SCENE_TEST", 0);
    if (!plat::kDiagnostics || (id != 101 && id != 104 && id != 150 && id != 11 && id != 12 && id != 13) || !build || std::strcmp(build, "708BCACA873EA32B")) return false;
    const auto* mod = module_at(kModuleBase);
    if (!mod || mod->base != kModuleBase || mod->info->text_size != 0x13187f0 ||
        ld<uint32_t>(mod->base + 0xcb3b64) != 0xf9402415 || ld<uint32_t>(mod->base + 0xcb3fe8) != 0x528001c8 ||
        ((id == 12 || id == 13) && ld<uint32_t>(mod->base + 0xcb3d78) != 0x52800641))
        return false;

    if (id >= 11 && id <= 13) {
        const char* dir = std::getenv("P5R_BOOKMARK_DIR");
        if (!dir || (std::strncmp(dir, "/data/user/", 11) && std::strncmp(dir, "/data/data/", 11))) return false;
        bookmark_path = std::string(dir) + "/p5r-bookmark.bin";
        bookmark_origin = id;
        if (id == 13) {
            FILE* f = std::fopen(bookmark_path.c_str(), "rb");
            if (!f) return false;
            uint32_t header[4]{};
            bool ok = std::fread(header, sizeof(header), 1, f) == 1 && header[0] == 0x50355242 &&
                      header[1] == 1 && (header[2] == 11 || header[2] == 12) && header[3] > 0 && header[3] <= 200000;
            if (ok) {
                bookmark_runs.resize(header[3]);
                ok = std::fread(bookmark_runs.data(), sizeof(BookmarkRun), header[3], f) == header[3] &&
                     std::fgetc(f) == EOF && !std::ferror(f);
                for (const auto& r : bookmark_runs) if (r.phase > Skip || !r.reads || r.reads > 1000000) ok = false;
            }
            std::fclose(f);
            if (!ok) { bookmark_runs.clear(); return false; }
            bookmark_origin = header[2];
        }
        bookmark_mode = id;
        bookmark_active = bookmark_origin != 12;
        bookmark_started = bookmark_active.load();
        game::pad_observer = bookmark_observe;
        log("p5r bookmark: armed mode=%d origin=%d", id, bookmark_origin);
        return bookmark_origin == 12;
    }
    // Only this launch sees the alternate scheduler. Normal launches ignore the underscore directory.
    const auto path = plat::data_root() + "/mods/_P5RSceneBench/" + std::to_string(id) + ".CPK";
    FILE* file = plat::fopen_utf8(path, "rb");
    if (!file) return false;
    const size_t pack_size = id == 150 ? 33187032 : 33178288;
    std::string pack(pack_size, '\0');  // 150: early3.CPK size; others retain the original limit.
    const auto size = std::fread(pack.data(), 1, pack.size(), file);
    const bool exact = size == pack.size() && std::fgetc(file) == EOF && !std::ferror(file);
    std::fclose(file);
    if (!exact || pack.compare(0, 4, "CPK ") != 0) return false;
    add_virtual_file("CPK/PATCH1.CPK", std::move(pack));
    if (id == 150) log("p5r: casino transformation test boot armed from 150.CPK alias");
    else log("p5r: scene test boot armed for %d_001", id);
    return true;
}

// CONFIG routing for the verified Switch build.
static bool g_key_build_ok = false;
static bool g_native_game_config = false;
static bool g_config_compact = false;
static std::atomic<uint64_t> g_title_config_parent{0};
static bool g_title_config_safe = false;
static uint64_t g_config_resource = 0;
static thread_local bool t_title_resource_match = false;
static uint64_t g_config_ctor = 0;
static uint64_t g_config_nav = 0, g_config_select = 0, g_config_label = 0, g_config_hit = 0, g_config_rect = 0;
static uint64_t g_key_query_original = 0;
static uint64_t g_save_export = 0, g_save_load = 0, g_key_apply = 0;
static uint64_t g_system_decode = 0;
static uint64_t g_system_load = 0, g_system_parse = 0;
static uint64_t g_pad_lookup = 0;
static uint64_t g_pad_construct = 0;
static uint64_t g_keyboard_name_hook = 0;
static uint64_t g_keyboard_pack_hook = 0, g_keyboard_category_hook = 0;
static p5r_pad_test::KeyboardPack g_keyboard_pack;
static std::mutex g_keyboard_pack_lock;
static bool g_keyboard_pack_attempted = false;
static std::atomic<uint64_t> g_keyboard_resource{0};
static bool g_pad_zr_trial = false;
static bool g_pad_style_ready = false, g_pad_trace = false;
static p5r_pad_test::View g_pad_view;
// Experimental live display resources. Original game descriptors remain owned
// by the game; alternate textures and descriptor copies live until process exit.
static constexpr unsigned kLiveModes = plat::PromptCount - 1;
static constexpr size_t kLiveDescriptorBytes = 68 * 7 * kLiveModes * 0x20;

struct LivePadEntry {
    uint64_t owner = 0, original = 0;
    uint64_t texture[kLiveModes]{};
    std::array<uint32_t, 4> crop[kLiveModes]{};
    uint64_t descriptor[kLiveModes]{};
};
static std::mutex g_live_pad_lock;
static LivePadEntry g_live_pad[68][7];
static uint64_t g_live_descriptors = 0, g_live_extra_lookup = 0;
static bool live_descriptor_owned(uint64_t p) {
    return p5r::descriptor_pool_contains(g_live_descriptors, kLiveDescriptorBytes, p);
}
static uint64_t g_native_keyboard_expected[83][7]{};
static bool g_live_pad_ready = false;
static std::atomic<uint64_t> g_live_icon_dest{0};
static std::atomic<int> g_live_applied_style{-1};
static thread_local int t_live_style = -1;
struct SystemCandidate {
    uint64_t sequence = 0, buffer = 0, capacity = 0;
    std::string scope;
};
static std::mutex g_system_candidate_lock;
static SystemCandidate g_system_candidate;
struct SystemParse {
    SystemCandidate candidate;
    unsigned children = 0;
    bool child_ok = false;
    bool values_valid = false;
    std::array<uint16_t, 83> values{};
};
static thread_local SystemParse* t_system_parse = nullptr;
static bool g_key_restore_pair = false;
static bool g_action_trace = false;
static bool g_action_bindings = false;
static std::atomic<bool> g_action_icons_pending{false};
static std::atomic<uint64_t> g_action_icons_k{0}, g_action_icons_m{0};
static std::mutex g_action_files_lock;
static std::vector<std::string> g_action_claims;
static std::atomic<bool> g_key_icons_pending{false};
static std::atomic<uint64_t> g_key_icons_k{0}, g_key_icons_m{0};
static uint64_t g_icon_init = 0;
static std::atomic<unsigned> g_save_sequence{0};
static bool key_trace_readable(uint64_t p, uint64_t size) {
    if (!p || (p & 1)) return false;
    const VmInfo v = vm_query(p);
    return v.state != kMemFree && (v.perm & 1) && p >= v.addr && size <= v.size && p - v.addr <= v.size - size;
}
static void config_ctor(CPU& c) {
    const uint64_t parent = c.x[0];
    const unsigned mode = uint32_t(c.x[1]);
    g_title_config_parent.store(mode == 2 ? parent : 0);
    call(c, g_config_ctor);
}
static void config_resource(CPU& c) {
    const uint64_t task = c.x[0], resource = c.x[1];
    const uint64_t parent = key_trace_readable(task, 0x50) ? ld<uint64_t>(task + 0x48) : 0;
    const bool match = g_title_config_safe && c.x[30] == g_main_base + 0xcc1374 &&
        parent && parent == g_title_config_parent.load() && resource && key_trace_readable(parent, 0x30);
    const bool previous = t_title_resource_match;
    // The title parent has the resource slot at +0x28, unlike the larger work object.
    t_title_resource_match = match;
    call(c, g_config_resource);
    t_title_resource_match = previous;
}
static void config_nav(CPU& c) {
    if (g_config_compact && c.x[30] == g_main_base + 0x7a4394) {
        const uint64_t parent = c.x[20];
        if (key_trace_readable(parent, 0x164)) {
            const uint64_t work = ld<uint64_t>(parent + 0xa8);
            if (key_trace_readable(work, 0x4c) && ld<uint32_t>(work + 0x48) == 5) {
                // Project the key settings row into the third visible position.
                std::memmove(reinterpret_cast<void*>(parent + 0xb0 + 2 * 0x24),
                             reinterpret_cast<void*>(parent + 0xb0 + 4 * 0x24), 0x24);
                st<uint32_t>(work + 0x48, 3);
            }
        }
        c.x[2] = c.x[3] = 3;
    }
    call(c, g_config_nav);
}
static void config_select(CPU& c) {
    const bool site = g_config_compact && c.x[30] == g_main_base + 0x7a44b0;
    call(c, g_config_select);
    if (site && uint32_t(c.x[0]) == 2) c.x[0] = 4;
    else if (site && (uint32_t(c.x[0]) == 3 || uint32_t(c.x[0]) == 4)) c.x[0] = uint32_t(-1);
}
static void config_label(CPU& c) {
    if (g_config_compact && c.x[30] == g_main_base + 0x7a4f2c && uint32_t(c.x[0]) == 99) c.x[0] = 101;
    call(c, g_config_label);
}
static void config_hit(CPU& c) {
    const uint64_t p = c.x[1];
    if (!g_config_compact || c.x[30] != g_main_base + 0x7a5170 || !key_trace_readable(p, 12) || ld<uint32_t>(p + 8) != 5) {
        call(c, g_config_hit);
        return;
    }
    st<uint32_t>(p + 8, 3);
    call(c, g_config_hit);
    st<uint32_t>(p + 8, 5);
}
static void config_rect(CPU& c) {
    const uint64_t p = c.x[2];
    if (!g_config_compact || c.x[30] != g_main_base + 0x7a51c4 || uint32_t(c.x[3]) != 5 || !key_trace_readable(p, 32)) {
        call(c, g_config_rect);
        return;
    }
    float saved[8], rect[8];
    std::memcpy(saved, reinterpret_cast<void*>(p), sizeof(saved));
    std::memcpy(rect, saved, sizeof(rect));
    for (unsigned i = 0; i < 2; ++i) {
        rect[4 + i] -= (saved[4 + i] - saved[2 + i]) * 0.4f;
        rect[6 + i] -= (saved[6 + i] - saved[i]) * 0.4f;
    }
    std::memcpy(reinterpret_cast<void*>(p), rect, sizeof(rect));
    c.x[3] = 3;
    call(c, g_config_rect);
    std::memcpy(reinterpret_cast<void*>(p), saved, sizeof(saved));
}
static uint64_t key_trace_table() {
    const uint64_t slot = g_main_base + 0x2214390;
    if (!key_trace_readable(slot, 8)) return 0;
    const uint64_t m = ld<uint64_t>(slot);
    if (!key_trace_readable(m, 0x30)) return 0;
    const uint64_t k = ld<uint64_t>(m + 0x28);
    return key_trace_readable(k, 0x60) ? k : 0;
}
static std::string key_action_values(uint64_t p) {
    if (!key_trace_readable(p, 0xa6)) return "unreadable";
    std::string values;
    for (unsigned i = 0; i < 83; ++i) {
        char part[16];
        std::snprintf(part, sizeof part, "%s%04x", i ? "," : "", unsigned(ld<uint16_t>(p + 2 * i)));
        values += part;
    }
    return values;
}
#if !defined(_WIN32)
static void action_track_export(uint64_t k, uint64_t p);
#endif
static void key_save_trace(CPU& c, bool loading) {
    const uint64_t p = c.x[2], lr = c.x[30] - g_main_base;
    const unsigned a = uint32_t(c.x[0]), b = uint32_t(c.x[1]);
    const uint64_t before = key_trace_table();
    const bool block = b == 0x60009 && key_trace_readable(p, 0x48);
    const unsigned p33 = block ? ld<uint16_t>(p + 0x42) : 0, p35 = block ? ld<uint16_t>(p + 0x46) : 0;
    const unsigned k33 = before ? ld<uint16_t>(before + 0x5a) : 0, k35 = before ? ld<uint16_t>(before + 0x5e) : 0;
    const bool action_sample = g_action_trace && loading && a == 7 && b == 0x60009 &&
                               lr == 0x108c424 && key_trace_readable(p, 0xa6);
    const std::string source = action_sample ? key_action_values(p) : "";
    const std::string old_keys = action_sample && key_trace_readable(before, 0xbe)
                                     ? key_action_values(before + 0x18) : "";
    call(c, loading ? g_save_load : g_save_export);
    const uint64_t after = key_trace_table(), result = c.x[0];
#if !defined(_WIN32)
    if (g_action_bindings && !loading && a == 7 && b == 0x60009 && lr == 0x108c3b8 &&
        result == p + 0x1900 && after && after == before && key_trace_readable(p, 0xa6) &&
        key_trace_readable(after, 0xbe)) action_track_export(after, p);
#endif
    if (action_sample && result == p + 0x1900)
        log("p5r action load: p=%llx K=%llx -> %llx source=%s before=%s after=%s",
            (unsigned long long)p, (unsigned long long)before, (unsigned long long)after, source.c_str(),
            old_keys.c_str(), key_trace_readable(after, 0xbe) ? key_action_values(after + 0x18).c_str() : "unreadable");
    if (g_key_restore_pair && g_icon_init && loading && a == 7 && block && result == p + 0x1900 &&
        p33 == 0x0200 && p35 == 0x0100 && after &&
        ld<uint16_t>(after + 0x5a) == 0x0100 && ld<uint16_t>(after + 0x5e) == 0x0200) {
        const VmInfo v = vm_query(after);
        if ((v.perm & 2) && after >= v.addr && v.size >= 0x60 && after - v.addr <= v.size - 0x60) {
            st<uint16_t>(after + 0x5a, 0x0200);
            st<uint16_t>(after + 0x5e, 0x0100);
            g_key_icons_k = after;
            const uint64_t slot = g_main_base + 0x2214390;
            g_key_icons_m = key_trace_readable(slot, 8) ? ld<uint64_t>(slot) : 0;
            g_key_icons_pending = true;
            log("p5r key restore: K=%llx 0200/0100", (unsigned long long)after);
        }
    }
    const bool block_after = block && key_trace_readable(p, 0x48);
    log("p5r save trace #%u %s lr=%llx w0=%x w1=%x p=%llx block=%d p_before=%04x/%04x p_after=%04x/%04x K=%llx:%04x/%04x -> %llx:%04x/%04x result=%llx",
        ++g_save_sequence, loading ? "load" : "export", (unsigned long long)lr, a, b, (unsigned long long)p, block,
        p33, p35, block_after ? ld<uint16_t>(p + 0x42) : 0, block_after ? ld<uint16_t>(p + 0x46) : 0,
        (unsigned long long)before, k33, k35, (unsigned long long)after,
        after ? ld<uint16_t>(after + 0x5a) : 0, after ? ld<uint16_t>(after + 0x5e) : 0, (unsigned long long)result);
}
static void key_save_export_trace(CPU& c) { key_save_trace(c, false); }
static void key_save_load_trace(CPU& c) { key_save_trace(c, true); }
static void system_decode_trace(CPU& c) {
    static std::atomic<unsigned> sequence{0};
    unsigned n = ++sequence;
    SystemParse* ctx = t_system_parse;
    bool child = false;
    if (ctx && c.x[30] == g_main_base + 0x108980c) {
        const uint64_t o = c.x[0], context = c.x[19];
        const unsigned index = uint32_t(c.x[20]);
        if (key_trace_readable(context, 0x20) && key_trace_readable(o, 0x18)) {
            const uint64_t table = ld<uint64_t>(context + 8);
            const uint64_t b = ld<uint64_t>(context + 0x10);
            const uint64_t cap = ld<uint64_t>(context + 0x18);
            const uint64_t p = ld<uint64_t>(o + 8);
            const unsigned tag = ld<uint32_t>(o + 0x10);
            child = index == 9 && key_trace_readable(table, 0x1c0) && o == table + 0x1b8 &&
                    ld<uint64_t>(o) == g_main_base + 0x2138f10 &&
                    ld<uint64_t>(g_main_base + 0x2138f10 + 0x28) == g_main_base + 0x108c3f8 &&
                    b == ctx->candidate.buffer && cap == ctx->candidate.capacity && tag == 0x60009 &&
                    cap >= 0x1900 && p >= b + 0x10 && p - b <= cap - 0x1900 &&
                    key_trace_readable(p - 0x10, 0x1910) && ld<uint32_t>(p - 0x10) == tag &&
                    ld<uint32_t>(p - 0xc) == 0x1900;
            if (child) {
                ++ctx->children;
                if (g_action_bindings && key_trace_readable(p, 0xa6)) {
                    for (unsigned j = 0; j < ctx->values.size(); ++j)
                        ctx->values[j] = ld<uint16_t>(p + 2 * j);
                    ctx->values_valid = true;
                }
                log("p5r child seq=%llu C=%llx T=%llx i=%u O=%llx tag=%x offset=%llx keys=%04x/%04x",
                    (unsigned long long)ctx->candidate.sequence, (unsigned long long)context, (unsigned long long)table,
                    index, (unsigned long long)o, tag, (unsigned long long)(p - b),
                    ld<uint16_t>(p + 0x42), ld<uint16_t>(p + 0x46));
            }
        }
    }
    call(c, g_system_decode);
    if (child) {
        ctx->child_ok = uint32_t(c.x[0]) == 1;
        log("p5r child seq=%llu result=%u", (unsigned long long)ctx->candidate.sequence, unsigned(c.x[0]));
    } else if (!ctx && n <= 2) log("p5r decode outside SYSTEM result=%u", unsigned(c.x[0]));
}
static void system_load_trace(CPU& c) {
    if (c.x[30] != g_main_base + 0x1095844 || uint32_t(c.x[0]) != 0 || uint32_t(c.x[2]) != 0x40800) {
        call(c, g_system_load);
        return;
    }
    const uint64_t r = c.x[1], l = c.x[19];
    const bool valid = key_trace_readable(l, 0x118);
    const uint64_t b = valid ? ld<uint64_t>(l + 0x108) : 0;
    const uint64_t cap = valid ? ld<uint64_t>(l + 0x110) : 0;
    const uint64_t seq = system_read_begin(r, 0x40800);
    call(c, g_system_load);
    const unsigned result = uint32_t(c.x[0]);
    const std::string scope = system_read_end(seq);
    {
        std::lock_guard<std::mutex> lock(g_system_candidate_lock);
        g_system_candidate = {};
        if (!result && !scope.empty() && b && cap == 0x40000)
            g_system_candidate = {seq, b, cap, scope};
    }
    log("p5r system load seq=%llu L=%llx R=%llx B=%llx cap=%llx result=%u scope=%s",
        (unsigned long long)seq, (unsigned long long)l, (unsigned long long)r, (unsigned long long)b,
        (unsigned long long)cap, result, scope.c_str());
}
#if !defined(_WIN32)
static bool action_read(const std::string& path, std::string& data) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    char buf[16385];
    size_t n = std::fread(buf, 1, sizeof buf, f);
    bool ok = n < sizeof buf && !std::ferror(f) && std::feof(f);
    std::fclose(f);
    if (ok) data.assign(buf, n);
    return ok;
}
static bool action_publish(const std::string& path, const std::string& data) {
    std::string temp = path + ".XXXXXX";
    int fd = mkstemp(temp.data());
    if (fd < 0) return false;
    FILE* f = fdopen(fd, "wb");
    bool ok = f && std::fwrite(data.data(), 1, data.size(), f) == data.size() &&
              std::fflush(f) == 0 && fsync(fd) == 0;
    if (f) { if (std::fclose(f) != 0) ok = false; } else close(fd);
    if (ok) ok = std::rename(temp.c_str(), path.c_str()) == 0;
    if (!ok) std::remove(temp.c_str());
    return ok;
}
// Imported SYSTEM blocks can contain another platform's defaults. Only trust
// a locally observed change once the game reads that same table back.
using ActionTable = std::array<uint16_t, 83>;
static uint64_t g_action_table = 0;
static std::string g_action_profile;
static ActionTable g_action_native{}, g_action_observed{};
static std::string action_delta(const ActionTable& native, const ActionTable& values) {
    using namespace p5r_actions;
    std::ostringstream out;
    out << build << "\n";
    for (int id : ids) if ((editable(id) || managed(id)) && values[id] != native[id])
        out << id << " " << native[id] << " " << values[id] << "\n";
    return out.str();
}
static void action_track_export(uint64_t k, uint64_t p) {
    using namespace p5r_actions;
    std::lock_guard<std::mutex> lock(g_action_files_lock);
    if (k != g_action_table || g_action_profile.empty()) return;
    ActionTable current = g_action_observed;
    for (int id : ids) if (editable(id) || managed(id)) {
        current[id] = ld<uint16_t>(k + 0x18 + 2 * id);
        if (current[id] != ld<uint16_t>(p + 2 * id) ||
            (!mask(current[id]) && (editable(id) || current[id]))) return;
    }
    plat::set_touch_action_masks(current[33], current[35], current[42]);
    if (current == g_action_observed) return;
    if (action_publish(g_action_profile + ".next", action_delta(g_action_native, current))) {
        g_action_observed = current;
        log("p5r actions: recorded local edit for readback");
    }
}
static void action_apply_loaded(const SystemParse& ctx) {
    using namespace p5r_actions;
    const std::string uid = ctx.candidate.scope.substr(0, 32);
    if (!hex32(uid) || !ctx.values_valid) return;
    for (int id : ids) if ((editable(id) && !mask(ctx.values[id])) ||
                            (managed(id) && ctx.values[id] && !mask(ctx.values[id]))) {
        log("p5r actions: unsupported saved mask id=%d", id);
        return;
    }
    const uint64_t k = key_trace_table(), slot = g_main_base + 0x2214390;
    if (!key_trace_readable(k, 0xbe) || !key_trace_readable(slot, 8)) return;
    const VmInfo v = vm_query(k);
    if (!(v.perm & 2) || k < v.addr || v.size < 0xbe || k - v.addr > v.size - 0xbe) return;
    const uint64_t m = ld<uint64_t>(slot);
    if (!key_trace_readable(m, 0x38 + 83 * 4) || ld<uint64_t>(m + 0x28) != k) return;
    std::lock_guard<std::mutex> lock(g_action_files_lock);
    const std::string dir = plat::data_root() + "/p5r-action-bindings";
    if (mkdir(dir.c_str(), 0777) != 0 && access(dir.c_str(), F_OK) != 0) return;
    ActionTable native{};
    for (int id : ids) native[id] = ld<uint16_t>(k + 0x18 + 2 * id);
    const std::string profile = dir + "/" + uid + ".local";
    const std::string delta = action_delta(native, ctx.values);
    std::string record;
    bool trusted = action_read(profile, record) && record == delta;
    if (action_read(profile + ".next", record) && record == delta) {
        trusted = true;
        std::rename((profile + ".next").c_str(), profile.c_str());
    }
    ActionTable target = native;
    unsigned ignored = 0;
    for (int id : ids) if ((editable(id) || managed(id)) && ctx.values[id] != native[id]) {
        if (trusted) target[id] = ctx.values[id];
        else ++ignored;
    }
    g_action_table = k;
    g_action_profile = profile;
    g_action_native = native;
    g_action_observed = target;
    log("p5r actions: local=%d ignored=%u", int(trusted), ignored);
    // A claim from this process is never considered a cold readback.
    if (DIR* d = opendir(dir.c_str())) {
        const std::string prefix = uid + ".claimed.";
        while (dirent* e = readdir(d)) {
            const std::string name = e->d_name;
            if (name.compare(0, prefix.size(), prefix) || !hex32(name.substr(prefix.size())) ||
                std::find(g_action_claims.begin(), g_action_claims.end(), name) != g_action_claims.end()) continue;
            std::string data;
            Request r;
            if (!action_read(dir + "/" + name, data) || !decode(data, uid, r) || r.id != name.substr(prefix.size())) continue;
            const int state = compare(r, ctx.values);
            const std::string receipt = dir + "/" + uid + ".result." + r.id;
            if (action_publish(receipt, state == 1 ? "confirmed\n" : "not-confirmed\n")) {
                std::remove((dir + "/" + name).c_str());
                log("p5r actions: readback request=%s confirmed=%d", r.id.c_str(), int(state == 1));
            }
        }
        closedir(d);
    }
    std::ostringstream snapshot;
    snapshot << "P5RS1\n" << build << "\n" << uid << "\n";
    for (int id : ids) snapshot << id << " " << target[id] << "\n";
    if (!action_publish(dir + "/" + uid + ".snapshot", snapshot.str())) {
        log("p5r actions: snapshot publication failed");
        return;
    }
    const std::string pending = dir + "/" + uid + ".pending";
    std::string data;
    Request r;
    if (action_read(pending, data)) {
        if (!decode(data, uid, r)) {
            log("p5r actions: invalid pending request");
        } else {
            int state = compare(r, target);
            if (state == 0 && !valid_derived(r, target)) state = -1;
            const std::string name = uid + ".claimed." + r.id;
            const std::string claimed = dir + "/" + name;
            if (access(claimed.c_str(), F_OK) != 0 && std::rename(pending.c_str(), claimed.c_str()) == 0) {
                std::string claimed_data;
                Request verified;
                if (action_read(claimed, claimed_data) && claimed_data == data && decode(claimed_data, uid, verified)) {
                    g_action_claims.push_back(name);
                    if (state != 0) {
                        if (action_publish(dir + "/" + uid + ".result." + r.id,
                                           state == 1 ? "confirmed\n" : "not-confirmed\n"))
                            std::remove(claimed.c_str());
                        if (state < 0) log("p5r actions: stale pending request=%s", r.id.c_str());
                    } else {
                        for (const auto& change : r.changes) target[change.id] = change.after;
                        for (const auto& change : r.derived) target[change.id] = change.after;
                        log("p5r actions: claimed request=%s changes=%u", r.id.c_str(), unsigned(r.changes.size()));
                    }
                } else log("p5r actions: claim changed, retained for review");
            }
        }
    }
    plat::set_touch_action_masks(target[33], target[35], target[42]);
    unsigned changed = 0;
    for (int id : ids) if ((editable(id) || managed(id)) && ld<uint16_t>(k + 0x18 + 2 * id) != target[id]) {
        st<uint16_t>(k + 0x18 + 2 * id, target[id]);
        ++changed;
    }
    if (changed) {
        g_action_icons_k = k; g_action_icons_m = m; g_action_icons_pending = true;
        log("p5r actions: restored saved bindings K=%llx changed=%u", (unsigned long long)k, changed);
    }
}
#else
static void action_apply_loaded(const SystemParse&) {}
#endif
static void system_parse_trace(CPU& c) {
    if (c.x[30] != g_main_base + 0x8b4858 || c.x[1] != 0x40000) {
        call(c, g_system_parse);
        return;
    }
    SystemParse ctx;
    {
        std::lock_guard<std::mutex> lock(g_system_candidate_lock);
        if (g_system_candidate.buffer == c.x[0] && g_system_candidate.capacity == c.x[1])
            ctx.candidate = g_system_candidate;
        g_system_candidate = {};
    }
    SystemParse* previous = t_system_parse;
    t_system_parse = ctx.candidate.sequence ? &ctx : nullptr;
    call(c, g_system_parse);
    t_system_parse = previous;
    if (g_action_bindings && uint32_t(c.x[0]) == 1 && ctx.children == 1 && ctx.child_ok)
        action_apply_loaded(ctx);
    log("p5r system parse seq=%llu result=%u children=%u child_ok=%d", (unsigned long long)ctx.candidate.sequence,
        unsigned(c.x[0]), ctx.children, int(ctx.child_ok));
}
static bool keyboard_resource_ready(uint64_t p) {
    if (!p || g_keyboard_resource.load() != p || !key_trace_readable(p, 0x5610) ||
        !p5r::keyboard::keyboard_resource_state(ld<uint32_t>(p + 0x5608), ld<uint32_t>(p + 0x560c), false)) return false;
    for (const auto& slot : p5r_pad_test::keyboard_slots) {
        const uint64_t d = p + (slot.extra ? 0x4df8 + slot.id * 0x20 : 0x4d18 + slot.variant * 0x20);
        const auto it = g_keyboard_pack.sprites.find(slot.name);
        if (it == g_keyboard_pack.sprites.end() || !ld<uint64_t>(d)) return false;
        const uint32_t w = ld<uint32_t>(d + 8), h = ld<uint32_t>(d + 0xc);
        const auto& box = it->second.crop;
        if (!w || !h || box[0] > w || box[1] > h || !box[2] || !box[3] ||
            box[2] > w - box[0] || box[3] > h - box[1]) return false;
        for (unsigned j = 0; j < 4; ++j) if (ld<uint32_t>(d + 0x10 + j * 4) != box[j]) return false;
    }
    return true;
}
static void keyboard_pack_trace(CPU& c) {
    const uint64_t p = c.x[0], lr = c.x[30] - g_main_base;
    const CPU input = c;
    call(c, g_keyboard_pack_hook);
    const CPU result = c;
    if (lr != 0xf1bfd4 || !key_trace_readable(p, 0x5610) ||
        !p5r::keyboard::keyboard_resource_state(ld<uint32_t>(p + 0x5608), ld<uint32_t>(p + 0x560c), true)) return;
    const VmInfo v = vm_query(p);
    if (!(v.perm & 2) || p < v.addr || v.size < 0x5610 || p - v.addr > v.size - 0x5610) return;
    std::lock_guard<std::mutex> lock(g_keyboard_pack_lock);
    for (const auto& slot : p5r_pad_test::keyboard_slots) {
        const uint64_t d = p + (slot.extra ? 0x4df8 + slot.id * 0x20 : 0x4d18 + slot.variant * 0x20);
        for (unsigned j = 0; j < 0x20; j += 8) if (ld<uint64_t>(d + j)) return;
    }
    if (!g_keyboard_pack_attempted) {
        g_keyboard_pack_attempted = true;
        if (!p5r_pad_test::prepare_keyboard(g_keyboard_pack, kernel_try_alloc))
            log("p5r keyboard resources: source unavailable");
    }
    if (!g_keyboard_pack.base) return;
    if (g_keyboard_resource.load() == p) g_keyboard_resource.store(0);
    unsigned built = 0;
    for (const auto& slot : p5r_pad_test::keyboard_slots) {
        const auto& sprite = g_keyboard_pack.sprites.at(slot.name);
        c = input;
        c.x[0] = g_keyboard_pack.base + sprite.offset;
        c.x[1] = sprite.size;
        c.x[2] = 1; c.x[3] = 0x80;
        call(c, g_pad_construct);
        const uint64_t texture = c.x[0];
        if (!texture) break;
        c.x[0] = texture; c.x[1] = 2; c.x[2] = 2;
        call(c, g_main_base + 0xfb4e30);
        const uint64_t d = p + (slot.extra ? 0x4df8 + slot.id * 0x20 : 0x4d18 + slot.variant * 0x20);
        st<uint64_t>(d, texture);
        for (unsigned j = 0; j < 4; ++j) st<uint32_t>(d + 0x10 + j * 4, sprite.crop[j]);
        ++built;
    }
    c = result;
    if (built == 24) g_keyboard_resource.store(p);
    log("p5r keyboard resources: built=%u/24", built);
}
static uint64_t keyboard_global(unsigned offset) {
    const uint64_t slot = g_main_base + offset;
    return key_trace_readable(slot, 8) ? ld<uint64_t>(slot) : 0;
}
// Switch FC7D20 supplies an empty platform name. Keep special glyphs and any
// nonempty platform result. Use F20DE0's own relocated table for blank labels.
static void keyboard_name_trace(CPU& c) {
    const uint64_t lr = c.x[30] - g_main_base;
    const int index = p5r::keyboard::native_name_index(uint32_t(c.x[0]));
    call(c, g_keyboard_name_hook);
    if ((lr != 0xf2041c && lr != 0xf20680) || index < 0 ||
        c.x[0] != g_main_base + 0x15b4a1f) return;
    const uint64_t name = keyboard_global(0x1ee2028 + unsigned(index) * 8);
    // Native key names are byte strings and may start at odd addresses.
    if (!assert_readable(name, 1) || !ld<uint8_t>(name)) return;
    c.x[0] = name;
}
static void keyboard_category_trace(CPU& c) {
    const unsigned request = uint32_t(c.x[0]);
    const uint64_t lr = c.x[30] - g_main_base;
    call(c, g_keyboard_category_hook);
    if (!p5r::keyboard::keyboard_category_candidate(request, lr)) return;
    const uint64_t p = keyboard_global(0x2218ed0), m = keyboard_global(0x2214390);
    const uint64_t manager = keyboard_global(0x2218ec8);
    log("p5r keyboard gate: source=%d input=%d manager=%d", int(keyboard_resource_ready(p)), int(key_trace_readable(m, 0x38)), int(key_trace_readable(manager, 0x100)));
    if (!keyboard_resource_ready(p) || !key_trace_readable(m, 0x38) ||
        !key_trace_readable(manager, 0x100) || ld<uint64_t>(manager + 0x30) ||
        ld<uint64_t>(manager + 0x58)) return;
    const uint64_t k = ld<uint64_t>(m + 0x28);
    if (!key_trace_readable(k, 0x118 + 83 * 0x40)) return;
    bool present[256]{};
    for (unsigned i = 0; i < 83; ++i) {
        const uint64_t row = k + 0x118 + i * 0x40;
        const uint64_t data = ld<uint64_t>(row), count = ld<uint64_t>(row + 8);
        if (count > 8 || (count && !key_trace_readable(data, count * 4))) return;
        for (unsigned j = 0; j < count; ++j) {
            const uint32_t key = ld<uint32_t>(data + j * 4);
            if ((key & 0xffffff00u) == 0x20000u) present[key & 255] = true;
        }
    }
    const CPU result = c;
    unsigned queued = 0;
    for (unsigned i = 0; i < 83; ++i) {
        const int key = p5r::keyboard::native_prompt_key(i);
        if (key < 0 || present[unsigned(key) & 255]) continue;
        present[unsigned(key) & 255] = true;
        c = result;
        c.x[0] = manager; c.x[1] = unsigned(key);
        call(c, g_main_base + 0xf1f4b8);
        ++queued;
    }
    c = result;
    c.x[0] = 1;
    log("p5r keyboard category: missing keys queued=%u", queued);
}
struct KeyboardLookupCounts { unsigned hits = 0, misses = 0; };
static thread_local KeyboardLookupCounts t_keyboard_lookups;
static uint64_t native_keyboard_manager() {
    const uint64_t manager = keyboard_global(0x2218ec8);
    if (!key_trace_readable(manager, 0x100)) return 0;
    const uint64_t keys = ld<uint64_t>(manager + 0x78), special = ld<uint64_t>(manager + 0xb8);
    return keys && keys <= 512 && special <= 512 ? manager : 0;
}
static uint64_t native_keyboard_lookup(CPU& c, uint64_t manager, unsigned action, unsigned variant) {
    if (!manager || action >= 83 || variant >= 7) return 0;
    const CPU saved = c;
    auto find = [&](uint64_t fn, unsigned key, unsigned offset) -> uint64_t {
        const uint64_t table = ld<uint64_t>(manager + offset);
        const uint64_t count = ld<uint64_t>(manager + offset + 8);
        if (!table || !count || count > 512) return 0;
        c = saved; c.x[0] = manager; c.x[1] = key; c.x[2] = variant;
        call(c, g_main_base + fn);
        const uint64_t d = c.x[0];
        if (d < table || (d - table) % 0xe0 != variant * 0x20 || d - table >= count * 0xe0 ||
            !key_trace_readable(d, 0x20) || !ld<uint64_t>(d)) return 0;
        const uint32_t w = ld<uint32_t>(d + 8), h = ld<uint32_t>(d + 0xc);
        const uint32_t x = ld<uint32_t>(d + 0x10), y = ld<uint32_t>(d + 0x14);
        const uint32_t cw = ld<uint32_t>(d + 0x18), ch = ld<uint32_t>(d + 0x1c);
        return w && h && cw && ch && x <= w && y <= h && cw <= w - x && ch <= h - y ? d : 0;
    };
    c.x[0] = action;
    call(c, g_main_base + 0xf1d680);
    const int special = int32_t(c.x[0]);
    uint64_t result = special >= 0 ? find(0xf1fa0c, unsigned(special), 0xb0) : 0;
    const int key = p5r::keyboard::native_prompt_key(action);
    if (!result && key >= 0) result = find(0xf1f8dc, unsigned(key), 0x70);
    c = saved;
    return result;
}
static bool pad_descriptor(uint64_t dest, uint64_t original, uint64_t texture, const uint32_t* crop) {
    if (!live_descriptor_owned(dest) || !key_trace_readable(original, 0x20) ||
        !key_trace_readable(texture, 0x10)) return false;
    const uint64_t resource = ld<uint64_t>(texture + 8);
    if (!key_trace_readable(resource, 0x10)) return false;
    const uint32_t w = ld<uint32_t>(resource + 8), h = ld<uint32_t>(resource + 0xc);
    if (!w || !h || !crop[2] || !crop[3] || crop[0] > w || crop[1] > h ||
        crop[2] > w - crop[0] || crop[3] > h - crop[1]) return false;
    std::memcpy(reinterpret_cast<void*>(dest), reinterpret_cast<const void*>(original), 0x20);
    st<uint64_t>(dest, texture);
    st<uint32_t>(dest + 8, w); st<uint32_t>(dest + 0xc, h);
    for (unsigned i = 0; i < 4; ++i) st<uint32_t>(dest + 0x10 + 4*i, crop[i]);
    return true;
}
static void live_pad_lookup(CPU& c, uint64_t owner, unsigned id, unsigned variant, uint64_t original, int action = -1) {
    const int style = t_live_style >= 0 ? t_live_style : std::max(0, g_live_applied_style.load());
    if (!g_live_pad_ready || style <= 0 || style >= plat::PromptCount || !original || id < 20 || id > 87 || variant > 6) return;
    if (style == plat::Keycaps) {
        if (action < 0 || action >= int(p5r::keyboard::kActions)) return;
        const uint64_t manager = native_keyboard_manager();
        g_native_keyboard_expected[action][variant] = 0;
        const uint64_t result = native_keyboard_lookup(c, manager, unsigned(action), variant);
        if (t_live_style == plat::Keycaps) {
            if (result) ++t_keyboard_lookups.hits; else ++t_keyboard_lookups.misses;
        }
        if (result) {
            g_native_keyboard_expected[action][variant] = result;
            c.x[0] = result;
        }
        return;
    }
    const unsigned mode = unsigned(style - 1);
    std::lock_guard<std::mutex> lock(g_live_pad_lock);
    unsigned resolved = id;
    if (id >= 49 && id <= 54 && (!g_live_pad[id - 20][variant].original ||
        (key_trace_readable(original, 8) && ld<uint64_t>(original) != g_live_pad[id - 20][variant].original)))
        resolved = 48;  // Missing variants use the native cross entry.
    auto& entry = g_live_pad[resolved - 20][variant];
    if (entry.owner != owner || !entry.texture[mode] ||
        !key_trace_readable(original, 0x20) || ld<uint64_t>(original) != entry.original ||
        !key_trace_readable(entry.texture[mode], 0x34) || !ld<uint64_t>(entry.texture[mode] + 8)) return;
    uint64_t& dest = entry.descriptor[mode];
    if (!dest) {
        const size_t index = ((resolved - 20) * 7 + variant) * kLiveModes + mode;
        const uint64_t candidate = g_live_descriptors + index * 0x20;
        if (!pad_descriptor(candidate, original, entry.texture[mode], entry.crop[mode].data())) return;
        dest = candidate;
    }
    c.x[0] = dest;
}

static void pad_extra_lookup(CPU& c) {
    const uint64_t owner = c.x[0], lr = c.x[30] - g_main_base;
    const unsigned id = uint32_t(c.x[1]);
    const int style = t_live_style >= 0 ? t_live_style : plat::prompt_input_style();
    if (lr == 0xcd6740 && style == plat::Keycaps && keyboard_resource_ready(owner)) {
        const uint64_t object = c.x[20];
        if (key_trace_readable(object, 0x554)) {
            const unsigned row = ld<uint32_t>(object + 0x550);
            const uint64_t entry = g_main_base + 0x167a59c + uint64_t(row) * 20;
            if (row < 18 && key_trace_readable(entry, 20) && ld<uint32_t>(entry + 8) == id) {
                const int32_t keyboard = ld<int32_t>(entry + 16);
                if (keyboard == -1) { c.x[0] = 0; return; }
                if (keyboard >= 40 && keyboard <= 49) {
                    c.x[1] = unsigned(keyboard);
                    call(c, g_live_extra_lookup);
                    return;
                }
            }
        }
        // Unmapped entries follow the original lookup.
    }
    call(c, g_live_extra_lookup);
    if (id >= 20 && id <= 29) live_pad_lookup(c, owner, id, 0, c.x[0]);
}

static void pad_lookup_trace(CPU& c) {
    const uint64_t p = c.x[0], lr = c.x[30] - g_main_base;
    const unsigned id = uint32_t(c.x[1]), variant = uint32_t(c.x[2]);
    const int action = lr == 0xf1d494 && uint32_t(c.x[20]) < 83 ? int(uint32_t(c.x[20])) : -1;
    call(c, g_pad_lookup);
    const uint64_t result = c.x[0];
    if (id >= 44 && id <= 65 && variant <= 6) live_pad_lookup(c, p, id, variant, result, action);
    unsigned consumer = lr == 0x7adfcc ? 1 : lr == 0xf1d494 ? 2 : lr == 0xf20210 ? 4 : 0;
    if (!consumer || id < 44 || id > 87 || variant > 6) return;
    static std::atomic<unsigned char> seen[44][7]{};
    const bool ready = key_trace_readable(p, 0x560c) && ld<uint32_t>(p + 0x5608) == 3;
    const uint64_t entry = ready ? p + 0x18 + id * 0xe0 + variant * 0x20 : 0;
    const uint64_t handle = entry && key_trace_readable(entry, 8) ? ld<uint64_t>(entry) : 0;
    if (!ready || !handle || !result) return;
    if (seen[id - 44][variant].fetch_or(consumer) & consumer) return;
    log("p5r pad lookup: lr=%llx P=%llx ready=%d id=%u variant=%u entry=%llx handle=%llx result=%llx",
        (unsigned long long)lr, (unsigned long long)p, int(ready), id, variant,
        (unsigned long long)entry, (unsigned long long)handle, (unsigned long long)result);
}
static void pad_apply_style(CPU& c) {
    const uint64_t lr = c.x[30] - g_main_base, p = c.x[19], src = c.x[0];
    const unsigned id = uint32_t(c.x[20]), variant = uint32_t(c.x[21]), size = uint32_t(c.x[1]);
    const bool main = lr == 0xf1c430 && id >= 44 && id <= 65 && variant <= 6;
    const bool extra = lr == 0xf1c584 && id >= 20 && id <= 29 && variant == 2;
    if ((!main && !extra) || src < 0x100 || !key_trace_readable(src - 0x100, uint64_t(size) + 0x100) ||
        !key_trace_readable(p, 0x5610) || ld<uint32_t>(p + 0x5608) != 1 || ld<uint32_t>(p + 0x560c) != 2) return;
    const auto* name = reinterpret_cast<const char*>(src - 0x100);
    const auto* end = static_cast<const char*>(std::memchr(name, 0, 0xfc));
    if (!end || end - name < 5 || std::memcmp(end - 4, ".dds", 4)) return;
    const std::string key(name, end - name - 4);
    const auto it = g_pad_view.pairs.find(key);
    if (it == g_pad_view.pairs.end()) return;
    const auto& pair = it->second;
    if (size != pair.nx.size || std::memcmp(reinterpret_cast<const void*>(src),
            g_pad_view.nx_pak.data() + pair.nx.offset, size)) return;
    const uint64_t rows = ld<uint64_t>(p + 0x55a8);
    if (ld<uint64_t>(p + 0x55b0) != 146 || !key_trace_readable(rows, 146 * 0x90)) return;
    uint64_t row = 0;
    for (unsigned i = 0; i < 146; ++i) {
        const uint64_t r = rows + i * 0x90;
        const char* s = reinterpret_cast<const char*>(r);
        if (key.size() < 0x80 && !std::memcmp(s, key.c_str(), key.size() + 1)) {
            if (row) return;
            row = r;
        }
    }
    if (!row) return;
    const VmInfo v = vm_query(row);
    if (!(v.perm & 2) || row < v.addr || v.size < 0x90 || row - v.addr > v.size - 0x90) return;
    bool original = true, applied = true;
    for (unsigned j = 0; j < 4; ++j) {
        const uint32_t n = ld<uint32_t>(row + 0x80 + 4 * j);
        original &= n == pair.nx.crop[j];
        applied &= n == pair.xbox.crop[j];
    }
    if (!original && !applied) return;
    for (unsigned j = 0; j < 4; ++j) st<uint32_t>(row + 0x80 + 4 * j, pair.xbox.crop[j]);
    c.x[0] = g_pad_view.xbox_base + pair.xbox.offset;
    c.x[1] = pair.xbox.size;
    static std::mutex seen_lock;
    static std::set<std::string> seen;
    std::lock_guard<std::mutex> lock(seen_lock);
    if (seen.insert(key).second)
        log("p5r pad style: %s id=%u variant=%u bytes=%u->%u", key.c_str(), id, variant, size, unsigned(pair.xbox.size));
}
// The game's X is the menu action. Show the source's real menu face in
// every colour/size variant, using the same permutation as the input path.
static std::string profile_key(std::string key, int style) {
    if (!key.empty() && (key.size() == 1 || key[1] == '_')) {
        constexpr char faces[] = "abxy";
        const auto* p = std::strchr(faces, key[0]);
        if (p) key[0] = faces[plat::profile_face(style, unsigned(p - faces))];
    }
    return key;
}

static bool live_pad_construct(CPU& c) {
    const uint64_t lr = c.x[30] - g_main_base, p = c.x[19], src = c.x[0];
    const unsigned id = uint32_t(c.x[20]), variant = uint32_t(c.x[21]), size = uint32_t(c.x[1]);
    const bool main = lr == 0xf1c430 && id >= 44 && id <= 65 && variant <= 6;
    const bool extra = lr == 0xf1c584 && id >= 20 && id <= 29 && variant == 2;
    if (!g_live_pad_ready || (!main && !extra) || src < 0x100 ||
        !key_trace_readable(src - 0x100, uint64_t(size) + 0x100) ||
        !key_trace_readable(p, 0x5610) || ld<uint32_t>(p + 0x5608) != 1 ||
        ld<uint32_t>(p + 0x560c) != 2) return false;
    const char* name = reinterpret_cast<const char*>(src - 0x100);
    const auto* end = static_cast<const char*>(std::memchr(name, 0, 0xfc));
    if (!end || end - name < 5 || std::memcmp(end - 4, ".dds", 4)) return false;
    const std::string key(name, end - name - 4);
    const auto it = g_pad_view.pairs.find(key);
    if (it == g_pad_view.pairs.end() || size != it->second.nx.size ||
        std::memcmp(reinterpret_cast<const void*>(src), g_pad_view.nx_pak.data() + it->second.nx.offset, size))
        return false;
    const CPU input = c;
    call(c, g_pad_construct);
    const CPU original = c;
    const unsigned v = main ? variant : 0;
    LivePadEntry entry{};
    entry.owner = p;
    entry.original = c.x[0];
    // One texture per source sprite per load, shared by controller mappings.
    static thread_local uint64_t owner = 0;
    static thread_local std::map<uint64_t, uint64_t> textures;
    if (owner != p || (main && id == 44 && variant == 0)) {
        owner = p;
        textures.clear();
    }
    auto construct = [&](uint64_t data, size_t bytes) {
        auto& texture = textures[data];
        if (texture) return texture;
        c = input;
        c.x[0] = data;
        c.x[1] = bytes;
        call(c, g_pad_construct);
        texture = c.x[0];
        if (texture) {
            c.x[1] = 2; c.x[2] = 2;
            call(c, g_main_base + 0xfb4e30);
        }
        return texture;
    };
    if (entry.original) {
        constexpr unsigned keyboard = plat::Keycaps - 1;
        for (unsigned mode = 0; mode < keyboard; ++mode) {
            const auto source = g_pad_view.pairs.find(profile_key(key, int(mode + 1)));
            if (source == g_pad_view.pairs.end()) continue;
            const auto& pair = source->second;
            const unsigned family = mode;
            const auto& sprite = family ? pair.ps[family - 1] : pair.xbox;
            const auto base = family ? g_pad_view.ps_base[family - 1] : g_pad_view.xbox_base;
            if (!base || !sprite.size) continue;
            entry.crop[mode] = sprite.crop;
            entry.texture[mode] = construct(base + sprite.offset, sprite.size);
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_live_pad_lock);
        g_live_pad[id - 20][v] = entry;
    }
    c = original;
    return true;
}

static void pad_construct_trace(CPU& c) {
    if (live_pad_construct(c)) return;
    const uint64_t lr = c.x[30] - g_main_base, p = c.x[19], src = c.x[0];
    const unsigned id = uint32_t(c.x[20]), variant = uint32_t(c.x[21]), size = uint32_t(c.x[1]);
    static std::atomic<bool> sampled{false};
    if (g_pad_trace && lr == 0xf1c430 && id == 61 && variant == 1 && !sampled.exchange(true)) {
        const bool valid = size == 114960 && src >= 0x100 && key_trace_readable(src - 0x100, size + 0x100);
        const bool object = key_trace_readable(p, 0x5610);
        const uint64_t rows = object ? ld<uint64_t>(p + 0x55a8) : 0;
        const uint64_t count = object ? ld<uint64_t>(p + 0x55b0) : 0;
        const bool table = count == 146 && key_trace_readable(rows, 146 * 0x90);
        uint8_t hash[32]{};
        if (valid) nxi::sha256(reinterpret_cast<const void*>(src), size, hash);
        char digest[65]{};
        for (unsigned i = 0; i < 32; ++i) std::snprintf(digest + i * 2, 3, "%02x", hash[i]);
        log("p5r pad construct: P=%llx state=%u family=%u src=%llx size=%u valid=%d name=%.16s sha=%s rows=%llx count=%llu table=%d",
            (unsigned long long)p, object ? ld<uint32_t>(p + 0x5608) : 0,
            object ? ld<uint32_t>(p + 0x560c) : 0, (unsigned long long)src, size, int(valid),
            valid ? reinterpret_cast<const char*>(src - 0x100) : "", digest,
            (unsigned long long)rows, (unsigned long long)count, int(table));
        if (table) {
            unsigned matches = 0;
            for (unsigned i = 0; i < 146; ++i) {
                const uint64_t row = rows + i * 0x90;
                if (std::memcmp(reinterpret_cast<const void*>(row), "zr_w", 4) ||
                    ld<uint8_t>(row + 4) != 0) continue;
                ++matches;
                log("p5r pad crop: row=%u frame=%u,%u,%u,%u", i, ld<uint32_t>(row + 0x80),
                    ld<uint32_t>(row + 0x84), ld<uint32_t>(row + 0x88), ld<uint32_t>(row + 0x8c));
            }
            log("p5r pad crop matches=%u", matches);
        }
    }
    if (g_pad_zr_trial && lr == 0xf1c430 && id == 61 && variant == 1 && size == 114960 &&
        src >= 0x100 && key_trace_readable(src - 0x100, size + 0x100) &&
        key_trace_readable(p, 0x5610) && ld<uint32_t>(p + 0x5608) == 1 && ld<uint32_t>(p + 0x560c) == 2 &&
        !std::memcmp(reinterpret_cast<const void*>(src - 0x100), "zr_w.dds", 9) &&
        p5r_pad_test::sha_is(reinterpret_cast<const void*>(src), size, p5r_pad_test::nx_hash)) {
        const uint64_t rows = ld<uint64_t>(p + 0x55a8), count = ld<uint64_t>(p + 0x55b0);
        if (count == 146 && key_trace_readable(rows, 146 * 0x90)) {
            uint64_t row = 0;
            unsigned matches = 0;
            for (unsigned i = 0; i < 146; ++i) {
                const uint64_t r = rows + i * 0x90;
                if (!std::memcmp(reinterpret_cast<const void*>(r), "zr_w", 5)) row = r, ++matches;
            }
            const VmInfo v = vm_query(row);
            if (matches == 1 && row == rows + 142 * 0x90 && (v.perm & 2) && row >= v.addr &&
                v.size >= 0x90 && row - v.addr <= v.size - 0x90 &&
                ld<uint32_t>(row + 0x80) == 4 && ld<uint32_t>(row + 0x84) == 3 &&
                ld<uint32_t>(row + 0x88) == 284 && ld<uint32_t>(row + 0x8c) == 284) {
                // The game queues this pointer. Keep the validated DDS in guest-accessible
                // kernel memory for the lifetime of the process.
                static const uint64_t replacement = []() -> uint64_t {
                    auto data = p5r_pad_test::read_rt();
                    if (data.size() != 114960) return 0;
                    const uint64_t addr = kernel_alloc(data.size());
                    std::memcpy(reinterpret_cast<void*>(addr), data.data(), data.size());
                    return addr;
                }();
                if (replacement) {
                    st<uint32_t>(row + 0x80, 2); st<uint32_t>(row + 0x84, 54);
                    st<uint32_t>(row + 0x88, 287); st<uint32_t>(row + 0x8c, 182);
                    c.x[0] = replacement;
                    log("p5r pad trial: ZR/1 uses RT DDS and crop 2,54,287,182");
                } else log("p5r pad trial: source unavailable, retaining NX");
            }
        }
    }
    if (g_pad_style_ready) pad_apply_style(c);
    call(c, g_pad_construct);
}
// F1CF20 populates display resources from M's icon cache. Refresh the two
// restored entries before that consumer runs, using the game's own mapping.
static void key_icon_init_trace(CPU& c) {
    if (g_live_pad_ready && c.x[30] == g_main_base + 0xf1cbfc) {
        g_live_icon_dest.store(c.x[0]);
        g_live_applied_style = -1;
    }
    const uint64_t slot = g_main_base + 0x2214390;
    const uint64_t m = key_trace_readable(slot, 8) ? ld<uint64_t>(slot) : 0;
    const uint64_t k = key_trace_table();
    static std::atomic<unsigned> samples{0};
    if (samples.fetch_add(1) < 8 && key_trace_readable(m, 0x38 + 36 * 4)) {
        const uint64_t resource_slot = g_main_base + 0x2218ed0;
        const uint64_t resource = key_trace_readable(resource_slot, 8) ? ld<uint64_t>(resource_slot) : 0;
        const unsigned state = key_trace_readable(resource, 0x560c) ? ld<uint32_t>(resource + 0x5608) : 0;
        log("p5r key icons init: dst=%llx M=%llx category=%u K=%llx %04x/%04x cache=%u/%u resource=%llx state=%u pending=%d",
            (unsigned long long)c.x[0], (unsigned long long)m, ld<uint32_t>(m + 0x20),
            (unsigned long long)k, k ? ld<uint16_t>(k + 0x5a) : 0, k ? ld<uint16_t>(k + 0x5e) : 0,
            ld<uint32_t>(m + 0x38 + 33 * 4), ld<uint32_t>(m + 0x38 + 35 * 4),
            (unsigned long long)resource, state, int(g_key_icons_pending.load()));
    }
    if (g_key_icons_pending && m == g_key_icons_m && k == g_key_icons_k &&
        key_trace_readable(m, 0x38 + 36 * 4) && k &&
        ld<uint16_t>(k + 0x5a) == 0x0200 && ld<uint16_t>(k + 0x5e) == 0x0100 &&
        ld<uint64_t>(m + 0x28) == k && ld<uint32_t>(m + 0x20) == 2) {
        const VmInfo v = vm_query(m + 0x38);
        if ((v.perm & 2) && m + 0x38 >= v.addr && v.size >= 36 * 4 &&
            m + 0x38 - v.addr <= v.size - 36 * 4) {
            const unsigned old33 = ld<uint32_t>(m + 0x38 + 33 * 4);
            const unsigned old35 = ld<uint32_t>(m + 0x38 + 35 * 4);
            CPU saved = c;
            c.x[0] = k; c.x[1] = 2; c.x[2] = 33;
            call(c, g_main_base + 0xce04a0);
            const uint32_t icon33 = uint32_t(c.x[0]);
            c = saved;
            c.x[0] = k; c.x[1] = 2; c.x[2] = 35;
            call(c, g_main_base + 0xce04a0);
            const uint32_t icon35 = uint32_t(c.x[0]);
            c = saved;
            if (icon33 != UINT32_MAX && icon35 != UINT32_MAX &&
                key_trace_table() == k && ld<uint64_t>(slot) == m) {
                st<uint32_t>(m + 0x38 + 33 * 4, icon33);
                st<uint32_t>(m + 0x38 + 35 * 4, icon35);
                g_key_icons_pending = false;
                log("p5r key icons init: M=%llx K=%llx %u/%u -> %u/%u",
                    (unsigned long long)m, (unsigned long long)k, old33, old35, icon33, icon35);
            }
        }
    }
    const int previous_style = t_live_style;
    const uint64_t resource = keyboard_global(0x2218ed0);
    if (g_live_pad_ready && plat::prompt_input_style() == plat::Keycaps && keyboard_resource_ready(resource))
        t_live_style = plat::Keycaps;
    call(c, g_icon_init);
    t_live_style = previous_style;
}
// The frame setter runs on the game's rendering thread. Refresh once there
// if SYSTEM loaded after resource initialization.
static void key_refresh_ready(CPU& c) {
    static thread_local unsigned keyboard_retry = 0;
    if (g_live_pad_ready && g_icon_init && (!keyboard_retry || --keyboard_retry == 0)) {
        const int style = plat::prompt_input_style();
        const uint64_t dest = g_live_icon_dest.load();
        const uint64_t ds = g_main_base + 0x220a8e0, ps = g_main_base + 0x2209e58;
        const uint64_t dp = key_trace_readable(ds, 8) ? ld<uint64_t>(ds) : 0;
        const uint64_t pp = key_trace_readable(ps, 8) ? ld<uint64_t>(ps) : 0;
        if (style >= 0 && style < plat::PromptCount && style != g_live_applied_style && dest && key_trace_readable(dp, 8) && ld<uint64_t>(dp) == dest &&
            key_trace_readable(dest, 0x48bc) && ld<uint32_t>(dest + 0x48b8) == 2 &&
            key_trace_readable(pp, 8)) {
            const uint64_t p = ld<uint64_t>(pp);
            bool ready = key_trace_readable(p, 0x5610) && ld<uint32_t>(p + 0x5608) == 3;
            unsigned count = 0;
            if (ready && style) {
                std::lock_guard<std::mutex> lock(g_live_pad_lock);
                for (auto& row : g_live_pad) for (auto& entry : row) if (entry.owner == p && entry.original) {
                    ++count;
                    if (style != plat::Keycaps) {
                        const uint64_t tex = entry.texture[style - 1];
                        if (!tex || !key_trace_readable(tex, 0x34) || !ld<uint64_t>(tex + 8)) ready = false;
                    }
                }
                // 136 main entries and 10 supplementary entries in this build.
                ready &= count == 146;
                if (style == plat::Keycaps) ready &= native_keyboard_manager() != 0;
            }
            if (ready) {
                CPU saved = c;
                t_live_style = style;
                t_keyboard_lookups = {};
                c.x[0] = dest;
                call(c, g_icon_init);
                t_live_style = -1;
                c = saved;
                if (style != plat::Keycaps || t_keyboard_lookups.hits) g_live_applied_style = style;
                else keyboard_retry = 60;
                log("p5r live prompts: style=%d dest=%llx entries=%u", style, (unsigned long long)dest, count);
                if (style == plat::Keycaps) {
                    unsigned crops[5]{}, handles[5]{};
                    unsigned index = 0;
                    for (unsigned action : {0u, 1u, 2u, 68u, 33u}) {
                        for (unsigned variant = 0; variant < 7; ++variant) {
                            const uint64_t actual = dest + 0x18 + action * 0xe0 + variant * 0x20;
                            const uint64_t expected = g_native_keyboard_expected[action][variant];
                            if (!key_trace_readable(actual, 0x20) || !key_trace_readable(expected, 0x20)) continue;
                            bool same = true;
                            for (unsigned j = 8; j < 0x20; j += 4)
                                same &= ld<uint32_t>(actual + j) == ld<uint32_t>(expected + j);
                            if (same) crops[index] |= 1u << variant;
                            const uint64_t a = ld<uint64_t>(actual), b = ld<uint64_t>(expected);
                            if (!key_trace_readable(a, 0x10) || !key_trace_readable(b, 0x10)) continue;
                            const uint64_t ac = ld<uint64_t>(a + 8), bc = ld<uint64_t>(b + 8);
                            if (key_trace_readable(ac, 0xc8) && key_trace_readable(bc, 0xc8) &&
                                (ld<uint64_t>(ac + 0x88) || ld<uint64_t>(ac + 0xb8)) &&
                                ld<uint64_t>(ac + 0x88) == ld<uint64_t>(bc + 0x88) &&
                                ld<uint64_t>(ac + 0xb8) == ld<uint64_t>(bc + 0xb8))
                                handles[index] |= 1u << variant;
                        }
                        ++index;
                    }
                    log("p5r keyboard refresh: hits=%u misses=%u actions=0/1/2/68/33 crops=%02x/%02x/%02x/%02x/%02x handles=%02x/%02x/%02x/%02x/%02x",
                        t_keyboard_lookups.hits, t_keyboard_lookups.misses,
                        crops[0], crops[1], crops[2], crops[3], crops[4], handles[0], handles[1], handles[2], handles[3], handles[4]);
                }
            }
        }
    }
    if (g_action_icons_pending) {
        const uint64_t slot = g_main_base + 0x2214390, rs = g_main_base + 0x2218ed0;
        const uint64_t m = key_trace_readable(slot, 8) ? ld<uint64_t>(slot) : 0;
        const uint64_t resource = key_trace_readable(rs, 8) ? ld<uint64_t>(rs) : 0;
        const uint64_t k = key_trace_table();
        if (m == g_action_icons_m && k && k == g_action_icons_k && key_trace_readable(m, 0x30) &&
            ld<uint64_t>(m + 0x28) == k && ld<uint32_t>(m + 0x20) == 2 &&
            key_trace_readable(resource, 0x560c) && ld<uint32_t>(resource + 0x5608) == 3 &&
            g_action_icons_pending.exchange(false)) {
            CPU saved = c;
            c.x[0] = m;
            call(c, g_main_base + 0xce12f8);
            c = saved;
            log("p5r actions: icons refreshed M=%llx K=%llx", (unsigned long long)m, (unsigned long long)k);
        }
    }
    if (g_key_icons_pending) {
        const uint64_t slot = g_main_base + 0x2214390;
        const uint64_t rs = g_main_base + 0x2218ed0;
        const uint64_t m = key_trace_readable(slot, 8) ? ld<uint64_t>(slot) : 0;
        const uint64_t resource = key_trace_readable(rs, 8) ? ld<uint64_t>(rs) : 0;
        const uint64_t k = key_trace_table();
        if (resource && key_trace_readable(resource, 0x560c) &&
            ld<uint32_t>(resource + 0x5608) == 3 && m == g_key_icons_m && k == g_key_icons_k &&
            key_trace_readable(m, 0x38 + 36 * 4) && k && ld<uint32_t>(m + 0x20) == 2 &&
            ld<uint16_t>(k + 0x5a) == 0x0200 && ld<uint16_t>(k + 0x5e) == 0x0100 &&
            g_key_icons_pending.exchange(false)) {
            CPU saved = c;
            c.x[0] = m;
            call(c, g_main_base + 0xce12f8);
            c = saved;
            log("p5r key icons ready: M=%llx K=%llx cache=%u/%u", (unsigned long long)m, (unsigned long long)k,
                ld<uint32_t>(m + 0x38 + 33 * 4), ld<uint32_t>(m + 0x38 + 35 * 4));
        }
    }
}
static void key_apply_trace(CPU& c) {
    const uint64_t lr = c.x[30] - g_main_base;
    call(c, g_key_apply);
    if (lr == 0x7b2b24) {
        const uint64_t k = key_trace_table();
        const uint64_t slot = g_main_base + 0x2214390;
        const uint64_t m = key_trace_readable(slot, 8) ? ld<uint64_t>(slot) : 0;
        const bool icons = key_trace_readable(m, 0x38 + 36 * 4);
        log("p5r key apply lr=%llx K=%llx %04x/%04x", (unsigned long long)lr, (unsigned long long)k,
            k ? ld<uint16_t>(k + 0x5a) : 0, k ? ld<uint16_t>(k + 0x5e) : 0);
        if (icons)
            log("p5r key icons after apply: 33=%u 35=%u", ld<uint32_t>(m + 0x38 + 33 * 4),
                ld<uint32_t>(m + 0x38 + 35 * 4));
    }
}
static void key_query_trace(CPU& c) {
    static constexpr uint64_t sites[] = {
        0x83604c, 0x836084, 0x8360c4, 0x83aa74, 0x83aad4, 0x83ab14, 0xcc1144, 0xcc15e8
    };
    static std::atomic<unsigned> seen{0};
    const uint64_t site = c.x[30] - g_main_base;
    if ((g_native_game_config && (site == 0x83604c || site == 0x836084 || site == 0x8360c4)) ||
        (g_title_config_safe && (site == 0xcc1144 || site == 0xcc15e8)) ||
        (g_title_config_safe && t_title_resource_match && site == 0x79f728)) {
        c.x[0] = 1;
        return;
    }
    for (unsigned i = 0; i < sizeof(sites) / sizeof(sites[0]); i++) {
        if (site == sites[i] && !(seen.fetch_or(1u << i) & (1u << i)))
            log("p5r key query: lr=main+%llx frame=%llu", (unsigned long long)site,
                (unsigned long long)g_frame.load());
    }
    call(c, g_key_query_original);
}
extern uint64_t guest_memory_budget;

// Keep the original CPU pool when there is room for the larger guest heap.
// Decide before nnMain: live NVN objects retain pointers into these pools.
static unsigned grow_guest_heap(unsigned extra_mib) {
    const char* mode = std::getenv("NX_P5R_GROW_HEAP");
    if (mode && !std::strcmp(mode, "0")) return 0;
#if defined(__ANDROID__)
    unsigned long long total_kib = 0, available_kib = 0;
    if (FILE* file = std::fopen("/proc/meminfo", "r")) {
        char line[160];
        while (std::fgets(line, sizeof(line), file)) {
            std::sscanf(line, "MemTotal: %llu kB", &total_kib);
            std::sscanf(line, "MemAvailable: %llu kB", &available_kib);
            if (total_kib && available_kib) break;
        }
        std::fclose(file);
    }
    const unsigned long long total_mib = total_kib >> 10;
    const unsigned long long available_mib = available_kib >> 10;
    unsigned growth_mib = 0;
    if (total_mib >= 14336) growth_mib = extra_mib + 128;
    else if (total_mib >= 10240) growth_mib = extra_mib + 64;
    else if (total_mib >= 7168) growth_mib = extra_mib;
    else if (available_kib >= (3584ull + extra_mib) * 1024) growth_mib = extra_mib;
    else if (total_mib >= 5120 && available_mib >= 2048) growth_mib = extra_mib > 96 ? extra_mib - 96 : 0;
    log("p5r memory: host available=%llu MiB requested extra=%u MiB total=%llu MiB growth=%u MiB",
        available_mib, extra_mib, total_mib, growth_mib);
    return growth_mib;
#else
    return mode && !std::strcmp(mode, "1") ? extra_mib : 0;
#endif
}
void game::before_start(const char* main_build_id) {
    g_key_build_ok = main_build_id && std::strcmp(main_build_id, "708BCACA873EA32B") == 0;
    g_scene_boot = prepare_scene_test(main_build_id);
    g_scene_loading = g_scene_boot;
    const char* three_d_res = std::getenv("NX_3D_RES");
    if (!g_key_build_ok || !three_d_res) return;
    // Native keyboard composites scale with the 3D target. Reserve GPU space for
    // startup and the casino battle -> field transition. Fall back to redistribution on low memory.
    const unsigned transfer_mib = !std::strcmp(three_d_res, "3840x2160") ? 512 :
                                  !std::strcmp(three_d_res, "2560x1440") ? 192 :
                                  !std::strcmp(three_d_res, "1920x1080") ? 64 : 0;
    // Special battles in the Velvet Room load additional graphics even at
    // lower resolutions. Only grow the heap for this reserve; do not
    // take more from the CPU pool on devices with little free memory.
    unsigned growth_mib = transfer_mib;
#if defined(__ANDROID__)
    growth_mib += 192;
#endif
    if (!growth_mib) return;

    const LoadedModule* m = module_at(kModuleBase);
    if (!m || m->base != kModuleBase || m->info->text_size != 0x13187f0 ||
        ld<uint32_t>(m->base + 0x1024568) != 0x94001544 ||
        ld<uint32_t>(m->base + 0x102456c) != 0xa9035260 ||
        ld<uint32_t>(m->base + 0x1029a78) != 0xa9bd7bfd ||
        ld<uint32_t>(m->base + 0x1029a7c) != 0xa90157f6 ||
        ld<uint64_t>(m->base + 0x212fc68) != 0x6c400000 ||
        ld<uint64_t>(m->base + 0x212fc88) != 0x2a000000 ||
        ld<uint64_t>(m->base + 0x212fca8) != 0x28a00000) {
        log("p5r: pool rebalance skipped, main build/table signature mismatch");
        return;
    }

    const uint64_t manager = ld<uint64_t>(m->base + 0x220b6d8);
    if (manager != m->base + 0x232d1a0 || ld<uint32_t>(manager) != 0 || ld<uint64_t>(manager + 0x30) ||
        ld<uint64_t>(manager + 0x38) || ld<uint64_t>(manager + 0x40) || ld<uint64_t>(manager + 0x48)) {
        log("p5r: pool rebalance skipped, guest pools are already initialized");
        return;
    }

    growth_mib = grow_guest_heap(growth_mib);
    const uint64_t growth = uint64_t(growth_mib) << 20;
    if (growth_mib && guest_memory_budget == 0xCD500000ull &&
        guest_memory_budget + growth <= kHeapMax) {
        guest_memory_budget += growth;
        st<uint64_t>(m->base + 0x212fca8, 0x28a00000 + growth);
        log("p5r memory: expanded total=%u CPU=1732 shared=672 GPU=%u MiB",
            unsigned(guest_memory_budget >> 20), 650 + growth_mib);
        return;
    }
    if (!transfer_mib) return;
    const uint64_t transfer = uint64_t(transfer_mib) << 20;
    st<uint64_t>(m->base + 0x212fc68, 0x6c400000 - transfer);
    st<uint64_t>(m->base + 0x212fca8, 0x28a00000 + transfer);
    log("p5r: %s guest pool budget moved %u MiB from CPU to GPU before initialization",
        three_d_res, transfer_mib);
}

void game::after_init() {
    game::renderer_start();
    // P5R never binds a storage image: colour images without STORAGE keep Adreno's framebuffer compression
    // (nvn_image.cpp). config.txt's NX_IMAGE_STORAGE=1 brings it back.
    // In handheld mode (720p) the game draws its 3D at 960x540 and its post pass, HUD and menus into a 1280x720 target
    // it copies to its 1280x720 window textures; the HUD's art is made for 1080p (vertices in 1920x1080 units), so
    // shrunk to 720p its fine lines turned to specks (PROGRESO 56). NX_HUD_1080 makes those 1280x720 targets at
    // 1920x1080 (runtime, nvn_vk.h): the HUD and menus reach the screen at their own size, the 3D keeps 960x540.
    // Off by default since PROGRESO 78: on the Adreno 610 it cost ~4.5 ms of GPU a frame (casino 17.8 against 19.5
    // fps). In docked 1440p, half-resolution scene passes also use 1280x720, so never promote them as HUD.
#if defined(_WIN32)
    if (!std::getenv("NX_IMAGE_STORAGE")) _putenv_s("NX_IMAGE_STORAGE", "0");
    if (!std::getenv("NX_HUD_1080")) _putenv_s("NX_HUD_1080", "0");
    if (!std::getenv("NX_GAME_LANGUAGES")) _putenv_s("NX_GAME_LANGUAGES", "ja en-us fr de it es ko zh-hans zh-hant");
#else
    setenv("NX_IMAGE_STORAGE", "0", 0);
    // Direct GameActivity launches can still read the old launcher setting.
    const bool docked = !std::getenv("NX_HANDHELD");
    setenv("NX_HUD_1080", "0", docked);
    if (docked) log("p5r: docked mode, legacy HUD scaling disabled");
    // The text languages P5R has (runtime language.h): a device in another language gets English, not Japanese.
    setenv("NX_GAME_LANGUAGES", "ja en-us fr de it es ko zh-hans zh-hant", 0);
    // The HUD pass that darkens partly transparent HUD pixels takes alpha >= 0.9 as opaque: the BC3 art's alphas of
    // 246..254 inside the shapes made dark specks on the battle portraits (runtime nvn_spirv_patch.cpp, PROGRESO 70).
    setenv("NX_OPAQUE_FS", "21835d19dd86fcec:0.9", 0);
    // Its plain alpha-blended HUD art (textured draws only) leaves the HUD target's alpha alone (runtime nvn_draw.cpp,
    // PROGRESO 70-71): the faces' translucent layers came out grey with the threshold alone.
    setenv("NX_HUD_KEEP_ALPHA", "1", 0);
#endif
    const LoadedModule* m = module_at(find_symbol("nnMain"));
    if (m && (g_interval_setter = hook_function(m->base + 0x1048ee0, interval_setter_hook))) {
        g_main_base = m->base;
#if defined(__ANDROID__) && defined(NX_P5R)
        if (g_key_build_ok && m->base==kModuleBase && m->info->text_size==0x13187f0 &&
            ld<uint32_t>(g_main_base+0x8a3a60)==0x0b010108 && ld<uint32_t>(g_main_base+0x8a3aa0)==0x0b010108 &&
            ld<uint32_t>(g_main_base+0x88c190)==0xa9bd7bfd && ld<uint32_t>(g_main_base+0x679790)==0x0b000114) {
            hp_fn=hook_function(g_main_base+0x8a3a50,adjust_hp);
            sp_fn=hook_function(g_main_base+0x8a3a90,adjust_sp);
            item_fn=hook_function(g_main_base+0x88c190,adjust_item);
            xp_fn=hook_function(g_main_base+0x679760,adjust_xp);
            log("p5r features: HP=%d SP=%d items=%d xp=%d",!!hp_fn,!!sp_fn,!!item_fn,!!xp_fn);
        }
        if (g_key_build_ok && m->base == kModuleBase && m->info->text_size == 0x13187f0 &&
            ld<uint32_t>(m->base + 0xfe76b0) == 0x97fe2e78 &&
            ld<uint32_t>(m->base + 0xf730b4) == 0x14011847 &&
            ld<uint32_t>(m->base + 0xfb91d0) == 0xfc190fe8 &&
            ld<uint32_t>(m->base + 0xfb9200) == 0x4ea01c08) {
            dispatch_fn = hook_function(m->base + 0xfb91d0, speed_dispatch);
            if (ld<uint32_t>(m->base + 0xbab930) == 0xd10603ff &&
                ld<uint32_t>(m->base + 0xbac77c) == 0x97fa9449)
                panel_draw_fn = hook_function(m->base + 0xbab930, draw_field_panel);
            log("p5r: field guide hook=%d", !!panel_draw_fn);
            log("p5r speed: dispatch=%d", !!dispatch_fn);
        }
        const char* keyboard = std::getenv("NX_P5R_KEYBOARD");
        if ((!keyboard || std::strcmp(keyboard, "0")) && g_key_build_ok && m->base == kModuleBase &&
            m->info->text_size == 0x13187f0 &&
            ld<uint32_t>(m->base + 0xce0718) == 0xd10183ff &&
            ld<uint32_t>(m->base + 0xce071c) == 0xa9017bfd &&
            ld<uint32_t>(m->base + 0xce0720) == 0x910043fd &&
            ld<uint32_t>(m->base + 0xce0724) == 0xf90013f9 &&
            ld<uint32_t>(m->base + 0xce0734) == 0x7806b01f)
            g_keyboard_sample_original = hook_function(m->base + 0xce0718, keyboard_sample_hook);
#endif
        const char* assert_trace = std::getenv("NX_P5R_ASSERT_TRACE");
        if (plat::kDiagnostics && assert_trace && !std::strcmp(assert_trace, "1") &&
            g_key_build_ok && m->base == kModuleBase && m->info->text_size == 0x13187f0 &&
            ld<uint32_t>(m->base + 0x1028d70) == 0xa9bf7bfd &&
            ld<uint32_t>(m->base + 0x1028d74) == 0x910003fd)
            g_assert_original = hook_function(m->base + 0x1028d70, assertion_trace);
        const char* skip_intro = std::getenv("NX_P5R_SKIP_INTRO");
        const char* scene_test = std::getenv("P5R_SCENE_TEST");
        g_intro_skip = g_key_build_ok && m->base == kModuleBase && m->info->text_size == 0x13187f0 &&
                       skip_intro && !std::strcmp(skip_intro, "1") && (!scene_test || !std::strcmp(scene_test, "0"));
        if (g_intro_skip) game::pad_observer = intro_skip_observe;
        const char* pad_trace = std::getenv("NX_P5R_PAD_TRACE");
        const char* pad_trial = std::getenv("NX_P5R_XBOX_ZR_TEST");
        const char* style = std::getenv("NX_P5R_PAD_STYLE");
        const char* layout = std::getenv("NX_GAMEPAD_LAYOUT");
        g_pad_trace = pad_trace && !std::strcmp(pad_trace, "1");
        g_pad_zr_trial = pad_trial && !std::strcmp(pad_trial, "1");
        const bool want_style = style && !std::strcmp(style, "xbox");
        const bool physical = !(layout && !std::strcmp(layout, "1"));
        const bool supported = !(physical && plat::touch_enabled());
        const char* live = std::getenv("NX_P5R_LIVE_STYLE");
        const bool want_live = !live || std::strcmp(live, "0");
        if ((g_pad_trace || g_pad_zr_trial || want_style || want_live) && g_key_build_ok && m->base == kModuleBase &&
            m->info->text_size == 0x13187f0) {
            if (g_pad_trace || want_live)
                g_pad_lookup = hook_function(m->base + 0xf1be04, pad_lookup_trace);
            g_pad_construct = hook_function(m->base + 0xfb4930, pad_construct_trace);
            if (want_live && g_pad_lookup && g_pad_construct &&
                ld<uint32_t>(m->base + 0xf1beF0) == 0x528ac108 &&
                ld<uint32_t>(m->base + 0xf1cf20) == 0xa9bc7bfd &&
                ld<uint32_t>(m->base + 0xf1d680) == 0x2a0003e8 &&
                ld<uint32_t>(m->base + 0xf1f8dc) == 0xa9bc7bfd &&
                ld<uint32_t>(m->base + 0xf1fa0c) == 0x3100043f &&
                ld<uint32_t>(m->base + 0xf1b860) == 0x7100081f &&
                ld<uint32_t>(m->base + 0xf1c238) == 0xd106c3ff &&
                ld<uint32_t>(m->base + 0xf1deac) == 0x97fff66d) {
                g_live_extra_lookup = hook_function(m->base + 0xf1bef0, pad_extra_lookup);
                g_icon_init = hook_function(m->base + 0xf1cf20, key_icon_init_trace);
                if (g_live_extra_lookup && g_icon_init) {
                    g_live_descriptors = kernel_try_alloc(kLiveDescriptorBytes, 0x1000);
                    g_live_pad_ready = g_live_descriptors && p5r_pad_test::prepare(g_pad_view, false, kernel_try_alloc);
                    if (g_live_pad_ready) {
                        g_keyboard_pack_hook = hook_function(m->base + 0xf1c238, keyboard_pack_trace);
                        if (g_keyboard_pack_hook && ld<uint32_t>(m->base + 0xf20b70) == 0xd104c3ff &&
                            ld<uint32_t>(m->base + 0xf20ca4) == 0x94025b1f &&
                            ld<uint8_t>(m->base + 0x15b4a1f) == 0)
                            g_keyboard_name_hook = hook_function(m->base + 0xf20b70, keyboard_name_trace);
                        if (g_keyboard_name_hook)
                            g_keyboard_category_hook = hook_function(m->base + 0xf1b860, keyboard_category_trace);
                        for (unsigned i = 0; i < 2; ++i) {
                            if (const char* error = p5r_pad_test::prepare_ps(g_pad_view, i, kernel_try_alloc))
                                log("p5r prompts: PS%u unavailable: %s", i + 4, error);
                        }
                        log("p5r prompts: ps4=%d ps5=%d keyboard-hooks=%d",
                            !!g_pad_view.ps_base[0], !!g_pad_view.ps_base[1], !!g_keyboard_category_hook);
                    }
                }
                log("p5r live prompts: %s", g_live_pad_ready ? "armed" : "unavailable");
            }
            if (pad_trace && !std::strcmp(pad_trace, "1"))
                log("p5r pad lookup trace: %s", g_pad_lookup ? "armed" : "unsupported");
            log("p5r pad construct trace: %s", g_pad_construct ? "armed" : "unsupported");
            if (!want_live && want_style && supported && g_pad_construct) {
                g_pad_style_ready = p5r_pad_test::prepare(g_pad_view, physical, kernel_try_alloc);
            }
            if (g_live_pad_ready || g_pad_style_ready) {
                for (const auto& [name, pair] : g_pad_view.pairs) {
                    nvn::register_p5r_button(g_pad_view.nx_pak.data() + pair.nx.offset, pair.nx.size);
                    nvn::register_p5r_button(reinterpret_cast<const uint8_t*>(g_pad_view.xbox_base) + pair.xbox.offset,
                                             pair.xbox.size);
                    for (unsigned i = 0; i < 2; ++i) if (g_pad_view.ps_base[i])
                        nvn::register_p5r_button(reinterpret_cast<const uint8_t*>(g_pad_view.ps_base[i]) + pair.ps[i].offset,
                                                 pair.ps[i].size);
                }
            }
            if (!want_live && want_style) log("p5r pad style: %s", g_pad_style_ready ? "Xbox ready" : "Switch fallback");
        }
        const char* save_trace = std::getenv("NX_P5R_SAVE_TRACE");
        const char* restore_pair = std::getenv("NX_P5R_KEY_RESTORE");
        const char* action_trace = std::getenv("NX_P5R_ACTION_TRACE");
        const char* action_bindings = std::getenv("NX_P5R_ACTION_BINDINGS");
        g_action_bindings = action_bindings && std::strcmp(action_bindings, "1") == 0;
        g_action_trace = g_action_bindings || (action_trace && std::strcmp(action_trace, "1") == 0);
        g_key_restore_pair = restore_pair && std::strcmp(restore_pair, "1") == 0;
        if (((save_trace && std::strcmp(save_trace, "1") == 0) || g_key_restore_pair || g_action_trace) && g_key_build_ok && m->base == kModuleBase &&
            m->info->text_size == 0x13187f0 && ld<uint32_t>(m->base + 0x89ae40) == 0x52800128 &&
            ld<uint32_t>(m->base + 0x89aea0) == 0x52800128 && ld<uint32_t>(m->base + 0xcdead8) == 0xa9be7bfd) {
            g_save_export = hook_function(m->base + 0x89ae40, key_save_export_trace);
            g_save_load = hook_function(m->base + 0x89aea0, key_save_load_trace);
            g_key_apply = hook_function(m->base + 0xcdead8, key_apply_trace);
            if (g_action_trace) {
                g_system_decode = hook_function(m->base + 0x108c3f8, system_decode_trace);
                if (ld<uint32_t>(m->base + 0x1097520) == 0xd10343ff &&
                    ld<uint32_t>(m->base + 0x108b5d0) == 0xa9bd7bfd) {
                    g_system_load = hook_function(m->base + 0x1097520, system_load_trace);
                    g_system_parse = hook_function(m->base + 0x108b5d0, system_parse_trace);
                }
                log("p5r system decode trace: %s", g_system_decode && g_system_load && g_system_parse ? "armed" : "incomplete");
            }
            if (!g_icon_init && g_key_restore_pair && ld<uint32_t>(m->base + 0xf1cf20) == 0xa9bc7bfd &&
                ld<uint32_t>(m->base + 0xce04a0) == 0xa9be7bfd)
                g_icon_init = hook_function(m->base + 0xf1cf20, key_icon_init_trace);
            if (g_icon_init && ld<uint32_t>(m->base + 0xce12f8) != 0xa9bd7bfd) g_key_restore_pair = false;
            if (g_key_restore_pair && !g_icon_init) log("p5r key icon init: skipped");
            if (g_action_bindings && ld<uint32_t>(m->base + 0xce12f8) != 0xa9bd7bfd)
                g_action_bindings = false;
            log("p5r save trace: %s", g_save_export && g_save_load && g_key_apply ? "armed" : "incomplete");
        }
        const char* key_trace = std::getenv("NX_P5R_KEY_TRACE");
        const char* native_keys = std::getenv("NX_P5R_NATIVE_KEYS");
        const bool compact_test = g_action_bindings || (native_keys && std::strcmp(native_keys, "1") == 0);
        if (compact_test && g_key_build_ok && m->base == kModuleBase &&
            m->info->text_size == 0x13187f0 && ld<uint32_t>(m->base + 0x7a3f40) == 0xd10183ff)
            g_config_ctor = hook_function(m->base + 0x7a3f40, config_ctor);
        if (compact_test && g_config_ctor && ld<uint32_t>(m->base + 0xf2ed20) == 0xa9bb7bfd &&
            ld<uint32_t>(m->base + 0xf2f580) == 0x2944a009 && ld<uint32_t>(m->base + 0x7ebf30) == 0x71019c1f &&
            ld<uint32_t>(m->base + 0xf25770) == 0xa9bd7bfd && ld<uint32_t>(m->base + 0xf240e4) == 0xd101c3ff) {
            g_config_nav = hook_function(m->base + 0xf2ed20, config_nav);
            g_config_select = hook_function(m->base + 0xf2f580, config_select);
            g_config_label = hook_function(m->base + 0x7ebf30, config_label);
            g_config_hit = hook_function(m->base + 0xf25770, config_hit);
            g_config_rect = hook_function(m->base + 0xf240e4, config_rect);
            g_config_compact = g_config_nav && g_config_select && g_config_label && g_config_hit && g_config_rect;
            log("p5r config compact: %d", g_config_compact);
        }
        if (g_config_compact && g_config_ctor &&
            ld<uint32_t>(m->base + 0x79f710) == 0xa9be7bfd &&
            ld<uint32_t>(m->base + 0x79f728) == 0xf9402688 &&
            ld<uint32_t>(m->base + 0xcc1370) == 0x97eb78e8) {
            g_config_resource = hook_function(m->base + 0x79f710, config_resource);
            g_title_config_safe = g_config_resource != 0;
            log("p5r config title resource guard: %d", g_title_config_safe);
        }
        g_native_game_config = g_action_bindings || (native_keys && std::strcmp(native_keys, "1") == 0);
        if ((key_trace && std::strcmp(key_trace, "1") == 0) || g_native_game_config || g_title_config_safe) {
            if (g_key_build_ok && m->base == kModuleBase && m->info->text_size == 0x13187f0 &&
                ld<uint32_t>(m->base + 0x7ef500) == 0x2a1f03e0 &&
                ld<uint32_t>(m->base + 0x7ef504) == 0xd65f03c0)
                g_key_query_original = hook_function(m->base + 0x7ef500, key_query_trace);
            if (!g_key_query_original) g_title_config_safe = false;
            log("p5r key trace: %s", g_key_query_original ? "armed" : "skipped");
        }
        { // Install before any mouse is attached so hot-plug works in either camera mode.
            const bool known_mouse_build =
                m->base == kModuleBase && m->info->text_size == 0x13187f0 &&
                ld<uint32_t>(m->base + 0xa82000) == 0x6db83bef &&
                ld<uint32_t>(m->base + 0xf25c64) == 0xd101c3ff &&
                ld<uint32_t>(m->base + 0xf27810) == 0xa9bc7bfd &&
                ld<uint32_t>(m->base + 0xce153c) == 0xa9bb7bfd;
            if (known_mouse_build) {
                g_mouse_peripheral_hook = hook_function(m->base + 0xce153c, mouse_peripheral_trace);
                g_mouse_update_hook = hook_function(m->base + 0xf25c64, mouse_update_trace);
                g_mouse_hit_hook = hook_function(m->base + 0xf27810, mouse_hit_trace);
                g_mouse_camera_hook = hook_function(m->base + 0xa82000, mouse_camera_trace);
                g_mouse_device_type_hook = hook_function(m->base + 0xce0ddc, mouse_device_type_trace);
                g_mouse_relative_state_hook = hook_function(m->base + 0xfb7e00, mouse_relative_state_trace);
                log("p5r mouse trace: peripheral=%d update=%d hit=%d camera=%d",
                    g_mouse_peripheral_hook != 0, g_mouse_update_hook != 0,
                    g_mouse_hit_hook != 0, g_mouse_camera_hook != 0);
                log("p5r mouse camera gate trace: device=%d relative=%d",
                    g_mouse_device_type_hook != 0, g_mouse_relative_state_hook != 0);
            } else {
                log("p5r mouse trace: skipped, main build signature mismatch");
            }
        }
        const char* dc = std::getenv("NX_P5R_DIST_CULL");
        if ((std::getenv("NX_P5R_CULL_CHECK") || (dc && dc[0] == '1')) &&
            !(g_cull_job = hook_function(m->base + 0xab0f50, cull_job_hook)))
            log("p5r: the culling job could not be hooked");
    } else {
        log("p5r: nnMain or the frame interval setter not found: the game's own 30 fps");
    }
}
static constexpr const char* kPerfBuildTag = "launcher-a20";

void game::renderer_start() {
    static std::atomic<bool> started{false};
    if (started.exchange(true)) return;
    log("p5r perf build: %s (cached NVN state decoding, recorded bind dedup, pooled non-rendered GpuImages, fast-core submit queues)",
        kPerfBuildTag);
#if defined(__ANDROID__)
    // Universal Android defaults:
    // - Anisotropic filtering cap defaults in nvn_sampler.cpp (1x on Mali, 2x on Adreno/others unless overridden by NX_MAX_ANISO).
    // - Enable per-image deferred clears (PROGRESO 77) so P5R's depth-only clears and dual
    //   shadow-map clears fold into VK_ATTACHMENT_LOAD_OP_CLEAR instead of 12,000+ standalone
    //   vkCmdClear*Image transfer clears.
    setenv("NX_CLEARS_V2", "1", 0);
    // - Skip redundant CPU write-backs of GPU compute skinning SSBOs (s.write_backs):
    //   Submit 2 vertex shaders read Submit 1's compute-skinned buffers directly on the GPU
    //   via g_regions (nvn_written.cpp), while CPU occlusion culling uses s.late_write_backs.
    //   Saves ~3.0 ms/frame of r.before snapshot + write-combined readback on CPU.
    setenv("NX_EXP_NO_WB", "1", 0);
    // - NOTE: Keep default NX_SUBMIT_CHUNK_DRAWS=150 and frame_plan_split active on Mali!
    //   Queuing 150-draw chunks at render-pass boundaries lets the Mali-G57 GPU execute
    //   90%+ of the frame in parallel with the 25 ms CPU replay, keeping gpu_present() at
    //   ~1.1 ms instead of stalling for ~13.7 ms waiting on an unchunked command buffer.
    // - NOTE: Do NOT enable NX_MALI_FP16 globally in P5R! P5R shaders use packed bitfields,
    //   integer-as-float encodings, and high-range lighting/skinning math in fragment shaders
    //   that overflow IEEE754 fp16 (max 65504), causing severe black/corrupted screen glitches.
    // - Do NOT force-clear color attachments on every new render pass without an explicit
    //   NVN clear command; this avoids wiping UI/compositor targets updated across passes.
    setenv("NX_LOAD_CLEAR", "0", 0);
#endif
}
void game::first_frame() {}

}  // namespace nx

#if defined(__ANDROID__)
#include <jni.h>
#include <sys/mman.h>
#include <fstream>
extern "C" JNIEXPORT void JNICALL
Java_io_github_p5rrecomp_GameActivity_setGuideMode(JNIEnv*, jclass, jint mode) {
    nx::guide_mode.store(mode, std::memory_order_relaxed);
}
static bool cheat_mode() {
    std::ifstream config(nx::plat::data_root() + "/config.txt");
    std::string line;
    while (std::getline(config, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "NX_P5R_CHEATS=1") return true;
    }
    return false;
}

// Session switches for this specific Switch executable. Never patch the files on disk.
extern "C" JNIEXPORT jdouble JNICALL
Java_io_github_p5rrecomp_CheatPanel_effect(JNIEnv*, jclass, jint id, jdouble enable) {
    using namespace nx;
    if (id < 0 || id >= Count || !g_key_build_ok || !g_main_base || !plat::window_minimized() ||
        (enable != 0 && !cheat_mode())) return -1;
    if (id >= Hp) {
        const bool multiplier = id==Speed || id==Damage || id==Defense || id==XpRate;
        if (enable == 0) { trainer[id]=0; return 0; }
        if ((id==Speed && !dispatch_fn) || (id==Sp && !sp_fn) || (id==Items && !item_fn) || ((id==MaxXp || id==XpRate) && !xp_fn)
            || ((id==Hp || id==SkillCost || id==Damage || id==Defense || id==Knockout) && !hp_fn)) return -1;
        if (enable > 0) {
            if (multiplier ? enable > (id==Speed ? 10 : 9999) : enable != 1) return -1;
            trainer[id]=enable;
        }
        return multiplier ? rate(Trainer(id)) : trainer[id].load();
    }
    struct Site { uint32_t offset, original, enabled, checkOffset, check; };
    static constexpr Site ammo[] = {
        {0x8a64e0, 0x79452809, 0xd65f03c0, 0x8a64f4, 0x79052808},
        // Only the ammo-debit path (bit 12 set). Jump past the debit and the
        // action's remaining-shot decrement to 135c14. Keep all end checks.
        {0x135b70, 0xd0010696, 0x14000029, 0x135b6c, 0x366004c8}
    };
    static constexpr Site fishing{0xd6cdbc, 0x1e20282c, 0x1e2c100c, 0xd6cdd0, 0xbd12d34c};
    const Site* sites = id == Ammo ? ammo : &fishing;
    const int count = id == Ammo ? 2 : 1;
    if (id == Ammo && (ld<uint32_t>(g_main_base + 0x135bc0) != 0x941dc248 ||
                       ld<uint32_t>(g_main_base + 0x135c10) != 0x7902e348)) return -1;
    const size_t size = getpagesize();
    void* pages[2];
    int active = 0;
    for (int i = 0; i < count; ++i) {
        const auto& site = sites[i];
        const auto addr = g_main_base + site.offset;
        const auto current = ld<uint32_t>(addr);
        if (ld<uint32_t>(g_main_base + site.checkOffset) != site.check ||
            (current != site.original && current != site.enabled)) return -1;
        active += current == site.enabled;
        pages[i] = reinterpret_cast<void*>(addr & ~(size - 1));
    }
    if (enable < 0) return active == count ? 1 : active == 0 ? 0 : -1;
    if (active == (enable ? count : 0)) return enable != 0;

    // Make both pages writable before changing either instruction.
    int writable = 0;
    while (writable < count && !mprotect(pages[writable], size, PROT_READ | PROT_WRITE)) ++writable;
    bool ok = writable == count;
    if (ok) {
        for (int i = 0; i < count; ++i) {
            const auto addr = g_main_base + sites[i].offset;
            *reinterpret_cast<uint32_t*>(addr) = enable ? sites[i].enabled : sites[i].original;
            __builtin___clear_cache(reinterpret_cast<char*>(addr), reinterpret_cast<char*>(addr + 4));
        }
    }
    while (writable > 0) {
        if (mprotect(pages[--writable], size, PROT_READ | PROT_EXEC)) {
            log("p5r cheat: failed to restore guest text protection");
            ok = false;
        }
    }
    return ok ? int(enable != 0) : -1;
}


extern "C" JNIEXPORT jbyteArray JNICALL
Java_io_github_p5rrecomp_CheatPanel_field(JNIEnv* env, jclass, jint id, jbyteArray before, jbyteArray next) {
    using namespace nx;
    static constexpr struct { uint32_t offset; uint16_t size; } fields[] = {
#include "ct_fields.inc"
    };
    if (id < 0 || size_t(id) >= sizeof(fields)/sizeof(fields[0]) || !g_key_build_ok ||
        !g_main_base || !plat::window_minimized() || !cheat_mode()) {
        log("p5r cheat: unavailable build=%d paused=%d mode=%d", int(g_key_build_ok), int(plat::window_minimized()), int(cheat_mode()));
        return nullptr;
    }
    // Check both anchors in the running guest before touching a data block.
    if (ld<uint32_t>(g_main_base + 0x8808c4) != 0xb945cd00 ||
        ld<uint32_t>(g_main_base + 0x898ee4) != 0xb94dc500) return nullptr;
    const auto f = fields[id];
    const uint64_t addr = g_main_base + f.offset;
    const VmInfo v = vm_query(addr);
    if ((v.perm & 7) != 3 || addr < v.addr || v.size < f.size || addr - v.addr > v.size - f.size) return nullptr;
    auto* data = reinterpret_cast<jbyte*>(addr);
    jbyteArray out = env->NewByteArray(f.size);
    if (!out) return nullptr;
    if (next) {
        if (!before || env->GetArrayLength(before) != f.size || env->GetArrayLength(next) != f.size) return nullptr;
        std::vector<jbyte> old(f.size), value(f.size);
        env->GetByteArrayRegion(before, 0, f.size, old.data());
        env->GetByteArrayRegion(next, 0, f.size, value.data());
        if (env->ExceptionCheck() || std::memcmp(data, old.data(), f.size)) return nullptr;
        if (f.offset == 0x22725cc || f.offset == 0x22a2dc4) {
            uint32_t amount;
            std::memcpy(&amount, value.data(), sizeof(amount));
            if (amount > (f.offset == 0x22725cc ? 9999999u : 9999u)) return nullptr;
        }
        std::memcpy(data, value.data(), f.size);
        log("p5r cheat edit: field=%d bytes=%u", id, unsigned(f.size));
    }
    env->SetByteArrayRegion(out, 0, f.size, data);
    return out;
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_p5rrecomp_GameActivity_markBookmarkPoint(JNIEnv*, jclass) {
    if (!nx::plat::kDiagnostics || !nx::bookmark_active || nx::bookmark_mode == 13) return;
    std::lock_guard<std::mutex> lock(nx::bookmark_mutex);
    if (!nx::bookmark_active || nx::bookmark_runs.empty()) return;
    nx::bookmark_mark_size = nx::bookmark_runs.size();
    nx::bookmark_mark_reads = nx::bookmark_runs.back().reads;
    nx::log("p5r bookmark: marked run %zu read %u", nx::bookmark_mark_size, nx::bookmark_mark_reads);
}
extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_p5rrecomp_PauseActivity_saveBookmark(JNIEnv*, jclass) {
    std::lock_guard<std::mutex> lock(nx::bookmark_mutex);
    if (!nx::plat::kDiagnostics || !nx::bookmark_active || nx::bookmark_mode == 13 ||
        nx::bookmark_runs.empty() || nx::bookmark_path.empty() || !nx::bookmark_mark_size ||
        nx::bookmark_mark_size > nx::bookmark_runs.size() || !nx::bookmark_mark_reads ||
        nx::bookmark_mark_reads > nx::bookmark_runs[nx::bookmark_mark_size - 1].reads) return JNI_FALSE;
    const std::string tmp = nx::bookmark_path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return JNI_FALSE;
    uint32_t header[] = {0x50355242, 1, uint32_t(nx::bookmark_origin), uint32_t(nx::bookmark_mark_size)};
    nx::BookmarkRun last = nx::bookmark_runs[header[3] - 1];
    last.reads = nx::bookmark_mark_reads;
    const size_t preceding = header[3] - 1;
    bool ok = std::fwrite(header, sizeof(header), 1, f) == 1 &&
              std::fwrite(nx::bookmark_runs.data(), sizeof(nx::BookmarkRun), preceding, f) == preceding &&
              std::fwrite(&last, sizeof(last), 1, f) == 1;
    if (std::fclose(f) != 0) ok = false;
    if (ok) ok = std::rename(tmp.c_str(), nx::bookmark_path.c_str()) == 0;
    if (!ok) std::remove(tmp.c_str());
    else nx::log("p5r bookmark: saved %u runs", header[3]);
    return ok ? JNI_TRUE : JNI_FALSE;
}
#endif
