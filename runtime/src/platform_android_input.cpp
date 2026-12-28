#include <cstdlib>
// Android host (NativeActivity): memory (mmap at fixed addresses), pthreads, the app's window (ANativeWindow),
// game controllers + touch, AAudio, the Vulkan loader and android surface, a signal crash handler and
// android_main. Game data lives in the app's external files dir (see docs/ANDROID.md):
//   <files>/analysis/{main,sdk}.bin   module images (tools/nso2bin.py)
//   <files>/extract/romfs/...         the RomFS
//   <files>/user/...                  saves
//   <files>/config.txt                optional: resolution=WxH
#include <aaudio/AAudio.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/window.h>
#include <android_native_app_glue.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <jni.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_ANDROID_KHR
#include <vulkan/vulkan.h>

#include <nx/game.h>
#include <nx/runtime.h>

#include "kernel.h"
#include "platform.h"
#include "platform_android.h"
#include "prompt_input.h"
#include "keyboard_input.h"
#include "mouse_input.h"
#ifdef NX_P5R
#include "nvn/nvn_mouse_cursor_icon.h"
#endif
#include "touch_layout.h"
#include <unordered_map>

namespace nx::nvn {
void debug_request_capture();
}  // namespace nx::nvn

// Android input: game controllers and touch (split from platform_android.cpp).
namespace nx::plat {

// ---- input: game controllers + touch --------------------------------------------------------------------------
// Touch: left half = virtual stick (relative to where the finger went down); right half = four buttons in a
// diamond around the thumb (Y attack up-left, X special up-right, B dash down-left, A interact down-right), top
// corners L / R, top centre +. Games with a drawn layout (touch_layout.cpp) use its buttons instead, and may make the
// rest of the right half a second stick (P5R: the camera).

namespace {
std::mutex g_in;
struct DeviceState {
    std::unordered_map<int32_t, uint64_t> keys;  // actual key-down result, keyed by Android keycode
    PadState axes;
    PromptAxes edges;
#ifdef NX_P5R
    KeyboardKeys keyboard;
#endif
    int profile = -1;
    uint64_t last_input = 0;
};
std::unordered_map<int32_t, DeviceState> g_devices;  // guarded by g_in
#ifdef NX_P5R
std::unordered_map<int32_t, TouchKeys> g_touch_keys;
uint64_t extra_pending[4]{};
bool on_stick(float x, float y, float w, float h) {
    float sx,sy,r;
    touch_stick_rest(sx,sy,r);
    return r>0 && std::hypot((x-sx*w)/h, y/h-sy)<=r;
}
float stick_slop() {
    static const float px = [] {
        const char* value = std::getenv("NX_P5R_TOUCH_SLOP");
        return value ? std::max(1.0f, float(std::atoi(value))) : 16.0f;
    }();
    return px;
}
bool keyboard_layout() { return touch_prompt_style() == Keycaps; }
void keyboard_touch(int32_t id, const TouchButton* control) {
    if (control && control->key_slot < 0 && control->usage > 0 && control->usage < 256)
        extra_pending[control->usage/64] |= 1ull << (control->usage%64);
    if (control && control->key_slot >= 0) g_touch_keys[id].move(control->key_slot);
    else {
        auto it = g_touch_keys.find(id);
        if (it != g_touch_keys.end()) it->second.move(-1);
    }
}
#endif
MouseInput g_mouse;
std::atomic<bool> g_mouse_active{false};
bool g_capture = false;
void stop_mouse() {
    if (!g_mouse_active.exchange(false)) return;
    g_mouse = {};
    if (g_capture) request_mouse_capture(false);
    g_capture = false;
}
bool g_gamepad = false;
int32_t g_prompt_device = -1;
bool gamepad_swap_abxy();

void activate_device(int32_t id, int profile) {
    if (!pad_profile(profile)) return;
    auto& state = g_devices[id];
    stop_mouse();
    state.profile = profile;
    state.last_input = monotonic_ns();
    g_gamepad = true;
    g_prompt_device = id;
    set_prompt_input_style(profile);
    note_controller(id);
}

int controller_profile(int32_t id) {
    if (std::strcmp(game::kInfo.id, "p5r")) return -1;
    int style = controller_prompt_style(id);
    // Only unrecognised devices fall back to the general physical layout.
    if (style == -2) style = gamepad_swap_abxy() ? XboxPad : SwitchPad;
    return style;
}
void activate_touch(int profile) {
    stop_mouse();
    g_gamepad = false;
    g_prompt_device = -1;
    set_prompt_input_style(profile);
}
std::atomic<uint32_t> g_mouse_event_trace_count{0};
std::atomic<uint32_t> g_touch_mouse_trace_count{0};
std::atomic<uint32_t> g_touch_mouse_position{0};
std::atomic<uint32_t> g_touch_mouse_window_size{0};
std::atomic<int32_t> g_touch_mouse_delta_x{0};
std::atomic<int32_t> g_touch_mouse_delta_y{0};
std::atomic<bool> g_touch_mouse_contact_active{false};
std::atomic<bool> g_touch_mouse_ui_hit{false};
std::atomic<bool> g_touch_mouse_ui_open{false};
std::atomic<bool> g_touch_mouse_cursor_allowed{false};
std::atomic<uint32_t> g_touch_mouse_clicks_pending{0};
int32_t g_touch_mouse_finger = -1;
int32_t g_touch_mouse_last_x = 0, g_touch_mouse_last_y = 0;
bool g_touch_mouse_has_baseline = false;
float g_touch_mouse_down_x = 0.0f, g_touch_mouse_down_y = 0.0f;
uint64_t g_touch_mouse_down_ns = 0;
bool g_touch_mouse_dragged = false;
enum Stick : uint8_t { kNoStick, kLeftStick, kRightStick, kPendingStick, kPendingCamera };
struct Touch {
    int32_t id;
    float x0, y0, x, y;
    Stick stick;
    uint64_t button;
    uint64_t down_ns;
    bool prompt_active = false;
    float prompt_x = 0, prompt_y = 0;
    bool prompt_position_set = false;
    const TouchButton* control = nullptr;
};
std::vector<Touch> g_touches;
// A quick tap still reaches the game: a button let go sooner than kMinHoldNs after it went down stays held until
// then (some P5R menus missed taps of 100-200 ms that the game had read on several frames).
struct Latch {
    uint64_t button, until_ns;
    const TouchButton* control;
};
std::vector<Latch> g_latched;
constexpr uint64_t kMinHoldNs = 25'000'000;  // 25 ms (~1.5 frames at 60 fps) so rapid taps never coalesce into a hold

void release_touch(const Touch& t, uint64_t now) {
    if (t.button && now < t.down_ns + kMinHoldNs) g_latched.push_back({t.button, t.down_ns + kMinHoldNs, t.control});
}
float g_w = 1, g_h = 1;

void touch_stick_prompt(Touch& t) {
    if (t.stick == kNoStick) return;
    if (!t.prompt_position_set) {
        t.prompt_x = t.x0;
        t.prompt_y = t.y0;
        t.prompt_position_set = true;
    }
    const float radius = std::max(1.f, g_h * (stick_zone().travel / 1000.f));
    const float movement = std::hypot(t.x - t.prompt_x, t.y - t.prompt_y) / radius;
    if (movement < 0.08f) return;
    t.prompt_x = t.x;
    t.prompt_y = t.y;
    const float displacement = std::hypot(t.x - t.x0, t.y - t.y0) / radius;
    const bool active = displacement > (t.prompt_active ? 0.12f : 0.20f);
    if (!t.prompt_active && prompt_touch_motion(displacement, movement, false)) activate_touch(touch_prompt_style());
    t.prompt_active = active;
}
int g_cam_look_fingers = 0;  // look fingers down right now (diagnostics)

uint64_t g_last_touch_ns = 0;  // the drawn controls dim after kTouchIdleNs without a touch
constexpr uint64_t kTouchIdleNs = 8'000'000'000;

bool gamepad_swap_abxy() {
    const char* e = std::getenv("NX_GAMEPAD_LAYOUT");
    return e && std::strcmp(e, "1") == 0;
}

constexpr std::array<uint64_t, 16> kGamepadButtonBits = {
    kA, kB, kX, kY, kL, kR, kZL, kZR, kPlus, kMinus, kStickL, kStickR,
    kLeft, kUp, kRight, kDown
};

int32_t canonical_gamepad_key(int32_t k) {
    switch (k) {
        case AKEYCODE_BUTTON_1: return AKEYCODE_BUTTON_Y;
        case AKEYCODE_BUTTON_2: return AKEYCODE_BUTTON_B;
        case AKEYCODE_BUTTON_3: return AKEYCODE_BUTTON_A;
        case AKEYCODE_BUTTON_4: return AKEYCODE_BUTTON_X;
        case AKEYCODE_BUTTON_5: case AKEYCODE_BUTTON_C: return AKEYCODE_BUTTON_L2;
        case AKEYCODE_BUTTON_6: case AKEYCODE_BUTTON_Z: return AKEYCODE_BUTTON_R2;
        case AKEYCODE_BUTTON_7: return AKEYCODE_BUTTON_L1;
        case AKEYCODE_BUTTON_8: return AKEYCODE_BUTTON_R1;
        case AKEYCODE_BUTTON_9: return AKEYCODE_BUTTON_SELECT;
        case AKEYCODE_BUTTON_10: case AKEYCODE_BUTTON_MODE: return AKEYCODE_BUTTON_START;
        case AKEYCODE_BUTTON_11: return AKEYCODE_BUTTON_THUMBL;
        case AKEYCODE_BUTTON_12: return AKEYCODE_BUTTON_THUMBR;
        default: return k;
    }
}

struct GamepadMap {
    bool active = false;
    std::array<int32_t, kGamepadButtonBits.size()> keys{};
};

const GamepadMap& gamepad_map() {
    static std::string previous;
    static GamepadMap map;
    const char* value = !std::strcmp(game::kInfo.id, "p5r") ? nullptr : std::getenv("NX_GAMEPAD_MAP");
    const std::string current = value ? value : "";
    if (current == previous) return map;
    previous = current;
    map = GamepadMap{};
    if (current.empty()) return map;
    const char* p = current.c_str();
    for (size_t i = 0; i < map.keys.size(); i++) {
        char* end = nullptr;
        long key = std::strtol(p, &end, 10);
        if (end == p || key <= AKEYCODE_UNKNOWN || key > 4096
                || (i + 1 < map.keys.size() ? *end != ',' : *end != '\0')) {
            map = GamepadMap{};
            return map;
        }
        map.keys[i] = int32_t(key);
        p = i + 1 < map.keys.size() ? end + 1 : end;
    }
    map.active = true;
    return map;
}

bool known_gamepad_key(int32_t k) {
    switch (k) {
        case AKEYCODE_BUTTON_A: case AKEYCODE_BUTTON_B: case AKEYCODE_BUTTON_X: case AKEYCODE_BUTTON_Y:
        case AKEYCODE_BUTTON_L1: case AKEYCODE_BUTTON_R1: case AKEYCODE_BUTTON_L2: case AKEYCODE_BUTTON_R2:
        case AKEYCODE_BUTTON_C: case AKEYCODE_BUTTON_Z: case AKEYCODE_BUTTON_START: case AKEYCODE_BUTTON_SELECT:
        case AKEYCODE_BUTTON_MODE: case AKEYCODE_BUTTON_THUMBL: case AKEYCODE_BUTTON_THUMBR:
        case AKEYCODE_BUTTON_1: case AKEYCODE_BUTTON_2: case AKEYCODE_BUTTON_3: case AKEYCODE_BUTTON_4:
        case AKEYCODE_BUTTON_5: case AKEYCODE_BUTTON_6: case AKEYCODE_BUTTON_7: case AKEYCODE_BUTTON_8:
        case AKEYCODE_BUTTON_9: case AKEYCODE_BUTTON_10: case AKEYCODE_BUTTON_11: case AKEYCODE_BUTTON_12:
        case AKEYCODE_DPAD_LEFT: case AKEYCODE_DPAD_UP: case AKEYCODE_DPAD_RIGHT: case AKEYCODE_DPAD_DOWN:
        case AKEYCODE_BACK: return true;
        default: return false;
    }
}

float stick_sens() {
    const char* e = std::getenv("NX_STICK_SENSITIVITY");
    return float(std::clamp(e ? std::atoi(e) : 100, 25, 300)) / 100.0f;
}

// NX_CAMERA_MODE (config.txt, the launcher's "Camera Control Mode"): how a touch on the right turns the camera.
//   float (default) - a virtual stick under the thumb: the offset from where the finger went down is the stick's
//                     tilt, so holding the thumb still keeps turning at that rate (what every phone port does);
//   fixed           - the same stick, but only inside a fixed circle on the right; touches elsewhere are ignored, so a
//                     stray thumb on the right edge no longer swings the camera.
//   direct          - a REAL touch camera: the finger's travel becomes DEGREES and the camera spends them over the
//                     following frames. Holding the thumb still adds nothing, so the turn stops at once; a fast
//                     swipe adds its whole distance at once, so it turns the whole way however few frames it lasted.
//                     See the block in read_pad() for the difference and the measured rate.
//
// There used to be a third mode, "swipe", which turned the camera by how far the finger moved *since the last frame*
// and carried nothing over. It was removed: it is not how any port of this game works, and it is unfixable by
// calibration -- a slow drag moves 1-2 px per frame, which maps to a tilt below the game's own dead zone, so slow
// drags did nothing at all; a fast flick delivered its whole distance in one or two MOVE events, so the picture jumped
// instead of turning. Reported as "slow movement does nothing, fast movement stutters and sometimes goes the wrong
// way".
//
// ★ NOTE ON THAT REMOVAL: it removed the *per-frame speed model*, which is a different thing from what `direct`
// does now. The speed model divided the frame's travel by the frame's duration to get a VELOCITY and fed that as a
// tilt; it had no carry, so anything the game's dead zone swallowed was lost for good. `direct` accumulates the
// unanswered DEGREES and keeps spending them, so the dead zone cannot eat the swipe, and there is no velocity term
// at all -- only how many pixels the finger moved and how many degrees that is worth.
enum class CameraMode : uint8_t { kFloat, kFixed, kDirect };
CameraMode camera_mode() {
    const char* e = std::getenv("NX_CAMERA_MODE");
    if (e && std::strcmp(e, "direct") == 0) return CameraMode::kDirect;
    if (e && std::strcmp(e, "fixed") == 0) return CameraMode::kFixed;
    return CameraMode::kFloat;
}
bool direct_mode() { return camera_mode() == CameraMode::kDirect; }

bool wheel_mode() {
#ifdef NX_P5R
    const char* mode = std::getenv("NX_CAMERA_MODE");
    return mode && (!std::strcmp(mode, "float") || !std::strcmp(mode, "fixed"));
#else
    return false;
#endif
}

bool touch_mouse_mode() {
    const char* mode = std::getenv("NX_CAMERA_MODE");
    const char* legacy = std::getenv("NX_TOUCH_MOUSE");
    return (mode && (!std::strcmp(mode, "touch") || !std::strcmp(mode, "swipe")))
            || (legacy && !std::strcmp(legacy, "1"));
}

void set_touch_mouse_position(float x, float y) {
    const uint16_t nx = uint16_t(std::clamp(x / std::max(1.0f, g_w), 0.0f, 1.0f) * 65535.0f);
    const uint16_t ny = uint16_t(std::clamp(y / std::max(1.0f, g_h), 0.0f, 1.0f) * 65535.0f);
    if (g_touch_mouse_has_baseline) {
        g_touch_mouse_delta_x.fetch_add(int32_t(nx) - g_touch_mouse_last_x, std::memory_order_relaxed);
        g_touch_mouse_delta_y.fetch_add(int32_t(ny) - g_touch_mouse_last_y, std::memory_order_relaxed);
    }
    g_touch_mouse_last_x = nx;
    g_touch_mouse_last_y = ny;
    g_touch_mouse_has_baseline = true;
    g_touch_mouse_position.store((uint32_t(nx) << 16) | ny, std::memory_order_relaxed);
    static std::atomic<uint32_t> position_lines{0};
    const uint32_t n = position_lines.fetch_add(1, std::memory_order_relaxed);
    if (n < 80) log("touch mouse position n=%u xy=%.1f,%.1f norm=%u,%u window=%.0f,%.0f",
                    n, double(x), double(y), nx, ny, double(g_w), double(g_h));
}

// ★ MEASURED, NOT GUESSED (2026-12-09, NX_STICK_PROBE_ANGLE): a full right tilt turned the live camera
// 30.0 degrees every 166.7 ms -- 180 deg/s. That is what "a full tilt" is worth to this game, so asking for X
// degrees in a frame means asking for a tilt of X / (kDirectDegPerSec * dt). If the game's camera speed option or a
// particular camera changes that rate, this constant is the one to re-measure.
constexpr float kDirectDegPerSec = 180.0f;

// Degrees per pixel of finger travel. NX_CAM_TOUCH_DEG_PER_PX_H / _V (hundredths of a degree per pixel), so the
// same drag turns the same amount at any resolution -- the "so many degrees for so many pixels" of
// BOTWRecompAndroid's touch_cam.c, and WWHD's degrees-per-inch scaled the same way.
float direct_deg_per_px_h() {
    static const float v = [] {
        const char* e = std::getenv("NX_CAM_TOUCH_DEG_PER_PX_H");
        const float f = e ? float(std::atof(e)) : 0.22f;
        return f > 0.0f ? f : 0.22f;
    }();
    return v;
}
float direct_deg_per_px_v() {
    static const float v = [] {
        const char* e = std::getenv("NX_CAM_TOUCH_DEG_PER_PX_V");
        const float f = e ? float(std::atof(e)) : 0.22f;
        return f > 0.0f ? f : 0.22f;
    }();
    return v;
}

// Degrees the finger has asked for but the camera has not turned yet. Reset when a finger goes down or leaves.
float g_direct_owed_x = 0.0f, g_direct_owed_y = 0.0f;
int32_t g_direct_finger = INT32_MIN;
uint64_t g_direct_last_touch_ns = 0;

// Where the fixed wheel sits when NX_CAMERA_MODE=fixed: the right half's middle, radius a fraction of the height.
constexpr float kFixedCamX = 0.80f, kFixedCamY = 0.50f, kFixedCamR = 0.22f;

// The wheel's sensitivity (fixed and floating alike): NX_CAMERA_SENSITIVITY, percent.
float wheel_sens() {
    const char* e = std::getenv("NX_CAMERA_SENSITIVITY");
    return float(std::clamp(e ? std::atoi(e) : 100, 25, 300)) / 100.0f;
}

uint64_t key_to_button_default(int32_t k, int profile = -1) {
    if (!pad_profile(profile) && !std::strcmp(game::kInfo.id, "p5r"))
        profile = gamepad_swap_abxy() ? XboxPad : SwitchPad;
    if (pad_profile(profile)) {
        unsigned position;
        switch (canonical_gamepad_key(k)) {
            case AKEYCODE_BUTTON_A: position = 0; break;
            case AKEYCODE_BUTTON_B: position = 1; break;
            case AKEYCODE_BUTTON_X: position = 2; break;
            case AKEYCODE_BUTTON_Y: position = 3; break;
            default: position = 4; break;
        }
        if (position < 4) return kA << android_face(profile, position);
    }
    if (gamepad_swap_abxy()) {
        switch (k) {
            case AKEYCODE_BUTTON_A:
            case AKEYCODE_BUTTON_3: return kA;  // bottom face button (Cross / A)
            case AKEYCODE_BUTTON_B:
            case AKEYCODE_BUTTON_2: return kB;  // right face button (Circle / B)
            case AKEYCODE_BUTTON_X:
            case AKEYCODE_BUTTON_4: return kX;  // left face button (Square / X)
            case AKEYCODE_BUTTON_Y:
            case AKEYCODE_BUTTON_1: return kY;  // top face button (Triangle / Y)
            default: break;
        }
    } else {
        switch (k) {
            case AKEYCODE_BUTTON_A:
            case AKEYCODE_BUTTON_3: return kB;  // bottom face button = Nintendo B
            case AKEYCODE_BUTTON_B:
            case AKEYCODE_BUTTON_2: return kA;  // right face button = Nintendo A
            case AKEYCODE_BUTTON_X:
            case AKEYCODE_BUTTON_4: return kY;  // left face button = Nintendo Y
            case AKEYCODE_BUTTON_Y:
            case AKEYCODE_BUTTON_1: return kX;  // top face button = Nintendo X
            default: break;
        }
    }
    switch (k) {
        case AKEYCODE_BUTTON_L1:
        case AKEYCODE_BUTTON_7: return kL;
        case AKEYCODE_BUTTON_R1:
        case AKEYCODE_BUTTON_8: return kR;
        case AKEYCODE_BUTTON_L2:
        case AKEYCODE_BUTTON_5:
        case AKEYCODE_BUTTON_C: return kZL;
        case AKEYCODE_BUTTON_R2:
        case AKEYCODE_BUTTON_6:
        case AKEYCODE_BUTTON_Z: return kZR;
        case AKEYCODE_BUTTON_START:
        case AKEYCODE_BUTTON_10:
        case AKEYCODE_BUTTON_MODE: return kPlus;
        case AKEYCODE_BUTTON_SELECT:
        case AKEYCODE_BUTTON_9: return kMinus;
        case AKEYCODE_BUTTON_THUMBL:
        case AKEYCODE_BUTTON_11: return kStickL;
        case AKEYCODE_BUTTON_THUMBR:
        case AKEYCODE_BUTTON_12: return kStickR;
        case AKEYCODE_DPAD_LEFT: return kLeft;
        case AKEYCODE_DPAD_UP: return kUp;
        case AKEYCODE_DPAD_RIGHT: return kRight;
        case AKEYCODE_DPAD_DOWN: return kDown;
        case AKEYCODE_BACK: return kMinus;
        // A keyboard: Enter / Space confirm (A), Escape goes back (B). (Some tablets keep BUTTON_B for their stylus.)
        case AKEYCODE_ENTER: case AKEYCODE_NUMPAD_ENTER: case AKEYCODE_SPACE: case AKEYCODE_DPAD_CENTER: return kA;
        case AKEYCODE_ESCAPE: return kB;
        default: return 0;
    }
}

uint64_t key_to_button(int32_t k) {
    const GamepadMap& map = gamepad_map();
    if (!map.active) return key_to_button_default(k);
    const int32_t canonical = canonical_gamepad_key(k);
    for (size_t i = 0; i < map.keys.size(); i++)
        if (canonical_gamepad_key(map.keys[i]) == canonical) return kGamepadButtonBits[i];
    if (known_gamepad_key(k)) return 0;
    // Preserve keyboard controls while a custom controller map is active.
    switch (k) {
        case AKEYCODE_ENTER: case AKEYCODE_NUMPAD_ENTER: case AKEYCODE_SPACE: case AKEYCODE_DPAD_CENTER: return kA;
        case AKEYCODE_ESCAPE: return kB;
        default: return 0;
    }
}

uint64_t touch_button(float x, float y) {
    float nx_ = x / g_w, ny = y / g_h;
    if (ny < 0.2f) return nx_ < 0.6f ? (nx_ < 0.45f ? kL : kPlus) : (nx_ > 0.85f ? kR : kZR);
    bool up = ny < 0.6f, right = nx_ > 0.8f;
    if (up) return right ? kX : kY;
    return right ? kA : kB;
}

}  // namespace

int32_t on_input(android_app*, AInputEvent* e) {
    if (AInputEvent_getType(e) == AINPUT_EVENT_TYPE_KEY && AKeyEvent_getKeyCode(e) == AKEYCODE_BACK) {
        const int32_t source = AInputEvent_getSource(e);
#ifdef NX_P5R
        // When the gear is hidden, system Back must still reach GameActivity.
        if ((source & AINPUT_SOURCE_GAMEPAD) != AINPUT_SOURCE_GAMEPAD &&
            (source & AINPUT_SOURCE_JOYSTICK) != AINPUT_SOURCE_JOYSTICK &&
            (!touch_enabled() || touch_hidden())) return 0;
#endif
        const char* scene = std::getenv("P5R_SCENE_TEST");
        const char* bookmark_dir = std::getenv("P5R_BOOKMARK_DIR");
        if (bookmark_dir && bookmark_dir[0] && scene &&
            (!std::strcmp(scene, "11") || !std::strcmp(scene, "12") || !std::strcmp(scene, "13") ||
             !std::strcmp(scene, "150")) &&
            (source & AINPUT_SOURCE_GAMEPAD) != AINPUT_SOURCE_GAMEPAD &&
            (source & AINPUT_SOURCE_JOYSTICK) != AINPUT_SOURCE_JOYSTICK)
            return 0;  // Let NativeActivity deliver system Back to Java during bookmark sessions.
    }
    std::lock_guard lk(g_in);
    int32_t type = AInputEvent_getType(e);
    int32_t src = AInputEvent_getSource(e);
    if (type == AINPUT_EVENT_TYPE_KEY) {
        const bool controller = (src & AINPUT_SOURCE_GAMEPAD) == AINPUT_SOURCE_GAMEPAD ||
                                (src & AINPUT_SOURCE_JOYSTICK) == AINPUT_SOURCE_JOYSTICK;
        const int key = AKeyEvent_getKeyCode(e);
        const bool keyboard = !controller && key != AKEYCODE_BACK &&
                              (src & AINPUT_SOURCE_KEYBOARD) == AINPUT_SOURCE_KEYBOARD &&
                              !std::strcmp(game::kInfo.id, "p5r");
        const int32_t id = AInputEvent_getDeviceId(e);
        const auto action = AKeyEvent_getAction(e);
#ifdef NX_P5R
        if (keyboard) {
            if (keyboard_slot(key) < 0) return 0;
            if (action == AKEY_EVENT_ACTION_DOWN) {
                auto& state = g_devices[id];
                if (state.keyboard.press(key, AKeyEvent_getRepeatCount(e) != 0)) {
                    state.profile = Keycaps;
                    state.last_input = monotonic_ns();
                    g_prompt_device = id;
                    set_prompt_input_style(Keycaps);
                }
                return 1;
            }
            if (action == AKEY_EVENT_ACTION_UP) {
                const auto it = g_devices.find(id);
                if (it != g_devices.end()) {
                    if (AKeyEvent_getFlags(e) & AKEY_EVENT_FLAG_CANCELED) it->second.keyboard.cancel(key);
                    else it->second.keyboard.release(key);
                }
                return 1;
            }
            return 0;
        }
#endif
        if (action == AKEY_EVENT_ACTION_UP) {
            const auto it = g_devices.find(id);
            return it != g_devices.end() && it->second.keys.erase(key) ? 1 : 0;
        }
        if (action != AKEY_EVENT_ACTION_DOWN) return 0;
        auto& state = g_devices[id];
        if (state.keys.count(key)) return 1;
        if (AKeyEvent_getRepeatCount(e)) return 0;
        uint64_t b = keyboard ? key_to_button_default(key) : key_to_button(key);
        if (keyboard && !b) {
            switch (key) {
                case AKEYCODE_J: b = kA; break;
                case AKEYCODE_K: b = kB; break;
                case AKEYCODE_U: b = kX; break;
                case AKEYCODE_I: b = kY; break;
                case AKEYCODE_Q: b = kL; break;
                case AKEYCODE_E: b = kR; break;
                case AKEYCODE_1: b = kZL; break;
                case AKEYCODE_3: b = kZR; break;
                case AKEYCODE_F: b = kStickL; break;
                case AKEYCODE_G: b = kStickR; break;
                case AKEYCODE_TAB: b = kMinus; break;
                case AKEYCODE_P: b = kPlus; break;
            }
        }
        if (!b) return 0;
        if (controller) {
            const int profile = controller_profile(id);
            if (pad_profile(profile)) {
                if (!gamepad_map().active) b = key_to_button_default(key, profile);
                activate_device(id, profile);
            } else {
                g_gamepad = true;
                note_controller(id);
            }
        } else if (keyboard) activate_device(id, Keycaps);
        state.keys[key] = b;
        return 1;
    }
    if (type != AINPUT_EVENT_TYPE_MOTION) return 0;
    const bool relative = (src & AINPUT_SOURCE_MOUSE_RELATIVE) == AINPUT_SOURCE_MOUSE_RELATIVE;
    if ((relative || (src & AINPUT_SOURCE_MOUSE) == AINPUT_SOURCE_MOUSE) &&
        !std::strcmp(game::kInfo.id, "p5r")) {
        const int kind = AMotionEvent_getAction(e) & AMOTION_EVENT_ACTION_MASK;
        if (kind == AMOTION_EVENT_ACTION_CANCEL) {
            stop_mouse();
            return 1;
        }
        const bool motion = kind == AMOTION_EVENT_ACTION_MOVE || kind == AMOTION_EVENT_ACTION_HOVER_MOVE;
        if (!motion && kind != AMOTION_EVENT_ACTION_DOWN && kind != AMOTION_EVENT_ACTION_UP &&
            kind != AMOTION_EVENT_ACTION_BUTTON_PRESS && kind != AMOTION_EVENT_ACTION_BUTTON_RELEASE &&
            kind != AMOTION_EVENT_ACTION_SCROLL) return 0;
        if (relative && !g_capture) return 1; // queued before release
        const int device = AInputEvent_getDeviceId(e);
        if (device != g_mouse.device) {
            stop_mouse();
            g_mouse.device = device;
        }
        if (!g_mouse_active.exchange(true)) {
            g_touch_mouse_delta_x.store(0);
            g_touch_mouse_delta_y.store(0);
            g_touch_mouse_has_baseline = false;
        }
        g_prompt_device = device;
        set_prompt_input_style(Keycaps);
        unsigned bits = AMotionEvent_getButtonState(e) & 3;
        if (!bits && kind == AMOTION_EVENT_ACTION_DOWN) bits = 1; // Android mouse tap
        if (kind == AMOTION_EVENT_ACTION_UP) bits = 0;
        g_mouse.buttons(bits, g_touch_mouse_ui_open.load());
        if (kind == AMOTION_EVENT_ACTION_SCROLL)
            g_mouse.scroll += AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_VSCROLL, 0);
        if (relative) {
            if (motion) {
                for (size_t i = 0; i < AMotionEvent_getHistorySize(e); ++i)
                    g_mouse.move(AMotionEvent_getHistoricalX(e, 0, i), AMotionEvent_getHistoricalY(e, 0, i));
                g_mouse.move(AMotionEvent_getX(e, 0), AMotionEvent_getY(e, 0));
            }
        } else {
            if (ANativeWindow* w = android_window()) {
                g_w = float(ANativeWindow_getWidth(w));
                g_h = float(ANativeWindow_getHeight(w));
            }
            const auto width = uint32_t(std::clamp(g_w, 1.0f, 65535.0f));
            const auto height = uint32_t(std::clamp(g_h, 1.0f, 65535.0f));
            g_touch_mouse_window_size.store((width << 16) | height);
            const auto x = uint32_t(std::clamp(AMotionEvent_getX(e, 0) / width, 0.0f, 1.0f) * 65535);
            const auto y = uint32_t(std::clamp(AMotionEvent_getY(e, 0) / height, 0.0f, 1.0f) * 65535);
            g_touch_mouse_position.store((x << 16) | y);
            if (motion && !g_touch_mouse_cursor_allowed.load())
                g_mouse.move(AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_RELATIVE_X, 0),
                             AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_RELATIVE_Y, 0));
        }
        // ViewRootImpl resolves PointerIcon after the native input queue.
        return !relative && kind == AMOTION_EVENT_ACTION_HOVER_MOVE ? 0 : 1;
    }
    if (touch_mouse_mode()) {
        static std::atomic<uint32_t> any_motion_lines{0};
        const uint32_t n = any_motion_lines.fetch_add(1, std::memory_order_relaxed);
        const size_t count = AMotionEvent_getPointerCount(e);
        if (n < 64) log("touch mouse motion source n=%u src=%x action=%x pointers=%zu xy=%.1f,%.1f",
                        n, src, AMotionEvent_getAction(e), count,
                        count ? double(AMotionEvent_getX(e, 0)) : 0.0,
                        count ? double(AMotionEvent_getY(e, 0)) : 0.0);
    }
    if ((src & AINPUT_SOURCE_TOUCHSCREEN) != AINPUT_SOURCE_TOUCHSCREEN &&
        (src & AINPUT_SOURCE_JOYSTICK) != AINPUT_SOURCE_JOYSTICK) {
        static const bool trace_unknown_motion = [] {
            const char* e = std::getenv("NX_ANDROID_MOUSE_TRACE");
            return e && e[0] == '1';
        }();
        if (trace_unknown_motion) {
            const uint32_t n = g_mouse_event_trace_count.fetch_add(1, std::memory_order_relaxed);
            const size_t pointers = AMotionEvent_getPointerCount(e);
            if (n < 64) log("android non-touch motion n=%u device=%d src=%x action=%x pointers=%zu xy=%.1f,%.1f buttons=%x",
                n, AInputEvent_getDeviceId(e), src, AMotionEvent_getAction(e), pointers,
                pointers ? AMotionEvent_getX(e, 0) : 0.0f, pointers ? AMotionEvent_getY(e, 0) : 0.0f,
                AMotionEvent_getButtonState(e));
        }
    }
    if ((src & AINPUT_SOURCE_JOYSTICK) == AINPUT_SOURCE_JOYSTICK) {
        // Radial 2D deadzone so circular physical sticks still reach 100% magnitude on diagonals.
        auto stick_axes = [&](int32_t ax, int32_t ay, int32_t& out_x, int32_t& out_y) {
            float x = AMotionEvent_getAxisValue(e, ax, 0);
            float y = -AMotionEvent_getAxisValue(e, ay, 0);
            constexpr float kDeadzone = 0.12f;
            constexpr float kOuter = 0.95f;
            float mag = std::hypot(x, y);
            if (mag <= kDeadzone) {
                out_x = 0;
                out_y = 0;
                return;
            }
            float scaled = std::min(1.0f, (mag - kDeadzone) / (kOuter - kDeadzone));
            float inv = scaled / mag;
            out_x = int32_t(std::clamp(x * inv, -1.f, 1.f) * kStickMax);
            out_y = int32_t(std::clamp(y * inv, -1.f, 1.f) * kStickMax);
        };
        const int32_t device = AInputEvent_getDeviceId(e);
        auto& state = g_devices[device];
        auto& axes = state.axes;
        stick_axes(AMOTION_EVENT_AXIS_X, AMOTION_EVENT_AXIS_Y, axes.lx, axes.ly);
        int32_t rx = 0, ry = 0;
        stick_axes(AMOTION_EVENT_AXIS_Z, AMOTION_EVENT_AXIS_RZ, rx, ry);
        if (!rx && !ry) stick_axes(AMOTION_EVENT_AXIS_RX, AMOTION_EVENT_AXIS_RY, rx, ry);
        axes.rx = rx;
        axes.ry = ry;
        float hx = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_HAT_X, 0);
        float hy = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_HAT_Y, 0);
        uint64_t axis_buttons = 0;
        if (hx < -0.5f) axis_buttons |= kLeft;
        if (hx > 0.5f) axis_buttons |= kRight;
        if (hy < -0.5f) axis_buttons |= kUp;
        if (hy > 0.5f) axis_buttons |= kDown;
        // Hysteresis prevents analog trigger chatter near the threshold, and keeping axis buttons separate from
        // digital keys prevents stick MotionEvents from clearing L2/R2/D-pad presses (Third Eye flicker).
        constexpr float kTrigPress = 0.35f;
        constexpr float kTrigRelease = 0.20f;
        const float l_trig = std::max(AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_LTRIGGER, 0),
                                      AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_BRAKE, 0));
        const float r_trig = std::max(AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_RTRIGGER, 0),
                                      AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_GAS, 0));
        const float prompt_axes[8] = {
            std::hypot(AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_X, 0),
                       AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_Y, 0)),
            std::max(std::hypot(AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_Z, 0),
                                AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_RZ, 0)),
                     std::hypot(AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_RX, 0),
                                AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_RY, 0))),
            std::max(0.f, -hx), std::max(0.f, hx), std::max(0.f, -hy), std::max(0.f, hy), l_trig, r_trig
        };
        const uint64_t previous = axes.buttons;
        if (l_trig > ((previous & kZL) ? kTrigRelease : kTrigPress)) axis_buttons |= kZL;
        if (r_trig > ((previous & kZR) ? kTrigRelease : kTrigPress)) axis_buttons |= kZR;
        axes.buttons = axis_buttons;
        if (state.edges.update(prompt_axes) || (axis_buttons & ~previous)) {
            const int profile = controller_profile(device);
            if (pad_profile(profile)) activate_device(device, profile);
            else { g_gamepad = true; note_controller(device); }
        }
        return 1;
    }
    if ((src & AINPUT_SOURCE_TOUCHSCREEN) != AINPUT_SOURCE_TOUCHSCREEN) return 0;
    int32_t action = AMotionEvent_getAction(e);
    int32_t kind = action & AMOTION_EVENT_ACTION_MASK;
    if (kind == AMOTION_EVENT_ACTION_DOWN && g_mouse_active.load()) activate_touch(touch_prompt_style());
    // 3-finger tap (outside the P5R controls) (only when Debug logging / NX_ENABLE_LOG=1 is enabled):
    // arms a 1-frame draw trace (trace_draws) + frame dump (dump_frames) with a 2-second debounce.
    if (kind == AMOTION_EVENT_ACTION_POINTER_DOWN && AMotionEvent_getPointerCount(e) == 3) {
        static const bool log_on = [] {
#ifdef NX_P5R
            // Android uses a three-finger swipe for screenshots.
            const char* gesture = std::getenv("NX_P5R_TRACE_GESTURE");
            if (!gesture || std::strcmp(gesture, "1") != 0) return false;
#endif
            const char* en = std::getenv("NX_ENABLE_LOG");
            return !en || (en[0] != '0' && std::strcmp(en, "false") != 0);
        }();
        static uint64_t s_last_hotkey_ns = 0;
        const uint64_t now_hk = monotonic_ns();
        bool shortcut = log_on;
#ifdef NX_P5R
        for (const auto& t : g_touches)
            if (t.control || t.stick != kNoStick) shortcut = false;
        for (size_t i = 0; shortcut && i < 3; ++i)
            if (touch_hit(AMotionEvent_getX(e, i) / g_w, AMotionEvent_getY(e, i) / g_h, g_w / g_h))
                shortcut = false;
#endif
        if (shortcut && now_hk >= s_last_hotkey_ns + 2'000'000'000ull) {
            s_last_hotkey_ns = now_hk;
            nx::nvn::debug_request_capture();
            nx::log("debug hotkey (3-finger tap): armed trace_draws + dump_hud + dump_frames");
#ifndef NX_P5R
            show_toast("Debug trace captured");
#endif
        }
#ifndef NX_P5R
        return 1;
#endif
    }
    size_t index = size_t((action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT);
    const uint64_t now = monotonic_ns();
    g_last_touch_ns = now;
    if (ANativeWindow* w = android_window()) {
        g_w = float(ANativeWindow_getWidth(w));
        g_h = float(ANativeWindow_getHeight(w));
    }
    const uint32_t window_width = uint32_t(std::clamp(g_w, 1.0f, 65535.0f));
    const uint32_t window_height = uint32_t(std::clamp(g_h, 1.0f, 65535.0f));
    g_touch_mouse_window_size.store((window_width << 16) | window_height, std::memory_order_relaxed);
    static const float look_from = [] {
        const char* e = std::getenv("NX_LOOK_SPLIT");
        float v = e ? float(std::atof(e)) / 100.0f : 0.65f;
        return std::clamp(v, 0.30f, 0.95f);
    }();
    const bool wheel = wheel_mode();
    if (wheel || touch_mouse_mode()) {
        const uint32_t trace = g_touch_mouse_trace_count.fetch_add(1, std::memory_order_relaxed);
        if (trace < 64) {
            const size_t count = AMotionEvent_getPointerCount(e);
            log("touch mouse input n=%u src=%x action=%x pointers=%zu xy=%.1f,%.1f",
                trace, src, action, count, count ? double(AMotionEvent_getX(e, 0)) : 0.0,
                count ? double(AMotionEvent_getY(e, 0)) : 0.0);
        }
        size_t drawn = 0;
        touch_buttons(drawn);
        if (kind == AMOTION_EVENT_ACTION_DOWN) {
#ifdef NX_P5R
            for (const auto& t : g_touches) keyboard_touch(t.id, nullptr);
#endif
            g_touches.clear();
            g_gamepad = false;
            g_touch_mouse_finger = -1;
            g_touch_mouse_has_baseline = false;
            g_touch_mouse_contact_active.store(false, std::memory_order_relaxed);
            g_touch_mouse_ui_hit.store(false, std::memory_order_relaxed);
            g_touch_mouse_delta_x.store(0, std::memory_order_relaxed);
            g_touch_mouse_delta_y.store(0, std::memory_order_relaxed);
        }
        if (kind == AMOTION_EVENT_ACTION_DOWN || kind == AMOTION_EVENT_ACTION_POINTER_DOWN) {
            const float x = AMotionEvent_getX(e, index), y = AMotionEvent_getY(e, index);
            const auto* control = drawn ? touch_hit(x / g_w, y / g_h, g_w / g_h) : nullptr;
            const int32_t id = AMotionEvent_getPointerId(e, index);
            if (control) {
                activate_touch(control->profile);
#ifdef NX_P5R
                keyboard_touch(id, control);
#endif
                g_touches.push_back({id, x, y, x, y, kNoStick, control->button, now});
                g_touches.back().control = control;
                haptic_tap();
#ifdef NX_P5R
            } else if ([&] {
                for (const auto& t : g_touches)
                    if (t.stick == kLeftStick || t.stick == kPendingStick) return false;
                if (stick_zone().custom) return stick_zone().contains(x/g_w,y/g_h);
                if (on_stick(x, y, g_w, g_h)) return true;
                if (x / g_w >= 1.0f - look_from) return false;
                if (!g_touch_mouse_ui_open.load(std::memory_order_relaxed)) return true;
                // A keyboard-only layout has no resting ring. Leave the top half for lists.
                float sx, sy, sr;
                touch_stick_rest(sx, sy, sr);
                return sr <= 0 && y >= g_h * 0.5f;
            }()) {
                // Leave taps available to the game until this finger commits to movement.
                g_touches.push_back({id, x, y, x, y, kPendingStick, 0, now});
#else
            } else if (!g_touch_mouse_ui_open.load(std::memory_order_relaxed) && x / g_w < (1.0f - look_from)) {
                g_touches.push_back({id, x, y, x, y, kLeftStick, 0, now});
#endif
            } else if (wheel) {
                // Keep the original contact for click detection. A drag never feeds mouse motion.
                g_touches.push_back({id, x, y, x, y, kPendingCamera, 0, now});
            } else if (g_touch_mouse_finger < 0) {
                g_touch_mouse_finger = id;
                g_touch_mouse_down_x = x;
                g_touch_mouse_down_y = y;
                g_touch_mouse_down_ns = now;
                g_touch_mouse_dragged = false;
                g_touch_mouse_contact_active.store(true, std::memory_order_relaxed);
                g_touch_mouse_ui_hit.store(false, std::memory_order_relaxed);
                g_touch_mouse_has_baseline = false;
                set_touch_mouse_position(x, y);
            }
        } else if (kind == AMOTION_EVENT_ACTION_MOVE) {
            const size_t count = AMotionEvent_getPointerCount(e);
            for (size_t i = 0; i < count; i++) {
                const int32_t id = AMotionEvent_getPointerId(e, i);
                const float x = AMotionEvent_getX(e, i), y = AMotionEvent_getY(e, i);
                if (id == g_touch_mouse_finger) {
                    // A pointer keeps its DOWN target until UP or CANCEL, even across controls.
                    if (std::hypot(x - g_touch_mouse_down_x, y - g_touch_mouse_down_y) > 16.0f)
                        g_touch_mouse_dragged = true;
                    set_touch_mouse_position(x, y);
                    continue;
                }
                for (auto& t : g_touches) {
#ifdef NX_P5R
                    if (t.id == id && t.stick == kPendingCamera &&
                        std::hypot(x - t.x0, y - t.y0) > stick_slop()) {
                        const bool occupied = std::any_of(g_touches.begin(), g_touches.end(),
                            [](const Touch& other) { return other.stick == kRightStick; });
                        t.stick = !occupied && t.x0 >= g_w * (1.f - look_from) ? kRightStick : kNoStick;
                    }
                    if (t.id == id && t.stick == kPendingStick &&
                        std::hypot(x - t.x0, y - t.y0) > stick_slop()) {
                        t.stick = kLeftStick;
                        if (stick_zone().fixed) {
                            float sx, sy, sr;
                            touch_stick_rest(sx,sy,sr);
                            t.x0 = sx*g_w; t.y0 = sy*g_h;
                        }
                    }
#endif
                    if (t.id == id && (t.stick == kLeftStick || t.stick == kRightStick)) {
                        t.x = x;
                        t.y = y;
                        touch_stick_prompt(t);
                    }
#ifndef NX_P5R
                    else if (t.id == id && (t.control || t.button)) {
                        t.x = x;
                        t.y = y;
                        const auto* control = drawn ? touch_hit(x / g_w, y / g_h, g_w / g_h) : nullptr;
                        if (control && control != t.control) activate_touch(control->profile);
                        t.control = control;
                        t.button = control ? control->button : 0;
                    }
#endif
                }
            }
        } else if ((kind == AMOTION_EVENT_ACTION_UP || kind == AMOTION_EVENT_ACTION_POINTER_UP ||
                    kind == AMOTION_EVENT_ACTION_CANCEL)) {
            const int32_t id = kind == AMOTION_EVENT_ACTION_CANCEL ? -1 : AMotionEvent_getPointerId(e, index);
            g_touches.erase(std::remove_if(g_touches.begin(), g_touches.end(), [&](const Touch& t) {
                if (id >= 0 && t.id != id) return false;
#ifdef NX_P5R
                if (kind != AMOTION_EVENT_ACTION_CANCEL && (t.stick == kPendingStick || t.stick == kPendingCamera) &&
                    now >= t.down_ns && now - t.down_ns <= 500'000'000ull &&
                    std::hypot(AMotionEvent_getX(e, index) - t.x0, AMotionEvent_getY(e, index) - t.y0) <= stick_slop()) {
                    g_touch_mouse_has_baseline = false;
                    set_touch_mouse_position(t.x0, t.y0);
                    g_touch_mouse_has_baseline = false;
                    g_touch_mouse_clicks_pending.fetch_add(1, std::memory_order_relaxed);
                }
                if (kind == AMOTION_EVENT_ACTION_CANCEL) g_touch_keys.erase(t.id);
                else keyboard_touch(t.id, nullptr);
#endif
                if (kind != AMOTION_EVENT_ACTION_CANCEL) release_touch(t, now);
                return true;
            }), g_touches.end());
            if (kind == AMOTION_EVENT_ACTION_CANCEL || id == g_touch_mouse_finger) {
                const float x = AMotionEvent_getX(e, index), y = AMotionEvent_getY(e, index);
                if (kind != AMOTION_EVENT_ACTION_CANCEL) set_touch_mouse_position(x, y);
                const bool click = kind != AMOTION_EVENT_ACTION_CANCEL && id == g_touch_mouse_finger &&
                                   !g_touch_mouse_dragged && now >= g_touch_mouse_down_ns &&
                                   now - g_touch_mouse_down_ns <= 500'000'000ull &&
                                   std::hypot(x - g_touch_mouse_down_x, y - g_touch_mouse_down_y) <= 16.0f;
                if (click) {
                    g_touch_mouse_clicks_pending.fetch_add(1, std::memory_order_relaxed);
                    log("touch mouse click queued ns=%llu", (unsigned long long)now);
                }
                g_touch_mouse_contact_active.store(false, std::memory_order_relaxed);
                g_touch_mouse_ui_hit.store(false, std::memory_order_relaxed);
                g_touch_mouse_finger = -1;
                g_touch_mouse_has_baseline = false;
            }
        }
        return 1;  // Empty-screen touches go to the mouse; drawn virtual buttons remain gamepad buttons.
    }
    if (!touch_enabled()) return 0;  // NX_TOUCH_SHOW=0
    // NX_LOOK_SPLIT=<n> (default 65): the look area is the right n% of the screen, the left (100-n)% is the move
    // stick and the right 70% turns the camera. The move stick does not need half the screen and the look area
    // does -- the usual split on a phone game.
    if (kind == AMOTION_EVENT_ACTION_DOWN || kind == AMOTION_EVENT_ACTION_POINTER_DOWN) {
        if (kind == AMOTION_EVENT_ACTION_DOWN) {
#ifdef NX_P5R
            for (const auto& t : g_touches) keyboard_touch(t.id, nullptr);
#endif
            g_touches.clear();  // primary touch start guarantees no prior fingers remain
        }
        float x = AMotionEvent_getX(e, index), y = AMotionEvent_getY(e, index);
        int32_t id = AMotionEvent_getPointerId(e, index);
        g_touches.erase(std::remove_if(g_touches.begin(), g_touches.end(), [&](const Touch& t) { return t.id == id; }),
                        g_touches.end());
        g_gamepad = false;
        size_t drawn = 0;
        touch_buttons(drawn);
        if (drawn || stick_only_layout()) {  // a drawn layout (touch_layout.cpp): its buttons first, the rest of the left half is the stick
            const auto* control = touch_hit(x / g_w, y / g_h, g_w / g_h);
            uint64_t b = control ? control->button : 0;
            if (control) activate_touch(control->profile);
            bool left = !control && x / g_w < (1.0f - look_from)
#ifdef NX_P5R
                        && !keyboard_layout()
#endif
                        ;
#ifdef NX_P5R
            if (stick_zone().custom) left = !control && stick_zone().contains(x/g_w,y/g_h);
            else if (!control && on_stick(x,y,g_w,g_h)) left = true;
#endif
            Stick stick = control ? kNoStick : left ? kLeftStick : touch_right_stick() ? kRightStick : kNoStick;
            if (control) haptic_tap();  // a click under the thumb
            // NX_CAMERA_MODE=fixed: the right wheel only takes touches inside its drawn circle; anywhere else on the
            // right is inert, so a thumb resting there no longer turns the camera.
            if (stick == kRightStick && camera_mode() == CameraMode::kFixed) {
                // Only the fixed wheel takes right-side touches; the rest of the right half is inert in this mode.
                const float dxf = x / g_w - kFixedCamX, dyf = y / g_h - kFixedCamY;
                if (std::hypot(dxf, dyf * g_h / g_w) > kFixedCamR) stick = kNoStick;
            }
            // swipe and float take the whole right half: in swipe the look area is the entire right side, as in a
            // phone game, and in float the wheel appears wherever the thumb lands.
            if (control || stick) {
                Touch nt;
                nt.id = id; nt.x0 = x; nt.y0 = y; nt.x = x; nt.y = y;
                nt.stick = stick; nt.button = b; nt.down_ns = now; nt.control = control;
#ifdef NX_P5R
                if (stick == kLeftStick && stick_zone().fixed) {
                    float sx, sy, sr;
                    touch_stick_rest(sx,sy,sr);
                    nt.x0=sx*g_w; nt.y0=sy*g_h;
                }
                keyboard_touch(id, control);
#endif
                g_touches.push_back(nt);
                if (stick == kRightStick) g_cam_look_fingers++;
            }
        } else {
            bool left = x / g_w < (1.0f - look_from);
            uint64_t b = left ? 0 : touch_button(x, y);
            if (b) activate_touch(touch_prompt_style());
            if (b) haptic_tap();
            g_touches.push_back({id, x, y, x, y, left ? kLeftStick : kNoStick, b, now});
        }
    } else if (kind == AMOTION_EVENT_ACTION_UP || kind == AMOTION_EVENT_ACTION_POINTER_UP ||
               kind == AMOTION_EVENT_ACTION_CANCEL) {
        int32_t id = AMotionEvent_getPointerId(e, index);
        const bool all = kind == AMOTION_EVENT_ACTION_UP || kind == AMOTION_EVENT_ACTION_CANCEL;
        g_touches.erase(std::remove_if(g_touches.begin(), g_touches.end(),
                                       [&](const Touch& t) {
                                           if (!all && t.id != id) return false;
#ifdef NX_P5R
                                           if (kind == AMOTION_EVENT_ACTION_CANCEL) g_touch_keys.erase(t.id);
                                           else keyboard_touch(t.id, nullptr);
#endif
                                           if (t.stick == kRightStick) {
                                               if (g_cam_look_fingers > 0) g_cam_look_fingers--;
                                           }
                                           if (kind != AMOTION_EVENT_ACTION_CANCEL) release_touch(t, now);
                                           return true;
                                       }),
                        g_touches.end());
    } else if (kind == AMOTION_EVENT_ACTION_MOVE) {
        size_t drawn = 0;
        touch_buttons(drawn);
        size_t count = AMotionEvent_getPointerCount(e);
        // Prune any touch whose pointer id is no longer reported by Android (prevents stuck ZR/buttons).
        g_touches.erase(std::remove_if(g_touches.begin(), g_touches.end(),
                                       [&](const Touch& t) {
                                           for (size_t k = 0; k < count; k++)
                                               if (AMotionEvent_getPointerId(e, k) == t.id) return false;
#ifdef NX_P5R
                                           g_touch_keys.erase(t.id);
#endif
                                           return true;
                                       }),
                        g_touches.end());
        for (size_t k = 0; k < count; k++) {
            int32_t id = AMotionEvent_getPointerId(e, k);
            for (auto& t : g_touches)
                if (t.id == id) {
                    const float nx = AMotionEvent_getX(e, k), ny = AMotionEvent_getY(e, k);
                    // Nothing to bank: the look area is a stick, and the offset from x0/y0 is read straight from
                    // these positions every frame. Only the position is kept.
                    t.x = nx;
                    t.y = ny;
                    if (t.stick == kNoStick) {
#ifdef NX_P5R
                        if (drawn) continue;  // Keep the original button, as in touch mouse mode.
#endif
                        const auto* control = drawn ? touch_hit(t.x / g_w, t.y / g_h, g_w / g_h) : nullptr;
                        if (control && control != t.control) activate_touch(control->profile);
                        t.control = control;
                        t.button = control ? control->button :
#ifdef NX_P5R
                                   keyboard_layout() ? 0 :
#endif
                                   touch_button(t.x, t.y);
#ifdef NX_P5R
                        keyboard_touch(id, control);
#endif
                    } else touch_stick_prompt(t);
                }
        }
    }
    return 1;
}

bool headless() {  // NX_HEADLESS (platform.h)
    static const bool on = std::getenv("NX_HEADLESS") != nullptr;
    return on;
}

// Where the d-pad's up/down came from (platform.h). Written by read_pad, read by the camera's fovy setter.
static std::atomic<DpadSource> g_dpad_source{DpadSource::kNone};
DpadSource dpad_updown_source() { return g_dpad_source.load(std::memory_order_relaxed); }
void set_dpad_updown_source(DpadSource s) { g_dpad_source.store(s, std::memory_order_relaxed); }

#ifdef NX_P5R
uint64_t take_keyboard_sample(uint64_t& edges, uint64_t* extra, uint64_t* taps) {
    std::lock_guard lk(g_in);
    uint64_t result = 0;
    for (unsigned i=0;i<4;i++) {
        taps[i]=extra[i]=extra_pending[i];
        extra_pending[i]=0;
    }
    for (const auto& t : g_touches)
        if (t.control && t.control->key_slot<0 && t.control->usage>0 && t.control->usage<256)
            extra[t.control->usage/64] |= 1ull << (t.control->usage%64);
    if (g_mouse.cancel) {
        const uint64_t escape = 1ull << keyboard_slot(AKEYCODE_ESCAPE);
        edges |= escape;
        result |= escape;
        g_mouse.cancel = false;
    }
    for (auto& [id, state] : g_devices) result |= state.keyboard.sample();
    for (auto it = g_touch_keys.begin(); it != g_touch_keys.end();) {
        edges |= it->second.pending;
        result |= it->second.sample();
        if (it->second.slot < 0) it = g_touch_keys.erase(it);
        else ++it;
    }
    return result;
}
#endif

#ifdef NX_P5R
static uint64_t action_holds = 0;
// Order matches TouchActions.NAMES from index 3, followed by zoom out.
static constexpr uint64_t action_keys[] = {kUp, kDown, kLeft, kRight, kL, kR,
    kA, kB, kX, kPlus, kR, kStickL, kMinus, kUp, kZL, kZR, kPlus,
    kX, kA, kY, kB, kY, kUp, kA, kB, kL, kDown, kR, kPlus, kL, kDown};
static uint64_t zoom_key, zoom_until;
static std::atomic<unsigned> touch_page{0};
void set_touch_page(unsigned page) {
    touch_page.store(page, std::memory_order_relaxed);
}
extern "C" JNIEXPORT jint JNICALL
Java_io_github_p5rrecomp_TouchActions_currentPage(JNIEnv*, jclass) {
    return touch_page.load(std::memory_order_relaxed);
}
static uint64_t action_keys_down = 0;
static std::atomic<bool> touch_field_camera{false};
void set_touch_field_camera(bool active) {
    touch_field_camera.store(active, std::memory_order_relaxed);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_p5rrecomp_TouchActions_setAction(JNIEnv*, jclass, jint action, jboolean down) {
    std::lock_guard lk(g_in);
    if (action < 0 || action >= 3 + int(std::size(action_keys))) return;
    if (down) {
        // NX_TOUCH_HIDE suppresses rendering only, just like the native stick.
        if (!stick_only_layout() || !touch_enabled()) return;
        g_last_touch_ns = monotonic_ns();
        activate_touch(touch_prompt_style());
    }
    if (action == 2) {
        if (down) g_latched.push_back({touch_action_button(2), g_last_touch_ns + 80000000, nullptr});
        return;
    }
    if (action >= 3) {
        const uint64_t key = action_keys[action - 3];
        if (action == 16 || action == 33) {
            if (down && touch_field_camera.load(std::memory_order_relaxed)) {
                zoom_key = key;
                zoom_until = g_last_touch_ns + 80000000;
            }
            return;
        }
        if (down && (key & (kUp | kDown)) && touch_field_camera.load(std::memory_order_relaxed)) return;
        if (down) {
            action_keys_down |= key;
            g_latched.push_back({key, g_last_touch_ns + kMinHoldNs, nullptr});
        } else action_keys_down &= ~key;
        return;
    }
    const uint64_t button = 1u << action;
    if (down) action_holds |= button;
    else action_holds &= ~button;
}
#endif

void read_pad(PadState& p) {
    std::lock_guard lk(g_in);
    for (const auto& [id, state] : g_devices) {
        merge_pad(p, state.axes);
        for (const auto& [key, button] : state.keys) p.buttons |= button;
    }
#ifdef NX_P5R
    // Filter only touch arrows, including quick taps. Physical pads retain their zoom keys.
    uint64_t actions = action_keys_down;
    if (touch_field_camera.load(std::memory_order_relaxed)) actions &= ~(kUp | kDown);
    p.buttons |= actions;
    if (zoom_until && monotonic_ns() < zoom_until && touch_field_camera.load(std::memory_order_relaxed))
        p.buttons |= zoom_key;
    else zoom_until = 0;
    if (action_holds & 1) p.buttons |= touch_action_button(0);
    if (action_holds & 2) p.buttons |= touch_action_button(1);
    bool moving_touch = false;
#endif
    float radius = std::max(1.f, g_h * 0.12f);
    size_t drawn = 0;
    touch_buttons(drawn);
    const uint64_t now = monotonic_ns();
    g_latched.erase(std::remove_if(g_latched.begin(), g_latched.end(), [&](const Latch& l) { return now >= l.until_ns; }),
                    g_latched.end());
    for (const auto& l : g_latched) {
#ifdef NX_P5R
        if (!l.control && (l.button & (kUp | kDown)) && touch_field_camera.load(std::memory_order_relaxed)) continue;
#endif
        p.buttons |= l.button;
    }
    // NX_CAM_SELFTEST=<px>: a synthetic look finger, so the whole chain (touch -> stick -> game -> picture) can be
    // checked in a scripted run instead of by asking someone to swipe and describe what they felt. It is pushed into
    // g_touches exactly like a real ACTION_DOWN would leave it, then walked `px` pixels per frame, so everything below
    // -- the offset-to-tilt mapping, the axis dominance, the sensitivity -- is the same code a thumb goes through.
    if (const char* st = std::getenv("NX_CAM_SELFTEST")) {
        static bool announced = false;
        const float px = float(std::atof(st));
        // Re-seed whenever it is gone: a real ACTION_DOWN/UP (a stray tap on the game window) clears g_touches, and a
        // latched flag would leave the test with no finger at all -- which is exactly how a "the camera does not turn"
        // result was produced once by the harness itself rather than by the code under test.
        bool have = false;
        for (const auto& t : g_touches)
            if (t.id == -1) have = true;
        if (!have && g_h > 1.f) {  // the radius is a fraction of the height, so wait for the window size
            Touch nt{};
            nt.id = -1;
            nt.stick = kRightStick;
            nt.x0 = g_w * 0.80f;
            nt.y0 = g_h * 0.50f;
            nt.x = nt.x0;
            nt.y = nt.y0;
            g_touches.push_back(nt);
            if (!announced) {
                announced = true;
                log("camselftest: synthetic look finger at (%.0f,%.0f) of (%.0f,%.0f), radius=%.0f", double(nt.x0),
                    double(nt.y0), double(g_w), double(g_h), double(radius));
            }
        }
        for (auto& t : g_touches)
            if (t.id == -1) t.x += px;
    }
    for (auto& t : g_touches) {
        float dx = (t.x - t.x0) / radius, dy = (t.y - t.y0) / radius;
        if (t.stick == kLeftStick) {
#ifdef NX_P5R
            moving_touch = true;
#endif
            float gain = stick_zone().custom ? 120.f/stick_zone().travel : stick_sens();
            dx *= gain; dy *= gain;
            float sx = dx;
            float sy = -dy;
            p.lx = int32_t(std::clamp(sx, -1.f, 1.f) * kStickMax);
            p.ly = int32_t(std::clamp(sy, -1.f, 1.f) * kStickMax);
            // A drawn layout's stick pushed nearly all the way may hold a button too (Wonder: Y, dash), so running
            // needs no second thumb on the right side.
            if (drawn && std::abs((t.x - t.x0) / radius) > 0.85f) p.buttons |= touch_stick_full_button();
        } else if (t.stick == kRightStick) {
            {
                // ---- NX_CAMERA_MODE=direct: a REAL touch camera, not a stick under the thumb ------------------
                // The difference from the `float` mode below is not tuning, it is what is accumulated:
                //   float  : tilt = (finger now - finger down) / radius    -- POSITION. Holding still keeps the tilt,
                //            so the camera keeps turning, and a fast swipe lasts few frames so it turns only a little
                //            (total turn = per-frame turn x frames). That is a stick, by definition.
                //   direct : owed = owed + (pixels moved THIS frame) x deg_per_px   -- DEGREES. Holding still adds
                //            nothing, so the turn stops at once; a fast swipe adds the whole 500 px of degrees at
                //            once and the camera keeps spending them over the following frames until it has turned
                //            every one. Pixels map to degrees linearly and independently of frame count.
                // This is the shape BOTWRecompAndroid's touch_cam.c uses (runtime/hle/touch_cam.c): touch_cam_move()
                // adds the frame's degrees to `moved`; touch_cam_frame() turns them into a tilt by dividing by the
                // turn a full tilt makes in one frame; rt_cam_stick() answers the game's stick read with that.
                //
                // The rate below is measured on this device, not copied: a full right tilt turned the live camera
                // 30.0 degrees per 166.7 ms, i.e. 180 deg/s (NX_STICK_PROBE_ANGLE, 2026-12-09). A full tilt is what
                // the game multiplies by its own speed, so asking for X degrees this frame means asking for a tilt of
                // X / (180 x frame seconds).
                if (direct_mode()) {
                    // How far the finger travelled since the last frame, in pixels. dx_px/dy_px are deltas, not offsets.
                    static int32_t last_x = INT32_MIN, last_y = INT32_MIN;
                    static uint64_t last_ts = 0;
                    const uint64_t now_ns = monotonic_ns();
                    // A new finger (or the first frame of one) restarts the delta: the jump from the old resting
                    // place to the new touch must not be read as a swipe.
                    if (last_x == INT32_MIN || t.id != g_direct_finger) {
                        last_x = int32_t(t.x);
                        last_y = int32_t(t.y);
                        last_ts = now_ns;
                        g_direct_finger = t.id;
                        g_direct_owed_x = g_direct_owed_y = 0.0f;
                    }
                    const float px = float(last_x - int32_t(t.x));  // finger right = camera right
                    const float py = float(int32_t(t.y) - last_y);  // finger up   = camera up
                    last_x = int32_t(t.x);
                    last_y = int32_t(t.y);
                    const float dt_s = last_ts ? float(double(now_ns - last_ts) / 1e9) : 0.016f;
                    last_ts = now_ns;

                    // Degrees the finger asked for this frame, added to whatever is still owed.
                    const float deg_per_px_x = direct_deg_per_px_h();
                    const float deg_per_px_y = direct_deg_per_px_v();
                    g_direct_owed_x += px * deg_per_px_x;
                    g_direct_owed_y += py * deg_per_px_y;

                    // Turn this frame's share: a full tilt turns kDegPerSec x dt. Asking for more than that in one
                    // frame is fine, the rest stays owed and is spent on the next frames.
                    const float per_frame_x = kDirectDegPerSec * dt_s;
                    const float take_x = std::clamp(g_direct_owed_x, -per_frame_x, per_frame_x);
                    const float take_y = std::clamp(g_direct_owed_y, -per_frame_x, per_frame_x);
                    g_direct_owed_x -= take_x;
                    g_direct_owed_y -= take_y;

                    const float tilt_x = per_frame_x > 1e-6f ? take_x / per_frame_x : 0.0f;
                    const float tilt_y = per_frame_x > 1e-6f ? take_y / per_frame_x : 0.0f;

                    // Drop what is left when the finger is gone: no finger, no debt.
                    if (now_ns - g_direct_last_touch_ns > 120'000'000ull) g_direct_owed_x = g_direct_owed_y = 0.0f;

                    p.rx = int32_t(std::clamp(tilt_x, -1.f, 1.f) * kStickMax);
                    p.ry = int32_t(std::clamp(tilt_y, -1.f, 1.f) * kStickMax);
                    g_direct_last_touch_ns = now_ns;
                    static int n = 0;
                    if (n++ % 30 == 1)
                        log("camdirect: px=(%.1f,%.1f) owed=(%.2f,%.2f) take=(%.2f,%.2f) tilt=(%.3f,%.3f) dt=%.1fms",
                            double(px), double(py), double(g_direct_owed_x + take_x), double(g_direct_owed_y + take_y),
                            double(take_x), double(take_y), double(tilt_x), double(tilt_y), double(dt_s * 1e3));
                } else {
                    // NX_CAMERA_MODE=float: a virtual stick under the thumb. The offset from where the finger
                    // went down IS the stick's tilt, so pushing a little turns slowly, pushing further turns faster,
                    // and holding the tilt keeps turning -- which is what a stick is, and what every phone port of
                    // this game does (Brandon04Gonzalez/p5r-android: p.rx = clamp(dx * camera_sens()) * kStickMax,
                    // same radius g_h * 0.12).
                    //
                    // One addition over that reference: axis dominance. A thumb sliding horizontally still arcs a few
                    // dozen pixels vertically, and a plain stick reports that as pitch, so a left-right sweep also
                    // drifted the view up or down. When one axis clearly dominates, the other is dropped.
                    float ux = dx, uy = dy;
                    constexpr float kDominance = 1.6f;
                    if (std::fabs(ux) > std::fabs(uy) * kDominance) uy = 0.0f;
                    else if (std::fabs(uy) > std::fabs(ux) * kDominance) ux = 0.0f;
                    const float gain = wheel_sens();
                    const float sx = ux * gain;
                    const float sy = -uy * gain;
                    p.rx = int32_t(std::clamp(sx, -1.f, 1.f) * kStickMax);
                    p.ry = int32_t(std::clamp(sy, -1.f, 1.f) * kStickMax);
                }
                if (t.id == -1) {  // NX_CAM_SELFTEST's synthetic finger
                    static int n = 0;
                    if (n++ < 8)
                        log("camselftest: offset=(%.0f,%.0f) norm=(%.3f,%.3f) -> rx=%d ry=%d",
                            double(t.x - t.x0), double(t.y - t.y0), double(dx), double(dy), p.rx, p.ry);
                }
            }
        } else {
            p.buttons |= t.button;
        }
    }
    // A left stick pushed well past the game's own dead zone also reports the matching d-pad button. P5R's menus are
    // driven by the d-pad (the list cursor), and a thumb dragged on the on-screen stick had no way to move it: the
    // analog value alone does nothing there. Only past half tilt, so walking around is untouched, and NX_STICK_DPAD=0
    // turns it off. The d-pad bit is OR-ed in, never replaces a real d-pad press.
    //
    // The bits are indistinguishable from a real press once they leave here, and on P5R the d-pad's up and down also
    // zoom the field camera (ZOOM IN / ZOOM OUT): rolling the stick to walk would zoom on every step. So up and down
    // from the stick can be dropped before they are added (NX_STICK_NO_ZOOM), while the on-screen d-pad buttons keep
    // zooming. The source is recorded either way so the camera's fovy setter can tell which one it is.
    {
        // NX_STICK_DPAD=0 turns the stick's d-pad bits off entirely. Up and down are always added here when it is on:
        // the menu needs them, and dropping them would break the list cursor. The zoom they also cause in the field is
        // stopped later, on the camera's own fovy setter (NX_STICK_NO_ZOOM, nvn_ultrawide.cpp), which can tell a
        // stick's tilt from a real press.
        static const bool on = [] {
            const char* e = std::getenv("NX_STICK_DPAD");
            return !(e && e[0] == '0');
        }();
        // NX_STICK_DPAD_UD=0: the stick stops reporting up/down at all, while left/right keep working. The zoom in the
        // field is stopped anyway on the fovy setter (NX_STICK_NO_ZOOM), but that only withholds the write: the zoom
        // key handler still runs, and the field camera was seen to drift while walking. Dropping the two bits here is
        // the source-side fix, and it also stops a diagonal push from being read as a d-pad roll in the menus.
        static const bool updown_on = [] {
            const char* e = std::getenv("NX_STICK_DPAD_UD");
            return !(e && e[0] == '0');
        }();
        constexpr int32_t kDpadFromStick = kStickMax / 2;
        bool updown = false;
        if (on) {
            if (p.lx <= -kDpadFromStick) p.buttons |= kLeft;
            if (p.lx >= kDpadFromStick) p.buttons |= kRight;
#ifdef NX_P5R
            const unsigned page = touch_page.load(std::memory_order_relaxed);
#endif
            if (updown_on
#ifdef NX_P5R
                || (moving_touch && page >= 17 && page <= 24)
                || (g_touch_mouse_ui_open.load(std::memory_order_relaxed) && (touch_mouse_mode() || wheel_mode()) && moving_touch)
#endif
            ) {
                if (p.ly >= kDpadFromStick) p.buttons |= kUp, updown = true;
                if (p.ly <= -kDpadFromStick) p.buttons |= kDown, updown = true;
            }
        }
        set_dpad_updown_source(updown ? DpadSource::kStick
                                      : (p.buttons & (kUp | kDown)) ? DpadSource::kButton : DpadSource::kNone);
    }
    input_script(p);  // NX_INPUT_SCRIPT (config.txt): scripted runs on the phone, as on the Mac
    // NX_CAMERA_DEBUG=1: what the look area sees and sends, for diagnosing a camera that does nothing.
    static const bool cam_dbg = std::getenv("NX_CAMERA_DEBUG") != nullptr;
    if (cam_dbg) {
        static uint64_t n = 0;
        if (++n % 30 == 0) {
            const Touch* cam = nullptr;
            for (const auto& t : g_touches)
                if (t.stick == kRightStick) cam = &t;
            if (cam)
                log("cam dbg: mode=%d touches=%zu look=(%.0f,%.0f) offset=(%.0f,%.0f) rx=%d ry=%d sens=%.2f",
                    int(camera_mode()), g_touches.size(), double(cam->x), double(cam->y),
                    double(cam->x - cam->x0), double(cam->y - cam->y0), p.rx, p.ry, double(wheel_sens()));
            else
                log("cam dbg: mode=%d touches=%zu no look finger rx=%d ry=%d sens=%.2f", int(camera_mode()),
                    g_touches.size(), p.rx, p.ry, double(wheel_sens()));
        }
    }

    // ---- NX_STICK_PROBE: measure how far a stick tilt turns the camera, in degrees per frame ----------------
    // WHY: the feed-forward touch camera (the BOTW/WWHD shape) has to answer "how much tilt is one degree in this
    // frame", and that constant is the game's, not ours: its horizontal full deflection is 81.0 and its vertical
    // 65.0 (04 camera structure 5A.6), and how those become degrees depends on the camera's speed and the frame
    // time. Nothing in the archive records the resulting rate, so this measures it instead of guessing.
    //
    // It is READ-ONLY with respect to the game: it only overwrites the stick values this function is about to
    // hand out, for a fixed ramp, and it is off unless NX_STICK_PROBE is set. One phase per window:
    //   NX_STICK_PROBE=<ms per phase>      (default 1000)
    //   NX_STICK_PROBE_AXES=rx,ry,-rx,-ry  (default: +x only)
    // Values are the fractions of full tilt the phase holds; each phase is followed by a rest phase so the camera
    // is seen to stop.
    {
        static const char* probe = std::getenv("NX_STICK_PROBE");
        // The gate used to be `g_h > 1.f`, copied from the synthetic-finger block above. That is wrong here: this
        // probe writes the stick bytes directly and needs no finger and no screen size. Measured 2026-12-09:
        // "stickprobe: reached read_pad, NX_STICK_PROBE=1500 g_h=1 g_w=1" -- the window size was still 1 at every
        // call, so the whole block was skipped forever and the ramp never ran.
        {
            static bool said = false;
            if (!said) {
                said = true;
                log("stickprobe: reached read_pad, NX_STICK_PROBE=%s g_h=%.0f g_w=%.0f", probe ? probe : "(null)",
                    double(g_h), double(g_w));
            }
        }
        if (probe && probe[0]) {
            static const double phase_ms = [&] {
                const double v = std::atof(probe);
                return v > 50.0 ? v : 1000.0;
            }();
            // Phases: full tilt on each axis in turn, then zero, so both the rate and the stop are visible.
            // The clock does NOT start at process launch: the game spends ~60 s in titles and cutscenes where
            // main+0xa82014 is not the camera in charge, and a run that spent the whole ramp there measures
            // nothing (that is what happened on 2026-12-09: five phases done before the field was reached).
            // NX_STICK_PROBE_DELAY=<ms> waits that long before the first phase (default 60000).
            struct Step { float rx, ry; const char* name; };
            static const Step steps[] = {
                {+1.f, 0.f, "rx+1 full right"}, {-1.f, 0.f, "rx-1 full left"},
                {0.f, +1.f, "ry+1 full up"},    {0.f, -1.f, "ry-1 full down"},
                {0.f, 0.f, "centred"},
            };
            constexpr int kSteps = int(sizeof(steps) / sizeof(steps[0]));
            static const uint64_t delay_ms = [] {
                const char* e = std::getenv("NX_STICK_PROBE_DELAY");
                const double v = e ? std::atof(e) : 60000.0;
                return uint64_t(v > 0.0 ? v : 0.0);
            }();
            static uint64_t t0 = 0;
            const uint64_t now_ns = monotonic_ns();
            if (t0 == 0) {
                t0 = now_ns;
                log("stickprobe: armed at t0, delay %.1f s, %d phases x %.0f ms", double(delay_ms) / 1000.0, kSteps,
                    phase_ms);
            }
            const uint64_t elapsed_all = now_ns > t0 ? (now_ns - t0) / 1000000ull : 0ull;
            if (elapsed_all < delay_ms) {
                // A line every 30 s so the log shows the ramp is still pending, not dead.
                static uint64_t last_note_s = 0;
                const uint64_t s = elapsed_all / 1000ull;
                if (s >= 30ull && (last_note_s == 0 || s >= last_note_s + 30ull)) {
                    last_note_s = s;
                    log("stickprobe: waiting %llu/%llu s before the ramp", (unsigned long long)s,
                        (unsigned long long)(delay_ms / 1000ull));
                }
                return;
            }
            static int last_step = -1;
            static uint64_t frames_in_step = 0;
            const double elapsed_ms = double(elapsed_all - delay_ms);
            int step = int(elapsed_ms / phase_ms);
            if (step >= kSteps) {
                static bool done = false;
                if (!done) {
                    done = true;
                    log("stickprobe: done (%d phases x %.0f ms)", kSteps, phase_ms);
                }
            } else {
                if (step != last_step) {
                    last_step = step;
                    frames_in_step = 0;
                    log("stickprobe: phase %d/%d %s (rx=%.2f ry=%.2f) start", step + 1, kSteps, steps[step].name,
                        double(steps[step].rx), double(steps[step].ry));
                }
                frames_in_step++;
                p.rx = int32_t(steps[step].rx * kStickMax);
                p.ry = int32_t(steps[step].ry * kStickMax);
                // Every 10th frame of a phase, report what the game is being told. The camera side is read by
                // NX_CAM_STATE (nvn_ultrawide.cpp); the degrees-per-frame rate falls out of the two logs.
                if (frames_in_step % 10 == 1) {
                    log("stickprobe: phase=%d frame=%llu rx=%d ry=%d t=%.0f ms", step + 1,
                        (unsigned long long)frames_in_step, p.rx, p.ry, elapsed_ms);
                }
            }
        }
    }
}

// The drawn layout's buttons (brighter while pressed) and the stick under the thumb; nothing while a controller is
// in use or for games without a drawn layout.
void report_overlay_alpha(int percent);
#ifdef NX_P5R
static std::atomic<bool> copying_deck_background{false};
static std::atomic<unsigned> overlay_frames{}, blit_frames{}, missing_pipeline{}, last_shapes{};
void record_touch_frame(bool pass, bool pipeline, unsigned shapes) {
    if (!pass) blit_frames.fetch_add(1, std::memory_order_relaxed);
    else {
        if (!pipeline) missing_pipeline.fetch_add(1, std::memory_order_relaxed);
        last_shapes.store(shapes, std::memory_order_relaxed);
        overlay_frames.fetch_add(1, std::memory_order_relaxed);
    }
}

// Only the skin window consumes these quads. Input stays on the original deck.
// Under g_in, send x/y/radius/alpha/slot/pressed only when a frame changes.
static unsigned skin_mask;
static float skin_frame[(128+2)*6];
static int skin_size;
static bool skin_dirty;

extern "C" JNIEXPORT void JNICALL
Java_io_github_p5rrecomp_SkinOverlay_enable(JNIEnv*, jclass, jint mask) {
    std::lock_guard lk(g_in);
    skin_mask = mask;
    skin_size = 0;
    skin_dirty = true;
}

extern "C" JNIEXPORT jint JNICALL
Java_io_github_p5rrecomp_SkinOverlay_frame(JNIEnv* env, jclass, jfloatArray out) {
    std::unique_lock lk(g_in, std::try_to_lock);
    if (!lk || !skin_dirty || env->GetArrayLength(out) < skin_size) return -1;
    if (skin_size) env->SetFloatArrayRegion(out, 0, skin_size, skin_frame);
    skin_dirty = false;
    return skin_size;
}
#endif

size_t touch_overlay(OverlayShape* out, size_t max) {
    std::lock_guard lk(g_in);
#ifdef NX_P5R
    const int previous = skin_size;
    skin_size = 0;
    struct Publish {
        int old;
        ~Publish() { if (old != skin_size) skin_dirty = true; }
    } publish{previous};
    if (copying_deck_background.load(std::memory_order_relaxed)) return 0;
    const unsigned mask = skin_mask && !stick_only_layout() && !keyboard_layout() ? skin_mask : 0;
    auto skin = [&](int slot, float x, float y, float r, float alpha, bool down) {
        if (!(mask & (1u << slot)) || skin_size + 6 > int(std::size(skin_frame))) return false;
        const float quad[] = {x, y, r, alpha * .85f, float(slot), float(down)};
        float* dst = skin_frame + skin_size;
        if (std::memcmp(dst, quad, sizeof quad)) {
            std::memcpy(dst, quad, sizeof quad);
            skin_dirty = true;
        }
        skin_size += 6;
        return true;
    };
#endif
    size_t n = 0, k = 0;
    const TouchButton* b = touch_buttons(n);
    if (!n && !stick_only_layout()) { report_overlay_alpha(0); return 0; }
    // Keep the virtual device available during physical input. A player may
    // be holding a touch button while operating a separate controller.
    if ((g_gamepad && std::strcmp(game::kInfo.id, "p5r")) || !touch_enabled() || touch_hidden()) {
        report_overlay_alpha(0);
        return 0;
    }
    // Start the 8 s grace period on the first visible frame, not at device boot.
    const uint64_t now = monotonic_ns();
    if (!g_last_touch_ns) g_last_touch_ns = now;
    const char* dim = std::getenv("NX_TOUCH_IDLE_DIM");
    const bool idle = (!dim || dim[0] != '0') &&
#ifdef NX_P5R
            !action_holds && !action_keys_down &&
#endif
            g_touches.empty() && now - g_last_touch_ns > kTouchIdleNs;
    const float opacity = touch_opacity_scale();
    // Keep idle controls at 35% absolute, never brighter than the selected opacity.
    const float shade = idle ? std::min(opacity, 35.f / 85.f) : opacity;
    report_overlay_alpha(std::min(100, int(shade * 85 + 0.5f)));
    const Touch* stick = nullptr;
    const Touch* camera = nullptr;
    bool held[128]{};
    for (const auto& t : g_touches) {
        if (t.stick == kLeftStick) stick = &t;
        if (t.stick == kRightStick) camera = &t;
        if (t.control) held[t.control-b]=true;
    }
    for (const auto& l : g_latched) if (l.control) held[l.control-b]=true;
    for (size_t i = 0; i < n && k < max; i++) {
#ifdef NX_P5R
        if (mask && b[i].profile != Keycaps && (b[i].label & 63) < 16 &&
            skin(b[i].label & 63, b[i].x, b[i].y, b[i].r, shade*b[i].opacity, held[i])) continue;
#endif
        out[k++] = {b[i].x, b[i].y, b[i].r, std::min(1.0f, (held[i] ? 0.5f : 0.2f) * shade * b[i].opacity), b[i].label};
    }
    // A stick under the thumb: its ring where the finger went down and the knob where it is now.
    auto draw_stick = [&](const Touch& t, float alphaScale = 1.0f, float restRadius = 0.12f) {
        if (k + 2 > max) return;
        float r = restRadius, dx = (t.x - t.x0) / g_h, dy = (t.y - t.y0) / g_h;
        if (t.stick == kLeftStick && stick_zone().custom) {
            dx *= r*1000.f/stick_zone().travel;
            dy *= r*1000.f/stick_zone().travel;
        }
        float len = std::hypot(dx, dy), s = len > r ? r / len : 1.f;
        if (stick_only_layout() && t.stick == kLeftStick) {
            // Keep this pair adjacent. The base reads the knob position for its direction arc.
            const float alpha = std::min(1.f, shade * alphaScale);
            out[k++] = {t.x0 / g_w, t.y0 / g_h, 1.6f*r, alpha, 30};
            out[k++] = {(t.x0 + dx*s*g_h) / g_w, t.y0 / g_h + dy*s, .5f*r, alpha, 62};
            return;
        }
#ifdef NX_P5R
        if ((mask & (3u << 16)) && t.stick == kLeftStick) {
            float x=t.x0/g_w, y=t.y0/g_h, alpha=shade*alphaScale;
            if (!skin(16,x,y,r,alpha,stick!=nullptr))
                out[k++] = {x,y,r,std::min(1.f,.14f*alpha)};
            x += dx*s*g_h/g_w;
            y += dy*s;
            if (!skin(17,x,y,r*.055f/.12f,alpha,stick!=nullptr))
                out[k++] = {x,y,r*.055f/.12f,std::min(1.f,.45f*alpha)};
            return;
        }
#endif
        out[k++] = {t.x0 / g_w, t.y0 / g_h, r, std::min(1.0f, 0.14f * shade * alphaScale)};
        out[k++] = {(t.x0 / g_h + dx * s) * g_h / g_w, t.y0 / g_h + dy * s, 0.055f * r / 0.12f, std::min(1.0f, 0.45f * shade * alphaScale)};
    };
    const int show = stick_zone().show;
    static Touch lastStick{};
    static uint64_t lastActive = 0;
    float sx, sy, sr;
    touch_stick_rest(sx, sy, sr);
#ifdef NX_P5R
    const unsigned page = touch_page.load(std::memory_order_relaxed);
    if (stick_only_layout() && (page == 1 || (page & 0x20000))) return k;
#endif
    if (stick && show != 2) {
        if (show == 1) {
            lastStick = *stick;
            lastActive = monotonic_ns();
        }
        draw_stick(*stick, touch_stick_opacity(), sr > 0 ? sr : kStickRing);
    } else if (show == 1 && lastActive) {
        const float u = (monotonic_ns() - lastActive) / 150000000.f;
        if (u < 1.f)
            draw_stick(lastStick, touch_stick_opacity() * (1.f-u*u*(3.f-2.f*u)), sr > 0 ? sr : kStickRing);
        else lastActive = 0;
    } else if (show == 0 && (stick_only_layout()
#ifdef NX_P5R
               || (mask & (3u << 16))
#endif
               )) {
        Touch rest{};
        rest.stick = kLeftStick;
        rest.x = rest.x0 = sx * g_w;
        rest.y = rest.y0 = sy * g_h;
        draw_stick(rest, touch_stick_opacity(), sr);
    } else if (show == 0 && k < max) {
        out[k++] = {sx, sy, sr, std::min(1.0f, 0.08f * shade * touch_stick_opacity())};
    }
    if (stick_only_layout()) return k;
    // NX_CAMERA_MODE decides what the right side shows:
    //   float - the wheel and knob appear under the thumb while it drags.
    //   fixed - a wheel drawn at its resting place, and the knob inside it while dragging.
    if (touch_mouse_mode()) {
        const char* hide_mouse = std::getenv("NX_TOUCH_HIDE_MOUSE");
        const bool mouse_cursor_hidden = hide_mouse && (hide_mouse[0] == '1' || std::strcmp(hide_mouse, "true") == 0);
        if (k < max && touch_mouse_ui_cursor_active() && !mouse_cursor_hidden) {
            const auto mouse = touch_mouse_state();
            constexpr float r = 0.030f, icon_aspect = 32.0f / 50.0f;
            const float aspect = std::max(1.0f, g_w) / std::max(1.0f, g_h);
            out[k++] = {float(mouse.x) / 65535.0f + r * icon_aspect / aspect,
                        float(mouse.y) / 65535.0f + r, r, 0.0f, 31};
        }
        return k;
    }
#ifdef NX_P5R
    if (wheel_mode()) {
        if (camera_mode() == CameraMode::kFloat) {
            if (camera) draw_stick(*camera);
        } else {
            // The knob follows the same relative displacement as RX/RY, even outside the ring.
            const char* deck = std::getenv("NX_DECK_ID");
            if (!deck || !*deck) deck = std::getenv("NX_P5R_PAD_STYLE");
            const std::string key = std::string("NX_CAMERA_WHEEL_") + (deck ? deck : "xbox");
            const char* value = std::getenv(key.c_str());
            int x = 730, y = 500, r = 120, alpha = 100;
            if (value) std::sscanf(value, "%d,%d,%d,%d", &x, &y, &r, &alpha);
            float scale = std::clamp(alpha, 0, 100) / 100.f;
            float radius = std::clamp(r, 15, 240) / 1000.f;
            Touch knob{};
            knob.x0 = std::clamp(x, 500, 1000) * g_w / 1000.f;
            knob.y0 = std::clamp(y, 0, 1000) * g_h / 1000.f;
            knob.x = knob.x0 + (camera ? (camera->x - camera->x0) * radius / .12f : 0);
            knob.y = knob.y0 + (camera ? (camera->y - camera->y0) * radius / .12f : 0);
            draw_stick(knob, scale, radius);
        }
        return k;
    }
    if (keyboard_layout()) return k;
#endif
    switch (camera_mode()) {
        case CameraMode::kDirect:
            // Nothing is drawn: there is no stick under the thumb in direct mode, because the finger's travel is
            // turned into degrees rather than into a tilt. Drawing a wheel here would show the player a control
            // that does not exist.
            break;
        case CameraMode::kFloat:
            if (camera) draw_stick(*camera);
            break;
        case CameraMode::kFixed:
            if (k < max)
                out[k++] = {kFixedCamX, kFixedCamY, kFixedCamR, std::min(1.0f, 0.10f * shade)};
            if (camera && k + 1 < max) {
                // Only the knob moves; the ring stays put at the wheel's resting place.
                float dxf = (camera->x - kFixedCamX * g_w) / g_h;
                float dyf = (camera->y - kFixedCamY * g_h) / g_h;
                float len = std::hypot(dxf, dyf);
                float s = len > kFixedCamR ? kFixedCamR / len : 1.f;
                out[k++] = {kFixedCamX + dxf * s * g_h / g_w, kFixedCamY + dyf * s,
                            0.055f, std::min(1.0f, 0.45f * shade)};
            }
            break;
    }
    return k;
}

TouchMouseState touch_mouse_state() {
    const uint32_t position = g_touch_mouse_position.load(std::memory_order_relaxed);
    const uint32_t size = g_touch_mouse_window_size.load(std::memory_order_relaxed);
    const bool left_down = g_touch_mouse_clicks_pending.load(std::memory_order_relaxed) != 0;
    return {uint16_t(position >> 16), uint16_t(position & 0xffff),
            uint16_t(size >> 16), uint16_t(size & 0xffff),
            left_down};
}

void mark_touch_mouse_ui_hit() {
    g_touch_mouse_ui_hit.store(true, std::memory_order_relaxed);
    static std::atomic<uint32_t> lines{0};
    const uint32_t n = lines.fetch_add(1, std::memory_order_relaxed);
    if (n < 8) log("touch mouse cursor: UI hit n=%u", n);
}

bool touch_mouse_ui_cursor_active() {
    const bool active = g_touch_mouse_contact_active.load(std::memory_order_relaxed) &&
                        g_touch_mouse_cursor_allowed.load(std::memory_order_relaxed);
    if (active) {
        static std::atomic<uint32_t> lines{0};
        const uint32_t n = lines.fetch_add(1, std::memory_order_relaxed);
        if (n < 8) log("touch mouse cursor: overlay active n=%u", n);
    }
    return active;
}

void set_touch_mouse_ui_open(bool open) {
    g_touch_mouse_ui_open.store(open, std::memory_order_relaxed);
}

void set_touch_mouse_cursor_allowed(bool allowed) {
    g_touch_mouse_cursor_allowed.store(allowed, std::memory_order_relaxed);
    if (!g_mouse_active.load()) return;
    std::lock_guard lk(g_in);
    const bool capture = !allowed && g_mouse_active.load();
    if (capture != g_capture) {
        g_capture = capture;
        g_mouse.dx = g_mouse.dy = 0;
        request_mouse_capture(capture);
    }
}

bool take_touch_mouse_click() {
    uint32_t pending = g_touch_mouse_clicks_pending.load(std::memory_order_relaxed);
    while (pending && !g_touch_mouse_clicks_pending.compare_exchange_weak(
               pending, pending - 1, std::memory_order_relaxed)) {}
    return pending != 0;
}

static void reset_mouse_locked() {
    stop_mouse();
#ifdef NX_P5R
    // Android may take focus without delivering the final pointer up.
    g_touches.clear();
    g_latched.clear();
    g_touch_keys.clear();
    g_touch_mouse_finger = -1;
    g_touch_mouse_has_baseline = false;
    g_touch_mouse_contact_active.store(false);
    g_touch_mouse_clicks_pending.store(0);
    g_touch_mouse_delta_x.store(0);
    g_touch_mouse_delta_y.store(0);
#endif
}

void reset_mouse() {
    std::lock_guard lk(g_in);
    reset_mouse_locked();
}

#ifdef NX_P5R
extern "C" JNIEXPORT jstring JNICALL
Java_io_github_p5rrecomp_GameActivity_touchReport(JNIEnv* env, jclass) {
    char line[480];
    std::unique_lock lock(g_in, std::try_to_lock);
    if (!lock) return env->NewStringUTF("input busy");
    if (!overlay_frames.load() && !blit_frames.load()) return env->NewStringUTF("no present yet");
    size_t n = 0, visible = 0;
    const TouchButton* b = touch_buttons(n);
    for (size_t i=0; i<n; ++i) if (b[i].opacity > 0 && b[i].r > 0) ++visible;
    std::snprintf(line, sizeof line,
        "native enabled=%d hidden=%d opacity=%d keys=%zu visibleKeys=%zu stickOnly=%d copy=%d skin=%d page=%x "
        "passFrames=%u blitFrames=%u noPipelineFrames=%u lastShapes=%u",
        touch_enabled(), touch_hidden(), int(touch_opacity_scale()*85+.5f), n, visible,
        stick_only_layout(), copying_deck_background.load(), skin_mask!=0, touch_page.load(),
        overlay_frames.load(), blit_frames.load(), missing_pipeline.load(), last_shapes.load());
    return env->NewStringUTF(line);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_p5rrecomp_PauseActivity_refreshTouchLayout(JNIEnv*, jclass) {
    std::lock_guard lk(g_in);
    reset_mouse_locked();
    action_holds = action_keys_down = 0;
    refresh_touch_layout();
}
#endif

bool physical_mouse_active() { return g_mouse_active.load(); }

MouseButtons take_mouse_buttons() {
    std::lock_guard lk(g_in);
    return {uint8_t(g_mouse.sample()), int16_t(MouseInput::take(g_mouse.scroll))};
}

TouchMouseDelta take_touch_mouse_delta() {
    if (g_mouse_active.load()) {
        std::lock_guard lk(g_in);
        return {MouseInput::take(g_mouse.dx), MouseInput::take(g_mouse.dy), 0, 0, true};
    }
    const uint32_t size = g_touch_mouse_window_size.load(std::memory_order_relaxed);
    return {g_touch_mouse_delta_x.exchange(0, std::memory_order_relaxed),
            g_touch_mouse_delta_y.exchange(0, std::memory_order_relaxed),
            uint16_t(size >> 16), uint16_t(size & 0xffff)};
}

void controller_removed(int32_t id) {
    std::lock_guard lk(g_in);
    if (g_mouse.device == id) stop_mouse();
    g_devices.erase(id);
#ifdef NX_P5R
    if (g_prompt_device == id) g_prompt_device = -1;
    return;  // Disconnect is not a new input.
#else
    if (id != g_prompt_device) return;
    int32_t active = -1;
    uint64_t last = 0;
    for (const auto& [other, state] : g_devices) {
        const auto& a = state.axes;
        if (state.keys.empty() && !a.buttons && !a.lx && !a.ly && !a.rx && !a.ry) continue;
        if (state.last_input > last) { last = state.last_input; active = other; }
    }
    if (active >= 0) activate_device(active, g_devices.at(active).profile);
    else activate_touch(touch_prompt_style());
#endif
}

}  // namespace nx::plat

extern "C" JNIEXPORT void JNICALL
Java_io_github_p5rrecomp_GameActivity_nativeControllerRemoved(JNIEnv*, jclass, jint id) {
    nx::plat::controller_removed(id);
}

#ifdef NX_P5R
extern "C" JNIEXPORT void JNICALL
Java_io_github_p5rrecomp_GameActivity_hideDeckForCopy(JNIEnv*, jclass, jboolean hide) {
    if (!hide) {
        std::lock_guard lk(nx::plat::g_in);
        nx::plat::g_last_touch_ns = 0;
    }
    nx::plat::copying_deck_background.store(hide, std::memory_order_relaxed);
}

extern "C" JNIEXPORT jintArray JNICALL
Java_io_github_p5rrecomp_GameActivity_mouseCursorPixels(JNIEnv* env, jclass) {
    jint pixels[32 * 50];
    for (size_t i = 0; i < 32 * 50; ++i) {
        const uint32_t p = nx::nvn::kMouseCursorRgba[i];
        pixels[i] = jint((p & 0xff00ff00u) | ((p & 255u) << 16) | ((p >> 16) & 255u));
    }
    auto result = env->NewIntArray(32 * 50);
    if (result) env->SetIntArrayRegion(result, 0, 32 * 50, pixels);
    return result;
}
#endif
