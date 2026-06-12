#include "RenderGraphBuffer.h"
#include "Common/ResourceCache.h"
#include "Core/Images/ImageUtil.h"

namespace
{
    bool bufferUsageHasWrite(BufferAccess usage)
    {
        return any(usage & BufferAccess::STORAGE) ||
               any(usage & BufferAccess::TRANSFER_DST);
    }

    VkAccessFlags2 filterBufferAccessByStage(VkAccessFlags2 access, VkPipelineStageFlags2 stage)
    {
        VkAccessFlags2 filtered         = access;
        const bool     hasShaderStage   = (stage & (VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                                              VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                              VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                                              VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                                              VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT |
                                              VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT)) != 0;
        const bool     hasTransferStage = (stage & (VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT)) != 0;
        const bool     hasHostStage     = (stage & (VK_PIPELINE_STAGE_2_HOST_BIT | VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT)) != 0;
        const bool     hasIndirectStage = (stage & (VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT |
                                                VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT |
                                                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT)) != 0;
        const bool     hasAccelStage    = (stage & (VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                                             VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
                                             VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT)) != 0;

        if (!hasShaderStage)
        {
            filtered &= ~(VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
        }
        if (!hasTransferStage)
        {
            filtered &= ~(VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
        }
        if (!hasHostStage)
        {
            filtered &= ~VK_ACCESS_2_HOST_WRITE_BIT;
        }
        if (!hasIndirectStage)
        {
            filtered &= ~VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;
        }
        if (!hasAccelStage)
        {
            filtered &= ~VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
        }

        return filtered;
    }
}// namespace

RenderGraphBuffer::RenderGraphBuffer(const std::string& name, const Descriptor& descriptor)
{
    //todo
    //mBuffer = ResourceCache::getResourceCache().requestNamedBuffer(name, descriptor.size, descriptor.usage, descriptor.memoryUsage);
}

RenderGraphBuffer::RenderGraphBuffer(const std::string& name, Buffer* hwBuffer)
{
    RenderGraphNode::setName(name);

    mBuffer = hwBuffer;
}

void RenderGraphBuffer::devirtualize()
{
}

void RenderGraphBuffer::destroy()
{
    // Lifetime is owned by RenderGraph; do not delete from compile/execute path.
}

RenderResourceType RenderGraphBuffer::getType() const
{
    return RenderResourceType::EBuffer;
}

VkAccessFlags2 getAccessFlags(BufferAccess usage)
{
    VkAccessFlags2 flags = VK_ACCESS_2_NONE;
    if (any(usage & BufferAccess::TRANSFER_SRC))
        flags |= VK_ACCESS_2_TRANSFER_READ_BIT;
    if (any(usage & BufferAccess::TRANSFER_DST))
        flags |= VK_ACCESS_2_TRANSFER_WRITE_BIT;
    if (any(usage & BufferAccess::STORAGE))
        flags |= VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
    if (any(usage & BufferAccess::RAY_TRACING))
        flags |= VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    if (any(usage & BufferAccess::INDIRECT))
        flags |= VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;
    if (any(usage & BufferAccess::READ))
        flags |= VK_ACCESS_2_SHADER_READ_BIT;
    return flags;
}

VkPipelineStageFlags2 getDefaultPipelineStageFlags(BufferAccess usage)
{
    VkPipelineStageFlags2 flags = VK_PIPELINE_STAGE_2_NONE;

    if (any(usage & BufferAccess::TRANSFER_SRC) || any(usage & BufferAccess::TRANSFER_DST))
        flags |= VK_PIPELINE_STAGE_2_TRANSFER_BIT;

    if (any(usage & BufferAccess::STORAGE))
        flags |= VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

    if (any(usage & BufferAccess::RAY_TRACING))
        flags |= VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR;

    if (any(usage & BufferAccess::INDIRECT))
        flags |= VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;

    if (any(usage & BufferAccess::READ))
        flags |= VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR;

    if (flags == VK_PIPELINE_STAGE_2_NONE)
        flags = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

    return flags;
}

VkPipelineStageFlags2 getBufferStageFlags(BufferAccess usage, RenderPassType passType)
{
    if (passType != RenderPassType::UNDEFINED)
    {
        return ImageUtil::getStageFlags(passType);
    }

    return getDefaultPipelineStageFlags(usage);
}

void RenderGraphBuffer::resloveUsage(ResourceBarrierInfo& barrierInfo, uint16_t lastUsage, uint16_t nextUsage, RenderPassType lastPassType, RenderPassType nextPassType)
{
    const auto srcUsage = static_cast<BufferAccess>(lastUsage);
    const auto dstUsage = static_cast<BufferAccess>(nextUsage);

    if (!bufferUsageHasWrite(srcUsage) && !bufferUsageHasWrite(dstUsage))
    {
        return;
    }

    auto& bufferBarrier               = barrierInfo.bufferBarriers.emplace_back();
    bufferBarrier.sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
    bufferBarrier.srcStageMask        = getBufferStageFlags(srcUsage, lastPassType);
    bufferBarrier.dstStageMask        = getBufferStageFlags(dstUsage, nextPassType);
    bufferBarrier.srcAccessMask       = filterBufferAccessByStage(getAccessFlags(srcUsage), bufferBarrier.srcStageMask);
    bufferBarrier.dstAccessMask       = filterBufferAccessByStage(getAccessFlags(dstUsage), bufferBarrier.dstStageMask);
    bufferBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    bufferBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    bufferBarrier.buffer              = mBuffer->getHandle();
    bufferBarrier.size                = mBuffer->getSize();
}

Buffer* RenderGraphBuffer::getHwBuffer()
{
    return mBuffer;
}

uint16_t RenderGraphBuffer::getDefaultUsage(uint16_t nextUsage)
{
    return nextUsage;
}
