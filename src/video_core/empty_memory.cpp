// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <utility>
#include <vector>

#include "common/alignment.h"
#include "core/kernel/kernel.h"
#include "video_core/page_manager.h"
#include "video_core/empty_memory.h"

namespace VideoCore {

// Written memory is given up in blocks of this size, the pages of the game. The small textures
// between the targets change on their own.
constexpr u64 BlockSize = 16_KB;

bool EmptyMemory::Check(VAddr addr, u64 size) {
    const auto* memory = Core::Memory::Instance();
    // Most memory that isn't empty shows that quickly.
    constexpr u64 SampleStep = 64_KB;
    for (u64 offset = 0; offset < size; offset += SampleStep) {
        if (!memory->IsSparseMemoryZero(addr + offset, sizeof(u64))) {
            return false;
        }
    }

    const VAddr begin = Common::AlignDown(addr, PageManager::GetPageSize());
    const VAddr end = Common::AlignUp(addr + size, PageManager::GetPageSize());
    std::vector<std::pair<VAddr, VAddr>> unknown_ranges;
    {
        // Watches the memory before reading it, so that no change is missed.
        std::scoped_lock lock{mutex};
        VAddr known_end = begin;
        watched_ranges.ForEachInRange(begin, end - begin, [&](VAddr range_begin, VAddr range_end) {
            if (range_begin > known_end) {
                unknown_ranges.emplace_back(known_end, range_begin);
            }
            known_end = range_end;
        });
        if (known_end < end) {
            unknown_ranges.emplace_back(known_end, end);
        }
        for (const auto& [range_begin, range_end] : unknown_ranges) {
            page_manager.UpdatePageWatchers(range_begin, range_end - range_begin, PageOp::Track);
            watched_ranges.Add(range_begin, range_end - range_begin);
        }
    }
    bool is_zero = true;
    for (const auto& [range_begin, range_end] : unknown_ranges) {
        if (!memory->IsSparseMemoryZero(range_begin, range_end - range_begin)) {
            Forget(range_begin, range_end - range_begin);
            is_zero = false;
        }
    }
    return is_zero;
}

void EmptyMemory::Forget(VAddr addr, u64 size) {
    const VAddr begin = Common::AlignDown(addr, BlockSize);
    const VAddr end = Common::AlignUp(addr + size, BlockSize);
    std::scoped_lock lock{mutex};
    if (!watched_ranges.Intersects(begin, end - begin)) {
        return;
    }
    watched_ranges.ForEachInRange(begin, end - begin, [&](VAddr range_begin, VAddr range_end) {
        page_manager.UpdatePageWatchers(range_begin, range_end - range_begin, PageOp::Untrack);
    });
    watched_ranges.Subtract(begin, end - begin);
}

} // namespace VideoCore
