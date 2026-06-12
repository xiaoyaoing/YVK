#pragma once

#include "Core/RayTracing/Accel.h"
#include "Raytracing/commons.h"
#include "Scene/Scene.h"

#include <cstdint>

enum class RTSceneResourceFlags : uint32_t
{
    None                   = 0,
    AccelerationStructures = 1u << 0u,
    Materials              = 1u << 1u,
    Lights                 = 1u << 2u,
    EnvironmentSampling    = 1u << 3u,
    SceneBuffers           = 1u << 4u,
    Full                   = (1u << 0u) | (1u << 1u) | (1u << 2u) | (1u << 3u) | (1u << 4u),
};

inline RTSceneResourceFlags operator|(RTSceneResourceFlags lhs, RTSceneResourceFlags rhs)
{
    return static_cast<RTSceneResourceFlags>(static_cast<uint32_t>(lhs) | static_cast<uint32_t>(rhs));
}

struct BlasInput
{
    std::vector<VkAccelerationStructureGeometryKHR>       geometry;
    std::vector<VkAccelerationStructureBuildRangeInfoKHR> range;
};

using TlasInput = VkAccelerationStructureInstanceKHR;

struct RTSceneEntry
{
    Scene*  scene{nullptr};
    Buffer* vertexBuffer{nullptr};
    Buffer* normalBuffer{nullptr};
    Buffer* uvBuffer{nullptr};
    Buffer* indexBuffer{nullptr};

    std::shared_ptr<Buffer> materialsBuffer{nullptr};
    std::shared_ptr<Buffer> sceneDescBuffer{nullptr};
    std::shared_ptr<Buffer> primitiveMeshBuffer{nullptr};
    std::shared_ptr<Buffer> rtLightBuffer{nullptr};
    std::shared_ptr<Buffer> infiniteSamplingBuffer{nullptr};

    std::vector<Buffer>                                        transformBuffers{};
    std::unordered_map<std::uint32_t, std::unique_ptr<Buffer>> primAreaBuffers{};
    std::shared_ptr<Buffer>                                    sceneUboBuffer{nullptr};

    std::vector<Accel> blases;
    Accel              tlas;

    std::vector<SgLight>     lights;
    std::vector<RTPrimitive> primitives;
    std::vector<RTMaterial>  materials;
    std::vector<Texture*>    textures{};

    SceneDesc sceneDesc;
    bool      primAreaBuffersInitialized{false};

    virtual ~RTSceneEntry() = default;
};
