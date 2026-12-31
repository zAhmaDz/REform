// SPDX-FileCopyrightText: Copyright 2026 Deformers PC port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <numeric>
#include <span>
#include <vector>
#include <fmt/format.h>
#include <nlohmann/json.hpp>

#include "common/assert.h"
#include "common/logging/log.h"
#include "common/path_util.h"
#include "core/emulator_settings.h"
#include "core/kernel/kernel.h"
#include "core/libraries/host_call.h"
#include "core/user_settings.h"
#include "deformers/game_code.h"
#include "deformers/port_settings.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

namespace Deformers {

namespace {

PortSettings Load(bool allow_upscaler = true) {
    PortSettings s{};
    const auto path = Common::FS::GetUserPath(Common::FS::PathType::UserDir) / "deformers.json";
    std::ifstream file{path};
    if (!file) {
        return s;
    }
    const auto json = nlohmann::json::parse(file, nullptr, false, true);
    if (!json.is_object()) {
        LOG_ERROR(Config, "deformers.json is damaged, using the default settings");
        return s;
    }
    const auto read = [&json]<typename T>(const char* name, T& value) {
        const auto it = json.find(name);
        if (it == json.end()) {
            return;
        }
        if constexpr (std::is_same_v<T, std::string>) {
            if (it->is_string()) {
                value = it->template get<std::string>();
            }
        } else if constexpr (std::is_same_v<T, bool>) {
            if (it->is_boolean()) {
                value = it->template get<bool>();
            }
        } else if (it->is_number()) {
            value = static_cast<T>(std::max(it->template get<double>(), 0.0));
        }
    };
    read("render_width", s.render_width);
    read("render_height", s.render_height);
    read("fps_limit", s.fps_limit);
    read("dynamic_resolution", s.dynamic_resolution);
    read("window_mode", s.window_mode);
    read("window_width", s.window_width);
    read("window_height", s.window_height);
    read("vsync", s.vsync);
    read("command_thread", s.command_thread);
    read("show_fps", s.show_fps);
    read("volume", s.volume);
    read("player_name", s.player_name);
    read("detailed_log", s.detailed_log);
    read("button_icons", s.button_icons);
    read("keyboard_as_gamepad", s.keyboard_as_gamepad);
    read("frame_log", s.frame_log);
    read("gpu_checkpoints", s.gpu_checkpoints);
    read("test_gamepads", s.test_gamepads);
    read("test_random", s.test_random);
    read("test_mouse", s.test_mouse);
    read("test_frame_generation", s.test_frame_generation);
    read("keyboard_player", s.keyboard_player);
    read("msaa", s.msaa);
    read("temporal_aa", s.temporal_aa);
    read("upscaler", s.upscaler);
    read("unlock_everything", s.unlock_everything);
    read("online_port", s.online_port);
    read("online_host", s.online_host);
    read("show_creator", s.show_creator);
    read("online_upnp", s.online_upnp);
    read("online_players", s.online_players);
    read("online_map", s.online_map);
    s.online_players = std::clamp(s.online_players, 1u, 4u);
    read("online_join", s.online_join);
    read("upscaler_mode", s.upscaler_mode);
    read("frame_generation", s.frame_generation);
    read("shadow_resolution", s.shadow_resolution);
    read("cascade_resolution", s.cascade_resolution);
    read("shadow_distance", s.shadow_distance);
    read("shadow_aa", s.shadow_aa);
    read("shadow_filter", s.shadow_filter);
    read("volumetrics", s.volumetrics);
    read("depth_of_field", s.depth_of_field);
    read("lens_flares", s.lens_flares);
    read("motion_blur", s.motion_blur);
    read("bloom", s.bloom);
    read("ambient_occlusion", s.ambient_occlusion);

    s.render_width = std::clamp(s.render_width, 1280u, 3840u) & ~7u;
    s.render_height = std::clamp(s.render_height, 720u, 2160u) & ~7u;
    s.window_width = std::clamp(s.window_width, 640u, 7680u);
    s.window_height = std::clamp(s.window_height, 360u, 4320u);
    s.volume = std::min(s.volume, 100u);
    if (s.fps_limit != 0) {
        s.fps_limit = std::clamp(s.fps_limit, 30u, 500u);
    }
    // The name service of the console allows 16 characters.
    s.player_name.resize(std::min<size_t>(s.player_name.size(), 16));
    if (s.player_name.empty()) {
        s.player_name = "Player";
    }
    if (!allow_upscaler) {
        s.upscaler = "off";
    }
    if (s.UsesUpscaler()) {
        // It takes the place of the temporal filter and needs an image with one sample.
        s.msaa = false;
        s.temporal_aa = true;
        s.dynamic_resolution = false;
    }
    s.shadow_resolution = std::clamp(s.shadow_resolution, 256u, 1024u) & ~255u;
    s.cascade_resolution = std::clamp(s.cascade_resolution, 256u, 2048u) & ~255u;
    s.shadow_distance = std::min(s.shadow_distance, 1.0f);
    s.shadow_filter = std::min(s.shadow_filter, 1.0f);
    s.shadow_aa = std::min(s.shadow_aa, 2u);
    s.depth_of_field = std::min(s.depth_of_field, 3u);
    return s;
}

// Offsets into the game's executable, version 1.05.
constexpr u32 ResolutionLoad = 0x201393; // copies the output size to a global
constexpr u32 OutputResolution = 0xe4d4a0;
constexpr u32 InitialMsaaLoad = 0x201364; // the screen is created again if it changes
constexpr u32 WindowSizeLoad = 0x203a8c;  // size of the window the game compares with
constexpr u32 InterfaceScale = 0x63c00a;  // the interface only shrinks with the resolution
constexpr u32 InterfaceScaleEnd = 0x63c040;
constexpr u32 DisplayOptionsLoad = 0x486393; // reads the display options of the user profile
constexpr u32 DisplayOptionsEnd = 0x48648f;
constexpr u32 ClearTexture = 0x6ba810; // clears the memory of a new texture with memset
constexpr u32 QualityPresetPro = 0x869e74;
constexpr u32 QualityPresetBase = 0x869ea8;
constexpr u32 RenderPoolSizes = 0x82c660;     // sizes of four pools of render targets
constexpr u32 ScriptRandom = 0x3dc0e5;        // gets a random number for a script
constexpr u32 LastRenderPoolSize = 0x6870a1;  // immediate with the size of the fifth
constexpr u32 StreamingBudgetLoad = 0x35cf06; // subtracts the memory only used on the Pro
constexpr u32 DisplayOptions = 0xe33420;      // min_fps, dynres, dynsim, max_fps
constexpr u32 VsyncOption = 0xe33454;
constexpr u32 QualityOptions = 0xe3345c;
constexpr u32 SceneScale = 0xe14ed0; // of the adaptive resolution, with its limits
constexpr u32 SceneScaleMin = 0xe14f50;
constexpr u32 SceneScaleMax = 0xe14f54;
constexpr u32 StoreSceneScaleMin = 0x4e35af;
constexpr u32 StoreSceneScale = 0x4e364c;
constexpr u32 StoreSceneScaleMax = 0x4e36cc;
constexpr u32 SceneRect = 0x67d9bb; // calculates the part of an image to draw to
constexpr u32 SceneRectEnd = 0x67d9ef;
constexpr u32 SceneRectSize = 0x67d9c2;
constexpr u32 SceneRectSizeEnd = 0x67d9db;
constexpr u32 ShowViewScaleBranch = 0x7c21de;
constexpr u32 TaskWaitAgain = 0x65a764;
constexpr u32 PhysicsMemoryAllocation = 0x205336; // mov esi, size; mov rax, [rdi]; call [rax + 16]
constexpr u32 PhysicsMemorySize = 0x205382;       // mov ecx, size
constexpr u32 BasePhysicsMemoryMiB = 500;
constexpr u32 PhysicsMemoryMiB = 1536;
constexpr u32 TwoPlayerWidth = 0x838c20;  // part of the screen's width, only used for two players
constexpr u32 TwoPlayerOffset = 0x67d8c1; // moves the view of the second player to the right
constexpr u32 SetUpViews = 0x4e33e0;
constexpr std::array<u32, 2> SetUpThreeViews{0x3efce1, 0x49b191}; // calls of it for three players
constexpr u32 ViewSizes = 0xe4d460; // of every view, as a part of the usual size
constexpr u32 ViewRects = 0xe4d420; // position and size on the screen, in the same unit
// Instructions with the largest allowed shadow resolutions, for the base and Pro consoles.
constexpr std::array<u32, 6> MaxShadowLoads{0x2011fa, 0x2011ff, 0x2012aa,
                                            0x2012af, 0x37437d, 0x374382};
constexpr std::array<u32, 6> MaxCascadeLoads{0x201204, 0x20120c, 0x2012b4,
                                             0x201338, 0x374387, 0x37438c};

// Instructions with the size of the memory for rendering, for the Pro and base consoles.
constexpr std::array<u32, 6> GpuMemoryLoads{0x35cb60, 0x35cb65, 0x35cbd0,
                                            0x35cbd5, 0x35d7df, 0x35d7e4};

constexpr u32 MiB = 1024 * 1024;
constexpr u32 BaseGpuMemoryMiB = 638;
// What the game uses on the Pro, which has all quality options enabled at 1920x1080.
constexpr std::array<u32, 5> ProPoolSizesMiB{230, 56, 39, 60, 71};

/// Sizes in MiB of the render target pools, large enough for the chosen settings.
std::array<u32, 5> PoolSizesMiB() {
    const PortSettings& s = Settings();
    const double resolution = s.render_width * double(s.render_height) / (1920.0 * 1080.0);
    const double shadows = std::max(s.shadow_resolution / 768.0, s.cascade_resolution / 1536.0);
    const double shadow_area = shadows * shadows;
    // Measured use of the pools, for the targets that grow with the resolution and the shadow maps.
    // Some pools are used for one after the other. Split screen needs less.
    const std::array<double, 5> used{
        6 + 67 * resolution + 144 * shadow_area,     34 * resolution,
        std::max(25 * resolution, 23 * shadow_area), 42 * resolution,
        std::max(35 * resolution, 37 * shadow_area),
    };
    std::array<u32, 5> sizes{};
    for (size_t i = 0; i < sizes.size(); ++i) {
        sizes[i] = std::max(ProPoolSizesMiB[i], static_cast<u32>(used[i] * 1.1) + 2);
    }
    return sizes;
}

/// Clears the memory of a new texture. The game does this for whole sets of screen sized images in
/// the middle of a match. Telling the renderer once saves an access violation for every page, and
/// Windows has to map each page again on the first access after changing the protection. The other
/// view of the memory is never protected.
void PS4_SYSV_ABI ClearTextureMemory(u8* data, u64 size) {
    Core::Memory::Instance()->ClearMemory(reinterpret_cast<VAddr>(data), size);
}

// The part of the screen images that the game draws the scene to.
float scene_scale = 1.0f;
u64 game_image;

/// Returns the scale for a pass of the game. Its adaptive resolution scales every pass until the
/// interface is drawn, but the upscaler creates the full image before the effects on the camera.
float PS4_SYSV_ABI RenderScale(const u64* frame) {
    constexpr u32 SetRenderTargetsCall = 0x68b4d0;
    constexpr u32 FullScreenPassCall = 0x7e0203;
    constexpr u32 ShowViewCall = 0x7c205b; // puts the finished view on its part of the screen
    constexpr u32 CameraEffects = 0x7d0e90;
    constexpr u32 CameraEffectsEnd = 0x7d7000;
    const auto caller = [&frame] { return static_cast<u32>(frame[1] - game_image); };
    if (caller() == SetRenderTargetsCall) {
        frame = reinterpret_cast<const u64*>(frame[0]);
    }
    if (caller() == FullScreenPassCall) {
        frame = reinterpret_cast<const u64*>(frame[0]);
    }
    const bool is_full =
        caller() == ShowViewCall || (caller() >= CameraEffects && caller() < CameraEffectsEnd);
    return is_full ? 1.0f : scene_scale;
}

class Patcher {
public:
    explicit Patcher(u8* image_) : image{image_} {}

    bool Matches(u32 offset, std::initializer_list<u8> expected) const {
        return std::equal(expected.begin(), expected.end(), image + offset);
    }

    void Write(u32 offset, std::span<const u8> bytes) {
        std::memcpy(image + offset, bytes.data(), bytes.size());
    }

    void Write32(u32 offset, u32 value) {
        std::memcpy(image + offset, &value, sizeof(value));
    }

private:
    u8* image;
};

void Append32(std::vector<u8>& code, u32 value) {
    const auto bytes = std::bit_cast<std::array<u8, 4>>(value);
    code.insert(code.end(), bytes.begin(), bytes.end());
}

/// The operating system only provides the parts of it that the game uses.
void* AllocatePhysicsMemory() {
    constexpr u64 Alignment = 2 * MiB;
#ifdef _WIN32
    void* memory = VirtualAlloc(nullptr, u64{PhysicsMemoryMiB} * MiB + Alignment,
                                MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    void* memory = mmap(nullptr, u64{PhysicsMemoryMiB} * MiB + Alignment, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    memory = memory == MAP_FAILED ? nullptr : memory;
#endif
    const u64 address = reinterpret_cast<u64>(memory);
    return reinterpret_cast<void*>((address + Alignment - 1) & ~(Alignment - 1));
}

} // namespace

float PortSettings::TextureLodBias() const {
    const float scale = UsesUpscaler() ? SceneScale() : 1.0f;
    return scale < 1.0f ? std::log2(scale) - 1.0f : 0.0f;
}

float PortSettings::SceneScale() const {
    if (upscaler_mode == "native") {
        return 1.0f;
    }
    if (upscaler_mode == "balanced") {
        return 0.58f;
    }
    if (upscaler_mode == "performance") {
        return 0.5f;
    }
    return 2.0f / 3.0f;
}

static PortSettings& MutableSettings() {
    static PortSettings settings = Load();
    return settings;
}

const PortSettings& Settings() {
    return MutableSettings();
}

void DisableUpscaler() {
    MutableSettings() = Load(false);
}

void ConfigureRuntime() {
    const PortSettings& s = Settings();
    auto& config = EmulatorSettings;
    config.SetExtraDmemInMBytes(ExtraMemoryMiB());
    // The game's code relies on memory that Windows would overwrite otherwise.
    config.SetRedZonePatchingEnabled(true);

    // The menus expect a network connection. Nothing is sent to other services.
    config.SetConnectedToNetwork(true);
    config.SetShadNetEnabled(false);
    config.SetUPnPEnabled(false);
    config.SetDeviceDiscoveryEnabled(false);
    config.SetDiscordRPCEnabled(false);
    config.SetNotificationPopupDisabled(true);
    config.SetShowSplash(false);

    config.SetFullScreen(s.window_mode != "windowed");
    config.SetFullScreenMode(s.window_mode == "fullscreen" ? "Fullscreen" : "Windowed");
    config.SetWindowWidth(s.window_width);
    config.SetWindowHeight(s.window_height);
    config.SetInternalScreenWidth(s.render_width);
    config.SetInternalScreenHeight(s.render_height);
    config.SetPresentMode(s.vsync ? "Fifo" : "Mailbox");
    // Frames don't wait for the emulated display, see VideoOutDriver::PresentThread.
    config.SetVblankFrequency(240);
    config.SetShowFpsCounter(s.show_fps);
    config.SetVolumeSlider(s.volume);
    config.SetCursorState(HideCursorState::Always); // the menus draw their own

    // Keeps compiled shaders, which avoids hitches the next time.
    config.SetPipelineCacheEnabled(true);
    config.SetDumpShaders(false);
    config.SetLogFilter(s.detailed_log ? "" : "*:Error");
    config.SetLogSync(s.detailed_log);
    UserSettings.GetUserManager().RenameUser(1000, s.player_name);
    for (s32 i = 1; i < 4; ++i) {
        UserSettings.GetUserManager().RenameUser(1000 + i, fmt::format("Player {}", i + 1));
    }
}

u32 ExtraMemoryMiB() {
    constexpr u32 BasePoolsMiB = 300;
    const auto pools = PoolSizesMiB();
    const u32 total = std::accumulate(pools.begin(), pools.end(), 0u);
    // The screen buffers are outside of the pools and grow as well.
    const u32 screens = 4 * Settings().render_width * Settings().render_height / (256 * 1024);
    // The game loses its way in memory for rendering of more than 2 GiB.
    constexpr u32 Limit = 2048 - BaseGpuMemoryMiB - 2;
    return std::min((total - BasePoolsMiB + screens + 1) & ~1u, Limit);
}

static u8* views_image;

/// The view of the third player is as wide as those of the others and in the middle, with black
/// areas next to it. This makes it as wide as the screen.
static void PS4_SYSV_ABI OnSetUpThreeViews(void* settings, void* defaults, u64 num_views,
                                           s32 is_replay) {
    reinterpret_cast<void PS4_SYSV_ABI (*)(void*, void*, u64, s32)>(views_image + SetUpViews)(
        settings, defaults, num_views, is_replay);
    constexpr std::array<float, 2> Size{2.0f, 1.0f};
    constexpr std::array<float, 4> Rect{-0.5f, 0.0f, 2.0f, 1.0f};
    std::memcpy(views_image + ViewSizes + 2 * sizeof(Size), Size.data(), sizeof(Size));
    std::memcpy(views_image + ViewRects + 2 * sizeof(Rect), Rect.data(), sizeof(Rect));
}

void ApplyToGame(u8* image, u64 image_size) {
    Patcher patch{image};
    if (image_size < VsyncOption || !patch.Matches(InterfaceScale, {0x74, 0x34, 0xc5, 0xf2}) ||
        !patch.Matches(ResolutionLoad, {0xc4, 0xc1, 0x78, 0x10}) ||
        !patch.Matches(InitialMsaaLoad, {0x41, 0x8b, 0x84, 0x24}) ||
        !patch.Matches(WindowSizeLoad, {0x41, 0x8b, 0x84, 0x24}) ||
        !patch.Matches(ClearTexture, {0x48, 0x8b, 0xbd}) ||
        !patch.Matches(DisplayOptionsLoad, {0x48, 0x8d, 0x35})) {
        LOG_ERROR(Loader, "This is not version 1.05 of the game, port settings are not applied");
        return;
    }
    const PortSettings& s = Settings();

    // movabs rax, {width, height}; mov [rip + disp], rax; nop
    std::vector<u8> code{0x48, 0xb8};
    Append32(code, s.render_width);
    Append32(code, s.render_height);
    code.insert(code.end(), {0x48, 0x89, 0x05});
    Append32(code, OutputResolution - (ResolutionLoad + 17));
    code.push_back(0x90);
    patch.Write(ResolutionLoad, code);

    std::vector<u8> msaa{0xb8}; // mov eax, msaa; nop
    Append32(msaa, s.msaa);
    msaa.resize(8, 0x90);
    patch.Write(InitialMsaaLoad, msaa);

    // mov eax, width; nop; mov ecx, height; nop
    std::vector<u8> window{0xb8};
    Append32(window, s.render_width);
    window.insert(window.end(), {0x90, 0x90, 0x90, 0xb9});
    Append32(window, s.render_height);
    window.insert(window.end(), {0x90, 0x90, 0x90});
    patch.Write(WindowSizeLoad, window);

    // The interface is made for 1920x1080. Let it grow to keep its size on the screen.
    // mov r8d, scale; vmovd xmm0, r8d; jmp InterfaceScaleEnd
    std::vector<u8> interface{0x41, 0xb8};
    Append32(interface,
             std::bit_cast<u32>(std::min(s.render_width / 1920.0f, s.render_height / 1080.0f)));
    interface.insert(interface.end(), {0xc4, 0xc1, 0x79, 0x6e, 0xc0, 0xeb});
    interface.push_back(static_cast<u8>(InterfaceScaleEnd - InterfaceScale - 13));
    patch.Write(InterfaceScale, interface);

    const std::array<u32, 13> quality{
        s.msaa,
        s.temporal_aa,
        s.shadow_resolution,
        s.cascade_resolution,
        std::bit_cast<u32>(s.shadow_distance),
        s.shadow_aa,
        std::bit_cast<u32>(s.shadow_filter),
        s.volumetrics,
        s.depth_of_field,
        s.lens_flares,
        s.motion_blur,
        s.bloom,
        s.ambient_occlusion,
    };
    const std::span quality_bytes{reinterpret_cast<const u8*>(quality.data()), sizeof(quality)};
    patch.Write(QualityPresetPro, quality_bytes);
    patch.Write(QualityPresetBase, quality_bytes);

    // Replace reading the options of the user profile by storing ours.
    code.clear();
    const auto store = [&](u32 address, u32 value) {
        const u32 next = DisplayOptionsLoad + static_cast<u32>(code.size()) + 10;
        code.insert(code.end(), {0xc7, 0x05}); // mov dword ptr [rip + disp], imm
        Append32(code, address - next);
        Append32(code, value);
    };
    store(DisplayOptions + 0x0, s.dynamic_resolution ? 60 : 0);
    store(DisplayOptions + 0x4, s.dynamic_resolution || s.UsesUpscaler());
    store(DisplayOptions + 0x8, 0);
    store(DisplayOptions + 0xc, 0);
    store(VsyncOption, 0);
    for (u32 i = 0; i < quality.size(); ++i) {
        store(QualityOptions + i * sizeof(u32), quality[i]);
    }
    // Jump over the rest, which has room for the addresses of our functions.
    constexpr u32 DisplayOptionsSize = DisplayOptionsEnd - DisplayOptionsLoad;
    constexpr u32 FunctionSlot = (DisplayOptionsEnd - 8) & ~7u;
    ASSERT(DisplayOptionsLoad + code.size() + 5 <= FunctionSlot - 8);
    code.push_back(0xe9);
    Append32(code, DisplayOptionsSize - static_cast<u32>(code.size()) - 4);
    code.resize(DisplayOptionsSize, 0x90);
    const u64 function = HleFunctionAddress<&ClearTextureMemory>();
    std::memcpy(code.data() + (FunctionSlot - DisplayOptionsLoad), &function, sizeof(function));
    patch.Write(DisplayOptionsLoad, code);

    // The data is in rdi already. mov rsi, r14; call [rip + disp]; nop
    std::vector<u8> clear{0x4c, 0x89, 0xf6, 0xff, 0x15};
    Append32(clear, FunctionSlot - (ClearTexture + 7 + 9));
    clear.push_back(0x90);
    patch.Write(ClearTexture + 7, clear);

    for (const u32 offset : MaxShadowLoads) {
        patch.Write32(offset + 1, s.shadow_resolution);
    }
    for (const u32 offset : MaxCascadeLoads) {
        patch.Write32(offset + 1, s.cascade_resolution);
    }

    const auto pools = PoolSizesMiB();
    for (u32 i = 0; i < 4; ++i) {
        patch.Write32(RenderPoolSizes + i * sizeof(u64), pools[i] * MiB);
    }
    patch.Write32(LastRenderPoolSize, pools[4] * MiB);
    for (const u32 offset : GpuMemoryLoads) {
        patch.Write32(offset + 1, (BaseGpuMemoryMiB + ExtraMemoryMiB()) * MiB);
    }
    u32 budget_outside = ExtraMemoryMiB();
    // Who hosts a match has two worlds, the one of the server and the one of the players. With an
    // arena of the map creator in both, the memory for the physics was full. It can't grow where it
    // is, because the game can't manage more than 4 GiB there, so it gets a place of its own.
    ASSERT(patch.Matches(PhysicsMemoryAllocation, {0xbe, 0x00, 0x00, 0x40, 0x1f}) &&
           patch.Matches(PhysicsMemorySize, {0xb9, 0x00, 0x00, 0x40, 0x1f}));
    if (void* memory = AllocatePhysicsMemory()) {
        // movabs rax, memory; nop
        std::vector<u8> allocation{0x48, 0xb8};
        const auto address = std::bit_cast<std::array<u8, 8>>(memory);
        allocation.insert(allocation.end(), address.begin(), address.end());
        allocation.push_back(0x90);
        patch.Write(PhysicsMemoryAllocation, allocation);
        patch.Write32(PhysicsMemorySize + 1, PhysicsMemoryMiB * MiB);
        // What it had is not for streaming either.
        budget_outside += BasePhysicsMemoryMiB;
    }
    // Keep the extra memory out of the budget for streaming: mov rax, -extra; nop the cmovne
    patch.Write32(StreamingBudgetLoad + 3, 0u - budget_outside * MiB);
    constexpr std::array<u8, 4> nops{0x90, 0x90, 0x90, 0x90};
    patch.Write(StreamingBudgetLoad + 0x22, nops);

    if (s.test_random >= 0.0f) {
        ASSERT(patch.Matches(ScriptRandom, {0x23, 0x8c, 0x83})); // and ecx, [rbx + rax * 4 + 0x9c0]
        // mov ecx, value; nop
        std::vector<u8> value{0xb9};
        Append32(value, static_cast<u32>(std::min(s.test_random, 0.999f) * 0x800000));
        value.resize(7, 0x90);
        patch.Write(ScriptRandom, value);
    }

    // The recorder of the instant replays reads from the model of everything that is attached to a
    // player, but some accessories have none.
    constexpr u32 ReplaySize = 0x367305;
    constexpr u32 ReplayRecord = 0x4dc85d;
    if (patch.Matches(ReplaySize, {0x48, 0x8b, 0x80, 0xa8}) &&
        patch.Matches(ReplayRecord, {0x48, 0x8b, 0x81, 0xa8})) {
        patch.Write(ReplaySize, std::array<u8, 29>{
                                    0x48, 0x8b, 0x80, 0xa8, 0,    0, 0,    // mov rax, [rax + 0xa8]
                                    0x6a, 0x40, 0x5f,                      // mov rdi, 0x40
                                    0x48, 0x85, 0xc0,                      // test rax, rax
                                    0x74, 0x0e,                            // je end
                                    0x48, 0x83, 0xb8, 0x28, 0x0c, 0, 0, 0, // cmp [rax + 0xc28], 0
                                    0x74, 0x04,                            // je end
                                    0x83, 0xc7, 0x20,                      // add edi, 0x20
                                    0x90});
        patch.Write(ReplayRecord, std::array<u8, 25>{
                                      0x48, 0x8b, 0x81, 0xa8, 0,    0, 0, // mov rax, [rcx + 0xa8]
                                      0x48, 0x85, 0xc0,                   // test rax, rax
                                      0x74, 0x59,                         // je end
                                      0x48, 0x83, 0xb8, 0x28, 0x0c, 0, 0, 0, // cmp [rax + 0xc28], 0
                                      0x0f, 0x95, 0xc0,                      // setne al
                                      0xeb, 0x4c});                          // jmp end
    }

    // The threads that run the game's tasks wait up to 16 ms for a flag that says that there is a
    // new task. A thread that starts to wait clears the flag, also when another one has set it a
    // moment before. Then nobody runs the task until the next one comes, and while the game starts
    // there may be no next one. Look for tasks after every wait instead of when the flag is set.
    if (patch.Matches(TaskWaitAgain, {0x74, 0xea, 0xe9})) {        // je TaskWait; jmp
        patch.Write(TaskWaitAgain, std::array<u8, 2>{0x66, 0x90}); // nop
    }

    // Two players get 5/8 of the width each, with black areas next to them. Use all of it.
    if (patch.Matches(TwoPlayerWidth, {0x00, 0x00, 0x20, 0x3f}) &&  // 0.625
        patch.Matches(TwoPlayerOffset, {0x8d, 0x04, 0x40, 0x89})) { // lea eax, [rax + rax * 2]
        patch.Write32(TwoPlayerWidth, std::bit_cast<u32>(1.0f));
        patch.Write(TwoPlayerOffset, std::array<u8, 3>{0x31, 0xc0, 0x90}); // xor eax, eax; nop
    }

    views_image = image;
    for (u32 i = 0; i < SetUpThreeViews.size(); ++i) {
        const u32 call = SetUpThreeViews[i];
        u32 distance;
        std::memcpy(&distance, image + call + 1, sizeof(distance));
        ASSERT(image[call] == 0xe8 && call + 5 + distance == SetUpViews);
        ReplaceByCall(image, call, 5, 11 + i, reinterpret_cast<void*>(&OnSetUpThreeViews));
    }

    if (s.unlock_everything) {
        // Searches for an item in the list of the ones that the player has. Jump to the code for
        // the items that are found.
        struct Search {
            u32 offset;
            u8 distance;
        };
        for (const auto [offset, distance] :
             {Search{0x3dd940, 0x22}, Search{0x3ddaa0, 0x21}, Search{0x4a68e0, 0x25}}) {
            ASSERT(patch.Matches(offset, {0x48, 0x39, 0xda})); // cmp rdx, rbx
            patch.Write(offset, std::array<u8, 2>{0xeb, distance});
        }
    }

    if (s.UsesUpscaler()) {
        scene_scale = s.SceneScale();
        game_image = reinterpret_cast<u64>(image);
        for (const u32 offset : {SceneScaleMin, SceneScaleMax, SceneScale}) {
            patch.Write32(offset, std::bit_cast<u32>(scene_scale));
        }
        constexpr u32 ScaleSlot = FunctionSlot - 8;
        const u64 scale_function = HleFunctionAddress<&RenderScale>();
        std::memcpy(image + ScaleSlot, &scale_function, sizeof(scale_function));
        // Keep the instructions that load the size, then get the scale from our function.
        // push rax; push rcx; mov rdi, rbp; call [rip + disp]; pop rcx; pop rax
        std::vector<u8> rect(image + SceneRectSize, image + SceneRectSizeEnd);
        rect.insert(rect.end(), {0x50, 0x51, 0x48, 0x89, 0xef, 0xff, 0x15});
        Append32(rect, ScaleSlot - (SceneRect + static_cast<u32>(rect.size()) + 4));
        rect.insert(rect.end(), {0x59, 0x58});
        ASSERT(rect.size() <= SceneRectEnd - SceneRect);
        rect.resize(SceneRectEnd - SceneRect, 0x90);
        patch.Write(SceneRect, rect);
        // Replays and split screen load other limits. Nop the instructions that store them.
        for (const u32 store : {StoreSceneScaleMin, StoreSceneScale, StoreSceneScaleMax}) {
            ASSERT(patch.Matches(store, {0xc5, 0xfa, 0x11}));
            constexpr std::array<u8, 8> no_store{0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
            patch.Write(store, no_store);
        }
        // The function that shows a view has another copy of the calculation. Nop the branch that
        // loads the scale instead of 1.
        ASSERT(patch.Matches(ShowViewScaleBranch, {0x75, 0x06}));
        constexpr std::array<u8, 2> no_branch{0x90, 0x90};
        patch.Write(ShowViewScaleBranch, no_branch);
    }

    LOG_INFO(Loader, "Port settings applied: {}x{}, fps limit {}", s.render_width, s.render_height,
             s.fps_limit);
}

} // namespace Deformers
