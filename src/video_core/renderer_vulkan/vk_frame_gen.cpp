// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <atomic>
#include <cstdlib>
#include <string>
#include "common/logging/log.h"
#include "common/settings.h"
// (vk_common.h first: it sets the Vulkan header's options)
#include "video_core/renderer_vulkan/vk_frame_gen.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/frame_gen/lsfg.h"
#include "video_core/renderer_vulkan/frame_gen/lsfg_shim.h"

namespace Vulkan {

namespace {

// The player's own Lossless.dll in one of a few places (it never ships with the app)
constexpr const char* OFF_PATH = "/sdcard/Azahar/lsfg/off";
constexpr std::array DLL_PATHS = {
    "/sdcard/Azahar/lsfg/Lossless.dll",
    "/sdcard/Download/LSFG/Lossless.dll",
    "/sdcard/Download/Lossless.dll",
};

bool FileExists(const char* path) {
    if (std::FILE* f = std::fopen(path, "rb")) {
        std::fclose(f);
        return true;
    }
    return false;
}

std::atomic<double> shown_rate{};

void Barrier(vk::CommandBuffer cmdbuf, vk::PipelineStageFlags src, vk::AccessFlags src_access,
             vk::PipelineStageFlags dst, vk::AccessFlags dst_access) {
    const vk::MemoryBarrier barrier{
        .srcAccessMask = src_access,
        .dstAccessMask = dst_access,
    };
    cmdbuf.pipelineBarrier(src, dst, {}, barrier, {}, {});
}

} // Anonymous namespace

namespace FrameGenConfig {

Settings Read() {
    Settings s{};
    s.screens = static_cast<Screens>(std::clamp(::Settings::values.frame_gen_screens.GetValue(), 0, 2));
    s.flow = ::Settings::values.frame_gen_flow.GetValue();
    s.scale = ::Settings::values.frame_gen_scale.GetValue();
    s.ui = ::Settings::values.frame_gen_ui.GetValue();
    return s;
}

bool PausedByFile() {
    return FileExists(OFF_PATH);
}

double ShownRate() {
    return shown_rate.load(std::memory_order_relaxed);
}

void SetShownRate(double rate) {
    shown_rate.store(rate, std::memory_order_relaxed);
}

namespace {
std::atomic<s64> presentation_deadline{0};
}

s64 PresentationDeadline() {
    return presentation_deadline.load(std::memory_order_relaxed);
}

void SetPresentationDeadline(s64 nanoseconds) {
    presentation_deadline.store(std::max<s64>(nanoseconds, 0), std::memory_order_relaxed);
}

} // namespace FrameGenConfig

FrameGen::FrameGen(const Instance& instance_, bool main_window_)
    : instance{instance_}, main_window{main_window_}, settings{FrameGenConfig::Read()} {}

FrameGen::~FrameGen() {
    if (chain || out_images[0]) {
        instance.GetGraphicsQueue().waitIdle();
    }
    Teardown();
    if (main_window) {
        FrameGenConfig::SetShownRate(0.0);
    }
    if (modules) {
        auto* mods = static_cast<lsfg_modules*>(modules);
        lsfg_modules_free(mods);
        delete mods;
    }
}

bool FrameGen::Wanted(bool main_window) {
#ifdef ANDROID
    const FrameGenConfig::Settings s = FrameGenConfig::Read();
    if (s.screens != FrameGenConfig::Screens::Off) {
        LOG_INFO(Render_Vulkan,
                 "Frame generation, {} screen: {} (screens {}, flow {}%, scale {}%, ui {}%)",
                 main_window ? "top" : "bottom", s.On(main_window) ? "on" : "off",
                 static_cast<int>(s.screens), s.flow, s.scale, s.ui);
    }
    return s.On(main_window);
#else
    (void)main_window;
    return false;
#endif
}

bool FrameGen::Paused() {
    if (pause_check++ % 60 == 0) {
        // The settings can change while playing (the chain is made anew for new ones)
        const FrameGenConfig::Settings now_settings = FrameGenConfig::Read();
        if (!(now_settings == settings)) {
            LOG_INFO(Render_Vulkan,
                     "Frame generation ({} screen): screens {}, flow {}%, scale {}%, ui {}%",
                     main_window ? "top" : "bottom", static_cast<int>(now_settings.screens),
                     now_settings.flow, now_settings.scale, now_settings.ui);
            if (now_settings.flow != settings.flow || now_settings.scale != settings.scale ||
                now_settings.ui != settings.ui) {
                width = height = 0; // (Prepare makes the chain anew)
            }
            settings = now_settings;
        }
        const bool now = FrameGenConfig::PausedByFile() || !settings.On(main_window);
        if (now != paused) {
            LOG_INFO(Render_Vulkan, "Frame generation ({} screen) {}",
                     main_window ? "top" : "bottom", now ? "paused" : "resumed");
            paused = now;
            count = 0;
        }
    }
    return paused;
}

bool FrameGen::Load() {
    if (state != 0) {
        return state > 0;
    }
    state = -1;
    if (!instance.IsFrameGenCapable()) {
        LOG_ERROR(Render_Vulkan,
                  "Frame generation: the GPU lacks 16-bit floats, storage images without format "
                  "or null descriptors");
        return false;
    }
    const vk::PhysicalDevice pd = instance.GetPhysicalDevice();
    for (const vk::Format format : {vk::Format::eR8G8B8A8Unorm, vk::Format::eR8Unorm,
                                    vk::Format::eR16G16B16A16Sfloat}) {
        const vk::FormatFeatureFlags need = vk::FormatFeatureFlagBits::eStorageImage |
                                            vk::FormatFeatureFlagBits::eSampledImageFilterLinear;
        if ((pd.getFormatProperties(format).optimalTilingFeatures & need) != need) {
            LOG_ERROR(Render_Vulkan, "Frame generation: no storage images of {}",
                      vk::to_string(format));
            return false;
        }
    }
    const char* dll = nullptr;
    for (const char* path : DLL_PATHS) {
        if (FileExists(path)) {
            dll = path;
            break;
        }
    }
    if (!dll) {
        LOG_ERROR(Render_Vulkan,
                  "Frame generation: no Lossless.dll (put your own copy in /sdcard/Azahar/lsfg/)");
        return false;
    }
    auto* mods = new lsfg_modules{};
    const int status = lsfg_dll_load(dll, mods);
    if (status != LSFG_OK) {
        LOG_ERROR(Render_Vulkan, "Frame generation: {}: {}", dll, lsfg_status_name(status));
        delete mods;
        return false;
    }
    modules = mods;
    if (lsfg_shim_init(VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr,
                       static_cast<VkInstance>(instance.GetInstance()),
                       static_cast<VkPhysicalDevice>(pd),
                       static_cast<VkDevice>(instance.GetDevice()),
                       static_cast<VkQueue>(instance.GetGraphicsQueue()),
                       instance.GetGraphicsQueueFamilyIndex(),
                       instance.UniformMinAlignment()) != 0) {
        LOG_ERROR(Render_Vulkan, "Frame generation: Vulkan entry points missing");
        return false;
    }
    LOG_INFO(Render_Vulkan, "Frame generation ({} screen): {} shaders from {}",
             main_window ? "top" : "bottom", mods->n, dll);
    state = 1;
    return true;
}

void FrameGen::Teardown() {
    if (chain) {
        lsfg_chain_free(chain);
        chain = nullptr;
    }
    const vk::Device device = instance.GetDevice();
    for (size_t i = 0; i < NUM_OUTPUTS; i++) {
        if (out_views[i]) {
            device.destroyImageView(out_views[i]);
        }
        if (out_images[i]) {
            device.destroyImage(out_images[i]);
        }
        if (out_memory[i]) {
            device.freeMemory(out_memory[i]);
        }
        out_views[i] = nullptr;
        out_images[i] = nullptr;
        out_memory[i] = nullptr;
    }
    width = height = 0;
    chain_width = chain_height = 0;
    count = 0;
}

bool FrameGen::MakeOutputs(u32 w, u32 h) {
    const vk::Device device = instance.GetDevice();
    const vk::PhysicalDeviceMemoryProperties mp = instance.GetPhysicalDevice().getMemoryProperties();
    for (size_t i = 0; i < NUM_OUTPUTS; i++) {
        out_images[i] = device.createImage({
            .imageType = vk::ImageType::e2D,
            .format = vk::Format::eR8G8B8A8Unorm,
            .extent = {w, h, 1},
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = vk::SampleCountFlagBits::e1,
            .tiling = vk::ImageTiling::eOptimal,
            .usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
                     vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst,
        });
        const vk::MemoryRequirements req = device.getImageMemoryRequirements(out_images[i]);
        u32 type = UINT32_MAX;
        for (u32 t = 0; t < mp.memoryTypeCount; t++) {
            if ((req.memoryTypeBits & (1u << t)) &&
                (mp.memoryTypes[t].propertyFlags & vk::MemoryPropertyFlagBits::eDeviceLocal)) {
                type = t;
                break;
            }
        }
        if (type == UINT32_MAX) {
            return false;
        }
        out_memory[i] = device.allocateMemory({.allocationSize = req.size, .memoryTypeIndex = type});
        device.bindImageMemory(out_images[i], out_memory[i], 0);
        out_views[i] = device.createImageView({
            .image = out_images[i],
            .viewType = vk::ImageViewType::e2D,
            .format = vk::Format::eR8G8B8A8Unorm,
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
        });
    }
    return true;
}

bool FrameGen::Prepare(u32 w, u32 h) {
    if (!Load()) {
        return false;
    }
    if (chain && w == width && h == height) {
        return true;
    }
    if (chain || out_images[0]) {
        instance.GetGraphicsQueue().waitIdle();
    }
    Teardown();
    const auto start = std::chrono::steady_clock::now();
    // (Even sizes, at least 64: the passes halve the image a few times)
    const auto scaled = [&](u32 n) {
        return std::max<u32>(64, (n * static_cast<u32>(settings.scale) / 100) & ~1u);
    };
    const u32 cw = settings.scale >= 100 ? w : scaled(w);
    const u32 ch = settings.scale >= 100 ? h : scaled(h);
    try {
        if (!MakeOutputs(cw, ch)) {
            throw vk::SystemError(vk::make_error_code(vk::Result::eErrorOutOfDeviceMemory));
        }
    } catch (const vk::SystemError& err) {
        LOG_ERROR(Render_Vulkan, "Frame generation: output images {}x{}: {}", w, h, err.what());
        Teardown();
        state = -1;
        return false;
    }
    std::array<VkImage, NUM_OUTPUTS> outs{};
    std::array<VkImageView, NUM_OUTPUTS> views{};
    for (size_t i = 0; i < NUM_OUTPUTS; i++) {
        outs[i] = out_images[i];
        views[i] = out_views[i];
    }
    lsfg_ui_threshold = static_cast<float>(settings.ui) / 100.f;
    chain = lsfg_chain_new(static_cast<const lsfg_modules*>(modules), VkExtent2D{cw, ch},
                           static_cast<float>(settings.flow) / 100.f, outs.data(), views.data());
    if (!chain) {
        LOG_ERROR(Render_Vulkan, "Frame generation: the chain for {}x{} could not be made", cw,
                  ch);
        Teardown();
        state = -1;
        return false;
    }
    width = w;
    height = h;
    chain_width = cw;
    chain_height = ch;
    count = 0;
    LOG_INFO(Render_Vulkan,
             "Frame generation ({} screen): chain for {}x{} (of {}x{}), flow {}%, ui {}%, made in "
             "{} ms",
             main_window ? "top" : "bottom", cw, ch, w, h, settings.flow, settings.ui,
             std::chrono::duration_cast<std::chrono::milliseconds>(
                 std::chrono::steady_clock::now() - start)
                 .count());
    return true;
}

bool FrameGen::Record(vk::CommandBuffer cmdbuf, vk::Image src, u32 w, u32 h) {
    if (!chain || w != width || h != height) {
        return false;
    }
    const vk::Image input{lsfg_chain_input(chain, count)};
    // The passes that read this input two images ago, before it is overwritten
    Barrier(cmdbuf, vk::PipelineStageFlagBits::eComputeShader | vk::PipelineStageFlagBits::eTransfer,
            vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eShaderWrite,
            vk::PipelineStageFlagBits::eTransfer, vk::AccessFlagBits::eTransferWrite);
    const vk::ImageBlit blit{
        .srcSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .srcOffsets = std::array{vk::Offset3D{0, 0, 0},
                                 vk::Offset3D{static_cast<s32>(w), static_cast<s32>(h), 1}},
        .dstSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .dstOffsets = std::array{vk::Offset3D{0, 0, 0},
                                 vk::Offset3D{static_cast<s32>(chain_width),
                                              static_cast<s32>(chain_height), 1}},
    };
    // A blit, not a copy: the window's images are in the display's format (BGRA on some GPUs)
    cmdbuf.blitImage(src, vk::ImageLayout::eTransferSrcOptimal, input, vk::ImageLayout::eGeneral,
                     blit, Scaled() ? vk::Filter::eLinear : vk::Filter::eNearest);
    const VkCommandBuffer cb = cmdbuf;
    lsfg_chain_shared(chain, cb, count); // (its first barrier waits for the blit)
    const bool generated = count >= 1;
    if (generated) {
        lsfg_chain_generate(chain, cb, count, 1, 0);
        Barrier(cmdbuf, vk::PipelineStageFlagBits::eComputeShader,
                vk::AccessFlagBits::eShaderWrite, vk::PipelineStageFlagBits::eTransfer,
                vk::AccessFlagBits::eTransferRead);
    }
    count++;
    return generated;
}

} // namespace Vulkan
