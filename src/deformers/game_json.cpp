// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>

#include "deformers/game_json.h"

namespace Deformers {

// Addresses in version 1.05 of the game.
constexpr u32 ParseJson = 0x33aed0;
constexpr u32 WriteJson = 0x33a560;
constexpr u32 GetThreadValue = 0x7e6e60;
constexpr u32 AllocatorKey = 0xe24b18;

/// Growing text of the game.
struct GameText {
    char* data;
    u64 capacity;
    void** allocator;
    u64 granularity;
    std::array<u64, 2> unknown;
    u64 flags;
};

bool ReadGameJson(u8* image, void* json, std::string text) {
    using Function = s32 PS4_SYSV_ABI(void*, char*, u64, s32);
    return !text.empty() &&
           reinterpret_cast<Function*>(image + ParseJson)(json, text.data(), text.size(), 0) == 0;
}

std::string WriteGameJson(u8* image, void* json) {
    using GetValue = void** PS4_SYSV_ABI(u32);
    using Write = void PS4_SYSV_ABI(void*, GameText*, s32, s32, s32);
    GameText text{
        .data = reinterpret_cast<char*>(~0ull),
        .allocator = reinterpret_cast<GetValue*>(image + GetThreadValue)(
            *reinterpret_cast<u32*>(image + AllocatorKey)),
        .granularity = 0x20,
    };
    reinterpret_cast<Write*>(image + WriteJson)(json, &text, 1, 1, 0);
    if (text.capacity == 0 || !text.data) {
        return {};
    }
    std::string result = text.data;
    if ((text.flags & 3) != 0) {
        auto* functions = static_cast<void**>(*text.allocator);
        reinterpret_cast<void PS4_SYSV_ABI (*)(void*, void*)>(functions[0x38 / 8])(text.allocator,
                                                                                   text.data);
    }
    return result;
}

} // namespace Deformers
