// Copyright 2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include "common/common_types.h"

namespace Pica {

/**
 * Isolated policy for games that draw their 3D world on the bottom screen and a map on the top one
 * (Inazuma Eleven 1 and 2): while the world is on, the bottom screen's picture is drawn for the
 * place the top screen has, and the two change places on the displays.
 *
 * `field = bottom` in `load/mods/<title id>/widescreen.txt` turns it on; `field_flag = <stamp>
 * <count>` names two words of the game's memory (hexadecimal addresses), its count of VBlanks and
 * the count a patch of the game last found the world on at (0: it is off). Without the flag the
 * world is taken to be on all the time.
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

    /// `field_map = 4:3`: of the top screen's picture only the middle is shown, which fills the
    /// place of the bottom screen; otherwise all of it, with bars above and below
    void SetCropsMap(bool crops) noexcept {
        crops_map = crops;
    }

    [[nodiscard]] bool CropsMap() const noexcept {
        return crops_map;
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

    /// Whether the world is on in the game's memory as it is now. `read` gives a word of it, or
    /// nothing where there is no memory.
    template <typename ReadFn>
    [[nodiscard]] bool Sample(ReadFn&& read) const {
        if (!wanted || stamp == 0) {
            return wanted;
        }
        const std::optional<u32> stamp_value = read(stamp);
        const std::optional<u32> count_value = read(count);
        return stamp_value && count_value && IsOn(*stamp_value, *count_value);
    }

    /// For the draws from here on. True when it changed: what was kept of a picture drawn the
    /// other way does not stand for one drawn from now on.
    bool SetDrawn(bool on) noexcept {
        const bool changed = drawn != on;
        drawn = on;
        return changed;
    }

    [[nodiscard]] bool Drawn() const noexcept {
        return drawn;
    }

    /// What was drawn last went into this buffer
    void NoteTransfer(PAddr output) noexcept {
        if (!wanted || output == 0) {
            return;
        }
        for (Buffer& buffer : buffers) {
            if (buffer.address == output) {
                buffer.field = drawn;
                return;
            }
        }
        buffers[next++ % buffers.size()] = {output, drawn};
    }

    /// Whether the buffer on the bottom screen was drawn as the world
    [[nodiscard]] bool Shown(PAddr bottom_buffer) const noexcept {
        if (!wanted) {
            return false;
        }
        for (const Buffer& buffer : buffers) {
            if (buffer.address == bottom_buffer && buffer.address != 0) {
                return buffer.field;
            }
        }
        return drawn;
    }

private:
    struct Buffer {
        PAddr address{};
        bool field{};
    };

    bool wanted{};
    bool drawn{};
    bool crops_map{};
    VAddr stamp{};
    VAddr count{};
    std::array<Buffer, Thresholds::BUFFERS> buffers{};
    std::size_t next{};
};

} // namespace Pica
