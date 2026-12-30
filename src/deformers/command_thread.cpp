// SPDX-FileCopyrightText: Copyright 2026 Deformers PC port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <atomic>
#include <cstring>
#include <new>
#include <thread>
#include <tuple>
#include <type_traits>
#include <immintrin.h>

#include "common/assert.h"
#include "common/logging/log.h"
#include "common/thread.h"
#include "common/types.h"
#include "deformers/command_thread.h"
#include "deformers/port_settings.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace Deformers::CommandThread {

namespace {

using Dispatcher = std::remove_reference_t<decltype(VULKAN_HPP_DEFAULT_DISPATCHER)>;

/// The functions of the driver.
Dispatcher real;

constexpr u64 QueueSize = 8 * 1024 * 1024;
constexpr u64 Alignment = 16;
/// The worker learns about new commands in groups, as sharing each one is slow.
constexpr u64 PublishInterval = 16 * 1024;
/// How often to look for new commands before sleeping, some fifty microseconds.
constexpr u32 SpinCount = 2000;

struct alignas(Alignment) Command {
    void (*run)(void* arguments); // null at the end of the queue's memory
    u64 size;                     // with this header
};

struct Queue {
    u8* data{}; // never freed, as the worker runs until the end

    // Of the thread that adds commands.
    alignas(64) u64 end{};
    u64 published{};
    u64 known_read{};

    alignas(64) std::atomic<u64> written{};
    alignas(64) std::atomic<u64> read{};
    alignas(64) std::atomic<bool> is_sleeping{};
};
Queue queue;

thread_local bool is_attached = false;

void Publish() {
    if (queue.published == queue.end) {
        return;
    }
    queue.published = queue.end;
    queue.written.store(queue.end, std::memory_order_seq_cst);
    if (queue.is_sleeping.load(std::memory_order_seq_cst)) {
        queue.written.notify_one();
    }
}

void WaitForRead(u64 position) {
    for (u32 i = 0; (queue.known_read = queue.read.load(std::memory_order_acquire)) < position;
         ++i) {
        if (i < 20000) {
            _mm_pause();
        } else {
            std::this_thread::yield();
        }
    }
}

u8* Add(void (*run)(void*), u64 size) {
    size = (sizeof(Command) + size + Alignment - 1) & ~(Alignment - 1);
    ASSERT(size < QueueSize / 4);
    if (queue.end - queue.published >= PublishInterval) {
        Publish();
    }
    const u64 left = QueueSize - queue.end % QueueSize;
    const u64 needed = left < size ? left + size : size;
    if (queue.end + needed - queue.known_read > QueueSize) {
        Publish();
        WaitForRead(queue.end + needed - QueueSize);
    }
    if (left < size) {
        // Commands are never split. The rest of the memory always has space for a header.
        new (queue.data + queue.end % QueueSize) Command{nullptr, left};
        queue.end += left;
    }
    u8* const place = queue.data + queue.end % QueueSize;
    new (place) Command{run, size};
    queue.end += size;
    return place + sizeof(Command);
}

void RunWorker() {
    Common::SetCurrentThreadName("Deformers:VulkanCommands");
    Common::SetCurrentThreadPriority(Common::ThreadPriority::High);
    u64 position = 0;
    while (true) {
        u64 written = queue.written.load(std::memory_order_acquire);
        for (u32 i = 0; written == position && i < SpinCount; ++i) {
            _mm_pause();
            written = queue.written.load(std::memory_order_acquire);
        }
        if (written == position) {
            queue.is_sleeping.store(true, std::memory_order_seq_cst);
            queue.written.wait(position, std::memory_order_seq_cst);
            queue.is_sleeping.store(false, std::memory_order_relaxed);
            continue;
        }
        while (position != written) {
            auto* const command = reinterpret_cast<Command*>(queue.data + position % QueueSize);
            if (command->run) {
                command->run(command + 1);
            }
            position += command->size;
        }
        queue.read.store(position, std::memory_order_release);
    }
}

/// Hands out the memory of a command for its arrays.
class Arrays {
public:
    explicit Arrays(u8* place_) : place{place_} {}

    template <typename T>
    static constexpr u64 Size(u64 count) {
        return (count * sizeof(T) + 7) & ~7ull;
    }

    template <typename T>
    T* Copy(const T* source, u64 count) {
        static_assert(std::is_trivially_copyable_v<T> && alignof(T) <= 8);
        if (!source || count == 0) {
            return nullptr;
        }
        T* const copy = reinterpret_cast<T*>(place);
        std::memcpy(copy, source, count * sizeof(T));
        place += Size<T>(count);
        return copy;
    }

private:
    u8* place;
};

template <typename T>
constexpr bool IsDataPointer = std::is_pointer_v<T> && std::is_const_v<std::remove_pointer_t<T>>;

/// Queues a function whose arguments can all be copied.
template <auto Member, typename... Args>
u8* AddCall(u64 extra, Args... args) {
    using Tuple = std::tuple<Args...>;
    static_assert(std::is_trivially_destructible_v<Tuple>);
    constexpr u64 TupleSize = (sizeof(Tuple) + Alignment - 1) & ~(Alignment - 1);
    u8* const place = Add(
        [](void* arguments) {
            std::apply([](Args... values) { (real.*Member)(values...); },
                       *static_cast<Tuple*>(arguments));
        },
        TupleSize + extra);
    new (place) Tuple{args...};
    return place + TupleSize;
}

template <auto Member, typename Function>
struct Stub;

template <auto Member, typename Result, typename... Args>
struct Stub<Member, Result(VKAPI_PTR*)(Args...)> {
    /// For commands without pointers to data.
    static Result VKAPI_CALL Values(Args... args) {
        static_assert(std::is_void_v<Result> && (!IsDataPointer<Args> && ...));
        if (!is_attached) {
            return (real.*Member)(args...);
        }
        AddCall<Member>(0, args...);
    }

    static Result VKAPI_CALL DrainFirst(Args... args) {
        if (is_attached) {
            Drain();
        }
        return (real.*Member)(args...);
    }
};

template <auto Member>
using StubOf = Stub<Member, std::remove_reference_t<decltype(real.*Member)>>;

/// The arguments follow the tuple in memory, so their address is known only after adding it.
/// Queues a call where Fill copies the arrays and makes the call's arguments.
template <typename Data, typename Fill>
void AddData(void (*run)(void*), u64 extra, Fill&& fill) {
    static_assert(std::is_trivially_destructible_v<Data>);
    constexpr u64 DataSize = (sizeof(Data) + Alignment - 1) & ~(Alignment - 1);
    u8* const place = Add(run, DataSize + extra);
    Arrays arrays{place + DataSize};
    fill(*new (place) Data{}, arrays);
}

void VKAPI_CALL PushConstants(VkCommandBuffer cmdbuf, VkPipelineLayout layout,
                              VkShaderStageFlags stages, u32 offset, u32 size, const void* values) {
    if (!is_attached) {
        return real.vkCmdPushConstants(cmdbuf, layout, stages, offset, size, values);
    }
    struct Data {
        VkCommandBuffer cmdbuf;
        VkPipelineLayout layout;
        VkShaderStageFlags stages;
        u32 offset;
        u32 size;
        const u8* values;
    };
    AddData<Data>(
        [](void* arguments) {
            const auto& d = *static_cast<Data*>(arguments);
            real.vkCmdPushConstants(d.cmdbuf, d.layout, d.stages, d.offset, d.size, d.values);
        },
        Arrays::Size<u8>(size), [&](Data& d, Arrays& arrays) {
            d = {cmdbuf, layout, stages, offset, size,
                 arrays.Copy(static_cast<const u8*>(values), size)};
        });
}

bool IsImageDescriptor(VkDescriptorType type) {
    switch (type) {
    case VK_DESCRIPTOR_TYPE_SAMPLER:
    case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
    case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
    case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
    case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
        return true;
    default:
        return false;
    }
}

bool IsTexelDescriptor(VkDescriptorType type) {
    return type == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER ||
           type == VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER;
}

u64 SizeOfWrites(u32 count, const VkWriteDescriptorSet* writes) {
    u64 size = Arrays::Size<VkWriteDescriptorSet>(count);
    for (u32 i = 0; i < count; ++i) {
        const auto& write = writes[i];
        size += IsImageDescriptor(write.descriptorType)
                    ? Arrays::Size<VkDescriptorImageInfo>(write.descriptorCount)
                : IsTexelDescriptor(write.descriptorType)
                    ? Arrays::Size<VkBufferView>(write.descriptorCount)
                    : Arrays::Size<VkDescriptorBufferInfo>(write.descriptorCount);
    }
    return size;
}

const VkWriteDescriptorSet* CopyWrites(Arrays& arrays, u32 count,
                                       const VkWriteDescriptorSet* writes) {
    auto* const copies = arrays.Copy(writes, count);
    for (u32 i = 0; i < count; ++i) {
        auto& write = copies[i];
        if (IsImageDescriptor(write.descriptorType)) {
            write.pImageInfo = arrays.Copy(write.pImageInfo, write.descriptorCount);
        } else if (IsTexelDescriptor(write.descriptorType)) {
            write.pTexelBufferView = arrays.Copy(write.pTexelBufferView, write.descriptorCount);
        } else {
            write.pBufferInfo = arrays.Copy(write.pBufferInfo, write.descriptorCount);
        }
    }
    return copies;
}

bool HasExtensions(u32 count, const VkWriteDescriptorSet* writes) {
    for (u32 i = 0; i < count; ++i) {
        if (writes[i].pNext) {
            return true;
        }
    }
    return false;
}

void VKAPI_CALL PushDescriptorSet(VkCommandBuffer cmdbuf, VkPipelineBindPoint bind_point,
                                  VkPipelineLayout layout, u32 set, u32 count,
                                  const VkWriteDescriptorSet* writes) {
    if (!is_attached || HasExtensions(count, writes)) {
        if (is_attached) {
            Drain();
        }
        return real.vkCmdPushDescriptorSetKHR(cmdbuf, bind_point, layout, set, count, writes);
    }
    struct Data {
        VkCommandBuffer cmdbuf;
        VkPipelineBindPoint bind_point;
        VkPipelineLayout layout;
        u32 set;
        u32 count;
        const VkWriteDescriptorSet* writes;
    };
    AddData<Data>(
        [](void* arguments) {
            const auto& d = *static_cast<Data*>(arguments);
            real.vkCmdPushDescriptorSetKHR(d.cmdbuf, d.bind_point, d.layout, d.set, d.count,
                                           d.writes);
        },
        SizeOfWrites(count, writes), [&](Data& d, Arrays& arrays) {
            d = {cmdbuf, bind_point, layout, set, count, CopyWrites(arrays, count, writes)};
        });
}

void VKAPI_CALL UpdateDescriptorSets(VkDevice device, u32 count, const VkWriteDescriptorSet* writes,
                                     u32 copy_count, const VkCopyDescriptorSet* copies) {
    if (!is_attached || copy_count != 0 || HasExtensions(count, writes)) {
        if (is_attached) {
            Drain();
        }
        return real.vkUpdateDescriptorSets(device, count, writes, copy_count, copies);
    }
    struct Data {
        VkDevice device;
        u32 count;
        const VkWriteDescriptorSet* writes;
    };
    AddData<Data>(
        [](void* arguments) {
            const auto& d = *static_cast<Data*>(arguments);
            real.vkUpdateDescriptorSets(d.device, d.count, d.writes, 0, nullptr);
        },
        SizeOfWrites(count, writes), [&](Data& d, Arrays& arrays) {
            d = {device, count, CopyWrites(arrays, count, writes)};
        });
}

void VKAPI_CALL BindDescriptorSets(VkCommandBuffer cmdbuf, VkPipelineBindPoint bind_point,
                                   VkPipelineLayout layout, u32 first, u32 count,
                                   const VkDescriptorSet* sets, u32 offset_count,
                                   const u32* offsets) {
    if (!is_attached) {
        return real.vkCmdBindDescriptorSets(cmdbuf, bind_point, layout, first, count, sets,
                                            offset_count, offsets);
    }
    struct Data {
        VkCommandBuffer cmdbuf;
        VkPipelineBindPoint bind_point;
        VkPipelineLayout layout;
        u32 first;
        u32 count;
        const VkDescriptorSet* sets;
        u32 offset_count;
        const u32* offsets;
    };
    AddData<Data>(
        [](void* arguments) {
            const auto& d = *static_cast<Data*>(arguments);
            real.vkCmdBindDescriptorSets(d.cmdbuf, d.bind_point, d.layout, d.first, d.count, d.sets,
                                         d.offset_count, d.offsets);
        },
        Arrays::Size<VkDescriptorSet>(count) + Arrays::Size<u32>(offset_count),
        [&](Data& d, Arrays& arrays) {
            const auto* const sets_copy = arrays.Copy(sets, count);
            d = {cmdbuf,    bind_point,   layout, first, count,
                 sets_copy, offset_count, arrays.Copy(offsets, offset_count)};
        });
}

void VKAPI_CALL PipelineBarrier(VkCommandBuffer cmdbuf, VkPipelineStageFlags source,
                                VkPipelineStageFlags target, VkDependencyFlags flags,
                                u32 memory_count, const VkMemoryBarrier* memory, u32 buffer_count,
                                const VkBufferMemoryBarrier* buffers, u32 image_count,
                                const VkImageMemoryBarrier* images) {
    if (!is_attached) {
        return real.vkCmdPipelineBarrier(cmdbuf, source, target, flags, memory_count, memory,
                                         buffer_count, buffers, image_count, images);
    }
    struct Data {
        VkCommandBuffer cmdbuf;
        VkPipelineStageFlags source;
        VkPipelineStageFlags target;
        VkDependencyFlags flags;
        u32 memory_count;
        u32 buffer_count;
        u32 image_count;
        const VkMemoryBarrier* memory;
        const VkBufferMemoryBarrier* buffers;
        const VkImageMemoryBarrier* images;
    };
    AddData<Data>(
        [](void* arguments) {
            const auto& d = *static_cast<Data*>(arguments);
            real.vkCmdPipelineBarrier(d.cmdbuf, d.source, d.target, d.flags, d.memory_count,
                                      d.memory, d.buffer_count, d.buffers, d.image_count, d.images);
        },
        Arrays::Size<VkMemoryBarrier>(memory_count) +
            Arrays::Size<VkBufferMemoryBarrier>(buffer_count) +
            Arrays::Size<VkImageMemoryBarrier>(image_count),
        [&](Data& d, Arrays& arrays) {
            d = {cmdbuf, source, target, flags, memory_count, buffer_count, image_count};
            d.memory = arrays.Copy(memory, memory_count);
            d.buffers = arrays.Copy(buffers, buffer_count);
            d.images = arrays.Copy(images, image_count);
        });
}

void VKAPI_CALL PipelineBarrier2(VkCommandBuffer cmdbuf, const VkDependencyInfo* info) {
    if (!is_attached || info->pNext) {
        if (is_attached) {
            Drain();
        }
        return real.vkCmdPipelineBarrier2(cmdbuf, info);
    }
    struct Data {
        VkCommandBuffer cmdbuf;
        VkDependencyInfo info;
    };
    AddData<Data>(
        [](void* arguments) {
            const auto& d = *static_cast<Data*>(arguments);
            real.vkCmdPipelineBarrier2(d.cmdbuf, &d.info);
        },
        Arrays::Size<VkMemoryBarrier2>(info->memoryBarrierCount) +
            Arrays::Size<VkBufferMemoryBarrier2>(info->bufferMemoryBarrierCount) +
            Arrays::Size<VkImageMemoryBarrier2>(info->imageMemoryBarrierCount),
        [&](Data& d, Arrays& arrays) {
            d = {cmdbuf, *info};
            d.info.pMemoryBarriers = arrays.Copy(info->pMemoryBarriers, info->memoryBarrierCount);
            d.info.pBufferMemoryBarriers =
                arrays.Copy(info->pBufferMemoryBarriers, info->bufferMemoryBarrierCount);
            d.info.pImageMemoryBarriers =
                arrays.Copy(info->pImageMemoryBarriers, info->imageMemoryBarrierCount);
        });
}

void VKAPI_CALL BeginRendering(VkCommandBuffer cmdbuf, const VkRenderingInfo* info) {
    bool has_extensions = info->pNext != nullptr;
    for (u32 i = 0; i < info->colorAttachmentCount; ++i) {
        has_extensions |= info->pColorAttachments[i].pNext != nullptr;
    }
    has_extensions |= info->pDepthAttachment && info->pDepthAttachment->pNext;
    has_extensions |= info->pStencilAttachment && info->pStencilAttachment->pNext;
    if (!is_attached || has_extensions) {
        if (is_attached) {
            Drain();
        }
        return real.vkCmdBeginRendering(cmdbuf, info);
    }
    struct Data {
        VkCommandBuffer cmdbuf;
        VkRenderingInfo info;
    };
    AddData<Data>(
        [](void* arguments) {
            const auto& d = *static_cast<Data*>(arguments);
            real.vkCmdBeginRendering(d.cmdbuf, &d.info);
        },
        Arrays::Size<VkRenderingAttachmentInfo>(info->colorAttachmentCount) +
            2 * Arrays::Size<VkRenderingAttachmentInfo>(1),
        [&](Data& d, Arrays& arrays) {
            d = {cmdbuf, *info};
            d.info.pColorAttachments =
                arrays.Copy(info->pColorAttachments, info->colorAttachmentCount);
            d.info.pDepthAttachment = arrays.Copy(info->pDepthAttachment, 1);
            d.info.pStencilAttachment = arrays.Copy(info->pStencilAttachment, 1);
        });
}

void VKAPI_CALL BindVertexBuffers2(VkCommandBuffer cmdbuf, u32 first, u32 count,
                                   const VkBuffer* buffers, const VkDeviceSize* offsets,
                                   const VkDeviceSize* sizes, const VkDeviceSize* strides) {
    if (!is_attached) {
        return real.vkCmdBindVertexBuffers2(cmdbuf, first, count, buffers, offsets, sizes, strides);
    }
    struct Data {
        VkCommandBuffer cmdbuf;
        u32 first;
        u32 count;
        const VkBuffer* buffers;
        const VkDeviceSize* offsets;
        const VkDeviceSize* sizes;
        const VkDeviceSize* strides;
    };
    AddData<Data>(
        [](void* arguments) {
            const auto& d = *static_cast<Data*>(arguments);
            real.vkCmdBindVertexBuffers2(d.cmdbuf, d.first, d.count, d.buffers, d.offsets, d.sizes,
                                         d.strides);
        },
        4 * Arrays::Size<VkDeviceSize>(count), [&](Data& d, Arrays& arrays) {
            d = {cmdbuf, first, count};
            d.buffers = arrays.Copy(buffers, count);
            d.offsets = arrays.Copy(offsets, count);
            d.sizes = arrays.Copy(sizes, count);
            d.strides = arrays.Copy(strides, count);
        });
}

void VKAPI_CALL BindVertexBuffers(VkCommandBuffer cmdbuf, u32 first, u32 count,
                                  const VkBuffer* buffers, const VkDeviceSize* offsets) {
    if (!is_attached) {
        return real.vkCmdBindVertexBuffers(cmdbuf, first, count, buffers, offsets);
    }
    struct Data {
        VkCommandBuffer cmdbuf;
        u32 first;
        u32 count;
        const VkBuffer* buffers;
        const VkDeviceSize* offsets;
    };
    AddData<Data>(
        [](void* arguments) {
            const auto& d = *static_cast<Data*>(arguments);
            real.vkCmdBindVertexBuffers(d.cmdbuf, d.first, d.count, d.buffers, d.offsets);
        },
        2 * Arrays::Size<VkDeviceSize>(count), [&](Data& d, Arrays& arrays) {
            d = {cmdbuf, first, count};
            d.buffers = arrays.Copy(buffers, count);
            d.offsets = arrays.Copy(offsets, count);
        });
}

void VKAPI_CALL SetVertexInput(VkCommandBuffer cmdbuf, u32 binding_count,
                               const VkVertexInputBindingDescription2EXT* bindings,
                               u32 attribute_count,
                               const VkVertexInputAttributeDescription2EXT* attributes) {
    if (!is_attached) {
        return real.vkCmdSetVertexInputEXT(cmdbuf, binding_count, bindings, attribute_count,
                                           attributes);
    }
    struct Data {
        VkCommandBuffer cmdbuf;
        u32 binding_count;
        u32 attribute_count;
        const VkVertexInputBindingDescription2EXT* bindings;
        const VkVertexInputAttributeDescription2EXT* attributes;
    };
    AddData<Data>(
        [](void* arguments) {
            const auto& d = *static_cast<Data*>(arguments);
            real.vkCmdSetVertexInputEXT(d.cmdbuf, d.binding_count, d.bindings, d.attribute_count,
                                        d.attributes);
        },
        Arrays::Size<VkVertexInputBindingDescription2EXT>(binding_count) +
            Arrays::Size<VkVertexInputAttributeDescription2EXT>(attribute_count),
        [&](Data& d, Arrays& arrays) {
            d = {cmdbuf, binding_count, attribute_count};
            d.bindings = arrays.Copy(bindings, binding_count);
            d.attributes = arrays.Copy(attributes, attribute_count);
        });
}

/// For (command buffer, first, count, values).
template <auto Member, typename T>
void VKAPI_CALL RangeOfValues(VkCommandBuffer cmdbuf, u32 first, u32 count, const T* values) {
    if (!is_attached) {
        return (real.*Member)(cmdbuf, first, count, values);
    }
    struct Data {
        VkCommandBuffer cmdbuf;
        u32 first;
        u32 count;
        const T* values;
    };
    AddData<Data>(
        [](void* arguments) {
            const auto& d = *static_cast<Data*>(arguments);
            (real.*Member)(d.cmdbuf, d.first, d.count, d.values);
        },
        Arrays::Size<T>(count), [&](Data& d, Arrays& arrays) {
            d = {cmdbuf, first, count, arrays.Copy(values, count)};
        });
}

/// For (command buffer, count, values).
template <auto Member, typename T>
void VKAPI_CALL CountOfValues(VkCommandBuffer cmdbuf, u32 count, const T* values) {
    if (!is_attached) {
        return (real.*Member)(cmdbuf, count, values);
    }
    struct Data {
        VkCommandBuffer cmdbuf;
        u32 count;
        const T* values;
    };
    AddData<Data>(
        [](void* arguments) {
            const auto& d = *static_cast<Data*>(arguments);
            (real.*Member)(d.cmdbuf, d.count, d.values);
        },
        Arrays::Size<T>(count), [&](Data& d, Arrays& arrays) {
            d = {cmdbuf, count, arrays.Copy(values, count)};
        });
}

void VKAPI_CALL SetBlendConstants(VkCommandBuffer cmdbuf, const float values[4]) {
    if (!is_attached) {
        return real.vkCmdSetBlendConstants(cmdbuf, values);
    }
    struct Data {
        VkCommandBuffer cmdbuf;
        float values[4];
    };
    AddData<Data>(
        [](void* arguments) {
            const auto& d = *static_cast<Data*>(arguments);
            real.vkCmdSetBlendConstants(d.cmdbuf, d.values);
        },
        0, [&](Data& d, Arrays&) {
            d.cmdbuf = cmdbuf;
            std::memcpy(d.values, values, sizeof(d.values));
        });
}

void VKAPI_CALL CopyBuffer(VkCommandBuffer cmdbuf, VkBuffer source, VkBuffer target, u32 count,
                           const VkBufferCopy* regions) {
    if (!is_attached) {
        return real.vkCmdCopyBuffer(cmdbuf, source, target, count, regions);
    }
    struct Data {
        VkCommandBuffer cmdbuf;
        VkBuffer source;
        VkBuffer target;
        u32 count;
        const VkBufferCopy* regions;
    };
    if (Arrays::Size<VkBufferCopy>(count) > QueueSize / 8) {
        Drain();
        return real.vkCmdCopyBuffer(cmdbuf, source, target, count, regions);
    }
    AddData<Data>(
        [](void* arguments) {
            const auto& d = *static_cast<Data*>(arguments);
            real.vkCmdCopyBuffer(d.cmdbuf, d.source, d.target, d.count, d.regions);
        },
        Arrays::Size<VkBufferCopy>(count), [&](Data& d, Arrays& arrays) {
            d = {cmdbuf, source, target, count, arrays.Copy(regions, count)};
        });
}

void VKAPI_CALL CopyBufferToImage(VkCommandBuffer cmdbuf, VkBuffer source, VkImage target,
                                  VkImageLayout layout, u32 count,
                                  const VkBufferImageCopy* regions) {
    if (!is_attached) {
        return real.vkCmdCopyBufferToImage(cmdbuf, source, target, layout, count, regions);
    }
    struct Data {
        VkCommandBuffer cmdbuf;
        VkBuffer source;
        VkImage target;
        VkImageLayout layout;
        u32 count;
        const VkBufferImageCopy* regions;
    };
    AddData<Data>(
        [](void* arguments) {
            const auto& d = *static_cast<Data*>(arguments);
            real.vkCmdCopyBufferToImage(d.cmdbuf, d.source, d.target, d.layout, d.count, d.regions);
        },
        Arrays::Size<VkBufferImageCopy>(count), [&](Data& d, Arrays& arrays) {
            d = {cmdbuf, source, target, layout, count, arrays.Copy(regions, count)};
        });
}

void VKAPI_CALL CopyImage(VkCommandBuffer cmdbuf, VkImage source, VkImageLayout source_layout,
                          VkImage target, VkImageLayout target_layout, u32 count,
                          const VkImageCopy* regions) {
    if (!is_attached) {
        return real.vkCmdCopyImage(cmdbuf, source, source_layout, target, target_layout, count,
                                   regions);
    }
    struct Data {
        VkCommandBuffer cmdbuf;
        VkImage source;
        VkImageLayout source_layout;
        VkImage target;
        VkImageLayout target_layout;
        u32 count;
        const VkImageCopy* regions;
    };
    AddData<Data>(
        [](void* arguments) {
            const auto& d = *static_cast<Data*>(arguments);
            real.vkCmdCopyImage(d.cmdbuf, d.source, d.source_layout, d.target, d.target_layout,
                                d.count, d.regions);
        },
        Arrays::Size<VkImageCopy>(count), [&](Data& d, Arrays& arrays) {
            d = {cmdbuf,        source, source_layout, target,
                 target_layout, count,  arrays.Copy(regions, count)};
        });
}

} // namespace

void Install() {
    if (!Settings().command_thread || std::thread::hardware_concurrency() < 6) {
        return;
    }
    auto& dispatcher = VULKAN_HPP_DEFAULT_DISPATCHER;
    real = dispatcher;

#define REPLACE(name, function)                                                                    \
    if (real.name) {                                                                               \
        dispatcher.name = function;                                                                \
    }
#define QUEUE_VALUES(name) REPLACE(name, &StubOf<&Dispatcher::name>::Values)
#define QUEUE_CUSTOM(name, function) REPLACE(name, function)
#define DRAIN_FIRST(name) REPLACE(name, &StubOf<&Dispatcher::name>::DrainFirst)

    QUEUE_VALUES(vkCmdBindPipeline)
    QUEUE_VALUES(vkCmdDraw)
    QUEUE_VALUES(vkCmdDrawIndexed)
    QUEUE_VALUES(vkCmdDrawIndirect)
    QUEUE_VALUES(vkCmdDrawIndexedIndirect)
    QUEUE_VALUES(vkCmdDrawIndirectCount)
    QUEUE_VALUES(vkCmdDrawIndexedIndirectCount)
    QUEUE_VALUES(vkCmdDispatch)
    QUEUE_VALUES(vkCmdDispatchIndirect)
    QUEUE_VALUES(vkCmdEndRendering)
    QUEUE_VALUES(vkCmdBindIndexBuffer)
    QUEUE_VALUES(vkCmdBindIndexBuffer2KHR)
    QUEUE_VALUES(vkCmdFillBuffer)
    QUEUE_VALUES(vkCmdSetStencilWriteMask)
    QUEUE_VALUES(vkCmdSetStencilReference)
    QUEUE_VALUES(vkCmdSetStencilCompareMask)
    QUEUE_VALUES(vkCmdSetStencilOp)
    QUEUE_VALUES(vkCmdSetStencilTestEnable)
    QUEUE_VALUES(vkCmdSetRasterizerDiscardEnable)
    QUEUE_VALUES(vkCmdSetPrimitiveRestartEnable)
    QUEUE_VALUES(vkCmdSetLineWidth)
    QUEUE_VALUES(vkCmdSetFrontFace)
    QUEUE_VALUES(vkCmdSetCullMode)
    QUEUE_VALUES(vkCmdSetDepthWriteEnable)
    QUEUE_VALUES(vkCmdSetDepthTestEnable)
    QUEUE_VALUES(vkCmdSetDepthCompareOp)
    QUEUE_VALUES(vkCmdSetDepthBoundsTestEnable)
    QUEUE_VALUES(vkCmdSetDepthBounds)
    QUEUE_VALUES(vkCmdSetDepthBiasEnable)
    QUEUE_VALUES(vkCmdSetDepthBias)
    QUEUE_VALUES(vkCmdSetAttachmentFeedbackLoopEnableEXT)
    QUEUE_VALUES(vkCmdResetQueryPool)
    QUEUE_VALUES(vkCmdWriteTimestamp2)
    QUEUE_CUSTOM(vkCmdPushConstants, PushConstants)
    QUEUE_CUSTOM(vkCmdPushDescriptorSetKHR, PushDescriptorSet)
    QUEUE_CUSTOM(vkUpdateDescriptorSets, UpdateDescriptorSets)
    QUEUE_CUSTOM(vkCmdBindDescriptorSets, BindDescriptorSets)
    QUEUE_CUSTOM(vkCmdPipelineBarrier, PipelineBarrier)
    QUEUE_CUSTOM(vkCmdPipelineBarrier2, PipelineBarrier2)
    QUEUE_CUSTOM(vkCmdBeginRendering, BeginRendering)
    QUEUE_CUSTOM(vkCmdBindVertexBuffers, BindVertexBuffers)
    QUEUE_CUSTOM(vkCmdBindVertexBuffers2, BindVertexBuffers2)
    QUEUE_CUSTOM(vkCmdSetVertexInputEXT, SetVertexInput)
    QUEUE_CUSTOM(vkCmdSetViewport, (RangeOfValues<&Dispatcher::vkCmdSetViewport, VkViewport>))
    QUEUE_CUSTOM(vkCmdSetScissor, (RangeOfValues<&Dispatcher::vkCmdSetScissor, VkRect2D>))
    QUEUE_CUSTOM(vkCmdSetColorWriteMaskEXT,
                 (RangeOfValues<&Dispatcher::vkCmdSetColorWriteMaskEXT, VkColorComponentFlags>))
    QUEUE_CUSTOM(vkCmdSetViewportWithCount,
                 (CountOfValues<&Dispatcher::vkCmdSetViewportWithCount, VkViewport>))
    QUEUE_CUSTOM(vkCmdSetScissorWithCount,
                 (CountOfValues<&Dispatcher::vkCmdSetScissorWithCount, VkRect2D>))
    QUEUE_CUSTOM(vkCmdSetBlendConstants, SetBlendConstants)
    QUEUE_CUSTOM(vkCmdCopyBuffer, CopyBuffer)
    QUEUE_CUSTOM(vkCmdCopyBufferToImage, CopyBufferToImage)
    QUEUE_CUSTOM(vkCmdCopyImage, CopyImage)
#include "deformers/command_thread_list.inc"

    DRAIN_FIRST(vkBeginCommandBuffer)
    DRAIN_FIRST(vkEndCommandBuffer)
    DRAIN_FIRST(vkResetCommandBuffer)
    DRAIN_FIRST(vkAllocateCommandBuffers)
    DRAIN_FIRST(vkFreeCommandBuffers)
    DRAIN_FIRST(vkResetCommandPool)
    DRAIN_FIRST(vkDestroyCommandPool)
    DRAIN_FIRST(vkQueueSubmit)
    DRAIN_FIRST(vkQueueSubmit2)
    DRAIN_FIRST(vkQueueWaitIdle)
    DRAIN_FIRST(vkDeviceWaitIdle)
    DRAIN_FIRST(vkFreeDescriptorSets)
    DRAIN_FIRST(vkResetDescriptorPool)
    DRAIN_FIRST(vkDestroyDescriptorPool)

#undef DRAIN_FIRST
#undef QUEUE_CUSTOM
#undef QUEUE_VALUES
#undef REPLACE

    queue.data = static_cast<u8*>(::operator new(QueueSize, std::align_val_t{64}));
    std::thread{RunWorker}.detach();
    LOG_INFO(Render_Vulkan, "Recording Vulkan commands on another thread");
}

void AttachThread() {
    // Everything else waits for these two threads.
    Common::SetCurrentThreadPriority(Common::ThreadPriority::High);
    is_attached = true;
}

void Drain() {
    if (!is_attached || queue.end == queue.known_read) {
        return;
    }
    Publish();
    WaitForRead(queue.end);
}

} // namespace Deformers::CommandThread
