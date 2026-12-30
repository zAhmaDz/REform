// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <chrono>
#include <cmath>
#include <span>

#include "common/logging/log.h"
#include "common/path_util.h"
#include "deformers/fidelity_fx.h"
#include "deformers/port_settings.h"
#include "deformers/command_thread.h"
#include "deformers/upscaler.h"
#include "video_core/host_shaders/motion_pixels_comp.h"
#include "video_core/host_shaders/upscale_motion_comp.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/texture_cache.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"

#ifdef DEFORMERS_DLSS
#include <windows.h>
#include <nvsdk_ngx_helpers_vk.h>
#include <nvsdk_ngx_vk.h>
#endif

namespace Deformers {

namespace {

constexpr vk::Format MotionPixelsFormat = vk::Format::eR16G16Sfloat;

constexpr vk::ImageSubresourceRange ColorRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};

/// A sequence of positions that covers a pixel evenly.
float Halton(u32 index, u32 base) {
    float fraction = 1.0f;
    float result = 0.0f;
    for (; index > 0; index /= base) {
        fraction /= base;
        result += fraction * (index % base);
    }
    return result;
}

vk::Extent2D SizeOf(const VideoCore::Image& image) {
    return {image.info.size.width, image.info.size.height};
}

FfxApiResource DepthResource(VideoCore::Image& depth) {
    return FidelityFx::Resource(depth.GetImage(), depth.info.pixel_format, SizeOf(depth),
                                FFX_API_RESOURCE_STATE_COMPUTE_READ, true);
}

bool IsFsr() {
    return Settings().upscaler == "fsr";
}

#ifdef DEFORMERS_DLSS
constexpr const char* ProjectId = "6f0d2f1e-3b7c-4b0e-9c55-4a1d7be0d3a2";

/// The description of this program that DLSS asks for.
struct Description {
    std::wstring folder = std::filesystem::path{Common::FS::GetUserPath(
                              Common::FS::PathType::CacheDir)}.wstring();
    std::wstring program = std::filesystem::absolute(std::filesystem::current_path()).wstring();
    std::array<const wchar_t*, 1> paths{program.c_str()};
    NVSDK_NGX_FeatureCommonInfo common{.PathListInfo{paths.data(), 1}};
    NVSDK_NGX_FeatureDiscoveryInfo discovery{
        .SDKVersion = NVSDK_NGX_Version_API,
        .FeatureID = NVSDK_NGX_Feature_SuperSampling,
        .Identifier{
            .IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id,
            .v{.ProjectDesc{ProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.0"}},
        },
        .ApplicationDataPath = folder.c_str(),
        .FeatureInfo = &common,
    };
};

std::vector<std::string> ExtensionNames(NVSDK_NGX_Result result, u32 count,
                                        const VkExtensionProperties* properties) {
    std::vector<std::string> names;
    if (NVSDK_NGX_FAILED(result)) {
        LOG_ERROR(Render_Vulkan, "DLSS is not supported: {:#x}", u32(result));
        return names;
    }
    for (const auto& extension : std::span{properties, count}) {
        names.emplace_back(extension.extensionName);
    }
    return names;
}

NVSDK_NGX_Resource_VK Resource(VideoCore::Image& image, bool is_output) {
    VideoCore::ImageViewInfo view_info;
    view_info.format = image.info.pixel_format;
    view_info.is_storage = is_output;
    const auto range = vk::ImageSubresourceRange{
        image.info.props.is_depth ? vk::ImageAspectFlagBits::eDepth
                                  : vk::ImageAspectFlagBits::eColor,
        0, 1, 0, 1};
    return NVSDK_NGX_Create_ImageView_Resource_VK(
        *image.FindView(view_info).image_view, image.GetImage(), range,
        static_cast<VkFormat>(image.info.pixel_format), image.info.size.width,
        image.info.size.height, is_output);
}
#endif

} // namespace

struct Upscaler::View {
    u64 key;
    vk::Extent2D scene;
    vk::Extent2D output;
    u32 frame = 0;
    u64 last_use = 0;
    u64 last_frame = 0;
    bool is_new = true;
    std::chrono::steady_clock::time_point last_time = std::chrono::steady_clock::now();
    ffxContext fsr = nullptr;
#ifdef DEFORMERS_DLSS
    NVSDK_NGX_Parameter* parameters = nullptr;
    NVSDK_NGX_Handle* handle = nullptr;
#endif

    ~View() {
        if (fsr) {
            FidelityFx::Get()->DestroyContext(&fsr, nullptr);
        }
#ifdef DEFORMERS_DLSS
        if (handle) {
            NVSDK_NGX_VULKAN_ReleaseFeature(handle);
        }
        if (parameters) {
            NVSDK_NGX_VULKAN_DestroyParameters(parameters);
        }
#endif
    }
};

std::vector<std::string> Upscaler::InstanceExtensions() {
#ifdef DEFORMERS_DLSS
    if (Settings().upscaler == "dlss") {
        // The overlay of RivaTuner crashes when the extensions of DLSS are used. This is its
        // documented switch, and only affects this program.
        SetEnvironmentVariableA("DISABLE_RTSS_LAYER", "1");
        const Description description;
        u32 count = 0;
        VkExtensionProperties* properties = nullptr;
        const auto result = NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements(
            &description.discovery, &count, &properties);
        return ExtensionNames(result, count, properties);
    }
#endif
    return {};
}

std::vector<std::string> Upscaler::DeviceExtensions(vk::Instance instance,
                                                    vk::PhysicalDevice physical_device) {
#ifdef DEFORMERS_DLSS
    if (Settings().upscaler == "dlss") {
        const Description description;
        u32 count = 0;
        VkExtensionProperties* properties = nullptr;
        const auto result = NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements(
            instance, physical_device, &description.discovery, &count, &properties);
        return ExtensionNames(result, count, properties);
    }
#endif
    return {};
}

Upscaler::Upscaler(const Vulkan::Instance& instance_, Vulkan::Scheduler& scheduler_,
                   Vulkan::Runtime& runtime_, VideoCore::TextureCache& texture_cache_)
    : instance{instance_}, scheduler{scheduler_}, runtime{runtime_}, texture_cache{texture_cache_},
      scratch_motion{instance.GetDevice(), instance.GetAllocator()},
      scratch_depth{instance.GetDevice(), instance.GetAllocator()},
      motion_pixels{instance.GetDevice(), instance.GetAllocator()} {
    target_size = vk::Extent2D{Settings().render_width, Settings().render_height};
    if (IsFsr()) {
        ready = FidelityFx::Get() != nullptr;
    }
#ifdef DEFORMERS_DLSS
    if (!IsFsr()) {
        ready = StartDlss();
    }
#endif
    if (!ready) {
        DisableUpscaler();
        return;
    }

    const auto device = instance.GetDevice();
    const std::array bindings{
        vk::DescriptorSetLayoutBinding{
            .binding = 0,
            .descriptorType = vk::DescriptorType::eSampledImage,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eCompute,
        },
        vk::DescriptorSetLayoutBinding{
            .binding = 1,
            .descriptorType = vk::DescriptorType::eStorageImage,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eCompute,
        },
    };
    motion_set_layout = Vulkan::Check(device.createDescriptorSetLayoutUnique({
        .flags = vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptor,
        .bindingCount = static_cast<u32>(bindings.size()),
        .pBindings = bindings.data(),
    }));
    const vk::PushConstantRange constants{
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .size = 4 * sizeof(u32),
    };
    motion_layout = Vulkan::Check(device.createPipelineLayoutUnique({
        .setLayoutCount = 1,
        .pSetLayouts = &*motion_set_layout,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &constants,
    }));
    const auto create_pipeline = [&](std::span<const u32> code) {
        const auto module = Vulkan::CompileSPV(code, device);
        auto pipeline = Vulkan::Check(device.createComputePipelineUnique(
            {}, {
                    .stage{
                        .stage = vk::ShaderStageFlagBits::eCompute,
                        .module = module,
                        .pName = "main",
                    },
                    .layout = *motion_layout,
                }));
        device.destroyShaderModule(module);
        return pipeline;
    };
    motion_pipeline = create_pipeline(UPSCALE_MOTION_COMP);
    pixels_pipeline = create_pipeline(MOTION_PIXELS_COMP);

    if (Settings().GeneratesFrames() && FidelityFx::Get()) {
        generator = std::make_unique<FrameGenerator>(instance, scheduler, runtime, texture_cache);
    }
}

#ifdef DEFORMERS_DLSS
bool Upscaler::StartDlss() {
    const Description description;
    const auto result = NVSDK_NGX_VULKAN_Init_with_ProjectID(
        ProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.0", description.folder.c_str(),
        instance.GetInstance(), instance.GetPhysicalDevice(), instance.GetDevice(),
        VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr,
        VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr, &description.common);
    NVSDK_NGX_Parameter* capabilities = nullptr;
    int available = 0;
    if (NVSDK_NGX_SUCCEED(result) &&
        NVSDK_NGX_SUCCEED(NVSDK_NGX_VULKAN_GetCapabilityParameters(&capabilities))) {
        capabilities->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &available);
        NVSDK_NGX_VULKAN_DestroyParameters(capabilities);
    }
    if (!available) {
        LOG_ERROR(Render_Vulkan, "DLSS is not available: {:#x}", u32(result));
    }
    return available != 0;
}
#endif

Upscaler::~Upscaler() {
    views.clear();
#ifdef DEFORMERS_DLSS
    if (!IsFsr()) {
        NVSDK_NGX_VULKAN_Shutdown1(instance.GetDevice());
    }
#endif
}

bool Upscaler::AdjustEffectViewport(vk::Viewport& viewport, vk::Rect2D& scissor,
                                    const VideoCore::Image& target) const {
    if (!ready || finished_image == 0 || target.info.guest_address != finished_image) {
        return false;
    }
    // Some passes are a pixel smaller than the others.
    if (std::abs(viewport.width - finished_scene.width) > 2.0f ||
        std::abs(std::abs(viewport.height) - finished_scene.height) > 2.0f) {
        return true;
    }
    const float scale_x = static_cast<float>(finished_output.width) / viewport.width;
    const float scale_y = static_cast<float>(finished_output.height) / std::abs(viewport.height);
    viewport.x *= scale_x;
    viewport.width *= scale_x;
    viewport.y *= scale_y;
    viewport.height *= scale_y;
    const auto scale = [](s32 value, float factor) {
        return static_cast<s32>(std::ceil(value * factor));
    };
    scissor.offset = vk::Offset2D{scale(scissor.offset.x, scale_x),
                                  scale(scissor.offset.y, scale_y)};
    scissor.extent = vk::Extent2D{static_cast<u32>(scale(scissor.extent.width, scale_x)),
                                  static_cast<u32>(scale(scissor.extent.height, scale_y))};
    return true;
}

void Upscaler::AdjustViewport(vk::Viewport& viewport, vk::Rect2D& scissor, VideoCore::Image& depth,
                              bool writes_depth, bool is_copy) {
    const u32 width = depth.info.size.width;
    const u32 height = depth.info.size.height;
    const bool is_scene = width == target_size.width && height == target_size.height;
    // Some effects are drawn with half the resolution.
    const bool is_half =
        width * 2 == target_size.width && height * 2 == target_size.height;
    if (!ready || (!is_scene && !is_half)) {
        return;
    }
    // Some passes are a pixel smaller than the others.
    const auto round_up = [](float size) {
        return static_cast<float>((static_cast<u32>(std::lround(size)) + 1) & ~1u);
    };
    viewport.width = round_up(viewport.width);
    const float full_height = round_up(std::abs(viewport.height));
    if (viewport.height < 0.0f) {
        viewport.y += full_height + viewport.height;
        viewport.height = -full_height;
    } else {
        viewport.height = full_height;
    }
    scissor.extent.width = (scissor.extent.width + 1) & ~1u;
    scissor.extent.height = (scissor.extent.height + 1) & ~1u;

    if (is_scene && writes_depth) {
        scene_size = vk::Extent2D{static_cast<u32>(viewport.width), static_cast<u32>(full_height)};
    }
    if (is_scene) {
        const auto reference = texture_cache.GetReference(depth);
        if (!std::ranges::contains(depth_images, reference)) {
            depth_images.push_back(reference);
        }
    }
    if (is_copy) {
        return;
    }
    viewport.x += is_half ? jitter_x / 2.0f : jitter_x;
    viewport.y += is_half ? jitter_y / 2.0f : jitter_y;
}

Upscaler::View* Upscaler::FindView(const SceneImages& images, vk::Extent2D scene,
                                   vk::Extent2D output) {
    const auto has_size = [&](const View& view) {
        return view.scene == scene && view.output == output;
    };
    if (const auto it = std::ranges::find_if(
            views, [&](const auto& view) { return view->key == images.view && has_size(*view); });
        it != views.end()) {
        return it->get();
    }

    // Views come and go, like the replay in the corner. Starting over with the data of one that is
    // no longer shown is much faster than creating it.
    for (auto& view : views) {
        if (has_size(*view) && view->last_frame != frame) {
            view->key = images.view;
            view->is_new = true;
            return view.get();
        }
    }

    constexpr size_t MaxViews = 8;
    if (views.size() >= MaxViews) {
        const auto oldest =
            std::ranges::min_element(views, {}, [](const auto& view) { return view->last_use; });
        // The GPU may still use its data.
        scheduler.DeferOperation([old_view = std::move(*oldest)]() mutable { old_view.reset(); });
        views.erase(oldest);
    }

    auto* view = CreateView(images.view, scene, output);
    const auto full = SizeOf(*images.output);
    const bool is_split = full.width != Settings().render_width;
    if (view && output == full && !is_split) {
        // Creating a view takes long enough to be noticed when the replay appears during a match,
        // so do it now.
        const auto replay_size = [](u32 size, float part) {
            const auto scaled = std::ceil(size * part * Settings().SceneScale());
            return (static_cast<u32>(scaled) + 1) & ~1u;
        };
        const vk::Extent2D replay{replay_size(full.width, 0.33f),
                                  replay_size(full.height, 59.0f / 180.0f)};
        const auto has_replay = [&](const auto& other) { return other->scene == replay; };
        if (std::ranges::none_of(views, has_replay)) {
            CreateView(0, replay, FindOutputSize(replay, full));
        }
    }
    return view;
}

Upscaler::View* Upscaler::CreateView(u64 key, vk::Extent2D scene, vk::Extent2D output) {
    auto view = std::make_unique<View>();
    view->key = key;
    view->scene = scene;
    view->output = output;
    if (!(IsFsr() ? CreateFsr(*view) : CreateDlss(*view))) {
        ready = false;
        return nullptr;
    }
    LOG_INFO(Render_Vulkan, "{} from {}x{} to {}x{}", IsFsr() ? "FSR" : "DLSS", scene.width,
             scene.height, output.width, output.height);
    return views.emplace_back(std::move(view)).get();
}

std::vector<VideoCore::Image*> Upscaler::TakeDepthImages() {
    std::vector<VideoCore::Image*> images;
    for (const auto& reference : std::exchange(depth_images, {})) {
        if (auto* image = texture_cache.FindImage(reference)) {
            images.push_back(image);
        }
    }
    return images;
}

vk::Extent2D Upscaler::FindOutputSize(vk::Extent2D scene, vk::Extent2D full) const {
    // Find out which part of the image belongs to the view. It is a half in split screen, and
    // about a third for the replay in the corner. The game rounds the size of the scene down.
    const float scale = Settings().SceneScale();
    const auto find_size = [scale](u32 scene, u32 size) {
        const u32 view_size = static_cast<u32>((scene + 0.99f) / scale);
        for (const u32 usual_size : {size, size / 2}) {
            if (std::abs(static_cast<s32>(view_size - usual_size)) <= 3) {
                return usual_size;
            }
        }
        return std::min(view_size, size);
    };
    return {find_size(scene.width, full.width), find_size(scene.height, full.height)};
}

bool Upscaler::Upscale(const SceneImages& images) {
    target_size = SizeOf(*images.output);
    const auto depths = TakeDepthImages();
    if (!ready || depths.empty() || scene_size.width == 0) {
        return false;
    }
    const auto output = FindOutputSize(scene_size, SizeOf(*images.output));

    ++evaluations;
    View* view = FindView(images, scene_size, output);
    if (!view) {
        return false;
    }
    view->last_use = evaluations;
    view->last_frame = frame;

    constexpr auto Compute = vk::PipelineStageFlagBits2::eComputeShader;
    constexpr auto Read = vk::AccessFlagBits2::eShaderRead;
    for (auto* image : {images.color, images.motion, depths.front()}) {
        runtime.Transit(image, vk::ImageLayout::eShaderReadOnlyOptimal, Compute, Read);
    }
    runtime.Transit(images.output, vk::ImageLayout::eGeneral, Compute,
                    vk::AccessFlagBits2::eShaderWrite);
    runtime.FlushBarriers();

    const bool needs_pixels = IsFsr() || generator;
    if (needs_pixels) {
        ConvertMotion(*images.motion);
    }
    if (generator) {
        generator->AddScene({
            .depth = DepthResource(*depths.front()),
            .motion = MotionPixels(),
            .size = scene_size,
            .jitter{jitter_x, jitter_y},
            .camera = reinterpret_cast<const Camera*>(images.view_constants),
            .has_history = images.has_history,
        });
    }

    if (!(IsFsr() ? EvaluateFsr(*view, images, *depths.front())
                  : EvaluateDlss(*view, images, *depths.front()))) {
        ready = false;
    }
    view->is_new = false;

    first_frame_size = vk::Extent2D{};
    finished_image = images.output->info.guest_address;
    finished_scene = scene_size;
    finished_output = output;

    // The effects that follow use the motion and depth with the size of the full image.
    if (scene_size != output) {
        SetViewSize(images.view_constants, output, SizeOf(*images.output));
        UpscaleMotion(*images.motion, scene_size, output);
        for (auto* depth_image : depths) {
            UpscaleDepth(*depth_image, scene_size, output);
        }
    }
    scheduler.GetDynamicState().Invalidate();

    NextJitter(view);
    return true;
}

bool Upscaler::UpscaleFirstFrame(VideoCore::Image& color, VideoCore::Image& output_image) {
    target_size = SizeOf(output_image);
    const auto depths = TakeDepthImages();
    if (!ready || depths.empty() || scene_size.width == 0) {
        return false;
    }
    const auto output = FindOutputSize(scene_size, SizeOf(output_image));
    if (scene_size == output) {
        return false;
    }
    runtime.Transit(&color, vk::ImageLayout::eTransferSrcOptimal,
                    vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferRead);
    runtime.Transit(&output_image, vk::ImageLayout::eTransferDstOptimal,
                    vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite);
    runtime.FlushBarriers();
    constexpr vk::ImageSubresourceLayers layers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    const auto corner = [](vk::Extent2D size) {
        return vk::Offset3D{static_cast<s32>(size.width), static_cast<s32>(size.height), 1};
    };
    scheduler.CommandBuffer().blitImage(
        color.GetImage(), vk::ImageLayout::eTransferSrcOptimal, output_image.GetImage(),
        vk::ImageLayout::eTransferDstOptimal,
        vk::ImageBlit{
            .srcSubresource = layers,
            .srcOffsets = std::array{vk::Offset3D{}, corner(scene_size)},
            .dstSubresource = layers,
            .dstOffsets = std::array{vk::Offset3D{}, corner(output)},
        },
        vk::Filter::eLinear);

    finished_image = output_image.info.guest_address;
    finished_scene = scene_size;
    finished_output = output;
    first_frame_size = SizeOf(output_image);
    for (auto* depth_image : depths) {
        UpscaleDepth(*depth_image, scene_size, output);
    }
    return true;
}

void Upscaler::SetViewConstants(VAddr view_constants) {
    SetViewSize(view_constants, finished_output, std::exchange(first_frame_size, vk::Extent2D{}));
}

bool Upscaler::CreateDlss([[maybe_unused]] View& view) {
#ifdef DEFORMERS_DLSS
    if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_AllocateParameters(&view.parameters))) {
        return false;
    }
    // The newer models are made for RTX 40 cards and take twice as long on the ones before.
    for (const char* preset : {NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA,
                               NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality,
                               NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced,
                               NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance}) {
        view.parameters->Set(preset, u32(NVSDK_NGX_DLSS_Hint_Render_Preset_K));
    }
    const auto& mode = Settings().upscaler_mode;
    NVSDK_NGX_DLSS_Create_Params create{
        .Feature{
            .InWidth = view.scene.width,
            .InHeight = view.scene.height,
            .InTargetWidth = view.output.width,
            .InTargetHeight = view.output.height,
            .InPerfQualityValue = mode == "native"        ? NVSDK_NGX_PerfQuality_Value_DLAA
                                  : mode == "balanced"    ? NVSDK_NGX_PerfQuality_Value_Balanced
                                  : mode == "performance" ? NVSDK_NGX_PerfQuality_Value_MaxPerf
                                                          : NVSDK_NGX_PerfQuality_Value_MaxQuality,
        },
        .InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR |
                                NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
                                NVSDK_NGX_DLSS_Feature_Flags_AutoExposure,
    };
    CommandThread::Drain();
    const auto result =
        NGX_VULKAN_CREATE_DLSS_EXT1(instance.GetDevice(), scheduler.CommandBuffer(), 1, 1,
                                    &view.handle, view.parameters, &create);
    if (NVSDK_NGX_FAILED(result)) {
        LOG_ERROR(Render_Vulkan, "DLSS failed to start: {:#x}", u32(result));
        return false;
    }
    return true;
#else
    return false;
#endif
}

bool Upscaler::EvaluateDlss([[maybe_unused]] View& view, [[maybe_unused]] const SceneImages& images,
                            [[maybe_unused]] VideoCore::Image& depth_image) {
#ifdef DEFORMERS_DLSS
    auto color = Resource(*images.color, false);
    auto motion = Resource(*images.motion, false);
    auto depth = Resource(depth_image, false);
    auto result_image = Resource(*images.output, true);
    NVSDK_NGX_VK_DLSS_Eval_Params eval{
        .Feature{.pInColor = &color, .pInOutput = &result_image},
        .pInDepth = &depth,
        .pInMotionVectors = &motion,
        .InJitterOffsetX = jitter_x,
        .InJitterOffsetY = jitter_y,
        .InRenderSubrectDimensions{scene_size.width, scene_size.height},
        .InReset = view.is_new || !images.has_history,
        .InMVScaleX = -1024.0f,
        .InMVScaleY = -1024.0f,
    };
    CommandThread::Drain();
    const auto result = NGX_VULKAN_EVALUATE_DLSS_EXT(scheduler.CommandBuffer(), view.handle,
                                                     view.parameters, &eval);
    if (NVSDK_NGX_FAILED(result)) {
        LOG_ERROR(Render_Vulkan, "DLSS failed: {:#x}", u32(result));
        return false;
    }
    return true;
#else
    return false;
#endif
}

bool Upscaler::CreateFsr(View& view) {
    auto backend = FidelityFx::Backend(instance, scheduler);
    ffxCreateContextDescUpscale create{};
    create.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    create.header.pNext = &backend.header;
    create.flags = FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE | FFX_UPSCALE_ENABLE_AUTO_EXPOSURE;
    create.maxRenderSize = {view.scene.width, view.scene.height};
    create.maxUpscaleSize = {view.output.width, view.output.height};
    const auto result = FidelityFx::Get()->CreateContext(&view.fsr, &create.header, nullptr);
    if (result != FFX_API_RETURN_OK) {
        LOG_ERROR(Render_Vulkan, "FSR failed to start: {}", result);
        view.fsr = nullptr;
        return false;
    }
    return true;
}

bool Upscaler::EvaluateFsr(View& view, const SceneImages& images, VideoCore::Image& depth_image) {
    const auto now = std::chrono::steady_clock::now();
    const std::chrono::duration<float, std::milli> frame_time = now - view.last_time;
    view.last_time = now;

    ffxDispatchDescUpscale dispatch{};
    dispatch.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    dispatch.commandList = static_cast<VkCommandBuffer>(scheduler.CommandBuffer());
    dispatch.color =
        FidelityFx::Resource(images.color->GetImage(), images.color->info.pixel_format,
                             SizeOf(*images.color), FFX_API_RESOURCE_STATE_COMPUTE_READ);
    dispatch.depth = DepthResource(depth_image);
    dispatch.motionVectors = MotionPixels();
    dispatch.output =
        FidelityFx::Resource(images.output->GetImage(), images.output->info.pixel_format,
                             SizeOf(*images.output), FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
    dispatch.jitterOffset = {jitter_x, jitter_y};
    dispatch.motionVectorScale = {1.0f, 1.0f};
    dispatch.renderSize = {scene_size.width, scene_size.height};
    dispatch.upscaleSize = {view.output.width, view.output.height};
    dispatch.frameTimeDelta = std::clamp(frame_time.count(), 0.1f, 100.0f);
    dispatch.preExposure = 1.0f;
    dispatch.reset = view.is_new || !images.has_history;
    const auto& camera = *reinterpret_cast<const Camera*>(images.view_constants);
    dispatch.cameraNear = camera.near_plane;
    dispatch.cameraFar = camera.far_plane;
    dispatch.cameraFovAngleVertical = camera.VerticalFieldOfView();
    dispatch.viewSpaceToMetersFactor = 1.0f;
    CommandThread::Drain();
    const auto result = FidelityFx::Get()->Dispatch(&view.fsr, &dispatch.header);
    if (result != FFX_API_RETURN_OK) {
        LOG_ERROR(Render_Vulkan, "FSR failed: {}", result);
        return false;
    }
    return true;
}

void Upscaler::SetViewSize(VAddr view_constants, vk::Extent2D output,
                           vk::Extent2D full) {
    auto* view = reinterpret_cast<ViewSize*>(view_constants + ViewSize::Offset);
    if (std::abs(view->size[0] - finished_scene.width) > 2.0f ||
        std::abs(view->size[1] - finished_scene.height) > 2.0f) {
        LOG_ERROR(Render_Vulkan, "Unexpected view size {}x{} for a scene with {}x{}",
                  view->size[0], view->size[1], finished_scene.width, finished_scene.height);
        return;
    }
    const float width = static_cast<float>(output.width);
    const float height = static_cast<float>(output.height);
    *view = {
        .size{width, height},
        .texel{1.0f / width, 1.0f / height},
        .image_part{width / full.width, height / full.height},
    };
}

void Upscaler::NextJitter(View* evaluated_view) {
    // The views are always drawn in the same order, so the next one is the one that was drawn the
    // longest time ago, without those that are no longer shown.
    View* next_view = evaluated_view;
    for (const auto& view : views) {
        if (view->last_frame + 1 >= frame && view->last_use != 0 &&
            view->last_use < next_view->last_use) {
            next_view = view.get();
        }
    }
    View& next = *next_view;
    const float ratio = static_cast<float>(next.output.height) / next.scene.height;
    const u32 phases = static_cast<u32>(std::ceil(8.0f * ratio * ratio));
    next.frame = next.frame % phases + 1;
    jitter_x = Halton(next.frame, 2) - 0.5f;
    jitter_y = Halton(next.frame, 3) - 0.5f;
}

static vk::ImageMemoryBarrier2 ScratchBarrier(vk::Image image, vk::ImageAspectFlags aspect,
                                              vk::ImageLayout old_layout,
                                              vk::ImageLayout new_layout) {
    return {
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
        .oldLayout = old_layout,
        .newLayout = new_layout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange{aspect, 0, 1, 0, 1},
    };
}

void Upscaler::PrepareScratch(VideoCore::UniqueImage& scratch, const VideoCore::Image& like) {
    if (scratch) {
        return;
    }
    const bool is_depth = like.info.props.is_depth;
    scratch.Create({
        .imageType = vk::ImageType::e2D,
        .format = like.info.pixel_format,
        .extent{Settings().render_width, Settings().render_height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = vk::SampleCountFlagBits::e1,
        .usage = vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst |
                 (is_depth ? vk::ImageUsageFlagBits::eDepthStencilAttachment
                           : vk::ImageUsageFlagBits::eStorage),
    });
}

void Upscaler::RunMotionShader(vk::Pipeline pipeline, VideoCore::Image& motion,
                               vk::ImageView target_view, vk::Extent2D scene,
                               vk::Extent2D output) {
    const auto cmdbuf = scheduler.CommandBuffer();
    VideoCore::ImageViewInfo view_info;
    view_info.format = motion.info.pixel_format;
    const vk::DescriptorImageInfo source{
        .imageView = *motion.FindView(view_info).image_view,
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    const vk::DescriptorImageInfo target{
        .imageView = target_view,
        .imageLayout = vk::ImageLayout::eGeneral,
    };
    const std::array writes{
        vk::WriteDescriptorSet{
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eSampledImage,
            .pImageInfo = &source,
        },
        vk::WriteDescriptorSet{
            .dstBinding = 1,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eStorageImage,
            .pImageInfo = &target,
        },
    };
    const std::array<u32, 4> constants{scene.width, scene.height, output.width, output.height};
    cmdbuf.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline);
    cmdbuf.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute, *motion_layout, 0, writes);
    cmdbuf.pushConstants(*motion_layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(constants),
                         constants.data());
    cmdbuf.dispatch((output.width + 7) / 8, (output.height + 7) / 8, 1);
}

FfxApiResource Upscaler::MotionPixels() const {
    return FidelityFx::Resource(motion_pixels.image, MotionPixelsFormat,
                                {Settings().render_width, Settings().render_height},
                                FFX_API_RESOURCE_STATE_COMPUTE_READ);
}

void Upscaler::ConvertMotion(VideoCore::Image& motion) {
    if (!motion_pixels) {
        motion_pixels.Create({
            .imageType = vk::ImageType::e2D,
            .format = MotionPixelsFormat,
            .extent{Settings().render_width, Settings().render_height, 1},
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = vk::SampleCountFlagBits::e1,
            .usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled,
        });
        motion_pixels_view = Vulkan::Check(instance.GetDevice().createImageViewUnique({
            .image = motion_pixels.image,
            .viewType = vk::ImageViewType::e2D,
            .format = MotionPixelsFormat,
            .subresourceRange = ColorRange,
        }));
    }
    const auto cmdbuf = scheduler.CommandBuffer();
    const auto barrier = [&](vk::ImageLayout old_layout, vk::ImageLayout new_layout) {
        const auto image_barrier = ScratchBarrier(
            motion_pixels.image, vk::ImageAspectFlagBits::eColor, old_layout, new_layout);
        cmdbuf.pipelineBarrier2(vk::DependencyInfo{
            .imageMemoryBarrierCount = 1,
            .pImageMemoryBarriers = &image_barrier,
        });
    };
    barrier(vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral);
    RunMotionShader(*pixels_pipeline, motion, *motion_pixels_view, scene_size, scene_size);
    barrier(vk::ImageLayout::eGeneral, vk::ImageLayout::eShaderReadOnlyOptimal);
}

void Upscaler::UpscaleMotion(VideoCore::Image& motion, vk::Extent2D scene, vk::Extent2D output) {
    if (!scratch_motion) {
        PrepareScratch(scratch_motion, motion);
        scratch_motion_view = Vulkan::Check(instance.GetDevice().createImageViewUnique({
            .image = scratch_motion.image,
            .viewType = vk::ImageViewType::e2D,
            .format = motion.info.pixel_format,
            .subresourceRange = ColorRange,
        }));
    }
    const auto cmdbuf = scheduler.CommandBuffer();
    const auto barrier = [&](vk::ImageLayout old_layout, vk::ImageLayout new_layout) {
        const auto image_barrier = ScratchBarrier(
            scratch_motion.image, vk::ImageAspectFlagBits::eColor, old_layout, new_layout);
        cmdbuf.pipelineBarrier2(vk::DependencyInfo{
            .imageMemoryBarrierCount = 1,
            .pImageMemoryBarriers = &image_barrier,
        });
    };
    barrier(vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral);

    RunMotionShader(*motion_pipeline, motion, *scratch_motion_view, scene, output);

    barrier(vk::ImageLayout::eGeneral, vk::ImageLayout::eTransferSrcOptimal);
    runtime.Transit(&motion, vk::ImageLayout::eTransferDstOptimal,
                    vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite);
    runtime.FlushBarriers();
    constexpr vk::ImageSubresourceLayers layers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    cmdbuf.copyImage(scratch_motion.image, vk::ImageLayout::eTransferSrcOptimal, motion.GetImage(),
                     vk::ImageLayout::eTransferDstOptimal,
                     vk::ImageCopy{
                         .srcSubresource = layers,
                         .dstSubresource = layers,
                         .extent{output.width, output.height, 1},
                     });
}

void Upscaler::UpscaleDepth(VideoCore::Image& depth, vk::Extent2D scene, vk::Extent2D output) {
    PrepareScratch(scratch_depth, depth);
    const auto cmdbuf = scheduler.CommandBuffer();
    const auto barrier = [&](vk::ImageLayout old_layout, vk::ImageLayout new_layout) {
        const auto image_barrier = ScratchBarrier(
            scratch_depth.image, vk::ImageAspectFlagBits::eDepth, old_layout, new_layout);
        cmdbuf.pipelineBarrier2(vk::DependencyInfo{
            .imageMemoryBarrierCount = 1,
            .pImageMemoryBarriers = &image_barrier,
        });
    };
    constexpr vk::ImageSubresourceLayers layers{vk::ImageAspectFlagBits::eDepth, 0, 0, 1};
    runtime.Transit(&depth, vk::ImageLayout::eTransferSrcOptimal,
                    vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferRead);
    runtime.FlushBarriers();
    barrier(vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal);
    cmdbuf.copyImage(depth.GetImage(), vk::ImageLayout::eTransferSrcOptimal, scratch_depth.image,
                     vk::ImageLayout::eTransferDstOptimal,
                     vk::ImageCopy{
                         .srcSubresource = layers,
                         .dstSubresource = layers,
                         .extent{scene.width, scene.height, 1},
                     });
    barrier(vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eTransferSrcOptimal);
    runtime.Transit(&depth, vk::ImageLayout::eTransferDstOptimal,
                    vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite);
    runtime.FlushBarriers();
    vk::ImageBlit blit{.srcSubresource = layers, .dstSubresource = layers};
    blit.srcOffsets[1] = vk::Offset3D{s32(scene.width), s32(scene.height), 1};
    blit.dstOffsets[1] = vk::Offset3D{s32(output.width), s32(output.height), 1};
    cmdbuf.blitImage(scratch_depth.image, vk::ImageLayout::eTransferSrcOptimal, depth.GetImage(),
                     vk::ImageLayout::eTransferDstOptimal, blit, vk::Filter::eNearest);
}

} // namespace Deformers
