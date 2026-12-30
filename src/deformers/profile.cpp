// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>

#include <fmt/format.h>

#include "common/assert.h"
#include "common/logging/log.h"
#include "common/path_util.h"
#include "deformers/game_code.h"
#include "deformers/game_json.h"
#include "deformers/profile.h"

namespace Deformers {

// Addresses in version 1.05 of the game.
constexpr u32 LoadDefaultProfile = 0x492ff9; // call that reads defaultprofile_rw.json
constexpr u32 LoadJsonFile = 0x33b980;
constexpr u32 MarkProfileChanged = 0x3dd553; // or byte [rax + ProfileFlags], 1
constexpr u32 LocalPlayers = 0xe43160;

constexpr u32 ProfileJson = 8;
constexpr u32 ProfileFlags = 0xc4;
constexpr size_t MaxPlayers = 4;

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
    if (!ReadGameJson(game_image, json, std::move(text))) {
        LOG_ERROR(Core, "The saved outfits of player {} can't be read", player + 1);
        return load_defaults();
    }
    return 0;
}

static void PS4_SYSV_ABI OnProfileChanged(u8* player) {
    player[ProfileFlags] |= 1;

    const auto text = WriteGameJson(game_image, player + ProfileJson);
    if (text.empty()) {
        LOG_ERROR(Core, "The outfits of the player can't be saved");
        return;
    }

    // Never leaves a file that is only half written.
    const auto path = ProfilePath(FindPlayer(player));
    auto new_path = path;
    new_path += ".new";
    std::ofstream file{new_path, std::ios::binary};
    file << text;
    file.close();
    std::error_code error;
    if (file) {
        std::filesystem::rename(new_path, path, error);
    }
    if (!file || error) {
        LOG_ERROR(Core, "The outfits of the player can't be written");
    }
}

void ConnectProfile(u8* image) {
    game_image = image;
    constexpr std::array<u8, 7> Mark{0x80, 0x88, 0xc4, 0, 0, 0, 1};
    ASSERT(image[LoadDefaultProfile] == 0xe8 &&
           std::memcmp(image + MarkProfileChanged, Mark.data(), Mark.size()) == 0);
    ReplaceByCall(image, LoadDefaultProfile, 5, 0, reinterpret_cast<void*>(&OnLoadProfile));
    ReplaceByCall(image, MarkProfileChanged, 7, 1, reinterpret_cast<void*>(&OnProfileChanged),
                  true);
}

} // namespace Deformers
