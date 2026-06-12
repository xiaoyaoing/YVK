#include "RenderGraphTexture.h"

#include "Common/ResourceCache.h"
#include "Core/Images/Image.h"

#include "Core/Images/ImageUtil.h"

namespace
{
    bool textureUsageHasWrite(TextureAccess usage)
    {
        return any(usage & TextureAccess::STORAGE) ||
               any(usage & TextureAccess::COLOR_ATTACHMENT) ||
               any(usage & TextureAccess::DEPTH_ATTACHMENT) ||
               any(usage & TextureAccess::TRANSFER_DST);
    }

    VkAccessFlags2 getTextureAccessFlags(TextureAccess usage)
    {
        VkAccessFlags2 flags = VK_ACCESS_2_NONE;
        if (any(usage & TextureAccess::SAMPLEABLE) || any(usage & TextureAccess::READ_ONLY) || any(usage & TextureAccess::DEPTH_READ_ONLY))
        {
            flags |= VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_READ_BIT;
        }
        if (any(usage & TextureAccess::STORAGE))
        {
            flags |= VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
        }
        if (any(usage & TextureAccess::COLOR_ATTACHMENT))
        {
            flags |= VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        }
        if (any(usage & TextureAccess::DEPTH_ATTACHMENT))
        {
            flags |= VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        }
        if (any(usage & TextureAccess::DEPTH_READ_ONLY))
        {
            flags |= VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
        }
        if (any(usage & TextureAccess::TRANSFER_SRC))
        {
            flags |= VK_ACCESS_2_TRANSFER_READ_BIT;
        }
        if (any(usage & TextureAccess::TRANSFER_DST))
        {
            flags |= VK_ACCESS_2_TRANSFER_WRITE_BIT;
        }
        return flags;
    }

    VkPipelineStageFlags2 getTextureStageFlags(TextureAccess usage, RenderPassType passType)
    {
        if (passType != RenderPassType::UNDEFINED)
        {
            return ImageUtil::getStageFlags(passType);
        }

        VkPipelineStageFlags2 flags = VK_PIPELINE_STAGE_2_NONE;

        if (any(usage & TextureAccess::TRANSFER_SRC) || any(usage & TextureAccess::TRANSFER_DST))
        {
            flags |= VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        }
        if (any(usage & TextureAccess::COLOR_ATTACHMENT))
        {
            flags |= VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        }
        if (any(usage & TextureAccess::DEPTH_ATTACHMENT) || any(usage & TextureAccess::DEPTH_READ_ONLY))
        {
            flags |= VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        }
        if (any(usage & TextureAccess::SAMPLEABLE) || any(usage & TextureAccess::READ_ONLY) ||
            any(usage & TextureAccess::STORAGE))
        {
            flags |= VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                     VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR;
        }
        return flags == VK_PIPELINE_STAGE_2_NONE ? VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT : flags;
    }

    VulkanLayout getTextureLayoutFromAccess(TextureAccess usage)
    {
        if (any(usage & TextureAccess::TRANSFER_SRC))
        {
            return VulkanLayout::TRANSFER_SRC;
        }
        if (any(usage & TextureAccess::TRANSFER_DST))
        {
            return VulkanLayout::TRANSFER_DST;
        }
        if (any(usage & TextureAccess::DEPTH_ATTACHMENT))
        {
            return VulkanLayout::DEPTH_ATTACHMENT;
        }
        if (any(usage & TextureAccess::DEPTH_READ_ONLY))
        {
            return VulkanLayout::DEPTH_READ_ONLY;
        }
        if (any(usage & TextureAccess::COLOR_ATTACHMENT))
        {
            return VulkanLayout::COLOR_ATTACHMENT;
        }
        if (any(usage & TextureAccess::STORAGE))
        {
            return VulkanLayout::STORAGE;
        }
        if (any(usage & TextureAccess::SAMPLEABLE) || any(usage & TextureAccess::READ_ONLY))
        {
            return VulkanLayout::READ_ONLY;
        }
        return VulkanLayout::UNDEFINED;
    }

    VkAccessFlags2 filterTextureAccessByStage(VkAccessFlags2 access, VkPipelineStageFlags2 stage)
    {
        VkAccessFlags2 filtered         = access;
        const bool     hasShaderStage   = (stage & (VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                                              VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                              VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                                              VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                                              VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT |
                                              VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT)) != 0;
        const bool     hasTransferStage = (stage & (VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT)) != 0;
        const bool     hasColorStage    = (stage & (VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT |
                                             VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT |
                                             VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT)) != 0;
        const bool     hasDepthStage    = (stage & (VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                             VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT |
                                             VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT |
                                             VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT)) != 0;

        if (!hasShaderStage)
        {
            filtered &= ~(VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        }
        if (!hasTransferStage)
        {
            filtered &= ~(VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
        }
        if (!hasColorStage)
        {
            filtered &= ~(VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        }
        if (!hasDepthStage)
        {
            filtered &= ~(VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
        }

        return filtered;
    }

    bool textureAccessSupportedByStage(VkAccessFlags2 access, VkPipelineStageFlags2 stage)
    {
        return filterTextureAccessByStage(access, stage) == access;
    }
}// namespace

// const HwTexture& RenderGraphTexture::getHandle() const
// {
//     return hwTexture;
// }

SgImage* RenderGraphTexture::getHwTexture() const
{
    return mHwTexture;
}

void RenderGraphTexture::devirtualize()
{
    if (imported)
        return;
    if (mHwTexture != nullptr)
    {
        LOGE("Texture already devirtualized")
    }

    VkFormat format = mDescriptor.format == VK_FORMAT_UNDEFINED ? ImageUtil::getFormat(mDescriptor.useage) : mDescriptor.format;

    mPooledEntry = &ResourceCache::getResourceCache().acquirePooledSgImage(
        mName, {mDescriptor.extent.width, mDescriptor.extent.height, 1}, format, ImageUtil::getUsageFlags(mDescriptor.useage | TextureUsage::TRANSFER_SRC), VMA_MEMORY_USAGE_GPU_ONLY, VK_IMAGE_VIEW_TYPE_2D);
    mHwTexture = mPooledEntry->image.get();
}

void RenderGraphTexture::destroy()
{
    if (imported || mPooledEntry == nullptr)
    {
        return;
    }
    ResourceCache::getResourceCache().releasePooledSgImage(*mPooledEntry);
    mPooledEntry = nullptr;
    mHwTexture   = nullptr;
}

RenderResourceType RenderGraphTexture::getType() const
{
    return RenderResourceType::ETexture;
}
void RenderGraphTexture::resloveUsage(ResourceBarrierInfo& barrierInfo, uint16_t lastUsage, uint16_t nextUsage, RenderPassType lastPassType, RenderPassType nextPassType)
{
    const auto oldUsage  = static_cast<TextureAccess>(lastUsage);
    const auto newUsage  = static_cast<TextureAccess>(nextUsage);
    auto       oldLayout = lastPassType == RenderPassType::UNDEFINED ? mHwTexture->getVkImage().getLayout() : getTextureLayoutFromAccess(oldUsage);
    auto       newLayout = getTextureLayoutFromAccess(newUsage);

    const bool sameLayout     = oldLayout == newLayout;
    const bool hasWriteHazard = textureUsageHasWrite(oldUsage) || textureUsageHasWrite(newUsage);
    if (sameLayout && !hasWriteHazard)
    {
        mHwTexture->getVkImage().setLayout(newLayout);
        return;
    }

    auto [srcAccessMask, dstAccessMask, srcStage, dstStage, vkOldLayout, vkNewLayout] = ImageUtil::getVkTransition(oldLayout, newLayout);
    const VkAccessFlags2 srcAccessRaw                                                 = getTextureAccessFlags(oldUsage);
    const VkAccessFlags2 dstAccessRaw                                                 = getTextureAccessFlags(newUsage);

    if (lastPassType != RenderPassType::UNDEFINED)
    {
        srcStage = getTextureStageFlags(oldUsage, lastPassType);
    }
    else
    {
        srcStage = getTextureStageFlags(oldUsage, RenderPassType::UNDEFINED);
    }
    dstStage      = getTextureStageFlags(newUsage, nextPassType);
    srcAccessMask = filterTextureAccessByStage(srcAccessRaw, srcStage);
    dstAccessMask = filterTextureAccessByStage(dstAccessRaw, dstStage);

    auto& imageBarrier               = barrierInfo.imageBarriers.emplace_back();
    imageBarrier.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    imageBarrier.srcStageMask        = srcStage;
    imageBarrier.dstStageMask        = dstStage;
    imageBarrier.srcAccessMask       = srcAccessMask;
    imageBarrier.dstAccessMask       = dstAccessMask;
    imageBarrier.oldLayout           = vkOldLayout;
    imageBarrier.newLayout           = vkNewLayout;
    imageBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    imageBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    imageBarrier.image               = mHwTexture->getVkImage().getHandle();
    imageBarrier.subresourceRange    = getHwTexture()->getVkImageView().getSubResourceRange();

    mHwTexture->getVkImage().setLayout(newLayout);
}

uint16_t RenderGraphTexture::getDefaultUsage(uint16_t nextUsage)
{
    auto layout = mHwTexture->getVkImage().getLayout();
    switch (layout)
    {
        case VulkanLayout::TRANSFER_SRC:
            return static_cast<uint16_t>(TextureAccess::TRANSFER_SRC);
        case VulkanLayout::TRANSFER_DST:
            return static_cast<uint16_t>(TextureAccess::TRANSFER_DST);
        case VulkanLayout::DEPTH_ATTACHMENT:
            return static_cast<uint16_t>(TextureAccess::DEPTH_ATTACHMENT);
        case VulkanLayout::DEPTH_READ_ONLY:
        case VulkanLayout::DEPTH_SAMPLER:
            return static_cast<uint16_t>(TextureAccess::DEPTH_READ_ONLY);
        case VulkanLayout::COLOR_ATTACHMENT:
            return static_cast<uint16_t>(TextureAccess::COLOR_ATTACHMENT);
        case VulkanLayout::STORAGE:
        case VulkanLayout::READ_WRITE:
            return static_cast<uint16_t>(TextureAccess::STORAGE);
        case VulkanLayout::PRESENT:
            return static_cast<uint16_t>(TextureAccess::NONE);
        case VulkanLayout::READ_ONLY:
            return static_cast<uint16_t>(TextureAccess::READ_ONLY);
        default:
            return nextUsage;
    }
}

// RenderGraphTexture::~RenderGraphTexture() {
//     // if (!imported)
//     //     delete mHwTexture;
// }

RenderGraphTexture::~RenderGraphTexture()
{
    destroy();
}
RenderGraphTexture::RenderGraphTexture(const std::string& name, SgImage* hwTexture) : mHwTexture(hwTexture), imported(true),
                                                                                      mDescriptor({})
{
    RenderGraphNode::setName(name);
}

RenderGraphTexture::RenderGraphTexture(const std::string& name, const Descriptor& descriptor) : mDescriptor({descriptor})
{
    RenderGraphNode::setName(name);
}

bool RenderGraphTexture::isDepthStencilTexture() const
{
    if (imported)
        return isDepthOrStencilFormat(getHwTexture()->getFormat());
    return isDepthOrStencilFormat(ImageUtil::getFormat(mDescriptor.useage));
}

void RenderGraphTexture::setHwTexture(SgImage* hwTexture)
{
    this->mHwTexture = hwTexture;
}
