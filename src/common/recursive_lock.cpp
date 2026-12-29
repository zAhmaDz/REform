// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include "common/assert.h"
#include "common/recursive_lock.h"

namespace Common::Detail {

struct RecursiveLockState {
    void* mutex;
    RecursiveLockType type;
    int count;
};

/// A thread holds only a few of these locks at the same time.
static constexpr size_t MaxHeldLocks = 16;
static thread_local std::array<RecursiveLockState, MaxHeldLocks> held_locks{};
static thread_local size_t num_held_locks{};

bool IncrementRecursiveLock(void* mutex, RecursiveLockType type) {
    for (size_t i = num_held_locks; i-- > 0;) {
        auto& state = held_locks[i];
        if (state.mutex == mutex) {
            ASSERT(state.type == type);
            ++state.count;
            return false;
        }
    }
    ASSERT_MSG(num_held_locks < MaxHeldLocks, "Too many recursive locks");
    held_locks[num_held_locks++] = {mutex, type, 1};
    return true;
}

bool DecrementRecursiveLock(void* mutex, RecursiveLockType type) {
    for (size_t i = num_held_locks; i-- > 0;) {
        auto& state = held_locks[i];
        if (state.mutex != mutex) {
            continue;
        }
        ASSERT(state.type == type && state.count > 0);
        if (--state.count == 0) {
            state = held_locks[--num_held_locks];
            return true;
        }
        return false;
    }
    UNREACHABLE_MSG("Lock is not held");
}

} // namespace Common::Detail
