#include "RenderTarget.h"
#include "FrameBuffer.h"
#include "RenderPass.h"
#include "Core/Device/Device.h"

VkExtent2D FrameBuffer::getExtent() const
{
    return extent;
}

FrameBuffer::FrameBuffer(Device& device, RenderTarget& renderTarget, RenderPass& renderPass, VkExtent2D extent2D) : device(device),
                                                                                                                    extent(extent2D)
{

    VkFramebufferCreateInfo  createInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    const auto&              attachmentResources = renderTarget.getAttachmentResources();
    std::vector<VkImageView> attachments(attachmentResources.size(), VK_NULL_HANDLE);
    std::transform(attachmentResources.begin(), attachmentResources.end(), attachments.begin(), [](const auto& attachmentResource) -> VkImageView
                   { return attachmentResource.imageViewHandle; });
    createInfo.layers          = 1;
    createInfo.renderPass      = renderPass.getHandle();
    createInfo.attachmentCount = toUint32(attachments.size());
    createInfo.pAttachments    = attachments.data();
    createInfo.height          = extent.height;
    createInfo.width           = extent.width;
    VK_CHECK_RESULT(vkCreateFramebuffer(device.getHandle(), &createInfo, nullptr, &_framebuffer))
}
