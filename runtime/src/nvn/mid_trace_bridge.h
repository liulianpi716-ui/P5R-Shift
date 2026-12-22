// mid_trace_bridge.h — batch 39: the one-shot input marker, usable from input_script.cpp without Vulkan headers.
#pragma once
#include <atomic>

namespace nx::nvn::midtrace {

// Set once by the input thread when the ordinary "0:A:0.12;" press is consumed and NX_WALL_MID_TRACE=1.
// The render thread takes it at the next submit and records the RF (see nvn_mid_trace.h).
inline std::atomic<int>& marker_flag() {
    static std::atomic<int> f{0};
    return f;
}
inline void input_marker_notify() {
    // only when tracing is on; read the env fresh here (input thread runs before/independent of the render init)
    const char* e = std::getenv("NX_WALL_MID_TRACE");
    if (e && std::strcmp(e, "1") == 0) marker_flag().store(1, std::memory_order_release);
}
// Returns true exactly once after a notify.
inline bool input_marker_take() {
    if (marker_flag().load(std::memory_order_acquire) == 0) return false;
    return marker_flag().exchange(0, std::memory_order_acq_rel) == 1;
}

}  // namespace nx::nvn::midtrace
