//
// Created by pc on 2023/8/18.
//

#include "SgImage.h"
#include "Core/Images/Image.h"

#include "Core/Images/ImageView.h"

#include "Core/Device/Device.h"
#include "Common/FIleUtils.h"

#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include <ktx.h>
#include <stb_image.h>
#include <stb_image_resize.h>

#include "ctpl_stl.h"
#include "imgui.h"
#include "Core/ResourceCachingHelper.h"
#include "Images/AstcImageHelper.h"
#include "Images/KtxFormat.h"
#include "Core/Buffer.h"
#include "IO/ImageIO.h"

#include <algorithm>
#include <cmath>

struct CallbackData final
{
    ktxTexture*          texture;
    std::vector<Mipmap>* mipmaps;
};

bool isAstc(const VkFormat format)
{
    return (format == VK_FORMAT_ASTC_4x4_UNORM_BLOCK ||
            format == VK_FORMAT_ASTC_4x4_SRGB_BLOCK ||
            format == VK_FORMAT_ASTC_5x4_UNORM_BLOCK ||
            format == VK_FORMAT_ASTC_5x4_SRGB_BLOCK ||
            format == VK_FORMAT_ASTC_5x5_UNORM_BLOCK ||
            format == VK_FORMAT_ASTC_5x5_SRGB_BLOCK ||
            format == VK_FORMAT_ASTC_6x5_UNORM_BLOCK ||
            format == VK_FORMAT_ASTC_6x5_SRGB_BLOCK ||
            format == VK_FORMAT_ASTC_6x6_UNORM_BLOCK ||
            format == VK_FORMAT_ASTC_6x6_SRGB_BLOCK ||
            format == VK_FORMAT_ASTC_8x5_UNORM_BLOCK ||
            format == VK_FORMAT_ASTC_8x5_SRGB_BLOCK ||
            format == VK_FORMAT_ASTC_8x6_UNORM_BLOCK ||
            format == VK_FORMAT_ASTC_8x6_SRGB_BLOCK ||
            format == VK_FORMAT_ASTC_8x8_UNORM_BLOCK ||
            format == VK_FORMAT_ASTC_8x8_SRGB_BLOCK ||
            format == VK_FORMAT_ASTC_10x5_UNORM_BLOCK ||
            format == VK_FORMAT_ASTC_10x5_SRGB_BLOCK ||
            format == VK_FORMAT_ASTC_10x6_UNORM_BLOCK ||
            format == VK_FORMAT_ASTC_10x6_SRGB_BLOCK ||
            format == VK_FORMAT_ASTC_10x8_UNORM_BLOCK ||
            format == VK_FORMAT_ASTC_10x8_SRGB_BLOCK ||
            format == VK_FORMAT_ASTC_10x10_UNORM_BLOCK ||
            format == VK_FORMAT_ASTC_10x10_SRGB_BLOCK ||
            format == VK_FORMAT_ASTC_12x10_UNORM_BLOCK ||
            format == VK_FORMAT_ASTC_12x10_SRGB_BLOCK ||
            format == VK_FORMAT_ASTC_12x12_UNORM_BLOCK ||
            format == VK_FORMAT_ASTC_12x12_SRGB_BLOCK);
}

static KTX_error_code KTXAPIENTRY callBack(int mipLevel, int face, int width, int height, int depth, ktx_uint32_t faceLodSize, void* pixels, void* userdata)
{
    auto* callback_data = reinterpret_cast<CallbackData*>(userdata);
    assert(static_cast<size_t>(mipLevel) < callback_data->mipmaps->size() && "Not enough space in the mipmap vector");

    ktx_size_t mipmap_offset = 0;
    auto       result        = ktxTexture_GetImageOffset(callback_data->texture, mipLevel, 0, face, &mipmap_offset);
    if (result != KTX_SUCCESS)
    {
        return result;
    }

    auto& mipmap         = callback_data->mipmaps->at(callback_data->texture->numFaces * mipLevel + face);
    mipmap.level         = mipLevel;
    mipmap.offset        = toUint32(mipmap_offset);
    mipmap.extent.width  = width;
    mipmap.extent.height = height;
    mipmap.extent.depth  = depth;

    return KTX_SUCCESS;
}

static size_t ImageViewHash(const VkImageViewType& view_type, const VkFormat& format, const uint32_t& mip_level, const uint32_t& base_array_layer, const uint32_t& n_mip_levels, const uint32_t& n_array_layers)
{
    size_t                                                 hashValue = 0;
    std::hash<std::underlying_type<VkImageViewType>::type> hasher;

    glm::detail::hash_combine(hashValue, hasher(view_type));
    glm::detail::hash_combine(hashValue, static_cast<std::underlying_type<VkFormat>::type>(format));
    glm::detail::hash_combine(hashValue, mip_level);
    glm::detail::hash_combine(hashValue, base_array_layer);
    glm::detail::hash_combine(hashValue, n_mip_levels);
    glm::detail::hash_combine(hashValue, n_array_layers);
    return hashValue;
}

VkImageType GetImageType(VkImageViewType viewType)
{
    switch (viewType)
    {
        case VK_IMAGE_VIEW_TYPE_1D:
            return VK_IMAGE_TYPE_1D;
        case VK_IMAGE_VIEW_TYPE_2D:
        case VK_IMAGE_VIEW_TYPE_CUBE:
        case VK_IMAGE_VIEW_TYPE_2D_ARRAY:
        case VK_IMAGE_VIEW_TYPE_CUBE_ARRAY:
            return VK_IMAGE_TYPE_2D;
        case VK_IMAGE_VIEW_TYPE_3D:
            return VK_IMAGE_TYPE_3D;
        case VK_IMAGE_VIEW_TYPE_1D_ARRAY:
            return VK_IMAGE_TYPE_1D;
        default:
            return VK_IMAGE_TYPE_MAX_ENUM;
    }
}

VkImageViewType GetViewType(VkImageType type, uint32_t layerCount)
{
    switch (type)
    {
        case VK_IMAGE_TYPE_1D:
            return VK_IMAGE_VIEW_TYPE_1D;
        case VK_IMAGE_TYPE_2D:
            if (layerCount >= 6)
                return VK_IMAGE_VIEW_TYPE_CUBE;
            if (layerCount > 1)
                return VK_IMAGE_VIEW_TYPE_2D_ARRAY;
            return VK_IMAGE_VIEW_TYPE_2D;
        case VK_IMAGE_TYPE_3D:
            return VK_IMAGE_VIEW_TYPE_3D;
        default:
            return VK_IMAGE_VIEW_TYPE_MAX_ENUM;
    }
}

void SgImage::freeImageCpuData()
{
    mCpu.data.clear();
}

VkImageUsageFlags SgImage::defaultGpuImageUsage()
{
    return VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
}

void SgImage::ensureBaseMipMetadata()
{
    if (mCpu.mipMaps.empty())
    {
        mCpu.mipMaps.emplace_back();
    }
    mCpu.mipMaps[0].level  = 0;
    mCpu.mipMaps[0].offset = 0;
    mCpu.mipMaps[0].extent = mCpu.extent;
}

uint32_t SgImage::resolveMipLevelCount() const
{
    if (mMipMode == MipMode::AutoGenerate)
    {
        const uint32_t maxDim = std::max(mCpu.extent.width, mCpu.extent.height);
        return maxDim > 0 ? static_cast<uint32_t>(std::floor(std::log2(maxDim))) + 1 : 1;
    }

    if (mGpu.image)
    {
        return mGpu.image->getMipLevelCount();
    }

    if (!mCpu.mipMaps.empty() && layers > 0)
    {
        const uint32_t levels = static_cast<uint32_t>(mCpu.mipMaps.size() / layers);
        return std::max(1u, levels);
    }

    return 1;
}

VkImageCreateFlags SgImage::resolveImageFlags(VkImageCreateFlags flags, VkImageViewType imageViewType)
{
    setIsCubeMap((imageViewType == VK_IMAGE_VIEW_TYPE_CUBE || imageViewType == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY) || isCubeMap());
    if (isCubeMap())
    {
        flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    }
    return flags;
}

void SgImage::createDeviceImage(Device& device, uint32_t mipLevels, VkImageCreateFlags flags)
{
    mGpu.image = std::make_unique<Image>(device, mCpu.extent, mCpu.format, defaultGpuImageUsage(), VMA_MEMORY_USAGE_GPU_ONLY, VK_SAMPLE_COUNT_1_BIT, mipLevels, layers, flags);
}

void SgImage::createVkImage(Device& device, uint32_t mipLevels, VkImageViewType imageViewType, VkImageCreateFlags flags)
{
    assert(mGpu.image == nullptr && "Image has been created");
    const auto     resolvedFlags     = resolveImageFlags(flags, imageViewType);
    const uint32_t resolvedMipLevels = (mipLevels != 0) ? mipLevels : resolveMipLevelCount();
    createDeviceImage(device, resolvedMipLevels, resolvedFlags);
    createImageView();
}

SgImage::SgImage(Device& device, const std::string& path) : device(device), filePath(path)
{
    mImageOrigin = ImageOrigin::FileBacked;
    loadResources(path);
}

SgImage::SgImage(Device& device, const std::vector<uint8_t>& data, VkExtent3D extent, VkImageViewType viewType, VkFormat format) : device(device)
{
    mImageOrigin = ImageOrigin::MemoryBacked;
    mCpu.data    = data;
    mCpu.format  = format;
    setIsCubeMap(viewType == VK_IMAGE_VIEW_TYPE_CUBE || viewType == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY);
    setExtent(extent);
}

SgImage::SgImage(Device& device, std::vector<uint8_t>&& data, VkExtent3D extent, VkImageViewType viewType, VkFormat format) : device(device)
{
    mImageOrigin = ImageOrigin::MemoryBacked;
    mCpu.data    = std::move(data);
    mCpu.format  = format;
    setIsCubeMap(viewType == VK_IMAGE_VIEW_TYPE_CUBE || viewType == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY);
    setExtent(extent);
}

SgImage::~SgImage()
{
}

SgImage::SgImage(SgImage&& other) : mGpu(std::move(other.mGpu)),
                                    mCpu(std::move(other.mCpu)),
                                    mIsCubeMap(other.mIsCubeMap),
                                    mMipMode(other.mMipMode),
                                    mImageOrigin(other.mImageOrigin),
                                    name(std::move(other.name)),
                                    device(other.device),
                                    filePath(std::move(other.filePath)),
                                    layers(other.layers)
{
    other.mGpu.image = nullptr;
    other.mGpu.imageViews.clear();
}

SgImage::SgImage(Device& device, const std::string& name, const VkExtent3D& extent, VkFormat format, VkImageUsageFlags image_usage, VmaMemoryUsage memory_usage, VkImageViewType viewType, VkSampleCountFlagBits sample_count, uint32_t mipLevels, uint32_t array_layers, VkImageCreateFlags flags) : name(name), device(device), layers(array_layers)
{
    mImageOrigin = ImageOrigin::Created;
    mCpu.format  = format;
    setExtent(extent);

    setIsCubeMap(viewType == VK_IMAGE_VIEW_TYPE_CUBE || viewType == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY);
    if (isCubeMap())
    {
        flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    }

    mGpu.image = std::make_unique<Image>(device, extent, format, image_usage, memory_usage, sample_count, mipLevels, array_layers, flags);
    DebugUtils::SetObjectName(device.getHandle(), reinterpret_cast<uint64_t>(mGpu.image->getHandle()), VK_OBJECT_TYPE_IMAGE, name);
    createImageView();

    auto extent_string       = std::to_string(extent.width) + "x" + std::to_string(extent.height) + "x" + std::to_string(extent.depth);
    auto format_string       = std::to_string(format);
    auto image_usage_string  = std::to_string(image_usage);
    auto memory_usage_string = std::to_string(memory_usage);
    auto sample_count_string = std::to_string(sample_count);
    auto mipLevels_string    = std::to_string(mipLevels);
    auto array_layers_string = std::to_string(array_layers);
    auto flags_string        = std::to_string(flags);
}

uint64_t SgImage::getBufferSize() const
{
    return mCpu.data.size();
}

std::vector<uint8_t>& SgImage::getData()
{
    return mCpu.data;
}

VkExtent3D SgImage::getExtent() const
{
    return mCpu.extent;
}

VkExtent2D SgImage::getExtent2D() const
{
    return {mCpu.extent.width, mCpu.extent.height};
}

Image& SgImage::getVkImage() const
{
    return *mGpu.image;
}

SgImage::ImageViewParams SgImage::normalizeViewParams(VkImageViewType view_type, VkFormat format, uint32_t mip_level, uint32_t base_array_layer, uint32_t n_mip_levels, uint32_t n_array_layers) const
{
    ImageViewParams params{};
    params.mipLevel        = mip_level;
    params.baseArrayLayer  = base_array_layer;
    params.viewType        = view_type;
    params.format          = format;
    params.mipLevelCount   = n_mip_levels;
    params.arrayLayerCount = n_array_layers;

    if (params.viewType == VK_IMAGE_VIEW_TYPE_MAX_ENUM)
    {
        params.viewType = GetViewType(mGpu.image->getImageType(), mGpu.image->getArrayLayerCount());
    }
    if (params.format == VK_FORMAT_UNDEFINED)
    {
        params.format = mGpu.image->getFormat();
    }
    if (params.mipLevelCount == 0)
    {
        params.mipLevelCount = mGpu.image->getMipLevelCount();
    }
    if (params.arrayLayerCount == 0)
    {
        params.arrayLayerCount = layers;
    }

    return params;
}

size_t SgImage::computeViewKey(const ImageViewParams& params) const
{
    return ImageViewHash(params.viewType, params.format, params.mipLevel, params.baseArrayLayer, params.mipLevelCount, params.arrayLayerCount);
}

ImageView& SgImage::getOrCreateImageViewInternal(const ImageViewParams& params) const
{
    const size_t hashValue = computeViewKey(params);
    if (!mGpu.imageViews.contains(hashValue))
    {
        LOGI("No image view found for hash value: {} created", hashValue)
        mGpu.imageViews[hashValue] = std::make_unique<ImageView>(*mGpu.image, params.viewType, params.format, params.mipLevel, params.baseArrayLayer, params.mipLevelCount, params.arrayLayerCount);
        if (!name.empty())
        {
            DebugUtils::SetObjectName(device.getHandle(), reinterpret_cast<uint64_t>(mGpu.imageViews[hashValue]->getHandle()), VK_OBJECT_TYPE_IMAGE_VIEW, name);
        }
    }
    return *mGpu.imageViews.at(hashValue);
}

ImageView& SgImage::getVkImageView(VkImageViewType view_type, VkFormat format, uint32_t mip_level, uint32_t base_array_layer, uint32_t n_mip_levels, uint32_t n_array_layers) const
{
    const auto params = normalizeViewParams(view_type, format, mip_level, base_array_layer, n_mip_levels, n_array_layers);
    return getOrCreateImageViewInternal(params);
}

void SgImage::createImageView(VkImageViewType view_type, VkFormat format, uint32_t mip_level, uint32_t base_array_layer, uint32_t n_mip_levels, uint32_t n_array_layers)
{
    const auto params    = normalizeViewParams(view_type, format, mip_level, base_array_layer, n_mip_levels, n_array_layers);
    const auto hashValue = computeViewKey(params);
    if (mGpu.imageViews.contains(hashValue))
    {
        LOGW("Image view already created for hash value: {}", hashValue);
    }
    mGpu.imageViews[hashValue] = std::make_unique<ImageView>(*mGpu.image, params.viewType, params.format, params.mipLevel, params.baseArrayLayer, params.mipLevelCount, params.arrayLayerCount);
    DebugUtils::SetObjectName(device.getHandle(), reinterpret_cast<uint64_t>(mGpu.imageViews[hashValue]->getHandle()), VK_OBJECT_TYPE_IMAGE_VIEW, name);
}

VkFormat SgImage::getFormat() const
{
    return mCpu.format;
}

const std::vector<Mipmap>& SgImage::getMipMaps() const
{
    return mCpu.mipMaps;
}

const std::vector<std::vector<VkDeviceSize>>& SgImage::getOffsets() const
{
    return mCpu.offsets;
}

uint32_t SgImage::getArrayLayerCount() const
{
    return layers;
}

uint32_t SgImage::getMipLevelCount() const
{
    return resolveMipLevelCount();
}

void SgImage::setArrayLevelCount(uint32_t layers)
{
    SgImage::layers = layers;
}

void SgImage::generateMipMapOnCpu()
{
    if (mCpu.mipMaps.size() > 1 && mCpu.mipMaps[0].isInitialized())
    {
        return;
    }
    if (mMipMode != MipMode::AutoGenerate)
    {
        return;
    }
    assert(mCpu.mipMaps.size() == 1 && "Mipmaps already generated");

    for (uint32_t i = 0; i < layers; i++)
    {
        auto extent      = getExtent();
        auto next_width  = std::max<uint32_t>(1u, extent.width / 2);
        auto next_height = std::max<uint32_t>(1u, extent.height / 2);
        auto channels    = 4u;
        auto next_size   = next_width * next_height * channels;
        auto level       = 0u;
        while (true)
        {
            auto old_size = toUint32(mCpu.data.size());
            mCpu.data.resize(old_size + next_size);

            auto&  prev_mipmap = mCpu.mipMaps.back();
            Mipmap next_mipmap{};
            next_mipmap.level  = level++;
            next_mipmap.offset = old_size;
            next_mipmap.extent = {next_width, next_height, 1u};

            stbir_resize_uint8(mCpu.data.data() + prev_mipmap.offset, prev_mipmap.extent.width, prev_mipmap.extent.height, 0, mCpu.data.data() + next_mipmap.offset, next_mipmap.extent.width, next_mipmap.extent.height, 0, channels);

            mCpu.mipMaps.emplace_back(std::move(next_mipmap));

            next_width  = std::max<uint32_t>(1u, next_width / 2);
            next_height = std::max<uint32_t>(1u, next_height / 2);
            next_size   = next_width * next_height * channels;

            if (next_width <= 1 && next_height <= 1)
            {
                break;
            }
        }
    }
}

void SgImage::generateMipMapOnGpu()
{
}

void SgImage::setExtent(const VkExtent3D& extent3D)
{
    mCpu.extent = extent3D;
    ensureBaseMipMetadata();
}

void SgImage::loadJpgPng(const std::string& path)
{
    int  w = 0, h = 0, comp = 0;
    auto rawData = stbi_load(path.c_str(), &w, &h, &comp, 4);
    if (rawData == nullptr)
    {
        return;
    }

    comp        = 4;
    mCpu.data   = {rawData, rawData + w * h * comp};
    mCpu.format = VK_FORMAT_R8G8B8A8_SRGB;
    stbi_image_free(rawData);

    setExtent({toUint32(w), toUint32(h), 1});
    mMipMode = MipMode::AutoGenerate;
}

void SgImage::loadTtf(const std::string& path)
{
    assert(FileUtils::getFileExt(path) == "ttf");
    ImGuiIO& io = ImGui::GetIO();

    unsigned char* fontData  = nullptr;
    int            texWidth  = 0;
    int            texHeight = 0;
    io.Fonts->GetTexDataAsRGBA32(&fontData, &texWidth, &texHeight);

    mCpu.data   = std::vector<uint8_t>(fontData, fontData + texHeight * texWidth * 4);
    mCpu.format = VK_FORMAT_R8G8B8A8_UNORM;
    setExtent({toUint32(texWidth), toUint32(texHeight), 1});
    mMipMode = MipMode::AutoGenerate;
}

void SgImage::loadKtx(const std::string& path)
{
    ktxTexture* ktxTexture = nullptr;
    ktxResult   result     = ktxTexture_CreateFromNamedFile(path.c_str(), KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, &ktxTexture);
    assert(result == KTX_SUCCESS);

    setExtent({ktxTexture->baseWidth, ktxTexture->baseHeight, 1});
    mCpu.mipMaps.resize(ktxTexture->numLevels * ktxTexture->numFaces);

    CallbackData callbackData{
        .texture = ktxTexture,
        .mipmaps = &mCpu.mipMaps,
    };
    result = ktxTexture_IterateLevelFaces(ktxTexture, callBack, &callbackData);
    assert(result == KTX_SUCCESS);

    layers = ktxTexture->numLayers;
    setIsCubeMap(ktxTexture->isCubemap);
    if (ktxTexture->isCubemap)
    {
        layers = 6;
    }

    ktx_uint8_t* ktxTextureData = ktxTexture_GetData(ktxTexture);
    ktx_size_t   ktxTextureSize = ktxTexture_GetSize(ktxTexture);
    mCpu.data                   = {ktxTextureData, ktxTextureData + ktxTextureSize};
    mCpu.format                 = GetFormatFromOpenGLInternalFormat(ktxTexture->glInternalformat);

    mCpu.offsets.clear();
    if (layers > 1)
    {
        for (uint32_t layer = 0; layer < layers; layer++)
        {
            std::vector<VkDeviceSize> layerOffsets{};
            for (uint32_t level = 0; level < ktxTexture->numLevels; level++)
            {
                ktx_size_t offset = 0;
                if (ktxTexture->isCubemap)
                {
                    result = ktxTexture_GetImageOffset(ktxTexture, level, 0, layer, &offset);
                }
                else
                {
                    result = ktxTexture_GetImageOffset(ktxTexture, level, layer, 0, &offset);
                }
                assert(result == KTX_SUCCESS);
                layerOffsets.push_back(static_cast<VkDeviceSize>(offset));
            }
            mCpu.offsets.push_back(layerOffsets);
        }
    }

    mMipMode = (ktxTexture->numLevels == 1) ? MipMode::AutoGenerate : MipMode::Provided;
    ktxTexture_Destroy(ktxTexture);
}

void SgImage::loadHdr(const std::string& path)
{
    int    width     = 0;
    int    height    = 0;
    int    component = 0;
    float* pixels    = stbi_loadf(path.c_str(), &width, &height, &component, STBI_rgb_alpha);
    if (!pixels)
    {
        return;
    }

    setExtent({toUint32(width), toUint32(height), 1});
    size_t size = static_cast<size_t>(width) * static_cast<size_t>(height) * 4 * sizeof(float);
    mCpu.data.resize(size);
    memcpy(mCpu.data.data(), pixels, size);
    stbi_image_free(pixels);

    mCpu.format = VK_FORMAT_R32G32B32A32_SFLOAT;
    mMipMode    = MipMode::Provided;
}

void SgImage::loadDds(const std::string& path)
{
    auto desc    = ImageIO::loadImage(path);
    mCpu.data    = std::move(desc.data);
    mCpu.format  = desc.format;
    mCpu.mipMaps = desc.mipmaps;
    setExtent(desc.extent);
    mMipMode = desc.needGenerateMipmaps ? MipMode::AutoGenerate : MipMode::Provided;
}

void SgImage::postLoadFormatFixup()
{
    if (isAstc(mCpu.format) && !device.isImageFormatSupported(mCpu.format))
    {
        LOGW("ASTC not supported: decoding {}", name);
        AstcImageHelper::decodeAstcImage(*this);
        mMipMode = MipMode::AutoGenerate;
        ensureBaseMipMetadata();
    }
}

void SgImage::loadResources(const std::string& path)
{
    const auto ext = FileUtils::getFileExt(path);

    mCpu.data.clear();
    mCpu.offsets.clear();
    mCpu.mipMaps = {{}};
    layers       = 1;
    setIsCubeMap(false);

    if (ext == "jpg" || ext == "png")
    {
        loadJpgPng(path);
    }
    else if (ext == "ttf")
    {
        loadTtf(path);
    }
    else if (ext == "ktx")
    {
        loadKtx(path);
    }
    else if (ext == "hdr")
    {
        loadHdr(path);
    }
    else if (ext == "dds")
    {
        loadDds(path);
    }
    else
    {
        LOGE("Unsupported image format: {}", ext);
        return;
    }

    ensureBaseMipMetadata();
    postLoadFormatFixup();
}

bool SgImage::isCubeMap() const
{
    return mIsCubeMap;
}

bool SgImage::needGenerateMipMapOnGpu() const
{
    return mMipMode == MipMode::AutoGenerate;
}

void SgImage::setIsCubeMap(bool _isCube)
{
    mIsCubeMap = _isCube;
}

SgImage::SgImage(Device& device, VkImage handle, const VkExtent3D& extent, VkFormat format, VkImageUsageFlags image_usage, VkSampleCountFlagBits sample_count, VkImageViewType viewType) : device(device)
{
    mImageOrigin = ImageOrigin::ImportedExternal;
    mCpu.format  = format;
    setExtent(extent);
    mMipMode = MipMode::Provided;

    mGpu.image = std::make_unique<Image>(device, handle, extent, format, image_usage, sample_count);
    createImageView(viewType);
}
