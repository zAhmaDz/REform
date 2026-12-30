// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <atomic>
#include <algorithm>
#include <fstream>
#include <utility>
#include <fmt/format.h>

#include "common/path_util.h"
#include "common/types.h"
#include "core/debug_state.h"
#include "deformers/frame_log.h"
#include "deformers/port_settings.h"

namespace Deformers {

using Clock = std::chrono::steady_clock;

static std::atomic<u32> num_compiles{};
static std::atomic<u64> compile_us{};

static double Milliseconds(Clock::duration duration) {
    return std::chrono::duration<double, std::milli>(duration).count();
}

void LogFrame(bool is_generated) {
    if (!Settings().frame_log) {
        return;
    }
    // Only called by the thread that shows the frames.
    static std::ofstream file{Common::FS::GetUserPath(Common::FS::PathType::LogDir) / "frames.csv"};
    static std::ofstream generated_file{
        Common::FS::GetUserPath(Common::FS::PathType::LogDir) / "generated.csv"};
    static const auto begin = Clock::now();
    static auto last = begin;
    static auto last_flush = begin;

    const auto now = Clock::now();
    if (is_generated) {
        generated_file << fmt::format("{:.2f}\n", Milliseconds(now.time_since_epoch()));
        return;
    }
    file << fmt::format("{:.2f},{:.2f},{},{:.2f},{:.0f}\n", Milliseconds(now.time_since_epoch()),
                        Milliseconds(now - last), num_compiles.exchange(0),
                        compile_us.exchange(0) / 1000.0, DebugState.GetDrawCallsAvg());
    last = now;
    if (now - last_flush > std::chrono::seconds{1}) {
        last_flush = now;
        file.flush();
        generated_file.flush();
    }
}

CompileTimer::CompileTimer() : start{Clock::now()} {}

CompileTimer::~CompileTimer() {
    ++num_compiles;
    compile_us += static_cast<u64>(Milliseconds(Clock::now() - start) * 1000.0);
}

static u32 missing_objects; // only used by the thread that processes the GPU commands

void NoteMissingObjects(u32 num_pending) {
    missing_objects = std::max({missing_objects, num_pending, 1u});
}

u32 TakeMissingObjects() {
    return std::exchange(missing_objects, 0);
}

bool ShouldHoldPicture(u32 num_missing) {
    // A single late object in a match is less annoying than a pause.
    constexpr u32 MinMissing = 6;
    constexpr auto MaxHold = std::chrono::milliseconds{2500};
    static bool is_holding;
    static bool is_expired;
    static std::chrono::steady_clock::time_point hold_start;

    if (num_missing == 0) {
        is_holding = false;
        is_expired = false;
        return false;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!is_holding) {
        if (is_expired || num_missing < MinMissing) {
            return false;
        }
        is_holding = true;
        hold_start = now;
    }
    if (now - hold_start > MaxHold) {
        is_holding = false;
        is_expired = true;
        return false;
    }
    return true;
}

} // namespace Deformers
