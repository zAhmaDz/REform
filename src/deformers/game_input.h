// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/types.h"

struct SDL_Window;
union SDL_Event;

namespace Deformers {

/// Makes the game read the keyboard and mouse of the PC, which its PS4 version only partly does,
/// and choose its button icons by the device in use.
void ConnectInput(u8* image);

/// Holds or releases the key that leaves the title screen.
void PressStart(bool down);

/// The same for going back from a message.
void PressBack(bool down);

/// Looks at an event of the window. Returns true if it is only meant for the game.
bool ProcessInputEvent(SDL_Window* window, const SDL_Event& event);

} // namespace Deformers
