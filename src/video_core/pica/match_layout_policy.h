// Copyright 2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include "common/common_types.h"

namespace Pica {

/**
 * Isolated policy for the flat pictures of a match played on the bottom screen (FieldScene::Match,
 * see field_screen_policy.h), while the two screens are in each other's place on the displays.
 *
 * The top screen's picture (scoreboard, duel panel) is laid out for the shape of the place it is
 * shown in, which it fills: its pieces keep their proportions about the middle, the scoreboard that
 * hangs from the upper edge stays there, and only what covers the screen from edge to edge (the
 * backdrop, whole or in four quarters, a fade) is stretched.
 *
 * On the bottom screen a strip as wide as the screen but not as high (the values of a duel, all in
 * one picture) keeps its proportions too, and its ends go on to the sides (SplitsStrip).
 *
 * Positions are those of a viewer: x from the left, y upwards, the screen from -1 to 1.
 */
class MatchLayoutPolicy {
public:
    struct Thresholds {
        /// Shape of the console's top screen.
        static constexpr f32 TOP_RATIO = 5.f / 3.f;
        /// Places nearer than this to that shape differ by the rounding of a layout only.
        static constexpr f32 RATIO_TOLERANCE = 0.004f;
        /// Shapes beyond this (either way) are taken as this: no display has them, a window
        /// being resized may.
        static constexpr f32 MAX_SCALE = 2.f;
        /// From here on a piece reaches the edge of the screen (as WideScreenPolicy has it).
        static constexpr f32 EDGE = 0.98f;
        /// How far down a scoreboard may reach: those of Inazuma Eleven end at 0.75 and 0.77.
        static constexpr f32 HEADER_LOWEST = 0.6f;
        /// How far off the middle its frame may be. (They are at 0.)
        static constexpr f32 HEADER_OFF_CENTRE = 0.03f;
        /// How far past its frame the pieces on it may go: about a pixel.
        static constexpr f32 HEADER_MARGIN = 0.01f;
        /// How far into a strip its ends are taken from, of its width: past the half texel that is
        /// blended with what is beyond the picture, in one of 256 texels.
        static constexpr f32 STRIP_END = 0.002f;
    };

    /// What a piece takes up; it may go past the screen
    struct Box {
        f32 left{};
        f32 right{};
        f32 bottom{};
        f32 top{};
    };

    /// Where a piece goes: position * scale + offset
    struct Placement {
        f32 scale_x{1.f};
        f32 scale_y{1.f};
        f32 offset_y{};
        bool operator==(const Placement&) const = default;
    };

    /// Shape (width / height) of the place the top screen's picture is shown in meanwhile
    void SetPlaceRatio(f32 ratio) noexcept {
        place_ratio.store(ratio, std::memory_order_relaxed);
    }

    /// Whether the picture has to be laid out anew for that place
    [[nodiscard]] bool IsOtherShape() const noexcept {
        const f32 scale = place_ratio.load(std::memory_order_relaxed) / Thresholds::TOP_RATIO;
        return std::isfinite(scale) && scale > 0.f &&
               std::abs(scale - 1.f) >= Thresholds::RATIO_TOLERANCE;
    }

    /// What was drawn is a picture now: the next one has its own scoreboard, or none
    void EndPicture() noexcept {
        has_header = false;
    }

    void Reset() noexcept {
        place_ratio.store(Thresholds::TOP_RATIO, std::memory_order_relaxed);
        EndPicture();
    }

    /// For each small piece of the top screen, in the order they are drawn: a frame that hangs
    /// from the upper edge in the middle is the scoreboard's.
    void NotePiece(const Box& box) noexcept {
        if (!has_header && box.top >= Thresholds::EDGE && box.bottom < Thresholds::EDGE &&
            box.bottom >= Thresholds::HEADER_LOWEST && box.left > -Thresholds::EDGE &&
            std::abs(box.left + box.right) <= Thresholds::HEADER_OFF_CENTRE) {
            has_header = true;
            header = box;
        }
    }

    /// Where a piece goes. `plain`: it is a plain colour, or nearly
    [[nodiscard]] Placement Place(const Box& box, bool plain = false) const noexcept {
        Placement out;
        // (What waits past an edge is not to come into view)
        if (box.right <= -1.f || box.left >= 1.f || box.top <= -1.f || box.bottom >= 1.f) {
            return out;
        }
        const f32 scale = std::clamp(place_ratio.load(std::memory_order_relaxed) /
                                         Thresholds::TOP_RATIO,
                                     1.f / Thresholds::MAX_SCALE, Thresholds::MAX_SCALE);
        if (plain && IsBackdropTile(box)) {
            return out;
        }
        if (scale > 1.f) {
            if (box.left > -Thresholds::EDGE || box.right < Thresholds::EDGE) {
                out.scale_x = 1.f / scale;
            }
            return out;
        }
        if (box.bottom <= -Thresholds::EDGE && box.top >= Thresholds::EDGE) {
            return out;
        }
        out.scale_y = scale;
        if (has_header && box.bottom >= header.bottom - Thresholds::HEADER_MARGIN &&
            box.left >= header.left - Thresholds::HEADER_MARGIN &&
            box.right <= header.right + Thresholds::HEADER_MARGIN) {
            out.offset_y = 1.f - scale;
        }
        return out;
    }

    /// Whether a flat piece of the bottom screen is a strip: from side to side, not from top to
    /// bottom
    [[nodiscard]] static bool SplitsStrip(const Box& box) noexcept {
        return box.left <= -Thresholds::EDGE && box.right >= Thresholds::EDGE &&
               (box.bottom > -Thresholds::EDGE || box.top < Thresholds::EDGE);
    }

    /// Whether a plain piece is one of four that make up a backdrop: a quarter of the screen, in a
    /// corner (the panel of a street match in Inazuma Eleven 2)
    [[nodiscard]] static bool IsBackdropTile(const Box& box) noexcept {
        constexpr f32 EDGE = Thresholds::EDGE;
        return box.right - box.left >= EDGE && box.top - box.bottom >= EDGE &&
               (box.left <= -EDGE || box.right >= EDGE) && (box.bottom <= -EDGE || box.top >= EDGE);
    }

private:
    std::atomic<f32> place_ratio{Thresholds::TOP_RATIO};
    Box header{};
    bool has_header{};
};

} // namespace Pica
