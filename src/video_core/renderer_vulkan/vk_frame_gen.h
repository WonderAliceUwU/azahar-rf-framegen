// SPDX-License-Identifier: GPL-3.0-or-later
// Frame generation with Lossless Scaling's LSFG shaders (frame_gen/, GPL-3.0-or-later), from the
// player's own Lossless.dll, which is never part of the app.

#pragma once

#include <array>
#include <string>
#include "common/common_types.h"
#include "video_core/renderer_vulkan/frame_gen/frame_gen_settings.h"
#include "video_core/renderer_vulkan/vk_common.h"

struct lsfg_chain;

namespace Vulkan {

class Instance;

/// One image generated between each two composited images of a window (2x), with the settings of
/// frame_gen_settings.h.
class FrameGen {
public:
    FrameGen(const Instance& instance, bool main_window);
    ~FrameGen();

    FrameGen(const FrameGen&) = delete;
    FrameGen& operator=(const FrameGen&) = delete;

    /// Whether the running game has frame generation on this window
    static bool Wanted(bool main_window);

    /// False once something it needs is missing (the reason is in the log)
    bool Usable() const {
        return state >= 0;
    }

    /// Makes the chain for images of w x h if it is not made for them (at the settings' scale).
    /// Submits and waits for the queue: call it with the queue's submissions held. False when
    /// frame generation is unusable.
    bool Prepare(u32 w, u32 h);

    /// Records into cmdbuf: src (w x h, in eTransferSrcOptimal, its writes made visible to
    /// transfer reads) into the chain, and when there is a previous image, the image between the
    /// two into Output(), left in eGeneral and readable by transfers. True when it generated.
    bool Record(vk::CommandBuffer cmdbuf, vk::Image src, u32 w, u32 h);

    /// The generated image, OutputWidth() x OutputHeight() (smaller than the window's below 100%
    /// scale)
    vk::Image Output() const {
        return out_images[0];
    }
    u32 OutputWidth() const {
        return chain_width;
    }
    u32 OutputHeight() const {
        return chain_height;
    }
    bool Scaled() const {
        return chain_width != width || chain_height != height;
    }

    /// Off for now: the lsfg/off file, or this window left out by the settings (both read again
    /// about once a second, the other settings too). The chain starts over when it comes back.
    bool Paused();

    /// The next image starts over (no image to generate from): after a pause, a resize
    void Restart() {
        count = 0;
    }

private:
    bool Load();
    void Teardown();
    bool MakeOutputs(u32 w, u32 h);

    const Instance& instance;
    const bool main_window;
    int state{}; ///< 0 not loaded yet, 1 ready, -1 unusable
    void* modules{};
    lsfg_chain* chain{};
    u32 width{};  ///< Of the window's images
    u32 height{};
    u32 chain_width{}; ///< Of the chain's
    u32 chain_height{};
    FrameGenConfig::Settings settings{};
    u64 count{};
    u32 pause_check{};
    bool paused{};
    static constexpr size_t NUM_OUTPUTS = 3; ///< LSFG_MAX_GENERATIONS: the chain writes them all
    std::array<vk::Image, NUM_OUTPUTS> out_images{};
    std::array<vk::DeviceMemory, NUM_OUTPUTS> out_memory{};
    std::array<vk::ImageView, NUM_OUTPUTS> out_views{};
};

} // namespace Vulkan
