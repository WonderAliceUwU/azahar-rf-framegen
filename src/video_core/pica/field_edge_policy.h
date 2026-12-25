// Copyright 2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

#pragma once

#include <array>
#include <cstddef>
#include "common/common_types.h"
#include "video_core/pica/field_screen_policy.h"

namespace Pica {

/**
 * Isolated policy for what a game draws flat over its world on the bottom screen and belongs to
 * one of its sides (FieldScreenPolicy): a button in a corner, the panels of a menu. The world is
 * shown wider than the screen it was made for, so these go to the sides of the picture, at the
 * distance from them the game gives them; everything else flat stays about the middle.
 *
 * `load/mods/<title id>/widescreen.txt` names them by where they are, in pixels of the bottom
 * screen: `field_left`, `field_right` and, for while the game's menu is open over the world
 * (`field_menu = <pointer>`), `menu_left`, `menu_right`, each `= <x0> <y0> <x1> <y1>`. A menu that
 * reaches down beside what is at the right has a second, narrower and taller, `menu_left_low`.
 *
 * A touch where a piece is seen is told to the game where the game has it; one where it no longer
 * is, beside it. So a game needs to know nothing about it, whatever the shape of the display.
 */
class FieldEdgePolicy {
public:
    struct Thresholds {
        /// The bottom screen, in the pixels the areas are given in.
        static constexpr f32 WIDTH = 320.f;
        /// Its height, likewise.
        static constexpr f32 HEIGHT = 240.f;
        /// How far past its area a piece may go: what a button sways, and rounding.
        static constexpr f32 MARGIN = 2.f;
        /// Over the world, dialogs are drawn letter by letter: only a piece this much of the area
        /// each way is the button it was made for. (The bag of Inazuma Eleven: 0.67 and more.)
        static constexpr f32 MIN_FIELD_PART = 0.5f;
        /// Vertices of the largest flat draw looked at while the menu is open: 32 quads. The lines
        /// of text of Inazuma Eleven have 18.
        static constexpr u32 MAX_MENU_VERTICES = 192;
    };

    enum Area : std::size_t { FieldLeft, FieldRight, MenuLeft, MenuRight, MenuLeftLow, Areas };

    /// In pixels, from the upper left corner; empty where the game has none
    struct Rect {
        f32 left{};
        f32 top{};
        f32 right{};
        f32 bottom{};
        [[nodiscard]] bool IsEmpty() const noexcept {
            return !(right > left && bottom > top);
        }
        bool operator==(const Rect&) const = default;
    };

    void Set(Area area, const Rect& rect) noexcept {
        areas[area] = rect;
    }

    void Reset() noexcept {
        areas = {};
    }

    [[nodiscard]] bool HasAny(FieldScene scene) const noexcept {
        for (std::size_t i = 0; i < Areas; ++i) {
            if (IsOn(i, scene) && !areas[i].IsEmpty()) {
                return true;
            }
        }
        return false;
    }

    /// The side a flat piece goes to: -1 left, 1 right, 0 none
    [[nodiscard]] s32 SideOf(FieldScene scene, const Rect& piece) const noexcept {
        const f32 margin = Thresholds::MARGIN;
        for (std::size_t i = 0; i < Areas; ++i) {
            const Rect& area = areas[i];
            if (!IsOn(i, scene) || area.IsEmpty() || piece.left < area.left - margin ||
                piece.right > area.right + margin || piece.top < area.top - margin ||
                piece.bottom > area.bottom + margin) {
                continue;
            }
            const f32 part = i < MenuLeft ? Thresholds::MIN_FIELD_PART : 0.f;
            if (piece.right - piece.left >= part * (area.right - area.left) &&
                piece.bottom - piece.top >= part * (area.bottom - area.top)) {
                return SideAt(i);
            }
        }
        return 0;
    }

    /// Where the game is told a touch is, across: `x` and `y` in its pixels (x past the screen
    /// where the picture is wider), `widening` how much wider than the screen the picture is.
    [[nodiscard]] f32 TouchX(FieldScene scene, f32 x, f32 y, f32 widening) const noexcept {
        const f32 shift = Thresholds::WIDTH / 2.f * (widening - 1.f);
        for (std::size_t i = 0; shift != 0.f && i < Areas; ++i) {
            const Rect& area = areas[i];
            if (!IsOn(i, scene) || area.IsEmpty() || y < area.top || y >= area.bottom) {
                continue;
            }
            if (SideAt(i) > 0) {
                if (x >= area.left + shift) {
                    return x - shift;
                }
                if (x >= area.left) {
                    return area.left - 1.f;
                }
            } else {
                if (x < area.right - shift) {
                    return x + shift;
                }
                if (x < area.right) {
                    return area.right;
                }
            }
        }
        return x;
    }

    bool operator==(const FieldEdgePolicy&) const = default;

private:
    [[nodiscard]] static constexpr s32 SideAt(std::size_t area) noexcept {
        return area == FieldRight || area == MenuRight ? 1 : -1;
    }

    /// (The last pictures of the world as it was are still seen when the menu is there)
    [[nodiscard]] static constexpr bool IsOn(std::size_t area, FieldScene scene) noexcept {
        return scene == FieldScene::Menu || (scene == FieldScene::World && area < MenuLeft);
    }

    std::array<Rect, Areas> areas{};
};

} // namespace Pica
