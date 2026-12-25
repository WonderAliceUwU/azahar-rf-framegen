// Copyright 2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

#pragma once

#include "common/common_types.h"

namespace Pica {

/**
 * Isolated policy for an effect that covers a widened bottom screen in several pieces: Inazuma
 * Eleven 1 and 2 cover the world before a street match with a bolt of lightning cut out of a plain
 * colour, six pieces that come in from the right. Taken one by one most of them look like any small
 * flat piece, which keeps its shape in the middle, so the world was still seen at both sides.
 *
 * What tells them is one piece from top to bottom of the screen that reaches past a side: whatever is
 * drawn flat with the same plain texture belongs to it, and is stretched with it. A piece drawn
 * before that one goes by the picture before, where they all still waited out of view.
 */
class FieldEffectPolicy {
public:
    struct Thresholds {
        /// How far to the sides (unclamped |NDC|) the piece that tells goes at least: a bar as high as
        /// the screen that a menu puts at its side ends there. (The bolt's goes on to 1.057.)
        static constexpr f32 MIN_SIDE_NDC = 1.03f;
        /// Pictures without such a piece after which the effect is over.
        static constexpr u32 PICTURES_KEPT = 3;
    };

    /// For each plain flat piece from top to bottom of the screen, but not from side to side
    void NoteFullHeight(PAddr texture, f32 max_side_ndc) noexcept {
        if (max_side_ndc >= Thresholds::MIN_SIDE_NDC) {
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
        if (drawn && effect != 0 && ++pictures_without > Thresholds::PICTURES_KEPT) {
            effect = 0;
        }
        drawn = false;
    }

    /// Whether a flat draw with this plain texture is part of the effect
    [[nodiscard]] bool Covers(PAddr texture) const noexcept {
        return effect != 0 && texture == effect;
    }

    void Reset() noexcept {
        *this = {};
    }

private:
    PAddr effect{};
    u32 pictures_without{};
    bool drawn{};
};

} // namespace Pica
