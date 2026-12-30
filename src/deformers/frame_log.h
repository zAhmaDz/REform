// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <chrono>
#include "common/types.h"

namespace Deformers {

/// Records the time between shown frames and what delayed them, to measure how smooth the game is.
/// Does nothing unless the "frame_log" setting is on.
void LogFrame(bool is_generated = false);

/// The picture being drawn lacks objects, because this many shaders are still being compiled.
void NoteMissingObjects(u32 num_pending);

/// Number of missing shaders of the picture that was just finished.
u32 TakeMissingObjects();

/// Whether to keep the previous picture, because too much is missing in this one. That is the case
/// for a moment when a level or a menu is shown for the first time.
bool ShouldHoldPicture(u32 num_missing);

/// Adds the lifetime of the object to the shader compile time of the current frame.
class CompileTimer {
public:
    CompileTimer();
    ~CompileTimer();

private:
    std::chrono::steady_clock::time_point start;
};

} // namespace Deformers
