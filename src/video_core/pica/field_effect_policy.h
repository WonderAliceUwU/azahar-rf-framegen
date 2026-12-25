// Copyright 2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

#pragma once

#include <algorithm>
#include <cmath>
#include <utility>
#include "common/common_types.h"

namespace Pica {

/**
 * Isolated policy for an effect that covers a widened bottom screen in several pieces: Inazuma
 * Eleven 1 and 2 cover the world before a street match with a bolt of lightning cut out of a plain
 * colour, six pieces that come in from the right. Taken one by one most of them look like any small
 * flat piece, which keeps its shape in the middle, so the world was still seen at both sides.
 *
 * What tells them is one piece from top to bottom of the screen that reaches past a side: whatever
 * is drawn flat with the same plain texture belongs to it, and is stretched with it. A piece drawn
 * before that one goes by the picture before, where they all still waited out of view.
 *
 * A band that runs across the screen (behind the names before a street match) is the other case:
 * two pieces, each as wide as the screen and the same, side by side. The game puts them back where
 * they began once the second one's end comes to the edge of its own screen, which leaves a gap at
 * the side of a wider one: another copy goes there (NoteBand).
 *
 * And a backdrop may be a quarter of a picture drawn four times, turned round to face the middle
 * (the dark blur behind a notice in Inazuma Eleven 2). A photo in four pieces has another texture,
 * or another part of a large one, in each: the same small texture in two corners tells
 * (NoteQuarter).
 */
class FieldEffectPolicy {
public:
    struct Thresholds {
        /// How far to the sides (unclamped |NDC|) the piece that tells goes at least: a bar as high
        /// as the screen that a menu puts at its side ends there. (The bolt's goes on to 1.057.)
        static constexpr f32 MIN_SIDE_NDC = 1.03f;
        /// Pictures without such a piece after which the effect is over.
        static constexpr u32 PICTURES_KEPT = 3;
        /// How far a piece of a band may be off the width of the screen, or off the end of the
        /// other piece: half a pixel.
        static constexpr f32 BAND_TOLERANCE = 0.003f;
        /// NDC past which a quarter of the screen ends at its edge.
        static constexpr f32 QUARTER_EDGE = 0.98f;
        /// How far from the middle (NDC) such a quarter's other end may be.
        static constexpr f32 QUARTER_MIDDLE = 0.02f;
        /// Largest texture (each way) of such a quarter, 160x120 pixels: with this few texels it is
        /// a blur. (The one behind a notice has 128x128.)
        static constexpr u32 QUARTER_MAX_TEXTURE = 128;
    };

    /// For each plain flat piece from top to bottom of the screen, but not from side to side
    void NoteFullHeight(PAddr texture, f32 max_side_ndc) noexcept {
        // (Once it is known it may swing back: the bolt does, to 1.02)
        if (Covers(texture) || max_side_ndc >= Thresholds::MIN_SIDE_NDC) {
            effect = texture;
            pictures_without = 0;
        }
    }

    /// For each draw onto the bottom screen
    void NoteDraw() noexcept {
        drawn = true;
    }

    /// A picture is done. One nothing was drawn for (it is the last one again) says nothing.
    void EndPicture() noexcept {
        if (drawn && backdrop != 0 && ++pictures_without_backdrop > Thresholds::PICTURES_KEPT) {
            backdrop = 0;
        }
        corners = 0;
        if (drawn && effect != 0 && ++pictures_without > Thresholds::PICTURES_KEPT) {
            effect = 0;
        }
        drawn = false;
        last = {};
    }

    /// For each flat piece with a small picture on it (clamped NDC). Whether it is part of a
    /// backdrop made of the same quarter four times; the very first one is not known yet.
    [[nodiscard]] bool NoteQuarter(PAddr texture, f32 left, f32 right, f32 bottom,
                                   f32 top) noexcept {
        const auto end = [](f32 low, f32 high) -> u32 {
            constexpr f32 edge = Thresholds::QUARTER_EDGE;
            constexpr f32 middle = Thresholds::QUARTER_MIDDLE;
            if (low <= -edge && std::abs(high) <= middle) {
                return 1;
            }
            return high >= edge && std::abs(low) <= middle ? 2 : 0;
        };
        const u32 across = end(left, right);
        const u32 up = end(bottom, top);
        if (across == 0 || up == 0) {
            return false;
        }
        if (texture != quarter) {
            quarter = texture;
            corners = 0;
        }
        const u32 corner = 1U << ((across - 1) * 2 + (up - 1));
        if ((corners & ~corner) != 0) {
            backdrop = texture;
            pictures_without_backdrop = 0;
        }
        corners |= corner;
        return backdrop == texture;
    }

    /// A flat piece with a picture on it, as a viewer sees it: x from the left, the screen from -1
    /// to 1, not cut off at the sides
    struct BandPiece {
        PAddr texture{};
        f32 left{};
        f32 right{};
        f32 bottom{};
        f32 top{};
    };

    /// For each such piece as wide as the bottom screen: how far to the right (negative: to the
    /// left) of it another copy is to go, or 0. `reach` is where the wider screen ends (4/3 for
    /// 16:9).
    [[nodiscard]] f32 NoteBand(const BandPiece& piece, f32 reach) noexcept {
        const f32 off = Thresholds::BAND_TOLERANCE;
        const f32 screen = 2.f; // from -1 to 1
        const BandPiece other = std::exchange(last, piece);
        if (std::abs(piece.right - piece.left - screen) > off || other.texture != piece.texture ||
            other.bottom != piece.bottom || other.top != piece.top ||
            (std::abs(other.right - piece.left) > off &&
             std::abs(other.left - piece.right) > off)) {
            return 0.f;
        }
        const f32 left = std::min(piece.left, other.left);
        const f32 right = std::max(piece.right, other.right);
        // (Where the band does not cover the game's own screen it is on its way in or out)
        if (left > -1.f + off || right < 1.f - off) {
            return 0.f;
        }
        if (right < reach) {
            return right - piece.left;
        }
        return left > -reach ? left - piece.right : 0.f;
    }

    /// Whether a flat draw with this plain texture is part of the effect
    [[nodiscard]] bool Covers(PAddr texture) const noexcept {
        return effect != 0 && texture == effect;
    }

    void Reset() noexcept {
        *this = {};
    }

private:
    BandPiece last{};
    PAddr effect{};
    PAddr backdrop{};
    PAddr quarter{};
    u32 corners{};
    u32 pictures_without_backdrop{};
    u32 pictures_without{};
    bool drawn{};
};

} // namespace Pica
