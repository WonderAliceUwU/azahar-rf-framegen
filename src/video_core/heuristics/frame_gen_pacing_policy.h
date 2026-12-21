// Copyright 2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include "common/common_types.h"

namespace VideoCore {

/**
 * Emulation speed with frame generation on: two images per emulated VBlank (a generated one and
 * its real one), queued in order without display times.
 *
 * Left at the 3DS's own rate, the emulation falls behind a 120 Hz display by an image every second
 * or two, and that refresh shows the last image again. The speed is moved a little instead (0.5%
 * on such a display) so that two refreshes go by per VBlank, and corrected so that generated images
 * are ready just before the display takes them. No image is held back for it: images that are
 * ready too early make the speed drop until they are not. Where they wait behind others for a whole
 * refresh, generated images are left out, each of which takes a refresh off all that follow: as
 * many as it takes for the whole queue, which a load can leave several frames long.
 *
 * Pure C++ with no Vulkan or FramePacer dependencies for headless unit testing.
 */
class FrameGenPacingPolicy {
public:
    struct Thresholds {
        /// Refreshes per emulated VBlank: the generated image's and the real one's.
        static constexpr double REFRESHES_PER_VBLANK = 2.0;
        /// How far the display may be from twice the emulated rate to be followed (1%, as
        /// FramePacer: a larger change of speed could be heard).
        static constexpr double MAX_RATE_DIFFERENCE = 0.01;
        /// Generated images whose readiness is looked at: about half a second.
        static constexpr std::size_t WINDOW_SIZE = 32;
        /// Reports needed before the readiness is gone by, until then only the rate is matched.
        static constexpr u32 MIN_REPORTS = 16;
        /// Of the window, how many of the least ready images are left out as one-off spikes.
        static constexpr std::size_t SPIKES = 2;
        /// How early (ns) the least ready image is to be: what FramePacer's low latency aims for.
        static constexpr s64 READY_TARGET_NS = 2'000'000;
        /// Change of speed per ns off the target (0.25% per 5 ms): settles in about 2 seconds.
        static constexpr double CORRECTION_GAIN = 0.0025 / 5'000'000.0;
        /// Largest correction on top of the matched rate (FramePacer's own steady limit).
        static constexpr double MAX_CORRECTION = 0.003;
        /// What the least ready image is to have left (ns) once a refresh is taken off: images that
        /// come late with a queue ahead of them are repeated by Android, which fills it again.
        static constexpr s64 LEAVE_OUT_SPARE_NS = 1'000'000;
        /// Reports to pass over after an image was left out: those of images queued before it, and
        /// at least half a second between two.
        static constexpr u32 SETTLE_REPORTS = 32;
        /// Most generated images left out in a row (a fifth of a second), should the queue not
        /// empty for another reason.
        static constexpr u32 MOST_IN_A_ROW = 12;
        /// Shortest stretch (ns) the refresh period is measured over: a report is a few us off.
        static constexpr s64 MEASURE_NS = 1'000'000'000;
        /// Without reports for this long (ns) what was measured no longer holds.
        static constexpr s64 STALE_NS = 250'000'000;
    };

    /// The display's nominal refresh period. Starts over.
    void SetRefreshPeriod(s64 period_ns) noexcept {
        nominal_period = static_cast<double>(std::max<s64>(period_ns, 0));
        Reset();
    }

    /// An image reached the display at the given time, ready `margin_ns` before it was needed.
    void NoteShown(s64 display_time_ns, s64 margin_ns, bool generated) noexcept {
        if (nominal_period <= 0) {
            return;
        }
        if (last_time != 0 && (display_time_ns <= last_time ||
                               display_time_ns - last_time > Thresholds::STALE_NS)) {
            Reset();
        }
        last_time = display_time_ns;
        if (anchor == 0) {
            anchor = display_time_ns;
        } else if (display_time_ns - anchor >= Thresholds::MEASURE_NS) {
            const double elapsed = static_cast<double>(display_time_ns - anchor);
            const double measured = elapsed / std::round(elapsed / period);
            if (std::abs(measured / nominal_period - 1.0) < Thresholds::MAX_RATE_DIFFERENCE) {
                period += (measured - period) * 0.5;
            }
            anchor = display_time_ns;
        }
        if (generated && settling > 0) {
            settling--;
        } else if (generated) {
            margins[reports++ % margins.size()] = margin_ns;
        }
    }

    /// The speed, relative to the nominal one, for images meant to be `image_period_ns` apart. 1
    /// where the display is not at twice their rate.
    [[nodiscard]] double SpeedScale(double image_period_ns) const noexcept {
        if (period <= 0 || last_time == 0) {
            return 1.0;
        }
        const double matched = image_period_ns / (Thresholds::REFRESHES_PER_VBLANK * period);
        if (std::abs(matched - 1.0) >= Thresholds::MAX_RATE_DIFFERENCE) {
            return 1.0;
        }
        if (reports < Thresholds::MIN_REPORTS) {
            return matched;
        }
        const double off = static_cast<double>(Thresholds::READY_TARGET_NS - LowMargin());
        return matched + std::clamp(off * Thresholds::CORRECTION_GAIN, -Thresholds::MAX_CORRECTION,
                                    Thresholds::MAX_CORRECTION);
    }

    /// Whether to leave out the next generated image, because the recent ones all waited for a
    /// refresh or more: true for as many images as there are refreshes to take off, those of the
    /// frames waiting to be presented included, then not until the images after them were looked
    /// at. Where images are ready just in time the GPU is what is behind, and none are left out.
    [[nodiscard]] bool TakeLeaveOut(u32 frames_waiting) noexcept {
        if (to_leave_out > 0) {
            to_leave_out--;
            return true;
        }
        if (period <= 0 || reports < Thresholds::WINDOW_SIZE ||
            static_cast<double>(LowMargin() - Thresholds::LEAVE_OUT_SPARE_NS) < period) {
            return false;
        }
        const double early = static_cast<double>(LowMargin() - Thresholds::LEAVE_OUT_SPARE_NS);
        const u32 refreshes =
            static_cast<u32>(early / period) +
            frames_waiting * static_cast<u32>(Thresholds::REFRESHES_PER_VBLANK);
        to_leave_out = std::min(refreshes, Thresholds::MOST_IN_A_ROW) - 1;
        reports = 0;
        settling = Thresholds::SETTLE_REPORTS;
        return true;
    }

    /// How early the least ready of the recent generated images was, spikes left out.
    [[nodiscard]] s64 LowMargin() const noexcept {
        const std::size_t n = std::min<std::size_t>(reports, margins.size());
        if (n == 0) {
            return 0;
        }
        auto sorted = margins;
        const std::size_t index = std::min(Thresholds::SPIKES, n - 1);
        std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(index),
                         sorted.begin() + static_cast<std::ptrdiff_t>(n));
        return sorted[index];
    }

    void Reset() noexcept {
        period = nominal_period;
        margins = {};
        reports = 0;
        settling = 0;
        to_leave_out = 0;
        last_time = 0;
        anchor = 0;
    }

private:
    double nominal_period{};
    double period{};
    std::array<s64, Thresholds::WINDOW_SIZE> margins{};
    u32 reports{};
    u32 settling{};
    u32 to_leave_out{};
    s64 last_time{};
    s64 anchor{};
};

} // namespace VideoCore
