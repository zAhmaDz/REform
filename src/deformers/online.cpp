// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <vector>

#include <fmt/chrono.h>
#include <fmt/format.h>

#include "common/assert.h"
#include "common/path_util.h"
#include "deformers/game_code.h"
#include "deformers/online.h"
#include "deformers/port_settings.h"

namespace Deformers {

// Addresses in version 1.05 of the game.
constexpr u32 UpdateClientCall = 0x3634da;
constexpr u32 UpdateClient = 0x4a20e0;
constexpr u32 AskMatchmakerCall = 0x620f5c; // for the identities of players that enter a lobby
constexpr u32 AllowIncomingOption = 0x49b9fd; // cmp eax, True; sete cl
constexpr u32 HostSharesWorld = 0x48c44a;  // mov edx, [rsp + 0x20]
constexpr u32 ClientSharesWorld = 0x3efd7a; // and r14b, 8
constexpr u32 HostGame = 0xe33410;
constexpr u32 EnterLobby = 0x48f8a0;
constexpr u32 SendJoinRequest = 0x61f3e0;

using Id = std::array<u8, 16>;

static u8* game_image;

template <typename T>
static T& At(void* object, size_t offset) {
    return *reinterpret_cast<T*>(static_cast<u8*>(object) + offset);
}

template <typename Function>
static Function* GameFunction(u32 offset) {
    return reinterpret_cast<Function*>(game_image + offset);
}

constexpr u32 LocalPlayers = 0xe43160;
constexpr size_t MaxLocalPlayers = 4;

/// State of the game client.
enum class ClientState : s32 {
    Menu = 4,
    FindLobby = 11,
    EnteringLobby = 17,
    InLobby = 18,
};

struct Client {
    static ClientState& State(void* client) {
        return At<ClientState>(client, 0xa0);
    }
    static void* Lobby(void* client) {
        return At<void*>(client, 0x20);
    }
    static void* LobbyView(void* client) {
        return At<void*>(client, 0xa8);
    }
    static constexpr u8 LocalMatch = 8;
    static u8& Flags(void* client) {
        return At<u8>(client, 0x615);
    }
};

enum class Connection : s32 { Connecting, Connected, Entered };

static std::ofstream& Log() {
    static std::ofstream file{Common::FS::GetUserPath(Common::FS::PathType::LogDir) /
                              "online.txt"};
    return file;
}

static double Seconds() {
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::duration<double>{std::chrono::steady_clock::now() - start}.count();
}

template <typename... Args>
static void Note(fmt::format_string<Args...> format, Args&&... args) {
    Log() << fmt::format("{:9.3f} ", Seconds())
          << fmt::format(format, std::forward<Args>(args)...) << std::endl;
}

static Id RandomId() {
    static std::random_device random;
    Id id;
    for (size_t i = 0; i < id.size(); i += sizeof(u32)) {
        const u32 value = random();
        std::memcpy(id.data() + i, &value, sizeof(value));
    }
    return id;
}

struct Address {
    u32 ip = 0;   // network byte order
    u16 port = 0; // network byte order
};

static Address ParseAddress(const std::string& text) {
    std::array<u32, 4> ip{};
    u32 port = 0;
    if (std::sscanf(text.c_str(), "%u.%u.%u.%u:%u", &ip[0], &ip[1], &ip[2], &ip[3], &port) != 5) {
        return {};
    }
    return {ip[0] | ip[1] << 8 | ip[2] << 16 | ip[3] << 24,
            static_cast<u16>(port << 8 | port >> 8)};
}

static void Enter(void* client, const Address& address) {
    void* lobby = Client::Lobby(client);
    At<s32>(lobby, 0x118) = 0; // not a local match, that would only let players of this copy in
    At<s32>(lobby, 0x140) = 0; // not the host
    Client::Flags(client) &= ~Client::LocalMatch;

    static constexpr std::array<u64, 4> NoGroup{};
    const u64 lobby_id = 1;
    GameFunction<void PS4_SYSV_ABI(void*, const u32*, const u32*, const u16*, u64, const void*,
                                   const void*, const void*)>(EnterLobby)(
        client, &address.ip, &address.ip, &address.port, lobby_id, NoGroup.data(), nullptr,
        nullptr);
}

/// The matchmaker would have given every player an identity.
static void AskHost(void* client) {
    void* lobby = Client::Lobby(client);
    const u64 count = At<u64>(lobby, 0x178);
    auto* sessions = At<Id*>(lobby, 0x2f0);
    auto* accounts = At<Id*>(lobby, 0x328);
    auto* players = At<Id*>(lobby, 0x360);
    for (u64 i = 0; i < count; ++i) {
        sessions[i] = RandomId();
        players[i] = RandomId();
    }
    u64 header = 0;
    GameFunction<void PS4_SYSV_ABI(u64*, void*, u64, u64, const Id*, const Id*, const Id*)>(
        SendJoinRequest)(&header, At<void*>(lobby, 0), At<u64>(lobby, 0x128), count, sessions,
                         accounts, players);
    Note("Asked the host to let {} players in", count);
}

/// Players without an account would get random names.
static void NamePlayers() {
    constexpr u32 Name = 0x70;
    constexpr size_t NameSize = 32;

    static std::array<u8*, MaxLocalPlayers> named{};
    auto* const* players = &At<u8*>(game_image, LocalPlayers);
    for (size_t i = 0; i < MaxLocalPlayers; ++i) {
        if (players[i] == named[i]) {
            continue;
        }
        named[i] = players[i];
        if (u8* player = players[i]) {
            auto name = Settings().player_name;
            if (i > 0) {
                name += fmt::format(" {}", i + 1);
            }
            std::memset(player + Name, 0, NameSize);
            std::memcpy(player + Name, name.data(), std::min(name.size(), NameSize - 1));
        }
    }
}

/// The players of this copy look at a world of their own.
static void HideHostWorld() {
    void* game = At<void*>(game_image, HostGame);
    void* world = game ? At<void*>(game, 0x2b0) : nullptr;
    if (world && (At<u32>(world, 0x40) & 1) != 0) {
        using SetVisible = void PS4_SYSV_ABI(void*, s32);
        reinterpret_cast<SetVisible*>(At<void**>(world, 0)[0x60 / 8])(world, 0);
    }
}

static void PS4_SYSV_ABI OnUpdateClient(void* client) {
    static s32 last_state = -1;
    static s32 last_connection = -1;
    static bool has_asked = false;
    static double state_time = 0.0;

    NamePlayers();
    if (Settings().online_host) {
        HideHostWorld();
    }
    const auto state = Client::State(client);
    if (static_cast<s32>(state) != last_state) {
        last_state = static_cast<s32>(state);
        Note("State {}", last_state);
        state_time = Seconds();
    }
    void* view = Client::LobbyView(client);
    const s32 connection = view ? At<s32>(view, 0x20) : -1;
    if (connection != last_connection) {
        last_connection = connection;
        Note("Connection {}", connection);
    }

    static const Address host = ParseAddress(Settings().online_join);
    if (host.port != 0) {
        if (state == ClientState::Menu && Seconds() - state_time > 5.0) {
            state_time = Seconds();
            has_asked = false;
            Note("Entering {}", Settings().online_join);
            Enter(client, host);
        } else if (!has_asked && connection == s32(Connection::Connected)) {
            has_asked = true;
            AskHost(client);
        }
    }
    GameFunction<void PS4_SYSV_ABI(void*)>(UpdateClient)(client);
}

static s32 PS4_SYSV_ABI DontAskMatchmaker() {
    return 0;
}

u16 TakeOnlinePort() {
    static bool is_taken = false;
    if (is_taken || Settings().online_port == 0) {
        return 0;
    }
    is_taken = true;
    const u16 port = static_cast<u16>(Settings().online_port);
    Note("Lobby on port {}", port);
    return static_cast<u16>(port << 8 | port >> 8);
}

void ConnectOnline(u8* image) {
    if (Settings().online_port == 0) {
        return;
    }
    game_image = image;
    ASSERT(image[UpdateClientCall] == 0xe8 && image[AskMatchmakerCall] == 0xe8);
    constexpr std::array<u8, 6> IsTrue{0x83, 0xf8, 0x05, 0x0f, 0x94, 0xc1};
    constexpr std::array<u8, 6> Yes{0xb1, 1, 0x90, 0x90, 0x90, 0x90}; // mov cl, 1
    ASSERT(std::memcmp(image + AllowIncomingOption, IsTrue.data(), IsTrue.size()) == 0);
    std::memcpy(image + AllowIncomingOption, Yes.data(), Yes.size());
    if (Settings().online_host) {
        // In a local match the players' side of the game looks straight into the world of the
        // host's side, which then doesn't tell anybody what happens in it. Host like the servers
        // of the game did instead, to the players of this copy as well.
        constexpr std::array<u8, 4> IsLocal{0x8b, 0x54, 0x24, 0x20};
        constexpr std::array<u8, 4> No{0x31, 0xd2, 0x66, 0x90}; // xor edx, edx
        ASSERT(std::memcmp(image + HostSharesWorld, IsLocal.data(), IsLocal.size()) == 0);
        std::memcpy(image + HostSharesWorld, No.data(), No.size());
        constexpr std::array<u8, 4> LocalMatch{0x41, 0x80, 0xe6, Client::LocalMatch};
        ASSERT(std::memcmp(image + ClientSharesWorld, LocalMatch.data(), LocalMatch.size()) == 0);
        image[ClientSharesWorld + 3] = 0;
    }
    ReplaceByCall(image, UpdateClientCall, 5, 2, reinterpret_cast<void*>(&OnUpdateClient));
    ReplaceByCall(image, AskMatchmakerCall, 5, 3, reinterpret_cast<void*>(&DontAskMatchmaker));
}

} // namespace Deformers
