#include "VirtualViewport.h"

SgImage& VirtualViewport::getImage(uint32_t index)
{
    CHECK_RESULT(!images.empty());
    return *images[index % images.size()]->image;
}

VirtualViewport::VirtualViewport(Device& device, VkExtent2D extent, uint32_t imageCount)
{
    resize(device, extent, imageCount);
}

VirtualViewport::~VirtualViewport()
{
    auto& resourceCache = ResourceCache::getResourceCache();
    for (auto* entry : images)
    {
        if (entry != nullptr)
        {
            resourceCache.releasePooledSgImage(*entry);
        }
    }
}

void VirtualViewport::resize(Device& device, VkExtent2D extent, uint32_t imageCount)
{
    if (!images.empty())
    {
        const auto currentExtent = images[0]->image->getExtent2D();
        if (currentExtent.width == extent.width && currentExtent.height == extent.height && images.size() == imageCount)
        {
            return;
        }
    }

    auto& resourceCache = device.getResourceCache();
    for (auto* entry : images)
    {
        if (entry != nullptr)
        {
            resourceCache.releasePooledSgImage(*entry);
        }
    }
    images.clear();

    const uint32_t viewportImageCount = std::max(1u, imageCount);
    for (uint32_t i = 0; i < viewportImageCount; ++i)
    {
        auto& pooledEntry = resourceCache.acquirePooledSgImage(
            "virtual viewport" + std::to_string(i),
            VkExtent3D{extent.width, extent.height, 1},
            VK_FORMAT_R32G32B32A32_SFLOAT,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            VMA_MEMORY_USAGE_GPU_ONLY,
            VK_IMAGE_VIEW_TYPE_2D);
        images.push_back(&pooledEntry);
    }
}

VkExtent2D VirtualViewport::getExtent() const
{
    CHECK_RESULT(!images.empty());
    return images[0]->image->getExtent2D();
}
