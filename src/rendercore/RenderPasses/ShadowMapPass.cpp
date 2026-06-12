#include "ShadowMapPass.h"

#include "Common/ResourceCache.h"
#include "Common/VkCommon.h"
#include "Core/CommandRecorder.h"
#include "Core/RenderContext.h"
#include "Core/View.h"
#include "Core/math.h"
#include "Common/Log.h"
#include "RenderGraph/RenderGraph.h"
#include "Scene/Scene.h"
#include "Scene/Compoments/Camera.h"
#include <array>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <ext/matrix_clip_space.hpp>

namespace
{
    constexpr uint32_t kShadowMapSize           = 1024;
    constexpr uint32_t kSingleShadowMapSize     = 2048;
    constexpr uint32_t kCSMBaseShadowMapSize    = 2048;
    constexpr uint32_t kActiveCascadeCount      = 4;
    constexpr std::array<float, kActiveCascadeCount> kCSMPercent = {6.7f, 13.3f, 26.7f, 53.3f};
    constexpr float    kDefaultSpotOuterCone    = glm::radians(28.0f);
    constexpr float    kDefaultPointShadowRange = 32.0f;

    std::array<glm::vec3, 8> getBBoxCorners(const BBox& bbox)
    {
        glm::vec3 bmin = bbox.min();
        glm::vec3 bmax = bbox.max();
        return {{
            {bmin.x, bmin.y, bmin.z},
            {bmax.x, bmin.y, bmin.z},
            {bmin.x, bmax.y, bmin.z},
            {bmax.x, bmax.y, bmin.z},
            {bmin.x, bmin.y, bmax.z},
            {bmax.x, bmin.y, bmax.z},
            {bmin.x, bmax.y, bmax.z},
            {bmax.x, bmax.y, bmax.z},
        }};
    }

    uint32_t getCascadeShadowMapSize()
    {
        return kCSMBaseShadowMapSize;
    }

    std::array<float, MAX_SHADOW_CASCADES + 1> getCascadeSplits(const Camera& camera, const BBox& sceneBBox)
    {
        const float nearPlane           = std::max(camera.getNearClipPlane(), 0.01f);
        const float sceneShadowDistance = std::max(glm::length(sceneBBox.extent()), nearPlane + 32.0f);
        const float farPlane            = std::max(nearPlane + 1.0f, std::min(camera.getFarClipPlane(), sceneShadowDistance));

        std::array<float, MAX_SHADOW_CASCADES + 1> splits{};
        float splitNear = nearPlane;
        splits[0] = splitNear;
        for (uint32_t i = 0; i < kActiveCascadeCount; ++i)
        {
            splitNear += kCSMPercent[i] * 0.01f * (farPlane - nearPlane);
            splits[i + 1] = std::min(splitNear, farPlane);
        }
        splits[kActiveCascadeCount] = farPlane;
        return splits;
    }

    DirectionalLightShadowDesc getCascadeLightMVP(const Camera& camera, const glm::vec3& lightDir, float splitNear, float splitFar, uint32_t shadowMapSize)
    {
        glm::vec3 direction = glm::length(lightDir) > 1e-4f ? glm::normalize(lightDir) : glm::vec3(0.0f, -1.0f, 0.0f);
        Frustum   frustum   = camera.getFrustum(splitNear, splitFar);

        glm::vec3 frustumCenter(0.0f);
        for (const auto& p : frustum.points)
        {
            frustumCenter += p;
        }
        frustumCenter /= 8.0f;

        glm::vec3 up = glm::vec3(0.0f, 1.0f, 0.0f);
        if (math::nearEq(std::abs(glm::dot(direction, up)), 1.0f))
        {
            up = glm::vec3(0.0f, 0.0f, 1.0f);
        }

        glm::vec3 minWorld(FLT_MAX);
        glm::vec3 maxWorld(-FLT_MAX);
        for (const auto& p : frustum.points)
        {
            minWorld = glm::min(minWorld, p);
            maxWorld = glm::max(maxWorld, p);
        }

        const float cascadeDiagonal = std::max(glm::length(maxWorld - minWorld), 1.0f);
        glm::vec3   origin          = frustumCenter - direction * cascadeDiagonal;
        glm::mat4   lightView       = glm::lookAtLH(origin, frustumCenter, up);

        glm::vec3 minFrustumLS(FLT_MAX);
        glm::vec3 maxFrustumLS(-FLT_MAX);
        for (const auto& c : frustum.points)
        {
            glm::vec3 ls = glm::vec3(lightView * glm::vec4(c, 1.0f));
            minFrustumLS = glm::min(minFrustumLS, ls);
            maxFrustumLS = glm::max(maxFrustumLS, ls);
        }

        glm::vec2   centerXY   = (glm::vec2(minFrustumLS) + glm::vec2(maxFrustumLS)) * 0.5f;
        glm::vec2   extentXY   = (glm::vec2(maxFrustumLS) - glm::vec2(minFrustumLS)) * 0.5f;
        const float minExtent  = 0.05f;
        extentXY.x             = std::max(extentXY.x, minExtent);
        extentXY.y             = std::max(extentXY.y, minExtent);
        const float texelSize = (2.0f * std::max(extentXY.x, extentXY.y)) / float(shadowMapSize);
        if (texelSize > 0.0f)
        {
            centerXY.x = std::floor(centerXY.x / texelSize) * texelSize;
            centerXY.y = std::floor(centerXY.y / texelSize) * texelSize;
        }

        float left   = centerXY.x - extentXY.x;
        float right  = centerXY.x + extentXY.x;
        float bottom = centerXY.y - extentXY.y;
        float top    = centerXY.y + extentXY.y;

        const float zMin    = minFrustumLS.z;
        const float zMax    = maxFrustumLS.z;
        const float zMargin = std::max((zMax - zMin) * 0.02f, 0.1f);
        float       zNear   = zMin - zMargin;
        float       zFar    = std::max(zNear + 0.1f, zMax + zMargin);

        DirectionalLightShadowDesc desc;
        desc.proj  = glm::orthoLH_ZO(left, right, bottom, top, zNear, zFar);
        desc.view  = lightView;
        desc.zNear = zNear;
        desc.zFar  = zFar;

#ifndef NDEBUG
        glm::vec2 minNdc(FLT_MAX);
        glm::vec2 maxNdc(-FLT_MAX);
        glm::mat4 mvp = desc.proj * desc.view;
        for (const auto& p : frustum.points)
        {
            glm::vec4 clip = mvp * glm::vec4(p, 1.0f);
            glm::vec3 ndc  = glm::vec3(clip) / clip.w;
            minNdc         = glm::min(minNdc, glm::vec2(ndc));
            maxNdc         = glm::max(maxNdc, glm::vec2(ndc));
        }
        if (minNdc.x < -1.05f || minNdc.y < -1.05f || maxNdc.x > 1.05f || maxNdc.y > 1.05f)
        {
            LOGW("CSM cascade frustum outside its own shadow matrix: split [{}, {}], ndc min [{}, {}], max [{}, {}]",
                 splitNear,
                 splitFar,
                 minNdc.x,
                 minNdc.y,
                 maxNdc.x,
                 maxNdc.y);
        }
#endif
        return desc;
    }

    DirectionalLightShadowDesc getSpotLightMVP(const BBox& sceneBBox, const LightProperties& lightProperties)
    {
        glm::vec3 direction = glm::length(lightProperties.direction) > 1e-4f ? glm::normalize(lightProperties.direction) : glm::vec3(0.0f, -1.0f, 0.0f);
        glm::vec3 position  = lightProperties.position;
        if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
        {
            position = sceneBBox.center() - direction * glm::length(sceneBBox.extent());
        }

        glm::vec3 up = glm::vec3(0.0f, 1.0f, 0.0f);
        if (math::nearEq(std::abs(glm::dot(direction, up)), 1.0f))
        {
            up = glm::vec3(0.0f, 0.0f, 1.0f);
        }

        const float outerCone = lightProperties.outer_cone_angle > 0.0f ? lightProperties.outer_cone_angle : kDefaultSpotOuterCone;
        const float fov       = glm::clamp(outerCone * 2.0f, glm::radians(5.0f), glm::radians(120.0f));
        const float zNear     = 0.05f;
        const float zFar      = lightProperties.range > zNear ? lightProperties.range : std::max(glm::length(sceneBBox.extent()) * 1.5f, 10.0f);

        DirectionalLightShadowDesc desc;
        desc.view  = glm::lookAtLH(position, position + direction, up);
        desc.proj  = glm::perspectiveLH_ZO(fov, 1.0f, zNear, zFar);
        desc.zNear = zNear;
        desc.zFar  = zFar;
        return desc;
    }

    DirectionalLightShadowDesc getPointLightFaceMVP(const LightProperties& lightProperties, uint32_t faceIndex)
    {
        static constexpr glm::vec3 kDirections[POINT_SHADOW_FACE_COUNT] = {
            glm::vec3(1.0f, 0.0f, 0.0f),
            glm::vec3(-1.0f, 0.0f, 0.0f),
            glm::vec3(0.0f, 1.0f, 0.0f),
            glm::vec3(0.0f, -1.0f, 0.0f),
            glm::vec3(0.0f, 0.0f, 1.0f),
            glm::vec3(0.0f, 0.0f, -1.0f),
        };
        static constexpr glm::vec3 kUps[POINT_SHADOW_FACE_COUNT] = {
            glm::vec3(0.0f, -1.0f, 0.0f),
            glm::vec3(0.0f, -1.0f, 0.0f),
            glm::vec3(0.0f, 0.0f, 1.0f),
            glm::vec3(0.0f, 0.0f, -1.0f),
            glm::vec3(0.0f, -1.0f, 0.0f),
            glm::vec3(0.0f, -1.0f, 0.0f),
        };

        const float zNear = 0.05f;
        const float zFar  = lightProperties.range > zNear ? lightProperties.range : kDefaultPointShadowRange;

        DirectionalLightShadowDesc desc;
        desc.view  = glm::lookAtLH(lightProperties.position, lightProperties.position + kDirections[faceIndex], kUps[faceIndex]);
        desc.proj  = glm::perspectiveLH_ZO(glm::radians(90.0f), 1.0f, zNear, zFar);
        desc.zNear = zNear;
        desc.zFar  = zFar;
        return desc;
    }

    bool clearShadowState(LightProperties& lightProperties)
    {
        bool changed = lightProperties.shadow_index != -1;
        lightProperties.shadow_index = -1;

        for (uint32_t i = 0; i < MAX_SHADOW_CASCADES; ++i)
        {
            changed |= lightProperties.csm_desc.cascade_shadow_indices[i] >= 0.0f;
        }
        lightProperties.csm_desc.cascade_shadow_indices = glm::vec4(-1.0f);

        for (uint32_t i = 0; i < 4; ++i)
        {
            changed |= lightProperties.point_shadow_desc.face_shadow_indices0[i] >= 0.0f;
        }
        for (uint32_t i = 0; i < 2; ++i)
        {
            changed |= lightProperties.point_shadow_desc.face_shadow_indices1[i] >= 0.0f;
        }
        changed |= lightProperties.point_shadow_desc.params != glm::vec4(0.0f);
        lightProperties.point_shadow_desc.face_shadow_indices0 = glm::vec4(-1.0f);
        lightProperties.point_shadow_desc.face_shadow_indices1 = glm::vec4(-1.0f);
        lightProperties.point_shadow_desc.params               = glm::vec4(0.0f);
        return changed;
    }
}// namespace

static DirectionalLightShadowDesc getLightMVP(const BBox& sceneBBox, const glm::vec3& lightDir)
{
    glm::vec3 direction = glm::length(lightDir) > 1e-4f ? glm::normalize(lightDir) : glm::vec3(0.0f, -1.0f, 0.0f);
    glm::vec3 center    = sceneBBox.center();
    glm::vec3 extent    = sceneBBox.extent();

    float sceneRadius = glm::length(extent) * 0.5f;
    if (sceneRadius < 1.0f)
    {
        sceneRadius = 1.0f;
    }
    float backoff = sceneRadius * 2.0f;

    glm::vec3 origin = center - direction * backoff;
    glm::vec3 up     = glm::vec3(0.f, 1.f, 0.f);
    if (math::nearEq(std::abs(glm::dot(direction, up)), 1.0f))
    {
        up = glm::vec3(0.0f, 0.0f, 1.0f);
    }
    glm::mat4 view = glm::lookAtLH(origin, center, up);

    glm::vec3       bmin       = sceneBBox.min();
    glm::vec3       bmax       = sceneBBox.max();
    const glm::vec3 corners[8] = {
        {bmin.x, bmin.y, bmin.z},
        {bmax.x, bmin.y, bmin.z},
        {bmin.x, bmax.y, bmin.z},
        {bmax.x, bmax.y, bmin.z},
        {bmin.x, bmin.y, bmax.z},
        {bmax.x, bmin.y, bmax.z},
        {bmin.x, bmax.y, bmax.z},
        {bmax.x, bmax.y, bmax.z},
    };

    glm::vec3 minLS(FLT_MAX);
    glm::vec3 maxLS(-FLT_MAX);
    for (const auto& c : corners)
    {
        glm::vec3 ls = glm::vec3(view * glm::vec4(c, 1.0f));
        minLS        = glm::min(minLS, ls);
        maxLS        = glm::max(maxLS, ls);
    }

    const float orthoMargin = std::max(sceneRadius * 0.05f, 0.5f);
    float       left        = minLS.x - orthoMargin;
    float       right       = maxLS.x + orthoMargin;
    float       bottom      = minLS.y - orthoMargin;
    float       top         = maxLS.y + orthoMargin;

    const float zMargin = std::max(sceneRadius * 0.1f, 1.0f);
    float       zNear   = std::max(0.01f, minLS.z - zMargin);
    float       zFar    = std::max(zNear + 0.1f, maxLS.z + zMargin);

    auto                       proj = glm::orthoLH_ZO(left, right, bottom, top, zNear, zFar);
    DirectionalLightShadowDesc desc;
    desc.proj  = proj;
    desc.view  = view;
    desc.zNear = zNear;
    desc.zFar  = zFar;
    return desc;
}

ShadowMapPass::ShadowMapPass() : mSampler(g_context->getDevice().getResourceCache().requestSampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                                                                                    VK_FILTER_LINEAR,
                                                                                                    1.0f,
                                                                                                    VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                                                                                    VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                                                                                    VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE))
{
}

struct ViewProj
{
    glm::mat4 view;
    glm::mat4 proj;
};

void ShadowMapPass::render(RenderGraph& rg)
{
    auto& view   = requireView();
    auto& lights = view.getLights();
    auto  scene  = view.getScene();
    if (view.getShadowMode() == ShadowMode::InlineRayTracing || view.getShadowMode() == ShadowMode::Disabled)
    {
        bool lightStateChanged = false;
        for (auto& light : lights)
        {
            lightStateChanged |= clearShadowState(light.lightProperties);
        }
        if (lightStateChanged)
        {
            view.setLightDirty(true);
        }
        return;
    }

    if (!scene)
    {
        return;
    }
    const BBox    sceneBBox = scene->getSceneBBox();
    const Camera* camera    = view.getCamera();
    if (!camera)
    {
        return;
    }

    int lastDirectionalLight = -1;
    for (int i = 0; i < lights.size(); i++)
    {
        if (lights[i].type == LIGHT_TYPE::Directional)
        {
            lastDirectionalLight = i;
        }
    }

    for (int i = 0; i < lights.size(); i++)
    {
        if (lights[i].type == LIGHT_TYPE::Directional)
        {
            if (!lights[i].lightProperties.use_shadow)
            {
                clearShadowState(lights[i].lightProperties);
                view.setLightDirty(true);
                continue;
            }
            for (uint32_t cascadeIndex = 0; cascadeIndex < MAX_SHADOW_CASCADES; ++cascadeIndex)
            {
                lights[i].lightProperties.csm_desc.cascade_shadow_indices[cascadeIndex] = -1.0f;
            }

            if (view.getShadowMode() == ShadowMode::SingleShadowMap)
            {
                auto shadowName = std::format("ShadowMapLight{}", i);
                rg.addGraphicPass(
                    "DirectionalShadowMap",
                    [&rg, shadowName](RenderGraph::Builder& builder, GraphicPassSettings& settings)
                    {
                        auto depth = rg.createTexture(shadowName, {.extent = VkExtent2D{kSingleShadowMapSize, kSingleShadowMapSize}, .useage = TextureUsage::SUBPASS_INPUT | TextureUsage::DEPTH_ATTACHMENT | TextureUsage::SAMPLEABLE});
                        rg.setOutput(depth);
                        auto desc  = RenderGraphPassDescriptor({depth}, {.depthAttachment = depth});
                        desc.setFinalLayout(depth, VulkanLayout::DEPTH_SAMPLER);
                        builder.declare(desc);
                        builder.writeTexture(depth, RenderGraphTexture::Usage::DEPTH_ATTACHMENT);
                    },
                    [light = &lights[i], name = shadowName, i, lastDirectionalLight, this, &rg, sceneBBox, &view](RenderPassContext& context)
                    {
                        auto& recorder = context.recorder;
                        recorder.getPipelineState()
                            .setPipelineLayout(*mPipelineLayout)
                            .setDepthStencilState({.depthCompareOp = VK_COMPARE_OP_LESS})
                            .setRasterizationState({.cullMode = VK_CULL_MODE_NONE});

                        auto      desc                  = getLightMVP(sceneBBox, light->lightProperties.direction);
                        glm::vec3 lightDirection        = glm::length(light->lightProperties.direction) > 1e-4f ? glm::normalize(light->lightProperties.direction) : glm::vec3(0.0f, -1.0f, 0.0f);
                        light->lightProperties.position = sceneBBox.center() - lightDirection * (glm::length(sceneBBox.extent()) + 1.0f);

                        auto mvp = desc.proj * desc.view;
                        recorder.bindPushConstants(mvp);

                        light->lightProperties.shadow_index  = view.bindTexture(rg.getBlackBoard().getImageView(name), mSampler);
                        light->lightProperties.shadow_matrix = mvp;
                        light->lightProperties.shadow_desc   = desc;
                        light->lightProperties.csm_desc.cascade_shadow_indices = glm::vec4(-1.0f);

                        context.commandBuffer.setViewport(0, {vkCommon::initializers::viewport(float(kSingleShadowMapSize), float(kSingleShadowMapSize), 0.0f, 1.0f, false)});
                        context.commandBuffer.setScissor(0, {vkCommon::initializers::rect2D(kSingleShadowMapSize, kSingleShadowMapSize, 0, 0)});
                        view.bindViewGeom(recorder).drawPrimitives(recorder);

                        view.setLightDirty(true);
                        if (lastDirectionalLight == i)
                        {
                            g_context->resetViewport(context.commandBuffer);
                        }
                    });
                continue;
            }

            auto splits = getCascadeSplits(*camera, sceneBBox);
            for (uint32_t cascadeIndex = 0; cascadeIndex < kActiveCascadeCount; ++cascadeIndex)
            {
                auto shadowName = std::format("ShadowMapLight{}_Cascade{}", i, cascadeIndex);
                auto shadowMapSize = getCascadeShadowMapSize();
                rg.addGraphicPass(
                    "CSMShadowMap",
                    [&rg, shadowName, shadowMapSize](RenderGraph::Builder& builder, GraphicPassSettings& settings)
                    {
                        auto depth = rg.createTexture(shadowName, {.extent = VkExtent2D{shadowMapSize, shadowMapSize}, .useage = TextureUsage::SUBPASS_INPUT | TextureUsage::DEPTH_ATTACHMENT | TextureUsage::SAMPLEABLE});
                        rg.setOutput(depth);
                        auto desc  = RenderGraphPassDescriptor({depth}, {.depthAttachment = depth});
                        desc.setFinalLayout(depth, VulkanLayout::DEPTH_SAMPLER);
                        builder.declare(desc);
                        builder.writeTexture(depth, RenderGraphTexture::Usage::DEPTH_ATTACHMENT);
                    },

                    [light = &lights[i], name = shadowName, i, lastDirectionalLight, cascadeIndex, splits, shadowMapSize, this, &rg, sceneBBox, &view, camera](RenderPassContext& context)
                    {
                        auto& recorder = context.recorder;
                        recorder.getPipelineState()
                            .setPipelineLayout(*mPipelineLayout)
                            .setDepthStencilState({.depthCompareOp = VK_COMPARE_OP_LESS})
                            .setRasterizationState({.cullMode = VK_CULL_MODE_NONE});

                        auto      desc                  = getCascadeLightMVP(*camera, light->lightProperties.direction, splits[cascadeIndex], splits[cascadeIndex + 1], shadowMapSize);
                        glm::vec3 lightDirection        = glm::length(light->lightProperties.direction) > 1e-4f ? glm::normalize(light->lightProperties.direction) : glm::vec3(0.0f, -1.0f, 0.0f);
                        light->lightProperties.position = sceneBBox.center() - lightDirection * (glm::length(sceneBBox.extent()) + 1.0f);

                        auto mvp = desc.proj * desc.view;
                        recorder.bindPushConstants(mvp);

                        int textureIndex = view.bindTexture(rg.getBlackBoard().getImageView(name), mSampler);
                        if (cascadeIndex == 0)
                        {
                            light->lightProperties.shadow_index  = textureIndex;
                            light->lightProperties.shadow_matrix = mvp;
                            light->lightProperties.shadow_desc   = desc;
                        }
                        light->lightProperties.csm_desc.cascade_matrices[cascadeIndex]       = mvp;
                        light->lightProperties.csm_desc.cascade_splits[cascadeIndex]         = splits[cascadeIndex + 1];
                        light->lightProperties.csm_desc.cascade_shadow_indices[cascadeIndex] = static_cast<float>(textureIndex);
                        light->lightProperties.csm_desc.cascade_depth_params[cascadeIndex]   = desc.zFar - desc.zNear;

                        context.commandBuffer.setViewport(0, {vkCommon::initializers::viewport(float(shadowMapSize), float(shadowMapSize), 0.0f, 1.0f, false)});
                        context.commandBuffer.setScissor(0, {vkCommon::initializers::rect2D(shadowMapSize, shadowMapSize, 0, 0)});
                        view.bindViewGeom(recorder).drawPrimitives(recorder);

                        view.setLightDirty(true);

                        if (lastDirectionalLight == i && cascadeIndex == kActiveCascadeCount - 1)
                        {
                            g_context->resetViewport(context.commandBuffer);
                        }
                    });
            }
        }
        else if (lights[i].type == LIGHT_TYPE::Spot)
        {
            if (!lights[i].lightProperties.use_shadow)
            {
                lights[i].lightProperties.shadow_index = -1;
                view.setLightDirty(true);
                continue;
            }

            auto shadowName = std::format("ShadowMapSpotLight{}", i);
            rg.addGraphicPass(
                "SpotShadowMap",
                [&rg, shadowName](RenderGraph::Builder& builder, GraphicPassSettings& settings)
                {
                    auto depth = rg.createTexture(shadowName, {.extent = VkExtent2D{kShadowMapSize, kShadowMapSize}, .useage = TextureUsage::SUBPASS_INPUT | TextureUsage::DEPTH_ATTACHMENT | TextureUsage::SAMPLEABLE});
                    rg.setOutput(depth);
                    auto desc  = RenderGraphPassDescriptor({depth}, {.depthAttachment = depth});
                    desc.setFinalLayout(depth, VulkanLayout::DEPTH_SAMPLER);
                    builder.declare(desc);
                    builder.writeTexture(depth, RenderGraphTexture::Usage::DEPTH_ATTACHMENT);
                },

                [light = &lights[i], name = shadowName, this, &rg, sceneBBox, &view](RenderPassContext& context)
                {
                    auto& recorder = context.recorder;
                    recorder.getPipelineState()
                        .setPipelineLayout(*mPipelineLayout)
                        .setDepthStencilState({.depthCompareOp = VK_COMPARE_OP_LESS})
                        .setRasterizationState({.cullMode = VK_CULL_MODE_NONE});

                    auto desc = getSpotLightMVP(sceneBBox, light->lightProperties);
                    auto mvp  = desc.proj * desc.view;
                    recorder.bindPushConstants(mvp);

                    light->lightProperties.shadow_index  = view.bindTexture(rg.getBlackBoard().getImageView(name), mSampler);
                    light->lightProperties.shadow_matrix = mvp;
                    light->lightProperties.shadow_desc   = desc;

                    context.commandBuffer.setViewport(0, {vkCommon::initializers::viewport(float(kShadowMapSize), float(kShadowMapSize), 0.0f, 1.0f, false)});
                    context.commandBuffer.setScissor(0, {vkCommon::initializers::rect2D(kShadowMapSize, kShadowMapSize, 0, 0)});
                    view.bindViewGeom(recorder).drawPrimitives(recorder);
                    g_context->resetViewport(context.commandBuffer);
                    view.setLightDirty(true);
                });
        }
        else if (lights[i].type == LIGHT_TYPE::Point)
        {
            lights[i].lightProperties.shadow_index                           = -1;
            lights[i].lightProperties.point_shadow_desc.face_shadow_indices0 = glm::vec4(-1.0f);
            lights[i].lightProperties.point_shadow_desc.face_shadow_indices1 = glm::vec4(-1.0f);
            lights[i].lightProperties.point_shadow_desc.params               = glm::vec4(0.0f);
            lights[i].lightProperties.use_shadow                             = false;
            view.setLightDirty(true);
        }
    }
}
void ShadowMapPass::init()
{
    PassBase::init();
    mPipelineLayout = std::make_unique<PipelineLayout>(g_context->getDevice().getResourceCache().requestPipelineLayout({"shadows/shadowMap.vert", "shadows/shadowMap.frag"}));
}
