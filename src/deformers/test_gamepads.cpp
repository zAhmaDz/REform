// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <thread>
#include <vector>
#include <SDL3/SDL.h>

#include "common/logging/log.h"
#include "deformers/test_gamepads.h"

namespace Deformers {

static std::vector<SDL_Joystick*> gamepads;
static std::atomic<bool> wander{};
static std::jthread mover;

static void Move(std::stop_token token) {
    float time = 0.0f;
    while (!token.stop_requested()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
        time += 0.016f;
        for (size_t i = 0; i < gamepads.size(); ++i) {
            const float angle = time * (0.5f + 0.2f * i) + i;
            const float size = wander ? 30000.0f : 0.0f;
            SDL_SetJoystickVirtualAxis(gamepads[i], SDL_GAMEPAD_AXIS_LEFTX,
                                       static_cast<s16>(size * std::cos(angle)));
            SDL_SetJoystickVirtualAxis(gamepads[i], SDL_GAMEPAD_AXIS_LEFTY,
                                       static_cast<s16>(size * std::sin(angle)));
        }
    }
}

void AddTestGamepads(u32 count) {
    if (count > 0) {
        // The window of an automatic test usually is in the background.
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    }
    for (u32 i = 0; i < std::min(count, 4u); ++i) {
        SDL_VirtualJoystickDesc desc;
        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
        desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        desc.name = "Test gamepad";
        const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
        SDL_Joystick* joystick = id != 0 ? SDL_OpenJoystick(id) : nullptr;
        if (joystick == nullptr) {
            LOG_ERROR(Input, "Can't add a test gamepad: {}", SDL_GetError());
            return;
        }
        // Triggers rest at the lowest value.
        SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
        SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
        gamepads.push_back(joystick);
    }
    if (!gamepads.empty()) {
        mover = std::jthread{Move};
    }
}

bool ControlTestGamepads(const SDL_Event& event) {
    if (gamepads.empty() ||
        (event.type != SDL_EVENT_KEY_DOWN && event.type != SDL_EVENT_KEY_UP)) {
        return false;
    }
    const s32 key = static_cast<s32>(event.key.scancode) - SDL_SCANCODE_F1;
    if (key < 0 || key > 6) {
        return false;
    }
    if (key == 5) {
        if (event.key.down && !event.key.repeat) {
            wander = !wander;
        }
    } else if (key == 4 || key == 6) {
        const auto button = key == 4 ? SDL_GAMEPAD_BUTTON_START : SDL_GAMEPAD_BUTTON_WEST;
        for (auto* gamepad : gamepads) {
            SDL_SetJoystickVirtualButton(gamepad, button, event.key.down);
        }
    } else if (static_cast<size_t>(key) < gamepads.size()) {
        SDL_SetJoystickVirtualButton(gamepads[key], SDL_GAMEPAD_BUTTON_SOUTH, event.key.down);
    }
    return true;
}

} // namespace Deformers
