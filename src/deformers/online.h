// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/types.h"

namespace Deformers {

/// Connects copies of the game directly. One player hosts a local match, whose lobby is a complete
/// server of the game, the others enter it over the network.
void ConnectOnline(u8* image);

/// Port in network byte order to use for a socket that the game opens without choosing one, or 0.
u16 TakeOnlinePort();

} // namespace Deformers
