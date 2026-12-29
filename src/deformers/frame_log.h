// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <chrono>

namespace Deformers {

/// Records the time between shown frames and what delayed them, to measure how smooth the game is.
/// Does nothing unless the "frame_log" setting is on.
void LogFrame();

/// Adds the lifetime of the object to the shader compile time of the current frame.
class CompileTimer {
public:
    CompileTimer();
    ~CompileTimer();

private:
    std::chrono::steady_clock::time_point start;
};

} // namespace Deformers
