// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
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
constexpr u32 SetUpPlayer = 0x625360;
constexpr std::array<u32, 2> SetUpPlayerCalls{0x485e6f, 0x48605b};
constexpr u32 MarkProfileChanged = 0x3dd553; // or byte [rax + ProfileFlags], 1
constexpr u32 LocalPlayers = 0xe43160;
constexpr u32 NumLocalPlayers = 0xe43180;

// In split screen the game lets everybody choose from the outfits of the first player.
constexpr u32 MainPlayer = 0xe396e0;
constexpr u32 ChooserOutfits = 0x4f3705;     // cmovne rax, [MainPlayer], for the outfits on show
constexpr u32 ChooserNumOutfits = 0x541631;  // cmovne rdi, [MainPlayer]
constexpr u32 ChosenOutfit = 0x5423ab;       // cmovne rbx, [MainPlayer], for the one to play with
constexpr u32 ChooserNumOutfitsStub = 6;     // these two take two stubs each
constexpr u32 ChosenOutfitStub = 8;

constexpr u32 GameClientState = 0x810;
constexpr u32 Views = 0xd38;
constexpr u32 NumViews = 0xd60;
constexpr u32 ViewPlayer = 8;
constexpr u32 ViewChooser = 0xb0;

constexpr u32 ProfileJson = 8;
constexpr u32 ProfileFlags = 0xc4;
constexpr size_t MaxPlayers = 4;

static u8* game_image;
static std::string defaults_path;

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
    // A player who joins may not be on the list yet.
    u64 num_players;
    std::memcpy(&num_players, game_image + NumLocalPlayers, sizeof(num_players));
    return std::min<u64>(num_players, MaxPlayers - 1);
}

static s32 PS4_SYSV_ABI OnLoadDefaults(void* json, const char* path, s32 flags) {
    defaults_path = path;
    return GameFunction<s32 PS4_SYSV_ABI(void*, const char*, s32)>(LoadJsonFile)(json, path, flags);
}

/// The game copies what every new player starts with from the same defaults. They are replaced by
/// what this player saved before.
static void PS4_SYSV_ABI OnSetUpPlayer(u8* player, void* defaults, void* other_defaults,
                                       const char* name) {
    const size_t index = FindPlayer(player);
    std::ifstream file{ProfilePath(index), std::ios::binary};
    std::string text{std::istreambuf_iterator<char>{file}, {}};
    if (text.empty() || !ReadGameJson(game_image, defaults, std::move(text))) {
        if (file.is_open()) {
            LOG_ERROR(Core, "The saved outfits of player {} can't be read", index + 1);
        }
        OnLoadDefaults(defaults, std::string{defaults_path}.c_str(), 1);
    }
    GameFunction<void PS4_SYSV_ABI(u8*, void*, void*, const char*)>(SetUpPlayer)(
        player, defaults, other_defaults, name);
}

template <typename T>
static T Read(const u8* object, u32 offset) {
    T value;
    std::memcpy(&value, object + offset, sizeof(value));
    return value;
}

/// The player who looks at a form chooser.
static u8* PS4_SYSV_ABI PlayerOfChooser(const u8* chooser) {
    const u8* state = Read<u8*>(Read<u8*>(chooser, 0), GameClientState);
    if (state != nullptr) {
        const auto* const* views = Read<const u8* const*>(state, Views);
        const u64 num_views = Read<u64>(state, NumViews);
        for (u64 i = 0; i < num_views; ++i) {
            const u8* player = views[i] ? Read<u8*>(views[i], ViewPlayer) : nullptr;
            if (player != nullptr && Read<const u8*>(views[i], ViewChooser) == chooser &&
                Read<u8*>(player, 0) != nullptr) {
                return Read<u8*>(player, 0);
            }
        }
    }
    return Read<u8*>(game_image, MainPlayer);
}

/// Replaces an instruction that loads the main player by one that loads the player of a view.
static void UsePlayerOfView(u32 offset, u32 stub_index, std::array<u8, 17> load) {
    const u32 stub = FreeCode + stub_index * StubSize;
    std::memcpy(game_image + stub, load.data(), load.size());
    // Without one, it still is the main player.
    u8* fallback = game_image + stub + load.size();
    const u32 distance = MainPlayer - (stub + static_cast<u32>(load.size()) + 8);
    fallback[0] = 0xc3; // ret
    fallback[1] = 0x48; // mov register, [MainPlayer]
    fallback[2] = 0x8b;
    fallback[3] = game_image[offset + 3];
    std::memcpy(fallback + 4, &distance, sizeof(distance));
    fallback[8] = 0xc3;

    constexpr std::array<u8, 3> Nop{0x0f, 0x1f, 0x00};
    const u32 call = stub - (offset + 5);
    game_image[offset] = 0xe8;
    std::memcpy(game_image + offset + 1, &call, sizeof(call));
    std::memcpy(game_image + offset + 5, Nop.data(), Nop.size());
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
    ReplaceByCall(image, LoadDefaultProfile, 5, 0, reinterpret_cast<void*>(&OnLoadDefaults));
    ReplaceByCall(image, MarkProfileChanged, 7, 1, reinterpret_cast<void*>(&OnProfileChanged),
                  true);
    for (u32 i = 0; i < SetUpPlayerCalls.size(); ++i) {
        ASSERT(image[SetUpPlayerCalls[i]] == 0xe8);
        ReplaceByCall(image, SetUpPlayerCalls[i], 5, 4 + i,
                      reinterpret_cast<void*>(&OnSetUpPlayer));
    }

    for (const u32 offset : {ChooserOutfits, ChooserNumOutfits, ChosenOutfit}) {
        ASSERT(image[offset] == 0x48 && image[offset + 1] == 0x0f && image[offset + 2] == 0x45);
    }
    ReplaceByCall(image, ChooserOutfits + 3, 5, 10, reinterpret_cast<void*>(&PlayerOfChooser));
    constexpr std::array<u8, 3> Chooser{0x4c, 0x89, 0xff}; // mov rdi, r15
    std::memcpy(image + ChooserOutfits, Chooser.data(), Chooser.size());
    UsePlayerOfView(ChooserNumOutfits, ChooserNumOutfitsStub,
                    {0x48, 0x8b, 0x7b, 0x08,   // mov rdi, [rbx + ViewPlayer]
                     0x48, 0x85, 0xff,         // test rdi, rdi
                     0x74, 0x09,               // je fallback
                     0x48, 0x8b, 0x3f,         // mov rdi, [rdi]
                     0x48, 0x85, 0xff,         // test rdi, rdi
                     0x74, 0x01});             // je fallback
    UsePlayerOfView(ChosenOutfit, ChosenOutfitStub,
                    {0x49, 0x8b, 0x5e, 0x08,   // mov rbx, [r14 + ViewPlayer]
                     0x48, 0x85, 0xdb,         // test rbx, rbx
                     0x74, 0x09,               // je fallback
                     0x48, 0x8b, 0x1b,         // mov rbx, [rbx]
                     0x48, 0x85, 0xdb,         // test rbx, rbx
                     0x74, 0x01});             // je fallback
}

} // namespace Deformers
