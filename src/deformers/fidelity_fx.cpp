// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <optional>
#include <string>
#include <string_view>
#include <windows.h>

#include "common/logging/log.h"
#include "deformers/fidelity_fx.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

namespace Deformers {

static void OnMessage(u32 type, const wchar_t* message) {
    std::string text;
    for (; *message; ++message) {
        text += *message < 0x80 ? static_cast<char>(*message) : '?';
    }
    if (type == FFX_API_MESSAGE_TYPE_ERROR) {
        LOG_ERROR(Render_Vulkan, "FidelityFX: {}", text);
    } else {
        LOG_WARNING(Render_Vulkan, "FidelityFX: {}", text);
    }
}

static std::optional<FidelityFx> Load() {
    const HMODULE library = LoadLibraryW(L"amd_fidelityfx_vk.dll");
    if (!library) {
        LOG_ERROR(Render_Vulkan, "amd_fidelityfx_vk.dll is missing: {}", GetLastError());
        return {};
    }
    FidelityFx functions{};
    const auto load = [library](auto& function, const char* name) {
        function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(
            GetProcAddress(library, name));
        return function != nullptr;
    };
    if (!load(functions.CreateContext, "ffxCreateContext") ||
        !load(functions.DestroyContext, "ffxDestroyContext") ||
        !load(functions.Configure, "ffxConfigure") || !load(functions.Query, "ffxQuery") ||
        !load(functions.Dispatch, "ffxDispatch")) {
        LOG_ERROR(Render_Vulkan, "amd_fidelityfx_vk.dll has another version");
        return {};
    }
    ffxConfigureDescGlobalDebug1 debug{};
    debug.header.type = FFX_API_CONFIGURE_DESC_TYPE_GLOBALDEBUG1;
    debug.fpMessage = OnMessage;
    debug.debugLevel = FFX_API_CONFIGURE_GLOBALDEBUG_LEVEL_WARNINGS;
    functions.Configure(nullptr, &debug.header);
    return functions;
}

const FidelityFx* FidelityFx::Get() {
    static const std::optional<FidelityFx> functions = Load();
    return functions ? &*functions : nullptr;
}

static Vulkan::Scheduler* view_scheduler;

/// Frame generation uses two of the four sets of views that the library keeps in every frame. It
/// would destroy them after two frames, while the GPU can still be using them.
static VKAPI_ATTR void VKAPI_CALL DestroyViewLater(VkDevice device, VkImageView view,
                                                   const VkAllocationCallbacks* allocator) {
    if (!view) {
        return;
    }
    view_scheduler->DeferOperation([device, view, allocator] {
        VULKAN_HPP_DEFAULT_DISPATCHER.vkDestroyImageView(device, view, allocator);
    });
}

/// The library asks for functions of extensions that are part of Vulkan now, and calls them without
/// a check. The driver only knows them by their new names while the extensions are not enabled.
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceFunction(VkDevice device,
                                                                  const char* name) {
    const auto get = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr;
    if (std::string_view{name} == "vkDestroyImageView") {
        return reinterpret_cast<PFN_vkVoidFunction>(&DestroyViewLater);
    }
    if (const auto function = get(device, name)) {
        return function;
    }
    const std::string_view full_name = name;
    return full_name.ends_with("KHR")
               ? get(device, std::string{full_name.substr(0, full_name.size() - 3)}.c_str())
               : nullptr;
}

ffxCreateBackendVKDesc FidelityFx::Backend(const Vulkan::Instance& instance,
                                           Vulkan::Scheduler& scheduler) {
    view_scheduler = &scheduler;
    ffxCreateBackendVKDesc backend{};
    backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
    backend.vkDevice = instance.GetDevice();
    backend.vkPhysicalDevice = instance.GetPhysicalDevice();
    backend.vkDeviceProcAddr = GetDeviceFunction;
    return backend;
}

FfxApiResource FidelityFx::Resource(vk::Image image, vk::Format format, vk::Extent2D size,
                                    u32 state, bool is_depth) {
    FfxApiResource resource{};
    resource.resource = static_cast<VkImage>(image);
    resource.state = state;
    resource.description = {
        .type = FFX_API_RESOURCE_TYPE_TEXTURE2D,
        .format = ffxApiGetSurfaceFormatVK(static_cast<VkFormat>(format)),
        .width = size.width,
        .height = size.height,
        .depth = 1,
        .mipCount = 1,
        .flags = FFX_API_RESOURCE_FLAGS_NONE,
        .usage = static_cast<u32>(is_depth ? FFX_API_RESOURCE_USAGE_DEPTHTARGET
                                  : state == FFX_API_RESOURCE_STATE_UNORDERED_ACCESS
                                      ? FFX_API_RESOURCE_USAGE_UAV
                                      : FFX_API_RESOURCE_USAGE_READ_ONLY),
    };
    return resource;
}

} // namespace Deformers
