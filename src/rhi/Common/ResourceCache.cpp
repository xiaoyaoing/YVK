#include "ResourceCache.h"
#include "Core/ResourceCachingHelper.h"
#include "Core/Device/Device.h"

#include <algorithm>

namespace
{
    constexpr bool     kEnablePooledSgImageReuse           = true;
    constexpr bool     kEnablePooledSgImageDestroy         = true;
    constexpr uint64_t kMinCompletedSubmitLagBeforeDestroy = 5;

    std::size_t hashPooledSgImageDesc(const ResourceCache::PooledSgImageDesc& desc)
    {
        std::size_t hash = 0;
        hash_combine(hash, desc.extent.width);
        hash_combine(hash, desc.extent.height);
        hash_combine(hash, desc.extent.depth);
        hash_combine(hash, desc.format);
        hash_combine(hash, desc.imageUsage);
        hash_combine(hash, desc.memoryUsage);
        hash_combine(hash, desc.viewType);
        hash_combine(hash, desc.sampleCount);
        hash_combine(hash, desc.mipLevels);
        hash_combine(hash, desc.arrayLayers);
        hash_combine(hash, desc.flags);
        return hash;
    }

}// namespace

ResourceCache* ResourceCache::cache = nullptr;

template<class T, class... A>
T& requestResource(Device& device, std::mutex& resourceMutex, std::unordered_map<std::size_t, T>& resources, A&... args)
{
    std::lock_guard<std::mutex> guard(resourceMutex);

    auto& res = requestResource(device, resources, args...);

    return res;
}

template<class T, class... A>
T& requestResource(Device& device, const std::string& resourceName, std::mutex& resourceMutex, std::unordered_map<std::size_t, T>& resources, A&... args)
{
    std::lock_guard<std::mutex> guard(resourceMutex);

    auto& res = requestResource(device, resourceName, resources, args...);

    return res;
}

ResourceCache& ResourceCache::getResourceCache()
{
    assert(cache != nullptr && "Cache has not been initalized");
    return *cache;
}

void ResourceCache::initCache(Device& device)
{
    assert(cache == nullptr && "Cache has been initalized");
    cache = &device.getResourceCache();
}

SgImage& ResourceCache::requestSgImage(const std::string& path)
{
    return requestResource(device, sgImageMutex, state.sgImages, path);
}

SgImage& ResourceCache::requestSgImage(const std::string& name, const VkExtent3D& extent, VkFormat format, VkImageUsageFlags image_usage, VmaMemoryUsage memory_usage, VkImageViewType viewType, VkSampleCountFlagBits sample_count, uint32_t mip_levels, uint32_t array_layers, VkImageCreateFlags flags)
{
    // when call requestResource function,some bug will happen
    // same parameters will get different hash value
    // so we don't use requestResource function there for sgImage
    // However, I don't know why this happens
    // It happens on release mode and only for sgImage class
    // when i call log in hash_param function, it works well
    // Does it have to do with execution speed?
    // May be mutex is not working well
    std::lock_guard<std::mutex> mutex(sgImageMutex);
    size_t                      hash{};
    hash_combine(hash, name);
    hash_combine(hash, extent);
    hash_combine(hash, format);
    hash_combine(hash, image_usage);
    hash_combine(hash, memory_usage);
    hash_combine(hash, viewType);
    hash_combine(hash, sample_count);
    hash_combine(hash, mip_levels);
    hash_combine(hash, array_layers);
    hash_combine(hash, flags);

    if (auto res = state.sgImages.find(hash); res != state.sgImages.end())
    {
        return res->second;
    }
    SgImage resource(device, name, extent, format, image_usage, memory_usage, viewType, sample_count, mip_levels, array_layers, flags);
    auto    res_it = state.sgImages.emplace(hash, std::move(resource));
    return res_it.first->second;
    //return requestResource(device, sgImageMutex, state.sgImages, name, extent, format, image_usage, memory_usage, viewType, sample_count, mip_levels, array_layers, flags);
}

ResourceCache::PooledSgImageEntry& ResourceCache::acquirePooledSgImage(const std::string&    name,
                                                                       const VkExtent3D&     extent,
                                                                       VkFormat              format,
                                                                       VkImageUsageFlags     image_usage,
                                                                       VmaMemoryUsage        memory_usage,
                                                                       VkImageViewType       viewType,
                                                                       VkSampleCountFlagBits sample_count,
                                                                       uint32_t              mip_levels,
                                                                       uint32_t              array_layers,
                                                                       VkImageCreateFlags    flags)
{
    std::lock_guard<std::mutex> mutex(sgImageMutex);

    PooledSgImageDesc desc{
        .extent      = extent,
        .format      = format,
        .imageUsage  = image_usage,
        .memoryUsage = memory_usage,
        .viewType    = viewType,
        .sampleCount = sample_count,
        .mipLevels   = mip_levels,
        .arrayLayers = array_layers,
        .flags       = flags,
    };
    const std::size_t descHash = hashPooledSgImageDesc(desc);
    if (kEnablePooledSgImageReuse)
    {
        for (auto& pooledEntry : pooledSgImages)
        {
            if (pooledEntry->descHash != descHash)
            {
                continue;
            }
            if (!pooledEntry->desc.matches(desc) || !pooledEntry->isFree())
            {
                continue;
            }
            if (pooledEntry->lastUsedFrame == pooledSgImageFrameCounter)
            {
                continue;
            }

            pooledEntry->activeLeaseCount  = 1;
            pooledEntry->lastUsedFrame     = pooledSgImageFrameCounter;
            pooledEntry->debugName         = name;
            pooledEntry->pendingRetire     = false;
            pooledEntry->retireSubmitValue = 0;
            return *pooledEntry;
        }
    }

    auto pooledEntry               = std::make_unique<PooledSgImageEntry>();
    pooledEntry->desc              = desc;
    pooledEntry->descHash          = descHash;
    pooledEntry->debugName         = name;
    pooledEntry->activeLeaseCount  = 1;
    pooledEntry->lastUsedFrame     = pooledSgImageFrameCounter;
    pooledEntry->pendingRetire     = false;
    pooledEntry->retireSubmitValue = 0;
    pooledEntry->image             = std::make_unique<SgImage>(device, name, extent, format, image_usage, memory_usage, viewType, sample_count, mip_levels, array_layers, flags);
    pooledSgImages.emplace_back(std::move(pooledEntry));
    return *pooledSgImages.back();
}

void ResourceCache::releasePooledSgImage(PooledSgImageEntry& entry)
{
    std::lock_guard<std::mutex> mutex(sgImageMutex);
    CHECK_RESULT(entry.activeLeaseCount > 0);
    entry.activeLeaseCount--;
    if (entry.activeLeaseCount == 0)
    {
        entry.lastUsedFrame     = pooledSgImageFrameCounter;
        entry.pendingRetire     = true;
        entry.retireSubmitValue = 0;
    }
}

void ResourceCache::beginPooledSgImageFrame()
{
    std::lock_guard<std::mutex> mutex(sgImageMutex);
    ++pooledSgImageFrameCounter;
}

void ResourceCache::retireReleasedPooledSgImages(uint64_t retireSubmitValue)
{
    std::lock_guard<std::mutex> mutex(sgImageMutex);
    for (auto& pooledEntry : pooledSgImages)
    {
        if (!pooledEntry->isFree() || !pooledEntry->pendingRetire)
        {
            continue;
        }

        pooledEntry->pendingRetire     = false;
        pooledEntry->retireSubmitValue = retireSubmitValue;
    }
}

void ResourceCache::trimPooledSgImages(uint64_t completedSubmitValue)
{
    std::lock_guard<std::mutex> mutex(sgImageMutex);
    bool                        hasEntriesToDestroy = false;
    for (const auto& pooledEntry : pooledSgImages)
    {
        if (!pooledEntry->isFree() ||
            pooledEntry->pendingRetire ||
            pooledEntry->retireSubmitValue == 0 ||
            pooledEntry->retireSubmitValue > completedSubmitValue ||
            (completedSubmitValue - pooledEntry->retireSubmitValue) < kMinCompletedSubmitLagBeforeDestroy)
        {
            continue;
        }
        hasEntriesToDestroy = true;
    }
    if (kEnablePooledSgImageDestroy)
    {
        if (hasEntriesToDestroy)
        {
            state.frameBuffers.clear();
            state.descriptorSets.clear();
            state.descriptor_pools.clear();
        }
        std::erase_if(pooledSgImages,
                      [completedSubmitValue](const std::unique_ptr<PooledSgImageEntry>& pooledEntry)
                      {
                          return pooledEntry->isFree() &&
                                 !pooledEntry->pendingRetire &&
                                 pooledEntry->retireSubmitValue != 0 &&
                                 pooledEntry->retireSubmitValue <= completedSubmitValue &&
                                 (completedSubmitValue - pooledEntry->retireSubmitValue) >= kMinCompletedSubmitLagBeforeDestroy;
                      });
    }
}

RenderPass& ResourceCache::requestRenderPass(const std::vector<Attachment>&  attachments,
                                             const std::vector<SubpassInfo>& subpasses)
{
    return requestResource(device, renderPassMutex, state.render_passes, attachments, subpasses);
}

DescriptorLayout& ResourceCache::requestDescriptorLayout(std::vector<Shader>& shaders)
{
    return requestResource(device, descriptorLayoutMutex, state.descriptor_set_layouts, shaders);
}
DescriptorLayout& ResourceCache::requestDescriptorLayout(uint32_t setIdx, const std::vector<ShaderResource>& shaderResources)
{
    return requestResource(device, descriptorLayoutMutex, state.descriptor_set_layouts, setIdx, shaderResources);
}

FrameBuffer& ResourceCache::requestFrameBuffer(RenderTarget& renderTarget, RenderPass& renderPass, VkExtent2D extent)
{
    return requestResource(device, frameBufferMutex, state.frameBuffers, renderTarget, renderPass, extent);
}

DescriptorSet& ResourceCache::requestDescriptorSet(const DescriptorLayout&                                         descriptorSetLayout,
                                                   DescriptorPool&                                                 descriptorPool,
                                                   const BindingMap<VkDescriptorBufferInfo>&                       bufferInfos,
                                                   const BindingMap<VkDescriptorImageInfo>&                        imageInfos,
                                                   const BindingMap<VkWriteDescriptorSetAccelerationStructureKHR>& accelerations)
{
    return requestResource(device, descriptorSetMutex, state.descriptorSets, descriptorSetLayout, descriptorPool, bufferInfos, imageInfos, accelerations);
}

DescriptorPool& ResourceCache::requestDescriptorPool(const DescriptorLayout& layout, uint32_t poolSize)
{

    return requestResource(device, descriptorPoolMutex, state.descriptor_pools, layout, poolSize);
}

Buffer& ResourceCache::requestNamedBuffer(const std::string& name, uint64_t bufferSize, VkBufferUsageFlags bufferUsage, VmaMemoryUsage memoryUsage)
{
    return requestResource(device, name, bufferMutex, state.buffers, bufferSize, bufferUsage, memoryUsage);
}

PipelineLayout& ResourceCache::requestPipelineLayout(const ShaderPipelineKey& shaderPaths)
{
    return requestResource(device, pipelineLayoutMutex, state.pipeline_layouts, shaderPaths);
}
Sampler& ResourceCache::requestSampler(VkSamplerAddressMode sampleMode, VkFilter filter, float maxLod, VkSamplerAddressMode addressModeU, VkSamplerAddressMode addressModeV, VkSamplerAddressMode addressModeW)
{
    return requestResource(device, samplerMutex, state.samplers, sampleMode, filter, maxLod, addressModeU, addressModeV, addressModeW);
}

Shader& ResourceCache::requestShaderModule(const ShaderKey& key, VkShaderStageFlagBits stage)
{
    return requestResource(device, shaderMutex, state.shader_modules, key, stage);
}

ResourceCache::ResourceCache(Device& device) : device(device)
{
}

Pipeline& ResourceCache::requestPipeline(const PipelineState& pipelineState)
{
    return requestResource(device, pipelineMutex, state.pipelines, pipelineState);
}
