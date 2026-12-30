// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: MIT

// The functions of reform_dlss.dll, which is optional and loaded when DLSS is used. Only that library
// contains code of NVIDIA. Results are those of NGX, 1 is success.

#pragma once

#include <cstdint>
#include <vulkan/vulkan_core.h>

struct DlssFolders {
    const wchar_t* data;    // for logs
    const wchar_t* program; // with nvngx_dlss.dll
};

enum class DlssMode : uint32_t { Native, Quality, Balanced, Performance };

struct DlssViewInfo {
    VkDevice device;
    VkCommandBuffer commands;
    VkExtent2D scene;
    VkExtent2D output;
    DlssMode mode;
};

struct DlssImage {
    VkImageView view;
    VkImage image;
    VkImageSubresourceRange range;
    VkFormat format;
    VkExtent2D size;
};

struct DlssFrame {
    VkCommandBuffer commands;
    DlssImage color;
    DlssImage motion;
    DlssImage depth;
    DlssImage output;
    VkExtent2D scene;
    float jitter_x;
    float jitter_y;
    float motion_scale;
    bool reset;
};

struct DlssView;

struct DlssFunctions {
    static constexpr uint32_t Version = 1;

    uint32_t (*InstanceExtensions)(const DlssFolders*, uint32_t* count, VkExtensionProperties**);
    uint32_t (*DeviceExtensions)(const DlssFolders*, VkInstance, VkPhysicalDevice, uint32_t* count,
                                 VkExtensionProperties**);
    uint32_t (*Start)(const DlssFolders*, VkInstance, VkPhysicalDevice, VkDevice,
                      PFN_vkGetInstanceProcAddr, PFN_vkGetDeviceProcAddr, bool* available);
    void (*Stop)(VkDevice);
    uint32_t (*CreateView)(const DlssViewInfo*, DlssView**);
    void (*DestroyView)(DlssView*);
    uint32_t (*Evaluate)(DlssView*, const DlssFrame*);
};

/// Exported as "GetDlssFunctions". Null if the version is another.
using PfnGetDlssFunctions = const DlssFunctions* (*)(uint32_t version);
