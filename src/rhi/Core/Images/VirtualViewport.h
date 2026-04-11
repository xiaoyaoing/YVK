#pragma once
#include "Common/ResourceCache.h"
#include "Scene/SgImage.h"

#include <vector>

class VirtualViewport {
public:
    VirtualViewport(Device & device,VkExtent2D extent, uint32_t imageCount);
    ~VirtualViewport();
    SgImage & getImage(uint32_t index);
    VkExtent2D getExtent() const;
    void resize(Device& device, VkExtent2D extent, uint32_t imageCount);
protected:
    std::vector<ResourceCache::PooledSgImageEntry*> images;

};
