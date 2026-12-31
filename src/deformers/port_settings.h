// SPDX-FileCopyrightText: Copyright 2026 Deformers PC port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>
#include "common/types.h"

namespace Deformers {

/// Options of the PC port, written by the launcher to user/deformers.json.
struct PortSettings {
    // Rendering resolution of the game, independent of the window size.
    u32 render_width = 1920;
    u32 render_height = 1080;
    // Highest frame rate. 0 means unlimited.
    u32 fps_limit = 0;
    // Lets the game lower its resolution when it cannot reach 60 fps, as on the console.
    bool dynamic_resolution = false;
    // "borderless", "fullscreen" or "windowed"
    std::string window_mode = "borderless";
    u32 window_width = 1600;
    u32 window_height = 900;
    bool vsync = false;
    bool show_fps = false;
    u32 volume = 100;
    std::string player_name = "Player";
    // Writes a detailed log file, for troubleshooting.
    bool detailed_log = false;
    // Button icons while a gamepad is used: xbox, playstation or auto (by the type of gamepad).
    std::string button_icons = "xbox";
    // Keeps the first player for the keyboard, gamepads belong to the other players.
    bool keyboard_player = false;
    // Plays a gamepad with the keyboard instead of using the keyboard controls of the game.
    bool keyboard_as_gamepad = false;
    // Writes the time of each frame to a file, to measure performance.
    bool frame_log = false;
    // Notes every step on the GPU, to find the one that lost the device.
    bool gpu_checkpoints = false;
    // Record Vulkan commands on another processor core.
    bool command_thread = true;
    // Instead of the random numbers of scripts if not negative, to always play on the same map.
    float test_random = -1.0f;
    // Number of gamepads to simulate, to test split screen.
    u32 test_gamepads = 0;
    // Screenshots consist of two frames and the generated one between them.
    bool test_frame_generation = false;
    // F8 to F11 move the mouse right, left, up and down, to test the camera.
    bool test_mouse = false;

    /// Tells in the menu how to open the map creator.
    bool show_creator = true;

    bool msaa = true;
    bool temporal_aa = true;
    // Draws the scene smaller and lets the graphics card create the full image: off, dlss or fsr.
    std::string upscaler = "off";
    // native, quality, balanced or performance
    std::string upscaler_mode = "quality";
    // Shows another picture between two of the game: off or fsr. Needs an upscaler.
    std::string frame_generation = "off";
    u32 shadow_resolution = 768;
    u32 cascade_resolution = 1536;
    float shadow_distance = 0.75f;
    u32 shadow_aa = 2;
    float shadow_filter = 1.0f;
    bool volumetrics = true;
    u32 depth_of_field = 3;
    bool lens_flares = true;
    bool motion_blur = true;
    bool bloom = true;
    bool ambient_occlusion = true;

    /// Makes every form, hat, face, emote and tag available without the shop.
    bool unlock_everything = true;

    /// UDP port for online matches.
    u32 online_port = 47017;
    /// Lets other copies join the local matches of this one.
    bool online_host = false;
    /// Asks the router to let friends from the internet through to the lobby.
    bool online_upnp = false;
    /// Players of this copy to wait for in the menu, before opening or entering a lobby.
    u32 online_players = 1;
    std::string online_map; ///< A map of the player to host, or empty for the usual lobby.
    /// Address of the host to play with, like 192.168.1.2:47017.
    std::string online_join;

    bool UsesUpscaler() const {
        return upscaler == "dlss" || upscaler == "fsr";
    }
    bool GeneratesFrames() const {
        return UsesUpscaler() && frame_generation == "fsr";
    }
    /// Size of the scene as part of the rendering resolution, for the upscaler.
    float SceneScale() const;

    /// Keeps the textures as detailed as in the full image, as NVIDIA recommends for DLSS.
    float TextureLodBias() const;
};

/// Settings read from disk on first use.
const PortSettings& Settings();

/// Turns the upscaler off if the computer does not support it. Has to happen before the game starts.
void DisableUpscaler();

/// Applies the settings to the runtime. Has to happen before the game is started.
void ConfigureRuntime();

/// Memory in MiB that the game needs on top of the console's for larger render targets.
u32 ExtraMemoryMiB();

/// Applies the settings to the game's executable, before any of its code runs.
void ApplyToGame(u8* image, u64 image_size);

} // namespace Deformers
