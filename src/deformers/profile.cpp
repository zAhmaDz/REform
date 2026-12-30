// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include <fmt/format.h>

#include "common/assert.h"
#include "common/logging/log.h"
#include "common/path_util.h"
#include "deformers/profile.h"

namespace Deformers {

// Addresses in version 1.05 of the game.
constexpr u32 LoadDefaultProfile = 0x492ff9; // call that reads defaultprofile_rw.json
constexpr u32 LoadJsonFile = 0x33b980;
constexpr u32 ParseJson = 0x33aed0;
constexpr u32 WriteJson = 0x33a560;
constexpr u32 MarkProfileChanged = 0x3dd553; // or byte [rax + ProfileFlags], 1
constexpr u32 GetThreadValue = 0x7e6e60;
constexpr u32 AllocatorKey = 0xe24b18;
constexpr u32 LocalPlayers = 0xe43160;
constexpr u32 FreeCode = 0xdeb7c0; // after the end of the code, in the same page

constexpr u32 ProfileJson = 8;
constexpr u32 ProfileFlags = 0xc4;
constexpr size_t MaxPlayers = 4;

/// Growing text of the game.
struct GameText {
    char* data;
    u64 capacity;
    void** allocator;
    u64 granularity;
    std::array<u64, 2> unknown;
    u64 flags;
};

static u8* game_image;

template <typename Function>
static Function* GameFunction(u32 offset) {
    return reinterpret_cast<Function*>(game_image + offset);
}

static std::filesystem::path ProfilePath(size_t player) {
    const auto folder = Common::FS::GetUserPath(Common::FS::PathType::UserDir);
    return folder / (player == 0 ? "profile.json" : fmt::format("profile{}.json", player + 1));
}

static size_t FindPlayer(const u8* player) {
    const auto* players = reinterpret_cast<u8* const*>(game_image + LocalPlayers);
    for (size_t i = 0; i < MaxPlayers; ++i) {
        if (players[i] == player) {
            return i;
        }
    }
    return 0;
}

static s32 PS4_SYSV_ABI OnLoadProfile(void* json, const char* path, s32 flags) {
    const auto load_defaults = [&] {
        return GameFunction<s32 PS4_SYSV_ABI(void*, const char*, s32)>(LoadJsonFile)(json, path,
                                                                                     flags);
    };
    const s32 result = load_defaults();
    const size_t player = FindPlayer(static_cast<u8*>(json) - ProfileJson);
    std::ifstream file{ProfilePath(player), std::ios::binary};
    if (!file) {
        return result;
    }
    std::string text{std::istreambuf_iterator<char>{file}, {}};
    if (text.empty() || GameFunction<s32 PS4_SYSV_ABI(void*, char*, u64, s32)>(ParseJson)(
                            json, text.data(), text.size(), 0) != 0) {
        LOG_ERROR(Core, "The saved outfits of player {} can't be read", player + 1);
        return load_defaults();
    }
    return 0;
}

static void PS4_SYSV_ABI OnProfileChanged(u8* player) {
    player[ProfileFlags] |= 1;

    const u32 key = *reinterpret_cast<u32*>(game_image + AllocatorKey);
    GameText text{
        .data = reinterpret_cast<char*>(~0ull),
        .allocator = GameFunction<void** PS4_SYSV_ABI(u32)>(GetThreadValue)(key),
        .granularity = 0x20,
    };
    GameFunction<void PS4_SYSV_ABI(void*, GameText*, s32, s32, s32)>(WriteJson)(
        player + ProfileJson, &text, 1, 1, 0);
    if (text.capacity == 0 || !text.data) {
        LOG_ERROR(Core, "The outfits of the player can't be saved");
        return;
    }

    // Never leaves a file that is only half written.
    const auto path = ProfilePath(FindPlayer(player));
    auto new_path = path;
    new_path += ".new";
    std::ofstream file{new_path, std::ios::binary};
    file << text.data;
    file.close();
    std::error_code error;
    if (file) {
        std::filesystem::rename(new_path, path, error);
    }
    if (!file || error) {
        LOG_ERROR(Core, "The outfits of the player can't be written");
    }

    if ((text.flags & 3) == 0) {
        return;
    }
    auto* functions = static_cast<void**>(*text.allocator);
    reinterpret_cast<void PS4_SYSV_ABI (*)(void*, void*)>(functions[0x38 / 8])(text.allocator,
                                                                               text.data);
}

/// Replaces an instruction by a call, with rax as the argument if it holds one.
static void Call(u32 offset, u32 size, u32 stub, void* target, bool pass_rax) {
    std::array<u8, 15> code{0x48, 0x89, 0xc7};  // mov rdi, rax
    size_t used = pass_rax ? 3 : 0;
    code[used++] = 0x48; // movabs rax, target
    code[used++] = 0xb8;
    std::memcpy(code.data() + used, &target, sizeof(target));
    used += sizeof(target);
    code[used++] = 0xff; // jmp rax
    code[used++] = 0xe0;
    std::memcpy(game_image + stub, code.data(), used);

    std::memset(game_image + offset, 0x90, size);
    game_image[offset] = 0xe8;
    const u32 distance = stub - (offset + 5);
    std::memcpy(game_image + offset + 1, &distance, sizeof(distance));
}

void ConnectProfile(u8* image) {
    game_image = image;
    constexpr std::array<u8, 7> Mark{0x80, 0x88, 0xc4, 0, 0, 0, 1};
    ASSERT(image[LoadDefaultProfile] == 0xe8 &&
           std::memcmp(image + MarkProfileChanged, Mark.data(), Mark.size()) == 0);
    Call(LoadDefaultProfile, 5, FreeCode, reinterpret_cast<void*>(&OnLoadProfile), false);
    Call(MarkProfileChanged, 7, FreeCode + 16, reinterpret_cast<void*>(&OnProfileChanged), true);
}

} // namespace Deformers
