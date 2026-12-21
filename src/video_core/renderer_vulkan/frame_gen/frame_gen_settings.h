// SPDX-License-Identifier: GPL-3.0-or-later
// The frame generation settings, from Azahar's own (Settings::values.frame_gen_*: global and per
// game, in Graphics > Frame generation). Read again about once a second while playing; switching
// a screen on takes effect when the game starts (the screens are set up then). A file lsfg/off in
// the Azahar folder pauses generation (an A/B switch while playing).

#pragma once

#include "common/common_types.h"

namespace Vulkan::FrameGenConfig {

enum class Screens : int { Off = 0, Top = 1, Both = 2 };

struct Settings {
    Screens screens{Screens::Top};
    int flow{25};
    int scale{100};
    int ui{50};

    bool operator==(const Settings&) const = default;

    bool On(bool main_window) const {
        return screens == Screens::Both || (screens == Screens::Top && main_window);
    }
};

/// The settings now (the running game's)
Settings Read();

/// Whether the lsfg/off file pauses generation
bool PausedByFile();

/// Images shown a second on the top screen with generation, over the last second: 0 when none
/// were generated (for the performance overlay)
double ShownRate();
void SetShownRate(double rate);

/// How long before a refresh the top screen has to have an image for it (ns), as Android says: 0
/// where not known
s64 PresentationDeadline();
void SetPresentationDeadline(s64 nanoseconds);

} // namespace Vulkan::FrameGenConfig
