#include "RTSceneBuilder.h"

#include "Common/Distrib.hpp"
#include "Core/RenderContext.h"
#include "Raytracing/commons.h"
#include "Scene/SceneLoader/HDRSampling.h"

#include <limits>
#include <numeric>

// static Scene* scene_;

namespace
{
    struct SharedRTSceneCacheEntry
    {
        Scene*                      scene{nullptr};
        std::weak_ptr<RTSceneEntry> entry;
    };

    SharedRTSceneCacheEntry gSharedRTSceneCache;
    SharedRTSceneCacheEntry gSharedRTAccelerationCache;

    struct RTSceneEntryImpl : public RTSceneEntry
    {
        RTSceneEntryImpl(Device& device);
        void           initScene(Scene& scene);
        void           initAccelerationOnly(Scene& scene);
        void           initBuffers(Scene& scene);
        void           buildBLAS();
        void           buildTLAS();
        Accel          createAccel(VkAccelerationStructureCreateInfoKHR& accel);
        Device&        device;
        RenderContext* renderContext{nullptr};
        ~RTSceneEntryImpl();
    };

    RTSceneEntryImpl::RTSceneEntryImpl(Device& device) : device(device)
    {
        renderContext = g_context;
    }

    static VkTransformMatrixKHR toVkTransformMatrix(const glm::mat4& matrix)
    {
        VkTransformMatrixKHR transformMatrix{};
        const auto           tMatrix = glm::transpose(matrix);

        memcpy(transformMatrix.matrix, &tMatrix, sizeof(transformMatrix.matrix));
        return transformMatrix;
    }

    static VkDeviceAddress getAccelerationStructureDeviceAddress(Device& device, VkAccelerationStructureKHR accel)
    {
        VkAccelerationStructureDeviceAddressInfoKHR addressInfo{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
        addressInfo.accelerationStructure = accel;
        return vkGetAccelerationStructureDeviceAddressKHR(device.getHandle(), &addressInfo);
    }

    static SgLight makeDefaultDirectionalLight()
    {
        SgLight light{};
        light.type                      = LIGHT_TYPE::Directional;
        light.name                      = "RT Default Directional";
        light.lightProperties.color     = glm::vec3(1.0f);
        light.lightProperties.intensity = 1.0f;
        light.lightProperties.direction = glm::normalize(glm::vec3(-0.5f, -1.0f, -0.25f));
        return light;
    }

    static bool canBuildEnvironmentSamplingData(const Texture* texture)
    {
        if (!texture || !texture->image)
        {
            return false;
        }

        const auto extent = texture->image->getExtent2D();
        if (extent.width == 0 || extent.height == 0)
        {
            return false;
        }

        if (texture->image->getFormat() != VK_FORMAT_R32G32B32A32_SFLOAT)
        {
            return false;
        }

        const auto& data         = texture->image->getData();
        const auto  requiredSize = static_cast<size_t>(extent.width) * static_cast<size_t>(extent.height) * 4u * sizeof(float);
        return data.size() >= requiredSize;
    }

    static RTLight toRTLightRuntime(Device& device, RTSceneEntry& entry, const SgLight& light, uint32_t lightIndex)
    {
        RTLight rtLight{};
        Scene&  scene = *entry.scene;

        if (light.type == LIGHT_TYPE::Area)
        {
            uint32_t prim_idx    = light.lightProperties.prim_index;
            rtLight.world_matrix = scene.getPrimitives()[prim_idx]->transform.getLocalToWorldMatrix();
            rtLight.prim_idx     = prim_idx;
            rtLight.L            = light.lightProperties.color;
            rtLight.light_type   = RT_LIGHT_TYPE_AREA;
        }
        else if (light.type == LIGHT_TYPE::Point)
        {
            rtLight.position   = light.lightProperties.position;
            rtLight.L          = light.lightProperties.color * light.lightProperties.intensity;
            rtLight.light_type = RT_LIGHT_TYPE_POINT;
        }
        else if (light.type == LIGHT_TYPE::Sky)
        {
            HDRSampling hdrSampling;
            rtLight.world_matrix     = light.lightProperties.world_matrix;
            rtLight.light_texture_id = light.lightProperties.texture_index;
            rtLight.light_type       = RT_LIGHT_TYPE_INFINITE;

            if (rtLight.light_texture_id < scene.getTextures().size())
            {
                Texture* tex = scene.getTextures()[rtLight.light_texture_id].get();
                if (!canBuildEnvironmentSamplingData(tex))
                {
                    LOGW("Skip RT environment alias table for sky light '{}': texture {} has no CPU-side float4 HDR data.",
                         light.name,
                         rtLight.light_texture_id);
                    rtLight.light_type = RT_LIGHT_TYPE_DIRECTIONAL;
                    rtLight.L          = vec3(0.0f);
                    return rtLight;
                }

                auto accel = hdrSampling.createEnvironmentAccel(reinterpret_cast<const float*>(tex->image->getData().data()), tex->image->getExtent2D());
                if (accel.empty())
                {
                    LOGW("Skip RT environment alias table for sky light '{}': environment importance data is empty.",
                         light.name);
                    rtLight.light_type = RT_LIGHT_TYPE_DIRECTIONAL;
                    rtLight.L          = vec3(0.0f);
                    return rtLight;
                }

                entry.infiniteSamplingBuffer = std::make_unique<Buffer>(
                    device,
                    sizeof(EnvAccel) * accel.size(),
                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                    VMA_MEMORY_USAGE_CPU_TO_GPU,
                    accel.data());
                entry.sceneDesc.env_sampling_addr = entry.infiniteSamplingBuffer->getDeviceAddress();
                entry.sceneDesc.envmap_idx        = lightIndex;
            }
        }
        else if (light.type == LIGHT_TYPE::Directional)
        {
            rtLight.L          = light.lightProperties.color * light.lightProperties.intensity;
            rtLight.direction  = light.lightProperties.direction;
            rtLight.position   = light.lightProperties.position;
            rtLight.light_type = RT_LIGHT_TYPE_DIRECTIONAL;
        }

        return rtLight;
    }

    static std::vector<RTLight> packRTLights(Device& device, RTSceneEntry& entry, const std::vector<SgLight>& sceneLights)
    {
        entry.sceneDesc.envmap_idx        = static_cast<uint32_t>(-1);
        entry.sceneDesc.env_sampling_addr = 0;

        std::vector<RTLight> packed;
        packed.reserve(sceneLights.size());
        for (uint32_t i = 0; i < sceneLights.size(); ++i)
        {
            packed.emplace_back(toRTLightRuntime(device, entry, sceneLights[i], i));
        }
        return packed;
    }

    static void rebuildRuntimeLights(Device& device, RTSceneEntry& entry)
    {
        static bool s_logged_emissive_once = false;
        if (!entry.scene)
        {
            return;
        }

        Scene*               scene = entry.scene;
        std::vector<SgLight> rtSceneLights;
        rtSceneLights.reserve(scene->getLights().size());
        for (const auto& light : scene->getLights())
        {
            if (isLightVisibleInRayTracing(light))
            {
                rtSceneLights.push_back(light);
            }
        }
        if (scene->getName().find("bistro") != std::string::npos)
        {
            rtSceneLights.clear();
        }

        uint32_t emissivePrimitiveCount = 0;
        for (size_t i = 0; i < entry.primitives.size(); ++i)
        {
            auto& primitive = entry.primitives[i];
            if (primitive.light_index >= rtSceneLights.size())
            {
                primitive.light_index = std::numeric_limits<uint32_t>::max();
            }

            if (primitive.material_index < entry.materials.size() &&
                entry.materials[primitive.material_index].emissiveFactor != vec3(0.0f))
            {
                if (!s_logged_emissive_once)
                {
                    const vec3 emissive = entry.materials[primitive.material_index].emissiveFactor;
                    LOGI("RT emissive material found: prim_idx={}, material_idx={}, emissive=({}, {}, {})",
                         i,
                         primitive.material_index,
                         emissive.x,
                         emissive.y,
                         emissive.z);
                }
                emissivePrimitiveCount++;

                SgLight areaLight{};
                areaLight.type                       = LIGHT_TYPE::Area;
                areaLight.name                       = "Emissive Area";
                areaLight.lightProperties.color      = entry.materials[primitive.material_index].emissiveFactor;
                areaLight.lightProperties.prim_index = static_cast<uint32_t>(i);
                primitive.light_index                = static_cast<uint32_t>(rtSceneLights.size());
                rtSceneLights.emplace_back(areaLight);
            }
        }

        if (!s_logged_emissive_once)
        {
            if (emissivePrimitiveCount == 0)
            {
                LOGI("RT emissive material check: no emissive materials found in primitives.");
            }
            else
            {
                LOGI("RT emissive material check: {} emissive primitive(s) found.", emissivePrimitiveCount);
            }
            s_logged_emissive_once = true;
        }

        if (rtSceneLights.empty())
        {
            rtSceneLights.emplace_back(makeDefaultDirectionalLight());
        }

        entry.lights.clear();
        entry.lights.reserve(rtSceneLights.size());
        for (uint32_t i = 0; i < rtSceneLights.size(); ++i)
        {
            entry.lights.emplace_back(rtSceneLights[i]);
        }

        auto               packedLights    = packRTLights(device, entry, entry.lights);
        const VkDeviceSize lightBufferSize = sizeof(RTLight) * packedLights.size();
        if (!entry.rtLightBuffer || entry.rtLightBuffer->getSize() < lightBufferSize)
        {
            entry.rtLightBuffer = std::make_unique<Buffer>(
                device,
                lightBufferSize,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                VMA_MEMORY_USAGE_CPU_TO_GPU,
                packedLights.data());
        }
        else
        {
            entry.rtLightBuffer->uploadData(packedLights.data(), lightBufferSize, 0);
        }

        entry.sceneDescBuffer->uploadData(&entry.sceneDesc, sizeof(SceneDesc), 0);
        entry.primitiveMeshBuffer->uploadData(entry.primitives.data(), sizeof(RTPrimitive) * entry.primitives.size(), 0);
    }

    Accel RTSceneEntryImpl::createAccel(VkAccelerationStructureCreateInfoKHR& accel)
    {
        Accel result_accel;
        result_accel.buffer = std::make_unique<Buffer>(device, accel.size, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VMA_MEMORY_USAGE_GPU_ONLY);
        accel.buffer        = result_accel.buffer->getHandle();
        // Create the acceleration structure
        VK_CHECK_RESULT(vkCreateAccelerationStructureKHR(device.getHandle(), &accel, nullptr, &result_accel.accel));
        return result_accel;
    }

    RTSceneEntryImpl::~RTSceneEntryImpl()
    {
        for (auto& blas : blases)
        {
            vkDestroyAccelerationStructureKHR(device.getHandle(), blas.accel, nullptr);
        }
        vkDestroyAccelerationStructureKHR(device.getHandle(), tlas.accel, nullptr);
    }

    void RTSceneEntryImpl::initScene(Scene& scene_)
    {
        scene = &scene_;

        indexBuffer  = &scene->getIndexBuffer();
        uvBuffer     = &scene->getVertexBuffer(TEXCOORD_ATTRIBUTE_NAME);
        normalBuffer = &scene->getVertexBuffer(NORMAL_ATTRIBUTE_NAME);
        vertexBuffer = &scene->getVertexBuffer(POSITION_ATTRIBUTE_NAME);

        if (!scene->getRTMaterials().empty())
            materials = scene->getRTMaterials();
        else
            for (const auto& material : scene->getGltfMaterials())
            {
                RTMaterial rtMaterial{};
                rtMaterial.albedo         = material.pbrBaseColorFactor;
                rtMaterial.texture_id     = material.pbrBaseColorTexture;
                rtMaterial.emissiveFactor = material.emissiveFactor;
                materials.push_back(rtMaterial);
            }

        std::vector<SgLight> rtSceneLights;
        rtSceneLights.reserve(scene->getLights().size());
        for (const auto& light : scene->getLights())
        {
            if (isLightVisibleInRayTracing(light))
            {
                rtSceneLights.push_back(light);
            }
        }
        if (scene->getName().find("bistro") != std::string::npos)
        {
            rtSceneLights.clear();
        }

        for (auto& primitive : scene->getPrimitives())
        {
            primitives.push_back(RTPrimitive{
                .material_index = primitive->materialIndex,
                .vertex_offset  = primitive->firstVertex,
                .vertex_count   = primitive->vertexCount,
                .index_offset   = primitive->firstIndex,
                .index_count    = primitive->indexCount,
                .light_index    = primitive->lightIndex,
                .world_matrix   = primitive->transform.getLocalToWorldMatrix(),
            });
            if (primitives.back().light_index >= rtSceneLights.size())
            {
                primitives.back().light_index = std::numeric_limits<uint32_t>::max();
            }
            if (materials[primitives.back().material_index].emissiveFactor != vec3(0.0f))
            {
                SgLight areaLight{};
                areaLight.type                       = LIGHT_TYPE::Area;
                areaLight.name                       = "Emissive Area";
                areaLight.lightProperties.color      = materials[primitives.back().material_index].emissiveFactor;
                areaLight.lightProperties.prim_index = toUint32(primitives.size()) - 1;
                primitives.back().light_index        = static_cast<uint32_t>(rtSceneLights.size());
                rtSceneLights.emplace_back(areaLight);
            }
        }

        if (rtSceneLights.empty())
        {
            LOGI("No lights in scene for ray tracing. Adding local default directional light.");
            rtSceneLights.emplace_back(makeDefaultDirectionalLight());
        }

        textures.resize(scene->getTextures().size());
        std::ranges::transform(scene->getTextures().begin(), scene->getTextures().end(), textures.begin(), [](const auto& texture)
                               { return texture.get(); });

        // primitives.resize(1);

        buildBLAS();

        buildTLAS();

        std::unordered_map<uint32_t, std::unique_ptr<Buffer>> primAreaBuffers{};

        struct PC
        {
            uint32_t index_offset;
            uint32_t index_count;
            uint64_t vertex_address;
            uint64_t index_address;
            mat4     model;
        };

        //  RenderGraph graph(device);

        sceneDesc.envmap_idx = static_cast<uint32_t>(-1);
        for (const auto& light : rtSceneLights)
        {
            lights.push_back(light);
        }

        auto packedLights   = packRTLights(device, *this, lights);
        primitiveMeshBuffer = std::make_unique<Buffer>(device, sizeof(RTPrimitive) * primitives.size(), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU, primitives.data());
        materialsBuffer     = std::make_unique<Buffer>(device, sizeof(RTMaterial) * materials.size(), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU, materials.data());
        rtLightBuffer       = std::make_unique<Buffer>(device, sizeof(RTLight) * packedLights.size(), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU, packedLights.data());

        sceneUboBuffer           = std::make_unique<Buffer>(device, sizeof(SceneUbo), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU);
        sceneDesc.vertex_addr    = vertexBuffer->getDeviceAddress();
        sceneDesc.index_addr     = indexBuffer->getDeviceAddress(),
        sceneDesc.normal_addr    = normalBuffer->getDeviceAddress(),
        sceneDesc.uv_addr        = uvBuffer->getDeviceAddress(),
        sceneDesc.material_addr  = materialsBuffer->getDeviceAddress(),
        sceneDesc.prim_info_addr = primitiveMeshBuffer->getDeviceAddress();
        sceneDescBuffer          = std::make_unique<Buffer>(device, sizeof(SceneDesc), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU, &sceneDesc);
    }

    void RTSceneEntryImpl::initAccelerationOnly(Scene& scene_)
    {
        scene = &scene_;

        indexBuffer  = &scene->getIndexBuffer();
        vertexBuffer = &scene->getVertexBuffer(POSITION_ATTRIBUTE_NAME);

        for (auto& primitive : scene->getPrimitives())
        {
            primitives.push_back(RTPrimitive{
                .material_index = primitive->materialIndex,
                .vertex_offset  = primitive->firstVertex,
                .vertex_count   = primitive->vertexCount,
                .index_offset   = primitive->firstIndex,
                .index_count    = primitive->indexCount,
                .light_index    = std::numeric_limits<uint32_t>::max(),
                .world_matrix   = primitive->transform.getLocalToWorldMatrix(),
            });
        }

        buildBLAS();
        buildTLAS();
    }

    void RTSceneEntryImpl::initBuffers(Scene& scene)
    {
        bool     useStagingBuffer   = true;
        uint32_t positionBufferSize = 0;
        uint32_t indexBufferSize    = 0;
        for (const auto& primitive : scene.getPrimitives())
        {
            if (primitive->getVertexAttribute(POSITION_ATTRIBUTE_NAME))
                positionBufferSize += primitive->getVertexBuffer(POSITION_ATTRIBUTE_NAME).getSize();
            indexBufferSize += primitive->getIndexBuffer().getSize();
        }
        vertexBuffer = new Buffer(device, positionBufferSize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_GPU_ONLY);
        indexBuffer  = new Buffer(device, indexBufferSize, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_GPU_ONLY);
        normalBuffer = new Buffer(device, positionBufferSize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_GPU_ONLY);

        const auto uvBufferSize = positionBufferSize * 2 / 3;
        uvBuffer                = new Buffer(device, uvBufferSize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_GPU_ONLY);

        std::unique_ptr<Buffer>             stagingVertexBuffer{nullptr}, stagingIndexBuffer{nullptr};
        static constexpr VkBufferUsageFlags buffer_usage_flags = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        const VkBufferUsageFlags            staging_flags      = useStagingBuffer ? VK_BUFFER_USAGE_TRANSFER_SRC_BIT : buffer_usage_flags;

        auto commandBuffer = device.createCommandBuffer(VK_COMMAND_BUFFER_LEVEL_PRIMARY, true);

        std::vector<VkBufferCopy> bufferCopies;
        uint32                    vertexBufferOffset{0}, indexBufferOffset{0}, uvBufferOffset{0}, normalBufferOffset{0};

        uint32 vertexOffset{0}, indexOffset{0}, normalOffset{0};

        auto copyBuffer = [&](Buffer& dstBuffer, const Buffer& srcBuffer, uint32_t& offset)
        {
            VkBufferCopy copy{.srcOffset = 0, .dstOffset = offset, .size = srcBuffer.getSize()};
            vkCmdCopyBuffer(commandBuffer.getHandle(), srcBuffer.getHandle(), dstBuffer.getHandle(), 1, &copy);
            offset += srcBuffer.getSize();///stride;
        };

        for (auto& primitive : scene.getPrimitives())
        {

            primitives.emplace_back(RTPrimitive{.material_index = primitive->materialIndex, .vertex_offset = vertexOffset, .vertex_count = primitive->vertexCount, .index_offset = indexOffset, .index_count = primitive->indexCount, .world_matrix = primitive->getTransformMatrix()});

            copyBuffer(*vertexBuffer, primitive->getVertexBuffer(POSITION_ATTRIBUTE_NAME), vertexBufferOffset);
            copyBuffer(*indexBuffer, primitive->getIndexBuffer(), indexBufferOffset);
            copyBuffer(*normalBuffer, primitive->getVertexBuffer(NORMAL_ATTRIBUTE_NAME), normalBufferOffset);
            copyBuffer(*uvBuffer, primitive->getVertexBuffer(TEXCOORD_ATTRIBUTE_NAME), uvBufferOffset);

            vertexOffset += primitive->vertexCount;
            indexOffset += primitive->indexCount;
        }

        renderContext->submit(commandBuffer);
    }

    void RTSceneEntryImpl::buildBLAS()
    {
        std::vector<BlasInput> blasInputs;

        // scene->IteratePrimitives([&blasInputs](const Primitive & primitive)
        // {
        //     blasInputs.emplace_back(toVkGeometry(primitive));
        // });
        for (uint32 i = 0; i < primitives.size(); i++)
        {
            auto& primitive = primitives[i];

            VkAccelerationStructureGeometryKHR accelerationStructureGeometry{};
            accelerationStructureGeometry.sType                                       = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
            accelerationStructureGeometry.geometryType                                = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
            accelerationStructureGeometry.geometry.triangles.sType                    = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
            accelerationStructureGeometry.geometry.triangles.vertexFormat             = VK_FORMAT_R32G32B32_SFLOAT;
            accelerationStructureGeometry.geometry.triangles.vertexData.deviceAddress = vertexBuffer->getDeviceAddress() + primitive.vertex_offset * sizeof(glm::vec3);
            // accelerationStructureGeometry.geometry.triangles.vertexData.deviceAddress = scene_->getPrimitives()[i]->vertfexBuffers.at("position")->getDeviceAddress();
            accelerationStructureGeometry.geometry.triangles.maxVertex                 = primitive.vertex_count;
            accelerationStructureGeometry.geometry.triangles.vertexStride              = sizeof(glm::vec3);
            accelerationStructureGeometry.geometry.triangles.indexType                 = VK_INDEX_TYPE_UINT32;
            accelerationStructureGeometry.geometry.triangles.indexData.deviceAddress   = indexBuffer->getDeviceAddress() + primitive.index_offset * sizeof(uint32_t);
            accelerationStructureGeometry.geometry.triangles.transformData.hostAddress = nullptr;

            VkAccelerationStructureBuildRangeInfoKHR accelerationStructureBuildRangeInfo{};
            accelerationStructureBuildRangeInfo.primitiveCount  = primitive.index_count / 3;
            accelerationStructureBuildRangeInfo.primitiveOffset = 0;
            accelerationStructureBuildRangeInfo.firstVertex     = 0;
            accelerationStructureBuildRangeInfo.transformOffset = 0;

            blasInputs.emplace_back(BlasInput{{accelerationStructureGeometry}, {accelerationStructureBuildRangeInfo}});
        }

        uint32_t nBlas = toUint32(blasInputs.size());
        // nBlas = 8;

        std::vector<VkAccelerationStructureBuildGeometryInfoKHR> buildGeometryInfos(nBlas, {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR});
        std::vector<VkAccelerationStructureBuildSizesInfoKHR>    sizeInfos(nBlas, {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR});
        std::vector<Accel>                                       accels(nBlas);
        std::vector<std::unique_ptr<Buffer>>                     scratchBuffers(nBlas);

        VkDeviceSize maxScratchBufferSize = 0;
        for (uint32_t i = 0; i < nBlas; i++)
        {
            buildGeometryInfos[i].geometryCount = blasInputs[i].geometry.size();
            buildGeometryInfos[i].pGeometries   = blasInputs[i].geometry.data();
            buildGeometryInfos[i].flags         = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
            buildGeometryInfos[i].mode          = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
            buildGeometryInfos[i].type          = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;

            std::vector<uint32_t> maxPrimCount(blasInputs[i].range.size());
            for (auto tt = 0; tt < blasInputs[i].range.size(); tt++)
            {
                maxPrimCount[tt] = blasInputs[i].range[tt].primitiveCount;
            }

            vkGetAccelerationStructureBuildSizesKHR(device.getHandle(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &buildGeometryInfos[i], maxPrimCount.data(), &sizeInfos[i]);
            scratchBuffers[i] = std::make_unique<Buffer>(device, sizeInfos[i].buildScratchSize, VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VMA_MEMORY_USAGE_GPU_ONLY);
        }

        // Buffer scratchBuffer(*device,maxScratchBufferSize,VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,VMA_MEMORY_USAGE_GPU_ONLY);
        // VkDeviceSize scratchAddress = scratchBuffer.getDeviceAddress();

        std::vector<uint32_t> indices;// Indices of the BLAS to create
        VkDeviceSize          batchSize{0};
        VkDeviceSize          batchLimit{256'000'000};// 256 MB

        auto commandBuffer = device.createCommandBuffer(VK_COMMAND_BUFFER_LEVEL_PRIMARY, true);
        for (uint32_t i = 0; i < nBlas; i++)
        {
            indices.push_back(i);
            batchSize += sizeInfos[i].accelerationStructureSize;
            if (batchSize >= batchLimit || i == nBlas - 1)
            {

                for (const auto& blasIdx : indices)
                {
                    VkAccelerationStructureCreateInfoKHR createInfo{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
                    createInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
                    createInfo.size = sizeInfos[blasIdx].accelerationStructureSize;// Will be used to allocate memory.

                    accels[blasIdx]                                       = createAccel(createInfo);
                    buildGeometryInfos[blasIdx].dstAccelerationStructure  = accels[blasIdx].accel;
                    buildGeometryInfos[blasIdx].scratchData.deviceAddress = scratchBuffers[blasIdx]->getDeviceAddress();
                    // BuildInfo #2 part
                    // buildAs[idx].build_info.dstAccelerationStructure = buildAs[idx].as.accel;  // Setting where the build lands
                    // buildAs[idx].build_info.scratchData.deviceAddress =
                    // All build are using the same scratch buffer
                    // Building the bottom-level-acceleration-structure
                    const VkAccelerationStructureBuildRangeInfoKHR* range_info = blasInputs[blasIdx].range.data();
                    vkCmdBuildAccelerationStructuresKHR(commandBuffer.getHandle(), 1, &buildGeometryInfos[blasIdx], &range_info);
                    //break;
                }

                batchSize = 0;
                indices.clear();
            }
        }

        renderContext->submit(commandBuffer);

        blases = std::move(accels);
    }

    void RTSceneEntryImpl::buildTLAS()
    {
        auto cmdBuffer = device.createCommandBuffer(VK_COMMAND_BUFFER_LEVEL_PRIMARY, true);

        std::vector<TlasInput> tlasInputs;

        uint primCount = toUint32(primitives.size());
        for (uint32_t i = 0; i < primCount; i++)
        {
            VkAccelerationStructureInstanceKHR instance{};
            instance.transform                              = toVkTransformMatrix(primitives[i].world_matrix);
            instance.instanceCustomIndex                    = i;
            instance.mask                                   = 0xFF;
            instance.instanceShaderBindingTableRecordOffset = 0;
            instance.flags                                  = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
            instance.accelerationStructureReference         = getAccelerationStructureDeviceAddress(device, blases[i].accel);
            tlasInputs.emplace_back(instance);
        }

        uint32_t instanceCount = toUint32(tlasInputs.size());

        //Allocate instance Buffer
        auto stagingBuffer = std::make_unique<Buffer>(device, sizeof(TlasInput) * tlasInputs.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU, tlasInputs.data());

        auto instanceBuffer = Buffer::FromBuffer(device, cmdBuffer, *stagingBuffer, VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);

        const auto instanceBufferAddress = instanceBuffer->getDeviceAddress();

        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        vkCmdPipelineBarrier(cmdBuffer.getHandle(), VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &barrier, 0, nullptr, 0, nullptr);

        VkAccelerationStructureGeometryInstancesDataKHR instances_vk{
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR};
        instances_vk.data.deviceAddress = instanceBufferAddress;

        //Create topAs Geom
        VkAccelerationStructureGeometryKHR topASGeometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
        topASGeometry.geometryType       = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        topASGeometry.geometry.instances = instances_vk;

        //Get size info of build TLAS
        VkAccelerationStructureBuildGeometryInfoKHR build_info{
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
        build_info.flags         = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        build_info.geometryCount = 1;
        build_info.pGeometries   = &topASGeometry;
        build_info.mode =
            VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        build_info.type                     = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
        build_info.srcAccelerationStructure = VK_NULL_HANDLE;

        VkAccelerationStructureBuildSizesInfoKHR size_info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
        vkGetAccelerationStructureBuildSizesKHR(device.getHandle(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build_info, &instanceCount, &size_info);

        //Create TLAS
        VkAccelerationStructureCreateInfoKHR create_info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
        create_info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
        create_info.size = size_info.accelerationStructureSize;
        tlas             = createAccel(create_info);

        //Build TLAS
        auto                      scratchBuffer = std::make_unique<Buffer>(device, size_info.buildScratchSize, VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VMA_MEMORY_USAGE_GPU_ONLY);
        VkBufferDeviceAddressInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, scratchBuffer->getHandle()};
        VkDeviceAddress           scratchAddress = vkGetBufferDeviceAddress(device.getHandle(), &bufferInfo);

        // Update build information
        build_info.srcAccelerationStructure  = VK_NULL_HANDLE;
        build_info.dstAccelerationStructure  = tlas.accel;
        build_info.scratchData.deviceAddress = scratchAddress;

        // Build Offsets info: n instances
        VkAccelerationStructureBuildRangeInfoKHR        buildOffsetInfo{instanceCount, 0, 0, 0};
        const VkAccelerationStructureBuildRangeInfoKHR* pBuildOffsetInfo = &buildOffsetInfo;

        // Build the TLAS
        vkCmdBuildAccelerationStructuresKHR(cmdBuffer.getHandle(), 1, &build_info, &pBuildOffsetInfo);

        renderContext->submit(cmdBuffer);
    }

}// namespace

std::shared_ptr<RTSceneEntry> RTSceneBuilder::build(Device& device, Scene& scene)
{
    return build(device, scene, RTSceneResourceFlags::Full);
}

std::shared_ptr<RTSceneEntry> RTSceneBuilder::build(Device& device, Scene& scene, RTSceneResourceFlags flags)
{
    if (flags == RTSceneResourceFlags::AccelerationStructures)
    {
        return buildAccelerationOnly(device, scene);
    }

    if (gSharedRTSceneCache.scene == &scene)
    {
        if (auto cached = gSharedRTSceneCache.entry.lock())
        {
            return cached;
        }
    }

    auto result = std::make_shared<RTSceneEntryImpl>(device);
    result->initScene(scene);
    gSharedRTSceneCache.scene = &scene;
    gSharedRTSceneCache.entry = result;
    return result;
}

std::shared_ptr<RTSceneEntry> RTSceneBuilder::buildAccelerationOnly(Device& device, Scene& scene)
{
    if (gSharedRTAccelerationCache.scene == &scene)
    {
        if (auto cached = gSharedRTAccelerationCache.entry.lock())
        {
            return cached;
        }
    }

    auto result = std::make_shared<RTSceneEntryImpl>(device);
    result->initAccelerationOnly(scene);
    gSharedRTAccelerationCache.scene = &scene;
    gSharedRTAccelerationCache.entry = result;
    return result;
}

void RTSceneBuilder::syncLights(Device& device, RTSceneEntry& entry)
{
    rebuildRuntimeLights(device, entry);
}
