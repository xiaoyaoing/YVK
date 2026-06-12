#pragma once

#include "Core/Vulkan.h"
#include "Core/CommandBuffer.h"

class Device;

class Queue;

class CommandPool
{
public:
    VkCommandPool inline getHandle()
    {
        return _pool;
    }

    //    CommandPool(ptr<Device> device, ptr<Queue> queue, VkCommandPoolCreateFlags flgas);

    CommandPool(Device& device, uint32_t queueFamilyIndex, CommandBuffer::ResetMode resetMode = CommandBuffer::ResetMode::ResetPool);
    ~CommandPool();

    CommandPool(const CommandPool&)            = delete;
    CommandPool& operator=(const CommandPool&) = delete;
    CommandPool(CommandPool&& other) noexcept;
    CommandPool& operator=(CommandPool&& other) noexcept = delete;

    CommandBuffer allocateCommandBuffer(VkCommandBufferLevel level, bool begin = false, VkQueueFlags flags = VK_QUEUE_GRAPHICS_BIT) const;
    void          reset(VkCommandPoolResetFlags flags = 0) const;

protected:
    VkCommandPool _pool{VK_NULL_HANDLE};
    Device&       _device;
};
