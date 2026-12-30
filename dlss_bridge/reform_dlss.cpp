// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: MIT

// This software contains source code provided by NVIDIA Corporation.

#include <initializer_list>
#include <new>

#include "reform_dlss.h"

#include <nvsdk_ngx_helpers_vk.h>
#include <nvsdk_ngx_vk.h>

struct DlssView {
    NVSDK_NGX_Parameter* parameters = nullptr;
    NVSDK_NGX_Handle* handle = nullptr;
};

namespace {

constexpr const char* ProjectId = "6f0d2f1e-3b7c-4b0e-9c55-4a1d7be0d3a2";

/// The description of the program that DLSS asks for.
struct Description {
    explicit Description(const DlssFolders& folders)
        : paths{folders.program}, common{.PathListInfo{paths, 1}},
          discovery{
              .SDKVersion = NVSDK_NGX_Version_API,
              .FeatureID = NVSDK_NGX_Feature_SuperSampling,
              .Identifier{
                  .IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id,
                  .v{.ProjectDesc{ProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.0"}},
              },
              .ApplicationDataPath = folders.data,
              .FeatureInfo = &common,
          } {}
    Description(const Description&) = delete;

    const wchar_t* paths[1];
    NVSDK_NGX_FeatureCommonInfo common;
    NVSDK_NGX_FeatureDiscoveryInfo discovery;
};

uint32_t InstanceExtensions(const DlssFolders* folders, uint32_t* count,
                            VkExtensionProperties** properties) {
    const Description description{*folders};
    return NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements(&description.discovery, count,
                                                                   properties);
}

uint32_t DeviceExtensions(const DlssFolders* folders, VkInstance instance, VkPhysicalDevice physical,
                          uint32_t* count, VkExtensionProperties** properties) {
    const Description description{*folders};
    return NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements(
        instance, physical, &description.discovery, count, properties);
}

uint32_t Start(const DlssFolders* folders, VkInstance instance, VkPhysicalDevice physical,
               VkDevice device, PFN_vkGetInstanceProcAddr instance_proc,
               PFN_vkGetDeviceProcAddr device_proc, bool* available) {
    const Description description{*folders};
    const auto result = NVSDK_NGX_VULKAN_Init_with_ProjectID(
        ProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.0", folders->data, instance, physical, device,
        instance_proc, device_proc, &description.common);
    NVSDK_NGX_Parameter* capabilities = nullptr;
    int value = 0;
    if (NVSDK_NGX_SUCCEED(result) &&
        NVSDK_NGX_SUCCEED(NVSDK_NGX_VULKAN_GetCapabilityParameters(&capabilities))) {
        capabilities->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &value);
        NVSDK_NGX_VULKAN_DestroyParameters(capabilities);
    }
    *available = value != 0;
    return result;
}

void Stop(VkDevice device) {
    NVSDK_NGX_VULKAN_Shutdown1(device);
}

void DestroyView(DlssView* view) {
    if (view->handle) {
        NVSDK_NGX_VULKAN_ReleaseFeature(view->handle);
    }
    if (view->parameters) {
        NVSDK_NGX_VULKAN_DestroyParameters(view->parameters);
    }
    delete view;
}

NVSDK_NGX_PerfQuality_Value Quality(DlssMode mode) {
    switch (mode) {
    case DlssMode::Native:
        return NVSDK_NGX_PerfQuality_Value_DLAA;
    case DlssMode::Balanced:
        return NVSDK_NGX_PerfQuality_Value_Balanced;
    case DlssMode::Performance:
        return NVSDK_NGX_PerfQuality_Value_MaxPerf;
    default:
        return NVSDK_NGX_PerfQuality_Value_MaxQuality;
    }
}

uint32_t CreateView(const DlssViewInfo* info, DlssView** result_view) {
    auto* view = new (std::nothrow) DlssView;
    if (!view) {
        return NVSDK_NGX_Result_Fail;
    }
    auto result = NVSDK_NGX_VULKAN_AllocateParameters(&view->parameters);
    if (NVSDK_NGX_SUCCEED(result)) {
        // The newer models are made for RTX 40 cards and take twice as long on the ones before.
        for (const char* preset : {NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA,
                                   NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality,
                                   NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced,
                                   NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance}) {
            view->parameters->Set(preset, unsigned(NVSDK_NGX_DLSS_Hint_Render_Preset_K));
        }
        NVSDK_NGX_DLSS_Create_Params create{
            .Feature{
                .InWidth = info->scene.width,
                .InHeight = info->scene.height,
                .InTargetWidth = info->output.width,
                .InTargetHeight = info->output.height,
                .InPerfQualityValue = Quality(info->mode),
            },
            .InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR |
                                    NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
                                    NVSDK_NGX_DLSS_Feature_Flags_AutoExposure,
        };
        result = NGX_VULKAN_CREATE_DLSS_EXT1(info->device, info->commands, 1, 1, &view->handle,
                                             view->parameters, &create);
    }
    if (NVSDK_NGX_FAILED(result)) {
        DestroyView(view);
        return result;
    }
    *result_view = view;
    return result;
}

NVSDK_NGX_Resource_VK Resource(const DlssImage& image, bool is_output) {
    return NVSDK_NGX_Create_ImageView_Resource_VK(image.view, image.image, image.range, image.format,
                                                  image.size.width, image.size.height, is_output);
}

uint32_t Evaluate(DlssView* view, const DlssFrame* frame) {
    auto color = Resource(frame->color, false);
    auto motion = Resource(frame->motion, false);
    auto depth = Resource(frame->depth, false);
    auto output = Resource(frame->output, true);
    NVSDK_NGX_VK_DLSS_Eval_Params eval{
        .Feature{.pInColor = &color, .pInOutput = &output},
        .pInDepth = &depth,
        .pInMotionVectors = &motion,
        .InJitterOffsetX = frame->jitter_x,
        .InJitterOffsetY = frame->jitter_y,
        .InRenderSubrectDimensions{frame->scene.width, frame->scene.height},
        .InReset = frame->reset,
        .InMVScaleX = frame->motion_scale,
        .InMVScaleY = frame->motion_scale,
    };
    return NGX_VULKAN_EVALUATE_DLSS_EXT(frame->commands, view->handle, view->parameters, &eval);
}

constexpr DlssFunctions Functions{
    InstanceExtensions, DeviceExtensions, Start, Stop, CreateView, DestroyView, Evaluate,
};

} // namespace

extern "C" __declspec(dllexport) const DlssFunctions* GetDlssFunctions(uint32_t version) {
    return version == DlssFunctions::Version ? &Functions : nullptr;
}
