// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>

#include "common/types.h"

namespace Deformers {

/// Replaces the contents of a JSON object of the game. Returns whether the text could be read.
bool ReadGameJson(u8* image, void* json, std::string text);

/// Empty if it can't be written.
std::string WriteGameJson(u8* image, void* json);

} // namespace Deformers
