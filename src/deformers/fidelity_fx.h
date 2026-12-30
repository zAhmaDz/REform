// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"

#include <ffx_api/ffx_api.h>
#include <ffx_api/ffx_framegeneration.h>
#include <ffx_api/ffx_upscale.h>
#include <ffx_api/vk/ffx_api_vk.h>

namespace Vulkan {
class Instance;
class Scheduler;
}

namespace Deformers {

/// AMD's FidelityFX library, which is loaded when one of its effects is turned on.
struct FidelityFx {
    PfnFfxCreateContext CreateContext;
    PfnFfxDestroyContext DestroyContext;
    PfnFfxConfigure Configure;
    PfnFfxQuery Query;
    PfnFfxDispatch Dispatch;

    /// Returns null if the library is missing.
    static const FidelityFx* Get();

    static ffxCreateBackendVKDesc Backend(const Vulkan::Instance& instance,
                                          Vulkan::Scheduler& scheduler);

    /// Describes an image in one of the states FFX_API_RESOURCE_STATE_*. The library expects the
    /// layout that belongs to the state.
    static FfxApiResource Resource(vk::Image image, vk::Format format, vk::Extent2D size,
                                   u32 state, bool is_depth = false);
};

} // namespace Deformers
