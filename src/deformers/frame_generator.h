// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <chrono>
#include "common/types.h"
#include "deformers/fidelity_fx.h"
#include "video_core/texture_cache/image.h"

namespace Vulkan {
class Runtime;
class Scheduler;
} // namespace Vulkan

namespace VideoCore {
class TextureCache;
} // namespace VideoCore

namespace Deformers {

/// The start of the view constants of the game. Its vectors are rows.
struct Camera {
    std::array<float, 4> position;
    std::array<float, 4> left;
    std::array<float, 4> up;
    std::array<float, 4> forward;
    std::array<std::array<float, 4>, 4> projection;
    std::array<float, 0x280 / 4> other_matrices;
    float near_plane;
    float far_plane;

    float VerticalFieldOfView() const;
};
static_assert(offsetof(Camera, near_plane) == 0x300);

/// Creates a picture between the last two of the game with FSR.
class FrameGenerator {
public:
    /// The scene of a frame, as an upscaler gets it.
    struct Scene {
        FfxApiResource depth;
        FfxApiResource motion; // in pixels
        vk::Extent2D size;
        std::array<float, 2> jitter;
        const Camera* camera;
        bool has_history; // false when the camera jumps
    };

    explicit FrameGenerator(const Vulkan::Instance& instance, Vulkan::Scheduler& scheduler,
                            Vulkan::Runtime& runtime, VideoCore::TextureCache& texture_cache);
    ~FrameGenerator();

    /// Has to be called before the depth and motion of the frame change.
    void AddScene(const Scene& scene);

    /// Takes note of the picture that the game is about to draw its menus and texts on.
    void SetPictureWithoutHud(const VideoCore::Image& image);

    /// Creates the picture before the finished one of this frame. The format is the one that the
    /// picture is shown with. Returns a view of the result, with sRGB colors, or null if there is
    /// none.
    vk::ImageView Generate(VideoCore::Image& picture, vk::Format format);

    /// The picture made last, for sampling.
    vk::Image Result() const {
        return result.image;
    }

private:
    bool Create(vk::Extent2D size);

    const Vulkan::Instance& instance;
    Vulkan::Scheduler& scheduler;
    Vulkan::Runtime& runtime;
    VideoCore::TextureCache& texture_cache;

    bool has_failed{};
    ffxContext context{};
    vk::Extent2D picture_size{};
    VideoCore::UniqueImage result;
    vk::UniqueImageView result_view;

    u64 frame_id{1};
    u32 num_scenes{};
    bool is_continuous{};     // the frame before went through all steps
    bool scene_has_history{};
    VideoCore::ImageReference picture_without_hud{};
    u32 num_pictures{};
    std::chrono::steady_clock::time_point last_time{};
};

} // namespace Deformers
