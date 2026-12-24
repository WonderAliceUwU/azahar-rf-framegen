// Copyright 2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include "common/common_types.h"

namespace Pica {

/// What a picture was drawn as, for a game with a scene on the bottom screen (FieldScreenPolicy)
enum class FieldScene : u8 {
    None,  ///< Each screen in its own place
    World, ///< The game's world is on the bottom screen, a map on the top one
    Menu,  ///< The same with the game's menu open over the world
    Match, ///< A match is on it, and touches past its sides mean something to the game
};

/**
 * Isolated policy for games that draw their 3D world on the bottom screen and a map on the top one
 * (Inazuma Eleven 1 and 2): while the world is on, the bottom screen's picture is drawn for the
 * place the top screen has, and the two change places on the displays.
 *
 * `field = bottom` in `load/mods/<title id>/widescreen.txt` turns it on; `field_flag = <stamp>
 * <count>` names two words of the game's memory (hexadecimal addresses), its count of VBlanks and
 * the count a patch of the game last found the world on at (0: it is off). Without the flag the
 * world is taken to be on all the time. `match_flag = <stamp> <count>` does the same for a match
 * (Inazuma Eleven plays them on the bottom screen too): the top screen's picture is laid out for
 * the place it is shown in then, never cropped (MatchLayoutPolicy), and touches are told as far as
 * the picture goes, x below 0 and above 319 included. A patch of the game that writes that stamp
 * has to read them with a sign.
 *
 * `field_menu = <pointer>` names a word with the address of the game's count of windows of a menu
 * open over the world (FieldEdgePolicy), or 0. It is read when a picture is handed over.
 *
 * What a picture was drawn as goes with the picture: the flag is read where the game hands over a
 * command list, the transfer that follows notes it for the buffer it fills, and the displays go by
 * the buffer they show. So no picture is ever shown in one way and drawn in the other.
 */
class FieldScreenPolicy {
public:
    struct Thresholds {
        /// VBlanks after which a stamp no longer counts: the phase of the game that writes it is
        /// over. Inazuma Eleven leaves it at most 3 old while its world is on.
        static constexpr s32 STALE_VBLANKS = 8;
        /// The stamp may be this far ahead of the count (its lowest bit is always set).
        static constexpr s32 AHEAD_VBLANKS = 1;
        /// Buffers whose kind is remembered: two or three for each of the screens.
        static constexpr std::size_t BUFFERS = 8;
    };

    void Configure(bool wanted_, VAddr stamp_, VAddr count_) noexcept {
        wanted = wanted_;
        stamp = stamp_;
        count = count_;
    }

    void ConfigureMatch(VAddr stamp_, VAddr count_) noexcept {
        match_stamp = stamp_;
        match_count = count_;
    }

    void ConfigureMenu(VAddr pointer) noexcept {
        menu_pointer = pointer;
    }

    /// `field_map = 4:3`: of the top screen's picture only the middle is shown, which fills the
    /// place of the bottom screen; otherwise all of it, with bars above and below
    void SetCropsMap(bool crops) noexcept {
        crops_map = crops;
    }

    [[nodiscard]] bool CropsMap(FieldScene scene) const noexcept {
        return crops_map && (scene == FieldScene::World || scene == FieldScene::Menu);
    }

    void Reset() noexcept {
        *this = {};
    }

    /// What was drawn before is not known any more (a state was loaded)
    void ForgetBuffers() noexcept {
        buffers = {};
        next = 0;
    }

    [[nodiscard]] bool Wanted() const noexcept {
        return wanted;
    }

    [[nodiscard]] static bool IsOn(u32 stamp_value, u32 count_value) noexcept {
        const s32 age = static_cast<s32>(count_value - stamp_value);
        return stamp_value != 0 && age >= -Thresholds::AHEAD_VBLANKS &&
               age <= Thresholds::STALE_VBLANKS;
    }

    /// What is on in the game's memory as it is now. `read` gives a word of it, or nothing where
    /// there is no memory.
    template <typename ReadFn>
    [[nodiscard]] FieldScene Sample(ReadFn&& read) const {
        if (!wanted) {
            return FieldScene::None;
        }
        const auto is_on = [&read](VAddr stamp_at, VAddr count_at) {
            const std::optional<u32> stamp_value = read(stamp_at);
            const std::optional<u32> count_value = read(count_at);
            return stamp_value && count_value && IsOn(*stamp_value, *count_value);
        };
        if (match_stamp != 0 && is_on(match_stamp, match_count)) {
            return FieldScene::Match;
        }
        if (stamp != 0 && !is_on(stamp, count)) {
            return FieldScene::None;
        }
        const std::optional<u32> windows_at =
            menu_pointer != 0 ? read(menu_pointer) : std::nullopt;
        const bool has_menu = windows_at && *windows_at != 0 && read(*windows_at).value_or(0) != 0;
        return has_menu ? FieldScene::Menu : FieldScene::World;
    }

    /// For the draws from here on. True when it changed: what was kept of a picture drawn the
    /// other way does not stand for one drawn from now on.
    bool SetDrawn(FieldScene scene) noexcept {
        const bool changed = drawn != scene;
        drawn = scene;
        return changed;
    }

    [[nodiscard]] FieldScene Drawn() const noexcept {
        return drawn;
    }

    /// What was drawn last went into this buffer
    void NoteTransfer(PAddr output) noexcept {
        if (!wanted || output == 0) {
            return;
        }
        for (Buffer& buffer : buffers) {
            if (buffer.address == output) {
                buffer.scene = drawn;
                return;
            }
        }
        buffers[next++ % buffers.size()] = {output, drawn};
    }

    /// What the buffer on the bottom screen was drawn as
    [[nodiscard]] FieldScene Shown(PAddr bottom_buffer) const noexcept {
        if (!wanted) {
            return FieldScene::None;
        }
        for (const Buffer& buffer : buffers) {
            if (buffer.address == bottom_buffer && buffer.address != 0) {
                return buffer.scene;
            }
        }
        return drawn;
    }

private:
    struct Buffer {
        PAddr address{};
        FieldScene scene{};
    };

    bool wanted{};
    FieldScene drawn{};
    bool crops_map{};
    VAddr stamp{};
    VAddr count{};
    VAddr match_stamp{};
    VAddr match_count{};
    VAddr menu_pointer{};
    std::array<Buffer, Thresholds::BUFFERS> buffers{};
    std::size_t next{};
};

} // namespace Pica
