// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/types.h"

struct SDL_Window;
union SDL_Event;

namespace Deformers {

/// Lets players build own maps in the game and play on them.
void ConnectCreator(u8* image);

/// Called for every frame of the players' side of the game.
void UpdateCreatorClient(void* client);

/// Returns true if the event is for the map creator and not for the game.
bool ProcessCreatorEvent(SDL_Window* window, SDL_Event& event);

/// Whether the game must not see the keyboard and mouse now.
bool CreatorTakesInput();
/// Whether the mouse is used without a cursor by the creator.
bool CreatorLooksAround();

} // namespace Deformers
