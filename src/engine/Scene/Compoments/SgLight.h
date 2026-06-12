#pragma once
#include <string>

enum class LIGHT_TYPE : uint8_t
{
    Directional = 0,
    Point       = 1,
    Spot        = 2,
    Area        = 3,
    Sky         = 4,
    // Insert new light type here
    Max
};

enum class LightVisibility : uint32_t
{
    None       = 0u,
    Raster     = 1u << 0,
    RayTracing = 1u << 1,
    All        = Raster | RayTracing
};

inline LightVisibility operator|(LightVisibility lhs, LightVisibility rhs)
{
    return static_cast<LightVisibility>(static_cast<uint32_t>(lhs) | static_cast<uint32_t>(rhs));
}

inline LightVisibility operator&(LightVisibility lhs, LightVisibility rhs)
{
    return static_cast<LightVisibility>(static_cast<uint32_t>(lhs) & static_cast<uint32_t>(rhs));
}

inline bool any(LightVisibility visibility)
{
    return static_cast<uint32_t>(visibility) != 0u;
}

enum class ShadowMode : uint32_t
{
    ShadowMap        = 0,
    SingleShadowMap  = 1,
    VirtualShadowMap = 2,
    InlineRayTracing = 3,
    Disabled         = 4
};

struct DirectionalLightShadowDesc
{
    glm::mat4 view;   // 16
    glm::mat4 proj;   // 32
    float     zNear;  // 36
    float     zFar;   // 40
    glm::vec2 padding;// 48
};

constexpr uint32_t MAX_SHADOW_CASCADES     = 4;
constexpr uint32_t POINT_SHADOW_FACE_COUNT = 6;

struct CascadeShadowDesc
{
    glm::mat4 cascade_matrices[MAX_SHADOW_CASCADES]{glm::mat4(1.0f), glm::mat4(1.0f), glm::mat4(1.0f), glm::mat4(1.0f)};
    glm::vec4 cascade_splits{0.0f};
    glm::vec4 cascade_shadow_indices{glm::vec4(-1.0f)};
    glm::vec4 cascade_depth_params{0.0f};
};

struct PointShadowDesc
{
    glm::mat4 face_matrices[POINT_SHADOW_FACE_COUNT]{
        glm::mat4(1.0f),
        glm::mat4(1.0f),
        glm::mat4(1.0f),
        glm::mat4(1.0f),
        glm::mat4(1.0f),
        glm::mat4(1.0f)};
    glm::vec4 face_shadow_indices0{glm::vec4(-1.0f)};
    glm::vec4 face_shadow_indices1{glm::vec4(-1.0f)};
    glm::vec4 params{0.0f};
};

struct LightProperties
{
    glm::vec3 direction{0.0f, 0.0f, -1.0f};

    glm::vec3 position;

    glm::vec3 color{1.0f, 1.0f, 1.0f};
    glm::vec3 power{0, 0, 0};

    float intensity{1.0f};

    float range{0.0f};

    float inner_cone_angle{0.0f};

    float outer_cone_angle{0.0f};

    int shadow_index{-1};

    uint32_t  prim_index{0};
    uint32_t  texture_index{0};
    glm::mat4 world_matrix{1.0f};
    glm::mat4 shadow_matrix{1.0f};

    bool use_shadow{true};
    int  shadow_camera_index{-1};

    DirectionalLightShadowDesc shadow_desc;
    CascadeShadowDesc          csm_desc;
    PointShadowDesc            point_shadow_desc;
};

struct SgLight
{
    std::string     name{};
    LIGHT_TYPE      type;
    LightProperties lightProperties;
    LightVisibility visibility{LightVisibility::All};
};

inline bool isLightVisibleInRaster(const SgLight& light)
{
    return any(light.visibility & LightVisibility::Raster);
}

inline bool isLightVisibleInRayTracing(const SgLight& light)
{
    return any(light.visibility & LightVisibility::RayTracing);
}

struct alignas(16) LightUib
{
    glm::vec4                  color{0};    // color.w represents light intensity
    glm::vec4                  position{0}; // position.w represents type of light
    glm::vec4                  direction{0};// direction.w represents range
    glm::vec4                  info{0};
    glm::mat4                  shadow_matrix{1.0f};// (only used for directional and spot lights)
    DirectionalLightShadowDesc shadow_desc;        // (only used for directional lights)
    CascadeShadowDesc          csm_desc;           // (only used for directional lights)
    PointShadowDesc            point_shadow_desc;  // (only used for point lights)
    // (only used for spot lights) info.x represents light inner cone angle, info.y represents light outer cone angle
};

#define MAX_DEFERRED_LIGHT_COUNT 32

struct alignas(16) DeferredLights
{
    LightUib directionalLights[MAX_DEFERRED_LIGHT_COUNT];
    LightUib pointLights[MAX_DEFERRED_LIGHT_COUNT];
    LightUib spotLights[MAX_DEFERRED_LIGHT_COUNT];
};

struct LightingState
{
    std::vector<SgLight> directionalLights;
    std::vector<SgLight> pointLights;
    std::vector<SgLight> spotLights;

    std::unique_ptr<Buffer> buffer{nullptr};
    void                    addLight(const SgLight& light);
};

inline void LightingState::addLight(const SgLight& light)
{
    switch (light.type)
    {
        case LIGHT_TYPE::Directional:
            directionalLights.push_back(light);
            break;
        case LIGHT_TYPE::Point:
            pointLights.push_back(light);
            break;
        case LIGHT_TYPE::Spot:
            spotLights.push_back(light);
            break;
        case LIGHT_TYPE::Max:
        default:
            LOGE("Light type not supported")
    }
}

// TODO: clean up light data layout.
class Light
{
};
