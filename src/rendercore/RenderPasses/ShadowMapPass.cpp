#include "ShadowMapPass.h"

#include "Common/ResourceCache.h"
#include "Common/VkCommon.h"
#include "Core/RenderContext.h"
#include "Core/View.h"
#include "Core/math.h"
#include "RenderGraph/RenderGraph.h"
#include "Scene/Scene.h"
#include <cfloat>

static DirectionalLightShadowDesc getLightMVP(const BBox& sceneBBox, const glm::vec3& lightDir) {
    glm::vec3 direction = glm::length(lightDir) > 1e-4f ? glm::normalize(lightDir) : glm::vec3(0.0f, -1.0f, 0.0f);
    glm::vec3 center    = sceneBBox.center();
    glm::vec3 extent    = sceneBBox.extent();

    float sceneRadius = glm::length(extent) * 0.5f;
    if (sceneRadius < 1.0f) {
        sceneRadius = 1.0f;
    }
    float backoff = sceneRadius * 2.0f;

    glm::vec3 origin = center - direction * backoff;
    glm::vec3 up     = glm::vec3(0.f, 1.f, 0.f);
    if (math::nearEq(std::abs(glm::dot(direction, up)), 1.0f)) {
        up = glm::vec3(0.0f, 0.0f, 1.0f);
    }
    glm::mat4 view = glm::lookAtLH(origin, center, up);

    glm::vec3 bmin = sceneBBox.min();
    glm::vec3 bmax = sceneBBox.max();
    const glm::vec3 corners[8] = {
        {bmin.x, bmin.y, bmin.z}, {bmax.x, bmin.y, bmin.z},
        {bmin.x, bmax.y, bmin.z}, {bmax.x, bmax.y, bmin.z},
        {bmin.x, bmin.y, bmax.z}, {bmax.x, bmin.y, bmax.z},
        {bmin.x, bmax.y, bmax.z}, {bmax.x, bmax.y, bmax.z},
    };

    glm::vec3 minLS(FLT_MAX);
    glm::vec3 maxLS(-FLT_MAX);
    for (const auto& c : corners) {
        glm::vec3 ls = glm::vec3(view * glm::vec4(c, 1.0f));
        minLS = glm::min(minLS, ls);
        maxLS = glm::max(maxLS, ls);
    }

    const float orthoMargin = std::max(sceneRadius * 0.05f, 0.5f);
    float left   = minLS.x - orthoMargin;
    float right  = maxLS.x + orthoMargin;
    float bottom = minLS.y - orthoMargin;
    float top    = maxLS.y + orthoMargin;

    const float zMargin = std::max(sceneRadius * 0.1f, 1.0f);
    float zNear = std::max(0.01f, minLS.z - zMargin);
    float zFar  = std::max(zNear + 0.1f, maxLS.z + zMargin);

    auto proj = glm::orthoLH_ZO(left, right, bottom, top, zNear, zFar);
    DirectionalLightShadowDesc desc;
    desc.proj = proj;
    desc.view = view;
    desc.zNear = zNear;
    desc.zFar = zFar;
    return desc;
}

ShadowMapPass::ShadowMapPass():mSampler(g_context->getDevice().getResourceCache().requestSampler()) {
}

struct ViewProj {
    glm::mat4 view;
    glm::mat4 proj;
};

void ShadowMapPass::render(RenderGraph& rg) {
   auto view = g_manager->fetchPtr<View>("view");
   auto &  lights  = view->getLights();
   auto scene = view->getScene();
   if (!scene) {
       return;
   }
   const BBox sceneBBox = scene->getSceneBBox();

   int lastDirectionalLight = -1;
   for(int i = 0; i < lights.size(); i++) {
       if (lights[i].type == LIGHT_TYPE::Directional) {
           lastDirectionalLight = i;
       }
   }
    
    for(int i = 0; i < lights.size(); i++) {
        if (lights[i].type == LIGHT_TYPE::Directional) {
            if(!lights[i].lightProperties.use_shadow) {
                lights[i].lightProperties.shadow_index = -1;
                g_manager->getView()->setLightDirty(true);
                continue;
            }
            //todo string format
            auto shadowName = std::format("ShadowMapLight{}", i);
            rg.addGraphicPass(
                "ShadowMap",
                [&](RenderGraph::Builder& builder, GraphicPassSettings& settings) {
                    auto depth = rg.createTexture(shadowName, {.extent = VkExtent2D{4096,4096},
                .useage = TextureUsage::SUBPASS_INPUT | TextureUsage::DEPTH_ATTACHMENT | TextureUsage::SAMPLEABLE
                                                   });
                    auto desc = RenderGraphPassDescriptor({depth}, {.outputAttachments = {depth}});
                    desc.setFinalLayout(depth,VulkanLayout::DEPTH_SAMPLER);
                builder.declare(desc);
                builder.writeTexture(depth, TextureUsage::DEPTH_ATTACHMENT);
                },
                
                [light = &lights[i],name = shadowName,i,lastDirectionalLight,this,&rg,sceneBBox](RenderPassContext& context) {
                    g_context->getPipelineState().setPipelineLayout(*mPipelineLayout).setDepthStencilState({.depthCompareOp = VK_COMPARE_OP_LESS}).setRasterizationState({.cullMode = VK_CULL_MODE_NONE});
                    auto desc = getLightMVP(sceneBBox, light->lightProperties.direction);
                    // Keep light.position coherent with the fitted shadow camera origin.
                    glm::vec3 lightDirection = glm::length(light->lightProperties.direction) > 1e-4f
                                                   ? glm::normalize(light->lightProperties.direction)
                                                   : glm::vec3(0.0f, -1.0f, 0.0f);
                    light->lightProperties.position = sceneBBox.center() - lightDirection * (glm::length(sceneBBox.extent()) + 1.0f);
                    auto mvp = desc.proj * desc.view;
                    g_context->bindPushConstants(mvp);
                    light->lightProperties.shadow_index = g_manager->getView()->bindTexture(rg.getBlackBoard().getImageView(name), mSampler);
                    light->lightProperties.shadow_matrix = mvp;
                    light->lightProperties.shadow_desc = desc;
                    context.commandBuffer.setViewport(0,{vkCommon::initializers::viewport(float(4096), float(4096), 0.0f, 1.0f, false)});
                    context.commandBuffer.setScissor(0,{vkCommon::initializers::rect2D(4096, 4096, 0, 0)});
                    g_manager->fetchPtr<View>("view")->bindViewGeom(context.commandBuffer).drawPrimitives(context.commandBuffer);

                    // rg.getBlackBoard().getImage(name).transitionLayout(context.commandBuffer, VulkanLayout::DEPTH_SAMPLER);
                    g_manager->getView()->setLightDirty(true);

                    if (lastDirectionalLight == i) {
                        g_context->resetViewport(context.commandBuffer);
                    }
                });
        }
    }
}
void ShadowMapPass::init() {
    PassBase::init();
    mPipelineLayout = std::make_unique<PipelineLayout>(g_context->getDevice().getResourceCache().requestPipelineLayout({"shadows/shadowMap.vert", "shadows/shadowMap.frag"}));
}
