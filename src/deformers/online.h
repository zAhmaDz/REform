// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>
#include "common/types.h"

namespace Deformers {

/// Connects copies of the game directly. One player hosts a local match, whose lobby is a complete
/// server of the game, the others enter it over the network.
void ConnectOnline(u8* image);

/// Opens a match with these options, like the buttons of the menu do. No platform (0) lets the
/// players vote.
bool OpenMatch(u8* image, void* client, const std::string& options, u64 platform, u64 gametype);

/// Port in network byte order to use for a socket that the game opens without choosing one, or 0.
u16 TakeOnlinePort();

/// Tells which socket got that port.
void SetOnlineSocket(s32 socket);

/// Whether something that arrived is too short for the game's own header. The game doesn't check,
/// and crashes on it.
bool IsStrayPacket(s32 socket, const void* data, s64 size);

} // namespace Deformers
