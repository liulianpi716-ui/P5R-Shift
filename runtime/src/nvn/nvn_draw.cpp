// Draws (docs/NVN.md, N6): replays the bind, state and draw commands of nvn_state.cpp into Vulkan. Everything a draw
// reads from guest memory (vertices, indices, uniform and storage buffers, textures) is copied at replay time into
// the submit's upload buffer: the replay runs right when the game submits and is waited for, so the memory holds
// what the GPU would have read. Render targets become a dynamic-rendering pass, begun at the first draw and ended
// before any transfer.
#include <algorithm>
#include <atomic>
#include <array>
#include <cstddef>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <cstring>
#include <set>

#include "nvn_draw_state.h"
#include "nvn_ultrawide.h"
#include "platform.h"
#include "nvn_cdiag.h"
#include "nvn_mid_trace.h"
#include "mid_trace_bridge.h"

namespace nx::nvn {

using namespace nx::vk;

// The replay state shared with nvn_draw_trace.cpp (nvn_draw_state.h).
namespace replay {

State g_state;
Stats g_stats;
bool g_hud_target = false;
bool g_shadow_target = false;
bool g_low_3d_target = false;
bool g_is_3d_scene_draw = false;

const uint8_t* guest_bytes(uint64_t gpu) {
    if (!gpu) return nullptr;
    struct DirectPoolSpan {
        uint64_t start = 0, size = 0;
        uint64_t host_base = 0;
        const MemoryPool* pool = nullptr;
    };
    static thread_local DirectPoolSpan s_mru{};
    if (s_mru.size && gpu - s_mru.start < s_mru.size && s_mru.pool && s_mru.pool->gpu == s_mru.start) {
        return reinterpret_cast<const uint8_t*>(s_mru.host_base + (gpu - s_mru.start));
    }
    uint64_t off = 0;
    MemoryPool* p = pool_at_gpu(gpu, &off);
    uint64_t host = p ? pool_host(*p, off) : 0;
    if (p && p->memory && host) {
        s_mru = {p->gpu, p->size, p->memory, p};
    }
    return host ? reinterpret_cast<const uint8_t*>(host) : nullptr;
}

}  // namespace replay

using namespace replay;

namespace {

#ifdef NX_P5R
// The footstep refraction shader samples neighbours of the fragment it is writing.
// On Mali those neighbours can live in another unfinished tile. One full-resolution
// copy is reused across draws; boot resolution and Vulkan device are fixed per run.
static VkImageView ripple_source(VkCommandBuffer cb, GpuImage& src) {
    static GpuImage copy;
    static bool failed = false;
    if (failed || src.levels != 1 || src.layers != 1 || src.depth != 1 ||
        src.format != VK_FORMAT_A2B10G10R10_UNORM_PACK32) return VK_NULL_HANDLE;
    if (!copy.image) {
        VkDevice dev = vk_device();
        auto fail = [&]() {
            if (copy.image) p_vkDestroyImage(dev, copy.image, nullptr);
            if (copy.memory) p_vkFreeMemory(dev, copy.memory, nullptr);
            copy = {};
            failed = true;
            log("p5r: ripple copy unavailable");
            return VkImageView(VK_NULL_HANDLE);
        };
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType = VK_IMAGE_TYPE_2D;
        ci.format = src.format;
        ci.extent = {src.width, src.height, 1};
        ci.mipLevels = ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        if (p_vkCreateImage(dev, &ci, nullptr, &copy.image) != VK_SUCCESS) return fail();
        VkMemoryRequirements req{};
        p_vkGetImageMemoryRequirements(dev, copy.image, &req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = req.size;
        ai.memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (allocate_gpu_memory(ai, copy.memory) != VK_SUCCESS ||
            p_vkBindImageMemory(dev, copy.image, copy.memory, 0) != VK_SUCCESS) return fail();
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = copy.image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = copy.format = src.format;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (p_vkCreateImageView(dev, &vi, nullptr, &copy.view) != VK_SUCCESS) return fail();
        copy.width = src.width;
        copy.height = src.height;
        log("p5r: ripple copy %ux%u", copy.width, copy.height);
    }
    if (copy.width != src.width || copy.height != src.height) return VK_NULL_HANDLE;
    transition(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    transition(cb, copy, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageCopy region{};
    region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {src.width, src.height, 1};
    p_vkCmdCopyImage(cb, src.image, src.layout, copy.image, copy.layout, 1, &region);
    transition(cb, src, VK_IMAGE_LAYOUT_GENERAL);
    transition(cb, copy, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return copy.view;
}
#endif

bool g_rendering = false;
bool g_wall_light_sync_active = false;
bool g_render_pass = false;
VkCommandBuffer g_pass_cb = VK_NULL_HANDLE;  // the command buffer the open pass is recorded in
bool g_vertex_pending = false;  // a narrow pass-end barrier since the last one that covers vertex stages (G4)
uint64_t g_pass_serial = 0, g_vertex_visible_at = 0;  // pass ends so far; the serial a full barrier covered
uint64_t g_vertex_barriers = 0;

// Narrow pass barrier: allows Mali Valhall GPUs to overlap next pass vertex binning with previous pass fragment shading.
bool narrow_pass_barrier() {
#if defined(__ANDROID__)
    static const bool on = [] {
        const char* e = std::getenv("NX_PASS_BARRIER_NARROW");
        return !(e && e[0] == '0');
    }();
#else
    static const bool on = std::getenv("NX_PASS_BARRIER_NARROW") != nullptr;
#endif
    return on;
}

// A vertex shader sampling a rendered image after a narrow pass-end barrier: the pass ends (it cannot take a barrier
// inside) and the writes so far are made visible to the vertex stages.
void vertex_read_barrier(VkCommandBuffer cb, const ShaderInfo* vs);  // the open pass is a render pass object (nvn_renderpass.cpp), not dynamic rendering
Targets g_pass;           // what the open pass renders to
GpuImage* g_pass_images[9];  // their images (8: depth), resolved once per pass for gather_textures
uint32_t g_pass_written = 0;  // targets the open pass's draws wrote: bit c colour c, bit 8 depth
uint64_t g_pass_draws = 0;    // draws in the open pass (NX_EXP_RP split)
struct WallSlot;
WallSlot* g_wall = nullptr;
void wall_pass_begin(VkCommandBuffer cb, const Targets& t, const VkRenderingAttachmentInfo* colors,
                     const VkFormat* formats, const VkRenderingAttachmentInfo& depth, unsigned defined);
static thread_local bool s_pass_linear_noted = false;
uint64_t g_pass_ends[8];  // passes ended, by draw_end_rendering reason
uint64_t g_dont_care_loads = 0;    // color attachments upgraded from LOAD to DONT_CARE on fullscreen opaque passes
uint64_t g_bloom_blur_skipped = 0; // P5R L0 bloom blur passes skipped under NX_DISABLE_BLOOM=1
uint64_t g_submit_ns = 0;  // when the submit being replayed started
VkExtent2D g_pass_extent{};

// What this submit's command buffer already has bound and set. Vulkan keeps the pipeline, vertex and index buffers
// and dynamic state of a command buffer across its dynamic-rendering passes, and most draws repeated what the draw
// before them set (the vertex streams and the viewport of a whole pass): only what differs is recorded. Forgotten
// at each submit, on another command buffer, and when something else binds a pipeline there (the masked clear's
// fullscreen draw, nvn_mask_clear.cpp). NX_DRAW_SLOW: forgotten before every draw.
struct Bound {
    VkCommandBuffer cb = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    uint32_t vertex_set = 0;  // bit s: binding s holds vertex[s]
    Upload vertex[16];
    uint32_t vertex_stride[16] = {};
    bool has_index = false, has_dynamic = false;
    Upload index;
    VkIndexType index_type = VK_INDEX_TYPE_UINT16;
    VkViewport viewport{};
    VkRect2D scissor{};
    float blend[4] = {};
    uint32_t stencil[6] = {};  // stencil reference and masks per face
    uint32_t bias[4] = {};     // depth bias factor/units/clamp + equal_slack flag

    VkCullModeFlags cull_mode = VK_CULL_MODE_FLAG_BITS_MAX_ENUM;
    VkFrontFace front_face = VK_FRONT_FACE_MAX_ENUM;
    VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_MAX_ENUM;
    VkBool32 depth_test = VK_FALSE, depth_write = VK_FALSE, stencil_test = VK_FALSE;
    VkCompareOp depth_compare = VK_COMPARE_OP_MAX_ENUM;
    VkStencilOpState stencil_ops[2]{};
    VkBool32 depth_bias_enable = VK_FALSE;
    VkBool32 primitive_restart = VK_FALSE;
    VkBool32 rasterizer_discard = VK_TRUE;
    VkPolygonMode polygon_mode = VK_POLYGON_MODE_MAX_ENUM;
    VkBool32 depth_clamp_enable = VK_FALSE;
    VkBool32 alpha_to_coverage_enable = VK_FALSE;
    uint32_t blend_enable_count = 0, blend_eq_count = 0, write_mask_count = 0;
    VkBool32 blend_enable[8]{};
    VkColorBlendEquationEXT blend_eq[8]{};
    VkColorComponentFlags write_mask[8]{};
    uint32_t dynamic_version = 0;
    uint32_t last_mode = UINT32_MAX;
    bool last_indexed = false;
    bool last_tex_empty = false;
    bool last_ui_draw = false;
    bool last_uw_wide = false;
    bool last_hud_target = false;
    bool last_shadow_target = false;
    bool last_low_3d_target = false;
    VkFormat last_depth_format = VK_FORMAT_MAX_ENUM;
    uint32_t last_color_count = UINT32_MAX;
    uint32_t last_ufloat_colors = UINT32_MAX;
    VkExtent2D last_pass_extent{};
} g_bound;
uint64_t g_state_set = 0, g_state_kept = 0;  // state commands recorded and left out, for the log
VkPipeline g_last_compute_pipeline = VK_NULL_HANDLE;
bool g_compute_barrier_pending = false;

template <typename T>
bool same_bytes(const T& a, const T& b) { return std::memcmp(&a, &b, sizeof(T)) == 0; }

void bind_vertex(VkCommandBuffer cb, uint32_t binding, const Upload& u) {
    Upload& now = g_bound.vertex[binding];
    if ((g_bound.vertex_set >> binding & 1) && now.buffer == u.buffer && now.offset == u.offset) {
        g_state_kept++;
        return;
    }
    VkDeviceSize off = u.offset;
    p_vkCmdBindVertexBuffers(cb, binding, 1, &u.buffer, &off);
    now = u, g_bound.vertex_set |= 1u << binding, g_state_set++;
}

// Binds active vertex streams (plus binding 15 zero_stream) in contiguous batches.
void bind_vertex_streams(VkCommandBuffer cb, uint32_t used_mask, const Upload* streams) {
    const DynamicStateCaps& dc = vk_dynamic_caps();
    const bool dyn_stride = dc.vertex_stride;
    if (__builtin_expect(used_mask == 1u && !dyn_stride && (g_bound.vertex_set & (1u << 15)), 1)) {
        const Upload& u = streams[0];
        const Upload& now = g_bound.vertex[0];
        if ((g_bound.vertex_set & 1u) && now.buffer == u.buffer && now.offset == u.offset) {
            g_state_kept += 2;
            return;
        }
        p_vkCmdBindVertexBuffers(cb, 0, 1, &u.buffer, &u.offset);
        g_bound.vertex[0] = u;
        g_bound.vertex_set |= 1u;
        g_state_set++;
        g_state_kept++;
        return;
    }
    uint32_t active_mask = (used_mask & 0xFFFFu) | (1u << 15);
    uint32_t need_mask = 0;
    const Upload zero = zero_stream();
    auto stream_stride = [&](uint32_t s) -> uint32_t {
        return (s < 15 && s < g_state.streams.size()) ? g_state.streams[s].stride : 0u;
    };
    for (uint32_t m = active_mask; m; m &= m - 1) {
        const uint32_t s = uint32_t(__builtin_ctz(m));
        const Upload& u = (s == 15) ? zero : streams[s];
        const Upload& now = g_bound.vertex[s];
        const uint32_t stride = stream_stride(s);
        if ((g_bound.vertex_set >> s & 1) && now.buffer == u.buffer && now.offset == u.offset &&
            (!dyn_stride || g_bound.vertex_stride[s] == stride)) {
            g_state_kept++;
        } else {
            need_mask |= 1u << s;
        }
    }
    if (!need_mask) return;

    while (need_mask) {
        const uint32_t s = uint32_t(__builtin_ctz(need_mask));
        uint32_t n = 1;
        while (s + n < 16 && (need_mask >> (s + n) & 1)) n++;
        VkBuffer bufs[16];
        VkDeviceSize offs[16];
        VkDeviceSize strides[16];
        for (uint32_t i = 0; i < n; i++) {
            const Upload& u = (s + i == 15) ? zero : streams[s + i];
            const uint32_t stride = stream_stride(s + i);
            bufs[i] = u.buffer;
            offs[i] = u.offset;
            strides[i] = stride;
            g_bound.vertex[s + i] = u;
            g_bound.vertex_stride[s + i] = stride;
            g_bound.vertex_set |= 1u << (s + i);
            g_state_set++;
        }
        if (dyn_stride)
            dc.bind_vertex_buffers2(cb, s, n, bufs, offs, nullptr, strides);
        else
            p_vkCmdBindVertexBuffers(cb, s, n, bufs, offs);
        need_mask &= ~(((1u << n) - 1u) << s);
    }
}

// No colour image behind any of the targets' colour slots: P5R binds its shadow maps with two empty colour slots.
bool depth_only(const Targets& t) {
    for (uint32_t k = 0; k < t.color_count; k++)
        if (t.colors[k]) return false;
    return t.depth != 0;
}

// NX_PASS_CENSUS=1: per kind of pass (extent, formats and load operations: L load, C clear, - don't care) how often
// it begins and the bytes its loads and stores move (whole attachments, uncompressed), logged every 300 frames with
// the totals per frame. On a tiler each load and store is a trip to memory (Adreno: the GMEM), whatever the draws.
void pass_census(const Targets& t, const VkRenderingAttachmentInfo* colors, const VkFormat* formats,
                 const GpuImage* dimg, const VkRenderingAttachmentInfo& depth, const VkRenderingAttachmentInfo& stencil,
                 VkExtent2D extent) {
    static const bool on = std::getenv("NX_PASS_CENSUS") != nullptr;
    if (!on) return;
    struct Entry {
        uint64_t passes = 0, load = 0, store = 0;
    };
    static std::map<std::string, Entry> kinds;
    static uint64_t next_log = 0, from = 0;
    const uint64_t frame = g_frame.load();
    if (!next_log) next_log = frame + 300, from = frame;
    if (frame >= next_log && !kinds.empty()) {
        const double n = double(std::max<uint64_t>(1, frame - from));
        std::vector<std::pair<uint64_t, const std::string*>> v;
        Entry all;
        for (auto& [k, e] : kinds) {
            v.push_back({e.load + e.store, &k});
            all.passes += e.passes, all.load += e.load, all.store += e.store;
        }
        std::sort(v.rbegin(), v.rend());
        log("pass census over %.0f frames: %.1f passes, loads %.2f MB, stores %.2f MB per frame", n,
            double(all.passes) / n, double(all.load) / n / 1e6, double(all.store) / n / 1e6);
        for (size_t k = 0; k < v.size() && k < 24; k++) {
            const Entry& e = kinds[*v[k].second];
            log("pass census: %5.1f/frame loads %6.2f MB stores %6.2f MB  %s", double(e.passes) / n,
                double(e.load) / n / 1e6, double(e.store) / n / 1e6, v[k].second->c_str());
        }
        kinds.clear(), from = frame, next_log = frame + 300;
    }
    auto op = [](VkAttachmentLoadOp o) { return o == VK_ATTACHMENT_LOAD_OP_LOAD ? 'L' : o == VK_ATTACHMENT_LOAD_OP_CLEAR ? 'C' : '-'; };
    const uint64_t area = uint64_t(extent.width) * extent.height;
    char key[160];
    int at = std::snprintf(key, sizeof key, "%ux%u", extent.width, extent.height);
    uint64_t load = 0, store = 0;
    for (uint32_t k = 0; k < t.color_count && k < 8; k++) {
        if (!colors[k].imageView) continue;
        const uint64_t bytes = area * std::max(1u, vk_block_bytes(formats[k]));
        if (colors[k].loadOp == VK_ATTACHMENT_LOAD_OP_LOAD) load += bytes;
        store += bytes;
        if (at > 0 && at < int(sizeof key) - 16) at += std::snprintf(key + at, sizeof key - at, " c%d%c", int(formats[k]), op(colors[k].loadOp));
    }
    if (dimg) {
        uint32_t b = vk_block_bytes(dimg->format);
        const uint64_t bytes = area * (b ? b : dimg->format == VK_FORMAT_D24_UNORM_S8_UINT ? 4 : 5);
        if (depth.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD || stencil.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD) load += bytes;
        store += bytes;
        if (at > 0 && at < int(sizeof key) - 16)
            std::snprintf(key + at, sizeof key - at, " d%d%c%c", int(dimg->format), op(depth.loadOp), op(stencil.loadOp));
    }
    Entry& e = kinds[key];
    e.passes++, e.load += load, e.store += store;
}

void begin_rendering(VkCommandBuffer cb, const Targets& t, uint32_t dont_care_color_mask = 0) {
    if (clears_pending_other(t)) {  // other targets' clears first, in order (NX_CLEARS_V2: only those on its images)
        if (live_clears_why()) clears_log_mismatch("pass", t);
        clears_flush_reason(10), clears_flush_other(cb, t);
    }
    // An image never written (layout UNDEFINED) has nothing to load: loadOp CLEAR to zero, not a LOAD of whatever
    // the memory held (G3, docs/nvn/DEBUG.md #50); a pending clear still wins (clears_apply). Env: bisecting.
    static const bool load_undefined = std::getenv("NX_UNDEFINED_LOAD") != nullptr;
    uint32_t fresh = 0;  // bit c colour c, bit 8 depth: begun cleared to 0 (depth 0, stencil 0)
    uint64_t mid39_layout_before[8] = {}, mid39_rendered_before[8] = {};  // batch 39: pre-transition snapshot
    VkRenderingAttachmentInfo colors[8]{};
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    VkExtent2D extent{UINT32_MAX, UINT32_MAX};
    VkFormat formats[8]{};  // the views' (render pass objects)
    unsigned wall_defined = 0;
    for (uint32_t k = 0; k < t.color_count; k++) {
        colors[k].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        GpuImage* img = t.colors[k] ? image_of(t.colors[k]) : nullptr;
        g_pass_images[k] = img;
        if (!img) continue;
        if (g_wall && img->layout != VK_IMAGE_LAYOUT_UNDEFINED) wall_defined |= 1u << k;
        if (img->layout == VK_IMAGE_LAYOUT_UNDEFINED && !load_undefined) fresh |= 1u << k;
        mid39_layout_before[k] = uint64_t(img->layout);
        mid39_rendered_before[k] = img->rendered_at;
        transition(cb, *img, VK_IMAGE_LAYOUT_GENERAL);  // rendered images stay GENERAL (sampled while rendered)
        img->rendered = true;
        img->bloom_cleared = false;
        uint32_t level = std::min<uint32_t>(t.views.level[k], img->levels - 1);
        formats[k] = view_format(*img, t.views.format[k]);
        colors[k].imageView = attachment_view(*img, level, t.views.layer[k], formats[k]);
        // NX_TRACE_CUBES=<first frame>: writes into cube images from that frame on. With 400 from the start, the log
        // ran out at the first 3D scene (frame ~171) and never reached a course load.
        static const char* trace_cubes = std::getenv("NX_TRACE_CUBES");
        static const uint64_t cube_from = trace_cubes ? std::strtoull(trace_cubes, nullptr, 10) : 0;
        static int cube_logs = 0;
        if (trace_cubes && (img->view_type == VK_IMAGE_VIEW_TYPE_CUBE || img->view_type == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY) &&
            g_frame >= cube_from && cube_logs++ < 2000)
            log("cubes: render into %llx level %u layer %u (%ux%u, %u levels, %u layers) view %s",
                (unsigned long long)t.colors[k], level, t.views.layer[k], img->width, img->height, img->levels,
                img->layers, colors[k].imageView == img->view ? "WHOLE IMAGE (fallback)" : "ok");
        colors[k].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        colors[k].loadOp = fresh >> k & 1 ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        colors[k].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        extent = {std::min(extent.width, std::max(1u, img->width >> level)),
                  std::min(extent.height, std::max(1u, img->height >> level))};
    }
    GpuImage* dimg = t.depth ? image_of(t.depth) : nullptr;
    g_pass_images[8] = dimg;
    if (dimg && dimg->aspect != VK_IMAGE_ASPECT_COLOR_BIT) {
        if (dimg->layout == VK_IMAGE_LAYOUT_UNDEFINED && !load_undefined) fresh |= 1u << 8;
        transition(cb, *dimg, VK_IMAGE_LAYOUT_GENERAL);
        dimg->rendered = true;
        uint32_t level = std::min<uint32_t>(t.views.level[8], dimg->levels - 1);
        depth.imageView = attachment_view(*dimg, level, t.views.layer[8]);
        depth.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        depth.loadOp = fresh >> 8 & 1 ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        depth.clearValue.depthStencil = {1.0f, 0};  // far (a fresh depth buffer; the course passes test LESS)
        depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        extent = {std::min(extent.width, std::max(1u, dimg->width >> level)),
                  std::min(extent.height, std::max(1u, dimg->height >> level))};
    } else {
        dimg = nullptr;
    }
    if (dimg && depth_only(t)) {  // depth-only targets (P5R: its shadow maps), once each
        static std::vector<const GpuImage*> seen;
        if (seen.size() < 32 && std::find(seen.begin(), seen.end(), dimg) == seen.end()) {
            seen.push_back(dimg);
            log("nvn: depth-only pass into %llx: %ux%u, %u layers, format %d, level %u layer %u",
                (unsigned long long)t.depth, dimg->width, dimg->height, dimg->layers, int(dimg->format),
                t.views.level[8], t.views.layer[8]);
        }
    }
    if (extent.width == UINT32_MAX) extent = {1, 1};
    VkRenderingAttachmentInfo stencil = depth;  // same view, its own loadOp
    stencil.storeOp = g_shadow_target ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
    uint32_t cleared = clears_apply(t, colors, depth, stencil);  // pending clears of these targets: loadOp CLEAR
    if (dont_care_color_mask) {
        for (uint32_t k = 0; k < t.color_count && k < 8; k++) {
            if ((dont_care_color_mask >> k & 1) && colors[k].imageView &&
                colors[k].loadOp == VK_ATTACHMENT_LOAD_OP_LOAD) {
                colors[k].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                g_dont_care_loads++;
            }
        }
    }
    if (exp_render_pass() & 1) {  // NX_EXP_RP=noload: what loading the targets costs (the picture breaks)
        for (uint32_t k = 0; k < t.color_count; k++)
            if (colors[k].loadOp == VK_ATTACHMENT_LOAD_OP_LOAD) colors[k].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        if (depth.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD) depth.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        if (stencil.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD) stencil.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    }
    if (gpu_profile_on() && std::getenv("NX_PROFILE_TARGETS")) {  // the targets' formats and load operations (L load, C clear, - don't care)
        auto op = [](VkAttachmentLoadOp o) { return o == VK_ATTACHMENT_LOAD_OP_LOAD ? 'L' : o == VK_ATTACHMENT_LOAD_OP_CLEAR ? 'C' : '-'; };
        std::string s = " [";
        char b[32];
        for (uint32_t k = 0; k < t.color_count; k++)
            if (colors[k].imageView) std::snprintf(b, sizeof b, "c%d%c ", int(formats[k]), op(colors[k].loadOp)), s += b;
        if (dimg) std::snprintf(b, sizeof b, "d%d%c%c", int(dimg->format), op(depth.loadOp), op(stencil.loadOp)), s += b;
        gpu_profile_annotate(s + "]");
    }
    pass_census(t, colors, formats, dimg, depth, stencil, extent);  // NX_PASS_CENSUS
    if (g_wall) wall_pass_begin(cb, t, colors, formats, depth, wall_defined);
    if (nx::nvn::midtrace::enabled()) {  // batch 40: attach + pass shape for triple detection
        const uint64_t rf_t = replay_frame_id();
        const uint64_t pass_t = current_pass_serial();
        // pass shape (c0 nvn format / depth nvn format / c0 size), used to spot pre f3f -> mid f25 -> world f3d
        unsigned c0_nvn = 0, d_nvn = 0, cw = 0, ch = 0;
        for (uint32_t k = 0; k < t.color_count; k++) {
            GpuImage* img = g_pass_images[k];
            if (!img) continue;
            if (k == 0) c0_nvn = img->nvn_format, cw = img->width, ch = img->height;
            nx::nvn::midtrace::pass_shape(rf_t, pass_t, k == 0 ? c0_nvn : 0u,
                                          k == 0 ? (dimg ? dimg->nvn_format : 0u) : 0u, cw, ch);
            break;
        }
        if (t.color_count == 0 && dimg) {
            nx::nvn::midtrace::pass_shape(rf_t, pass_t, 0u, dimg->nvn_format, 0u, 0u);
        }
        for (uint32_t k = 0; k < t.color_count; k++) {
            GpuImage* img = g_pass_images[k];
            if (!img) continue;
            char load = colors[k].loadOp == VK_ATTACHMENT_LOAD_OP_LOAD ? 'L'
                        : colors[k].loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR ? 'C' : '-';
            const bool whole = (colors[k].imageView == img->view);
            nx::nvn::midtrace::attach(rf_t, pass_t, 0, 0, k, t.colors[k], img,
                                      uint64_t(reinterpret_cast<uintptr_t>(img->image)), load, (fresh >> k) & 1u,
                                      (cleared >> k) & 1u, (const void*)colors[k].imageView, whole ? 1 : 0,
                                      t.views.level[k], t.views.layer[k], mid39_layout_before[k],
                                      mid39_rendered_before[k], (unsigned)img->nvn_format, (unsigned)img->width,
                                      (unsigned)img->height);
        }
    }
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, extent};
    ri.layerCount = 1;
    ri.colorAttachmentCount = t.color_count;
    ri.pColorAttachments = colors;
    if (dimg) {
        if (dimg->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ri.pDepthAttachment = &depth;
        if (dimg->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ri.pStencilAttachment = &stencil;
    }
    // Group timestamp samples by target size, attachment formats and load operations.
    const uint64_t pass_key = (uint64_t(extent.width & 0x1fff) << 51) |
                              (uint64_t(extent.height & 0x1fff) << 38) |
                              (uint64_t(t.color_count & 7) << 35) |
                              (uint64_t(t.color_count ? colors[0].loadOp & 3 : 0) << 33) |
                              (uint64_t(depth.loadOp & 3) << 31) |
                              (uint64_t(t.color_count ? formats[0] & 0x1ff : 0) << 22) |
                              (uint64_t(dimg ? dimg->format & 0x1ff : 0) << 13);
    gpu_busy_pass_begin(cb, pass_key);
    g_render_pass = render_pass_objects();
    if (g_render_pass)
        begin_render_pass(cb, t.color_count, formats, colors, dimg ? dimg->format : VK_FORMAT_UNDEFINED, depth, stencil,
                          extent);
    else
        p_vkCmdBeginRendering(cb, &ri);
    g_rendering = true;
    g_pass_cb = cb;
    g_pass_written = cleared | fresh;  // as a clear inside the pass: sampling it needs it stored first
    g_pass_draws = 0;
    s_pass_linear_noted = false;
    trace_pass("begin: cleared, fresh", t, cleared, fresh);
    g_pass = t;
    g_pass_extent = extent;
}

uint64_t g_dump_draws = 0, g_dump_request = 0;

// The graphics stages bound now: one program for all of them (its own list), or a vertex and a fragment program
// bound separately (their stages gathered in `out`).
uint64_t g_bound_pv = 0, g_bound_pf = 0, g_bound_prog_gen = 0;
const std::vector<const ShaderInfo*>* bound_graphics_shaders(std::vector<const ShaderInfo*>& out) {
    const uint64_t pv = g_state.stage_programs[0], pf = g_state.stage_programs[1];
    if (!pv && !pf) return nullptr;
    if (pv == pf) return program_shaders(pv);
    const uint64_t cur_pgen = program_generation();
    if (g_bound_prog_gen == cur_pgen && g_bound_pv == pv && g_bound_pf == pf && !out.empty())
        return &out;
    out.clear();
    if (const auto* sh = program_shaders(pv))
        for (const ShaderInfo* s : *sh)
            if (s->stage == ShaderStage::Vertex) out.push_back(s);
    if (const auto* sh = program_shaders(pf))
        for (const ShaderInfo* s : *sh)
            if (s->stage == ShaderStage::Fragment) out.push_back(s);
    g_bound_pv = pv, g_bound_pf = pf, g_bound_prog_gen = cur_pgen;
    return &out;
}

std::vector<const ShaderInfo*> g_bound_shaders;
const std::vector<const ShaderInfo*>* bound_shaders() {
    return bound_graphics_shaders(g_bound_shaders);
}

static inline uint64_t draw_fast_ticks() {
#if defined(__aarch64__)
    uint64_t v;
    asm volatile("mrs %0, cntvct_el0" : "=r"(v));
    return v;
#else
    return plat::monotonic_ns();
#endif
}

static inline double draw_ticks_to_ms(uint64_t ticks) {
#if defined(__aarch64__)
    uint64_t f;
    asm volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return f ? (double(ticks) * 1000.0 / double(f)) : 0.0;
#else
    return double(ticks) / 1e6;
#endif
}

struct DrawSubStageProfile {
    uint64_t prog = 0;
    uint64_t tex = 0;
    uint64_t pass = 0;
    uint64_t sets = 0;
    uint64_t inputs = 0;
    uint64_t pipe = 0;
    uint64_t bind_vk = 0;
    uint64_t dispatch = 0;
    uint64_t occl_skip = 0;
    uint64_t uub = 0;
    uint64_t pipe_fast_hits = 0;
    uint64_t pipe_mru_hits = 0;
    uint64_t pipe_full_hits = 0;
    uint64_t compute_binds = 0, compute_kept = 0;
} g_draw_prof;

// DispatchCompute: the bound program's compute stage over (x, y, z) groups, outside render passes, then a barrier
// so what it wrote is visible to what follows.
void dispatch(VkCommandBuffer cb, const Cmd& c) {
    static const bool off = std::getenv("NX_NO_COMPUTE") != nullptr;  // debug: skip compute dispatches
    if (off) return;
    const uint64_t t_disp0 = draw_fast_ticks();
    g_hud_target = false;  // no render target: render scale 1 in its support buffer
    g_low_3d_target = false;
    g_is_3d_scene_draw = false;
    const uint64_t cs_prog = g_state.stage_programs[5];
    if (!cs_prog) return;
    const uint64_t cur_pgen = program_generation();
    static thread_local uint64_t s_last_cs_prog = UINT64_MAX;
    static thread_local uint64_t s_last_cs_pgen = 0;
    static thread_local const ShaderInfo* s_cached_cs_stage = nullptr;
    const ShaderInfo* cs = nullptr;
    if (cs_prog == s_last_cs_prog && cur_pgen == s_last_cs_pgen && s_cached_cs_stage) {
        cs = s_cached_cs_stage;
    } else {
        const auto* shaders = program_shaders(cs_prog);
        if (shaders)
            for (const ShaderInfo* s : *shaders)
                if (s->stage == ShaderStage::Compute) cs = s;
        if (cs) {
            s_last_cs_prog = cs_prog;
            s_last_cs_pgen = cur_pgen;
            s_cached_cs_stage = cs;
        }
    }
    if (!cs) return;
    uint32_t x = uint32_t(c.i[0]), y = uint32_t(c.i[1]), z = uint32_t(c.i[2]);
    const uint8_t* args = c.n == 1 ? guest_bytes(c.a[0]) : nullptr;  // indirect: {x, y, z}
    if (args) {
        flush_compute_barrier(cb);
        frame_guest_read(args, 12);  // deferred write-backs over the arguments land first (nvn_frames.cpp)
    }
    if (c.n == 1 && !args) return;
    // Written by an earlier dispatch of this submit: only the GPU knows them (vkCmdDispatchIndirect, below).
    bool gpu_args = args && !written_separate() && written_overlaps(args, 12);
    if (args && !gpu_args) std::memcpy(&x, args, 4), std::memcpy(&y, args + 4, 4), std::memcpy(&z, args + 8, 4);
    if (!gpu_args && (!x || !y || !z)) return;
    trace_compute_once(cs, x, y, z);  // 0, 0, 0 for GPU arguments
    trace_nan_dispatch(cs);
    static thread_local std::vector<const ShaderInfo*> stages(1);
    static thread_local const ShaderInfo* s_last_cs = nullptr;
    static thread_local const ProgramLayout* s_last_cs_layout = nullptr;
    static thread_local VkPipeline s_last_cs_pipe = VK_NULL_HANDLE;
    stages[0] = cs;
    if (cs != s_last_cs || !s_last_cs_layout || !s_last_cs_pipe) {
        s_last_cs = cs;
        s_last_cs_layout = &program_layout(stages);
        s_last_cs_pipe = compute_pipeline(cs, *s_last_cs_layout);
    }
    const ProgramLayout& layout = *s_last_cs_layout;
    VkPipeline pipeline = s_last_cs_pipe;
    if (!pipeline) return;
    pass_end_only(cb, 2);
    uint32_t gathered = gather_textures(stages);
    if (gathered & kSampledPending) clears_flush_reason(2), clears_flush(cb);
    build_sets(cb, stages, layout);
    if (pipeline != g_last_compute_pipeline) {
        p_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        g_last_compute_pipeline = pipeline;
        ++g_draw_prof.compute_binds;
    } else ++g_draw_prof.compute_kept;
    bind_sets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout);
    if (gpu_profile_on()) gpu_profile_mark(cb, "compute " + cs->hash);
    flush_compute_barrier(cb);
    gpu_gap_dispatch_begin(cb);
    if (!gpu_args || !written_indirect(cb, args)) p_vkCmdDispatch(cb, x, y, z);
    if (gpu_profile_on()) gpu_profile_mark(cb, "outside passes (clears, uploads, copies)");

    // Defer compute barrier until vertex/graphics consumption, read-after-write, or transfer.
    g_compute_barrier_pending = true;
    g_stats.dispatches++;
    g_draw_prof.dispatch += draw_fast_ticks() - t_disp0;
}

void vertex_read_barrier(VkCommandBuffer cb, const ShaderInfo* vs) {
    if (!g_vertex_pending || !vs) return;
    bool reads = false;
    const TexBindings& t_bindings = g_textures.active_bindings();
    const std::vector<ResolvedTexture>& t_resolved = g_textures.active_resolved();
    for (size_t k = 0; k < t_bindings.size() && !reads; k++) {
        if (t_bindings[k].first != vs) break;
        if (k < t_resolved.size() && t_resolved[k].texture)
            if (GpuImage* img = image_of(t_resolved[k].texture))
                reads = img->rendered && img->rendered_at > g_vertex_visible_at;
    }
    if (!reads) return;
    draw_end_rendering(cb, 1);
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                       VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    p_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, 0, 1, &mb, 0,
                           nullptr, 0, nullptr);
    g_vertex_pending = false, g_vertex_barriers++, g_vertex_visible_at = g_pass_serial;
}

}  // namespace

namespace {
std::atomic<bool> g_draw_cfg_init{false};
std::atomic<bool> g_shadows_off{false};
std::atomic<bool> g_bloom_disabled{false};
}  // namespace

void draw_refresh_config() {
    const char* se = std::getenv("NX_SHADOWS");
    g_shadows_off.store(se && se[0] == '0', std::memory_order_relaxed);
    const char* be = std::getenv("NX_DISABLE_BLOOM");
    g_bloom_disabled.store(be && (be[0] == '1' || std::strcmp(be, "true") == 0), std::memory_order_relaxed);
    g_draw_cfg_init.store(true, std::memory_order_release);
}

// NX_SHADOWS=0 (the launcher's "Sombras: desactivadas"): no draws into shadow maps, the square depth-only targets of
// 512 or more (P5R: 2048 and 1024, D32). Their clears stay: the maps say "lit" everywhere.
bool shadow_draw_skipped(const Targets& t) {
    if (!g_draw_cfg_init.load(std::memory_order_acquire)) draw_refresh_config();
    if (!g_shadows_off.load(std::memory_order_relaxed) || !depth_only(t)) return false;
    const GpuImage* d = image_of(t.depth);
    return d && d->width == d->height && (d->width >= 256 || d->shadow) && !(d->aspect & VK_IMAGE_ASPECT_STENCIL_BIT);
}

// NX_DISABLE_BLOOM=1 (the launcher's "Post-procesado: desactivado"): no draws into bloom/blur mip chains.
bool bloom_disabled_env() {
    if (!g_draw_cfg_init.load(std::memory_order_acquire)) draw_refresh_config();
    return g_bloom_disabled.load(std::memory_order_relaxed);
}

bool bloom_draw_skipped(const Targets& t) {
    if (!bloom_disabled_env()) return false;
    if (t.color_count > 0 && t.views.level[0] > 0) return true;
    return false;
}

uint64_t current_pass_serial() { return g_pass_serial; }
uint32_t current_pass_written() { return g_pass_written; }

namespace {

// Live experiments while playing (debugging HUD glitches without a restart): a file named live_flags in the data
// folder holds words, read about once a second while it exists (removing it turns them off). ui_always: draws into a
// 1280x720 or larger RGBA8 target that test depth use ALWAYS (draw order alone, as if no depth buffer).
// ui_nowrite: those draws do not write depth. For those draws with plain alpha blending (SRC_ALPHA, ONE_MINUS_SRC_ALPHA
// for colour and alpha), the alpha they leave: ui_rgb keeps the target's (no alpha write), ui_amax the larger of the
// two, ui_aone ONE, ONE_MINUS_SRC_ALPHA (the battle portrait's specks, PROGRESO 67).
enum : uint32_t {
    kLiveUiAlways = 1, kLiveUiNoWrite = 2, kLiveUiRgb = 4, kLiveUiAmax = 8, kLiveUiAone = 16,
    kLiveRpNoLoad = 32, kLiveRpNoStore = 64, kLiveRpSplit = 256,  // exp_render_pass
    kLiveNoWb = 512,  // exp_no_write_backs
    kLiveP5rBloom = 1024,  // diagnostic: larger P5R blur targets
    kLiveP5rFxaa = 2048,  // diagnostic: FXAA color load
    kLiveP5rReadback = 4096,  // diagnostic: cached depth readback
    kLiveP5rVrs = 8192,  // diagnostic: manually armed for the save list
    kLiveP5rVrsDirect = 16384,
    kLiveClearsWhy = 128,  // clears_why: the targets of a pending clear and of what flushed it (nvn_clears.cpp)
};

VkCommandBuffer s_vrs_cb = VK_NULL_HANDLE;
bool s_vrs_coarse = false;

uint32_t live_flags() {
    static const uint32_t s_live_env_flags = [] {
        uint32_t ef = 0;
        if (const char* e = std::getenv("NX_UI_ALWAYS"); e && e[0] == '1') ef |= kLiveUiAlways;
        if (const char* e = std::getenv("NX_UI_NOWRITE"); e && e[0] == '1') ef |= kLiveUiNoWrite;
        if (const char* e = std::getenv("NX_UI_RGB"); e && e[0] == '1') ef |= kLiveUiRgb;
        if (const char* e = std::getenv("NX_UI_AMAX"); e && e[0] == '1') ef |= kLiveUiAmax;
        if (const char* e = std::getenv("NX_UI_AONE"); e && e[0] == '1') ef |= kLiveUiAone;
        return ef;
    }();
    static uint64_t next_check = 0;
    static uint32_t flags = 0;
    const uint64_t f = g_frame.load();
    if (f < next_check) return flags;
    next_check = f + 30;
    uint32_t now = 0;
    if (FILE* file = plat::kDiagnostics ? plat::fopen_utf8(plat::data_root() + "/live_flags", "rb") : nullptr) {
        char words[256] = {};
        std::fread(words, 1, sizeof words - 1, file);
        std::fclose(file);
        if (std::strstr(words, "ui_always")) now |= kLiveUiAlways;
        if (std::strstr(words, "ui_nowrite")) now |= kLiveUiNoWrite;
        if (std::strstr(words, "ui_rgb")) now |= kLiveUiRgb;
        if (std::strstr(words, "ui_amax")) now |= kLiveUiAmax;
        if (std::strstr(words, "ui_aone")) now |= kLiveUiAone;
        if (std::strstr(words, "rp_noload")) now |= kLiveRpNoLoad;
        if (std::strstr(words, "rp_nostore")) now |= kLiveRpNoStore;
        if (std::strstr(words, "rp_split")) now |= kLiveRpSplit;
        if (std::strstr(words, "no_wb")) now |= kLiveNoWb;
        if (std::strstr(words, "p5r_bloom_large")) now |= kLiveP5rBloom;
        if (std::strstr(words, "p5r_fxaa_load")) now |= kLiveP5rFxaa;
        if (std::strstr(words, "p5r_cached_readback")) now |= kLiveP5rReadback;
        if (std::strstr(words, "p5r_vrs")) now |= kLiveP5rVrs;
        if (std::strstr(words, "p5r_vrs_direct")) now |= kLiveP5rVrsDirect;
        if (std::strstr(words, "clears_why")) now |= kLiveClearsWhy;
    }
    now |= s_live_env_flags;
    if (now != flags) log("live_flags: %x (was %x) at frame %llu", now, flags, (unsigned long long)f);
    flags = now;
    return flags;
}

}  // namespace

uint32_t render_live_flags() { return live_flags() & ~uint32_t(kLiveP5rFxaa | kLiveP5rReadback | kLiveP5rVrs | kLiveP5rVrsDirect); }

bool live_clears_why() { return live_flags() & kLiveClearsWhy; }

bool exp_no_write_backs() {
    static const bool s_exp_no_wb_env = [] {
        const char* e = std::getenv("NX_EXP_NO_WB");
        return e && e[0] != '0';
    }();
    return s_exp_no_wb_env || (live_flags() & kLiveNoWb);
}

int exp_render_pass() {
    static const int s_exp_rp_env = [] {
        const char* e = std::getenv("NX_EXP_RP");
        if (!e) return 0;
        return (std::strstr(e, "noload") ? 1 : 0) | (std::strstr(e, "nostore") ? 2 : 0) | (std::strstr(e, "split") ? 4 : 0);
    }();
    const uint32_t live = live_flags();
    return s_exp_rp_env | (live & kLiveRpNoLoad ? 1 : 0) | (live & kLiveRpNoStore ? 2 : 0) | (live & kLiveRpSplit ? 4 : 0);
}

namespace {

// NX_RESTART_STATS=1: per NVN primitive mode, the indexed draws made while restart is on, how many hold the restart
// index, and of those how many have 32-bit indices (Vulkan would not restart at NVN's 0xFFFF there). Every 600 frames.
// NX_FRAME_DRAWS=1: one line per frame, its depth-tested draws (the 3D) and their vertex shaders' hash
// sum, with the monotonic time (logcat's clock on Android), to line a screen recording up with what the game
// submitted: the Yongen-Jaya pop-ins are ~80 draws the game stops sending (PROGRESO 68).
void frame_draws(const ShaderInfo* vs, uint64_t count) {
    static const bool s_frame_draws_on = std::getenv("NX_FRAME_DRAWS") != nullptr;
    if (!s_frame_draws_on) return;
    static uint64_t frame = 0, draws = 0, verts = 0, sum = 0;
    const uint64_t f = g_frame.load();
    if (f != frame) {
        if (draws) log("frame draws: %llu at %.3f s: %llu 3D draws, %llu indices, vs sum %016llx", (unsigned long long)frame,
                       double(plat::monotonic_ns()) / 1e9, (unsigned long long)draws, (unsigned long long)verts,
                       (unsigned long long)sum);
        frame = f, draws = verts = sum = 0;
    }
    if (!g_state.depth.depth_test) return;
    draws++, verts += count;
    sum += std::strtoull(vs->hash.substr(0, 16).c_str(), nullptr, 16);
}

void restart_stats(uint32_t mode, const Cmd& c) {
    static const bool s_restart_stats_on = std::getenv("NX_RESTART_STATS") != nullptr;
    if (!s_restart_stats_on) return;
    static uint64_t draws[16] = {}, with[16] = {}, wide[16] = {}, logged = 0;
    const uint32_t m = mode & 15, count = uint32_t(c.i[0]), size = index_size(c.mask);
    draws[m]++;
    if (const uint8_t* p = guest_bytes(c.a[0])) {
        bool found = false;
        for (uint32_t k = 0; k < count && !found; k++) {
            uint32_t v = size == 1 ? p[k] : size == 2 ? reinterpret_cast<const uint16_t*>(p)[k] : reinterpret_cast<const uint32_t*>(p)[k];
            found = v == g_state.restart_index;
        }
        if (found) with[m]++, wide[m] += size == 4;
    }
    const uint64_t f = g_frame.load();
    if (f >= logged + 600) {
        logged = f;
        std::string s;
        for (uint32_t k = 0; k < 16; k++)
            if (draws[k]) s += " mode " + std::to_string(k) + ": " + std::to_string(draws[k]) + " (" + std::to_string(with[k]) +
                               " with restart, " + std::to_string(wide[k]) + " of them 32-bit)";
        log("nvn: restart stats, index %#x:%s", g_state.restart_index, s.c_str());
    }
}

// Pitch-linear render targets (a texture with a stride) are read by the CPU in place: P5R draws a depth pyramid
// (R32F, 480x270 down to 15x9, flags 0x44) that nothing samples, and its occlusion culling reads it from guest memory
// (main+fdd6e0); with only the Vulkan image written, the CPU read stale bytes (zeros, another picture's texels) as
// depths, took far buildings for hidden and left them out for whole seconds (the Yongen-Jaya pop-ins, PROGRESO 72).
// The images drawn into in a submit are copied to the upload buffer at its end and written to guest memory once it
// completed, with the other write-backs. NX_LINEAR_WRITE_BACK=0: not (as before).
std::vector<uint64_t> g_linear_targets;  // this submit's (NVNtexture*), drawn into
std::vector<WriteBack> g_late_write_backs;  // their copies: applied when the submit retires, never waited for
uint64_t g_linear_copies = 0;

constexpr unsigned kWallPasses = 6;
// Optional companion to stage stats. Keep raw 32-bit samples across the building,
// including D32 and packed R11G11B10, so that comparisons need no on-device conversion.
bool wall_grid_enabled() {
    static const bool enabled = [] {
        const char* e = std::getenv("NX_WALL_GRID");
        return e && std::strcmp(e, "1") == 0;
    }();
    return enabled;
}
// NX_WALL_STAGE_STATS: the two colour slots may alias the world image in different passes.
// Keep their identities until the first fef2cf draw tells us which image is the current world.
// NX_WALL_CONTROL=summary|cpu|alloc|barrier|copy: diagnostic controls over the wall probe (GPT 04/06/08 rounds).
// Only valid when NX_WALL_STAGE_STATS=1 and NX_WALL_GRID=1 are both set; otherwise ignored and the original
// probe runs.
//   summary: same selection, allocation, barriers, copies and delayed read-back as the original grid probe,
//            but one fixed-field summary line per RF instead of wall_report / wall grid pixel lines.
//   cpu:     same selection and counting; returns before try_frame_upload_alloc, so no upload allocation,
//            no GPU commands, no tag fill and no delayed read-back.
//   alloc:   same as cpu, but calls try_frame_upload_alloc and keeps the cursor advance it performs:
//            no barriers, copies, tag fill or delayed read-back, and no queued/serial bookkeeping.
//   barrier: reserves the same upload space and records the two probe barriers around a copy that is skipped;
//            no copy, no tag fill, no delayed read-back, no queued/serial bookkeeping.
//   copy:    same as barrier, but each succeeded stage records the original image-to-buffer copy between the
//            two barriers; still no tag fill, no delayed read-back and no queued/serial bookkeeping.
//   fill:    same as copy, but each succeeded stage also clears the 4-byte tag in the CPU upload buffer and
//            records the GPU tag fill between the two barriers; no delayed read-back and no queued/serial.
//   gpufill: same as fill, but with the GPU tag fill only; the CPU tag clear is skipped. The image copy and
//            both barriers stay.
//   tagonly: same as gpufill, but the image-to-buffer copy is skipped; the reservation, both barriers and the
//            per-stage 4-byte GPU tag fill stay; no CPU tag clear, no host read-back and no queued/serial.
//   tag2:    same as tagonly, but only stage 2 (mask 0x4, the entry of colour attachment k=1 of the first pass)
//            records the 4-byte GPU tag fill; other succeeded stages keep the reservation and both barriers.
//   tag21:   same as tagonly, but only stage 21 (mask 0x200000, the exit of colour attachment k=0 of recorded
//            pass 6) records the 4-byte GPU tag fill; other succeeded stages keep the reservation and both barriers.
//   tagp013: same as tagonly, but only stages in group mask 0x0700f0ff (recorded passes 0, 1, 3: pass 0 rows
//            2,3 + grid 24,25; pass 1 grid 26; pass 3 rows 12,13) record the 4-byte GPU tag fill; a normal frame
//            hits 4 row stages (2,3,12,13) + 3 grid stages (24,25,26) = 7 stages.
//   tagp245: same as tagonly, but only stages in group mask 0x08ff0f00 (recorded passes 2, 4, 5: pass 2 rows
//            8,9 + grid 27; pass 4 rows 16,17; pass 5 rows 20,21) record the 4-byte GPU tag fill; a normal frame
//            hits 6 row stages (8,9,16,17,20,21) + 1 grid stage (27) = 7 stages.
//            The two group masks are disjoint and their union covers stages 0..27.
enum class WallControl { Off, Summary, Cpu, Alloc, Barrier, Copy, Fill, GpuFill, TagOnly, Tag2, Tag21, TagP013, TagP245 };
WallControl wall_control() {
    static const WallControl c = [] {
        const char* e = std::getenv("NX_WALL_CONTROL");
        if (!e || !e[0] || !wall_stage_stats() || !wall_grid_enabled()) return WallControl::Off;
        if (std::strcmp(e, "summary") == 0) return WallControl::Summary;
        if (std::strcmp(e, "cpu") == 0) return WallControl::Cpu;
        if (std::strcmp(e, "alloc") == 0) return WallControl::Alloc;
        if (std::strcmp(e, "barrier") == 0) return WallControl::Barrier;
        if (std::strcmp(e, "copy") == 0) return WallControl::Copy;
        if (std::strcmp(e, "fill") == 0) return WallControl::Fill;
        if (std::strcmp(e, "gpufill") == 0) return WallControl::GpuFill;
        if (std::strcmp(e, "tagonly") == 0) return WallControl::TagOnly;
        if (std::strcmp(e, "tag2") == 0) return WallControl::Tag2;
        if (std::strcmp(e, "tag21") == 0) return WallControl::Tag21;
        if (std::strcmp(e, "tagp013") == 0) return WallControl::TagP013;
        if (std::strcmp(e, "tagp245") == 0) return WallControl::TagP245;
        return WallControl::Off;
    }();
    return c;
}
const char* wall_control_name(WallControl c) {
    switch (c) {
        case WallControl::Summary: return "summary";
        case WallControl::Cpu: return "cpu";
        case WallControl::Alloc: return "alloc";
        case WallControl::Barrier: return "barrier";
        case WallControl::Copy: return "copy";
        case WallControl::Fill: return "fill";
        case WallControl::GpuFill: return "gpufill";
        case WallControl::TagOnly: return "tagonly";
        case WallControl::Tag2: return "tag2";
        case WallControl::Tag21: return "tag21";
        case WallControl::TagP013: return "tagp013";
        case WallControl::TagP245: return "tagp245";
        default: return "off";
    }
}
// Modes with no host read-back: no copy to a CPU destination, no delayed write-back, no queued/serial. They
// release the diagnostic slot at present and never read pixels or tags from an earlier RF. barrier/copy still
// record GPU commands (and barrier may record no copy at all), so this says nothing about whether the GPU
// executed them. fill records the CPU tag clear and the GPU tag fill; gpufill records the GPU tag fill only;
// tagonly records the GPU tag fill only and skips the image copy; tag2 also records the GPU tag fill only, but
// only for stage 2; tag21 records it only for stage 21; tagp013/tagp245 record it only for the stages in their
// group masks. None of them reads tags back.
bool wall_no_readback(WallControl c) {
    return c == WallControl::Cpu || c == WallControl::Alloc || c == WallControl::Barrier || c == WallControl::Copy ||
           c == WallControl::Fill || c == WallControl::GpuFill || c == WallControl::TagOnly || c == WallControl::Tag2 ||
           c == WallControl::Tag21 || c == WallControl::TagP013 || c == WallControl::TagP245;
}
constexpr unsigned kGridBase = kWallPasses * 4;
struct WallGrid {
    uint32_t pixels[30][1920];
    uint32_t tag;
};
struct WallRows {
    uint32_t pixels[2][2560];  // full-width lines at y=1305,1395 (old rows 14 and 15)
    uint32_t tag;
};
struct WallAttachment {
    uint64_t guest = 0;
    VkImage image = VK_NULL_HANDLE;
    unsigned nvn = 0, format = 0;
    char load = '.';
};
struct WallDraw {
    uint64_t id = 0;
    char vs[17]{}, fs[17]{};
    unsigned mask = 0;  // c1:c0, one nibble each
};
struct WallPass {
    uint64_t serial = 0;
    WallAttachment c[2], depth;
    WallDraw first, last;
    unsigned slots = 0, mask = 0, writes[2]{};
    bool ended = false;
};
struct WallFrame {
    uint64_t rf = 0, serial = 0, present_us = 0, record_ns = 0;
    uint64_t world = 0, p0_draw = 0, p0_pass = 0;
    VkImage image = VK_NULL_HANDLE;
    WallPass passes[kWallPasses];
    int active = -1;
    unsigned count = 0, overflow = 0, extra_slots = 0, wanted = 0, queued = 0, full = 0;
    unsigned lights[2]{}, inputs = 0, consumers = 0;
    // NX_WALL_CONTROL summary/cpu accounting, per RF. eligible is the set of copies that passed the full
    // format/layout/size checks and were requested, regardless of what the allocator later did.
    unsigned eligible = 0, req_bytes = 0, alloc_bytes = 0, alloc_fail = 0;
    unsigned barriers = 0, copies = 0, fills = 0, delayed_wb = 0;
    bool busy = false, presented = false, p0_first = false;
};
struct WallSlot {
    WallFrame f;
    std::vector<WallGrid> grids;
    WallRows rows[kWallPasses * 4];  // pass * 4 + colour * 2 + (entry:0, exit:1)
};
WallSlot* wall_slots() {
    static WallSlot slots[8];
    return slots;
}

uint32_t wall_tag(uint64_t rf, unsigned stage) { return uint32_t((rf << 5) | (stage + 1)); }

int wall_light_sync_mode() {
    static const int mode = [] {
        const char* e = std::getenv("NX_WALL_LIGHT_SYNC");
        VkPhysicalDeviceProperties props{};
        p_vkGetPhysicalDeviceProperties(vk_physical(), &props);
        if (std::strcmp(props.deviceName, "Adreno (TM) 730") != 0 ||
            props.apiVersion < VK_API_VERSION_1_1 || props.apiVersion >= VK_API_VERSION_1_2)
            return 0;
        if (!e) return props.driverVersion == 0x80267062 ? 2 : 0;
        if (std::strcmp(e, "0") == 0) return 0;
        if (std::strcmp(e, "1") != 0 && std::strcmp(e, "2") != 0) return 0;
        return e[0] - '0';
    }();
    return mode;
}

bool wall_light_sync_candidate(const Targets& t, const ShaderInfo* fs) {
    const int mode = wall_light_sync_mode();
    if (!mode || !render_pass_objects() || exp_render_pass() != 0 || !fs || !t.color_count ||
        !t.colors[0] || !t.depth || !g_state.depth.depth_test || g_state.depth.depth_write ||
        g_state.depth.stencil_test ||
        (fs->hash != "40869c9ceff9e22a" && fs->hash != "608c8d3818e4b8ea"))
        return false;
    GpuImage* c0 = image_of(t.colors[0]);
    GpuImage* ds = image_of(t.depth);
    if (!c0 || !ds || c0->nvn_format != 0x25 || ds->nvn_format != 0x36 ||
        ds->format != VK_FORMAT_D32_SFLOAT_S8_UINT)
        return false;
    // Work around the verified Adreno 730 driver only at tested 2K/4K targets; NX_WALL_LIGHT_SYNC=0 opts out.
    if (!std::getenv("NX_WALL_LIGHT_SYNC") &&
        !((c0->width == 2560 && c0->height == 1440) || (c0->width == 3840 && c0->height == 2160))) return false;
    for (const ResolvedTexture& r : g_textures.active_resolved())
        if (r.texture == t.depth && r.gpu_image && r.gpu_image->image == ds->image) return true;
    return false;
}

bool wall_light_sync(VkCommandBuffer cb, unsigned site) {
    const int mode = wall_light_sync_mode();
    Upload up = mode ? try_frame_upload_alloc(sizeof(uint32_t), alignof(uint32_t)) : Upload{};
    if (!up.buffer || !up.ptr || (up.offset & 3u)) return false;
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    p_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           0, 1, &mb, 0, nullptr, 0, nullptr);
    if (mode == 2)
        p_vkCmdFillBuffer(cb, up.buffer, up.offset, sizeof(uint32_t),
                          0x46000000u | (site << 16) | uint32_t(replay_frame_id() & 0xffffu));
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    p_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                           0, 1, &mb, 0, nullptr, 0, nullptr);
    static bool logged = false;
    if (!logged) {
        const uint64_t rf = replay_frame_id();
        log("wall_light_sync: rf=%llu mode=%d site=%s alloc=1 fill=%d", (unsigned long long)rf, mode,
            site == 0 ? "pre" : "end", mode == 2);
        logged = true;
    }
    return true;
}

void wall_copy(VkCommandBuffer cb, unsigned stage, GpuImage* img, const WallAttachment& a) {
    WallFrame& f = g_wall->f;
    const unsigned bit = 1u << stage;
    if (f.wanted & bit) return;
    f.wanted |= bit;
    const bool grid = stage >= kGridBase;
    const bool depth = stage == kGridBase;
    const VkFormat expected = depth ? VK_FORMAT_D32_SFLOAT_S8_UINT :
        stage == kGridBase + 1 ? VK_FORMAT_B10G11R11_UFLOAT_PACK32 :
        stage == kGridBase + 2 ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    if (g_rendering || !img || !img->image || img->image != a.image || !img->rendered ||
        img->layout != VK_IMAGE_LAYOUT_GENERAL || img->width != 2560 || img->height != 1440 ||
        img->nvn_format != a.nvn || img->format != expected || a.format != expected ||
        (!grid && a.nvn != 0x3d) || img->levels != 1 || img->layers != 1 ||
        clears_pending_image(img)) return;
    const uint64_t start = plat::monotonic_ns();
    const size_t bytes = grid ? sizeof(WallGrid) : sizeof(WallRows);
    const size_t tag = grid ? offsetof(WallGrid, tag) : offsetof(WallRows, tag);
    f.eligible |= bit;
    f.req_bytes += unsigned(bytes);
    if (wall_control() == WallControl::Cpu) return;  // diagnostic control: selection counted, nothing attached
    Upload up = try_frame_upload_alloc(bytes, 16);
    if (!up.ptr) {
        f.full |= bit;
        f.alloc_fail += 1;
        return;
    }
    f.alloc_bytes += unsigned(bytes);
    const WallControl wc = wall_control();
    if (wc == WallControl::Alloc) return;  // alloc control: only the upload cursor advance is kept
    VkBufferImageCopy regions[30]{};
    const unsigned count = grid ? 30 : 2, width = grid ? 1920 : 2560;
    for (unsigned i = 0; i < count; ++i) {
        regions[i].bufferOffset = up.offset + i * width * sizeof(uint32_t);
        regions[i].imageSubresource = {depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        regions[i].imageOffset.x = grid ? 320 : 0;
        regions[i].imageOffset.y = int32_t(grid ? 24 + i * 48 : 1305 + i * 90);
        regions[i].imageExtent = {width, 1, 1};
    }
    // NVN render targets support TRANSFER_SRC. They stay GENERAL, also for the subsequent shader read.
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;  // LOAD can also follow a transfer clear or copy
    mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    p_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           0, 1, &mb, 0, nullptr, 0, nullptr);
    f.barriers += 1;
    const bool no_host = wall_no_readback(wc);  // no CPU destination, no delayed write-back, no queued/serial
    if (wc != WallControl::Barrier && wc != WallControl::TagOnly && wc != WallControl::Tag2 &&
        wc != WallControl::Tag21 && wc != WallControl::TagP013 && wc != WallControl::TagP245) {
        p_vkCmdCopyImageToBuffer(cb, img->image, VK_IMAGE_LAYOUT_GENERAL, up.buffer, count, regions);
        f.copies += 1;
    }
    // fill records the same CPU tag clear and GPU tag fill as summary, but no host read-back follows.
    // gpufill keeps only the GPU tag fill: the CPU tag clear is skipped.
    // tagonly also skips the image copy: only the reservation, both barriers and the 4-byte GPU tag fill stay.
    // tag2 further limits the fill to stage 2; tag21 limits it to stage 21; tagp013/tagp245 limit it to their
    // stage group masks; other stages keep reservation and barriers.
    if (!no_host || wc == WallControl::Fill) {
        std::memset(up.ptr + tag, 0, sizeof(uint32_t));
    }
    if (!no_host || wc == WallControl::Fill || wc == WallControl::GpuFill || wc == WallControl::TagOnly ||
        (wc == WallControl::Tag2 && stage == 2u) || (wc == WallControl::Tag21 && stage == 21u) ||
        (wc == WallControl::TagP013 && (bit & 0x0700f0ffu) != 0u) ||
        (wc == WallControl::TagP245 && (bit & 0x08ff0f00u) != 0u)) {
        // A split submit can lose a part. Accept only a marker written by the same command buffer as the copy.
        p_vkCmdFillBuffer(cb, up.buffer, up.offset + tag, sizeof(uint32_t), wall_tag(f.rf, stage));
        f.fills += 1;
    }
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    // TRANSFER -> ALL_COMMANDS also orders this read before subsequent writes to the same image.
    p_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                           0, 1, &mb, 0, nullptr, 0, nullptr);
    f.barriers += 1;
    if (no_host) return;  // barrier/copy/fill: no host destination, no write-back, no queued/serial
    uint8_t* dst = grid ? reinterpret_cast<uint8_t*>(&g_wall->grids[stage - kGridBase]) :
                          reinterpret_cast<uint8_t*>(&g_wall->rows[stage]);
    std::memset(dst + tag, 0, sizeof(uint32_t));
    g_late_write_backs.push_back({up.ptr, dst, bytes, nullptr});
    f.delayed_wb += 1;
    f.serial = frame_recording_serial();  // last producer; retire_oldest processes submits in order
    f.queued |= bit;
    f.record_ns += plat::monotonic_ns() - start;
}

// After clears_apply has resolved the real load operations and before the render pass begins.
void wall_pass_begin(VkCommandBuffer cb, const Targets& t, const VkRenderingAttachmentInfo* colors,
                     const VkFormat* formats, const VkRenderingAttachmentInfo& depth, unsigned defined) {
    WallFrame& f = g_wall->f;
    f.active = -1;
    if (f.presented || f.p0_draw || f.rf != replay_frame_id()) return;
    unsigned slots = 0;
    for (unsigned k = 0; k < t.color_count; ++k) {
        GpuImage* img = g_pass_images[k];
        if (!img || img->width != 2560 || img->height != 1440 ||
            (img->nvn_format != 0x3d && formats[k] != VK_FORMAT_A2B10G10R10_UNORM_PACK32)) continue;
        if (k < 2) slots |= 1u << k;
        else ++f.extra_slots;
    }
    if (!slots && wall_grid_enabled() && f.count == 1 && t.color_count && t.depth &&
        g_pass_images[0] && g_pass_images[0]->nvn_format == 0x25 && g_pass_images[0]->width == 2560 &&
        g_pass_images[0]->height == 1440) slots = 4;  // grid only, not an f3d colour slot
    if (!slots) return;
    if (f.count == kWallPasses) {
        ++f.overflow;
        return;
    }
    f.active = int(f.count++);
    WallPass& p = f.passes[f.active];
    p.serial = g_pass_serial;
    p.slots = slots;
    auto attachment = [](uint64_t guest, GpuImage* img, VkFormat format, VkAttachmentLoadOp op) {
        const char load = op == VK_ATTACHMENT_LOAD_OP_LOAD ? 'L' : op == VK_ATTACHMENT_LOAD_OP_CLEAR ? 'C' : '-';
        return WallAttachment{guest, img ? img->image : VK_NULL_HANDLE, img ? img->nvn_format : 0u,
                              unsigned(format), img ? load : '.'};
    };
    GpuImage* d = g_pass_images[8];
    p.depth = attachment(t.depth, d, d ? d->format : VK_FORMAT_UNDEFINED, depth.loadOp);
    for (unsigned k = 0; k < t.color_count && k < 2; ++k) {
        GpuImage* img = g_pass_images[k];
        p.c[k] = attachment(t.colors[k], img, formats[k], colors[k].loadOp);
        // A clear/discard has no previous colour input. Do not sample uninitialized storage.
        if (!(slots & (1u << k)) || p.c[k].load != 'L') continue;
        const unsigned stage = unsigned(f.active) * 4 + k * 2;
        if ((defined & (1u << k)) && !t.views.level[k] && !t.views.layer[k]) wall_copy(cb, stage, img, p.c[k]);
        else f.wanted |= 1u << stage;
    }
}

// pass_end_only has ended the pass, recorded its visibility barrier and advanced g_pass_serial.
// The pass containing P0 contributes its entry only; no later pass is sampled.
void wall_pass_end(VkCommandBuffer cb) {
    WallFrame& f = g_wall->f;
    const unsigned index = unsigned(f.active);
    f.active = -1;
    WallPass& p = f.passes[index];
    p.ended = p.serial + 1 == g_pass_serial;
    if (f.p0_draw) return;
    if (wall_grid_enabled() && p.ended && p.depth.nvn == 0x36 && !g_pass.views.level[0] && !g_pass.views.layer[0]) {
        if (index == 0 && p.c[0].nvn == 0x3f && !g_pass.views.level[8] && !g_pass.views.layer[8]) {
            wall_copy(cb, kGridBase, g_pass_images[8], p.depth);
            wall_copy(cb, kGridBase + 1, g_pass_images[0], p.c[0]);
        } else if (index == 1 && p.slots == 4) {
            wall_copy(cb, kGridBase + 2, g_pass_images[0], p.c[0]);
        } else if (index == 2 && p.c[0].nvn == 0x3d) {
            wall_copy(cb, kGridBase + 3, g_pass_images[0], p.c[0]);
        }
    }
    for (unsigned k = 0; k < 2; ++k) {
        if (!(p.slots & (1u << k))) continue;
        const unsigned stage = index * 4 + k * 2 + 1;
        if (p.ended && g_pass.colors[k] == p.c[k].guest && !g_pass.views.level[k] && !g_pass.views.layer[k])
            wall_copy(cb, stage, g_pass_images[k], p.c[k]);
        else f.wanted |= 1u << stage;
    }
}

bool linear_write_back_on() {
    static const bool s_linear_write_back_on = !(std::getenv("NX_LINEAR_WRITE_BACK") && std::getenv("NX_LINEAR_WRITE_BACK")[0] == '0');
    return s_linear_write_back_on;
}

std::atomic<bool> g_linear_paused{false};  // linear_write_back_pause: the game says nobody reads them now

void note_linear_target(uint64_t texture) {
    if (!texture || !linear_write_back_on() || g_linear_paused.load(std::memory_order_relaxed)) return;
    const Texture* tx = get<Texture>(texture);
    if (!tx || !tx->stride || !tx->memory) return;
    if (std::find(g_linear_targets.begin(), g_linear_targets.end(), texture) == g_linear_targets.end())
        g_linear_targets.push_back(texture);
}

// Runtime configurations initialized lazily on first submit (after android_main / game::renderer_start)
struct SnapFsBeforeConfig {
    std::string str;
    uint64_t from = 0;
    bool active = false;
};
struct UwTraceConfig {
    const char* env = nullptr;
    uint64_t from = 0;
    uint64_t count = 0;
    bool active = false;
};
struct SnapFsConfig {
    std::string str;
    uint64_t from = 0;
    int max = 8;
    bool active = false;
};
struct DumpFsConfig {
    std::string str;
    uint64_t from = 0;
    bool any = false;
    bool active = false;
};

static bool s_draw_env_initialized = false;
static SnapFsBeforeConfig s_snap_fs_before;
static int s_snap_fs_before_taken = 0;
static const char* s_dump_draw_textures_env = nullptr;
static int s_dump_draw_textures_done = 0;
static bool s_dump_draw_textures_said = false;
static bool s_targets_memcmp = false;
static int s_keep_hud_alpha = 0;
static bool s_prim_restart_on = true;
static bool s_uw_cam_patch = true;
static bool s_uw_ui_learn = false;
static UwTraceConfig s_uw_trace;
static int s_exp3d = 0;
static SnapFsConfig s_snap_fs;
static int s_snap_fs_count = 0;
static uint64_t s_dump_target = 0;
static DumpFsConfig s_dump_fs;

// Runtime snapshot arming: a file named snap_now in the data folder resets the NX_SNAP_FS budget and
// starts capturing at the next draw. Lets a test arm intermediate-target snapshots only once white is seen.
// A file named tex_dump holding a 16-hex fragment shader hash dumps every texture the next draw with that
// shader samples (frames/00000_d00000NN.raw); used to read small parameter textures (e.g. the 1x1 R32F
// brightness constant the bloom combine samples).
static bool s_tex_dump_armed = false;
static std::string s_tex_dump_fs;
static void snap_arm_from_file() {
    if (!plat::kDiagnostics) return;
    static uint64_t next_check = 0;
    const uint64_t f = g_frame.load(std::memory_order_relaxed);
    if (f < next_check) return;
    next_check = f + 15;
    std::string path = plat::data_root() + "/snap_now";
    if (FILE* file = plat::fopen_utf8(path, "rb")) {
        std::fclose(file);
        std::remove(path.c_str());
        s_snap_fs.from = g_stats.done + 1;
        s_snap_fs_count = 0;
        if (s_snap_fs.max <= 0) s_snap_fs.max = 8;
        log("snap_now: armed from draw %llu (max %d)", (unsigned long long)s_snap_fs.from, s_snap_fs.max);
    }
    path = plat::data_root() + "/tex_dump";
    if (FILE* file = plat::fopen_utf8(path, "rb")) {
        char buf[64] = {};
        size_t n = std::fread(buf, 1, sizeof buf - 1, file);
        std::fclose(file);
        std::remove(path.c_str());
        if (n >= 16) {
            s_tex_dump_fs.assign(buf, 16);
            s_tex_dump_armed = true;
            log("tex_dump: armed for fs %s", s_tex_dump_fs.c_str());
        }
    }
}

void init_draw_env_once() {
    if (__builtin_expect(s_draw_env_initialized, 1)) return;
    s_draw_env_initialized = true;
    if (const char* e = std::getenv("NX_SNAP_FS_BEFORE"); e && e[0]) {
        s_snap_fs_before.str = e;
        size_t at = s_snap_fs_before.str.find('@');
        s_snap_fs_before.from = (at != std::string::npos) ? std::strtoull(s_snap_fs_before.str.c_str() + at + 1, nullptr, 10) : 0;
        s_snap_fs_before.active = true;
    }
    s_dump_draw_textures_env = std::getenv("NX_DUMP_DRAW_TEXTURES");
    s_targets_memcmp = std::getenv("NX_TARGETS_MEMCMP") != nullptr;
    if (const char* keep_env = std::getenv("NX_HUD_KEEP_ALPHA")) {
        s_keep_hud_alpha = keep_env[0] == '1' ? 1 : keep_env[0] == 'a' ? 2 : 0;
    } else {
        s_keep_hud_alpha = 0;
    }
    s_prim_restart_on = !(std::getenv("NX_PRIM_RESTART") && std::getenv("NX_PRIM_RESTART")[0] == '0');
    s_uw_cam_patch = !(std::getenv("NX_UW_CAMERA") && std::getenv("NX_UW_CAMERA")[0] == '0');
    if (const char* e = std::getenv("NX_UW_UI")) {
        s_uw_ui_learn = std::strcmp(e, "learn") == 0;
    }
    s_uw_trace.env = std::getenv("NX_UW_TRACE");
    if (s_uw_trace.env && std::sscanf(s_uw_trace.env, "%lu:%lu", &s_uw_trace.from, &s_uw_trace.count) == 2) {
        s_uw_trace.active = true;
    }
    if (const char* e = std::getenv("NX_EXP_3D")) {
        s_exp3d = std::strcmp(e, "scissor") == 0 ? 1 : std::strcmp(e, "tri") == 0 ? 2 : std::strcmp(e, "small") == 0 ? 3 : 0;
    }
    if (const char* e = std::getenv("NX_SNAP_FS"); e && e[0]) {
        s_snap_fs.str = e;
        size_t at = s_snap_fs.str.find('@');
        s_snap_fs.from = (at != std::string::npos) ? std::strtoull(s_snap_fs.str.c_str() + at + 1, nullptr, 10) : 0;
        const char* me = std::getenv("NX_SNAP_FS_MAX");
        s_snap_fs.max = me ? std::atoi(me) : 8;
        s_snap_fs.active = true;
    }
    if (const char* e = std::getenv("NX_DUMP_ON_TARGET")) {
        s_dump_target = std::strtoull(e, nullptr, 16);
    }
    if (const char* e = std::getenv("NX_DUMP_ON_FS"); e && e[0]) {
        s_dump_fs.str = e;
        const char* fe = std::getenv("NX_DUMP_FROM");
        s_dump_fs.from = fe ? std::strtoull(fe, nullptr, 10) : 0;
        s_dump_fs.any = std::getenv("NX_DUMP_ANY") != nullptr;
        s_dump_fs.active = true;
    }
}

// Replay state cached for draw() (under gpu_lock())
static uint64_t s_cached_pv = UINT64_MAX, s_cached_pf = UINT64_MAX;
static std::vector<const ShaderInfo*> s_combined_shaders;
static const std::vector<const ShaderInfo*>* s_cached_shaders = nullptr;
static const ShaderInfo* s_cached_vs = nullptr;
static const ShaderInfo* s_cached_fs = nullptr;
static const ProgramLayout* s_cached_layout = nullptr;
static std::vector<const ShaderInfo*> s_swapped_shaders;

static uint64_t s_cached_target_c0 = UINT64_MAX, s_cached_target_depth = UINT64_MAX;
static uint32_t s_cached_target_color_count = UINT32_MAX;
static bool s_cached_uw_wide = false;
static bool s_cached_hud_target = false;
static bool s_cached_shadow_target = false;
static bool s_cached_low_3d_target = false;
static bool s_cached_c0_is_1280_bgra8 = false;
static bool s_cached_c0_is_bgra8_rt = false;
static bool s_cached_c0_is_rgba8_screen_ui = false;
static VkFormat s_cached_color_formats[8] = {};
static uint32_t s_cached_ufloat_colors = 0;
static VkFormat s_cached_depth_format = VK_FORMAT_UNDEFINED;
static uint64_t s_cached_formats_hash = 0;
static Targets s_cached_format_targets{};
static bool s_cached_formats_valid = false;
static bool s_pass_fresh_bake = false;

struct ProgPairCacheSlot {
    uint64_t pv = UINT64_MAX, pf = UINT64_MAX;
    uint64_t prog_gen = 0;
    std::vector<const ShaderInfo*> shaders;
    const ShaderInfo* vs = nullptr;
    const ShaderInfo* fs = nullptr;
    const ProgramLayout* layout = nullptr;
};
constexpr size_t kProgPairBuckets = 256;
static ProgPairCacheSlot s_prog_pair_cache[kProgPairBuckets][2];
static uint32_t s_pass_targets_ver = 0;
static uint32_t s_format_targets_ver = 0;
struct MruEntry {
    PipelineKey key;
    VkPipelineLayout layout;
    VkPipeline pipeline;
};
static constexpr size_t kMruSize = 8;
static MruEntry s_mru_cache[kMruSize]{};
static uint8_t s_mru_order[kMruSize] = {0, 1, 2, 3, 4, 5, 6, 7};
static size_t s_mru_count = 0;

bool live_ui_draw(const Targets& t) {
    if (t.color_count && t.colors[0] == s_cached_target_c0) {
        return s_cached_c0_is_1280_bgra8 && t.depth && g_state.depth.depth_test;
    }
    const Texture* t0 = t.color_count && t.colors[0] ? get<Texture>(t.colors[0]) : nullptr;
    return t0 && t0->width >= 1280 && t0->format == 0x25 && t.depth && g_state.depth.depth_test;
}

inline bool effective_primitive_restart(uint32_t mode, bool indexed) {
    const bool strip = mode == 3 || mode == 5 || mode == 6, list = mode == 0 || mode == 1 || mode == 4;
    return s_prim_restart_on && indexed && g_state.restart && (strip || (list && vk_list_restart()));
}

inline void effective_draw_state_overrides(const Targets& t, bool tex_empty, bool solid_ui_quad, BlendTarget (&out_blend)[8],
                                           ChannelMaskInfo& out_mask, DepthStencilInfo& out_depth) {
    std::copy_n(g_state.blend, 8, out_blend);
    out_mask = g_state.mask;
    for (uint32_t k = 0; k < 8; k++) out_mask.mask[k] &= 0xF;
    out_depth = g_state.depth;
    const bool ui = live_ui_draw(t);
    // Solid menu tints use straight RGB. Squaring source alpha leaves an opaque
    // background at 202/255 (Equip) or 197/255 (Assist). The HUD compositor then
    // darkens it except where a later mask clears alpha. Keep mask blends intact.
    if (solid_ui_quad && g_state.color.blend_enable[0] && out_mask.mask[0] == 0xf) {
        auto& b = out_blend[0];
        if (b.src_rgb == 5 && b.dst_rgb == 6 && b.src_a == 5 && b.dst_a == 6 && b.eq_rgb == 1 && b.eq_a == 1)
            b.src_a = 2;  // ONE: As + Ad * (1 - As)
    }
    if (ui && out_depth.depth_func == 3 && !out_depth.depth_write) out_depth.depth_func = 0x83;
    if (s_keep_hud_alpha && g_state.color.blend_enable[0] && (out_mask.mask[0] & 0xF) == 0xF && ui &&
        (s_keep_hud_alpha == 2 || !tex_empty)) {
        const BlendTarget& b = out_blend[0];
        if (b.src_rgb == 5 && b.dst_rgb == 6 && b.src_a == 5 && b.dst_a == 6 && b.eq_rgb <= 1 && b.eq_a <= 1)
            out_mask.mask[0] &= 7;
    }
    if (const uint32_t live = live_flags(); live && ui) {
        if (live & kLiveUiAlways) out_depth.depth_func = 8;  // NVN ALWAYS
        if (live & kLiveUiNoWrite) out_depth.depth_write = 0;
        if (live & kLiveUiRgb) out_mask.mask[0] &= 7;
        BlendTarget& b = out_blend[0];
        if (g_state.color.blend_enable[0] && b.src_rgb == 5 && b.dst_rgb == 6 && b.src_a == 5 && b.dst_a == 6) {
            if (live & kLiveUiAmax) b.eq_a = 5;  // NVN MAX
            if (live & kLiveUiAone) b.src_a = 2;  // NVN ONE
        }
    }
}

void wall_pass_draw(const Targets& t, const ShaderInfo* vs, const ShaderInfo* fs, bool tex_empty, bool solid_ui_quad) {
    WallFrame& f = g_wall->f;
    WallPass& p = f.passes[f.active];
    BlendTarget blend[8]{};
    ChannelMaskInfo mask{};
    DepthStencilInfo depth{};
    effective_draw_state_overrides(t, tex_empty, solid_ui_quad, blend, mask, depth);
    WallDraw& last = p.last;
    last.id = g_stats.done;
    last.mask = 0;
    for (unsigned k = 0; k < t.color_count && k < 2; ++k) {
        if (!p.c[k].image) continue;
        last.mask |= unsigned(mask.mask[k] & 15) << (k * 4);
        p.writes[k] += (mask.mask[k] & 7) != 0;
    }
    p.mask |= last.mask;
    auto save_hash = [](char* dst, const ShaderInfo* shader) {
        const size_t n = shader ? std::min<size_t>(16, shader->hash.size()) : 0;
        if (n) std::memcpy(dst, shader->hash.data(), n);
        dst[n] = 0;
    };
    save_hash(last.vs, vs);
    save_hash(last.fs, fs);
    if (!p.first.id) p.first = last;
    if (wall_grid_enabled() && (f.active == 1 || f.active == 2)) {
        bool z = false, geometry = false, light = false;
        for (const ResolvedTexture& r : g_textures.active_resolved()) {
            if (!r.texture) continue;
            const GpuImage* img = r.gpu_image ? r.gpu_image : image_of(r.texture);
            if (!img) continue;
            auto bound = [&](const WallAttachment& a) { return r.texture == a.guest && img->image == a.image; };
            z |= bound(f.passes[0].depth);
            geometry |= bound(f.passes[0].c[0]);
            light |= bound(f.passes[1].c[0]);
        }
        if (f.active == 1 && fs) {
            f.lights[0] += fs->hash == "40869c9ceff9e22a";
            f.lights[1] += fs->hash == "608c8d3818e4b8ea";
            f.inputs += z && geometry;
        } else if (f.active == 2) f.consumers += light;
    }
    if (!f.p0_draw && fs && fs->hash == "fef2cf95ece8b8a2" && (p.slots & 1) && p.c[0].nvn == 0x3d &&
        p.depth.nvn == 0x36 && depth.depth_test && !depth.depth_write && !g_state.color.blend_enable[0]) {
        f.p0_draw = g_stats.done;
        f.p0_pass = p.serial;
        f.p0_first = !g_pass_draws && p.c[0].load == 'L';
        f.world = p.c[0].guest;
        f.image = p.c[0].image;
    }
}

void set_dynamic(VkCommandBuffer cb, const VkViewport& vp, const VkRect2D& sc, const Targets& t, uint32_t mode,
                 bool indexed, bool tex_empty, bool solid_ui_quad) {
    Bound& b = g_bound;
    const State& s = g_state;
    const DynamicStateCaps& dc = vk_dynamic_caps();
    const uint32_t cnt = std::min<uint32_t>(t.color_count, 8);
    const bool ui_draw = live_ui_draw(t);
    bool all = !b.has_dynamic;
    if (!all && !render_live_flags() && !s_keep_hud_alpha && !s_exp3d &&
        b.dynamic_version == replay::g_dynamic_state_version &&
        b.last_mode == mode && b.last_indexed == indexed && b.last_tex_empty == tex_empty &&
        b.last_ui_draw == ui_draw &&
        b.last_depth_format == s_cached_depth_format && b.last_color_count == cnt &&
        b.last_ufloat_colors == s_cached_ufloat_colors &&
        same_bytes(b.viewport, vp) && same_bytes(b.scissor, sc)) {
        return;
    }
    b.has_dynamic = true;
    b.dynamic_version = replay::g_dynamic_state_version;
    b.last_mode = mode;
    b.last_indexed = indexed;
    b.last_tex_empty = tex_empty;
    b.last_ui_draw = ui_draw;
    b.last_uw_wide = g_uw_wide;
    b.last_hud_target = g_hud_target;
    b.last_shadow_target = g_shadow_target;
    b.last_low_3d_target = g_low_3d_target;
    b.last_depth_format = s_cached_depth_format;
    b.last_color_count = cnt;
    b.last_ufloat_colors = s_cached_ufloat_colors;
    b.last_pass_extent = g_pass_extent;
    auto differs = [&](bool d) { return (all || d) ? (g_state_set++, true) : (g_state_kept++, false); };

    if (differs(!same_bytes(b.viewport, vp))) p_vkCmdSetViewport(cb, 0, 1, &vp), b.viewport = vp;
    if (differs(!same_bytes(b.scissor, sc))) p_vkCmdSetScissor(cb, 0, 1, &sc), b.scissor = sc;
    if (differs(std::memcmp(b.blend, s.blend_color, sizeof b.blend) != 0))
        p_vkCmdSetBlendConstants(cb, s.blend_color), std::memcpy(b.blend, s.blend_color, sizeof b.blend);
    uint32_t stencil[6] = {s.stencil_ref[0],          s.stencil_ref[1],
                           s.stencil_compare_mask[0], s.stencil_compare_mask[1],
                           s.stencil_write_mask[0],   s.stencil_write_mask[1]};
    if (differs(std::memcmp(b.stencil, stencil, sizeof stencil) != 0))
        stencil_dynamic(cb), std::memcpy(b.stencil, stencil, sizeof stencil);

    const DepthStencilInfo& ds = s.depth;
    DepthStencilInfo eff_depth = ds;
    BlendTarget eff_blend[8];
    ChannelMaskInfo eff_mask;
    const bool need_blend_override = (cnt > 0 && (dc.color_blend_equation || dc.color_write_mask));
    if (need_blend_override) {
        effective_draw_state_overrides(t, tex_empty, solid_ui_quad, eff_blend, eff_mask, eff_depth);
    } else if (live_ui_draw(t)) {
        if (eff_depth.depth_func == 3 && !eff_depth.depth_write) eff_depth.depth_func = 0x83;
        if (const uint32_t live = live_flags()) {
            if (live & kLiveUiAlways) eff_depth.depth_func = 8;
            if (live & kLiveUiNoWrite) eff_depth.depth_write = 0;
        }
    }

    uint32_t bias[4];
    std::memcpy(bias + 0, &s.bias_factor, 4);
    std::memcpy(bias + 1, &s.bias_units, 4);
    std::memcpy(bias + 2, &s.bias_clamp, 4);
    bool slack = eff_depth.depth_test && equal_slack_pass(eff_depth);
    bias[3] = slack;
    if (differs(std::memcmp(b.bias, bias, sizeof bias) != 0))
        depth_bias_dynamic(cb, slack), std::memcpy(b.bias, bias, sizeof bias);  // (nvn_raster.cpp)

    if (dc.cull_mode) {
        const VkCullModeFlags cm = vk_cull(s.polygon.cull);
        if (differs(b.cull_mode != cm)) dc.set_cull_mode(cb, cm), b.cull_mode = cm;
    }
    if (dc.front_face) {
        const VkFrontFace ff = vk_front_face(s.polygon.front);
        if (differs(b.front_face != ff)) dc.set_front_face(cb, ff), b.front_face = ff;
    }
    if (dc.primitive_topology) {
        const VkPrimitiveTopology top = vk_topology(mode);
        if (differs(b.topology != top)) dc.set_primitive_topology(cb, top), b.topology = top;
    }
    const bool has_depth = s_cached_depth_format != VK_FORMAT_UNDEFINED;
    if (dc.depth_test_enable) {
        const VkBool32 dt = (has_depth && eff_depth.depth_test) ? VK_TRUE : VK_FALSE;
        if (differs(b.depth_test != dt)) dc.set_depth_test_enable(cb, dt), b.depth_test = dt;
    }
    if (dc.depth_write_enable) {
        const VkBool32 dw = (has_depth && eff_depth.depth_write) ? VK_TRUE : VK_FALSE;
        if (differs(b.depth_write != dw)) dc.set_depth_write_enable(cb, dw), b.depth_write = dw;
    }
    if (dc.depth_compare_op) {
        const VkCompareOp op = effective_depth_compare_op(eff_depth);
        if (differs(b.depth_compare != op)) dc.set_depth_compare_op(cb, op), b.depth_compare = op;
    }
    if (dc.stencil_test_enable) {
        const VkBool32 st = (has_depth && eff_depth.stencil_test && !no_stencil_flag()) ? VK_TRUE : VK_FALSE;
        if (differs(b.stencil_test != st)) dc.set_stencil_test_enable(cb, st), b.stencil_test = st;
    }
    if (dc.stencil_op) {
        VkStencilOpState faces[2];
        effective_stencil_ops(eff_depth, s.polygon.cull, faces);
        auto same_op = [](const VkStencilOpState& x, const VkStencilOpState& y) {
            return x.failOp == y.failOp && x.passOp == y.passOp && x.depthFailOp == y.depthFailOp &&
                   x.compareOp == y.compareOp;
        };
        if (differs(!same_op(b.stencil_ops[0], faces[0]) || !same_op(b.stencil_ops[1], faces[1]))) {
            if (same_op(faces[0], faces[1])) {
                dc.set_stencil_op(cb, VK_STENCIL_FACE_FRONT_AND_BACK, faces[0].failOp, faces[0].passOp,
                                  faces[0].depthFailOp, faces[0].compareOp);
            } else {
                dc.set_stencil_op(cb, VK_STENCIL_FACE_FRONT_BIT, faces[0].failOp, faces[0].passOp,
                                  faces[0].depthFailOp, faces[0].compareOp);
                dc.set_stencil_op(cb, VK_STENCIL_FACE_BACK_BIT, faces[1].failOp, faces[1].passOp,
                                  faces[1].depthFailOp, faces[1].compareOp);
            }
            b.stencil_ops[0] = faces[0];
            b.stencil_ops[1] = faces[1];
        }
    }
    if (dc.depth_bias_enable) {
        const VkBool32 dbe = effective_depth_bias_enable(s.polygon, eff_depth) ? VK_TRUE : VK_FALSE;
        if (differs(b.depth_bias_enable != dbe)) dc.set_depth_bias_enable(cb, dbe), b.depth_bias_enable = dbe;
    }
    if (dc.primitive_restart_enable) {
        const VkBool32 pre = effective_primitive_restart(mode, indexed) ? VK_TRUE : VK_FALSE;
        if (differs(b.primitive_restart != pre)) dc.set_primitive_restart_enable(cb, pre), b.primitive_restart = pre;
    }
    if (dc.rasterizer_discard_enable) {
        if (differs(b.rasterizer_discard != VK_FALSE))
            dc.set_rasterizer_discard_enable(cb, VK_FALSE), b.rasterizer_discard = VK_FALSE;
    }
    if (dc.polygon_mode) {
        const uint32_t pm_raw = (!vk_features().fillModeNonSolid && s.polygon.mode != 2) ? 2u : s.polygon.mode;
        const VkPolygonMode pm = vk_polygon_mode(pm_raw);
        if (differs(b.polygon_mode != pm)) dc.set_polygon_mode(cb, pm), b.polygon_mode = pm;
    }
    if (dc.depth_clamp_enable) {
        const VkBool32 dclamp = (s.depth_clamp && vk_features().depthClamp) ? VK_TRUE : VK_FALSE;
        if (differs(b.depth_clamp_enable != dclamp)) dc.set_depth_clamp_enable(cb, dclamp), b.depth_clamp_enable = dclamp;
    }
    if (dc.alpha_to_coverage_enable) {
        const VkBool32 a2c = (s.alpha_to_coverage && !no_a2c_flag()) ? VK_TRUE : VK_FALSE;
        if (differs(b.alpha_to_coverage_enable != a2c))
            dc.set_alpha_to_coverage_enable(cb, a2c), b.alpha_to_coverage_enable = a2c;
    }
    if (cnt > 0) {
        if (dc.color_blend_enable) {
            VkBool32 en[8];
            for (uint32_t k = 0; k < cnt; k++) en[k] = s.color.blend_enable[k] ? VK_TRUE : VK_FALSE;
            if (differs(b.blend_enable_count != cnt || std::memcmp(b.blend_enable, en, cnt * sizeof(VkBool32)) != 0)) {
                dc.set_color_blend_enable(cb, 0, cnt, en);
                std::memcpy(b.blend_enable, en, cnt * sizeof(VkBool32));
                b.blend_enable_count = cnt;
            }
        }
        if (dc.color_blend_equation) {
            VkColorBlendEquationEXT eq[8];
            bool changed = (b.blend_eq_count != cnt);
            for (uint32_t k = 0; k < cnt; k++) {
                const bool ufloat = (s_cached_ufloat_colors >> k & 1) && !ufloat_raw();
                eq[k] = vk_blend_equation(eff_blend[k], ufloat);
                if (!changed) {
                    const VkColorBlendEquationEXT& prev = b.blend_eq[k];
                    changed = prev.srcColorBlendFactor != eq[k].srcColorBlendFactor ||
                              prev.dstColorBlendFactor != eq[k].dstColorBlendFactor ||
                              prev.colorBlendOp != eq[k].colorBlendOp ||
                              prev.srcAlphaBlendFactor != eq[k].srcAlphaBlendFactor ||
                              prev.dstAlphaBlendFactor != eq[k].dstAlphaBlendFactor ||
                              prev.alphaBlendOp != eq[k].alphaBlendOp;
                }
            }
            if (differs(changed)) {
                dc.set_color_blend_equation(cb, 0, cnt, eq);
                std::memcpy(b.blend_eq, eq, cnt * sizeof(VkColorBlendEquationEXT));
                b.blend_eq_count = cnt;
            }
        }
        if (dc.color_write_mask) {
            VkColorComponentFlags masks[8];
            for (uint32_t k = 0; k < cnt; k++) masks[k] = eff_mask.mask[k] & 0xF;
            if (differs(b.write_mask_count != cnt ||
                        std::memcmp(b.write_mask, masks, cnt * sizeof(VkColorComponentFlags)) != 0)) {
                dc.set_color_write_mask(cb, 0, cnt, masks);
                std::memcpy(b.write_mask, masks, cnt * sizeof(VkColorComponentFlags));
                b.write_mask_count = cnt;
            }
        }
    }
}

// Determines which color attachments (bitmask 0..7) are guaranteed to be 100% overwritten by the first draw of a new
// render pass so Mali TBDR can use VK_ATTACHMENT_LOAD_OP_DONT_CARE instead of loading stale pixels from LPDDR.
uint32_t compute_dont_care_color_mask(const Targets& tt, const ShaderInfo* vs, const ShaderInfo* fs,
                                      uint32_t mode, bool indexed, const Cmd& c, bool fxaa_depth = false) {
    static const bool s_no_dont_care = std::getenv("NX_NO_DONT_CARE_LOAD") != nullptr;
    if (s_no_dont_care || !vs || !fs || fs->refl.uses_discard || !tt.color_count || tt.color_count > 8) return 0;
    if ((g_state.depth.depth_test && !fxaa_depth) || g_state.depth.stencil_test || g_state.alpha_to_coverage || g_state.cond_on || s_exp3d)
        return 0;
    if (g_state.color.alpha_test != 0 && g_state.color.alpha_test != 8) return 0;  // NVN_ALPHA_FUNC_ALWAYS = 8
    if (vk_features().fillModeNonSolid && g_state.polygon.mode < 2) return 0;      // must be FILL
    if (g_state.polygon.cull == 3) return 0;                                       // FRONT_AND_BACK culls everything
    if (mode != 4 && mode != 5 && mode != 6 && mode != 7) return 0;                // TRIANGLES/STRIP/FAN/QUADS
    const uint32_t vcount = uint32_t(indexed ? c.i[0] : c.i[1]);
    if (vcount != 3 && vcount != 4 && vcount != 6) return 0;

    VkExtent2D extent{UINT32_MAX, UINT32_MAX};
    GpuImage* imgs[8] = {};
    VkFormat fmts[8] = {};
    for (uint32_t k = 0; k < tt.color_count; k++) {
        GpuImage* img = tt.colors[k] ? image_of(tt.colors[k]) : nullptr;
        imgs[k] = img;
        if (!img) continue;
        const uint32_t level = std::min<uint32_t>(tt.views.level[k], img->levels - 1);
        fmts[k] = view_format(*img, tt.views.format[k]);
        extent = {std::min(extent.width, std::max(1u, img->width >> level)),
                  std::min(extent.height, std::max(1u, img->height >> level))};
    }
    if (GpuImage* dimg = tt.depth ? image_of(tt.depth) : nullptr; dimg && dimg->aspect != VK_IMAGE_ASPECT_COLOR_BIT) {
        const uint32_t level = std::min<uint32_t>(tt.views.level[8], dimg->levels - 1);
        extent = {std::min(extent.width, std::max(1u, dimg->width >> level)),
                  std::min(extent.height, std::max(1u, dimg->height >> level))};
    }
    if (extent.width == UINT32_MAX || extent.width == 0 || extent.height == 0) return 0;

    const bool window_only = (tt.color_count == 1 && !tt.depth && imgs[0] && imgs[0]->is_window_target);
    bool fullscreen_geom = fs->is_known_fullscreen_fs || vs->refl.inputs.empty() || (fs->is_copy_fs && window_only);
    if (!fullscreen_geom && fs->is_copy_fs && vs->is_passthrough_vs &&
        !g_state.attribs.empty() && !g_state.streams.empty()) {
        const VertexAttrib& va = g_state.attribs[0];
        const VkFormat vf = vk_vertex_format(va.format);
        const bool is_f32_xy = (vf == VK_FORMAT_R32G32_SFLOAT || vf == VK_FORMAT_R32G32B32_SFLOAT ||
                                vf == VK_FORMAT_R32G32B32A32_SFLOAT);
        if (is_f32_xy && va.stream < g_state.streams.size() && va.stream < 16) {
            const Range& vb = g_state.vertex_buffers[va.stream];
            const uint32_t stride = g_state.streams[va.stream].stride;
            const uint8_t* base = vb.address ? guest_bytes(vb.address) : nullptr;
            const uint8_t* ib = indexed ? guest_bytes(c.a[0]) : nullptr;
            const uint32_t isz = indexed ? index_size(c.mask) : 0;
            if (base && (!indexed || ib)) {
                float min_x = 1e30f, max_x = -1e30f, min_y = 1e30f, max_y = -1e30f;
                bool ok = true;
                for (uint32_t k = 0; k < vcount; k++) {
                    uint32_t vi = 0;
                    if (indexed) {
                        std::memcpy(&vi, ib + uint64_t(k) * isz, isz);
                        vi = uint32_t(int32_t(vi) + c.i[1]);
                    } else {
                        vi = uint32_t(c.i[0] + int32_t(k));
                    }
                    const uint64_t off = uint64_t(vi) * stride + va.offset;
                    if (off + 8 > vb.size) {
                        ok = false;
                        break;
                    }
                    float xy[2];
                    std::memcpy(xy, base + off, 8);
                    min_x = std::min(min_x, xy[0]), max_x = std::max(max_x, xy[0]);
                    min_y = std::min(min_y, xy[1]), max_y = std::max(max_y, xy[1]);
                }
                if (ok && min_x <= -0.999f && max_x >= 0.999f && min_y <= -0.999f && max_y >= 0.999f)
                    fullscreen_geom = true;
            }
        }
    }
    if (!fullscreen_geom) return 0;

    float vp_x = 0.0f, vp_y = 0.0f, vp_w = float(extent.width), vp_h = float(extent.height);
    if (g_state.has_viewport) {
        vp_x = float(g_state.viewport[0]), vp_y = float(g_state.viewport[1]);
        vp_w = float(g_state.viewport[2]), vp_h = float(g_state.viewport[3]);
        if (g_uw_wide) {
            int32_t x = int32_t(vp_x), w = int32_t(vp_w);
            uw_span(x, w, (g_hud_target || g_low_3d_target) ? UINT32_MAX : extent.width);
            vp_x = float(x), vp_w = float(w);
        }
        if (g_hud_target) {
            const float k = hud_scale();
            vp_x *= k, vp_y *= k, vp_w *= k, vp_h *= k;
        }
        if (g_low_3d_target) {
            const float k = low_3d_scale();
            vp_x *= k, vp_y *= k, vp_w *= k, vp_h *= k;
        }
    }
    int64_t sc_x = 0, sc_y = 0, sc_w = extent.width, sc_h = extent.height;
    if (g_state.has_scissor) {
        sc_x = std::max(0, g_state.scissor[0]);
        sc_y = std::max(0, g_state.scissor[1]);
        sc_w = std::max(0, g_state.scissor[2]);
        sc_h = std::max(0, g_state.scissor[3]);
        if (g_uw_wide) {
            int32_t x = int32_t(sc_x), w = int32_t(sc_w);
            uw_span(x, w, (g_hud_target || g_low_3d_target) ? UINT32_MAX : extent.width);
            sc_x = x, sc_w = w;
        }
        if (g_hud_target) {
            const int32_t x0 = hud_up(sc_x), y0 = hud_up(sc_y);
            const int64_t x1 = std::min<int64_t>(hud_up_end(sc_x + sc_w), extent.width);
            const int64_t y1 = std::min<int64_t>(hud_up_end(sc_y + sc_h), extent.height);
            sc_x = x0, sc_y = y0, sc_w = std::max<int64_t>(0, x1 - x0), sc_h = std::max<int64_t>(0, y1 - y0);
        }
        if (g_low_3d_target) {
            const int32_t x0 = low_3d_down(sc_x), y0 = low_3d_down(sc_y);
            const int64_t x1 = std::min<int64_t>(low_3d_down_end(sc_x + sc_w), extent.width);
            const int64_t y1 = std::min<int64_t>(low_3d_down_end(sc_y + sc_h), extent.height);
            sc_x = x0, sc_y = y0, sc_w = std::max<int64_t>(1, x1 - x0), sc_h = std::max<int64_t>(1, y1 - y0);
        }
    }
    int64_t cov_x = 0, cov_y = 0, cov_w = extent.width, cov_h = extent.height;
    if (window_only && imgs[0]->present_crop_w > 0 && imgs[0]->present_crop_h > 0) {
        cov_x = imgs[0]->present_crop_x;
        cov_y = imgs[0]->present_crop_y;
        cov_w = imgs[0]->present_crop_w;
        cov_h = imgs[0]->present_crop_h;
    }
    const bool vp_covers = vp_x <= float(cov_x) + 0.01f && vp_y <= float(cov_y) + 0.01f &&
                           vp_x + vp_w >= float(cov_x + cov_w) - 0.01f &&
                           vp_y + vp_h >= float(cov_y + cov_h) - 0.01f;
    const bool sc_covers = sc_x <= cov_x && sc_y <= cov_y &&
                           sc_x + sc_w >= cov_x + cov_w && sc_y + sc_h >= cov_y + cov_h;
    if (!vp_covers || !sc_covers) return 0;

    auto format_channels_mask = [](VkFormat f) -> uint8_t {
        switch (f) {
        case VK_FORMAT_R8_UNORM: case VK_FORMAT_R8_SNORM: case VK_FORMAT_R8_UINT: case VK_FORMAT_R8_SINT:
        case VK_FORMAT_R16_UNORM: case VK_FORMAT_R16_SNORM: case VK_FORMAT_R16_SFLOAT:
        case VK_FORMAT_R16_UINT: case VK_FORMAT_R16_SINT:
        case VK_FORMAT_R32_SFLOAT: case VK_FORMAT_R32_UINT: case VK_FORMAT_R32_SINT:
            return 0x1;
        case VK_FORMAT_R8G8_UNORM: case VK_FORMAT_R8G8_SNORM: case VK_FORMAT_R16G16_SFLOAT:
        case VK_FORMAT_R16G16_UNORM: case VK_FORMAT_R32G32_SFLOAT:
            return 0x3;
        case VK_FORMAT_B10G11R11_UFLOAT_PACK32:
            return 0x7;
        default:
            return 0xF;
        }
    };
    uint32_t dc_mask = 0;
    for (uint32_t k = 0; k < tt.color_count; k++) {
        if (!imgs[k]) continue;
        if (g_state.color.blend_enable[k]) continue;
        if (!(fs->refl.output_mask >> k & 1)) continue;
        const uint8_t req = format_channels_mask(fmts[k]);
        if ((g_state.mask.mask[k] & req) != req) continue;
        dc_mask |= 1u << k;
    }
    return dc_mask;
}

bool draw(VkCommandBuffer cb, const Targets& t, uint32_t mode, bool indexed, const Cmd& c) {
    const uint64_t t_draw0 = draw_fast_ticks();
    g_stats.total++;
    cdiag::combine_end();  // a previous draw's combine state must not leak into a non-combine draw (nvn_cdiag.h)
    // (The NX_CAM_YAW_UNIFORM experiment that rotated the view matrix here is gone: the uniform buffer is reused
    // across draws, so rotating it in place accumulated every draw and made the picture flicker. A relative rotation
    // can never work on a shared buffer -- the write has to be absolute, from the game's own matrix, or not at all.)
    auto skip_draw = [&]() -> bool {
        g_draw_prof.occl_skip += draw_fast_ticks() - t_draw0;
        return false;
    };
    if (g_state.rasterizer_discard) return skip_draw();  // nothing reaches the targets
    // A draw hidden by CPU occlusion culling still marks its textures as sampled (gather_textures below): kept
    // textures nothing sampled for 2 s are released and their slots sample the dummy (black buildings when they
    // came back into view). Everything else about the draw is skipped.
    bool hidden_touch = false;
    if (!g_state.render_enable) {
        if (!occlusion_cpu_culling()) return skip_draw();
        hidden_touch = true;
    }
    if (occlusion_object_skipped() && !g_state.depth.depth_write && !g_state.depth.stencil_test) {
        bool writes_color = false;
        for (uint32_t k = 0; k < t.color_count; k++) {
            if (t.colors[k] && (g_state.mask.mask[k] & 0xF)) {
                writes_color = true;
                break;
            }
        }
        if (!writes_color) return skip_draw();
    }
    if (shadow_draw_skipped(t)) return skip_draw();
    if (bloom_draw_skipped(t)) return skip_draw();

    const uint64_t cur_pv = g_state.stage_programs[0];
    const uint64_t cur_pf = g_state.stage_programs[1];
    const uint64_t cur_pgen = program_generation();
    static uint64_t s_cached_pgen = 0;
    const std::vector<const ShaderInfo*>* shaders = nullptr;
    const ShaderInfo* vs = nullptr;
    const ShaderInfo* fs = nullptr;
    const ProgramLayout* layout_ptr = nullptr;

    if (cur_pv == s_cached_pv && cur_pf == s_cached_pf && cur_pgen == s_cached_pgen && s_cached_shaders) {
        shaders = s_cached_shaders;
        vs = s_cached_vs;
        fs = s_cached_fs;
        layout_ptr = s_cached_layout;
    } else {
        const size_t pp_idx = (((cur_pv >> 4) ^ (cur_pv >> 13)) ^ ((cur_pf >> 3) ^ (cur_pf >> 11) * 0x9E3779B97F4A7C15ull)) & (kProgPairBuckets - 1);
        ProgPairCacheSlot* pp_ways = s_prog_pair_cache[pp_idx];
        ProgPairCacheSlot* hit_pp = nullptr;
        if (pp_ways[0].prog_gen == cur_pgen && pp_ways[0].pv == cur_pv && pp_ways[0].pf == cur_pf && !pp_ways[0].shaders.empty() && pp_ways[0].vs && pp_ways[0].layout) {
            hit_pp = &pp_ways[0];
        } else if (pp_ways[1].prog_gen == cur_pgen && pp_ways[1].pv == cur_pv && pp_ways[1].pf == cur_pf && !pp_ways[1].shaders.empty() && pp_ways[1].vs && pp_ways[1].layout) {
            hit_pp = &pp_ways[1];
        }
        if (hit_pp) {
            if (hidden_touch) {
                touch_hidden_textures(hit_pp->shaders);
                return skip_draw();
            }
            shaders = &hit_pp->shaders;
            vs = hit_pp->vs;
            fs = hit_pp->fs;
            layout_ptr = hit_pp->layout;
            s_cached_pv = cur_pv;
            s_cached_pf = cur_pf;
            s_cached_pgen = cur_pgen;
            s_cached_shaders = shaders;
            s_cached_vs = vs;
            s_cached_fs = fs;
            s_cached_layout = layout_ptr;
        } else {
            shaders = bound_graphics_shaders(s_combined_shaders);
            if (!shaders || shaders->empty()) {
                g_stats.no_program++;
                return skip_draw();
            }
            for (const ShaderInfo* s : *shaders) {
                if (s->stage == ShaderStage::Vertex) vs = s;
                if (s->stage == ShaderStage::Fragment) fs = s;
            }
            if (!vs) {
                g_stats.no_vertex++;
                return skip_draw();
            }
            if (hidden_touch) {
                touch_hidden_textures(*shaders);
                return skip_draw();
            }
            layout_ptr = &program_layout(*shaders);
            ProgPairCacheSlot& dst_pp = (pp_ways[0].prog_gen != cur_pgen) ? pp_ways[0]
                                      : (pp_ways[1].prog_gen != cur_pgen) ? pp_ways[1]
                                                                          : pp_ways[1];
            if (&dst_pp == &pp_ways[1] && pp_ways[0].prog_gen == cur_pgen) {
                pp_ways[1] = std::move(pp_ways[0]);
            }
            ProgPairCacheSlot& pp = pp_ways[0];
            pp.pv = cur_pv;
            pp.pf = cur_pf;
            pp.prog_gen = cur_pgen;
            pp.shaders = *shaders;
            pp.vs = vs;
            pp.fs = fs;
            pp.layout = layout_ptr;
            shaders = &pp.shaders;
            s_cached_pv = cur_pv;
            s_cached_pf = cur_pf;
            s_cached_pgen = cur_pgen;
            s_cached_shaders = shaders;
            s_cached_vs = vs;
            s_cached_fs = fs;
            s_cached_layout = layout_ptr;
        }
    }
    if (hidden_touch) {
        touch_hidden_textures(*shaders);
        return skip_draw();
    }
    if (__builtin_expect(debug_shader_overrides_active(), 0)) {
        if (!debug_shader_overrides(shaders, fs, s_swapped_shaders)) return false;
    }
    // NX_DISABLE_BLOOM=1 on P5R: skip the 12x/frame L0 RGBA16F separable bloom Gaussian blur passes (bcb82de5fe6caa5d).
    // Clear each skipped target to black once after any real pass writes it so downstream combine/tonemap sees clean 0.
    if (bloom_disabled_env() && fs && fs->is_p5r_bloom_blur && !t.depth && t.colors[0]) {
        GpuImage* bimg = image_of(t.colors[0]);
        const bool original = t.color_count == 1 && bimg && bimg->width <= 480 && bimg->height <= 270;
        const bool large_size = bimg && ((bimg->width == 960 && bimg->height == 540) ||
                                         (bimg->width == 640 && bimg->height == 360));
        bool large = false;
        if (plat::kDiagnostics && large_size) {
            uint32_t mask = 0;
            for (uint32_t k = 0; k < t.color_count && k < 8; ++k)
                if (t.colors[k]) mask |= 1u << k;
            const bool enabled = (live_flags() & kLiveP5rBloom) != 0;
            large = enabled && mask == 1 && bimg->format == VK_FORMAT_R16G16B16A16_SFLOAT &&
                    bimg->layers == 1 && bimg->depth == 1 &&
                    t.views.level[0] == 0 && t.views.layer[0] == 0 &&
                    (!t.views.format[0] || view_format(*bimg, t.views.format[0]) == bimg->format);
            static unsigned reports = 0;
            static uint32_t previous = UINT32_MAX;
            const uint32_t signature = mask | (uint32_t(enabled) << 8) | (uint32_t(large) << 9);
            if (reports < 16 && signature != previous) {
                log("p5r bloom diagnostic: %ux%u slots=%u mask=%x format=%u levels=%u layers=%u view=%u/%u enabled=%u match=%u",
                    bimg->width, bimg->height, t.color_count, mask, unsigned(bimg->format), bimg->levels,
                    bimg->layers, unsigned(t.views.level[0]), unsigned(t.views.layer[0]), unsigned(enabled), unsigned(large));
                previous = signature;
                ++reports;
            }
        }
        if (bimg && bimg->format == VK_FORMAT_R16G16B16A16_SFLOAT && (original || large)) {
            if (clears_pending_image(bimg)) {
                pass_end_for_transfer(cb);
                clears_flush_image(cb, t.colors[0]);
                bimg->bloom_cleared = false;
            }
            if (!bimg->bloom_cleared || bimg->layout == VK_IMAGE_LAYOUT_UNDEFINED) {
                pass_end_for_transfer(cb);
                clear_image(cb, *bimg);
                transition(cb, *bimg, VK_IMAGE_LAYOUT_GENERAL);
                bimg->rendered = true;
                bimg->bloom_cleared = true;
            }
            g_bloom_blur_skipped++;
            return skip_draw();
        }
    }
    const ProgramLayout& layout = (shaders == s_cached_shaders) ? *layout_ptr : program_layout(*shaders);

    // NX_SNAP_FS_BEFORE=<hash>[@<first draw>]: snapshot colour target 0 before draws with that fragment shader
    // (what a feedback pass like a tonemap reads), 8 at most.
    if (__builtin_expect(s_snap_fs_before.active, 0)) {
        bool match = (fs && s_snap_fs_before.str.compare(0, 16, fs->hash) == 0) ||
                     s_snap_fs_before.str.compare(0, 16, vs->hash) == 0;
        if (match && g_stats.total >= s_snap_fs_before.from && s_snap_fs_before_taken < 8 &&
            t.color_count && t.colors[0]) {
            if (GpuImage* img = image_of(t.colors[0])) {
                s_snap_fs_before_taken++;
                draw_end_rendering(cb, 6);
                debug_snapshot(cb, *img, 0xB0000000ull + g_stats.total);
            }
        }
    }
    // Textures first: an upload or a layout change cannot happen inside the render pass.
    const uint64_t t_prog_done = draw_fast_ticks();
    g_draw_prof.prog += t_prog_done - t_draw0;
    uint32_t gathered = gather_textures(*shaders);
    // v3: the textures this draw samples (the resolved set-2 list) become draw->source edges when the draw is
    // recorded (record_draw / combine_commit lock the source version). Only in the diagnostic window, capped at 8.
    if (cdiag::on() && cdiag::in_window(replay_frame_id())) {
        cdiag::clear_draw_sources();
        const std::vector<ResolvedTexture>& resolved = g_textures.active_resolved();
        for (size_t k = 0; k < resolved.size(); k++) {
            const ResolvedTexture& r = resolved[k];
            GpuImage* simg = r.gpu_image ? r.gpu_image : (r.texture ? image_of(r.texture) : nullptr);
            if (simg) cdiag::add_draw_source(r.texture, simg, uint64_t(reinterpret_cast<uintptr_t>(simg->image)),
                                             r.view.base_level, r.view.min_layer);
        }
    }
    const uint64_t t_tex_done = draw_fast_ticks();
    g_draw_prof.tex += t_tex_done - t_prog_done;
    if (__builtin_expect(s_dump_draw_textures_env != nullptr, 0)) {   // NX_DUMP_DRAW_TEXTURES=<fs hash>@<draw>: the images the first such draw samples, snapshotted (frames/00000_c00000NN)
        if (!s_dump_draw_textures_said && fs) {
            s_dump_draw_textures_said = true;
            log("nvn: draw-textures watch %s, first fs %s total %llu", s_dump_draw_textures_env, fs->hash.c_str(),
                (unsigned long long)g_stats.total);
        }
        if (s_dump_draw_textures_done < 6 && fs &&
            std::strncmp(s_dump_draw_textures_env, fs->hash.c_str(), 16) == 0 &&
            s_dump_draw_textures_env[16] == '@' &&
            g_stats.total >= std::strtoull(s_dump_draw_textures_env + 17, nullptr, 10)) {
            const uint64_t tag = uint64_t(s_dump_draw_textures_done++) << 8;
            draw_end_rendering(cb, 6);
            for (size_t k = 0; k < g_textures.active_resolved().size(); k++) {
                const ResolvedTexture& r = g_textures.active_resolved()[k];
                GpuImage* img = r.texture ? image_of(r.texture) : nullptr;
                log("draw textures %zu: texture %llx image %p %ux%u fmt %d levels %u layers %u uploaded %d rendered %d", k,
                    (unsigned long long)r.texture, (void*)img, img ? img->width : 0, img ? img->height : 0,
                    img ? int(img->format) : 0, img ? img->levels : 0, img ? img->layers : 0, img ? int(img->uploaded) : 0,
                    img ? int(img->rendered) : 0);
                if (img)
                    for (uint32_t l = 0; l < (img->layers > 1 ? std::min(img->layers, 12u) : 1u); l++) {
                        g_snap_layer = l, g_snap_level = 0;
                        debug_snapshot(cb, *img, 0xC0000000ull + tag * 4096 + k * 16 + l);
                    }
                g_snap_layer = 0;
            }
        }
    }
    // tex_dump file: the next draw with that fragment shader snapshots each sampled texture (raw).
    if (s_tex_dump_armed && fs && fs->hash == s_tex_dump_fs) {
        s_tex_dump_armed = false;
        log("tex_dump: fs %s at draw %llu, %zu textures", fs->hash.c_str(), (unsigned long long)g_stats.done,
            g_textures.active_resolved().size());
        draw_end_rendering(cb, 6);
        for (size_t k = 0; k < g_textures.active_resolved().size(); k++) {
            const ResolvedTexture& r = g_textures.active_resolved()[k];
            GpuImage* img = r.texture ? image_of(r.texture) : nullptr;
            log("tex_dump textures %zu: texture %llx image %p %ux%u fmt %d levels %u layers %u uploaded %d rendered %d", k,
                (unsigned long long)r.texture, (void*)img, img ? img->width : 0, img ? img->height : 0,
                img ? int(img->format) : 0, img ? img->levels : 0, img ? img->layers : 0, img ? int(img->uploaded) : 0,
                img ? int(img->rendered) : 0);
            if (img) {
                if (img->width == 1 && img->height == 1 && img->format == VK_FORMAT_R32_SFLOAT) {
                    const Texture* gt = r.texture ? get<Texture>(r.texture) : nullptr;
                    const uint32_t* mw = gt && gt->memory ? reinterpret_cast<const uint32_t*>(gt->memory) : nullptr;
                    const float mv = mw ? *reinterpret_cast<const float*>(mw) : -1.0f;
                    log("tex_dump 1x1: tex %llx guest %llx %08x (%g) dirty %d texels %d uploaded %d",
                        (unsigned long long)r.texture, (unsigned long long)(gt ? gt->memory : 0),
                        mw ? *mw : 0, mv, gt ? int(gt->dirty.load()) : -1, img->texels, img->uploaded);
                }
                g_snap_layer = 0, g_snap_level = 0;
                debug_snapshot(cb, *img, 0xD0000000ull + k);
            }
        }
        for (int k = 0; k < 18; k++) {
            const Range& u = g_state.uniforms[1][k];
            if (!u.address || !u.size) continue;
            const float* f = reinterpret_cast<const float*>(guest_bytes(u.address));
            if (!f) continue;
            log("tex_dump ubo c%d @%llx %llu bytes: %g %g %g %g | %g %g %g %g | %g %g %g %g",
                k, (unsigned long long)u.address, (unsigned long long)u.size, f[0], f[1], f[2], f[3], f[4], f[5], f[6],
                f[7], f[8], f[9], f[10], f[11]);
        }
    }
    // Feedback lock & pass-continuity optimization:
    // When depth_test, depth_write, and stencil_test are all off:
    // 1. If t.depth != 0 and either dimg is sampled by this draw OR an open color-only pass
    //    is already active on the same color targets (with no pending clears on dimg),
    //    detach t.depth so we don't break the open color-only render pass.
    // 2. Conversely, if t.depth == 0 while an open render pass on the same color targets
    //    already has g_pass.depth != 0 (and g_pass.depth is not sampled by this draw and has
    //    no pending clears), inherit g_pass.depth so the open color+depth pass continues
    //    without a tile flush/reload on Mali TBDR.
    Targets detached;
    const Targets* tp = &t;
    const DepthStencilInfo& d = g_state.depth;
    if (!d.depth_test && !d.depth_write && !d.stencil_test) {
        if (t.depth != 0) {
            GpuImage* dimg = image_of(t.depth);
            bool sampled = false;
            for (const ResolvedTexture& r : g_textures.active_resolved()) {
                if (r.texture && (r.gpu_image ? r.gpu_image : image_of(r.texture)) == dimg) {
                    sampled = true;
                    break;
                }
            }
            bool keep_color_only_pass = g_rendering && g_pass.depth == 0 &&
                                        dimg && !clears_pending_image(dimg);
            if (sampled || keep_color_only_pass) {
                detached = t;
                detached.depth = 0;
                tp = &detached;
            }
        } else if (g_rendering && g_pass.depth != 0 && t.color_count == g_pass.color_count) {
            GpuImage* pimg = image_of(g_pass.depth);
            if (pimg && !clears_pending_image(pimg)) {
                bool sampled = false;
                for (const ResolvedTexture& r : g_textures.active_resolved()) {
                    if (r.texture && (r.gpu_image ? r.gpu_image : image_of(r.texture)) == pimg) {
                        sampled = true;
                        break;
                    }
                }
                if (!sampled) {
                    detached = t;
                    detached.depth = g_pass.depth;
                    detached.views.level[8] = g_pass.views.level[8];
                    detached.views.layer[8] = g_pass.views.layer[8];
                    detached.views.format[8] = g_pass.views.format[8];
                    if (targets_same(g_pass, detached)) {
                        tp = &detached;
                    }
                }
            }
        }
    }
    const Targets& tt = *tp;
    const bool wall_light_sync_draw = wall_light_sync_candidate(tt, fs);
    flush_compute_barrier(cb);
    vertex_read_barrier(cb, vs);  // G4

    uint64_t cur_c0 = t.color_count ? t.colors[0] : 0;
    if (cur_c0 != s_cached_target_c0 || t.depth != s_cached_target_depth || t.color_count != s_cached_target_color_count) {
        s_cached_target_c0 = cur_c0;
        s_cached_target_depth = t.depth;
        s_cached_target_color_count = t.color_count;
        s_cached_formats_valid = false;

        const Texture* c0_tx = cur_c0 ? get<Texture>(cur_c0) : nullptr;
        s_cached_c0_is_1280_bgra8 = c0_tx && c0_tx->width >= 1280 && c0_tx->format == 0x25;
        s_cached_c0_is_bgra8_rt = c0_tx && c0_tx->format == 0x25 && (c0_tx->flags & 8);
        s_cached_c0_is_rgba8_screen_ui =
            c0_tx && c0_tx->width >= 1280 &&
            (c0_tx->format == 0x25 || c0_tx->format == 0x37 || c0_tx->format == 0x38 ||
             c0_tx->format == 0x99 || c0_tx->format == 0x9a || c0_tx->format == 0x9b ||
             c0_tx->format == 0x9c);

        s_cached_uw_wide = false;
        if (uw_on()) {
            GpuImage* wi = cur_c0 ? image_of(cur_c0) : (t.depth ? image_of(t.depth) : nullptr);
            s_cached_uw_wide = wi && wi->uw;
        }
        GpuImage* hi = cur_c0 ? image_of(cur_c0) : (t.depth ? image_of(t.depth) : nullptr);
        s_cached_hud_target = hi && hi->hud;
        s_cached_shadow_target = depth_only(t) && t.depth && image_of(t.depth) && image_of(t.depth)->shadow;
        s_cached_low_3d_target = hi && hi->low_3d;
    }
    g_uw_wide = s_cached_uw_wide;
    g_hud_target = s_cached_hud_target;
    g_shadow_target = s_cached_shadow_target;
    g_low_3d_target = s_cached_low_3d_target;
    const bool used_detached = (tp != &t);
    const uint32_t cur_t_ver = replay::g_targets_version;
    bool need_break = (gathered & (kNeedBreak | kSampledPending)) != 0;
    bool targets_changed = !g_rendering ||
                           ((used_detached || cur_t_ver != s_pass_targets_ver) &&
                            (s_targets_memcmp ? std::memcmp(&g_pass, &tt, sizeof tt) != 0 : !targets_same(g_pass, tt)));
    if (used_detached) {
        s_pass_targets_ver = 0;
    } else if (!targets_changed) {
        s_pass_targets_ver = cur_t_ver;
    }
    if (g_rendering && (need_break || targets_changed)) {
        (targets_changed ? g_stats.breaks_targets : g_stats.breaks_textures)++;
        // NX_CLEARS_V2: pending clears wait for the pass that takes them, or for one on their images (begin_rendering).
        if (clears_keep_pending())
            pass_end_only(cb, 1);
        else
            draw_end_rendering(cb, 1);
    }
    if (gathered & kSampledPending) {
        if (clears_keep_pending()) {
            for (const ResolvedTexture& r : g_textures.active_resolved())
                if (r.texture) clears_flush_reason(11), clears_flush_image(cb, r.texture);
        } else {
            clears_flush_reason(11), clears_flush(cb);
        }
    }

    const bool is_rgba8_screen_ui = s_cached_c0_is_rgba8_screen_ui;
    g_is_3d_scene_draw = (g_state.depth.depth_test || g_state.depth.depth_write) && !g_hud_target && !is_rgba8_screen_ui;

    const uint64_t t_before_sets = draw_fast_ticks();
    g_draw_prof.pass += t_before_sets - t_tex_done;
    // C diagnostic probe: the bloom combine draw (fs 74e2802b9f66764b). Must run before build_sets, which
    // resolves and records the final bindings (nvn_cdiag.h, nvn_sets.cpp). The sampled sources were collected at
    // gather_textures above and are kept for combine_commit (combine_begin no longer clears them).
    if (cdiag::on() && fs && fs->hash == "74e2802b9f66764b") {
        GpuImage* cimg = t.color_count && t.colors[0] ? image_of(t.colors[0]) : nullptr;
        cdiag::combine_begin(replay_frame_id(), frame_recording_serial(), g_stats.done + 1, t.colors[0], cimg,
                             cimg ? uint64_t(reinterpret_cast<uintptr_t>(cimg->image)) : 0ull,
                             cimg ? cimg->levels : 0, cimg ? cimg->layers : 0, cimg ? cimg->width : 0,
                             cimg ? cimg->height : 0, cimg ? uint32_t(cimg->format) : 0,
                             cimg ? cimg->nvn_format : 0, cimg ? cimg->rendered_at : 0, current_pass_serial());
    }
    if (cdiag::on() && fs && fs != nullptr && cdiag::in_window(replay_frame_id())) {
        const bool is_combine = fs->hash == "74e2802b9f66764b";
        if (!is_combine) {
            if (t.color_count && t.colors[0] && t.colors[0] == cdiag::cfg().window_tex)
                cdiag::note_window_draw(replay_frame_id(), g_stats.done + 1, fs->hash.c_str());
            GpuImage* pimg = t.color_count && t.colors[0] ? image_of(t.colors[0]) : nullptr;
            const uint32_t pw = pimg ? pimg->width : 0, ph = pimg ? pimg->height : 0;
            if (pw >= 1920)  // full-screen / post draws only
                cdiag::note_post(replay_frame_id(), g_stats.done + 1, fs->hash.c_str(), t.colors[0], pw, ph,
                                 pimg ? uint32_t(pimg->format) : 0);
        }
    }
    VkImageView ripple = VK_NULL_HANDLE;
#ifdef NX_P5R
    if (fs && fs->hash == "d3e70fa8c4ed8cb6" && is_mali() && tt.color_count && tt.colors[0] &&
        g_textures.active_resolved().size() == 2 && g_textures.active_resolved()[1].texture == tt.colors[0]) {
        if (GpuImage* src = image_of(tt.colors[0])) ripple = ripple_source(cb, *src);
    }
#endif
    build_sets(cb, *shaders, layout, ripple);
    // v3 snapshots: mode 2 with NX_CDIAG_BLOCK=1 takes a tiny block per selected hit (guard window + paired hits); the
    // old sparse full crops are taken when NX_CDIAG_SNAP_FULL is not 0. E is always the 1x1 raw (4-byte value).
    const bool do_full = cdiag::verbose() && cdiag::cfg().snap_hit;
    const bool do_block = cdiag::verbose() && cdiag::cfg().block_hit;
    if (do_full || do_block) {
        if (!cdiag::bindings_proven()) {
            cdiag::cfg().snap_hit = false;
            cdiag::cfg().snap_pending_out = false;
            cdiag::cfg().block_hit = false;
            cdiag::cfg().block_pending_out = false;
        } else {
            GpuImage* eimg = reinterpret_cast<GpuImage*>(cdiag::cfg().b2[0].img);
            GpuImage* simg = reinterpret_cast<GpuImage*>(cdiag::cfg().b2[3].img);
            static const float full[4] = {0, 0, 1, 1};
            char tag[64];
            if (eimg) {
                if (g_rendering) draw_end_rendering(cb, 6);
                cdiag::snap_tag(tag, sizeof tag, "e", uint32_t(cdiag::cfg().cur_hit));
                debug_snapshot_tag(cb, *eimg, 0xE1000000ull + uint64_t(cdiag::cfg().cur_hit), full, tag);
            }
            if (simg) {
                if (g_rendering) draw_end_rendering(cb, 6);
                if (do_block) {
                    cdiag::snap_tag(tag, sizeof tag, "sblk", uint32_t(cdiag::cfg().cur_hit));
                    debug_snapshot_tag(cb, *simg, 0x5B000000ull + uint64_t(cdiag::cfg().cur_hit),
                                       cdiag::cfg().block_crop, tag);
                }
                if (do_full) {
                    cdiag::snap_tag(tag, sizeof tag, "scene", uint32_t(cdiag::cfg().cur_hit));
                    debug_snapshot_tag(cb, *simg, 0x5C000000ull + uint64_t(cdiag::cfg().cur_hit), cdiag::cfg().crop,
                                       tag);
                }
            }
            if (do_full) cdiag::cfg().snap_pending_out = true;
            if (do_block) cdiag::cfg().block_pending_out = true;
        }
    }
    cdiag::combine_end();  // binding capture finished; commit/abort still pending until the draw is recorded
    const uint64_t t_after_sets = draw_fast_ticks();
    g_draw_prof.sets += t_after_sets - t_before_sets;
    // Vertex and index data before the pass begins: a range a dispatch of this submit wrote may need a GPU copy
    // (nvn_written.cpp), which cannot be recorded inside a pass.
    DrawInputs in;
    if (!draw_inputs_shared(cb, vs, indexed, c, in)) {
        cdiag::combine_abort("no_inputs");
        g_is_3d_scene_draw = false;
        sets_abort_draw();
        g_stats.no_indices++;
        return false;
    }
    const uint64_t t_after_inputs = draw_fast_ticks();
    g_draw_prof.inputs += t_after_inputs - t_after_sets;
    g_is_3d_scene_draw = false;
    check_vertex_ranges(vs, fs, indexed, c, in);  // NX_CHECK_VERTS (nvn_written.cpp)
    static bool fxaa_fault = false;
    bool fxaa_load_changed = false;
    if (!g_rendering) {
        GpuImage* c0_pre = tt.color_count && tt.colors[0] ? image_of(tt.colors[0]) : nullptr;
        s_pass_fresh_bake = (c0_pre && !c0_pre->rendered && !tt.depth);
        if (gpu_profile_on()) {
            GpuImage* img = t.color_count && t.colors[0] ? image_of(t.colors[0]) : nullptr;
            char label[128];
            std::snprintf(label, sizeof label, "%ux%u L%u fs %s", img ? img->width : 0, img ? img->height : 0,
                          t.views.level[0], fs ? fs->hash.c_str() : "-");
            gpu_profile_mark(cb, label);
        }
        // Diagnostic only. Permit the existing coverage checks to consider this exact FXAA draw.
        bool fxaa = false;
        if (plat::kDiagnostics && fs && vs && fs->hash == "dfe4e3fde76abd47" &&
            vs->hash == "6083f76196b3f032" && (live_flags() & kLiveP5rFxaa) &&
            !fxaa_fault && !render_live_flags() && !forced_async_pipelines() && g_frame.load() >= 90 &&
            c0_pre && c0_pre->width == 3840 && c0_pre->height == 2160 &&
            c0_pre->nvn_format == 0x3d && c0_pre->layers == 1 &&
            (!tt.views.format[0] || view_format(*c0_pre, tt.views.format[0]) == c0_pre->format) &&
            tt.views.level[0] == 0 &&
            tt.views.layer[0] == 0 && tt.depth && g_state.depth.depth_test &&
            g_state.depth.depth_func == 8 && !g_state.depth.depth_write &&
            !g_state.depth.stencil_test && !g_state.polygon.cull &&
            mode == 5 && indexed && c.i[0] == 4 && c.i[3] <= 1) {
            GpuImage* depth = image_of(tt.depth);
            bool single = depth && depth->nvn_format == 0x36;
            for (uint32_t k = 1; k < tt.color_count && k < 8; ++k) single &= !tt.colors[k];
            const auto& handles = g_textures.active_handles();
            unsigned sampled = 0;
            for (uint64_t handle : handles) {
                if (!handle) continue;
                uint64_t texture = 0;
                SamplerInfo sampler;
                texture_for(handle, texture, sampler);
                const Texture* tx = texture ? get<Texture>(texture) : nullptr;
                if (!tx || !tx->image || tx->image.get() == c0_pre ||
                    (tx->memory && tx->memory == c0_pre->last_memory)) single = false;
                else ++sampled;
            }
            // Verify the four strip vertices cover the clip-space rectangle in strip order.
            bool quad = !g_state.attribs.empty() && !g_state.streams.empty();
            if (quad) {
                const VertexAttrib& va = g_state.attribs[0];
                const VkFormat vf = vk_vertex_format(va.format);
                quad = (vf == VK_FORMAT_R32G32_SFLOAT || vf == VK_FORMAT_R32G32B32_SFLOAT ||
                        vf == VK_FORMAT_R32G32B32A32_SFLOAT) && va.stream < g_state.streams.size() && va.stream < 16;
                if (quad) {
                    const Range& vb = g_state.vertex_buffers[va.stream];
                    const uint32_t stride = g_state.streams[va.stream].stride;
                    const uint8_t* base = vb.address ? guest_bytes(vb.address) : nullptr;
                    const uint8_t* ib = guest_bytes(c.a[0]);
                    const uint32_t isz = index_size(c.mask);
                    unsigned corners = 0, previous = 0;
                    quad = base && ib && isz && isz <= 4;
                    for (unsigned k = 0; quad && k < 4; ++k) {
                        uint32_t vi = 0;
                        std::memcpy(&vi, ib + uint64_t(k) * isz, isz);
                        const uint32_t restart = isz == 1 ? 0xffu : isz == 2 ? 0xffffu : 0xffffffffu;
                        if (g_state.restart && (vi == restart || vi == g_state.restart_index)) { quad = false; break; }
                        vi = uint32_t(int32_t(vi) + c.i[1]);
                        uint64_t off = uint64_t(vi) * stride + va.offset;
                        float xy[2];
                        if (off + sizeof xy > vb.size) { quad = false; break; }
                        std::memcpy(xy, base + off, sizeof xy);
                        if (!(std::abs(xy[0]) == 1.f && std::abs(xy[1]) == 1.f)) { quad = false; break; }
                        unsigned corner = unsigned(xy[0] > 0) | (unsigned(xy[1] > 0) << 1);
                        if ((corners & (1u << corner)) || (k && (((corner ^ previous) == 3) != (k == 2))))
                            quad = false;
                        corners |= 1u << corner;
                        previous = corner;
                    }
                    quad &= corners == 15;
                }
            }
            fxaa = single && sampled == 1 && quad;
            if (!fxaa) {
                static bool reported = false;
                if (!reported) {
                    reported = true;
                    log("p5r FXAA diagnostic: rejected single=%d sampled=%u quad=%d", int(single), sampled, int(quad));
                }
            }
        }
        if (plat::kDiagnostics && fs && vs && fs->hash == "dfe4e3fde76abd47" &&
            vs->hash == "6083f76196b3f032" && (live_flags() & kLiveP5rFxaa) && !fxaa) {
            static bool reported = false;
            if (!reported) {
                reported = true;
                log("p5r FXAA diagnostic: no candidate mode=%u indexed=%d count=%d instances=%d depth=%u/%u/%u cull=%u restart=%u async=%d",
                    mode, int(indexed), c.i[0], c.i[3], g_state.depth.depth_test, g_state.depth.depth_func,
                    g_state.depth.depth_write, g_state.polygon.cull, g_state.restart, int(forced_async_pipelines()));
            }
        }
        uint32_t dc_mask = compute_dont_care_color_mask(tt, vs, fs, mode, indexed, c, fxaa);
        if (fxaa && !(dc_mask & 1)) {
            static bool reported = false;
            if (!reported) log("p5r FXAA diagnostic: coverage checks rejected"), reported = true;
        }
        if (fxaa) dc_mask &= 1;
        const uint64_t before_dc = g_dont_care_loads;
        const bool wall_light_sync_pre = wall_light_sync_draw && wall_light_sync(cb, 0);
        begin_rendering(cb, tt, dc_mask);
        g_wall_light_sync_active = wall_light_sync_pre;
        fxaa_load_changed = fxaa && g_dont_care_loads != before_dc;
        s_pass_targets_ver = used_detached ? 0 : cur_t_ver;
    }

    if (!s_cached_formats_valid ||
        ((used_detached || cur_t_ver != s_format_targets_ver) &&
         std::memcmp(&s_cached_format_targets, &tt, sizeof tt) != 0)) {
        uint32_t uf = 0;
        const uint32_t n_col = std::min<uint32_t>(tt.color_count, 8);
        for (uint32_t k = 0; k < n_col; k++) {
            GpuImage* img = tt.colors[k] ? image_of(tt.colors[k]) : nullptr;
            s_cached_color_formats[k] = img ? view_format(*img, tt.views.format[k]) : unused_slot_format();
            if (img && (img->nvn_format == 0x3f || tt.views.format[k] == 0x3f)) uf |= 1u << k;  // G4
        }
        s_cached_ufloat_colors = uf;
        GpuImage* dimg = tt.depth ? image_of(tt.depth) : nullptr;
        s_cached_depth_format = dimg && dimg->aspect != VK_IMAGE_ASPECT_COLOR_BIT ? dimg->format : VK_FORMAT_UNDEFINED;
        uint64_t fh = (uint64_t(n_col) << 56) | (uint64_t(uf) << 48) | uint64_t(uint32_t(s_cached_depth_format));
        for (uint32_t k = 0; k < n_col; k++) {
            fh ^= uint64_t(uint32_t(s_cached_color_formats[k])) + 0x9E3779B97F4A7C15ull + (fh << 6) + (fh >> 2);
        }
        s_cached_formats_hash = fh;
        s_cached_format_targets = tt;
        s_cached_formats_valid = true;
        s_format_targets_ver = used_detached ? 0 : cur_t_ver;
    } else {
        s_format_targets_ver = used_detached ? 0 : cur_t_ver;
    }

    const uint64_t t_before_pipe = draw_fast_ticks();
    g_draw_prof.pass += t_before_pipe - t_after_inputs;
    VkPipeline pipeline = VK_NULL_HANDLE;
    const DynamicStateCaps& dc = vk_dynamic_caps();
    const uint32_t eff_mode = dc.primitive_topology ? canonical_topology_mode(mode) : mode;

    // 512-slot (256 buckets x 2 ways = 32 KB) fast pipeline table:
    // Keys on a 128-bit content hash of the non-dynamic pipeline state (recomputed only when g_pipeline_state_version
    // changes) instead of a monotonic counter so switching between mesh vertex layouts / blend states never invalidates
    // previously cached pipelines across passes or frames.
    struct PipeMru {
        const ShaderInfo* vs = nullptr;
        const ShaderInfo* fs = nullptr;
        uint64_t formats_hash = 0;
        uint64_t state_hash_lo = 0;
        uint64_t state_hash_hi = 0;
        VkPipelineLayout layout = VK_NULL_HANDLE;
        VkPipeline pipeline = VK_NULL_HANDLE;
        uint32_t mode = 0;
        bool indexed = false;
        bool textures_empty = false;
        bool solid_ui_quad = false;
        bool ui_draw = false;
        bool uw_scaled = false;
        bool uw_frag_wide = false;
    };
    static constexpr size_t kPipeFastBuckets = 256;
    static constexpr int kPipeFastWays = 4;
    static PipeMru s_pipe_mru[kPipeFastBuckets][kPipeFastWays]{};
    static uint32_t s_last_pipe_state_ver = 0;
    static uint32_t s_last_attrib_ver_for_hash = 0;
    static uint64_t s_cached_attrib_hash_lo = 0, s_cached_attrib_hash_hi = 0;
    static uint64_t s_cached_pipe_hash_lo = 0, s_cached_pipe_hash_hi = 0;

    if (replay::g_pipeline_state_version != s_last_pipe_state_ver) {
        s_last_pipe_state_ver = replay::g_pipeline_state_version;
        auto mix_bytes = [](const void* data, size_t len, uint64_t& h1, uint64_t& h2) {
            const auto* p = static_cast<const uint8_t*>(data);
            size_t i = 0;
            for (; i + 8 <= len; i += 8) {
                uint64_t v;
                std::memcpy(&v, p + i, 8);
                h1 = (h1 ^ v) * 0x100000001B3ull;
                h2 = (h2 ^ (v * 0x9E3779B97F4A7C15ull)) * 0xC2B2AE3D27D4EB4Full ^ (h2 >> 29);
            }
            if (i < len) {
                uint64_t v = 0;
                std::memcpy(&v, p + i, len - i);
                h1 = (h1 ^ v) * 0x100000001B3ull;
                h2 = (h2 ^ (v * 0x9E3779B97F4A7C15ull)) * 0xC2B2AE3D27D4EB4Full ^ (h2 >> 29);
            }
        };
        if (replay::g_attrib_state_version != s_last_attrib_ver_for_hash) {
            s_last_attrib_ver_for_hash = replay::g_attrib_state_version;
            uint64_t a1 = 0xCBF29CE484222325ull ^ g_state.attribs.size();
            uint64_t a2 = 0x84222325CBF29CE4ull ^ (g_state.attribs.size() * 0x9E3779B97F4A7C15ull);
            const size_t na = std::min<size_t>(g_state.attribs.size(), 16);
            if (na) mix_bytes(g_state.attribs.data(), na * sizeof(VertexAttrib), a1, a2);
            s_cached_attrib_hash_lo = a1;
            s_cached_attrib_hash_hi = a2;
        }
        uint64_t h1 = s_cached_attrib_hash_lo;
        uint64_t h2 = s_cached_attrib_hash_hi;
        const size_t ns = std::min<size_t>(g_state.streams.size(), 16);
        const uint64_t ns_tag = uint64_t(ns) | (uint64_t(s_keep_hud_alpha) << 16);
        mix_bytes(&ns_tag, sizeof ns_tag, h1, h2);
        if (dc.vertex_stride) {
            uint32_t divs[16] = {};
            for (size_t i = 0; i < ns; i++) divs[i] = g_state.streams[i].divisor;
            if (ns) mix_bytes(divs, ns * sizeof(uint32_t), h1, h2);
        } else if (ns) {
            mix_bytes(g_state.streams.data(), ns * sizeof(VertexStream), h1, h2);
        }
        if (!dc.color_blend_equation) mix_bytes(g_state.blend, sizeof g_state.blend, h1, h2);
        if (!dc.color_blend_enable) mix_bytes(&g_state.color, sizeof g_state.color, h1, h2);
        if (!dc.color_write_mask) mix_bytes(&g_state.mask, sizeof g_state.mask, h1, h2);
        if (!dc.depth_test_enable || !dc.depth_write_enable || !dc.depth_compare_op ||
            !dc.depth_bias_enable || !dc.stencil_test_enable || !dc.stencil_op)
            mix_bytes(&g_state.depth, sizeof g_state.depth, h1, h2);
        if (!dc.cull_mode || !dc.front_face || !dc.polygon_mode || !dc.depth_bias_enable || !dc.stencil_op)
            mix_bytes(&g_state.polygon, sizeof g_state.polygon, h1, h2);
        if (!dc.primitive_restart_enable || !dc.depth_clamp_enable || !dc.alpha_to_coverage_enable) {
            const uint32_t flags = (g_state.restart ? 1u : 0u) |
                                   (g_state.depth_clamp ? 2u : 0u) |
                                   (g_state.alpha_to_coverage ? 4u : 0u);
            mix_bytes(&flags, sizeof flags, h1, h2);
        }
        s_cached_pipe_hash_lo = h1;
        s_cached_pipe_hash_hi = h2;
    }

    const bool tex_empty = g_textures.active_bindings().empty();
    const bool solid_ui_quad = s_keep_hud_alpha && tex_empty && indexed && c.i[0] == 4 &&
        s_cached_c0_is_1280_bgra8 && fs && fs->hash == "6103f5f6cb2c2247" && vs->hash == "6b3a35b4c0ec1891";
    const bool ui_draw = live_ui_draw(tt);
    if (uw_on() && s_uw_cam_patch && !g_uw_wide && s_cached_c0_is_bgra8_rt) {
        uw_ui_vertex_shader(vs);
    }
    bool uw_scaled = false;
    if (g_uw_wide && (!s_uw_cam_patch || !uw_stretch_ui())) {
        // NX_UW_UI=learn: only learned UI vertex shaders; default: screen-space UI (!depth_test) plus P5R 1280x720
        // RGBA8 UI / 3D-in-UI passes (live_ui_draw(tt), e.g. Joker's 3D bust in STATS and battle/menu portraits).
        const bool ui_pick = !s_uw_cam_patch ||
                             (s_uw_ui_learn ? uw_is_ui_vertex_shader(vs) : (!g_state.depth.depth_test || ui_draw));
        if (ui_pick && uw_vs_scaled(vs)) {
            bool samples_wide = false;
            const uint64_t vcount = indexed ? uint64_t(c.i[0]) : uint64_t(c.i[1]);
            if (vcount <= 6)
                for (const ResolvedTexture& r : g_textures.active_resolved())
                    if (r.texture)
                        if (GpuImage* si = image_of(r.texture); si && si->uw) samples_wide = true;
            if (!samples_wide) {
                uw_scaled = true;
                // Fullscreen untextured solid-color quads (fades, flashes, dim overlays, Phone IM & transition backdrops)
                // stay full-width 20:9 so the 3D scene never peeks out on the sides.
                if (tex_empty && (vcount == 4 || vcount == 6) && !g_state.attribs.empty() && !g_state.streams.empty()) {
                    const VertexAttrib& va = g_state.attribs[0];
                    const VkFormat vf = vk_vertex_format(va.format);
                    if ((vf == VK_FORMAT_R32G32_SFLOAT || vf == VK_FORMAT_R32G32B32_SFLOAT ||
                         vf == VK_FORMAT_R32G32B32A32_SFLOAT) &&
                        va.stream < g_state.streams.size() && va.stream < 16) {
                        const Range& vb = g_state.vertex_buffers[va.stream];
                        const uint32_t stride = g_state.streams[va.stream].stride;
                        const uint8_t* base = vb.address ? guest_bytes(vb.address) : nullptr;
                        const uint8_t* ib = indexed ? guest_bytes(c.a[0]) : nullptr;
                        const uint32_t isz = indexed ? index_size(c.mask) : 0;
                        if (base && (!indexed || (ib && isz))) {
                            float min_x = 1e30f, max_x = -1e30f, min_y = 1e30f, max_y = -1e30f;
                            bool ok = true;
                            for (uint64_t k = 0; k < vcount; k++) {
                                uint32_t vi = 0;
                                if (indexed) {
                                    std::memcpy(&vi, ib + k * isz, isz);
                                    vi = uint32_t(int32_t(vi) + c.i[1]);
                                } else {
                                    vi = uint32_t(c.i[0] + int32_t(k));
                                }
                                const uint64_t off = uint64_t(vi) * stride + va.offset;
                                if (off + 8 > vb.size) { ok = false; break; }
                                float xy[2];
                                std::memcpy(xy, base + off, 8);
                                if (!std::isfinite(xy[0]) || !std::isfinite(xy[1])) { ok = false; break; }
                                min_x = std::min(min_x, xy[0]), max_x = std::max(max_x, xy[0]);
                                min_y = std::min(min_y, xy[1]), max_y = std::max(max_y, xy[1]);
                            }
                            if (ok) {
                                const bool full_1080 = min_x <= 2.0f && max_x >= 1918.0f && min_y <= 2.0f && max_y >= 1078.0f;
                                const bool full_720 = min_x <= 2.0f && max_x >= 1278.0f && min_y <= 2.0f && max_y >= 718.0f;
                                const bool full_ndc = min_x <= -0.99f && max_x >= 0.99f && min_y <= -0.99f && max_y >= 0.99f;
                                if (full_1080 || full_720 || full_ndc) uw_scaled = false;
                            }
                        }
                    }
                }
            }
        }
    }
    const bool uw_frag_wide = g_uw_wide && uw_fs_uses_fragcoord(fs);
    static const bool s_diag_stats_on = std::getenv("NX_RESTART_STATS") != nullptr || std::getenv("NX_FRAME_DRAWS") != nullptr;
    // Captured 2K opaque draws only. Forced async mode ignores allow_async=false and can drop new pipelines.
    static const bool wall_probe = [] {
        const char* e = std::getenv("NX_WALL_DEPTH_PROBE");
        return !wall_stage_stats() && e && std::strcmp(e, "1") == 0;
    }();
    const bool wall_window = wall_probe && debug_script_probe_frame(replay_frame_id());
    const char* async_mode = wall_window ? std::getenv("NX_ASYNC_PIPELINES") : nullptr;
    const GpuImage* wall_mrt = tt.color_count == 2 ? g_pass_images[1] : nullptr;
    const bool wall_bias = wall_window && (!async_mode || async_mode[0] != '1') && !dc.depth_bias_enable &&
        g_pass_extent.width == 2560 && g_pass_extent.height == 1440 && tt.depth &&
        (tt.color_count == 1 || (tt.color_count == 2 && !tt.colors[1] && !g_pass_images[1]) ||
            (wall_mrt && wall_mrt->nvn_format == 0x25 &&
            wall_mrt->width == g_pass_extent.width && wall_mrt->height == g_pass_extent.height)) &&
        g_pass_images[0] && g_pass_images[0]->nvn_format == 0x3d && s_cached_color_formats[0] == VK_FORMAT_A2B10G10R10_UNORM_PACK32 &&
        g_pass_images[8] && g_pass_images[8]->nvn_format == 0x36 && s_cached_depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT &&
        d.depth_test && !d.depth_write && d.depth_func == 4 && !d.stencil_test && !g_state.color.blend_enable[0] &&
        g_state.mask.mask[0] == 0xf && !g_state.polygon.offset_enables &&
        g_state.bias_units == 0.0f && g_state.bias_factor == 0.0f && g_state.bias_clamp == 0.0f;
    // Sample the first guest world draw independently of the host attachment checks and cached probe flag.
    if (tt.color_count && tt.colors[0] && d.depth_test && !d.depth_write) {
        static uint64_t filter_rf = UINT64_MAX;
        const uint64_t rf = replay_frame_id();
        if (filter_rf != rf && debug_script_frame(rf)) {
            const Texture* target = get<Texture>(tt.colors[0]);
            if (target && target->format == 0x3d && target->width == 2560 && target->height == 1440) {
                filter_rf = rf;
                const char* env = std::getenv("NX_WALL_DEPTH_PROBE");
                const char* async = std::getenv("NX_ASYNC_PIPELINES");
                log("wall depth filter: rf %llu draw %llu hit=%d env=%s cached=%d window=%d async=%s dbias=%d "
                    "pass=%ux%u colors=%u c0=f%x/vk%d c1=f%x/%ux%u depth=%d/f%x/vk%d "
                    "func=%d stencil=%d blend=%d mask=%x offset=%x bias=(%g %g %g)",
                    (unsigned long long)rf, (unsigned long long)(g_stats.done + 1), wall_bias, env ? env : "-", wall_probe,
                    wall_window, async ? async : "-", dc.depth_bias_enable, g_pass_extent.width, g_pass_extent.height,
                    unsigned(tt.color_count), g_pass_images[0] ? g_pass_images[0]->nvn_format : 0, int(s_cached_color_formats[0]),
                    wall_mrt ? wall_mrt->nvn_format : 0, wall_mrt ? wall_mrt->width : 0, wall_mrt ? wall_mrt->height : 0,
                    tt.depth != 0, g_pass_images[8] ? g_pass_images[8]->nvn_format : 0, int(s_cached_depth_format),
                    int(d.depth_func), int(d.stencil_test), int(g_state.color.blend_enable[0]), unsigned(g_state.mask.mask[0]),
                    unsigned(g_state.polygon.offset_enables), g_state.bias_units, g_state.bias_factor, g_state.bias_clamp);
            }
        }
    }
    const bool allow_fast_pipe = !wall_bias && !render_live_flags() && !__builtin_expect(s_uw_trace.active, 0) &&
                                 !__builtin_expect(s_diag_stats_on, 0);
    const size_t pf_bucket = (((reinterpret_cast<uintptr_t>(vs) >> 4) ^ (reinterpret_cast<uintptr_t>(fs) >> 3) ^
                               (reinterpret_cast<uintptr_t>(fs) >> 11) ^ (s_cached_pipe_hash_lo >> 17) ^ eff_mode ^
                               (uint64_t(uw_frag_wide) << 1)) &
                              (kPipeFastBuckets - 1));
    if (allow_fast_pipe) {
        PipeMru* ways = s_pipe_mru[pf_bucket];
        for (int w = 0; w < kPipeFastWays; w++) {
            const PipeMru& e = ways[w];
            if (e.pipeline != VK_NULL_HANDLE &&
                e.vs == vs &&
                e.fs == fs &&
                e.formats_hash == s_cached_formats_hash &&
                e.state_hash_lo == s_cached_pipe_hash_lo &&
                e.state_hash_hi == s_cached_pipe_hash_hi &&
                e.mode == eff_mode &&
                (dc.primitive_restart_enable || e.indexed == indexed) &&
                e.layout == layout.layout &&
                e.textures_empty == tex_empty &&
                e.solid_ui_quad == solid_ui_quad &&
                e.ui_draw == ui_draw &&
                e.uw_scaled == uw_scaled &&
                e.uw_frag_wide == uw_frag_wide) {
                pipeline = e.pipeline;
                g_draw_prof.pipe_fast_hits++;
                if (w > 0) {
                    PipeMru hit = ways[w];
                    for (int j = w; j > 0; j--) ways[j] = ways[j - 1];
                    ways[0] = hit;
                }
                break;
            }
        }
    }
    if (pipeline == VK_NULL_HANDLE) {
        // Pipeline.
        PipelineKey key;
        std::memset(&key, 0, sizeof key);  // the key is compared byte for byte
        key.vs = vs, key.fs = fs;
        key.topology = mode;
        key.attrib_count = uint32_t(std::min<size_t>(g_state.attribs.size(), 16));
        std::copy_n(g_state.attribs.begin(), key.attrib_count, key.attribs);
        key.stream_count = uint32_t(std::min<size_t>(g_state.streams.size(), 16));
        std::copy_n(g_state.streams.begin(), key.stream_count, key.streams);
        key.color = g_state.color, key.polygon = g_state.polygon;
        if (wall_bias) key.polygon.offset_enables = 7;
        effective_draw_state_overrides(tt, tex_empty, solid_ui_quad, key.blend, key.mask, key.depth);
        key.restart = effective_primitive_restart(mode, indexed) ? 1 : 0;
        if (indexed && g_state.restart) restart_stats(mode, c);
        frame_draws(vs, indexed ? uint64_t(c.i[0]) : uint64_t(c.i[1]));
        key.color_count = tt.color_count, key.depth_clamp = g_state.depth_clamp;
        key.alpha_to_coverage = g_state.alpha_to_coverage;
        std::copy_n(s_cached_color_formats, std::min<uint32_t>(tt.color_count, 8), key.color_formats);
        key.ufloat_colors = s_cached_ufloat_colors;
        key.depth_format = s_cached_depth_format;
        // NX_ULTRAWIDE. The world is widened by the camera aspect patch (nvn_ultrawide.cpp), so only the 16:9 UI is
        // squeezed by 1/k (centred safe area). The UI is drawn into small BGRA8 layer targets (430x180 for the HUD, never
        // widened) and composited into the scene target by a quad: the vertex shaders seen drawing into such layer targets
        // are the "UI" ones, and a UI quad into a widened target that does not sample a widened texture is squeezed.
        // NX_UW_CAMERA=0 (no camera patch): every geometry draw is squeezed, a world-and-UI shrink.
        if (uw_on() && s_uw_cam_patch && !g_uw_wide && t.color_count && t.colors[0]) {
            const Texture* lt = get<Texture>(t.colors[0]);
            if (lt && lt->format == 0x25 && (lt->flags & 8)) uw_ui_vertex_shader(vs);
        }
        if (uw_scaled) key.uw_x = 1.0f / uw_factor();
        if (uw_frag_wide) key.uw_frag_x = 1.0f / uw_factor();
        if (uw_on() && __builtin_expect(s_uw_trace.active, 0)) {  // NX_UW_TRACE=<first draw>:<count>: draws (wide = a widened target)
            if (g_stats.total >= s_uw_trace.from && g_stats.total < s_uw_trace.from + s_uw_trace.count) {
                GpuImage* wi = t.color_count && t.colors[0] ? image_of(t.colors[0]) : nullptr;
                const Texture* tx = t.color_count && t.colors[0] ? get<Texture>(t.colors[0]) : nullptr;
                std::string smp;
                for (const ResolvedTexture& r : g_textures.active_resolved()) {
                    GpuImage* si = r.texture ? image_of(r.texture) : nullptr;
                    char bb[48];
                    const Texture* st = r.texture ? get<Texture>(r.texture) : nullptr;
                    std::snprintf(bb, sizeof bb, " %ux%u%s(f%x,fmt%x,%llx)", si ? si->width : 0, si ? si->height : 0, si && si->uw ? "w" : "", st ? st->flags : 0, st ? st->format : 0, (unsigned long long)r.texture);
                    smp += bb;
                }
                log("uwsamples:%s", smp.c_str());
                log("uwdraw %llu vs %s fs %s %s count %d tgt %ux%u fl %x fmt %x wide %d scaled %d dt %d dw %d bl %d vp %d %d %d %d", (unsigned long long)g_stats.total,
                    vs->hash.c_str(), fs ? fs->hash.c_str() : "-", indexed ? "idx" : "arr", indexed ? c.i[0] : c.i[1],
                    wi ? wi->width : 0, wi ? wi->height : 0, tx ? tx->flags : 0, wi ? wi->nvn_format : 0, g_uw_wide ? 1 : 0, key.uw_x > 0 ? 1 : 0,
                    g_state.depth.depth_test, g_state.depth.depth_write, g_state.color.blend_enable[0],
                    g_state.viewport[0], g_state.viewport[1], g_state.viewport[2], g_state.viewport[3]);
            }
        }
        VkPipeline found = VK_NULL_HANDLE;
        for (size_t i = 0; i < s_mru_count; i++) {
            uint8_t idx = s_mru_order[i];
            const MruEntry& entry = s_mru_cache[idx];
            if (entry.layout == layout.layout &&
                entry.key.fs == key.fs &&
                entry.key.vs == key.vs &&
                entry.key.topology == key.topology &&
                std::memcmp(&entry.key, &key, sizeof(PipelineKey)) == 0) {
                found = entry.pipeline;
                if (i > 0) {
                    uint8_t hit = s_mru_order[i];
                    std::memmove(&s_mru_order[1], &s_mru_order[0], i);
                    s_mru_order[0] = hit;
                }
                break;
            }
        }
        if (found != VK_NULL_HANDLE) {
            pipeline = found;
            g_draw_prof.pipe_mru_hits++;
        } else {
            g_draw_prof.pipe_full_hits++;
            auto is_async_safe_draw = [&]() -> bool {
                if (fxaa_load_changed) return false;
                if (wall_bias) return false;
                if (g_frame.load(std::memory_order_relaxed) < 90) return false;
                if (!fs || depth_only(tt)) return false;
                const uint32_t vcount = indexed ? uint32_t(c.i[0]) : uint32_t(c.i[1]);
                if (!g_state.depth.depth_test && !g_state.depth.depth_write && vcount <= 6) return false;
                if (tt.views.level[0] > 0) return false;
                if (s_pass_fresh_bake) return false;
                GpuImage* c0 = tt.color_count && tt.colors[0] ? image_of(tt.colors[0]) : nullptr;
                if (c0 && (c0->view_type == VK_IMAGE_VIEW_TYPE_CUBE || c0->view_type == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY))
                    return false;
                if (s_snap_fs.active || s_snap_fs_before.active || s_dump_fs.active || s_dump_target) return false;
                return true;
            };
            pipeline = graphics_pipeline(key, layout, is_async_safe_draw());
            if (pipeline != VK_NULL_HANDLE) {
                uint8_t insert_idx;
                if (s_mru_count < kMruSize) {
                    insert_idx = uint8_t(s_mru_count++);
                } else {
                    insert_idx = s_mru_order[kMruSize - 1];
                }
                s_mru_cache[insert_idx] = {key, layout.layout, pipeline};
                size_t shift_len = std::min(s_mru_count - 1, kMruSize - 1);
                if (shift_len > 0) {
                    std::memmove(&s_mru_order[1], &s_mru_order[0], shift_len);
                }
                s_mru_order[0] = insert_idx;
            }
        }
        if (pipeline != VK_NULL_HANDLE && allow_fast_pipe) {
            PipeMru* ways = s_pipe_mru[pf_bucket];
            for (int j = kPipeFastWays - 1; j > 0; j--) ways[j] = ways[j - 1];
            ways[0] = {vs, fs, s_cached_formats_hash, s_cached_pipe_hash_lo, s_cached_pipe_hash_hi,
                       layout.layout, pipeline, eff_mode, indexed, tex_empty, solid_ui_quad, ui_draw, uw_scaled, uw_frag_wide};
        }
    }
    const uint64_t t_after_pipe = draw_fast_ticks();
    g_draw_prof.pipe += t_after_pipe - t_before_pipe;
    if (!pipeline) {
        cdiag::combine_abort("no_pipeline");
        sets_abort_draw();
        g_stats.no_pipeline++;
        if (fxaa_load_changed) {
            fxaa_fault = true;
            log("p5r FXAA diagnostic: no pipeline after LOAD change, disabling");
        }
        return false;
    }

    if (g_bound.cb != cb || draw_slow(kSlowState)) g_bound = Bound{}, g_bound.cb = cb;
    if (g_bound.pipeline != pipeline) {
        p_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        g_bound.pipeline = pipeline, g_state_set++;
        g_last_compute_pipeline = VK_NULL_HANDLE;
        if (gpu_profile_on()) gpu_profile_count(1);
    } else {
        g_state_kept++;
    }
    bind_sets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout);

    // The vertex buffers resolved above, plus the zero stream (binding 15), batched in contiguous runs.
    bind_vertex_streams(cb, in.used, in.vertex);

    const bool exp_draw = s_exp3d && g_state.depth.depth_test && g_pass_extent.width == 960;
    const bool skip_dynamic =
        g_bound.has_dynamic && !render_live_flags() && !s_keep_hud_alpha && !s_exp3d &&
        g_bound.dynamic_version == replay::g_dynamic_state_version &&
        g_bound.last_mode == mode && g_bound.last_indexed == indexed &&
        g_bound.last_tex_empty == tex_empty && g_bound.last_ui_draw == ui_draw &&
        g_bound.last_depth_format == s_cached_depth_format &&
        g_bound.last_color_count == std::min<uint32_t>(tt.color_count, 8) &&
        g_bound.last_ufloat_colors == s_cached_ufloat_colors &&
        g_bound.last_pass_extent.width == g_pass_extent.width &&
        g_bound.last_pass_extent.height == g_pass_extent.height &&
        g_bound.last_uw_wide == g_uw_wide &&
        g_bound.last_hud_target == g_hud_target &&
        g_bound.last_shadow_target == g_shadow_target &&
        g_bound.last_low_3d_target == g_low_3d_target;
    if (!skip_dynamic) {
    VkViewport vp{0, 0, float(g_pass_extent.width), float(g_pass_extent.height), 0, 1};
    if (g_state.has_viewport)
        vp = {float(g_state.viewport[0]), float(g_state.viewport[1]), float(g_state.viewport[2]),
              float(g_state.viewport[3]), g_state.depth_near, g_state.depth_far};
    // NVN's upper-left window origin (what Wonder sets) maps NDC +Y to the top of the render target, like D3D;
    // Vulkan maps it to the bottom. A negative-height viewport gives NVN's mapping, and with it NVN's front faces.
    // (Before this, the front face was inverted instead: triangles were culled right, but every render target was
    // upside down, which the post chain undid in some scenes and not in others: the first course showed a
    // mirrored sky.)
    VkRect2D sc{{0, 0}, g_pass_extent};
    if (g_state.has_scissor)
        sc = {{std::max(0, g_state.scissor[0]), std::max(0, g_state.scissor[1])},
              {uint32_t(std::max(0, g_state.scissor[2])), uint32_t(std::max(0, g_state.scissor[3]))}};
    if (g_uw_wide) {  // NX_ULTRAWIDE: the guest's 16:9 pixel spans, widened (clamp only after low_3d/hud scaling)
        const uint32_t uw_limit = (g_hud_target || g_low_3d_target) ? UINT32_MAX : g_pass_extent.width;
        if (g_state.has_viewport) {
            int32_t x = int32_t(vp.x), w = int32_t(vp.width);
            uw_span(x, w, uw_limit);
            vp.x = float(x), vp.width = float(w);
        }
        if (g_state.has_scissor) {
            int32_t x = sc.offset.x, w = int32_t(sc.extent.width);
            uw_span(x, w, uw_limit);
            sc.offset.x = x, sc.extent.width = uint32_t(w);
        }
    }
    if (g_hud_target) {  // NX_HUD_1080: the guest's 1280x720 pixels, 3/2 (or 5/4) each
        const float k = hud_scale();
        if (g_state.has_viewport) vp.x *= k, vp.y *= k, vp.width *= k, vp.height *= k;
        if (g_state.has_scissor) {
            const int32_t x0 = hud_up(sc.offset.x), y0 = hud_up(sc.offset.y);
            const int64_t x1 = std::min<int64_t>(hud_up_end(int64_t(sc.offset.x) + int64_t(sc.extent.width)), g_pass_extent.width);
            const int64_t y1 = std::min<int64_t>(hud_up_end(int64_t(sc.offset.y) + int64_t(sc.extent.height)), g_pass_extent.height);
            sc = {{x0, y0}, {uint32_t(std::max<int64_t>(0, x1 - x0)), uint32_t(std::max<int64_t>(0, y1 - y0))}};
        }
    }
    if (g_shadow_target) {  // NX_MALI_LOW_SHADOWS: 0.5x resolution shadow depth target
        if (g_state.has_viewport) vp.x *= 0.5f, vp.y *= 0.5f, vp.width *= 0.5f, vp.height *= 0.5f;
        if (g_state.has_scissor) {
            sc.offset.x /= 2, sc.offset.y /= 2;
            sc.extent.width = std::max<uint32_t>(1u, std::min<uint32_t>(sc.extent.width / 2, g_pass_extent.width));
            sc.extent.height = std::max<uint32_t>(1u, std::min<uint32_t>(sc.extent.height / 2, g_pass_extent.height));
        }
    }
    if (g_low_3d_target) {  // NX_LOW_3D: scaled 3D render target (720x405 at 480p, 640x360 at 360p)
        const float k = low_3d_scale();
        if (g_state.has_viewport) vp.x *= k, vp.y *= k, vp.width *= k, vp.height *= k;
        if (g_state.has_scissor) {
            const int32_t x0 = low_3d_down(sc.offset.x), y0 = low_3d_down(sc.offset.y);
            const int64_t x1 = std::min<int64_t>(low_3d_down_end(int64_t(sc.offset.x) + int64_t(sc.extent.width)), g_pass_extent.width);
            const int64_t y1 = std::min<int64_t>(low_3d_down_end(int64_t(sc.offset.y) + int64_t(sc.extent.height)), g_pass_extent.height);
            sc = {{x0, y0}, {uint32_t(std::max<int64_t>(1, x1 - x0)), uint32_t(std::max<int64_t>(1, y1 - y0))}};
        }
    }
    if (exp_draw && s_exp3d == 1) sc = {{0, 0}, {1, 1}};
    if (exp_draw && s_exp3d == 3) {
        vp.x *= 0.75f, vp.y *= 0.75f, vp.width *= 0.75f, vp.height *= 0.75f;
        sc = {{sc.offset.x * 3 / 4, sc.offset.y * 3 / 4}, {sc.extent.width * 3 / 4, sc.extent.height * 3 / 4}};
    }
    vp.y += vp.height, vp.height = -vp.height;
    set_dynamic(cb, vp, sc, tt, mode, indexed, tex_empty, solid_ui_quad);
    }

    trace_skin(indexed, c, vs, fs);
    if (wall_bias) {
        static uint64_t logged_rf = UINT64_MAX;
        const uint64_t rf = replay_frame_id();
        if (logged_rf != rf) {
            logged_rf = rf;
            log("wall depth probe: rf %llu first draw %llu bias -2 slope 0", (unsigned long long)rf,
                (unsigned long long)(g_stats.done + 1));
        }
        p_vkCmdSetDepthBias(cb, -2.0f, 0.0f, 0.0f);
    }
    bool vrs_draw = false;
    if (p5r_vrs_supported()) {
        if ((live_flags() & kLiveP5rVrs) && fs && vs) {
            bool shader = (vs->hash == "ae821ba71e74b430" && fs->hash == "27d914f0aa596d10") ||
                          (vs->hash == "df2f5a1d5752f945" && fs->hash == "928fffee0737924f") ||
                          (vs->hash == "09ea51cdd8a9710b" && fs->hash == "62e537d4cdd47811") ||
                          (vs->hash == "fc0f9c910dd79cae" && fs->hash == "88c31928f862731b") ||
                          (vs->hash == "11b0a3a31bcaf220" && fs->hash == "2bff54aa2245da47");
            if (shader) {
                static uint64_t window = UINT64_MAX, counts[12] = {};
                const uint64_t w = g_frame.load() / 300;
                if (window != w) {
                    if (window != UINT64_MAX)
                        log("p5r VRS gates: window %llu total %llu target %llu depth %llu color %llu alpha %llu discard %llu output %llu storage %llu sample %llu cond %llu direct %llu eligible %llu",
                            (unsigned long long)window, (unsigned long long)counts[0], (unsigned long long)counts[1],
                            (unsigned long long)counts[2], (unsigned long long)counts[3], (unsigned long long)counts[4],
                            (unsigned long long)counts[5], (unsigned long long)counts[6], (unsigned long long)counts[7],
                            (unsigned long long)counts[8], (unsigned long long)counts[9], (unsigned long long)counts[10],
                            (unsigned long long)counts[11]);
                    std::fill(std::begin(counts), std::end(counts), 0);
                    window = w;
                }
                GpuImage* target = t.color_count && t.colors[0] ? image_of(t.colors[0]) : nullptr;
                bool storage = false, sample = false;
                for (const auto* stage : {vs, fs})
                    for (const auto& binding : stage->refl.bindings)
                        if (binding.type == DescriptorType::StorageBuffer || binding.type == DescriptorType::StorageImage ||
                            binding.type == DescriptorType::StorageTexelBuffer) storage = true;
                for (uint32_t builtin : fs->refl.builtins_in)
                    if (builtin == 18 || builtin == 19 || builtin == 20) sample = true;
                const bool bad_target = !target || target->width != 3840 || target->height != 2160 ||
                    target->nvn_format != 0x3d || target->layers != 1 || t.views.level[0] != 0;
                const bool bad_depth = !t.depth || !g_state.depth.depth_test || g_state.depth.depth_write || g_state.depth.stencil_test;
                const bool bad_color = g_state.color.blend_enable[0] || g_state.mask.mask[0] != 15 || render_live_flags();
                const bool direct = g_state.cond_on && occlusion_direct_unconditional();
                const bool bad_cond = g_state.cond_on && !(direct && (live_flags() & kLiveP5rVrsDirect));
                const bool bad_output = !fs->refl.output_mask || !fs->refl.builtins_out.empty();
                ++counts[0]; counts[1] += bad_target; counts[2] += bad_depth; counts[3] += bad_color;
                counts[4] += g_state.alpha_to_coverage; counts[5] += fs->refl.uses_discard;
                counts[6] += bad_output; counts[7] += storage; counts[8] += sample;
                counts[9] += g_state.cond_on; counts[10] += direct;
                vrs_draw = !bad_target && !bad_depth && !bad_color && !g_state.alpha_to_coverage &&
                    !fs->refl.uses_discard && !bad_output && !storage && !sample && !bad_cond;
                counts[11] += vrs_draw;
            }
        }
        if (s_vrs_cb != cb || s_vrs_coarse != vrs_draw) {
            const VkExtent2D size = vrs_draw ? VkExtent2D{2, 2} : VkExtent2D{1, 1};
            const VkFragmentShadingRateCombinerOpKHR ops[2] = {
                VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR, VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR};
            p_vkCmdSetFragmentShadingRateKHR(cb, &size, ops);
            s_vrs_cb = cb;
            s_vrs_coarse = vrs_draw;
        }
    }
    bool cond_this_draw = false;  // v4: set when the draw was issued as an occlusion-counted conditional draw
    if (indexed) {
        uint32_t count = uint32_t(c.i[0]);
        if (exp_draw && s_exp3d == 2) count = std::min(count, 3u);
        if (g_bound.has_index && g_bound.index.buffer == in.index.buffer && g_bound.index.offset == in.index.offset &&
            g_bound.index_type == in.index_type) {
            g_state_kept++;
        } else {
            p_vkCmdBindIndexBuffer(cb, in.index.buffer, in.index.offset, in.index_type);
            g_bound.has_index = true, g_bound.index = in.index, g_bound.index_type = in.index_type, g_state_set++;
        }
        bool q = zero_draws_on() && zero_draws_begin(cb, vs->hash + " " + (fs ? fs->hash : std::string("-")));
        const int32_t oq = occlusion_query_begin(cb);  // P5R's occlusion culling (nvn_occlusion.cpp)
        if (!occlusion_draw(cb, true, count, uint32_t(std::max(1, c.i[3])), 0, c.i[1], uint32_t(c.i[2])))
            p_vkCmdDrawIndexed(cb, count, uint32_t(std::max(1, c.i[3])), 0, c.i[1], uint32_t(c.i[2]));
        else
            cond_this_draw = true;
        occlusion_query_end(cb, oq);
        if (q) zero_draws_end(cb);
    } else {
        bool q = zero_draws_on() && zero_draws_begin(cb, vs->hash + " " + (fs ? fs->hash : std::string("-")));
        const int32_t oq = occlusion_query_begin(cb);
        const uint32_t vcount = exp_draw && s_exp3d == 2 ? std::min(uint32_t(c.i[1]), 3u) : uint32_t(c.i[1]);
        if (!occlusion_draw(cb, false, vcount, uint32_t(std::max(1, c.i[3])), uint32_t(c.i[0]), 0, uint32_t(c.i[2])))
            p_vkCmdDraw(cb, vcount, uint32_t(std::max(1, c.i[3])), uint32_t(c.i[0]), uint32_t(c.i[2]));
        else
            cond_this_draw = true;
        occlusion_query_end(cb, oq);
        if (q) zero_draws_end(cb);
    }
#ifdef NX_P5R
    // Persona entry can composite the HUD before the model appears. Clear the
    // temporary destination alpha immediately after the ribbon consumes it.
    static unsigned ribbon_step;
    static uint64_t ribbon_color, ribbon_depth, ribbon_frame;
    const auto& blend = g_state.blend[0];
    const auto& depth = g_state.depth;
    if (ribbon_step && (tt.colors[0] != ribbon_color || tt.depth != ribbon_depth ||
                        g_frame.load(std::memory_order_relaxed) != ribbon_frame))
        ribbon_step = 0;
    // The Persona pass can declare two colour slots. Only slot 0 carries the mask.
    if (indexed && (tt.color_count == 1 || tt.color_count == 2) && tt.colors[0] && tt.depth &&
        depth.depth_test && !depth.depth_write && depth.depth_func == 3 && !depth.stencil_test &&
        blend.eq_rgb == 1 && g_state.color.blend_enable[0] && fs && fs->hash == "6103f5f6cb2c2247" &&
        vs->hash == "6b3a35b4c0ec1891") {
        if (c.i[0] == 540 && blend.src_rgb == 1 && blend.dst_rgb == 2 && blend.eq_a == 1) {
            ribbon_step = 1;
            ribbon_color = tt.colors[0];
            ribbon_depth = tt.depth;
            ribbon_frame = g_frame.load(std::memory_order_relaxed);
        } else if (ribbon_step == 1 && c.i[0] == 540 && blend.eq_a == 3) ribbon_step = 2;
        else if (ribbon_step == 2 && c.i[0] == 4 && blend.eq_a == 4) ribbon_step = 3;
        // The final quad uses six indices when the equipped-Persona dialog is open.
        else if (ribbon_step == 3 && (c.i[0] == 4 || c.i[0] == 6) && blend.src_rgb == 7 && blend.dst_rgb == 8 &&
                 blend.src_a == 1 && blend.dst_a == 2 && blend.eq_a == 1) {
            ribbon_step = 0;
            const float opaque[4] = {0, 0, 0, 1};
            if (mask_clear(cb, tt, 0, 8, opaque, VkRect2D{{0, 0}, g_pass_extent}))
                g_bound = Bound{};
        } else ribbon_step = 0;
    } else ribbon_step = 0;
#endif

    if (wall_bias) depth_bias_dynamic(cb, false);  // restore the exact state still cached in g_bound.bias
    if (vrs_draw && !cond_this_draw) {
        static uint64_t hits = 0;
        if (++hits == 1 || hits % 10000000 == 0)
            log("p5r VRS diagnostic: %llu draws issued at 2x2", (unsigned long long)hits);
    }
    if (cdiag::on()) {
        const uint64_t rf = replay_frame_id();
        const uint64_t submit = frame_recording_serial();
        const uint64_t drw = g_stats.done + 1;
        const bool is_comb = cdiag::attempt_matches(rf, submit, drw);
        const char* fsh = fs ? fs->hash.c_str() : "-";
        const char* vsh = vs ? vs->hash.c_str() : "-";
        const bool full = !g_state.has_scissor;
        for (uint32_t k = 0; k < tt.color_count && k < 8; k++) {
            const uint64_t tgt = tt.colors[k];
            if (!tgt) continue;
            if (is_comb && k == 0) continue;  // combine_commit records target 0 with its hit number
            GpuImage* ti = image_of(tgt);
            if (!ti) continue;
            const uint32_t cw = full ? ti->width : uint32_t(std::max(0, g_state.scissor[2]));
            const uint32_t ch = full ? ti->height : uint32_t(std::max(0, g_state.scissor[3]));
            cdiag::record_draw(rf, submit, drw, fsh, vsh, tgt, ti,
                               uint64_t(reinterpret_cast<uintptr_t>(ti->image)), ti->width, ti->height, ti->levels,
                               ti->layers, int(ti->format), full ? 1 : 0, full ? 0 : g_state.scissor[0],
                               full ? 0 : g_state.scissor[1], int32_t(cw), int32_t(ch));
        }
        if (is_comb) cdiag::combine_commit(rf, submit, drw, indexed ? 1 : 0, cond_this_draw ? 1 : 0);
    }
    if (fxaa_load_changed && !cond_this_draw) {
        static uint64_t issued = 0;
        if (++issued == 1 || issued % 300 == 0)
            log("p5r FXAA diagnostic: %llu LOAD changes with draw issued", (unsigned long long)issued);
    }
    g_stats.done++;
    if (g_wall && g_wall->f.active >= 0) wall_pass_draw(tt, vs, fs, tex_empty, solid_ui_quad);
    if (nx::nvn::midtrace::enabled() && tt.color_count) {  // batch 39: first RGB write candidate
        const uint64_t rf_t = replay_frame_id();
        const uint64_t pass_t = current_pass_serial();
        const char* fs_t = fs ? fs->hash.c_str() : "-";
        for (uint32_t k = 0; k < tt.color_count && k < 8; k++) {
            GpuImage* img = g_pass_images[k];
            if (!img) continue;
            const unsigned cm = unsigned(g_state.mask.mask[k] & 7);
            nx::nvn::midtrace::first_write(rf_t, pass_t, k, tt.colors[k], img,
                                           uint64_t(reinterpret_cast<uintptr_t>(img->image)), g_stats.done,
                                           fs_t, cm);
        }
    }
    if (g_pass_draws++ == 0 && (exp_render_pass() & 4)) pass_end_only(cb, 9);  // NX_EXP_RP split: one more store and load
    if (gpu_profile_on())
        gpu_profile_count(0, uint64_t(uint32_t(indexed ? c.i[0] : c.i[1])) * uint64_t(std::max(1, c.i[3])));
    g_pass_written |= ((1u << t.color_count) - 1) | (g_state.depth.depth_write || g_state.depth.stencil_test ? 1u << 8 : 0);
    if (!s_pass_linear_noted) {
        s_pass_linear_noted = true;
        for (uint32_t k = 0; k < t.color_count && k < 8; k++) note_linear_target(t.colors[k]);
    }
    // NX_SNAP_FS=<hash>,<hash>[@<first draw>]: also snapshot after draws with those fragment shaders (8 at most, or
    // NX_SNAP_FS_MAX).
    snap_arm_from_file();
    bool snap_by_fs = s_snap_fs.active && g_stats.done >= s_snap_fs.from && s_snap_fs_count < s_snap_fs.max &&
                      ((fs && s_snap_fs.str.find(fs->hash) != std::string::npos) ||
                       s_snap_fs.str.find(vs->hash) != std::string::npos) &&
                      ++s_snap_fs_count;  // the vertex shader's hash matches too
    if ((snap_by_fs || snap_follow(t, vs, fs, g_textures.active_handles()) || debug_snap_wanted(g_stats.done)) && t.color_count && t.colors[0])
        if (GpuImage* snap = image_of(t.colors[0])) draw_end_rendering(cb, 6), debug_snapshot(cb, *snap, g_stats.done);
    if (cdiag::verbose() && (cdiag::cfg().snap_pending_out || cdiag::cfg().block_pending_out)) {
        // C mode 2: the combine output right after the draw (before any later write of this target).
        if (t.color_count && t.colors[0])
            if (GpuImage* snap = image_of(t.colors[0])) {
                draw_end_rendering(cb, 6);
                if (cdiag::cfg().snap_pending_out) {
                    char tag[64];
                    cdiag::snap_tag(tag, sizeof tag, "out", uint32_t(cdiag::cfg().cur_hit));
                    debug_snapshot_tag(cb, *snap, 0xC0DE0000ull + uint64_t(cdiag::cfg().cur_hit), cdiag::cfg().crop,
                                       tag);
                }
                if (cdiag::cfg().block_pending_out) {
                    char tag[64];
                    cdiag::snap_tag(tag, sizeof tag, "oblk", uint32_t(cdiag::cfg().cur_hit));
                    debug_snapshot_tag(cb, *snap, 0xC1DE0000ull + uint64_t(cdiag::cfg().cur_hit),
                                       cdiag::cfg().block_crop, tag);
                }
            }
        cdiag::cfg().snap_pending_out = false;
        cdiag::cfg().snap_hit = false;
        cdiag::cfg().block_pending_out = false;
        cdiag::cfg().block_hit = false;
        cdiag::flush();
    }
    // NX_DUMP_ON_TARGET=<hex NVNtexture*>: every NX_DUMP_FRAMES-th draw into it asks for NX_DUMP_TEXTURES to be read
    // back right after this submit (before later frames change them).
    if (s_dump_target && t.colors[0] == s_dump_target) g_dump_request = ++g_dump_draws;
    // NX_DUMP_ON_FS=<fs hash>[,...]: a draw with one of these fragment shaders dumps its target 0 and what it samples.
    if (s_dump_fs.active && fs && g_frame >= s_dump_fs.from && s_dump_fs.str.find(fs->hash) != std::string::npos && g_dump_draws < 400 &&
        t.colors[0] && image_of(t.colors[0]) && (s_dump_fs.any || image_of(t.colors[0])->view_type == VK_IMAGE_VIEW_TYPE_CUBE ||
                                                           image_of(t.colors[0])->view_type == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY)) {
        debug_dump_add(t.colors[0]);
        for (const ResolvedTexture& r : g_textures.active_resolved()) debug_dump_add(r.texture);
        g_dump_request = ++g_dump_draws;
    }
    trace_draw(t, mode, indexed, c, vs, fs, g_textures.active_bindings(), g_textures.active_handles());
    g_draw_prof.bind_vk += draw_fast_ticks() - t_after_pipe;
    return true;
}

}  // namespace

// A game that knows nobody reads its linear targets for a while pauses their copies (P5R: during films, whose
// screen hides the 3D its culling serves; ~1.5 ms of the render thread per frame on the Adreno 610).
void linear_write_back_pause(bool paused) { g_linear_paused.store(paused, std::memory_order_relaxed); }

void linear_targets_write_back(VkCommandBuffer cb) {  // before the submit ends, outside any pass
    if (g_linear_targets.empty()) return;
    static uint64_t bytes = 0, next_log = 0;
    struct Copy {
        GpuImage* img;
        const Texture* tx;
        uint32_t texel;
    };
    static thread_local std::vector<Copy> todo;
    todo.clear();
    for (uint64_t texture : g_linear_targets) {
        const Texture* tx = get<Texture>(texture);
        GpuImage* img = tx ? image_of(texture) : nullptr;
        if (!img || !img->image || img->alpha_from_r || !(img->aspect & VK_IMAGE_ASPECT_COLOR_BIT) ||
            img->layout == VK_IMAGE_LAYOUT_UNDEFINED || img->width != tx->width || img->height != tx->height ||
            tx->target != 1)
            continue;
        uint32_t bw = 1, bh = 1, texel = 0;
        format_block(tx->format, bw, bh, texel);
        if (bw != 1 || bh != 1 || !texel || tx->stride % texel || tx->stride < tx->width * texel) continue;
        todo.push_back({img, tx, texel});
    }
    g_linear_targets.clear();
    if (todo.empty()) return;
    gpu_gap_writeback_begin(cb);
    // Optional P5R depth-pyramid readback: borrow one cached buffer for the complete submit or use the ring.
    Upload cached{};
    uint64_t offsets[7] = {};
    bool use_cached = false;
    uint32_t mali_width = 0, mali_height = 0;
#if defined(__ANDROID__) && defined(NX_P5R)
    const char* resolution = std::getenv("NX_3D_RES");
    const char* cached_option = std::getenv("NX_P5R_CACHED_READBACK");
    const char* handheld = std::getenv("NX_HANDHELD");
    if (resolution && is_mali()) {
        if (std::strcmp(resolution, "2560x1440") == 0) { mali_width = 1280; mali_height = 720; }
        if (std::strcmp(resolution, "1920x1080") == 0) { mali_width = 960; mali_height = 540; }
        if (std::strcmp(resolution, "1280x720") == 0) { mali_width = 640; mali_height = 360; }
        if (std::strcmp(resolution, "960x540") == 0) { mali_width = 480; mali_height = 270; }
    }
    use_cached = (!handheld || std::strcmp(handheld, "0") == 0) &&
                 (mali_width || (resolution && std::strcmp(resolution, "3840x2160") == 0)) &&
                 (!cached_option || std::strcmp(cached_option, "0") != 0);
#endif
    if (plat::kDiagnostics && (live_flags() & kLiveP5rReadback)) {
        const char* option = std::getenv("NX_P5R_CACHED_READBACK");
        if (!option || std::strcmp(option, "0") != 0) use_cached = true;
    }
    if (plat::kDiagnostics && (live_flags() & kLiveP5rReadback) && todo.size() == 6) {
        static bool reported = false;
        if (!reported) {
            reported = true;
            for (const Copy& c : todo)
                log("p5r cached candidate: %ux%u stride=%u format=%u texel=%u", c.tx->width, c.tx->height,
                    c.tx->stride, unsigned(c.img->format), c.texel);
        }
    }
    // A crowded field may submit one unrelated target alongside the six depth levels.
    if (use_cached && (todo.size() == 6 || (mali_width && todo.size() == 7))) {
        uint32_t widths[6] = {mali_width ? mali_width : 1920u};
        uint32_t heights[6] = {mali_height ? mali_height : 1080u};
        for (unsigned i = 1; i < 6; ++i) {
            widths[i] = (widths[i - 1] + 1) / 2;
            heights[i] = (heights[i - 1] + 1) / 2;
        }
        unsigned seen = 0;
        uint64_t total = 0;
        bool pyramid = true;
        for (size_t k = 0; k < todo.size(); ++k) {
            const Copy& c = todo[k];
            offsets[k] = UINT64_MAX;
            unsigned level = 0;
            while (level < 6 && (c.tx->width != widths[level] || c.tx->height != heights[level])) ++level;
            if (level == 6) continue;
            if ((seen & (1u << level)) || c.img->format != VK_FORMAT_R32_SFLOAT ||
                c.texel != 4) {
                pyramid = false;
                break;
            }
            seen |= 1u << level;
            // Vulkan leaves row padding untouched. Keep padded levels on the original ring.
            if (level < 3 && c.tx->stride == uint64_t(c.tx->width) * 4) {
                offsets[k] = (total + 15) & ~15ull;
                total = offsets[k] + uint64_t(c.tx->stride) * (c.tx->height - 1) + uint64_t(c.tx->width) * 4;
            }
        }
        if (pyramid && seen == 63) cached = frame_cached_readback_alloc(total);
    }
    // One barrier into the copies and one out of them. Stack buffers avoid per-submit heap allocations.
    constexpr size_t kStackBarriers = 16;
    VkImageMemoryBarrier to_stack[kStackBarriers];
    VkImageMemoryBarrier back_stack[kStackBarriers];
    std::vector<VkImageMemoryBarrier> to_heap, back_heap;
    VkImageMemoryBarrier* to = to_stack;
    VkImageMemoryBarrier* back = back_stack;
    if (todo.size() > kStackBarriers) {
        to_heap.resize(todo.size());
        back_heap.resize(todo.size());
        to = to_heap.data();
        back = back_heap.data();
    }
    for (size_t k = 0; k < todo.size(); k++) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = todo[k].img->image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
        b.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        b.oldLayout = todo[k].img->layout, b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        to[k] = b;
        b.srcAccessMask = 0, b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b.newLayout = todo[k].img->layout;
        back[k] = b;
    }
    p_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                   VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, uint32_t(todo.size()), to);
    const bool verify = cached.buffer && frame_cached_verify_begin();
    for (size_t k = 0; k < todo.size(); ++k) {
        const Copy& c = todo[k];
        const uint64_t size = uint64_t(c.tx->stride) * (c.tx->height - 1) + uint64_t(c.tx->width) * c.texel;
        Upload up = cached.buffer && offsets[k] != UINT64_MAX
                        ? Upload{cached.buffer, offsets[k], cached.ptr + offsets[k]} : upload_alloc(size, 16);
        VkBufferImageCopy r{};
        r.bufferOffset = up.offset;
        r.bufferRowLength = c.tx->stride / c.texel;
        r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        r.imageExtent = {c.tx->width, c.tx->height, 1};
        p_vkCmdCopyImageToBuffer(cb, c.img->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, up.buffer, 1, &r);
        if (verify && offsets[k] != UINT64_MAX) {
            Upload reference = upload_alloc(size, 16);
            r.bufferOffset = reference.offset;
            p_vkCmdCopyImageToBuffer(cb, c.img->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, reference.buffer, 1, &r);
            frame_cached_verify_add(up.ptr, reference.ptr, size);
            up.ptr = reference.ptr;  // the original ring remains the writeback source during verification
        }
        g_late_write_backs.push_back({up.ptr, reinterpret_cast<uint8_t*>(c.tx->memory), size, nullptr});
        g_linear_copies++, bytes += size;
    }
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};  // the copies, for the host once the fence signals
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    p_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                           0, 1, &mb, 0, nullptr, uint32_t(todo.size()), back);
    gpu_gap_writeback_end(cb);
    if (g_frame >= next_log) {
        next_log = g_frame + 600;
        log("nvn: linear render targets written back: %llu copies, %.2f MB so far", (unsigned long long)g_linear_copies,
            double(bytes) / 1e6);
    }
}

void draw_end_submit() {  // after the submit's fence: compute results to guest memory, debug snapshots
    if (nx::nvn::midtrace::enabled())
        nx::nvn::midtrace::frame_end(replay_frame_id(), 0, 0, 0);  // batch 40: per-RF end (scene only)
    debug_snapshots_write();
    cdiag::trunc_log();  // v3: explicit truncation counters at the end of each submit
    for (const WriteBack& w : draw_take_late_write_backs()) apply_write_back(w);  // synchronous submits only
    for (const WriteBack& w : draw_take_write_backs()) {
        trace_nan_write_back(w.from, w.to, w.size);
        apply_write_back(w);
    }
}

// The linear targets' copies (linear_targets_write_back): unlike compute results, which the next submits may read and
// are waited for, the CPU reads them frames later (P5R's culling), so they land when the submit retires on its own
// and the pipeline never waits for them: waited for, they cost the 3D title 11.5 -> 9.8 fps on the Adreno 610.
std::vector<WriteBack> draw_take_late_write_backs() {
    std::vector<WriteBack> v;
    v.swap(g_late_write_backs);
    return v;
}

std::vector<WriteBack> draw_take_write_backs() {  // an asynchronous submit copies them when it is retired
    std::vector<WriteBack> v = written_take();  // one per written range (disjoint), then NX_COMPUTE_SEPARATE's
    v.insert(v.end(), separate_write_backs().begin(), separate_write_backs().end());
    separate_write_backs().clear();
    return v;
}

// One bounded line per candidate attachment. 32 cells are row 14 then 15, each 160 pixels.
// keep is an exact 10:10:10 RGB match count per cell (00..a0), not equality of rounded means.
void wall_report(const WallSlot& slot, unsigned index, unsigned k, unsigned valid) {
    const WallFrame& f = slot.f;
    const WallPass& p = f.passes[index];
    const unsigned base = index * 4 + 2 * k;
    const bool entry = valid & (1u << base), exit = valid & (2u << base);
    const WallRows& in = slot.rows[base];
    const WallRows& out = slot.rows[base + 1];
    int kept = entry && exit ? 0 : -1;
    int bridge = -1;
    const WallRows* prior = nullptr;
    bool found = false;
    for (unsigned j = index; j > 0 && !found; --j) {
        const WallPass& prev = f.passes[j - 1];
        for (unsigned c = 0; c < 2; ++c) {
            if (!(prev.slots & (1u << c)) || prev.c[c].image != p.c[k].image) continue;
            const unsigned id = (j - 1) * 4 + 2 * c + 1;
            if (entry && prev.c[c].guest == p.c[k].guest && (valid & (1u << id))) {
                prior = &slot.rows[id];
                bridge = 0;
            }
            found = true;  // never bridge over a missing sample or alias
            break;
        }
    }
    constexpr char hex[] = "0123456789abcdef";
    char grid[3][65]{};
    auto emit = [&](unsigned field, unsigned cell, unsigned value) {
        grid[field][2 * cell] = hex[value >> 4];
        grid[field][2 * cell + 1] = hex[value & 15];
    };
    auto luma = [](uint32_t v) {
        return (54 * ((v >> 2) & 255) + 183 * ((v >> 12) & 255) + 19 * ((v >> 22) & 255)) >> 8;
    };
    for (unsigned cell = 0; cell < 32; ++cell) {
        unsigned a = 0, b = 0, same = 0;
        const unsigned row = cell / 16, x = (cell % 16) * 160;
        for (unsigned j = x; j < x + 160; ++j) {
            const uint32_t v = entry ? in.pixels[row][j] : 0;
            const uint32_t w = exit ? out.pixels[row][j] : 0;
            a += luma(v);
            b += luma(w);
            same += ((v ^ w) & 0x3fffffffu) == 0;
            if (prior) bridge += ((prior->pixels[row][j] ^ v) & 0x3fffffffu) == 0;
        }
        if (entry) emit(0, cell, (a + 80) / 160);
        if (exit) emit(1, cell, (b + 80) / 160);
        if (kept >= 0) {
            kept += int(same);
            emit(2, cell, same);
        }
    }
    using U = unsigned long long;
    const WallAttachment& a = p.c[0];
    const WallAttachment& b = p.c[1];
    const WallAttachment& z = p.depth;
    const unsigned link = (p.c[k].guest == f.world ? 1u : 0u) | (p.c[k].image == f.image ? 2u : 0u);
    log("wall pass: rf %llu i=%u pass=%llu slot=%u link=%u valid=%x end=%d "
        "c0=%llx/%llx/f%x/v%u/%c c1=%llx/%llx/f%x/v%u/%c depth=%llx/%llx/f%x/v%u/%c "
        "draw=%llu,%llu vs=%s,%s fs=%s,%s mask=%02x,%02x,%02x rgb_on=%u,%u "
        "bridge=%d kept=%d in=%s out=%s keep=%s", U(f.rf), index, U(p.serial), k, link, (valid >> base) & 3u, p.ended,
        U(a.guest), U((uintptr_t)a.image), a.nvn, a.format, a.load, U(b.guest), U((uintptr_t)b.image), b.nvn, b.format,
        b.load, U(z.guest), U((uintptr_t)z.image), z.nvn, z.format, z.load, U(p.first.id), U(p.last.id),
        p.first.vs, p.last.vs, p.first.fs, p.last.fs, p.first.mask, p.last.mask, p.mask, p.writes[0], p.writes[1],
        bridge, kept, entry ? grid[0] : "-", exit ? grid[1] : "-", kept >= 0 ? grid[2] : "-");
}

// Poll after the window too. retire_oldest copies the tagged bytes before advancing frame_completed.
void wall_grid_report(const WallSlot& slot, unsigned valid, bool anchor) {
    const WallFrame& f = slot.f;
    const auto& pre = f.passes[0];
    const auto& mid = f.passes[1];
    const auto& world = f.passes[2];
    const bool linked = anchor && f.count == 4 && mid.slots == 4 && mid.serial == pre.serial + 1 &&
        world.serial == mid.serial + 1 && pre.depth.image == mid.depth.image && mid.depth.image == world.depth.image &&
        world.c[0].guest == f.world && world.c[0].image == f.image && f.consumers && f.inputs == 23 &&
        f.lights[0] == 12 && f.lights[1] == 11 && mid.last.id - mid.first.id == 22;
    using U = unsigned long long;
    log("wall link: rf %llu ok=%d mask=%x mid=%llu/%llx/%llx fs=%u,%u inputs=%u consumers=%u",
        U(f.rf), linked && (valid >> kGridBase) == 15 && !(f.wanted & ~valid) && !f.overflow && !f.extra_slots,
        valid >> kGridBase, U(mid.serial), U(mid.c[0].guest), U((uintptr_t)mid.c[0].image),
        f.lights[0], f.lights[1], f.inputs, f.consumers);
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned k = 0; k < 4; ++k) {
        if (!(valid & (1u << (kGridBase + k)))) continue;
        // x=340+40*c, y=24+48*r. Four rows per line stay below the 2048-byte logger limit.
        for (unsigned row = 0; row < 30; row += 4) {
            char line[4 * 48 * 8 + 1];
            char* out = line;
            for (unsigned y = row; y < std::min(row + 4, 30u); ++y) {
                for (unsigned x = 20; x < 1920; x += 40) {
                    uint32_t v = slot.grids[k].pixels[y][x];
                    for (int b = 28; b >= 0; b -= 4) *out++ = hex[(v >> b) & 15];
                }
            }
            *out = 0;
            log("wall grid: rf %llu k=%u row=%u %s", U(f.rf), k, row, line);
        }
    }
}

// One fixed-field line per RF for the NX_WALL_CONTROL=summary and =cpu diagnostics. Both modes print the
// same fields so their log volume and parse path stay comparable.
unsigned s_ctrl_summary_rfs = 0, s_ctrl_summary_missing = 0;
unsigned s_ctrl_noread_rfs = 0, s_ctrl_noread_eligible = 0, s_ctrl_noread_alloc_bytes = 0;

void wall_control_line(WallFrame& f, bool busy, unsigned valid, bool anchor, uint64_t dt_us, uint64_t cpu_us) {
    const WallControl wc = wall_control();
    const uint64_t in = debug_script_input_rf();
    const bool has_in = in != UINT64_MAX && f.rf >= in;
    const unsigned missing = (wc == WallControl::Summary) ? unsigned(__builtin_popcount(f.wanted & ~valid)) : 0u;
    using U = unsigned long long;
    log("wall control: mode=%s rf=%llu rel=%lld n=%u overflow=%u extra=%u inputs=%u consumers=%u lights=%u,%u "
        "wanted=%x eligible=%x queued=%x full=%x missing=%u req=%u alloc=%u alloc_fail=%u barriers=%u copies=%u "
        "fills=%u wb=%u valid=%x anchor=%d busy=%d dt_us=%llu cpu_us=%llu",
        wall_control_name(wc), U(f.rf), has_in ? (long long)(f.rf - in) : -1ll, f.count, f.overflow, f.extra_slots,
        f.inputs, f.consumers, f.lights[0], f.lights[1], f.wanted, f.eligible, f.queued, f.full, missing, f.req_bytes,
        f.alloc_bytes, f.alloc_fail, f.barriers, f.copies, f.fills, f.delayed_wb, valid, anchor ? 1 : 0, busy ? 1 : 0,
        U(dt_us), U(cpu_us));
}

void wall_stage_present(uint64_t rf) {
    static uint64_t last_ns = 0;
    const uint64_t now = plat::monotonic_ns();
    const uint64_t dt = last_ns ? (now - last_ns) / 1000 : 0;
    last_ns = now;
    WallSlot* slots = wall_slots();
    WallFrame& cur = slots[rf % 8].f;
    const WallControl wc = wall_control();
    if (cur.busy && cur.rf == rf) {
        cur.presented = true;
        cur.present_us = dt;
    } else if (debug_script_probe_frame(rf)) {
        if (wc == WallControl::Off) {
            log("wall stage: rf %llu ok=0 n=0 busy=%d dt_us=%llu", (unsigned long long)rf, cur.busy, (unsigned long long)dt);
        } else {
            const uint64_t t0 = plat::monotonic_ns();
            WallFrame empty{};
            empty.rf = rf;
            wall_control_line(empty, cur.busy, 0, false, dt, (plat::monotonic_ns() - t0) / 1000);
        }
    }
    for (unsigned i = 0; i < 8; ++i) {
        WallFrame& f = slots[i].f;
        if (!f.busy || !f.presented) continue;
        const uint64_t start = plat::monotonic_ns();
        if (wall_no_readback(wc)) {
            // cpu/alloc/barrier/copy/fill: no host destination and no delayed read-back; release the slot once
            // its presentation has been seen, never reading pixels or tags from an earlier RF. fill still
            // records the CPU tag clear and the GPU tag fill, but nothing is read back here.
            wall_control_line(f, true, 0, false, f.present_us, (plat::monotonic_ns() - start) / 1000);
            s_ctrl_noread_rfs++, s_ctrl_noread_eligible += unsigned(__builtin_popcount(f.eligible));
            s_ctrl_noread_alloc_bytes += f.alloc_bytes;
            f.busy = false;
            if (f.rf == debug_script_probe_last_rf()) {
                log("wall control end: mode=%s rfs=%u eligible_copy_count=%u alloc_bytes=%u last_rf=%llu",
                    wall_control_name(wc), s_ctrl_noread_rfs, s_ctrl_noread_eligible, s_ctrl_noread_alloc_bytes,
                    (unsigned long long)f.rf);
                s_ctrl_noread_rfs = 0, s_ctrl_noread_eligible = 0, s_ctrl_noread_alloc_bytes = 0;
            }
            continue;
        }
        if (f.serial > frame_completed()) continue;
        unsigned tags = 0;
        for (unsigned k = 0; k < f.count * 4; ++k)
            if ((f.queued & (1u << k)) && slots[i].rows[k].tag == wall_tag(f.rf, k)) tags |= 1u << k;
        for (unsigned k = 0; k < slots[i].grids.size(); ++k)
            if ((f.queued & (1u << (kGridBase + k))) && slots[i].grids[k].tag == wall_tag(f.rf, kGridBase + k))
                tags |= 1u << (kGridBase + k);
        unsigned valid = tags;
        bool anchor = false;
        for (unsigned j = 0; j < f.count; ++j) {
            const WallPass& p = f.passes[j];
            if (!p.ended) valid &= ~(15u << (4 * j));
            if (f.p0_draw && p.serial == f.p0_pass && f.p0_first && (valid & (1u << (4 * j)))) anchor = true;
            if (wc == WallControl::Off)
                for (unsigned k = 0; k < 2; ++k)
                    if (p.slots & (1u << k)) wall_report(slots[i], j, k, valid);
        }
        if (wc == WallControl::Summary) {
            // Explicitly no wall_report / wall grid pixel lines: one summary line covers this RF.
            wall_control_line(f, true, valid, anchor, f.present_us,
                              (plat::monotonic_ns() - start) / 1000 + f.record_ns / 1000);
            const unsigned miss = unsigned(__builtin_popcount(f.wanted & ~valid));
            s_ctrl_summary_rfs++, s_ctrl_summary_missing += miss;
            f.busy = false;
            if (f.rf == debug_script_probe_last_rf()) {
                log("wall control end: mode=summary rfs=%u missing_tags=%u last_rf=%llu",
                    s_ctrl_summary_rfs, s_ctrl_summary_missing, (unsigned long long)f.rf);
                s_ctrl_summary_rfs = 0, s_ctrl_summary_missing = 0;
            }
            continue;
        }
        if (wall_grid_enabled()) wall_grid_report(slots[i], valid, anchor);
        const unsigned missing = unsigned(__builtin_popcount(f.wanted & ~valid));
        using U = unsigned long long;
        log("wall stage: rf %llu ok=%d n=%u cap=%u overflow=%u extra=%u wanted=%x full=%x queued=%x tag=%x "
            "valid=%x missing=%u p0=%llu/%llu anchor=%d world=%llx/%llx dt_us=%llu cpu_us=%llu",
            U(f.rf), anchor && !missing && !f.overflow && !f.extra_slots, f.count, kWallPasses, f.overflow, f.extra_slots,
            f.wanted, f.full, f.queued, tags, valid, missing, U(f.p0_draw), U(f.p0_pass), anchor,
            U(f.world), U((uintptr_t)f.image), U(f.present_us), U((f.record_ns + plat::monotonic_ns() - start) / 1000));
        f.busy = false;
    }
}

void draw_begin_submit() {
    init_draw_env_once();
    wall_mid_trace_bind();  // batch 39: bind the shared recorder sink once
    if (nx::nvn::midtrace::enabled()) {
        const uint64_t rf_s = replay_frame_id();
        nx::nvn::midtrace::rf_enter(rf_s);  // batch 40: a new RF settles the previous one
        if (nx::nvn::midtrace::input_marker_take())
            nx::nvn::midtrace::begin_scene(rf_s);  // ordinary A seen -> scene window
    }
    g_wall = nullptr;
    if (wall_stage_stats()) {
        const uint64_t rf = replay_frame_id();
        if (debug_script_probe_frame(rf)) {
            WallSlot& slot = wall_slots()[rf % 8];
            if (!slot.f.busy) {
                if (wall_grid_enabled() && !wall_no_readback(wall_control())) slot.grids.resize(4);
                slot.f = WallFrame{};
                slot.f.busy = true;
                slot.f.rf = rf;
            }
            if (slot.f.rf == rf) g_wall = &slot;
        }
    }
    s_cached_pv = UINT64_MAX, s_cached_pf = UINT64_MAX;
    s_cached_shaders = nullptr, s_cached_vs = nullptr, s_cached_fs = nullptr, s_cached_layout = nullptr;
    g_rendering = false;
    g_pass_cb = VK_NULL_HANDLE;
    s_pass_targets_ver = 0;
    s_format_targets_ver = 0;
    g_linear_targets.clear(), g_late_write_backs.clear();
    g_vertex_pending = false, g_vertex_visible_at = g_pass_serial;  // each command buffer begins with a full barrier
    g_bound = Bound{};  // a new command buffer
    s_vrs_cb = VK_NULL_HANDLE;
    s_vrs_coarse = false;
    g_last_compute_pipeline = VK_NULL_HANDLE;
    g_compute_barrier_pending = false;
    submit_lists_reset();
    sets_begin_submit();
    clears_begin_submit();
    g_submit_ns = plat::monotonic_ns();
    dedup_reset();
    cache_begin_submit();
    pipeline_begin_submit();
}

uint64_t recorded_draws();

void draw_log_stats() {
    if (nx::nvn::midtrace::enabled()) {
        static bool mid_summary_done = false;
        if (!mid_summary_done) { mid_summary_done = true; nx::nvn::midtrace::summary(); }
    }
    if (g_vertex_barriers) log("nvn passes: %llu vertex-read barriers (G4)", (unsigned long long)g_vertex_barriers);
    dedup_log();
    cache_log();
    render_pass_log();
    written_log();
    sampled_ready_log();
    sets_log();
    if (g_state_set + g_state_kept)
        log("nvn: draw state: %llu binds and sets recorded, %llu already in place", (unsigned long long)g_state_set,
            (unsigned long long)g_state_kept);
    g_state_set = g_state_kept = 0;
    clears_log();
    occlusion_log();
    log("nvn passes ended: %llu submit end, %llu draw, %llu dispatch, %llu clear of other targets, %llu clear larger than "
        "the pass, %llu copy, %llu snapshot, %llu SetRenderTargets", (unsigned long long)g_pass_ends[0],
        (unsigned long long)g_pass_ends[1], (unsigned long long)g_pass_ends[2], (unsigned long long)g_pass_ends[3],
        (unsigned long long)g_pass_ends[4], (unsigned long long)g_pass_ends[5], (unsigned long long)g_pass_ends[6],
        (unsigned long long)g_pass_ends[7]);
    Stats& t = g_stats;
    log("nvn draws: %llu recorded, %llu replayed:", (unsigned long long)recorded_draws(), (unsigned long long)t.total);
    log("nvn draws: %llu total, %llu done, %llu no program, %llu no vertex shader, %llu no pipeline, %llu no indices",
        (unsigned long long)t.total, (unsigned long long)t.done, (unsigned long long)t.no_program,
        (unsigned long long)t.no_vertex, (unsigned long long)t.no_pipeline, (unsigned long long)t.no_indices);
    log("nvn passes: %llu ended by a draw's texture uploads or layout changes, %llu by new targets, %llu dispatches",
        (unsigned long long)t.breaks_textures, (unsigned long long)t.breaks_targets, (unsigned long long)t.dispatches);
    static uint64_t s_prev_total = 0, s_prev_done = 0, s_prev_breaks_tex = 0, s_prev_linear = 0;
    static uint64_t s_prev_dc = 0, s_prev_bloom = 0;
    const uint64_t d_total = t.total - s_prev_total;
    const uint64_t d_done = t.done - s_prev_done;
    const uint64_t d_btex = t.breaks_textures - s_prev_breaks_tex;
    const uint64_t d_lin = g_linear_copies - s_prev_linear;
    const uint64_t d_dc = g_dont_care_loads - s_prev_dc;
    const uint64_t d_bloom = g_bloom_blur_skipped - s_prev_bloom;
    s_prev_total = t.total, s_prev_done = t.done, s_prev_breaks_tex = t.breaks_textures, s_prev_linear = g_linear_copies;
    s_prev_dc = g_dont_care_loads, s_prev_bloom = g_bloom_blur_skipped;
    log("nvn window: +%llu draws (%llu done, %llu occluded), +%llu tex-breaks, +%llu linear write-backs, +%llu dont_care, +%llu bloom_skip",
        (unsigned long long)d_total, (unsigned long long)d_done,
        (unsigned long long)(d_total >= d_done ? d_total - d_done : 0),
        (unsigned long long)d_btex, (unsigned long long)d_lin,
        (unsigned long long)d_dc, (unsigned long long)d_bloom);
    {
        static uint64_t s_prev_prof_frame = 0;
        const uint64_t cur_prof_frame = g_frame.load(std::memory_order_relaxed);
        const uint64_t d_frames = std::max<uint64_t>(1, cur_prof_frame - s_prev_prof_frame);
        s_prev_prof_frame = cur_prof_frame;
        const double inv_f = 1.0 / double(d_frames);
        const double p_prog = draw_ticks_to_ms(g_draw_prof.prog) * inv_f;
        const double p_tex = draw_ticks_to_ms(g_draw_prof.tex) * inv_f;
        const double p_pass = draw_ticks_to_ms(g_draw_prof.pass) * inv_f;
        const double p_sets = draw_ticks_to_ms(g_draw_prof.sets) * inv_f;
        const double p_in = draw_ticks_to_ms(g_draw_prof.inputs) * inv_f;
        const double p_pipe = draw_ticks_to_ms(g_draw_prof.pipe) * inv_f;
        const double p_bvk = draw_ticks_to_ms(g_draw_prof.bind_vk) * inv_f;
        const double p_disp = draw_ticks_to_ms(g_draw_prof.dispatch) * inv_f;
        const double p_occl = draw_ticks_to_ms(g_draw_prof.occl_skip) * inv_f;
        const double p_uub = draw_ticks_to_ms(g_draw_prof.uub) * inv_f;
        const double p_sum = p_prog + p_tex + p_pass + p_sets + p_in + p_pipe + p_bvk;
        log("nvn profile (ms/frame over %llu): draw %.2f (prog %.2f, tex %.2f, pass %.2f, build_sets %.2f, inputs %.2f, pipe %.2f, bind+vk %.2f), dispatch %.2f, occl_skip %.2f, uub %.2f | pipe hits: fast %llu, mru8 %llu, full %llu",
            (unsigned long long)d_frames, p_sum, p_prog, p_tex, p_pass, p_sets, p_in, p_pipe, p_bvk, p_disp, p_occl, p_uub,
            (unsigned long long)g_draw_prof.pipe_fast_hits,
            (unsigned long long)g_draw_prof.pipe_mru_hits,
            (unsigned long long)g_draw_prof.pipe_full_hits);
        log("nvn compute pipeline: %llu binds, %llu retained", (unsigned long long)g_draw_prof.compute_binds,
            (unsigned long long)g_draw_prof.compute_kept);
        g_draw_prof = {};
    }
}

void pass_end_only(VkCommandBuffer cb, int reason) {
    if (reason != 2 /* Compute */) flush_compute_barrier(cb);
    if (reason != 2 || g_rendering) g_last_compute_pipeline = VK_NULL_HANDLE;
    if (!g_rendering) return;
    g_pass_ends[reason & 7]++, trace_pass("end: reason", g_pass, uint32_t(reason), 0);
    if (g_render_pass)
        p_vkCmdEndRenderPass(cb);
    else
        p_vkCmdEndRendering(cb);
    gpu_busy_pass_end(cb);
    g_rendering = false;
    s_pass_fresh_bake = false;
    s_pass_targets_ver = 0;
    g_bound = Bound{};
    g_bound.cb = cb;
    sets_invalidate_bound();
    // What the pass wrote is read by what follows (sampled, copied, loaded by the next pass), and what it sampled may
    // be rendered over next. The images stay GENERAL, so transition() records no barrier. Metal (MoltenVK) and the
    // Intel driver ordered passes anyway; NVIDIA overlaps them, and later passes read half-written tiles: the course
    // HUD in blocks (DEBUG-2 #71). NX_NO_PASS_BARRIER=1: none, as before (bisecting).
    // Narrow (PHASE4.md G4; NX_PASS_BARRIER_NARROW=1): the later stages only, so the next pass's vertex work and
    // binning may start while this one finishes. A draw whose vertex shader samples a rendered image gets a barrier
    // of its own first (vertex_read_barrier). By default ALL_COMMANDS, as before.
    static const bool no_barrier = std::getenv("NX_NO_PASS_BARRIER") != nullptr;
    if (!no_barrier) {
        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                           VK_ACCESS_SHADER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        VkPipelineStageFlags dst = narrow_pass_barrier()
                                       ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                             VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
                                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT
                                       : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        p_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, dst, 0, 1, &mb, 0, nullptr, 0, nullptr);
        g_vertex_pending |= narrow_pass_barrier();
    }
    if (g_wall_light_sync_active) {
        wall_light_sync(cb, 1);
        g_wall_light_sync_active = false;
    }
    g_pass_serial++;
    for (uint32_t k = 0; k < 9; k++)  // this pass's targets only (the other slots may name freed images)
        if ((k < g_pass.color_count || (k == 8 && g_pass.depth)) && g_pass_images[k])
            g_pass_images[k]->rendered_at = g_pass_serial;
    if (g_wall && g_wall->f.active >= 0) wall_pass_end(cb);
    gpu_profile_mark(cb, "outside passes (clears, uploads, copies)");
}
void draw_end_rendering(VkCommandBuffer cb, int reason) {  // and the pending clears (nvn_clears.cpp)
    pass_end_only(cb, reason);
    clears_flush_reason(reason >= 0 && reason < 10 ? reason : 14);
    clears_flush(cb);
}
bool pass_open() { return g_rendering; }
// A layout change (and the clear or upload after it) about to be recorded while a pass is open in the same command
// buffer: Vulkan allows neither inside a render pass instance (VUID-vkCmdPipelineBarrier-None-07889,
// VUID-vkCmdClearColorImage-renderpass). Textures made or first filled while the draw's descriptor sets are built
// (sampled_ready said ready, ensure_contents then cleared it; a new dummy) did it on P5R's title, and the PowerVR
// driver crashed at the pass's vkCmdEndRenderPass. The pass ends first; the draw begins a new one.
void pass_end_for_transfer(VkCommandBuffer cb) {
    if (!g_rendering || cb != g_pass_cb) return;
    static uint64_t n = 0;
    if (n++ < 8) log("nvn/vk: a layout change inside a pass (%llu so far): the pass ends first", (unsigned long long)n);
    draw_end_rendering(cb, 5);
}
bool pass_open_on(const Targets& t) { return g_rendering && targets_same(g_pass, t); }
VkExtent2D pass_extent() { return g_pass_extent; }
void pass_begin(VkCommandBuffer cb, const Targets& t) {
    s_pass_targets_ver = 0;
    begin_rendering(cb, t);
}
// After a clear inside the pass (nvn_clears.cpp). A masked one is a fullscreen draw with its own pipeline, viewport
// and scissor (nvn_mask_clear.cpp): the next draw sets everything again.
void pass_mark_written(uint32_t bits) { g_pass_written |= bits, g_bound = Bound{}, sets_invalidate_bound(); }

void replay::flush_compute_barrier(VkCommandBuffer cb) {
    if (!g_compute_barrier_pending || cb == VK_NULL_HANDLE) return;
    g_compute_barrier_pending = false;
    gpu_gap_barrier();
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT |
                       VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                       VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                       VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
    const VkPipelineStageFlags dst_stages = VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT |
                                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                                           VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT |
                                           VK_PIPELINE_STAGE_TRANSFER_BIT;
    p_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, dst_stages, 0, 1, &mb, 0,
                           nullptr, 0, nullptr);
}

bool replay::pass_wrote(const GpuImage* img) {
    if (!g_rendering || !img) return false;
    uint32_t hit = g_pass.depth && g_pass_images[8] == img ? 1u << 8 : 0;
    for (uint32_t c = 0; c < g_pass.color_count; c++)
        if (g_pass.colors[c] && g_pass_images[c] == img) hit |= 1u << c;
    return (hit & g_pass_written) != 0;
}

uint64_t submit_start_ns() { return g_submit_ns; }

// Entry points of the draws and dispatches for draw_command (nvn_draw_state.cpp).
bool draw_call(VkCommandBuffer cb, const Targets& t, uint32_t mode, bool indexed, const Cmd& c) {
    return draw(cb, t, mode, indexed, c);
}
void dispatch_call(VkCommandBuffer cb, const Cmd& c) { dispatch(cb, c); }
void note_uub_ticks(uint64_t ticks) { g_draw_prof.uub += ticks; }

uint64_t draw_take_dump_request() {
    uint64_t r = g_dump_request;
    g_dump_request = 0;
    return r;
}

}  // namespace nx::nvn
