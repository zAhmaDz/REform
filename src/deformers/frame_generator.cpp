// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cmath>
#include <utility>

#include "common/logging/log.h"
#include "deformers/command_thread.h"
#include "deformers/frame_generator.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/texture_cache.h"

namespace Deformers {

// The pictures hold sRGB colors, which the library expects in an image without that format.
constexpr vk::Format PictureFormat = vk::Format::eR8G8B8A8Unorm;
constexpr vk::Format PictureViewFormat = vk::Format::eR8G8B8A8Srgb;

/// Returns an undefined format for pictures that can't be used.
static vk::Format WithoutSrgb(vk::Format format) {
    switch (format) {
    case vk::Format::eR8G8B8A8Srgb:
        return vk::Format::eR8G8B8A8Unorm;
    case vk::Format::eB8G8R8A8Srgb:
        return vk::Format::eB8G8R8A8Unorm;
    default:
        return vk::Format::eUndefined;
    }
}

constexpr vk::ImageSubresourceRange ColorRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};

float Camera::VerticalFieldOfView() const {
    return 2.0f * std::atan(1.0f / projection[1][1]);
}

static vk::Extent2D SizeOf(const VideoCore::Image& image) {
    return {image.info.size.width, image.info.size.height};
}

FrameGenerator::FrameGenerator(const Vulkan::Instance& instance_, Vulkan::Scheduler& scheduler_,
                               Vulkan::Runtime& runtime_, VideoCore::TextureCache& texture_cache_)
    : instance{instance_}, scheduler{scheduler_}, runtime{runtime_}, texture_cache{texture_cache_},
      result{instance.GetDevice(), instance.GetAllocator()} {}

FrameGenerator::~FrameGenerator() {
    if (context) {
        FidelityFx::Get()->DestroyContext(&context, nullptr);
    }
}

bool FrameGenerator::Create(vk::Extent2D size) {
    if (context) {
        // Only happens when the game changes its resolution, which it doesn't during a match.
        scheduler.Finish();
        FidelityFx::Get()->DestroyContext(&context, nullptr);
        context = nullptr;
    }
    picture_size = size;
    result_view.reset();
    if (result) {
        result.Destroy();
    }
    result.Create({
        .flags = vk::ImageCreateFlagBits::eMutableFormat | vk::ImageCreateFlagBits::eExtendedUsage,
        .imageType = vk::ImageType::e2D,
        .format = PictureFormat,
        .extent{size.width, size.height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = vk::SampleCountFlagBits::e1,
        .usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
                 vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst,
    });
    const vk::ImageViewUsageCreateInfo usage{.usage = vk::ImageUsageFlagBits::eSampled};
    result_view = Vulkan::Check(instance.GetDevice().createImageViewUnique({
        .pNext = &usage,
        .image = result.image,
        .viewType = vk::ImageViewType::e2D,
        .format = PictureViewFormat,
        .subresourceRange = ColorRange,
    }));

    auto backend = FidelityFx::Backend(instance, scheduler);
    ffxCreateContextDescFrameGeneration create{};
    create.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
    create.header.pNext = &backend.header;
    create.displaySize = {size.width, size.height};
    create.maxRenderSize = {size.width, size.height};
    create.backBufferFormat = ffxApiGetSurfaceFormatVK(static_cast<VkFormat>(PictureFormat));
    const auto error = FidelityFx::Get()->CreateContext(&context, &create.header, nullptr);
    if (error != FFX_API_RETURN_OK) {
        LOG_ERROR(Render_Vulkan, "FSR frame generation failed to start: {}", error);
        context = nullptr;
        return false;
    }
    LOG_INFO(Render_Vulkan, "FSR frame generation at {}x{}", size.width, size.height);
    return true;
}

void FrameGenerator::AddScene(const Scene& scene) {
    // Split screen has several scenes in a picture.
    if (++num_scenes > 1 || !context) {
        return;
    }
    if (!is_continuous) {
        ++frame_id; // the gap makes the library start over
    }
    scene_has_history = scene.has_history;

    const auto now = std::chrono::steady_clock::now();
    const std::chrono::duration<float, std::milli> frame_time = now - last_time;
    last_time = now;

    const auto& camera = *scene.camera;
    ffxDispatchDescFrameGenerationPrepareCameraInfo camera_info{};
    camera_info.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_CAMERAINFO;
    for (u32 i = 0; i < 3; ++i) {
        camera_info.cameraPosition[i] = camera.position[i];
        camera_info.cameraUp[i] = camera.up[i];
        camera_info.cameraRight[i] = -camera.left[i];
        camera_info.cameraForward[i] = camera.forward[i];
    }

    ffxDispatchDescFrameGenerationPrepare prepare{};
    prepare.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE;
    prepare.header.pNext = &camera_info.header;
    prepare.frameID = frame_id;
    prepare.commandList = static_cast<VkCommandBuffer>(scheduler.CommandBuffer());
    prepare.renderSize = {scene.size.width, scene.size.height};
    prepare.jitterOffset = {scene.jitter[0], scene.jitter[1]};
    prepare.motionVectorScale = {1.0f, 1.0f};
    prepare.frameTimeDelta = std::clamp(frame_time.count(), 0.1f, 100.0f);
    prepare.cameraNear = camera.near_plane;
    prepare.cameraFar = camera.far_plane;
    prepare.cameraFovAngleVertical = camera.VerticalFieldOfView();
    prepare.viewSpaceToMetersFactor = 1.0f;
    prepare.depth = scene.depth;
    prepare.motionVectors = scene.motion;
    CommandThread::Drain();
    const auto error = FidelityFx::Get()->Dispatch(&context, &prepare.header);
    if (error != FFX_API_RETURN_OK) {
        LOG_ERROR(Render_Vulkan, "FSR frame generation can't use the scene: {}", error);
        has_failed = true;
    }
}

void FrameGenerator::SetPictureWithoutHud(const VideoCore::Image& image) {
    picture_without_hud = texture_cache.GetReference(image);
    ++num_pictures;
}

vk::ImageView FrameGenerator::Generate(VideoCore::Image& picture, vk::Format format) {
    const auto scenes = std::exchange(num_scenes, 0);
    const auto pictures = std::exchange(num_pictures, 0);
    auto* without_hud = texture_cache.FindImage(std::exchange(picture_without_hud, {}));
    const bool was_continuous = std::exchange(is_continuous, false);
    const auto unorm_format = WithoutSrgb(format);
    if (has_failed || unorm_format == vk::Format::eUndefined) {
        return {};
    }
    if (!context || SizeOf(picture) != picture_size) {
        has_failed = !Create(SizeOf(picture));
        return {};
    }
    if (scenes != 1 || pictures != 1 || !without_hud || SizeOf(*without_hud) != picture_size) {
        return {};
    }

    constexpr auto Compute = vk::PipelineStageFlagBits2::eComputeShader;
    for (auto* image : {&picture, without_hud}) {
        runtime.Transit(image, vk::ImageLayout::eShaderReadOnlyOptimal, Compute,
                        vk::AccessFlagBits2::eShaderRead);
    }
    runtime.FlushBarriers();
    scheduler.EndRendering();
    const auto cmdbuf = scheduler.CommandBuffer();
    const auto barrier = [&](vk::ImageLayout old_layout, vk::ImageLayout new_layout,
                             vk::PipelineStageFlags2 source, vk::AccessFlags2 source_access,
                             vk::PipelineStageFlags2 target, vk::AccessFlags2 target_access) {
        const vk::ImageMemoryBarrier2 image_barrier{
            .srcStageMask = source,
            .srcAccessMask = source_access,
            .dstStageMask = target,
            .dstAccessMask = target_access,
            .oldLayout = old_layout,
            .newLayout = new_layout,
            .image = result.image,
            .subresourceRange = ColorRange,
        };
        cmdbuf.pipelineBarrier2(vk::DependencyInfo{
            .imageMemoryBarrierCount = 1,
            .pImageMemoryBarriers = &image_barrier,
        });
    };
    barrier(vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral,
            vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderRead, Compute,
            vk::AccessFlagBits2::eShaderWrite);

    // The library records to the same command buffer.
    CommandThread::Drain();
    ffxConfigureDescFrameGeneration configure{};
    configure.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
    configure.frameGenerationEnabled = true;
    configure.HUDLessColor =
        FidelityFx::Resource(without_hud->GetImage(), PictureFormat, picture_size,
                             FFX_API_RESOURCE_STATE_COMPUTE_READ);
    // The frames are shown by the presenter.
    configure.flags = FFX_FRAMEGENERATION_FLAG_NO_SWAPCHAIN_CONTEXT_NOTIFY;
    configure.frameID = frame_id;
    auto error = FidelityFx::Get()->Configure(&context, &configure.header);

    if (error == FFX_API_RETURN_OK) {
        ffxDispatchDescFrameGeneration dispatch{};
        dispatch.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION;
        dispatch.commandList = static_cast<VkCommandBuffer>(cmdbuf);
        dispatch.presentColor = FidelityFx::Resource(
            picture.GetImage(), unorm_format, picture_size, FFX_API_RESOURCE_STATE_COMPUTE_READ);
        dispatch.outputs[0] = FidelityFx::Resource(result.image, PictureFormat, picture_size,
                                                   FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        dispatch.numGeneratedFrames = 1;
        dispatch.reset = !was_continuous || !scene_has_history;
        dispatch.backbufferTransferFunction = FFX_API_BACKBUFFER_TRANSFER_FUNCTION_SRGB;
        dispatch.minMaxLuminance[1] = 200.0f;
        dispatch.frameID = frame_id;
        error = FidelityFx::Get()->Dispatch(&context, &dispatch.header);
    }
    if (error != FFX_API_RETURN_OK) {
        LOG_ERROR(Render_Vulkan, "FSR frame generation failed: {}", error);
        has_failed = true;
        return {};
    }
    barrier(vk::ImageLayout::eGeneral, vk::ImageLayout::eShaderReadOnlyOptimal, Compute,
            vk::AccessFlagBits2::eShaderWrite,
            vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eTransfer,
            vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eTransferRead);
    scheduler.GetDynamicState().Invalidate();

    ++frame_id;
    is_continuous = true;
    // There is nothing between two unrelated pictures.
    return was_continuous && scene_has_history ? *result_view : vk::ImageView{};
}

} // namespace Deformers
