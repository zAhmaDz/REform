// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <array>

#include "common/types.h"

namespace Shader::Backend {

struct Bindings {
    u32 unified{};
    u32 buffer{};

    /// Moves on to the bindings of a stage. Each stage has its own range, so that a shader does not
    /// have to be translated again for every shader that comes before it. If the previous stages
    /// need more than their range, the next one starts right after them.
    void BeginStage(u32 stage) {
        // In the order of SwStage.
        constexpr std::array<Bindings, 6> Ranges{
            {{0, 0}, {320, 32}, {400, 40}, {160, 48}, {480, 80}, {0, 0}}};
        unified = std::max(unified, Ranges[stage].unified);
        buffer = std::max(buffer, Ranges[stage].buffer);
    }

    auto operator<=>(const Bindings&) const = default;
};

} // namespace Shader::Backend
