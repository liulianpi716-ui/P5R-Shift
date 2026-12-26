// NVN copies between textures (docs/NVN.md, N6). nvnCommandBufferCopyTextureToTexture(cmd, const NVNtexture* src,
// const NVNtextureView* srcView, const NVNcopyRegion* srcRegion, const NVNtexture* dst, const NVNtextureView* dstView,
// const NVNcopyRegion* dstRegion, int copyFlags) (Wonder's call sites). NVNcopyRegion {int x, y, z, width, height,
// depth}; for array textures z/depth are layers. Flags: 1 linear filter, 4/8/16 mirror x/y/z (2 selects the 2D
// engine: no difference here). Replayed as a vkCmdCopyImage when formats and sizes match, else a vkCmdBlitImage.
// Wonder copies its frame into a texture for screen transitions (the opening's cloud wipe).
// Copies within one image (another level or layer, or another rectangle of the same one: blur chains, mips, atlases;
// textures over one storage share an image since #36) are replayed with the image in GENERAL, as Vulkan allows when
// the regions do not overlap; overlapping ones are dropped (G10). NX_COPY_NO_SAME_IMAGE=1: all dropped, the old way.
// P5R also fills textures from buffers and clears them outside passes (CopyBufferToTexture, ClearTexture, below).
#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "nvn_draw_state.h"
#include "nvn_pipeline.h"
#include "nvn_ultrawide.h"
#include "nvn_vk.h"
#include "nvn_cdiag.h"
#include "nvn_r32f.h"

namespace nx::nvn {

using namespace vk;

namespace {

struct CopyInfo {
    ViewInfo src_view, dst_view;
    int32_t src[6] = {}, dst[6] = {};
    uint32_t flags = 0;
};

void CopyTextureToTexture(CPU& c) {
    CopyInfo info;
    info.src_view = read_view(c, c.x[2]);
    info.dst_view = read_view(c, c.x[5]);
    for (int k = 0; k < 6; k++) {
        info.src[k] = c.x[3] ? ld<int32_t>(c.x[3] + 4ull * k) : 0;
        info.dst[k] = c.x[6] ? ld<int32_t>(c.x[6] + 4ull * k) : 0;
    }
    info.flags = uint32_t(c.x[7]);
    Cmd cmd{Cmd::CopyTextureToTexture};
    cmd.a[0] = c.x[1], cmd.a[1] = c.x[4];
    record(c.x[0], cmd, &info, sizeof info);
}

// nvnCommandBufferCopyBufferToTexture(cmd, NVNbufferAddress src, const NVNtexture* dst, const NVNtextureView* dstView,
// const NVNcopyRegion* dstRegion, int flags): how P5R loads every texture (a staging buffer it reuses after waiting
// for the copy, on a command buffer of its own). The source is tightly packed (P5R never sets a copy stride). Its
// bytes are read when replayed, as the GPU would, and go to the image like nvnTextureWriteTexels data: the texture's
// guest memory never gets them, so the image is not uploaded from there again.
struct BufferCopyInfo {
    ViewInfo dst_view;
    int32_t dst[6] = {};
    uint32_t flags = 0;
};

void CopyBufferToTexture(CPU& c) {
    BufferCopyInfo info;
    info.dst_view = read_view(c, c.x[3]);
    for (int k = 0; k < 6; k++) info.dst[k] = c.x[4] ? ld<int32_t>(c.x[4] + 4ull * k) : 0;
    info.flags = uint32_t(c.x[5]);
    Cmd cmd{Cmd::CopyBufferToTexture};
    cmd.a[0] = c.x[1], cmd.a[1] = c.x[2];
    record(c.x[0], cmd, &info, sizeof info);
}

// nvnCommandBufferClearTexture(cmd, const NVNtexture*, const NVNtextureView*, const NVNcopyRegion*, const float* color,
// int mask): a colour texture (or a rectangle of it) cleared outside any pass. Mask bits 0..3: r, g, b, a.
struct ClearTextureInfo {
    ViewInfo view;
    int32_t region[6] = {};
};

void ClearTexture(CPU& c) {
    ClearTextureInfo info;
    info.view = read_view(c, c.x[2]);
    for (int k = 0; k < 6; k++) info.region[k] = c.x[3] ? ld<int32_t>(c.x[3] + 4ull * k) : 0;
    Cmd cmd{Cmd::ClearTexture};
    cmd.a[0] = c.x[1];
    for (int k = 0; k < 4; k++) cmd.f[k] = c.x[4] ? ld<float>(c.x[4] + 4ull * k) : 0.0f;
    cmd.mask = uint32_t(c.x[5]);
    record(c.x[0], cmd, &info, sizeof info);
}

// The image of a texture a copy or clear is about to fill. One never uploaded is cleared, not untiled from its guest
// memory first: the GPU writes such textures, so that memory holds nothing of them here.
/** H batch (after GPT 08 §1.2): local return info of THIS call's zero initialisation ("did it really issue a clear, on
 * which image / command buffer, and did ensure_contents return the same image without a layout change"). Passed only
 * when the R32F barrier is enabled; null in every other case. */
GpuImage* fill_target(VkCommandBuffer cb, uint64_t texture, bool skip_clear = false, r32f::InitClear* init = nullptr) {
    Texture* t = get<Texture>(texture);
    GpuImage* img = t ? image_of(texture) : nullptr;
    if (!img) return nullptr;
    const bool will_clear = !img->uploaded && !img->rendered && !t->dirty && !t->has_writes.load(std::memory_order_acquire);
    if (cdiag::on() && t && t->width == 1 && t->height == 1) {
        cdiag::life("fill", texture, img, t->memory, t->format, t->width, t->height, will_clear ? 1 : 0,
                    skip_clear ? "skip_clear" : "init_clear");
    }
    if (will_clear) {
        if (!skip_clear) {
            clear_image(cb, *img);
            if (init) {
                init->issued = true;
                init->img = img;
                init->cb = uint64_t(reinterpret_cast<uintptr_t>(cb));
            }
            if (cdiag::on() && t && t->width == 1 && t->height == 1) {
                cdiag::record_fill(replay_frame_id(), frame_recording_serial(), 0, texture, img,
                                   uint64_t(reinterpret_cast<uintptr_t>(img->image)), 0, 0, t->width, t->height);
                // v4: record the init clear (zero) in the independent 1x1 ledger; A/B only observes.
                cdiag::e1_run(cdiag::E1_INIT_CLEAR, replay_frame_id(), frame_recording_serial(),
                              uint64_t(reinterpret_cast<uintptr_t>(cb)), texture, img,
                              uint64_t(reinterpret_cast<uintptr_t>(img->image)),
                              cdiag::image_gen(img, uint64_t(reinterpret_cast<uintptr_t>(img->image))), 0, 0,
                              t->width, t->height, 0.0f, 1,
                              img->layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL ? "after clear_image"
                                                                                 : "layout?");
                if (img->layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
                    cdiag::e1_ab_arm(uint64_t(reinterpret_cast<uintptr_t>(img->image)), 0, 0);
            }
        } else if (cdiag::on() && t && t->width == 1 && t->height == 1) {
            // v4: fill_target was called to skip the zero clear (buffer copy writes the whole thing): no clear issued.
            cdiag::e1_run(cdiag::E1_INIT_CLEAR, replay_frame_id(), frame_recording_serial(),
                          uint64_t(reinterpret_cast<uintptr_t>(cb)), texture, img,
                          uint64_t(reinterpret_cast<uintptr_t>(img->image)),
                          cdiag::image_gen(img, uint64_t(reinterpret_cast<uintptr_t>(img->image))), 0, 0, t->width,
                          t->height, 0.0f, 0, "skip_clear: no zero clear issued");
        }
        img->uploaded = true;
    } else if (cdiag::on() && t && t->width == 1 && t->height == 1) {
        // v4: no zero clear was issued because the image was already filled/rendered/written. Record applied=0 so the
        // ledger's latest event is not an applied init clear and a later clear will not be paired with an old one.
        cdiag::e1_run(cdiag::E1_INIT_CLEAR, replay_frame_id(), frame_recording_serial(),
                      uint64_t(reinterpret_cast<uintptr_t>(cb)), texture, img,
                      uint64_t(reinterpret_cast<uintptr_t>(img->image)),
                      cdiag::image_gen(img, uint64_t(reinterpret_cast<uintptr_t>(img->image))), 0, 0, t->width,
                      t->height, 0.0f, 0, "no zero clear: already uploaded/rendered/dirty/writes");
    }
    GpuImage* ret = ensure_contents(cb, texture, init ? &init->ensure_wrote : nullptr);
    // H batch: report whether ensure_contents returned the same image, left it in TRANSFER_DST_OPTIMAL and issued
    // no write of its own. `init` is null unless the R32F barrier is enabled (no record in the normal path).
    if (init) {
        init->ensure_same = ret == img;
        init->ensure_layout_dst = ret && ret->layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    }
    // v4: after ensure_contents, confirm the init clear still refers to the same image/subresource/command buffer and
    // layout, and that nothing else in the 1x1 ledger intervened between the init clear and now (GPT 06 §1.1).
    if (ret && cdiag::on() && t && t->width == 1 && t->height == 1) {
        const uint64_t vk = uint64_t(reinterpret_cast<uintptr_t>(ret->image));
        const bool same = ret == img && ret->layout == img->layout;
        cdiag::e1_run(cdiag::E1_AB, replay_frame_id(), frame_recording_serial(),
                      uint64_t(reinterpret_cast<uintptr_t>(cb)), texture, ret, vk,
                      cdiag::image_gen(ret, vk), 0, 0, t->width, t->height, 0.0f, 1,
                      same ? "fill: ensure same image/layout" : "fill: image or layout changed");
    }
    return ret;
}

void sampled_layout(VkCommandBuffer cb, GpuImage& img) {
    transition(cb, img, img.rendered ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

bool compressed(VkFormat f) {
    return (f >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && f <= VK_FORMAT_ASTC_12x12_SRGB_BLOCK);
}

// A copy within one image keeps it GENERAL, where transition() records nothing: the writes before it (a pass,
// another copy) and the reads after it need a barrier of their own.
void general_barrier(VkCommandBuffer cb, const GpuImage& img) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img.image;
    b.subresourceRange = {img.aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
    p_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                           nullptr, 1, &b);
}

// Half-open ranges [a0, a0 + an) and [b0, b0 + bn) intersect.
bool ranges_meet(int64_t a0, int64_t an, int64_t b0, int64_t bn) { return a0 < b0 + bn && b0 < a0 + an; }

uint64_t g_same_image = 0, g_same_overlap = 0;

}  // namespace

void replay_copy(VkCommandBuffer cb, const Cmd& c, const CmdList& list) {
    static const bool off = std::getenv("NX_NO_COPY") != nullptr;  // debug: skip texture copies
    if (off) return;
    if (c.blob >= list.blobs.size() || list.blob_size(c.blob) != sizeof(CopyInfo)) return;
    CopyInfo info;
    std::memcpy(&info, list.blob_ptr(c.blob, sizeof(CopyInfo)), sizeof info);
    GpuImage* src = ensure_contents(cb, c.a[0]);
    GpuImage* dst = ensure_contents(cb, c.a[1]);
    if (!src || !dst) return;
    uint32_t sl = std::min(info.src_view.base_level, src->levels - 1), dl = std::min(info.dst_view.base_level, dst->levels - 1);
    // NX_ULTRAWIDE: guest queries nvnTextureGetWidth() and receives guest_width (16:9), so widen copy rects
    // for widened targets before HUD/low_3d scaling (matching nvn_draw.cpp viewports/scissors and nvn_clears.cpp).
    if (src->uw) uw_span(info.src[0], info.src[3], (src->hud || src->low_3d) ? UINT32_MAX : std::max(1u, src->width >> sl));
    if (dst->uw) uw_span(info.dst[0], info.dst[3], (dst->hud || dst->low_3d) ? UINT32_MAX : std::max(1u, dst->width >> dl));
    // NX_HUD_1080: a rectangle on a 1920x1080 image of a 1280x720 texture is taken 3/2 (the frame's copy into the
    // window texture: both scaled, a plain copy; one side only: a blit that scales).
    auto hud_rect = [](int32_t* r) {
        const int32_t x1 = hud_up_end(r[0] + r[3]), y1 = hud_up_end(r[1] + r[4]);
        r[0] = hud_up(r[0]), r[1] = hud_up(r[1]), r[3] = x1 - r[0], r[4] = y1 - r[1];
    };
    if (src->hud) hud_rect(info.src);
    if (dst->hud) hud_rect(info.dst);
    auto low_3d_rect = [](int32_t* r) {
        int32_t x0 = low_3d_down(r[0]);
        int32_t y0 = low_3d_down(r[1]);
        int32_t x1 = low_3d_down_end(r[0] + r[3]);
        int32_t y1 = low_3d_down_end(r[1] + r[4]);
        r[0] = x0;
        r[1] = y0;
        r[3] = std::max(1, x1 - x0);
        r[4] = std::max(1, y1 - y0);
    };
    if (src->low_3d) low_3d_rect(info.src);
    if (dst->low_3d) low_3d_rect(info.dst);
    // Scaled image allocation rounds down, while rectangle ends round up.
    // Keep the scaled copy inside the actual mip (fractional HUD/3D scales).
    auto clip_scaled_rect = [](int32_t* r, const GpuImage& img, uint32_t level) {
        const int32_t w = int32_t(std::max(1u, img.width >> level));
        const int32_t h = int32_t(std::max(1u, img.height >> level));
        const int32_t x0 = std::clamp(r[0], 0, w), y0 = std::clamp(r[1], 0, h);
        const int32_t x1 = int32_t(std::clamp<int64_t>(int64_t(r[0]) + r[3], 0, w));
        const int32_t y1 = int32_t(std::clamp<int64_t>(int64_t(r[1]) + r[4], 0, h));
        r[0] = x0, r[1] = y0, r[3] = x1 - x0, r[4] = y1 - y0;
        return r[3] > 0 && r[4] > 0;
    };
    if ((src->hud || src->low_3d) && !clip_scaled_rect(info.src, *src, sl)) return;
    if ((dst->hud || dst->low_3d) && !clip_scaled_rect(info.dst, *dst, dl)) return;
    bool same = src == dst;
    static const bool no_same = std::getenv("NX_COPY_NO_SAME_IMAGE") != nullptr;  // bisecting: the old way
    if (same && no_same) return;
    bool s3d = src->view_type == VK_IMAGE_VIEW_TYPE_3D, d3d = dst->view_type == VK_IMAGE_VIEW_TYPE_3D;
    auto sub = [](const GpuImage& img, uint32_t level, int32_t z, int32_t depth, uint32_t view_layer, bool is3d) {
        VkImageAspectFlags aspect = img.aspect;
        uint32_t layer = is3d ? 0 : std::min<uint32_t>(uint32_t(std::max(z, 0)) + view_layer, img.layers - 1);
        uint32_t count = is3d ? 1 : std::clamp<uint32_t>(uint32_t(std::max(depth, 1)), 1, img.layers - layer);
        return VkImageSubresourceLayers{aspect, level, layer, count};
    };
    VkImageSubresourceLayers ss = sub(*src, sl, info.src[2], info.src[5], info.src_view.min_layer, s3d);
    VkImageSubresourceLayers ds = sub(*dst, dl, info.dst[2], info.dst[5], info.dst_view.min_layer, d3d);
    int32_t sw = std::max(info.src[3], 1), sh = std::max(info.src[4], 1);
    int32_t dw = std::max(info.dst[3], 1), dh = std::max(info.dst[4], 1);
    if (same) {
        // One subresource and layer range, and the rectangles (and 3D slices) meet: Vulkan forbids it, dropped.
        bool overlap = ss.mipLevel == ds.mipLevel &&
                       ranges_meet(ss.baseArrayLayer, ss.layerCount, ds.baseArrayLayer, ds.layerCount) &&
                       ranges_meet(info.src[0], sw, info.dst[0], dw) && ranges_meet(info.src[1], sh, info.dst[1], dh) &&
                       (!s3d || ranges_meet(info.src[2], std::max(info.src[5], 1), info.dst[2],
                                            std::max(info.dst[5], 1)));
        g_same_image++, g_same_overlap += overlap;
        if (g_same_image == 1 || g_same_image % 1000 == 0 || (overlap && g_same_overlap <= 5))
            log("nvn: %llu copies within one image (%llu overlapping, dropped); this one %llx level %u -> %u, "
                "layer %u -> %u%s",
                (unsigned long long)g_same_image, (unsigned long long)g_same_overlap, (unsigned long long)c.a[0],
                ss.mipLevel, ds.mipLevel, ss.baseArrayLayer, ds.baseArrayLayer, overlap ? " (overlapping)" : "");
        if (overlap) return;
    }
    static const bool trace_cubes = std::getenv("NX_TRACE_CUBES") != nullptr;
    static int cube_logs = 0;
    if (trace_cubes && (dst->view_type == VK_IMAGE_VIEW_TYPE_CUBE || dst->view_type == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY) &&
        cube_logs++ < 400)
        log("cubes: copy %llx -> %llx level %u layer %u+%u (z %d depth %d view layer %u) %dx%d", (unsigned long long)c.a[0],
            (unsigned long long)c.a[1], ds.mipLevel, ds.baseArrayLayer, ds.layerCount, info.dst[2], info.dst[5],
            info.dst_view.min_layer, info.dst[3], info.dst[4]);
    VkImageLayout sly = same ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    VkImageLayout dly = same ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    transition(cb, *src, sly);
    transition(cb, *dst, dly);
    if (same) general_barrier(cb, *src);
    bool mirror = info.flags & (4 | 8 | 16);
    if (src->format == dst->format && sw == dw && sh == dh && !mirror && ss.layerCount == ds.layerCount) {
        VkImageCopy r{};
        r.srcSubresource = ss, r.dstSubresource = ds;
        r.srcOffset = {info.src[0], info.src[1], s3d ? info.src[2] : 0};
        r.dstOffset = {info.dst[0], info.dst[1], d3d ? info.dst[2] : 0};
        r.extent = {uint32_t(sw), uint32_t(sh), s3d ? uint32_t(std::max(info.src[5], 1)) : 1u};
        p_vkCmdCopyImage(cb, src->image, sly, dst->image, dly, 1, &r);
        gpu_gap_copy(uint64_t(sw) * sh * r.extent.depth * ss.layerCount);
    } else if (!compressed(src->format) && !compressed(dst->format) && src->aspect == dst->aspect) {
        VkImageBlit b{};
        b.srcSubresource = ss, b.dstSubresource = ds;
        ds.layerCount = ss.layerCount = std::min(ss.layerCount, ds.layerCount);
        b.srcSubresource.layerCount = b.dstSubresource.layerCount = ss.layerCount;
        b.srcOffsets[0] = {info.src[0], info.src[1], 0};
        b.srcOffsets[1] = {info.src[0] + sw, info.src[1] + sh, 1};
        b.dstOffsets[0] = {info.dst[0], info.dst[1], 0};
        b.dstOffsets[1] = {info.dst[0] + dw, info.dst[1] + dh, 1};
        if (info.flags & 4) std::swap(b.dstOffsets[0].x, b.dstOffsets[1].x);
        if (info.flags & 8) std::swap(b.dstOffsets[0].y, b.dstOffsets[1].y);
        bool linear = (info.flags & 1) && src->aspect == VK_IMAGE_ASPECT_COLOR_BIT;
        p_vkCmdBlitImage(cb, src->image, sly, dst->image, dly, 1, &b, linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
        gpu_gap_copy(uint64_t(dw) * dh * ds.layerCount);
    } else {
        static int logged = 0;
        if (logged++ < 5)
            log("nvn: copy %llx -> %llx not replayed (formats %d -> %d, %dx%d -> %dx%d)", (unsigned long long)c.a[0],
                (unsigned long long)c.a[1], int(src->format), int(dst->format), sw, sh, dw, dh);
        return;
    }
    if (cdiag::on()) {
        const uint32_t slw = std::max(1u, dst->width >> ds.mipLevel);
        const uint32_t slh = std::max(1u, dst->height >> ds.mipLevel);
        const uint8_t full = (info.dst[0] <= 0 && info.dst[1] <= 0 && info.dst[0] + dw >= int32_t(slw) &&
                              info.dst[1] + dh >= int32_t(slh)) ? 1 : 0;
        cdiag::record_copy(replay_frame_id(), frame_recording_serial(), 0, c.a[0], src,
                           uint64_t(reinterpret_cast<uintptr_t>(src->image)), ss.mipLevel, ss.baseArrayLayer,
                           info.src[0], info.src[1], sw, sh, c.a[1], dst,
                           uint64_t(reinterpret_cast<uintptr_t>(dst->image)), ds.mipLevel, ds.baseArrayLayer,
                           info.dst[0], info.dst[1], dw, dh, full);
    }
    if (same) general_barrier(cb, *dst);
    dst->rendered = true;  // GPU-written from now on
}

void replay_buffer_copy(VkCommandBuffer cb, const Cmd& c, const CmdList& list) {
    if (c.blob >= list.blobs.size() || list.blob_size(c.blob) != sizeof(BufferCopyInfo)) return;
    BufferCopyInfo info;
    std::memcpy(&info, list.blob_ptr(c.blob, sizeof(BufferCopyInfo)), sizeof info);
    static uint64_t copies = 0, failed = 0;
    Texture* t = get<Texture>(c.a[1]);
    const uint8_t* src = replay::guest_bytes(c.a[0]);
    identify_p5r_button_copy(t, src, info.dst, info.dst_view.base_level, info.dst_view.min_layer);
    const bool whole_single = t && t->levels <= 1 && t->depth <= 1 && info.dst_view.base_level == 0 &&
                              info.dst_view.min_layer == 0 && info.dst[0] <= 0 && info.dst[1] <= 0 &&
                              info.dst[3] >= int32_t(t->width) && info.dst[4] >= int32_t(t->height);
    GpuImage* img = t && src ? fill_target(cb, c.a[1], whole_single) : nullptr;
    if (img && (img->hud || img->low_3d || img->shadow)) img = nullptr;  // unscaled texels for downscaled/upscaled targets
    if (!img || !upload_region(cb, *t, *img, info.dst_view.base_level, info.dst_view.min_layer, info.dst, src)) {
        if (++failed <= 10)
            log("nvn: buffer-to-texture copy %llx -> %llx not replayed (%s)", (unsigned long long)c.a[0],
                (unsigned long long)c.a[1], !t ? "unknown texture" : !src ? "unknown buffer address" : "no image or format");
        return;
    }
    img->texels = true;
    if (cdiag::on()) {
        const uint32_t lvl = std::min(info.dst_view.base_level, img->levels - 1);
        const uint32_t lw = std::max(1u, img->width >> lvl), lh = std::max(1u, img->height >> lvl);
        const uint8_t full = (info.dst[0] <= 0 && info.dst[1] <= 0 && info.dst[0] + info.dst[3] >= int32_t(lw) &&
                              info.dst[1] + info.dst[4] >= int32_t(lh)) ? 1 : 0;
        cdiag::record_buf_copy(replay_frame_id(), frame_recording_serial(), 0, c.a[0], c.a[1], img,
                               uint64_t(reinterpret_cast<uintptr_t>(img->image)), lvl, info.dst_view.min_layer,
                               info.dst[0], info.dst[1], info.dst[3], info.dst[4], full);
    }
    if (t->width == 1 && t->height == 1) {
        const uint32_t* w = reinterpret_cast<const uint32_t*>(src);
        log("1x1 copy: tex %llx fmt %#x src %llx first %08x (%g) level %u dst %dx%d at %d,%d", (unsigned long long)c.a[1],
            t->format, (unsigned long long)c.a[0], w ? *w : 0, w ? *reinterpret_cast<const float*>(w) : 0.0f,
            info.dst_view.base_level, info.dst[3], info.dst[4], info.dst[0], info.dst[1]);
        if (cdiag::on()) {
            char ex[96];
            std::snprintf(ex, sizeof ex, "src=%llx v=%.6g", (unsigned long long)c.a[0],
                          w ? *reinterpret_cast<const float*>(w) : 0.0f);
            cdiag::life("buf_copy", c.a[1], img, t->memory, t->format, t->width, t->height, w ? *w : 0, ex);
            // v4: independent 1x1 ledger entry for a buffer->texture copy (another write, breaks the clear pair).
            cdiag::e1_run(cdiag::E1_WRITE, replay_frame_id(), frame_recording_serial(),
                          uint64_t(reinterpret_cast<uintptr_t>(cb)), c.a[1], img,
                          uint64_t(reinterpret_cast<uintptr_t>(img->image)),
                          cdiag::image_gen(img, uint64_t(reinterpret_cast<uintptr_t>(img->image))),
                          info.dst_view.base_level, info.dst_view.min_layer, t->width, t->height,
                          w ? *reinterpret_cast<const float*>(w) : 0.0f, 1, ex);
        }
    }
    sampled_layout(cb, *img);
    if (++copies == 1 || copies % 1000 == 0)
        log("nvn: %llu buffer-to-texture copies (%llu not replayed); this one %ux%u f%#x level %u, %dx%dx%d at %d,%d,%d",
            (unsigned long long)copies, (unsigned long long)failed, t->width, t->height, t->format,
            info.dst_view.base_level, info.dst[3], info.dst[4], info.dst[5], info.dst[0], info.dst[1], info.dst[2]);
}

void replay_clear_texture(VkCommandBuffer cb, const Cmd& c, const CmdList& list) {
    if ((c.mask & 15) != 15) return;
    if (c.blob >= list.blobs.size() || list.blob_size(c.blob) != sizeof(ClearTextureInfo)) return;
    ClearTextureInfo info;
    std::memcpy(&info, list.blob_ptr(c.blob, sizeof(ClearTextureInfo)), sizeof info);
    Texture* t = get<Texture>(c.a[0]);
    // H batch: only the enabled barrier (and no diagnostic probe) pays for the local init facts; otherwise the
    // original call path is byte-for-byte the same work.
    const bool r32f_on = r32f::insert(is_mali()) && !cdiag::on();
    r32f::InitClear init;
    GpuImage* img = t ? fill_target(cb, c.a[0], false, r32f_on ? &init : nullptr) : nullptr;
    if (!img) return;
    uint32_t level = std::min(info.view.base_level, img->levels - 1);
    uint32_t lw = std::max(1u, img->width >> level), lh = std::max(1u, img->height >> level);
    if (img->uw) uw_span(info.region[0], info.region[3], (img->hud || img->low_3d) ? UINT32_MAX : lw);
    if (img->hud) {  // NX_HUD_1080: the guest rectangle, 3/2
        const int32_t x1 = hud_up_end(info.region[0] + info.region[3]), y1 = hud_up_end(info.region[1] + info.region[4]);
        info.region[0] = hud_up(info.region[0]), info.region[1] = hud_up(info.region[1]);
        info.region[3] = x1 - info.region[0], info.region[4] = y1 - info.region[1];
    }
    const int32_t* r = info.region;
    bool whole = r[0] <= 0 && r[1] <= 0 && r[0] + r[3] >= int32_t(lw) && r[1] + r[4] >= int32_t(lh);
    static int logged = 0;
    if (img->aspect != VK_IMAGE_ASPECT_COLOR_BIT || compressed(img->format) || !whole || (c.mask & 15) != 15) {
        if (logged++ < 10)
            log("nvn: texture clear not replayed (partial or depth): %llx %ux%u f%#x level %u, rect %d,%d %dx%d, mask %x",
                (unsigned long long)c.a[0], img->width, img->height, t->format, level, r[0], r[1], r[3], r[4], c.mask);
        if (cdiag::on() && img->width == 1 && img->height == 1) {
            char ex[96];
            std::snprintf(ex, sizeof ex, "reason=%s%s%s%s partial=1",
                          img->aspect != VK_IMAGE_ASPECT_COLOR_BIT ? "depth," : "",
                          compressed(img->format) ? "compressed," : "", !whole ? "partial_rect," : "",
                          (c.mask & 15) != 15 ? "mask" : "");
            cdiag::life("clear_reject", c.a[0], img, t->memory, t->format, img->width, img->height, 0, ex);
            cdiag::e1_run(cdiag::E1_CLEAR_REJECT, replay_frame_id(), frame_recording_serial(),
                          uint64_t(reinterpret_cast<uintptr_t>(cb)), c.a[0], img,
                          uint64_t(reinterpret_cast<uintptr_t>(img->image)),
                          cdiag::image_gen(img, uint64_t(reinterpret_cast<uintptr_t>(img->image))), level,
                          info.view.min_layer, img->width, img->height, c.f[0], 0, ex);
            cdiag::e1_ab_disarm();  // a rejected clear between the pair: not a consecutive pair
        }
        return;
    }
    bool is3d = img->view_type == VK_IMAGE_VIEW_TYPE_3D;
    uint32_t layer = is3d ? 0 : std::min(uint32_t(std::max(r[2], 0)) + info.view.min_layer, img->layers - 1);
    VkImageSubresourceRange range{img->aspect, level, 1, layer, is3d ? 1u : std::clamp<uint32_t>(uint32_t(r[5]), 1, img->layers - layer)};
    VkClearColorValue v{{c.f[0], c.f[1], c.f[2], c.f[3]}};
    const VkImageLayout pre_layout = img->layout;
    transition(cb, *img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    // H batch (GPT 09 §1): same local barrier as G, observation record removed. `r32f_on` is true only for the exact
    // value "1" (and no diagnostic probe); 0, unset and invalid values leave this block untouched (no eligibility
    // work, no barrier). Eligible only for the 1x1 R32F colour texture whose zero initialisation really happened in
    // THIS call, where ensure_contents returned the same image, left it in TRANSFER_DST_OPTIMAL and issued no write
    // of its own, the clear covers the whole image (all four channels, same mip 0 / layer 0, same command buffer) and
    // transition() added no barrier of its own. Never depends on the diagnostic ledger, a fixed address, a frame
    // number or 0.15. NX_CDIAG disables this implementation entirely: never two barriers at once.
    if (r32f_on) {
        const bool existing_dep = pre_layout != VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        const bool is3d_img = img->view_type == VK_IMAGE_VIEW_TYPE_3D;
        r32f::Inputs in;
        in.init_issued = init.issued;
        in.ensure_same = init.ensure_same;
        in.ensure_layout_dst = init.ensure_layout_dst;
        in.ensure_no_write = !init.ensure_wrote;
        in.one_by_one = t->width == 1 && t->height == 1 && img->width == 1 && img->height == 1;
        in.r32_sfloat = img->format == VK_FORMAT_R32_SFLOAT;
        in.color = img->aspect == VK_IMAGE_ASPECT_COLOR_BIT;
        in.whole = whole;
        in.all_channels = (c.mask & 15) == 15;
        in.same_image = init.issued && init.img == img;
        in.same_subresource = level == 0 && layer == 0 && !is3d_img;
        in.same_cb = init.issued && init.cb == uint64_t(reinterpret_cast<uintptr_t>(cb));
        in.no_existing_dep = !existing_dep;
        if (r32f::eligible(in)) {  // one local barrier, transfer-write -> transfer-write, this colour mip/layer
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            b.oldLayout = b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = img->image;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, layer, 1};
            p_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                                   nullptr, 0, nullptr, 1, &b);
        }
    }
    // v4 (GPT 06 E batch): A = original logic (no barrier). B = ONE local image barrier before this clear, only when
    // an init clear of the same 1x1 subresource was recorded just before and both are transfers into the same image.
    // The barrier covers only this colour mip/layer; src and dst are both transfer-write in TRANSFER_DST_OPTIMAL.
    // If transition() itself issued a barrier (layout changed), the pair already has an equivalent dependency: B is
    // cancelled and the condition is logged as existing_dep (GPT 06 §1.2: "确认实际路径已有等价依赖时取消 B").
    if (cdiag::on() && img->width == 1 && img->height == 1) {
        const uint64_t vk = uint64_t(reinterpret_cast<uintptr_t>(img->image));
        const uint64_t cbp = uint64_t(reinterpret_cast<uintptr_t>(cb));
        const bool existing_dep = pre_layout != VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        // GPT 06 §1.2: only the 1x1 R32F subresource (the exposure texture); a whole-image clear (gated above by
        // `whole`), the same vkimg/level/layer as the preceding applied init clear, same submit, no write between.
        const bool cond = img->aspect == VK_IMAGE_ASPECT_COLOR_BIT && img->format == VK_FORMAT_R32_SFLOAT &&
                          !existing_dep &&
                          cdiag::e1_ab_clear_needed(vk, level, layer, cbp, frame_recording_serial()) != 0;
        if (existing_dep) {
            cdiag::e1_ab_log(0, vk, level, layer, 0, "existing_dep: transition issued a barrier (layout changed)",
                             replay_frame_id(), frame_recording_serial());
        } else if (cond) {
            if (cdiag::ab_on()) {  // B only: one local barrier, transfer-write -> transfer-write, this mip/layer
                VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                b.oldLayout = b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                b.image = img->image;
                b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, layer, 1};
                p_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                                       nullptr, 0, nullptr, 1, &b);
            }
            cdiag::e1_ab_log(cdiag::cfg().ab_cond_seq, vk, level, layer, cdiag::ab_on() ? 1 : 0,
                             cdiag::ab_on() ? "barrier inserted" : "A: condition true, no barrier",
                             replay_frame_id(), frame_recording_serial());
        }
    }
    p_vkCmdClearColorImage(cb, img->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &v, 1, &range);
    if (cdiag::on()) {
        cdiag::record_clear(replay_frame_id(), frame_recording_serial(), 0, "clear_texture", c.a[0], img,
                            uint64_t(reinterpret_cast<uintptr_t>(img->image)), level, layer, r[0], r[1], r[3], r[4],
                            1);
        if (img->width == 1 && img->height == 1) {
            log("1x1 ClearTexture: tex %llx fmt %#x value %g %g %g %g mask %x", (unsigned long long)c.a[0],
                t->format, c.f[0], c.f[1], c.f[2], c.f[3], c.mask);
            char ex[128];
            std::snprintf(ex, sizeof ex, "val=%.6g %.6g %.6g %.6g mask=%x applied=1", c.f[0], c.f[1], c.f[2], c.f[3],
                          c.mask);
            cdiag::life("clear_texture", c.a[0], img, t->memory, t->format, t->width, t->height,
                        (uint64_t)reinterpret_cast<const uint32_t*>(&c.f[0])[0], ex);
            // v4: independent ledger entry for the real clear (recorded after the command was issued).
            cdiag::e1_run(cdiag::E1_CLEAR, replay_frame_id(), frame_recording_serial(),
                          uint64_t(reinterpret_cast<uintptr_t>(cb)), c.a[0], img,
                          uint64_t(reinterpret_cast<uintptr_t>(img->image)),
                          cdiag::image_gen(img, uint64_t(reinterpret_cast<uintptr_t>(img->image))), level, layer,
                          t->width, t->height, c.f[0], 1, "applied");
        }
    }
    img->texels = true;
    sampled_layout(cb, *img);
    if (cdiag::on() && img->width == 1 && img->height == 1) {
        cdiag::e1_ab_disarm();
        // v4 (GPT 06 §1.1): after both clears ended and the sampled layout transition completed, take ONE tiny
        // readback of this 1x1 image (4 bytes) to get the first value that is safe to read. Same in A and B; the
        // extra disturbance is recorded (`postread`).
        const uint64_t vk = uint64_t(reinterpret_cast<uintptr_t>(img->image));
        const int ord = cdiag::e1_postclear_once(vk);
        if (ord >= 0) {
            static const float whole[4] = {0, 0, 1, 1};
            char tag[64];
            cdiag::snap_tag(tag, sizeof tag, "pc", uint32_t(ord + 1));
            debug_snapshot_tag(cb, *img, 0x9C000000ull + uint64_t(ord), whole, tag);
            cdiag::e1_run(cdiag::E1_POSTREAD, replay_frame_id(), frame_recording_serial(),
                          uint64_t(reinterpret_cast<uintptr_t>(cb)), c.a[0], img, vk,
                          cdiag::image_gen(img, vk), level, layer, t->width, t->height, c.f[0], 1,
                          "post-clear readback after both clears; extra disturbance, identical in A/B");
        }
    }
}

NX_HLE("nvnCommandBufferCopyTextureToTexture", CopyTextureToTexture);
NX_HLE("nvnCommandBufferCopyBufferToTexture", CopyBufferToTexture);
NX_HLE("nvnCommandBufferClearTexture", ClearTexture);

}  // namespace nx::nvn
