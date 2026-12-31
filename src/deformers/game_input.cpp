// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <utility>
#include <SDL3/SDL.h>
#include <Windows.h>

#include "common/logging/log.h"
#include "deformers/creator.h"
#include "deformers/game_input.h"
#include "deformers/port_settings.h"
#include "deformers/test_gamepads.h"
#include "video_core/renderdoc.h"

namespace Deformers {

// Addresses in version 1.05 of the game.
constexpr u32 ReadKeyboard = 0x24d4f0;
constexpr u32 ReadMouse = 0x24d7d0;
constexpr u32 KeyTable = 0x869970;    // HID usage to key number of the game, u16
constexpr u32 SelectIconStyle = 0x3d439c; // mov esi, 1: always the PlayStation button icons
constexpr u32 FreeCode = ReadMouse + 16;  // rest of a function that is replaced
constexpr u32 PlatformName = 0x85d253; // "ps4", seen by the menu scripts

constexpr u32 GameClient = 0xe333c0;   // pointer to the object with the settings of the game
constexpr u32 ClientConfig = 0x60;    // offset of client_config.json in it
constexpr u32 CursorEnabled = 0xe48530; // the game shows its cursor if one of these isn't 0
constexpr u32 CursorOverride = 0xe48534;
constexpr u32 MatchRuns = 0xe48520; // the cursor is hidden unless a menu is open
constexpr u32 MenuOpen = 0xe48440;
constexpr u32 Cursor = 0xe48510;   // pointer to the cursor of the menus
constexpr u32 OnCursorEvent = 0x642450;

// Calls in the functions that show and change the key bindings. They pass a null pointer in place
// of the settings.
constexpr std::array<u32, 14> BindingCalls{
    0x3db3dc, 0x3db6b1, 0x3db6e6, 0x3db71f, 0x3db93e, 0x3db973, 0x3db9a5,
    0x3db9c9, 0x3e0117, 0x3e015f, 0x3e01d8, 0x3e029b, 0x3e02f6, 0x3e03ee,
};

constexpr u32 NumKeys = 128;

enum class Icons : u32 { Xbox = 0, PlayStation = 1, Keyboard = 2 };

// The state of the mouse as the game stores it.
struct GameMouse {
    float x, y;
    float wheel, wheel_x;
    float absolute_x, absolute_y;
    std::array<float, 5> buttons;
};
static_assert(sizeof(GameMouse) == 44);

static u8* game_image{};

static std::mutex mouse_mutex;
static GameMouse mouse{};
static std::array<bool, 5> pressed{}; // since the last read, so that short clicks aren't lost
static std::array<bool, 5> held{};

static std::atomic<SDL_Window*> game_window{};
static std::atomic<bool> mouse_look{};
static std::atomic<bool> using_keyboard{};
static std::atomic<u32> icon_style{};

static std::atomic<bool> start_pressed{};

void PressStart(bool down) {
    start_pressed = down;
}

static std::atomic<bool> back_pressed{};

void PressBack(bool down) {
    back_pressed = down;
}

struct KeyState {
    u64 unknown;
    std::array<u64, 2> bits;
};

static s32 PS4_SYSV_ABI OnReadKeyboard(u64 index, KeyState* out) {
    if (index != 0) {
        return 4; // no such keyboard
    }
    *out = {};
    if (CreatorTakesInput()) {
        return 0;
    }
    // SDL releases all keys when the window loses the focus.
    s32 num_keys{};
    const bool* keys = SDL_GetKeyboardState(&num_keys);
    for (u32 usage = 4; usage < 232 && usage < static_cast<u32>(num_keys); ++usage) {
        u16 key;
        std::memcpy(&key, game_image + KeyTable + usage * sizeof(u16), sizeof(key));
        const bool down = keys[usage] || (usage == SDL_SCANCODE_SPACE && start_pressed) ||
                          (usage == SDL_SCANCODE_ESCAPE && back_pressed);
        if (down && key < NumKeys) {
            out->bits[key / 64] |= 1ULL << (key % 64);
        }
    }
    return 0;
}

/// Captures the mouse while it turns the camera and releases it in menus.
static void UpdateMouseLook() {
    const auto flag = [](u32 offset) {
        return *reinterpret_cast<const volatile u32*>(game_image + offset) != 0;
    };
    const bool look = CreatorTakesInput()
                          ? CreatorLooksAround()
                          : flag(MatchRuns) && !flag(MenuOpen) && !flag(CursorEnabled) &&
                                !flag(CursorOverride);
    if (game_window == nullptr || mouse_look.exchange(look) == look) {
        return;
    }
    LOG_INFO(Input, "Mouse {}", look ? "turns the camera" : "moves the cursor");
    SDL_RunOnMainThread(
        [](void*) { SDL_SetWindowRelativeMouseMode(game_window, mouse_look.load()); }, nullptr,
        false);
}

/// The messages of a window would tell the menus about the cursor, but the console has none.
static void MoveMenuCursor(const GameMouse& now) {
    struct Event {
        u32 type;
        float value;
        u64 device;
        u64 control;
        void* cursor;
    };
    void* cursor;
    std::memcpy(&cursor, game_image + Cursor, sizeof(cursor));
    static GameMouse last{};
    if (cursor == nullptr || mouse_look) {
        last.buttons = now.buttons;
        return;
    }
    const auto send = [cursor](u64 control, float value) {
        Event event{1, value, 0, control, cursor};
        reinterpret_cast<void(PS4_SYSV_ABI*)(Event*)>(game_image + OnCursorEvent)(&event);
    };
    constexpr u64 AbsoluteX = 4;
    constexpr u64 AbsoluteY = 5;
    constexpr u64 LeftButton = 6;
    const GameMouse before = std::exchange(last, now);
    if (now.absolute_x != before.absolute_x || now.absolute_y != before.absolute_y) {
        send(AbsoluteX, now.absolute_x);
        send(AbsoluteY, now.absolute_y);
    }
    for (u32 i = 0; i < now.buttons.size(); ++i) {
        if (now.buttons[i] != before.buttons[i]) {
            send(LeftButton + i, now.buttons[i]);
        }
    }
}

static s32 PS4_SYSV_ABI OnReadMouse(u8* device) {
    UpdateMouseLook();
    GameMouse now;
    {
        std::scoped_lock lock{mouse_mutex};
        for (u32 i = 0; i < mouse.buttons.size(); ++i) {
            mouse.buttons[i] = held[i] || pressed[i] ? 1.0f : 0.0f;
            pressed[i] = false;
        }
        now = mouse;
        mouse.x = mouse.y = mouse.wheel = mouse.wheel_x = 0.0f;
    }
    if (CreatorTakesInput()) {
        const float x = now.absolute_x, y = now.absolute_y;
        now = {.absolute_x = x, .absolute_y = y};
    }
    std::memcpy(device + 0x30, &now, sizeof(now));
    MoveMenuCursor(now);
    return 0;
}

static void Redirect(u32 offset, void* target) {
    // movabs rax, target; jmp rax
    std::array<u8, 12> code{0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xe0};
    std::memcpy(code.data() + 2, &target, sizeof(target));
    std::memcpy(game_image + offset, code.data(), code.size());
}

static Icons GamepadIcons() {
    const auto& wanted = Settings().button_icons;
    if (wanted == "playstation") {
        return Icons::PlayStation;
    }
    if (wanted == "auto") {
        s32 count{};
        SDL_JoystickID* ids = SDL_GetGamepads(&count);
        const auto type = count > 0 ? SDL_GetGamepadTypeForID(ids[0]) : SDL_GAMEPAD_TYPE_UNKNOWN;
        SDL_free(ids);
        if (type == SDL_GAMEPAD_TYPE_PS3 || type == SDL_GAMEPAD_TYPE_PS4 ||
            type == SDL_GAMEPAD_TYPE_PS5) {
            return Icons::PlayStation;
        }
    }
    return Icons::Xbox;
}

static void SelectIcons(Icons icons) {
    icon_style = static_cast<u32>(icons);
}

static void ConnectIconStyle() {
    // The code of the game can't be changed while it runs, so make it read our variable.
    // movabs rsi, &icon_style; mov esi, [rsi]; ret
    std::array<u8, 13> code{0x48, 0xbe, 0, 0, 0, 0, 0, 0, 0, 0, 0x8b, 0x36, 0xc3};
    const void* variable = &icon_style;
    std::memcpy(code.data() + 2, &variable, sizeof(variable));
    std::memcpy(game_image + FreeCode, code.data(), code.size());

    game_image[SelectIconStyle] = 0xe8; // call
    const u32 distance = FreeCode - (SelectIconStyle + 5);
    std::memcpy(game_image + SelectIconStyle + 1, &distance, sizeof(distance));
}

static void ConnectBindings() {
    u32 stub = FreeCode + 16;
    for (const u32 call : BindingCalls) {
        s32 target;
        std::memcpy(&target, game_image + call + 1, sizeof(target));
        target += call + 5;

        // mov rdi, [rip + GameClient]; add rdi, ClientConfig; jmp target
        std::array<u8, 16> code{0x48, 0x8b, 0x3d, 0, 0, 0, 0, 0x48, 0x83, 0xc7, ClientConfig, 0xe9};
        const u32 client = GameClient - (stub + 7);
        const u32 distance = target - (stub + 16);
        std::memcpy(code.data() + 3, &client, sizeof(client));
        std::memcpy(code.data() + 12, &distance, sizeof(distance));
        std::memcpy(game_image + stub, code.data(), code.size());

        const u32 to_stub = stub - (call + 5);
        std::memcpy(game_image + call + 1, &to_stub, sizeof(to_stub));
        stub += code.size();
    }
}

void ConnectInput(u8* image) {
    game_image = image;
    AddTestGamepads(Settings().test_gamepads);
    Redirect(ReadMouse, reinterpret_cast<void*>(&OnReadMouse));
    ConnectIconStyle();
    if (Settings().keyboard_as_gamepad) {
        SelectIcons(GamepadIcons());
        return;
    }
    Redirect(ReadKeyboard, reinterpret_cast<void*>(&OnReadKeyboard));
    std::memcpy(image + PlatformName, "win", 3);
    ConnectBindings();
    const bool has_gamepad = SDL_HasGamepad();
    using_keyboard = !has_gamepad;
    SelectIcons(has_gamepad ? GamepadIcons() : Icons::Keyboard);
}

static void UseKeyboard(bool keyboard) {
    if (using_keyboard.exchange(keyboard) != keyboard) {
        SelectIcons(keyboard ? Icons::Keyboard : GamepadIcons());
    }
}

constexpr SDL_MouseID TestMouseId = 0x7e57;

/// Turns private messages of a test script into mouse events.
static bool SDLCALL OnWindowMessage(void* window, MSG* msg) {
    if (msg->message <= WM_APP || msg->message > WM_APP + 4) {
        return true;
    }
    static float x, y;
    SDL_Event event{};
    event.motion.windowID = SDL_GetWindowID(static_cast<SDL_Window*>(window));
    if (msg->message == WM_APP + 1) {
        x = static_cast<float>(LOWORD(msg->lParam));
        y = static_cast<float>(HIWORD(msg->lParam));
        event.type = SDL_EVENT_MOUSE_MOTION;
        event.motion.which = TestMouseId;
        event.motion.x = x;
        event.motion.y = y;
    } else if (msg->message == WM_APP + 4) {
        event.type = SDL_EVENT_MOUSE_WHEEL;
        event.wheel.which = TestMouseId;
        event.wheel.y = static_cast<float>(static_cast<s32>(msg->wParam));
    } else {
        const bool down = msg->message == WM_APP + 2;
        event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
        event.button.which = TestMouseId;
        event.button.button = static_cast<Uint8>(msg->wParam);
        event.button.down = down;
        event.button.x = x;
        event.button.y = y;
    }
    ProcessInputEvent(static_cast<SDL_Window*>(window), event);
    return false;
}

/// Moves the mouse of the game without touching the one of the system.
static bool TestMouse(const SDL_Event& event) {
    if (!Settings().test_mouse || event.type != SDL_EVENT_KEY_DOWN ||
        event.key.scancode < SDL_SCANCODE_F8 || event.key.scancode > SDL_SCANCODE_F11) {
        return false;
    }
    static constexpr std::array<std::pair<float, float>, 4> Directions{
        {{1.0f, 0.0f}, {-1.0f, 0.0f}, {0.0f, -1.0f}, {0.0f, 1.0f}}};
    const auto [x, y] = Directions[event.key.scancode - SDL_SCANCODE_F8];
    std::scoped_lock lock{mouse_mutex};
    mouse.x += x * 300.0f;
    mouse.y += y * 300.0f;
    return true;
}

bool ProcessInputEvent(SDL_Window* window, const SDL_Event& event) {
    if (ControlTestGamepads(event)) {
        return true;
    }
    if (game_image == nullptr || Settings().keyboard_as_gamepad) {
        return false;
    }
    if (TestMouse(event)) {
        return true;
    }
    if (game_window.exchange(window) == nullptr && Settings().test_mouse) {
        SDL_SetWindowsMessageHook(OnWindowMessage, window);
    }
    if (Settings().test_mouse && event.type >= SDL_EVENT_MOUSE_MOTION &&
        event.type <= SDL_EVENT_MOUSE_WHEEL) {
        // Only the messages of the test count, not the mouse of whoever uses the computer.
        if (event.motion.which != TestMouseId) {
            return true;
        }
    }
    SDL_Event copy = event;
    if (ProcessCreatorEvent(window, copy)) {
        return true;
    }
    switch (event.type) {
    case SDL_EVENT_WINDOW_FOCUS_LOST: {
        std::scoped_lock lock{mouse_mutex};
        held = pressed = {};
        return false;
    }
    case SDL_EVENT_MOUSE_MOTION: {
        s32 width{}, height{};
        SDL_GetWindowSize(window, &width, &height);
        std::scoped_lock lock{mouse_mutex};
        mouse.x += event.motion.xrel;
        mouse.y += event.motion.yrel;
        if (!mouse_look && width > 0 && height > 0) {
            // The picture keeps its shape, with black bars if the window has another one.
            const auto& s = Settings();
            const float scale = std::min(static_cast<float>(width) / s.render_width,
                                         static_cast<float>(height) / s.render_height);
            mouse.absolute_x = std::clamp(
                (event.motion.x - (width - s.render_width * scale) / 2) / scale, 0.0f,
                static_cast<float>(s.render_width - 1));
            mouse.absolute_y = std::clamp(
                (event.motion.y - (height - s.render_height * scale) / 2) / scale, 0.0f,
                static_cast<float>(s.render_height - 1));
        }
        return true;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        // Order of the game: left, right, center, extra 1, extra 2.
        static constexpr std::array<u32, 6> Order{0, 0, 2, 1, 3, 4};
        if (event.button.button < Order.size()) {
            const u32 index = Order[event.button.button];
            std::scoped_lock lock{mouse_mutex};
            held[index] = event.button.down;
            pressed[index] |= event.button.down;
        }
        UseKeyboard(true);
        return true;
    }
    case SDL_EVENT_MOUSE_WHEEL: {
        std::scoped_lock lock{mouse_mutex};
        mouse.wheel += event.wheel.y;
        mouse.wheel_x += event.wheel.x;
        return true;
    }
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: {
        const auto key = event.key.scancode;
        const bool toggle_fullscreen =
            key == SDL_SCANCODE_RETURN && (event.key.mod & SDL_KMOD_ALT) != 0;
        if (toggle_fullscreen && event.key.down && !event.key.repeat) {
            SDL_SetWindowFullscreen(window,
                                    (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) == 0);
        }
        if (key == SDL_SCANCODE_F12 && event.key.down && !event.key.repeat) {
            VideoCore::RequestScreenshot(Settings().test_mouse
                                             ? VideoCore::ScreenshotRequest::WithOverlays
                                             : VideoCore::ScreenshotRequest::GameOnly);
        }
        UseKeyboard(true);
        // The function keys have other uses.
        return key < SDL_SCANCODE_F1 || key > SDL_SCANCODE_F12;
    }
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        UseKeyboard(false);
        return false;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (std::abs(static_cast<s32>(event.gaxis.value)) > 16000) {
            UseKeyboard(false);
        }
        return false;
    default:
        return false;
    }
}

} // namespace Deformers
