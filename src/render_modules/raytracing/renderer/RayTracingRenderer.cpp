#include "RayTracingRenderer.h"

#include "Common/RTConfing.h"
#include "Core/RenderContext.h"
#include "Core/Shader/GlslCompiler.h"
#include "Scene/Compoments/Camera.h"
#include "Scene/Scene.h"
#include "imgui.h"
#include "../Integrators/DDGIIntegrator.h"
#include "../Integrators/PathIntegrator.h"
#include "../Integrators/RestirIntegrator.h"
#include "../scene/RTSceneBuilder.h"

namespace
{
    constexpr bool kEnableRayTracingIntegratorRender = true;
    constexpr bool kEnableRayTracingPresentCopy      = true;
}// namespace

void RTRenderer::initialize(Device& device, const RTConfing& config)
{
    GlslCompiler::setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_6);
    GlslCompiler::setForceRecompile(false);
    integrator = createIntegrator(device, config);
}

void RTRenderer::configureSceneLoading(SceneLoadingConfig& sceneLoadingConfig, const RTConfing& config) const
{
    sceneLoadingConfig                  = {.requiredVertexAttribute = {POSITION_ATTRIBUTE_NAME, INDEX_ATTRIBUTE_NAME, NORMAL_ATTRIBUTE_NAME, TEXCOORD_ATTRIBUTE_NAME},
                                           .enableMergeDrawCalls    = false,
                                           .indexType               = VK_INDEX_TYPE_UINT32,
                                           .bufferAddressAble       = true,
                                           .bufferForAccel          = true,
                                           .bufferForStorage        = true};
    sceneLoadingConfig.sceneScale       = config.getSceneScale();
    sceneLoadingConfig.sceneRotation    = config.getSceneRotation();
    sceneLoadingConfig.sceneTranslation = config.getSceneTranslation();
}

void RTRenderer::onSceneLoaded(Device& device, RTSceneEntry& entry, View* view)
{
    rtSceneEntry = &entry;
    integrator->setView(view);
    integrator->initScene(entry);
    integrator->init();
}

void RTRenderer::onResize(uint32_t width, uint32_t height)
{
    if (!integrator)
    {
        return;
    }
    integrator->onResize(width, height);
}

void RTRenderer::render(RenderGraph& renderGraph, Camera& camera)
{
    if (!rtSceneEntry)
    {
        LOGE("RT renderer scene entry is not initialized before render");
        return;
    }

    VkExtent2D extent = g_context->getViewPortExtent();
    if (integrator && (integrator->getWidth() != extent.width || integrator->getHeight() != extent.height))
    {
        integrator->onResize(extent.width, extent.height);
    }

    RTSceneBuilder::syncLights(g_context->getDevice(), *rtSceneEntry);

    sceneUbo.projInverse = camera.projInverse();
    sceneUbo.viewInverse = camera.viewInverse();
    sceneUbo.view        = camera.view();
    sceneUbo.proj        = camera.proj();
    sceneUbo.prev_view   = lastFrameSceneUbo.view;
    sceneUbo.prev_proj   = lastFrameSceneUbo.proj;
    sceneUbo.z_near      = camera.getNearClipPlane();
    sceneUbo.z_far       = camera.getFarClipPlane();
    rtSceneEntry->sceneUboBuffer->uploadData(&sceneUbo, sizeof(sceneUbo));

    lastFrameSceneUbo = sceneUbo;
    renderGraph.createTexture(RT_IMAGE_NAME, {integrator->getWidth(), integrator->getHeight(), TextureUsage::STORAGE | TextureUsage::TRANSFER_SRC | TextureUsage::SAMPLEABLE | TextureUsage::COLOR_ATTACHMENT, VK_FORMAT_R32G32B32A32_SFLOAT});
    if (kEnableRayTracingIntegratorRender)
    {
        integrator->render(renderGraph);
        if (renderGraph.getBlackBoard().contains(RT_IMAGE_NAME))
        {
            renderGraph.setOutput(renderGraph.getBlackBoard().getHandle(RT_IMAGE_NAME));
        }
    }
    if (kEnableRayTracingPresentCopy && renderGraph.getBlackBoard().contains(RT_IMAGE_NAME))
    {
        renderGraph.addImageCopyPass(renderGraph.getBlackBoard().getHandle(RT_IMAGE_NAME), renderGraph.getBlackBoard().getHandle(RENDER_VIEW_PORT_IMAGE_NAME));
    }
}

void RTRenderer::updateGui()
{
    integrator->onUpdateGUI();
}

std::string RTRenderer::getHdrImageToSave() const
{
    return RT_IMAGE_NAME;
}

std::unique_ptr<Integrator> PathTracingRTRenderer::createIntegrator(Device& device, const RTConfing& config) const
{
    return std::make_unique<PathIntegrator>(device, config.getPathTracingConfig());
}

std::unique_ptr<Integrator> DDGIRTRenderer::createIntegrator(Device& device, const RTConfing& config) const
{
    return std::make_unique<DDGIIntegrator>(device, config.getDDGIConfig());
}

std::unique_ptr<Integrator> RestirDIRTRenderer::createIntegrator(Device& device, const RTConfing&) const
{
    return std::make_unique<RestirIntegrator>(device);
}
