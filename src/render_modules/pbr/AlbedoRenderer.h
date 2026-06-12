#pragma once

#include "app/editor/Renderer.h"
#include "RenderPasses/RenderPassBase.h"
#include "RenderPasses/GBufferPass.h"

class PipelineLayout;

class AlbedoRenderer final : public EditorRenderer
{
public:
    std::string_view getName() const override { return "Albedo"; }
    void             initialize(EditorApplication& editor) override;
    void             onActivated(EditorApplication& editor) override;
    void             onSceneLoaded(EditorApplication& editor) override;
    void             render(EditorApplication& editor, RenderGraph& renderGraph) override;
    void             updateGui(EditorApplication& editor) override;

private:
    std::unique_ptr<GBufferPass>    mGBufferPass;
    std::unique_ptr<PipelineLayout> mFullscreenPipelineLayout;
    bool                            mInitialized = false;
};
