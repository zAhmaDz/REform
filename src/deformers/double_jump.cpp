// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>

#include "common/assert.h"
#include "common/path_util.h"
#include "deformers/double_jump.h"
#include "deformers/game_code.h"
#include "deformers/port_settings.h"

namespace Deformers {

// Addresses in version 1.05 of the game.
//
// The host keeps in the record of a player whether they may jump in the air. Touching the ground
// allows it, every jump takes it away. The game tells the players' side, which then shows the jump
// at once. It is also how a player who defeated somebody gets another jump.
constexpr u32 AllowJump = 0x45ecdd; // movabs rax, MayJumpInAir; or [r12 + 0x478], rax
constexpr u32 AllowJumpSize = 18;
constexpr u32 TakeJump = 0x45fc26; // movabs rdx, ~(MayJumpInAir | the number of the last jump)
constexpr u32 TakeJumpSize = 10;

// A function for scripts that none of them uses, and how another one returns a number.
constexpr u32 NextVoiceMode = 0x3dca50;
constexpr u32 VoiceMode = 0x3dc790;
constexpr u32 ReturnNumberCall = 0x3dc824;
constexpr u32 ReturnNumber = 0x107950;
constexpr u32 ScriptContext = 0x109440;
constexpr u32 GetArgument = 0x60d4a0;
constexpr u32 ArgumentName = 0x8575e7;

// Each of the two pieces of code takes three stubs.
constexpr u32 AllowJumpStub = 35;
constexpr u32 TakeJumpStub = 38;
constexpr u32 NextVoiceModeStub = 41;
constexpr u32 ReturnNumberStub = 42;

static u8* game_image;
static bool was_asked; // only on the thread of the scripts

/// Also read and written by the code in the game.
struct Jumps {
    std::array<u8, 8> has_another; ///< For each player: the next jump doesn't count.
    u8 enabled;
};
static Jumps jumps{};
static_assert(offsetof(Jumps, enabled) == 8);

template <typename Function>
static Function* GameFunction(u32 offset) {
    return reinterpret_cast<Function*>(game_image + offset);
}

static std::filesystem::path SettingPath() {
    return Common::FS::GetUserPath(Common::FS::PathType::UserDir) / "double_jump.txt";
}

/// For scripts: with 1 it turns the double jump off, with 2 on. Returns whether it is on.
static s32 PS4_SYSV_ABI OnNextVoiceMode(void* scripts) {
    void* context = GameFunction<void* PS4_SYSV_ABI(void*)>(ScriptContext)(scripts);
    const s32 choice = GameFunction<s32 PS4_SYSV_ABI(void*, const void*, s32, s32)>(GetArgument)(
        context, game_image + ArgumentName, 0, 0);
    if ((choice == 1 || choice == 2) && Settings().online_join.empty()) {
        const u8 enabled = choice == 2;
        if (jumps.enabled != enabled) {
            jumps.enabled = enabled;
            std::ofstream{SettingPath()} << (enabled ? "on" : "off") << std::endl;
        }
    }
    was_asked = true;
    return GameFunction<s32 PS4_SYSV_ABI(void*)>(VoiceMode)(scripts);
}

static void PS4_SYSV_ABI OnReturnNumber(void* machine, s64 number) {
    if (was_asked) {
        was_asked = false;
        // In the lobby of somebody else, the host says whether it is on.
        number = jumps.enabled != 0 && Settings().online_join.empty();
    }
    GameFunction<void PS4_SYSV_ABI(void*, s64)>(ReturnNumber)(machine, number);
}

/// Replaces instructions by a call of a few others.
static void ReplaceByCode(u8* image, u32 offset, u32 size, u32 stub_index,
                          std::initializer_list<u8> code) {
    ASSERT(code.size() <= 3 * StubSize);
    const u32 stub = FreeCode + stub_index * StubSize;
    std::ranges::copy(code, image + stub);
    std::memset(image + offset, 0x90, size);
    image[offset] = 0xe8;
    const u32 distance = stub - (offset + 5);
    std::memcpy(image + offset + 1, &distance, sizeof(distance));
}

void ConnectDoubleJump(u8* image) {
    game_image = image;
    std::ifstream file{SettingPath()};
    std::string setting;
    jumps.enabled = file >> setting && setting == "on";

    std::array<u8, 8> p;
    const Jumps* address = &jumps;
    std::memcpy(p.data(), &address, sizeof(address));

    // r12 is the record of the player and r13 their number. The code after these places doesn't
    // need rax and rcx.
    ASSERT(image[AllowJump] == 0x48 && image[AllowJump + 1] == 0xb8 &&
           image[AllowJump + 10] == 0x49);
    ReplaceByCode(
        image, AllowJump, AllowJumpSize, AllowJumpStub,
        {
            0x48, 0xb8, 0,    0,    0,    0,    0x20, 0,    0,    0,    // movabs rax, MayJumpInAir
            0x49, 0x09, 0x84, 0x24, 0x78, 0x04, 0,    0,                // or [r12 + 0x478], rax
            0x48, 0xb8, p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], // movabs rax, jumps
            0x8a, 0x48, 0x08,                                           // mov cl, [rax + enabled]
            0x42, 0x88, 0x0c, 0x28,                                     // mov [rax + r13], cl
            0xc3,                                                       // ret
        });
    ASSERT(image[TakeJump] == 0x48 && image[TakeJump + 1] == 0xba && image[TakeJump + 6] == 0xdf);
    ReplaceByCode(
        image, TakeJump, TakeJumpSize, TakeJumpStub,
        {
            0x48, 0xba, 0xff, 0xff, 0xff, 0x87, 0xdf, 0xff, 0xff, 0xff, // as before
            0x48, 0xb8, p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], // movabs rax, jumps
            0x42, 0x80, 0x3c, 0x28, 0x00,                               // cmp byte [rax + r13], 0
            0x74, 0x0f,                                                 // je the end
            0x42, 0xc6, 0x04, 0x28, 0x00,                               // mov byte [rax + r13], 0
            0x48, 0xba, 0xff, 0xff, 0xff, 0x87, 0xff, 0xff, 0xff, 0xff, // keeps it
            0xc3,                                                       // ret
        });

    ReplaceByCall(image, NextVoiceMode, 5, NextVoiceModeStub,
                  reinterpret_cast<void*>(&OnNextVoiceMode));
    image[NextVoiceMode] = 0xe9; // takes its place
    Intercept(image, ReturnNumberCall, ReturnNumber, ReturnNumberStub,
              reinterpret_cast<void*>(&OnReturnNumber));
}

} // namespace Deformers
