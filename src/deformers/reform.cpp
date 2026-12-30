// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <utility>
#include <cmrc/cmrc.hpp>
#include <xxhash.h>

#include "deformers/reform.h"
#include "video_core/texture_cache/image_info.h"

CMRC_DECLARE(res);

namespace Deformers {

std::span<const u8> LogoFor(const VideoCore::ImageInfo& info) {
    constexpr u32 SheetSize = 2048 * 512; // a byte per pixel
    constexpr u64 SheetHash = 0x83658b7c59cc1f14;
    if (info.size.width != 2048 || info.size.height != 512 || info.guest_size != SheetSize ||
        (info.pixel_format != vk::Format::eBc7UnormBlock &&
         info.pixel_format != vk::Format::eBc7SrgbBlock) ||
        XXH3_64bits(reinterpret_cast<const void*>(info.guest_address), SheetSize) != SheetHash) {
        return {};
    }
    static const auto file = cmrc::res::get_filesystem().open("src/dist/logo/menu_logo.bc7");
    if (file.size() != MenuLogoPlace.width * MenuLogoPlace.height) {
        return {};
    }
    return {reinterpret_cast<const u8*>(file.begin()), file.size()};
}

void RenameWelcome(std::string_view path, std::span<char> text) {
    if (!path.ends_with("/ui/pages/news.nut")) {
        return;
    }
    // Spaces after the quotes keep everything else in its place.
    constexpr std::pair<std::string_view, std::string_view> Changes[]{
        {"\"WELCOME TO DEFORMERS\"", "\"WELCOME TO REform\"   "},
        {"\"Deformers is now live!\\n\\n\"", "\"REform is now live!\\n\\n\"   "},
    };
    for (const auto& [from, to] : Changes) {
        static_assert(Changes[0].first.size() == Changes[0].second.size() &&
                      Changes[1].first.size() == Changes[1].second.size());
        const auto found = std::ranges::search(text, from);
        if (!found.empty()) {
            std::ranges::copy(to, found.begin());
        }
    }
}

} // namespace Deformers
