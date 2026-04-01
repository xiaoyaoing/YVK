#pragma once
#include "Common/JsonUtil.h"

#include <vec3.hpp>
#include <gtc/quaternion.hpp>

struct DDGIConfig {
    float      hysteresis         = 0.98f;
    int        rays_per_probe     = 256;
    float      depth_sharpness    = 50.0f;
    float      normal_bias        = 0.1f;
    float      view_bias          = 0.1f;
    float      backface_ratio     = 0.1f;
    float      probe_distance     = 2.f;
    float      min_frontface_dist = 0.1f;
    float      max_distance;
    glm::ivec3 probe_counts;
    glm::vec3  probe_start_position;
    int        irradiance_texel_count       = 8;
    int        distance_texel_count         = 16;
    int        inner_irradiance_texel_count = 6;
    int        inner_distance_texel_count   = 14;
    bool       use_rt_gbuffer;
};

struct PathTracingConfig {
    int  min_depth    = 1;
    int  max_depth    = 5;
    bool sample_bsdf  = true;
    bool sample_light = true;
};

enum EIntegraotrType {
    ePathTracing,
    eDDGI,
    eRestirDI,
};

std::string to_string(EIntegraotrType type);

class RTConfing {
public:
    RTConfing() = default;
    DDGIConfig        getDDGIConfig() const;
    PathTracingConfig getPathTracingConfig() const;
    EIntegraotrType   getIntegratorType() const;
    std::string       getScenePath() const;
    glm::vec3         getSceneScale() const;
    glm::quat         getSceneRotation() const;
    glm::vec3         getSceneTranslation() const;
    RTConfing(const Json& json);
    RTConfing(const std::string& path);
    void init();
    int  getWindowWidth() const;
    int  getWindowHeight() const;

protected:
    DDGIConfig        ddgiConfig{};
    PathTracingConfig pathTracingConfig{};
    EIntegraotrType   mIntegratorType{eRestirDI};
    // SceneLoadingConfig sceneLoadingConfig{};
    std::string scenePath;
    glm::vec3   sceneScale{1.0f};
    glm::quat   sceneRotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3   sceneTranslation{0.0f};
    int         window_width  = 1920;
    int         window_height = 1080;
    Json        json;
};
