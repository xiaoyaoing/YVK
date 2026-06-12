#pragma once

#include "app/editor/Renderer.h"
#include "Rendering/IBL.h"
#include "RenderPasses/RenderPassBase.h"
#include "RenderPasses/GBufferPass.h"
#include "render_modules/vxgi/FinalLightingPass.h"
#include "render_modules/vxgi/VisualizeVoxelPass.h"

struct RTSceneEntry;
class Scene;

enum class RasterRendererGIMode : int
{
    None = 0,
    Ibl,
    Vxgi,
};

class PbrRenderer final : public EditorRenderer
{
public:
    std::string_view getName() const override { return "PBR"; }
    void             initialize(EditorApplication& editor) override;
    void             onActivated(EditorApplication& editor) override;
    void             onSceneLoaded(EditorApplication& editor) override;
    void             render(EditorApplication& editor, RenderGraph& renderGraph) override;
    void             updateGui(EditorApplication& editor) override;

private:
    void updateVxgiClipRegions(EditorApplication& editor);
    void drawVxgiVisualization(RenderGraph& renderGraph);

    std::unique_ptr<GBufferPass>                mGBufferPass;
    std::unique_ptr<PassBase>                   mShadowMapPass;
    std::unique_ptr<RasterDirectLightingPass>   mDirectLightingPass;
    std::unique_ptr<RasterGIPass>               mGIPass;
    std::unique_ptr<RasterCompositePass>        mCompositePass;
    std::vector<std::unique_ptr<PassBase>>      mVxgiPasses;
    FinalLightingPass                           mVxgiFinalGIPass;
    VisualizeVoxelPass                          mVxgiVisualizeVoxelPass;
    RasterRendererGIMode                        mGIMode{RasterRendererGIMode::Ibl};
    bool                                        mVisualizeClipRegion[6]{false, false, false, false, false, false};
    bool                                        mVisualizeRadiance = false;
    std::unique_ptr<IBL>                        ibl;
    std::unique_ptr<Primitive>                  cube;
    std::unique_ptr<Texture>                    environmentCube{nullptr};
    std::unique_ptr<Texture>                    environmentCubeAsync{nullptr};
    float                                       exposure     = 4.5f;
    float                                       gamma        = 2.2f;
    bool                                        mInitialized = false;
};
