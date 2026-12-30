// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <mutex>
#include "common/types.h"
#include "video_core/buffer_cache/range_set.h"

namespace VideoCore {

class PageManager;

/// Remembers which parts of the memory hold nothing but zeros. That's the case for the targets that
/// only the GPU draws to, which the game places anew when its views change.
class EmptyMemory {
public:
    explicit EmptyMemory(PageManager& page_manager_) : page_manager{page_manager_} {}

    /// Reads the memory only once, as long as nobody writes to it.
    bool Check(VAddr addr, u64 size);

    /// Calls the function with the address and size of each part, and whether it is known to be
    /// empty. Small empty parts don't count.
    template <typename Func>
    void ForEachPart(VAddr addr, u64 size, Func&& func) {
        constexpr u64 MinSize = 64_KB;
        if (size < MinSize) {
            func(addr, size, false);
            return;
        }
        std::scoped_lock lock{mutex};
        VAddr part = addr;
        watched_ranges.ForEachInRange(addr, size, [&](VAddr begin, VAddr end) {
            if (end - begin < MinSize) {
                return;
            }
            if (begin > part) {
                func(part, begin - part, false);
            }
            func(begin, end - begin, true);
            part = end;
        });
        if (part < addr + size) {
            func(part, addr + size - part, false);
        }
    }

    /// Has to be called before the memory changes.
    void Forget(VAddr addr, u64 size);

private:
    PageManager& page_manager;
    std::mutex mutex;
    RangeSet watched_ranges;
};

} // namespace VideoCore
