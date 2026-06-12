#pragma once
#include "RenderPassBase.h"
#include "Core/PipelineLayout.h"
#include "RenderGraph/RenderGraphId.h"

#include <array>
#include <memory>

enum class RasterGIMethod : uint32_t
{
    None = 0,
    Ibl,
    Count
};

class GBufferPass : public PassBase
{
public:
    void render(RenderGraph& rg) override;
    void renderToBuffer(RenderGraph& rg, RenderGraphHandle outputBuffer, RenderGraphHandle directLightingImage = RenderGraphHandle::InvalidHandle());
    void init() override;

private:
    std::unique_ptr<PipelineLayout> mPipelineLayout{nullptr};

    // Device&                         device;
};

class ForwardPass : public PassBase
{
public:
    void render(RenderGraph& rg) override;
    void init() override;

private:
    std::unique_ptr<PipelineLayout> mPipelineLayout{nullptr};
};

class RasterLightingPass : public PassBase
{
public:
    void init() override;
    void render(RenderGraph& rg) override;
    void updateGui() override;

protected:
    int                                      debugMode = 0;
    std::array<PipelineLayout*, 2>           mDirectPipelineLayouts{};
    std::array<PipelineLayout*, 2>           mGIPipelineLayouts{};
    PipelineLayout*                          mCompositePipelineLayout{nullptr};
};

class RasterDirectLightingPass : public PassBase
{
public:
    void init() override;
    void render(RenderGraph& rg) override;
    void updateGui() override;

    int getDebugMode() const { return debugMode; }

private:
    int                            debugMode = 0;
    std::array<PipelineLayout*, 2> mPipelineLayouts{};
};

class RasterGIPass : public PassBase
{
public:
    void init() override;
    void render(RenderGraph& rg) override;
    void updateGui() override;
    void setMethod(RasterGIMethod method) { mMethod = method; }
    RasterGIMethod getMethod() const { return mMethod; }

private:
    RasterGIMethod                   mMethod{RasterGIMethod::None};
    int                              debugMode = 0;
    std::array<PipelineLayout*, 2>    mPipelineLayouts{};
};

class RasterCompositePass : public PassBase
{
public:
    void init() override;
    void render(RenderGraph& rg) override;
    void updateGui() override;
    void setDebugMode(int mode) { debugMode = mode; }

private:
    int             debugMode = 0;
    PipelineLayout* mPipelineLayout{nullptr};
};
