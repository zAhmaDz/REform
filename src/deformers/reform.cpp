// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <vector>
#include <cmrc/cmrc.hpp>
#include <xxhash.h>

#include "common/logging/log.h"
#include "core/kernel/kernel.h"
#include "deformers/reform.h"
#include "video_core/texture_cache/image_info.h"

CMRC_DECLARE(res);

namespace Deformers {

std::span<const u8> LogoFor(const VideoCore::ImageInfo& info) {
    constexpr u32 SheetSize = 2048 * 512; // a byte per pixel
    constexpr u64 SheetHash = 0x83658b7c59cc1f14;
    if (info.size.width != 2048 || info.size.height != 512 || info.guest_size != SheetSize ||
        (info.pixel_format != vk::Format::eBc7UnormBlock &&
         info.pixel_format != vk::Format::eBc7SrgbBlock)) {
        return {};
    }
    // The game can describe pictures whose memory is gone or never was there, so don't read it
    // directly.
    std::vector<u8> sheet(SheetSize);
    Core::Memory::Instance()->CopySparseMemory(info.guest_address, sheet.data(), SheetSize);
    if (XXH3_64bits(sheet.data(), SheetSize) != SheetHash) {
        return {};
    }
    static const auto file = cmrc::res::get_filesystem().open("src/dist/logo/menu_logo.bc7");
    if (file.size() != MenuLogoPlace.width * MenuLogoPlace.height) {
        return {};
    }
    return {reinterpret_cast<const u8*>(file.begin()), file.size()};
}

/// Part of a script, from the start of one text to the end of another, and what belongs there.
struct Change {
    std::string_view file, first, last, text;
};

constexpr Change Changes[]{
    {
        "/ui/pages/news.nut",
        "welcome.title = ",
        "\"http://bit.ly/DeForums\"",
        R"(welcome.title = "WELCOME TO REform"
welcome.body = "REform is alive and running!\n\nPlay with friends, online or in split screen.\n\nDiscord: xxahmad_gamesxx\nGitHub: zAhmaDz\nTwitter: @AhmadThambtha")",
    },
    {
        // The logo of Ready at Dawn above and the link to their legal notice below stay.
        "/ui/pages/press_to_start.nut",
        "rad_copyseq_0 <- ",
        "\"www.readyatdawn.com/legal\"",
        R"(rad_copyseq_0 <- ui.animlayer()
rad_copyseq.layers.append(rad_copyseq_0)
rad_copyseq_0.tfont = ::gui.fonts.nexalight20
rad_copyseq_0.text = "PC PORT BY _AhmaD_  |  DISCORD: xxahmad_gamesxx  |  GITHUB: zAhmaDz  |  TWITTER: @AhmadThambtha"
rad_copyseq_1 <- ui.animlayer()
rad_copyseq.layers.append(rad_copyseq_1)
rad_copyseq_1.tfont = ::gui.fonts.nexalight20
rad_copyseq_1.toffset = [0.0, 26.0]
rad_copyseq_1.text = "www.readyatdawn.com/legal")",
    },
    {
        // The last tab of the workshop is a shop. Its servers are gone: buying something opened a
        // window that waited for them and then ignored the mouse, so the game seemed frozen.
        "/ui/pages/lab_browser.nut",
        "io.panels.append(tab_7)",
        "tabs <- [ tab_0, tab_1, tab_2, tab_3, tab_4, tab_5, tab_6, tab_7 ]",
        "tabs <- [ tab_0, tab_1, tab_2, tab_3, tab_4, tab_5, tab_6 ]",
    },
    {
        // The list has two forms that were never finished, a werewolf and a dragon. The game has no
        // files for them: the scripts of the workshop stopped for good when one was selected, so
        // the menu and the form disappeared.
        "/json/fulcrum/item_unlocks.json",
        "\"name\": \"bubbles\"",
        "\"name\": \"dragon\"",
        "\"name\": \"bubbles\"",
    },
    // The lobby has a choice for the voice chat, which needs servers that are gone. It becomes the
    // one for the double jump, see double_jump.cpp for the function it calls.
    {
        "/ui/pages/lobby.nut",
        "text_data.choices.voice_mode,",
        ",",
        "\"DOUBLE JUMP:\",",
    },
    {
        "/ui/pages/lobby.nut",
        "text_data.choices.voice_mode_choices",
        "voice_mode_choices",
        "[\"OFF\", \"ON\"]",
    },
    {
        "/ui/pages/lobby.nut",
        "vmod_c.active = kplatform",
        "\"win\"",
        "vmod_c.active = true",
    },
    {
        "/ui/pages/lobby.nut",
        "if(context.vmod_c.active)",
        "::general.voice_mode()",
        "context.vmod_c.choice = ::general.next_voice_mode(0)",
    },
    {
        "/ui/pages/lobby.nut",
        "function vmod_process() {",
        "::general.set_voice_mode(choice)",
        "function vmod_process() {\ncontext.vmod_work(this)",
    },
    {
        // Only the owner of the lobby can change it, but everybody should be able to read it.
        "/ui/pages/lobby.nut",
        "// -- voice chat panel",
        "// scaling for the arrows",
        R"(vmod_work <- function(p) {
p.inputs = iamowner
local c = p.choice
p.chooser_process()
if(c != p.choice) ::general.next_voice_mode(p.choice + 1)
if(!iamowner) p.choicet_sql.tcolor = p.clabelt_sql.tcolor = ::gui.abgr.white
}
local w_ = 600.0, h_ = 36.0, co_ = -26.0
local cw_ = w_ * 0.5 - 48.0 - co_, ls_ = 16.0 - co_, aw_ = 32.0, as_ = 0.8)",
    },
    {
        // The host tells the others.
        "/ui/pages/lobby.nut",
        "local rec = {",
        "update_msg, rec)",
        R"(local rec = { balanced = teams_balanced, startc = start_countdown,
lockedc = locked_countdown, clockrate = speedup, djump = ::general.next_voice_mode(0) }
::broadcaster.send(::broadcaster.mask.clients, reliable, update_msg, rec))",
    },
    {
        "/ui/pages/lobby.nut",
        "function lobby_state_update(m, sender) {",
        "return",
        R"(function lobby_state_update(m, sender) {
if(lobby_server) return
if("djump" in m) vmod_c.choice = m.djump)",
    },
};

void ChangeMenuTexts(std::string_view path, std::span<char> script) {
    for (const auto& change : Changes) {
        if (!path.ends_with(change.file)) {
            continue;
        }
        const std::string_view text{script.data(), script.size()};
        const auto begin = text.find(change.first);
        const auto last = begin == text.npos ? begin : text.find(change.last, begin);
        if (last == text.npos) {
            continue;
        }
        const auto place = script.subspan(begin, last + change.last.size() - begin);
        if (change.text.size() > place.size()) {
            LOG_ERROR(Core, "No room for the new text in {}", path);
            continue;
        }
        // Spaces keep everything after it in its place.
        std::ranges::fill(std::ranges::copy(change.text, place.begin()).out, place.end(), ' ');
    }
}

} // namespace Deformers
