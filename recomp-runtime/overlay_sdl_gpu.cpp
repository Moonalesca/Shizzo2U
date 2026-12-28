/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "overlay_sdl_gpu.h"
#include "overlay_hud.h"
#include "overlay_imgui_panel.h"
#include "overlay_stage_select.h"
#include "stage_select_atlas.h"

#include "imgui.h"
#include "backends/imgui_impl_sdlgpu3.h"

#include <SDL3/SDL_error.h>

#include <cstdio>
#include <cstring>
#include <vector>

namespace {

constexpr Uint32 kPictureBytes = RECOMP_OVERLAY_PICTURE_WIDTH * RECOMP_OVERLAY_PICTURE_HEIGHT * 4u;

RecompOverlayImgui overlay;
SDL_GPUDevice *owner;
SDL_GPUTextureFormat started_format;
SDL_GPUTextureSamplerBinding pictures;
SDL_GPUTransferBuffer *picture_transfer;
SDL_GPUTexture *stage_atlas_tex;
SDL_GPUSampler *stage_atlas_sampler;
SDL_GPUTextureSamplerBinding stage_atlas_binding;
bool stage_atlas_attempted;

void releaseStageAtlas()
{
    if (owner != nullptr) {
        if (stage_atlas_tex != nullptr) SDL_ReleaseGPUTexture(owner, stage_atlas_tex);
        if (stage_atlas_sampler != nullptr) SDL_ReleaseGPUSampler(owner, stage_atlas_sampler);
    }
    stage_atlas_tex = nullptr;
    stage_atlas_sampler = nullptr;
    stage_atlas_binding = {};
    stage_atlas_attempted = false;
    overlay.stage_atlas = 0u;
}

void ensureStageAtlas(SDL_GPUDevice *device, SDL_GPUCommandBuffer *cmd)
{
    if (stage_atlas_attempted || !recomp_overlay_stage_select_visible()) return;
    stage_atlas_attempted = true;

    const size_t bytes = static_cast<size_t>(RECOMP_STAGE_ATLAS_WIDTH) *
                         static_cast<size_t>(RECOMP_STAGE_ATLAS_HEIGHT) * 4u;
    std::vector<uint8_t> rgba(bytes);
    if (!recomp_stage_select_atlas_build_rgba(rgba.data(), rgba.size())) return;

    SDL_GPUTextureCreateInfo tex_info{};
    tex_info.type = SDL_GPU_TEXTURETYPE_2D;
    tex_info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    tex_info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    tex_info.width = RECOMP_STAGE_ATLAS_WIDTH;
    tex_info.height = RECOMP_STAGE_ATLAS_HEIGHT;
    tex_info.layer_count_or_depth = 1u;
    tex_info.num_levels = 1u;
    SDL_GPUTexture *tex = SDL_CreateGPUTexture(device, &tex_info);
    if (tex == nullptr) return;

    SDL_GPUSamplerCreateInfo samp_info{};
    samp_info.min_filter = SDL_GPU_FILTER_LINEAR;
    samp_info.mag_filter = SDL_GPU_FILTER_LINEAR;
    samp_info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    samp_info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    samp_info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    samp_info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    SDL_GPUSampler *sampler = SDL_CreateGPUSampler(device, &samp_info);
    if (sampler == nullptr) {
        SDL_ReleaseGPUTexture(device, tex);
        return;
    }

    SDL_GPUTransferBufferCreateInfo tb_info{};
    tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tb_info.size = static_cast<Uint32>(bytes);
    SDL_GPUTransferBuffer *tb = SDL_CreateGPUTransferBuffer(device, &tb_info);
    if (tb == nullptr) {
        SDL_ReleaseGPUSampler(device, sampler);
        SDL_ReleaseGPUTexture(device, tex);
        return;
    }
    void *mapped = SDL_MapGPUTransferBuffer(device, tb, false);
    if (mapped == nullptr) {
        SDL_ReleaseGPUTransferBuffer(device, tb);
        SDL_ReleaseGPUSampler(device, sampler);
        SDL_ReleaseGPUTexture(device, tex);
        return;
    }
    std::memcpy(mapped, rgba.data(), bytes);
    SDL_UnmapGPUTransferBuffer(device, tb);

    SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(cmd);
    if (copy == nullptr) {
        SDL_ReleaseGPUTransferBuffer(device, tb);
        SDL_ReleaseGPUSampler(device, sampler);
        SDL_ReleaseGPUTexture(device, tex);
        return;
    }
    SDL_GPUTextureTransferInfo src{};
    src.transfer_buffer = tb;
    src.pixels_per_row = RECOMP_STAGE_ATLAS_WIDTH;
    src.rows_per_layer = RECOMP_STAGE_ATLAS_HEIGHT;
    SDL_GPUTextureRegion dst{};
    dst.texture = tex;
    dst.w = RECOMP_STAGE_ATLAS_WIDTH;
    dst.h = RECOMP_STAGE_ATLAS_HEIGHT;
    dst.d = 1u;
    SDL_UploadToGPUTexture(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    SDL_ReleaseGPUTransferBuffer(device, tb);

    stage_atlas_tex = tex;
    stage_atlas_sampler = sampler;
    stage_atlas_binding = {stage_atlas_tex, stage_atlas_sampler};
    overlay.stage_atlas = reinterpret_cast<uint64_t>(&stage_atlas_binding);
}

struct SdlGpuInit {
    SDL_GPUDevice *device;
    SDL_GPUTextureFormat format;
};

/* Runs while the panel is built, before its render pass begins. */
bool uploadPicture(void *user, uint32_t x, uint32_t y, const uint8_t *rgba)
{
    void *mapped = SDL_MapGPUTransferBuffer(owner, picture_transfer, true);
    if (mapped == nullptr) return false;
    std::memcpy(mapped, rgba, kPictureBytes);
    SDL_UnmapGPUTransferBuffer(owner, picture_transfer);
    SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(static_cast<SDL_GPUCommandBuffer *>(user));
    if (pass == nullptr) return false;
    const SDL_GPUTextureTransferInfo source{picture_transfer, 0u, RECOMP_OVERLAY_PICTURE_WIDTH,
        RECOMP_OVERLAY_PICTURE_HEIGHT};
    SDL_GPUTextureRegion region{};
    region.texture = pictures.texture;
    region.x = x;
    region.y = y;
    region.w = RECOMP_OVERLAY_PICTURE_WIDTH;
    region.h = RECOMP_OVERLAY_PICTURE_HEIGHT;
    region.d = 1u;
    SDL_UploadToGPUTexture(pass, &source, &region, false);
    SDL_EndGPUCopyPass(pass);
    return true;
}

void createPictures(SDL_GPUDevice *device)
{
    SDL_GPUTextureCreateInfo texture{};
    texture.type = SDL_GPU_TEXTURETYPE_2D;
    texture.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    texture.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    texture.width = RECOMP_OVERLAY_PICTURES_WIDTH;
    texture.height = RECOMP_OVERLAY_PICTURES_HEIGHT;
    texture.layer_count_or_depth = texture.num_levels = 1u;
    SDL_GPUSamplerCreateInfo sampler{};
    sampler.min_filter = sampler.mag_filter = SDL_GPU_FILTER_LINEAR;
    sampler.address_mode_u = sampler.address_mode_v = sampler.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    const SDL_GPUTransferBufferCreateInfo transfer{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, kPictureBytes, 0u};
    pictures.texture = SDL_CreateGPUTexture(device, &texture);
    pictures.sampler = SDL_CreateGPUSampler(device, &sampler);
    picture_transfer = SDL_CreateGPUTransferBuffer(device, &transfer);
    /* Without them the tiles keep their plain figures. */
    if (pictures.texture == nullptr || pictures.sampler == nullptr || picture_transfer == nullptr) return;
    overlay.picture_texture = reinterpret_cast<uintptr_t>(&pictures);
    overlay.upload_picture = uploadPicture;
}

bool initBackend(void *user)
{
    const auto *init = static_cast<const SdlGpuInit *>(user);
    ImGui_ImplSDLGPU3_InitInfo info{};
    info.Device = init->device;
    info.ColorTargetFormat = init->format;
    info.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
    if (!ImGui_ImplSDLGPU3_Init(&info)) {
        std::fprintf(stderr, "[overlay] ImGui SDL GPU backend failed to start (format=%d): %s\n",
            static_cast<int>(init->format), SDL_GetError());
        return false;
    }
    owner = init->device;
    started_format = init->format;
    createPictures(init->device);
    return true;
}

void invalidateFonts(void *) { ImGui_ImplSDLGPU3_DestroyFontsTexture(); }
void newFrame(void *) { ImGui_ImplSDLGPU3_NewFrame(); }

void shutdownBackend(void *)
{
    SDL_WaitForGPUIdle(owner);
    releaseStageAtlas();
    ImGui_ImplSDLGPU3_Shutdown();
    SDL_ReleaseGPUTexture(owner, pictures.texture);
    SDL_ReleaseGPUSampler(owner, pictures.sampler);
    SDL_ReleaseGPUTransferBuffer(owner, picture_transfer);
    pictures = {};
    picture_transfer = nullptr;
    owner = nullptr;
}

}  // namespace

void recomp_overlay_sdl_gpu_draw(SDL_GPUDevice *device, SDL_GPUTextureFormat format,
    SDL_GPUCommandBuffer *command_buffer, SDL_GPUTexture *target,
    Uint32 width, Uint32 height, float display_aspect, const RecompOverlayText *text,
    const SDL_GPUTextureSamplerBinding *scene)
{
    if (device == nullptr || command_buffer == nullptr || target == nullptr ||
        width == 0u || height == 0u || !recomp_overlay_imgui_has_content(text)) {
        return;
    }
    // ImGui's pipeline is built for one target format: start over when the window's changes.
    if (overlay.ready && format != started_format) recomp_overlay_sdl_gpu_shutdown();
    SdlGpuInit init{device, format};
    if (!recomp_overlay_imgui_start(overlay, height, initBackend, &init)) return;
    overlay.upload_user = command_buffer;
    ensureStageAtlas(device, command_buffer);
    overlay.scene = reinterpret_cast<uint64_t>(scene);
    ImDrawData *draw_data = recomp_overlay_imgui_render(overlay, width, height, display_aspect, text,
        invalidateFonts, newFrame, nullptr);
    if (draw_data == nullptr) return;

    Imgui_ImplSDLGPU3_PrepareDrawData(draw_data, command_buffer);
    SDL_GPUColorTargetInfo color{};
    color.texture = target;
    color.load_op = SDL_GPU_LOADOP_LOAD;
    color.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(command_buffer, &color, 1, nullptr);
    if (pass == nullptr) return;
    ImGui_ImplSDLGPU3_RenderDrawData(draw_data, command_buffer, pass);
    SDL_EndGPURenderPass(pass);
}

void recomp_overlay_sdl_gpu_shutdown(void)
{
    recomp_overlay_imgui_shutdown(overlay, shutdownBackend, nullptr);
}
