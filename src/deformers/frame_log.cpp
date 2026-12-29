// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <atomic>
#include <fstream>
#include <fmt/format.h>

#include "common/path_util.h"
#include "common/types.h"
#include "deformers/frame_log.h"
#include "deformers/port_settings.h"

namespace Deformers {

using Clock = std::chrono::steady_clock;

static std::atomic<u32> num_compiles{};
static std::atomic<u64> compile_us{};

static double Milliseconds(Clock::duration duration) {
    return std::chrono::duration<double, std::milli>(duration).count();
}

void LogFrame() {
    if (!Settings().frame_log) {
        return;
    }
    // Only called by the thread that shows the frames.
    static std::ofstream file{Common::FS::GetUserPath(Common::FS::PathType::LogDir) / "frames.csv"};
    static const auto begin = Clock::now();
    static auto last = begin;
    static auto last_flush = begin;

    const auto now = Clock::now();
    file << fmt::format("{:.2f},{:.2f},{},{:.2f}\n", Milliseconds(now.time_since_epoch()),
                        Milliseconds(now - last), num_compiles.exchange(0),
                        compile_us.exchange(0) / 1000.0);
    last = now;
    if (now - last_flush > std::chrono::seconds{1}) {
        last_flush = now;
        file.flush();
    }
}

CompileTimer::CompileTimer() : start{Clock::now()} {}

CompileTimer::~CompileTimer() {
    ++num_compiles;
    compile_us += static_cast<u64>(Milliseconds(Clock::now() - start) * 1000.0);
}

} // namespace Deformers
