#include "RenderGraphTexture.h"

#include "Common/ResourceCache.h"
#include "Core/Images/Image.h"

#include "Core/Images/ImageUtil.h"

namespace {
constexpr bool kLogInvalidTextureBarrier = true;
constexpr int  kMaxInvalidTextureBarrierLogs = 128;
int gInvalidTextureBarrierLogCount = 0;

bool textureUsageHasWrite(TextureUsage usage) {
    return any(usage & TextureUsage::STORAGE) ||
           any(usage & TextureUsage::COLOR_ATTACHMENT) ||
           any(usage & TextureUsage::DEPTH_ATTACHMENT) ||
           any(usage & TextureUsage::TRANSFER_DST);
}

VkAccessFlags2 getTextureAccessFlags(TextureUsage usage) {
    VkAccessFlags2 flags = VK_ACCESS_2_NONE;
    if (any(usage & TextureUsage::SAMPLEABLE) || any(usage & TextureUsage::READ_ONLY) || any(usage & TextureUsage::DEPTH_READ_ONLY)) {
        flags |= VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_READ_BIT;
    }
    if (any(usage & TextureUsage::STORAGE)) {
        flags |= VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
    }
    if (any(usage & TextureUsage::COLOR_ATTACHMENT)) {
        flags |= VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    }
    if (any(usage & TextureUsage::DEPTH_ATTACHMENT)) {
        flags |= VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    }
    if (any(usage & TextureUsage::TRANSFER_SRC)) {
        flags |= VK_ACCESS_2_TRANSFER_READ_BIT;
    }
    if (any(usage & TextureUsage::TRANSFER_DST)) {
        flags |= VK_ACCESS_2_TRANSFER_WRITE_BIT;
    }
    return flags;
}

VkPipelineStageFlags2 getTextureStageFlags(TextureUsage usage, RenderPassType passType) {
    if (passType != RenderPassType::UNDEFINED) {
        return ImageUtil::getStageFlags(passType);
    }

    VkPipelineStageFlags2 flags = VK_PIPELINE_STAGE_2_NONE;

    if (any(usage & TextureUsage::TRANSFER_SRC) || any(usage & TextureUsage::TRANSFER_DST)) {
        flags |= VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    }
    if (any(usage & TextureUsage::COLOR_ATTACHMENT)) {
        flags |= VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    }
    if (any(usage & TextureUsage::DEPTH_ATTACHMENT)) {
        flags |= VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    }
    if (any(usage & TextureUsage::SAMPLEABLE) || any(usage & TextureUsage::READ_ONLY) ||
        any(usage & TextureUsage::DEPTH_READ_ONLY) || any(usage & TextureUsage::STORAGE)) {
        flags |= VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                 VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                 VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR;
    }
    return flags == VK_PIPELINE_STAGE_2_NONE ? VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT : flags;
}

VkAccessFlags2 filterTextureAccessByStage(VkAccessFlags2 access, VkPipelineStageFlags2 stage) {
    VkAccessFlags2 filtered = access;
    const bool hasShaderStage = (stage & (VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                                          VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                                          VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR |
                                          VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT |
                                          VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT)) != 0;
    const bool hasTransferStage = (stage & (VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT)) != 0;
    const bool hasColorStage = (stage & (VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT |
                                         VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT |
                                         VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT)) != 0;
    const bool hasDepthStage = (stage & (VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                         VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT |
                                         VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT |
                                         VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT)) != 0;

    if (!hasShaderStage) {
        filtered &= ~(VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
    if (!hasTransferStage) {
        filtered &= ~(VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
    }
    if (!hasColorStage) {
        filtered &= ~(VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    }
    if (!hasDepthStage) {
        filtered &= ~(VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    }

    return filtered;
}

bool textureAccessSupportedByStage(VkAccessFlags2 access, VkPipelineStageFlags2 stage) {
    return filterTextureAccessByStage(access, stage) == access;
}
}

// const HwTexture& RenderGraphTexture::getHandle() const
// {
//     return hwTexture;
// }

SgImage* RenderGraphTexture::getHwTexture() const {
    return mHwTexture;
}

void RenderGraphTexture::devirtualize() {
    if (imported)
        return;
    if (mHwTexture != nullptr) {
        LOGE("Texture already devirtualized")
    }

    VkFormat format = mDescriptor.format == VK_FORMAT_UNDEFINED ? ImageUtil::getFormat(mDescriptor.useage) : mDescriptor.format;

    //2024 1 20 all renderGraph texture created with transfer_src usage for debug
    mHwTexture = &ResourceCache::getResourceCache().requestSgImage(
        mName, {mDescriptor.extent.width, mDescriptor.extent.height, 1}, format, ImageUtil::getUsageFlags(mDescriptor.useage | TextureUsage::TRANSFER_SRC), VMA_MEMORY_USAGE_GPU_ONLY, VK_IMAGE_VIEW_TYPE_2D);
}

void RenderGraphTexture::destroy() {
    // Lifetime is owned by RenderGraph; do not delete from compile/execute path.
}

RenderResourceType RenderGraphTexture::getType() const {
    return RenderResourceType::ETexture;
}
void RenderGraphTexture::resloveUsage(ResourceBarrierInfo& barrierInfo, uint16_t lastUsage, uint16_t nextUsage, RenderPassType lastPassType, RenderPassType nextPassType) {
    const auto oldUsage = static_cast<TextureUsage>(lastUsage);
    const auto newUsage = static_cast<TextureUsage>(nextUsage);
    auto oldLayout = ImageUtil::getDefaultLayout(oldUsage);
    auto newLayout = ImageUtil::getDefaultLayout(newUsage);

    const bool sameLayout = oldLayout == newLayout;
    const bool hasWriteHazard = textureUsageHasWrite(oldUsage) || textureUsageHasWrite(newUsage);
    if (sameLayout && !hasWriteHazard) {
        mHwTexture->getVkImage().setLayout(newLayout);
        return;
    }

    auto [srcAccessMask, dstAccessMask, srcStage, dstStage, vkOldLayout, vkNewLayout] = ImageUtil::getVkTransition(oldLayout, newLayout);
    const VkAccessFlags2 srcAccessRaw = getTextureAccessFlags(oldUsage);
    const VkAccessFlags2 dstAccessRaw = getTextureAccessFlags(newUsage);

    if (lastPassType != RenderPassType::UNDEFINED) {
        srcStage = getTextureStageFlags(oldUsage, lastPassType);
    } else {
        srcStage = getTextureStageFlags(oldUsage, RenderPassType::UNDEFINED);
    }
    dstStage = getTextureStageFlags(newUsage, nextPassType);
    srcAccessMask = filterTextureAccessByStage(srcAccessRaw, srcStage);
    dstAccessMask = filterTextureAccessByStage(dstAccessRaw, dstStage);

    if (kLogInvalidTextureBarrier && gInvalidTextureBarrierLogCount < kMaxInvalidTextureBarrierLogs) {
        const bool invalidSrc = !textureAccessSupportedByStage(srcAccessMask, srcStage);
        const bool invalidDst = !textureAccessSupportedByStage(dstAccessMask, dstStage);
        if (invalidSrc || invalidDst) {
            LOGW("Invalid RG image barrier [{}] oldUsage=0x{:x} newUsage=0x{:x} oldLayout={} newLayout={} lastPassType={} nextPassType={} srcStage=0x{:x} srcAccess=0x{:x} dstStage=0x{:x} dstAccess=0x{:x}",
                 mName,
                 static_cast<uint32_t>(oldUsage),
                 static_cast<uint32_t>(newUsage),
                 static_cast<int>(oldLayout),
                 static_cast<int>(newLayout),
                 static_cast<int>(lastPassType),
                 static_cast<int>(nextPassType),
                 static_cast<uint64_t>(srcStage),
                 static_cast<uint64_t>(srcAccessMask),
                 static_cast<uint64_t>(dstStage),
                 static_cast<uint64_t>(dstAccessMask));
            ++gInvalidTextureBarrierLogCount;
        }
    }

    auto & imageBarrier = barrierInfo.imageBarriers.emplace_back();
    imageBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    imageBarrier.srcStageMask = srcStage;
    imageBarrier.dstStageMask = dstStage;
    imageBarrier.srcAccessMask = srcAccessMask;
    imageBarrier.dstAccessMask = dstAccessMask;
    imageBarrier.oldLayout = vkOldLayout;
    imageBarrier.newLayout = vkNewLayout;
    imageBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    imageBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    imageBarrier.image = mHwTexture->getVkImage().getHandle();
    imageBarrier.subresourceRange = getHwTexture()->getVkImageView().getSubResourceRange();
    
    mHwTexture->getVkImage().setLayout(newLayout);
}

uint16_t RenderGraphTexture::getDefaultUsage(uint16_t nextUsage) {
    auto layout = mHwTexture->getVkImage().getLayout();
    return static_cast<uint16_t>(ImageUtil::getTextureUsage(layout));
}


// RenderGraphTexture::~RenderGraphTexture() {
//     // if (!imported)
//     //     delete mHwTexture;
// }

RenderGraphTexture::~RenderGraphTexture() {
}
RenderGraphTexture::RenderGraphTexture(const std::string& name, SgImage* hwTexture) : mHwTexture(hwTexture), imported(true),
                                                                                      mDescriptor({}) {
    RenderGraphNode::setName(name);
}

RenderGraphTexture::RenderGraphTexture(const std::string& name, const Descriptor& descriptor) : mDescriptor({descriptor}) {
    RenderGraphNode::setName(name);
}

bool RenderGraphTexture::isDepthStencilTexture() const {
    if (imported)
        return isDepthOrStencilFormat(getHwTexture()->getFormat());
    return isDepthOrStencilFormat(ImageUtil::getFormat(mDescriptor.useage));
}

void RenderGraphTexture::setHwTexture(SgImage* hwTexture) {
    this->mHwTexture = hwTexture;
}
