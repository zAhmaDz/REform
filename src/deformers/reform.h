// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <span>
#include <string_view>
#include "common/types.h"

namespace VideoCore {
struct ImageInfo;
}

/// The port has a name of its own, REform, which the main menu shows. The files of the game stay as
/// they are: its logo and some texts are replaced while they are loaded.
namespace Deformers {

/// Where the logo of the port belongs in the picture with all logos.
struct LogoPlace {
    u32 x, y, width, height;
};
constexpr LogoPlace MenuLogoPlace{144, 288, 1792, 192};

/// Returns the blocks of the logo if this picture of the game has to get it, or nothing.
std::span<const u8> LogoFor(const VideoCore::ImageInfo& info);

/// Changes the welcome message and the line at the bottom of the first screen, if this is one of the
/// scripts they come from.
void ChangeMenuTexts(std::string_view path, std::span<char> script);

} // namespace Deformers
