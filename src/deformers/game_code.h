// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstring>

#include "common/types.h"

namespace Deformers {

/// Room for small pieces of code after the end of the game's, in the same page.
constexpr u32 FreeCode = 0xdeb7c0;
constexpr u32 StubSize = 16;

/// Replaces an instruction by a call, with rax as the argument if it holds one.
inline void ReplaceByCall(u8* image, u32 offset, u32 size, u32 stub_index, void* target,
                          bool pass_rax = false) {
    std::array<u8, StubSize> code{0x48, 0x89, 0xc7}; // mov rdi, rax
    size_t used = pass_rax ? 3 : 0;
    code[used++] = 0x48; // movabs rax, target
    code[used++] = 0xb8;
    std::memcpy(code.data() + used, &target, sizeof(target));
    used += sizeof(target);
    code[used++] = 0xff; // jmp rax
    code[used++] = 0xe0;
    const u32 stub = FreeCode + stub_index * StubSize;
    std::memcpy(image + stub, code.data(), used);

    std::memset(image + offset, 0x90, size);
    image[offset] = 0xe8;
    const u32 distance = stub - (offset + 5);
    std::memcpy(image + offset + 1, &distance, sizeof(distance));
}

} // namespace Deformers
