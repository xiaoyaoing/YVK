#include "AlbedoRenderer.h"

#include "app/editor/EditorApplication.h"

#include "Common/ResourceCache.h"
#include "Core/CommandRecorder.h"
#include "Core/PipelineLayout.h"
#include "Core/View.h"
#include "RenderGraph/RenderGraph.h"
#include "RenderPasses/GBufferPass.h"

void AlbedoRenderer::initialize(EditorApplication& editor)
{
    if (mInitialized)
    {
        return;
    }

    mGBufferPass = std::make_unique<GBufferPass>();
    mGBufferPass->setView(editor.getView());
    mGBufferPass->init();

    mFullscreenPipelineLayout = std::make_unique<PipelineLayout>(
        editor.getDevice(),
        ShaderPipelineKey{"full_screen.vert", "debug_albedo.frag"});

    mInitialized = true;
}

void AlbedoRenderer::onActivated(EditorApplication& editor)
{
    if (editor.getScene() && editor.getScene()->getLoadCompleteInfo().GetSceneLoaded() && editor.getView())
    {
        onSceneLoaded(editor);
    }
}

void AlbedoRenderer::onSceneLoaded(EditorApplication& editor)
{
    if (!editor.isSceneFinalized())
    {
        editor.finalizeSceneLoaded();
    }
    if (mGBufferPass)
    {
        mGBufferPass->setView(editor.getView());
    }
}

void AlbedoRenderer::render(EditorApplication& editor, RenderGraph& rg)
{
    if (!mGBufferPass || !editor.getScene() || !editor.getScene()->getLoadCompleteInfo().GetSceneLoaded() || !editor.getView())
    {
        return;
    }

    mGBufferPass->setView(editor.getView());
    rg.setCutUnUsedResources(false);
    mGBufferPass->render(rg);

    rg.addGraphicPass(
        "DebugAlbedoPass",
        [&](RenderGraph::Builder& builder, GraphicPassSettings&)
        {
            auto& blackBoard = rg.getBlackBoard();
            auto  diffuse    = blackBoard.getHandle("diffuse");
            auto  output     = blackBoard.getHandle(RENDER_VIEW_PORT_IMAGE_NAME);

            builder.readTexture(diffuse);
            builder.writeTexture(output);

            RenderGraphPassDescriptor desc{};
            desc.setTextures({output, diffuse})
                .addSubpass({.inputAttachments = {diffuse}, .outputAttachments = {output}, .disableDepthTest = true});
            builder.declare(desc);
        },
        [&](RenderPassContext& context)
        {
            auto& recorder   = context.recorder;
            auto& blackBoard = rg.getBlackBoard();
            recorder.getPipelineState()
                .setPipelineLayout(*mFullscreenPipelineLayout)
                .setRasterizationState({.cullMode = VK_CULL_MODE_NONE})
                .setDepthStencilState({.depthTestEnable = false});

            recorder.bindImage(0, blackBoard.getImageView("diffuse"))
                .flushAndDraw(3, 1, 0, 0);
        });
}

void AlbedoRenderer::updateGui(EditorApplication& editor)
{
    (void)editor;
}
