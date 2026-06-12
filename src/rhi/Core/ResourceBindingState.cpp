//
// Created by pc on 2023/10/7.
//

#include "ResourceBindingState.h"

#include "Buffer.h"
#include "Images/Image.h"
#include "Images/ImageUtil.h"
#include "Images/ImageView.h"

bool ResourceSet::bindBuffer(const Buffer& buffer, VkDeviceSize offset, VkDeviceSize range, uint32_t binding, uint32_t array_element)
{
    auto& resourceInfo = resourceBindings[binding][array_element];
    if (resourceInfo.buffer == &buffer &&
        resourceInfo.offset == offset &&
        resourceInfo.range == range)
    {
        return false;
    }

    resourceInfo.dirty      = true;
    resourceInfo.buffer     = &buffer;
    resourceInfo.offset     = offset;
    resourceInfo.range      = range;
    resourceInfo.image_view = nullptr;
    resourceInfo.sampler    = nullptr;
    resourceInfo.accel      = nullptr;
    resourceInfo.layout     = VK_IMAGE_LAYOUT_UNDEFINED;

    dirty = true;
    return true;
}

bool ResourceSet::bindImage(const ImageView& view, const Sampler& sampler, uint32_t binding, uint32_t array_element)
{
    const VkImageLayout layout       = isDepthOrStencilFormat(view.getFormat()) ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    auto&               resourceInfo = resourceBindings[binding][array_element];
    if (resourceInfo.image_view == &view &&
        resourceInfo.sampler == &sampler &&
        resourceInfo.layout == layout)
    {
        return false;
    }

    resourceInfo.dirty      = true;
    resourceInfo.buffer     = nullptr;
    resourceInfo.offset     = 0;
    resourceInfo.range      = 0;
    resourceInfo.image_view = &view;
    resourceInfo.sampler    = &sampler;
    resourceInfo.accel      = nullptr;
    resourceInfo.layout     = layout;
    dirty                   = true;
    return true;
}
bool ResourceSet::bindSampler(const Sampler& sampler, uint32_t binding, uint32_t array_element)
{
    auto& resourceInfo = resourceBindings[binding][array_element];
    if (resourceInfo.sampler == &sampler)
    {
        return false;
    }

    resourceInfo.dirty      = true;
    resourceInfo.buffer     = nullptr;
    resourceInfo.offset     = 0;
    resourceInfo.range      = 0;
    resourceInfo.image_view = nullptr;
    resourceInfo.sampler    = &sampler;
    resourceInfo.accel      = nullptr;
    resourceInfo.layout     = VK_IMAGE_LAYOUT_UNDEFINED;
    dirty                   = true;
    return true;
}

bool ResourceSet::bindInput(const ImageView& view, uint32_t binding, uint32_t array_element)
{
    const VkImageLayout layout       = ImageUtil::getVkImageLayout(view.getImage().getLayout(view.getSubResourceRange()));
    auto&               resourceInfo = resourceBindings[binding][array_element];
    if (resourceInfo.image_view == &view &&
        resourceInfo.layout == layout)
    {
        return false;
    }

    resourceInfo.dirty      = true;
    resourceInfo.buffer     = nullptr;
    resourceInfo.offset     = 0;
    resourceInfo.range      = 0;
    resourceInfo.image_view = &view;
    resourceInfo.sampler    = nullptr;
    resourceInfo.accel      = nullptr;
    resourceInfo.layout     = layout;
    dirty                   = true;
    return true;
}

void ResourceSet::clearDirty()
{
    // if(dirty) {
    //     resourceBindings.clear();
    // }
    dirty = false;
}

// void ResourceSet::bindAccel(const Accel& accel, uint32_t binding, uint32_t array_element)
// {
//     resourceBindings[binding][array_element].dirty = true;
//     resourceBindings[binding][array_element].accel = &accel;
//     dirty = true;
// }

// void ResourceSet::bindAccel1(const Accel& accel, uint32_t binding, uint32_t array_element)
// {
//
// }

bool ResourceSet::isDirty() const
{
    return dirty;
}

const BindingMap<ResourceInfo>& ResourceSet::getResourceBindings() const
{
    return resourceBindings;
}
