// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <memory>
#include <string>
#include <vector>
#include "common/types.h"
#include "deformers/frame_generator.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/texture_cache/image.h"

namespace Vulkan {
class Instance;
class Runtime;
class Scheduler;
} // namespace Vulkan

namespace Deformers {

/// Images of the temporal filter of the game, which the upscaler takes the place of.
struct SceneImages {
    VideoCore::Image* color;
    VideoCore::Image* motion; // from the previous frame, in 1/1024 pixels
    VideoCore::Image* output;
    u64 view;         // tells the players of a split screen apart
    bool has_history; // false when the camera jumps
    VAddr view_constants;
};

/// End of the constants that the game keeps for each view. The passes before the upscaler use them
/// for the size of the scene, and the effects that follow use the same data.
struct ViewSize {
    static constexpr u32 Offset = 0x320;

    std::array<float, 2> size;
    std::array<float, 2> texel;
    std::array<float, 2> image_part; // that the view covers
};

/// Creates the full image from a smaller scene with DLSS or FSR.
class Upscaler {
public:
    explicit Upscaler(const Vulkan::Instance& instance, Vulkan::Scheduler& scheduler,
                      Vulkan::Runtime& runtime, VideoCore::TextureCache& texture_cache);
    ~Upscaler();

    /// Vulkan extensions that the upscaler needs.
    static std::vector<std::string> InstanceExtensions();
    static std::vector<std::string> DeviceExtensions(vk::Instance instance,
                                                     vk::PhysicalDevice physical_device);

    /// Enlarges an effect that the game draws on the finished image, like the distortion of a
    /// shield. Returns false for the other targets.
    bool AdjustEffectViewport(vk::Viewport& viewport, vk::Rect2D& scissor,
                              const VideoCore::Image& target) const;

    /// Moves the picture by a part of a pixel, different in each frame, to collect detail.
    /// Copies of the depth stay in place.
    void AdjustViewport(vk::Viewport& viewport, vk::Rect2D& scissor, VideoCore::Image& depth,
                        bool writes_depth, bool is_copy);

    /// Returns false if the temporal filter of the game has to run.
    bool Upscale(const SceneImages& images);

    /// Enlarges the first frame of a view, for which the game uses another filter that neither
    /// knows the frame before nor the motion.
    bool UpscaleFirstFrame(VideoCore::Image& color, VideoCore::Image& output);

    /// Whether the effects after the first frame of a view still need its new size.
    bool NeedsViewConstants() const {
        return first_frame_size.width != 0;
    }
    void SetViewConstants(VAddr view_constants);

    /// Has to be called at the end of each frame.
    void EndFrame() {
        ++frame;
    }

    /// Null if no frames are generated.
    FrameGenerator* Generator() const {
        return generator.get();
    }

private:
    struct View;

#ifdef DEFORMERS_DLSS
    bool StartDlss();
#endif
    bool CreateDlss(View& view);
    bool EvaluateDlss(View& view, const SceneImages& images, VideoCore::Image& depth_image);
    bool CreateFsr(View& view);
    bool EvaluateFsr(View& view, const SceneImages& images, VideoCore::Image& depth_image);

    View* FindView(const SceneImages& images, vk::Extent2D scene, vk::Extent2D output);
    View* CreateView(u64 key, vk::Extent2D scene, vk::Extent2D output);
    void NextJitter(View* evaluated_view);
    std::vector<VideoCore::Image*> TakeDepthImages();
    vk::Extent2D FindOutputSize(vk::Extent2D scene, vk::Extent2D full) const;
    void SetViewSize(VAddr view_constants, vk::Extent2D output, vk::Extent2D full);
    void RunMotionShader(vk::Pipeline pipeline, VideoCore::Image& motion,
                         vk::ImageView target_view, vk::Extent2D scene, vk::Extent2D output);
    void ConvertMotion(VideoCore::Image& motion);
    FfxApiResource MotionPixels() const;
    void UpscaleMotion(VideoCore::Image& motion, vk::Extent2D scene, vk::Extent2D output);
    void UpscaleDepth(VideoCore::Image& depth, vk::Extent2D scene, vk::Extent2D output);
    void PrepareScratch(VideoCore::UniqueImage& scratch, const VideoCore::Image& like);

    const Vulkan::Instance& instance;
    Vulkan::Scheduler& scheduler;
    Vulkan::Runtime& runtime;
    VideoCore::TextureCache& texture_cache;
    bool ready{};
    std::unique_ptr<FrameGenerator> generator;

    std::vector<std::unique_ptr<View>> views;
    u64 evaluations{};
    u64 frame{1};
    float jitter_x{};
    float jitter_y{};

    // The image created last.
    VAddr finished_image{};
    vk::Extent2D finished_scene{};
    vk::Extent2D finished_output{};
    vk::Extent2D first_frame_size{}; // of the whole image

    // Of the images that scenes are drawn to. Those of a split screen are smaller.
    vk::Extent2D target_size{};
    // Of the scene drawn at the moment.
    vk::Extent2D scene_size{};
    std::vector<VideoCore::ImageReference> depth_images;

    VideoCore::UniqueImage scratch_motion;
    VideoCore::UniqueImage scratch_depth;
    vk::UniqueImageView scratch_motion_view;
    VideoCore::UniqueImage motion_pixels;
    vk::UniqueImageView motion_pixels_view;
    vk::UniqueDescriptorSetLayout motion_set_layout;
    vk::UniquePipelineLayout motion_layout;
    vk::UniquePipeline motion_pipeline;
    vk::UniquePipeline pixels_pipeline;
};

} // namespace Deformers
