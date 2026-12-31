// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <chrono>
#include <cstring>
#include <fstream>
#include <random>
#include <span>
#include <string>
#include <vector>

#include <fmt/chrono.h>
#include <fmt/format.h>

#include "common/assert.h"
#include "common/path_util.h"
#include "core/libraries/net/net_upnp.h"
#include "core/net/guest_net.h"
#include "deformers/creator.h"
#include "deformers/game_code.h"
#include "deformers/game_input.h"
#include "deformers/game_json.h"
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
constexpr u32 WatchIdlePlayer = 0x43eed0; // throws out who does nothing for a minute
constexpr u32 HostGame = 0xe33410;
constexpr u32 EnterLobby = 0x48f8a0;
constexpr u32 SendJoinRequest = 0x61f3e0;
constexpr u32 OpenLobby = 0x490f30;
constexpr u32 SetJsonNumber = 0x339db0;
constexpr u32 SymbolTable = 0xe142d0;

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
constexpr u32 NumLocalPlayers = 0xe43180;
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

enum class Connection : s32 { Connecting, Connected, Entered, Match, Refused = 10 };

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

/// A host in the same home answers at the second address, which has the same port.
struct Host {
    Address address;
    u32 home_ip = 0;
};

/// Reads "address:port" and "address:port/address in the home of the host".
static Host ParseHost(const std::string& text) {
    Host host{.address = ParseAddress(text)};
    const auto home = text.find('/');
    host.home_ip = home == text.npos ? 0 : ParseAddress(text.substr(home + 1) + ":1").ip;
    if (host.home_ip == 0) {
        host.home_ip = host.address.ip;
    }
    return host;
}

static void Enter(void* client, const Host& host) {
    void* lobby = Client::Lobby(client);
    At<s32>(lobby, 0x118) = 0; // not a local match, that would only let players of this copy in
    At<s32>(lobby, 0x140) = 0; // not the host
    Client::Flags(client) &= ~Client::LocalMatch;

    static constexpr std::array<u64, 4> NoGroup{};
    const u64 lobby_id = 1;
    GameFunction<void PS4_SYSV_ABI(void*, const u32*, const u32*, const u16*, u64, const void*,
                                   const void*, const void*)>(EnterLobby)(
        client, &host.home_ip, &host.address.ip, &host.address.port, lobby_id, NoGroup.data(),
        nullptr, nullptr);
}

/// Number that the game uses in place of a (lower case) name.
static u64 Symbol(std::string_view name) {
    const auto* table = &At<u64>(game_image, SymbolTable);
    u64 symbol = ~0ull;
    for (const char c : name) {
        symbol = symbol << 8 ^ static_cast<u64>(c) ^ table[symbol >> 56];
    }
    return symbol;
}

bool OpenMatch(u8* image, void* client, const std::string& options, u64 platform, u64 gametype) {
    game_image = image;
    void* settings = static_cast<u8*>(client) + 0x618;
    if (!ReadGameJson(image, settings, options)) {
        Note("The settings of the match can't be read");
        return false;
    }
    // Numbers this large would be rounded in the text.
    auto* set_number =
        GameFunction<void PS4_SYSV_ABI(void*, const char*, u64)>(SetJsonNumber);
    set_number(settings, "gametype", gametype);
    if (platform != 0) {
        set_number(settings, "platform", platform);
    }
    GameFunction<void PS4_SYSV_ABI(void*, u32)>(OpenLobby)(client, 1);
    return true;
}

/// Does what choosing "Local play" in the menu does.
static void OpenOwnLobby(void* client) {
    static constexpr auto Match = R"({
        "ownername": "", "script": "", "findplatform": -1, "platform": -1, "findgametype": -1,
        "no_lobby": false, "no_secondary": false, "no_chooser": false, "no_rounds": false,
        "no_tribs": false, "no_powers": false, "servers": { "region": "" },
        "options": { "disasters": true, "closedlobby": true },
        "develop": { "dmode": false, "cloud": false }
    })";
    OpenMatch(game_image, client, Match, 0, Symbol("deathmatch"));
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

static std::atomic<s32> lobby_socket{-1};

void SetOnlineSocket(s32 socket) {
    lobby_socket = socket;
    if (Settings().online_host && Settings().online_upnp) {
        auto& router = Libraries::Net::UPnPClient::Instance();
        router.Start();
        router.MapPortAsync(static_cast<u16>(Settings().online_port));
        std::at_quick_exit([] {
            Libraries::Net::UPnPClient::Instance().UnmapPort(
                static_cast<u16>(Settings().online_port));
        });
    }
}

static std::atomic<bool> has_opened{};

bool IsOnline() {
    return Settings().online_port != 0 &&
           (Settings().online_host || !Settings().online_join.empty());
}

static void SendTo(const Address& address, std::span<const u8> data) {
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = address.port;
    to.sin_addr.s_addr = address.ip;
    Core::Net::SocketSendTo(lobby_socket, data.data(), data.size(), 0, true,
                            reinterpret_cast<const sockaddr*>(&to), sizeof(to));
}

// Guests ask what the map looks like. Version 1.2 drops both, because their second bit is set and
// the question is short.
constexpr std::array<u8, 8> MapQuestion{'R', 'E', 'F', 'M', 1, 0, 0, 0};
constexpr std::array<u8, 8> MapAnswer{'R', 'E', 'F', 'N', 1, 0, 0, 0};

/// Whether a packet is about the map, which is then dealt with.
static bool TakeMapPacket(std::span<const u8> data, const void* from) {
    if (data.size() < MapQuestion.size() || from == nullptr) {
        return false;
    }
    Address address;
    std::memcpy(&address.port, static_cast<const u8*>(from) + 2, sizeof(address.port));
    std::memcpy(&address.ip, static_cast<const u8*>(from) + 4, sizeof(address.ip));
    const auto kind = data.first(MapQuestion.size());
    if (std::ranges::equal(kind, MapQuestion) && data.size() == kind.size()) {
        // Not more answers than the friends in a full lobby need, whoever asks.
        static double second = 0.0;
        static u32 answers = 0;
        if (Seconds() - second > 1.0) {
            second = Seconds();
            answers = 0;
        }
        if (Settings().online_host && has_opened && ++answers <= 24) {
            std::vector<u8> answer(MapAnswer.begin(), MapAnswer.end());
            const auto map = PackSharedMap();
            answer.insert(answer.end(), map.begin(), map.end());
            SendTo(address, answer);
        }
        return true;
    }
    if (std::ranges::equal(kind, MapAnswer)) {
        const Host host = ParseHost(Settings().online_join);
        if (!Settings().online_host && address.port == host.address.port &&
            (address.ip == host.address.ip || address.ip == host.home_ip)) {
            UnpackSharedMap(data.subspan(kind.size()));
        }
        return true;
    }
    return false;
}

static void AskForMap(const Host& host) {
    static double next = 0.0;
    if (Seconds() < next || lobby_socket < 0) {
        return;
    }
    next = Seconds() + 1.0;
    SendTo(host.address, MapQuestion);
    if (host.home_ip != host.address.ip) {
        SendTo({host.home_ip, host.address.port}, MapQuestion);
    }
}

bool IsStrayPacket(s32 socket, const void* data, s64 size, const void* address) {
    if (socket != lobby_socket) {
        return false;
    }
    if (TakeMapPacket({static_cast<const u8*>(data), static_cast<size_t>(size)}, address)) {
        return true;
    }
    // Friends who knock while the host still is in the menu would be let into nothing, and lose
    // that connection when the lobby opens.
    if (Settings().online_host && !has_opened) {
        return true;
    }
    if (size < 8) {
        return true;
    }
    u32 header;
    std::memcpy(&header, data, sizeof(header));
    constexpr u32 Batched = 2; // these have a longer header
    return (header & Batched) != 0 && size < 12;
}

/// Most routers only let packets in from addresses that something has been sent to. The launcher
/// writes down the addresses of friends that want to join.
static void GreetGuests() {
    static double next = 0.0;
    if (Seconds() < next || lobby_socket < 0) {
        return;
    }
    next = Seconds() + 1.0;
    std::ifstream file{Common::FS::GetUserPath(Common::FS::PathType::UserDir) / "guests.txt"};
    std::string line;
    for (size_t i = 0; i < 16 && std::getline(file, line); ++i) {
        const auto address = ParseAddress(line);
        if (address.port == 0) {
            continue;
        }
        constexpr std::array<u8, 1> Nothing{};
        SendTo(address, Nothing);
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
    UpdateCreatorClient(client);
    if (Settings().online_port == 0) {
        GameFunction<void PS4_SYSV_ABI(void*)>(UpdateClient)(client);
        return;
    }
    static s32 last_state = -1;
    static s32 last_connection = -1;
    static bool has_asked = false;
    static bool has_entered = false;
    static bool has_tried = false;
    static double state_time = 0.0;
    static double connection_time = 0.0;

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
    // Straight to the friends, the title screen only is in the way.
    const bool is_online = Settings().online_host || !Settings().online_join.empty();
    PressStart(is_online && last_state == 0 && std::fmod(Seconds(), 1.0) < 0.2);
    void* view = Client::LobbyView(client);
    const s32 connection = view ? At<s32>(view, 0x20) : -1;
    if (connection != last_connection) {
        last_connection = connection;
        connection_time = Seconds();
        Note("Connection {}", connection);
    }
    // Others on the same sofa can only join in the menu, so it waits for them.
    if (At<u64>(game_image, NumLocalPlayers) < Settings().online_players) {
        state_time = Seconds();
    }
    has_entered |= connection == static_cast<s32>(Connection::Entered) ||
                   connection == static_cast<s32>(Connection::Match);

    static const Host host = ParseHost(Settings().online_join);
    if (host.address.port != 0) {
        AskForMap(host);
        // The host may be in a match, or just had no place. Leave the message and try again.
        const bool is_refused = connection == static_cast<s32>(Connection::Refused);
        const double waited = Seconds() - (is_refused ? connection_time : state_time);
        PressBack(!has_entered && has_tried && (is_refused || state == ClientState::FindLobby) &&
                  waited > 3.0 && std::fmod(waited, 1.0) < 0.2);
        // The host may not be ready yet. Whoever has been there and left wants to stay away.
        if (state == ClientState::Menu && !has_entered && Seconds() - state_time > 3.0) {
            state_time = Seconds();
            has_asked = false;
            has_tried = true;
            Note("Entering {}", Settings().online_join);
            Enter(client, host);
        } else if (!has_asked && connection == static_cast<s32>(Connection::Connected)) {
            has_asked = true;
            AskHost(client);
        }
    } else if (Settings().online_host) {
        if (state == ClientState::Menu && !has_opened && Seconds() - state_time > 2.0) {
            has_opened = true;
            if (Settings().online_map.empty() || !HostMap(Settings().online_map)) {
                OpenOwnLobby(client);
            }
            Note("The lobby is open"); // the launcher looks for this
        }
        GreetGuests();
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
    game_image = image;
    ReplaceByCall(image, UpdateClientCall, 5, 2, reinterpret_cast<void*>(&OnUpdateClient));
    if (Settings().online_port == 0) {
        return;
    }
    Note("Image at {}", fmt::ptr(image));
    ASSERT(image[AskMatchmakerCall] == 0xe8);
    constexpr std::array<u8, 6> IsTrue{0x83, 0xf8, 0x05, 0x0f, 0x94, 0xc1};
    constexpr std::array<u8, 6> Yes{0xb1, 1, 0x90, 0x90, 0x90, 0x90}; // mov cl, 1
    ASSERT(std::memcmp(image + AllowIncomingOption, IsTrue.data(), IsTrue.size()) == 0);
    if (Settings().online_host) {
        std::memcpy(image + AllowIncomingOption, Yes.data(), Yes.size());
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
        // That was for strangers on public servers. Friends may take a break.
        constexpr u8 FirstByte = 0x55, Return = 0xc3; // push rbp, ret
        ASSERT(image[WatchIdlePlayer] == FirstByte);
        image[WatchIdlePlayer] = Return;
    }
    ReplaceByCall(image, AskMatchmakerCall, 5, 3, reinterpret_cast<void*>(&DontAskMatchmaker));
}

} // namespace Deformers
