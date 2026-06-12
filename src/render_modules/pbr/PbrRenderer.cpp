#include "PbrRenderer.h"

#include "app/editor/EditorApplication.h"

#include "Common/FIleUtils.h"
#include "Common/ResourceCache.h"
#include "Core/CommandRecorder.h"
#include "Core/Shader/GlslCompiler.h"
#include "Core/View.h"
#include "RenderPasses/GBufferPass.h"
#include "RenderPasses/ShadowMapPass.h"
#include "Scene/SceneLoader/SceneLoaderInterface.h"
#include "render_modules/vxgi/ClipmapCleaner.h"
#include "render_modules/vxgi/CopyAlphaPass.h"
#include "render_modules/vxgi/LightInjectionPass.h"
#include "render_modules/vxgi/VoxelizationPass.h"
#include "render_modules/vxgi/VxgiCommon.h"
#include "render_modules/raytracing/scene/RTScene.h"
#include "ctpl_stl.h"
#include "imgui.h"

struct SkyBoxPushConstant
{
    vec4  _pad0;
    float exposure;
    float gamma;
};

namespace
{
    bool NeedsInlineRayTracingScene(EditorApplication& editor)
    {
        const View* view = editor.getView();
        return view && view->getShadowMode() == ShadowMode::InlineRayTracing;
    }

    RTSceneResourceFlags GetPbrRTSceneResourceFlags(EditorApplication& editor)
    {
        return NeedsInlineRayTracingScene(editor) ? RTSceneResourceFlags::AccelerationStructures : RTSceneResourceFlags::None;
    }

    void BindInlineRayTracingScene(EditorApplication& editor, RTSceneEntry* rtSceneEntry)
    {
        View* view = editor.getView();
        if (!view)
        {
            return;
        }

        view->setInlineRayTracingTlas(rtSceneEntry ? &rtSceneEntry->tlas : nullptr);
    }

    bool HasSkyLight(const Scene* scene)
    {
        return scene && scene->getFirstLightByType(LIGHT_TYPE::Sky) != nullptr;
    }

    RasterGIMethod ToRasterGIMethod(RasterRendererGIMode mode, const Scene* scene)
    {
        if (mode == RasterRendererGIMode::Ibl && HasSkyLight(scene))
        {
            return RasterGIMethod::Ibl;
        }
        return RasterGIMethod::None;
    }
}// namespace

void PbrRenderer::initialize(EditorApplication& editor)
{
    if (mInitialized)
    {
        return;
    }

    GlslCompiler::setForceRecompile(false);

    if (VxgiContext::getBBoxes().empty())
    {
        for (uint32_t i = 0; i < CLIP_MAP_LEVEL_COUNT; ++i)
        {
            VxgiContext::getBBoxes().push_back(BBox{});
        }
    }

    mGBufferPass         = std::make_unique<GBufferPass>();
    mShadowMapPass       = std::make_unique<ShadowMapPass>();
    mDirectLightingPass  = std::make_unique<RasterDirectLightingPass>();
    mGIPass              = std::make_unique<RasterGIPass>();
    mCompositePass       = std::make_unique<RasterCompositePass>();

    mVxgiPasses.emplace_back(std::make_unique<VoxelizationPass>());
    mVxgiPasses.emplace_back(std::make_unique<LightInjectionPass>());
    mVxgiPasses.emplace_back(std::make_unique<CopyAlphaPass>());
    mVxgiFinalGIPass.setOutputTextureName("giLighting");
    mVxgiFinalGIPass.setDirectLightingScale(0.0f);

    std::vector<PassBase*> rasterPasses = {
        mGBufferPass.get(),
        mShadowMapPass.get(),
        mDirectLightingPass.get(),
        mGIPass.get(),
        mCompositePass.get(),
        &mVxgiFinalGIPass,
        &mVxgiVisualizeVoxelPass,
    };
    for (auto* pass : rasterPasses)
    {
        pass->setView(editor.getView());
    }
    for (auto& pass : mVxgiPasses)
    {
        pass->setView(editor.getView());
    }

    ClipMapCleaner::init();
    for (auto* pass : rasterPasses)
    {
        pass->init();
    }
    for (auto& pass : mVxgiPasses)
    {
        pass->init();
    }

    cube            = SceneLoaderInterface::loadSpecifyTypePrimitive(editor.getDevice(), "cube");
    environmentCube = Texture::loadTextureFromFile(editor.getDevice(), FileUtils::getResourcePath("pisa_cube.ktx"));
    ibl             = std::make_unique<IBL>(editor.getDevice(), environmentCube.get());
    mInitialized    = true;
}

void PbrRenderer::onActivated(EditorApplication& editor)
{
    if (NeedsInlineRayTracingScene(editor))
    {
        BindInlineRayTracingScene(editor, editor.requestRTSceneEntry(RTSceneResourceFlags::AccelerationStructures));
    }
    else
    {
        BindInlineRayTracingScene(editor, nullptr);
    }
}

void PbrRenderer::onSceneLoaded(EditorApplication& editor)
{
    if (!editor.isSceneFinalized())
    {
        editor.finalizeSceneLoaded();
    }

    std::vector<PassBase*> rasterPasses = {
        mGBufferPass.get(),
        mShadowMapPass.get(),
        mDirectLightingPass.get(),
        mGIPass.get(),
        mCompositePass.get(),
        &mVxgiFinalGIPass,
        &mVxgiVisualizeVoxelPass,
    };
    for (auto* pass : rasterPasses)
    {
        pass->setView(editor.getView());
    }
    for (auto& pass : mVxgiPasses)
    {
        pass->setView(editor.getView());
    }
    updateVxgiClipRegions(editor);

    const RTSceneResourceFlags rtSceneResources = GetPbrRTSceneResourceFlags(editor);
    if (rtSceneResources != RTSceneResourceFlags::None)
    {
        BindInlineRayTracingScene(editor, editor.requestRTSceneEntry(rtSceneResources));
    }
    else
    {
        BindInlineRayTracingScene(editor, nullptr);
    }
}

void PbrRenderer::updateVxgiClipRegions(EditorApplication& editor)
{
    for (uint32_t i = 0; i < CLIP_MAP_LEVEL_COUNT; ++i)
    {
        const float halfSize = 8.0f * std::exp2f(float(i));
        VxgiContext::getBBoxes()[i] = BBox{editor.getCamera().getPosition() - halfSize, editor.getCamera().getPosition() + halfSize};
    }
}

void PbrRenderer::drawVxgiVisualization(RenderGraph& renderGraph)
{
    auto& regions = VxgiContext::getClipmapRegions();
    bool  clear   = true;
    for (uint32_t i = 0; i < CLIP_MAP_LEVEL_COUNT; ++i)
    {
        if (mVisualizeClipRegion[i])
        {
            const std::string name = mVisualizeRadiance ? "radiance" : "opacity";
            mVxgiVisualizeVoxelPass.visualize3DClipmapGS(renderGraph, renderGraph.getBlackBoard().getHandle(name), regions[i], i, i > 0 ? &regions[i - 1] : nullptr, mVisualizeRadiance, mVisualizeRadiance ? 3 : 1, clear);
            clear = false;
        }
    }
}

void PbrRenderer::render(EditorApplication& editor, RenderGraph& rg)
{
    const RTSceneResourceFlags rtSceneResources = GetPbrRTSceneResourceFlags(editor);
    if (rtSceneResources != RTSceneResourceFlags::None)
    {
        BindInlineRayTracingScene(editor, editor.requestRTSceneEntry(rtSceneResources));
    }
    else
    {
        BindInlineRayTracingScene(editor, nullptr);
    }

    rg.setCutUnUsedResources(false);

    if (environmentCubeAsync)
    {
        environmentCube = std::move(environmentCubeAsync);
        ibl->setEnvironmentCube(environmentCube.get());
    }

    const bool useIbl = mGIMode == RasterRendererGIMode::Ibl && HasSkyLight(editor.getScene());
    if (useIbl)
    {
        ibl->importTexturesToRenderGraph(rg);
        ibl->generate(rg);

        rg.addGraphicPass(
            "Skybox",
            [&](RenderGraph::Builder& builder, GraphicPassSettings& settings)
            {
                auto swapchainImage = rg.getBlackBoard().getHandle(RENDER_VIEW_PORT_IMAGE_NAME);
                builder.writeTexture(swapchainImage);
                RenderGraphPassDescriptor descriptor;
                descriptor.textures = {swapchainImage};
                descriptor.addSubpass({.outputAttachments = {swapchainImage}, .disableDepthTest = true});
                builder.declare(descriptor);
            },
            [&](RenderPassContext& context)
            {
                auto* view     = editor.getView();
                auto& device   = editor.getDevice();
                auto& recorder = context.recorder;
                recorder.getPipelineState()
                    .setDepthStencilState({.depthTestEnable = false})
                    .setRasterizationState({.depthClampEnable = VK_FALSE, .cullMode = VK_CULL_MODE_NONE})
                    .setPipelineLayout(device.getResourceCache().requestPipelineLayout(ShaderPipelineKey{"skybox.vert", "skybox.frag"}));
                view->bindViewBuffer(recorder);

                recorder.bindPrimitiveGeom(*cube)
                    .bindImageSampler(0, environmentCube->getImage().getVkImageView(), environmentCube->getSampler())
                    .bindPushConstants(SkyBoxPushConstant{.exposure = exposure, .gamma = gamma});
                recorder.flushAndDrawIndexed(cube->indexCount, 1, 0, 0, 0);
            });
    }

    mGBufferPass->render(rg);
    mShadowMapPass->render(rg);
    mDirectLightingPass->render(rg);

    if (mGIMode == RasterRendererGIMode::Vxgi)
    {
        VxgiContext::OnFrameBegin();
        updateVxgiClipRegions(editor);
        for (auto& pass : mVxgiPasses)
        {
            pass->render(rg);
        }
        mVxgiFinalGIPass.render(rg);
        drawVxgiVisualization(rg);
    }
    else
    {
        mGIPass->setMethod(ToRasterGIMethod(mGIMode, editor.getScene()));
        mGIPass->render(rg);
    }

    mCompositePass->setDebugMode(mDirectLightingPass->getDebugMode());
    mCompositePass->render(rg);
}

void PbrRenderer::updateGui(EditorApplication& editor)
{
    if (auto* view = editor.getView())
    {
        int         shadowMode = static_cast<int>(view->getShadowMode());
        const char* shadowModes[] = {"ShadowMap / CSM", "Single Shadow Map", "Virtual Shadow Map", "Inline Ray Tracing", "Disabled"};
        if (ImGui::Combo("Shadow Mode", &shadowMode, shadowModes, 5))
        {
            view->setShadowMode(static_cast<ShadowMode>(shadowMode));
        }
    }

    int giMode = static_cast<int>(mGIMode);
    const char* giModes[] = {"None", "IBL", "VXGI"};
    if (ImGui::Combo("GI Mode", &giMode, giModes, IM_ARRAYSIZE(giModes)))
    {
        mGIMode = static_cast<RasterRendererGIMode>(giMode);
    }

    mDirectLightingPass->updateGui();
    if (mGIMode == RasterRendererGIMode::Vxgi)
    {
        for (auto& pass : mVxgiPasses)
        {
            pass->updateGui();
        }
        mVxgiFinalGIPass.updateGui();
        ImGui::Checkbox("C1", &mVisualizeClipRegion[0]);
        ImGui::SameLine();
        ImGui::Checkbox("C2", &mVisualizeClipRegion[1]);
        ImGui::SameLine();
        ImGui::Checkbox("C3", &mVisualizeClipRegion[2]);
        ImGui::SameLine();
        ImGui::Checkbox("C4", &mVisualizeClipRegion[3]);
        ImGui::SameLine();
        ImGui::Checkbox("C5", &mVisualizeClipRegion[4]);
        ImGui::SameLine();
        ImGui::Checkbox("C6", &mVisualizeClipRegion[5]);
        ImGui::SameLine();
        ImGui::Checkbox("Radiance", &mVisualizeRadiance);
        VxgiContext::Gui();
    }

    auto* gui  = editor.getGui();
    auto  file = gui->showFileDialog("Select a cubemap", {".ktx"});
    if (file != "no file selected")
    {
        ctpl::thread_pool pool(1);
        pool.push([this, file](size_t)
                  { environmentCubeAsync = Texture::loadTextureFromFile(g_context->getDevice(), file); });
    }
}
