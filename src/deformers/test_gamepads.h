// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <SDL3/SDL_events.h>
#include "common/types.h"

namespace Deformers {

/// Adds gamepads that don't exist, to test split screen without the devices.
void AddTestGamepads(u32 count);

/// F1 to F4 press A on one of them, F5 presses Start on all, F6 makes them move around on their own and
/// F7 presses X on all.
/// Returns true if the event was used.
bool ControlTestGamepads(const SDL_Event& event);

} // namespace Deformers
