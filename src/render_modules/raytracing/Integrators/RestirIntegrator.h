#pragma once
#include <array>
#include "Integrator.h"
#include "RenderPasses/GBufferPass.h"
#include "Raytracing/RestirDI/di_commons.h"
#include "Raytracing/RestirGI/gi_commons.h"
class RestirIntegrator : public Integrator
{
public:
    RestirIntegrator(Device& device);
    void init() override;
    void render(RenderGraph& renderGraph) override;
    void initScene(RTSceneEntry& entry) override;
    void onResize(uint32_t newWidth, uint32_t newHeight) override;
    void onUpdateGUI() override;

protected:
    static constexpr uint32_t PassSceneDescBufferCount = 16;

    struct ReuseSettings
    {
        uint32_t do_temporal_reuse             = 0;
        uint32_t do_spatial_reuse              = 0;
        uint32_t spatial_sample_count          = 8;
        float    temporal_depth_threshold      = 0.1f;
        float    temporal_normal_threshold     = 0.5f;
        uint32_t temporal_search_radius        = 4;
        float    spatial_depth_threshold       = 0.1f;
        float    spatial_normal_threshold      = 0.5f;
        float    spatial_sampling_radius       = 10.0f;
        uint32_t enable_material_similarity    = 1;
        uint32_t max_history_length            = 20;
        uint32_t max_reservoir_age             = 30;
        uint32_t temporal_bias_correction_mode = 1;// 0: Off, 1: Basic, 2: Ray-traced
        uint32_t spatial_bias_correction_mode  = 1;// 0: Off, 1: Basic, 2: Ray-traced
        uint32_t enable_permutation_sampling   = 1;
        uint32_t enable_fallback_sampling      = 1;
    };

    enum ReservoirSlot : uint32_t
    {
        ReservoirHistory = 0,
        ReservoirWorkA   = 1,
        ReservoirWorkB   = 2,
        ReservoirCount   = 3
    };

    RestirDIPC    pcPath{};
    ReuseSettings diReuseSettings{};
    ReuseSettings giReuseSettings{};
    void          updateReservoirBinding(const std::array<std::unique_ptr<Buffer>, ReservoirCount>& buffers, uint32_t temporalSlot, uint32_t passSlot, uint32_t spatialSlot);
    Buffer&       preparePassSceneDesc(const std::array<std::unique_ptr<Buffer>, ReservoirCount>& buffers, uint32_t temporalSlot, uint32_t passSlot, uint32_t spatialSlot);

    std::unique_ptr<PipelineLayout> initialLayout;
    std::unique_ptr<PipelineLayout> temporalLayout;
    std::unique_ptr<PipelineLayout> spatialLayout;
    std::unique_ptr<PipelineLayout> outputLayout;
    std::unique_ptr<PipelineLayout> giInitialLayout;
    std::unique_ptr<PipelineLayout> giTemporalLayout;
    std::unique_ptr<PipelineLayout> giSpatialLayout;
    std::unique_ptr<PipelineLayout> giOutputLayout;
    std::unique_ptr<PipelineLayout> gbufferRtLayout;
    std::unique_ptr<GBufferPass>    gbufferPass;

    std::array<std::unique_ptr<Buffer>, ReservoirCount>           reservoirBuffers{};
    std::array<std::unique_ptr<Buffer>, ReservoirCount>           giReservoirBuffers{};
    std::array<std::unique_ptr<Buffer>, PassSceneDescBufferCount> passSceneDescBuffers{};
    uint32_t                                                      passSceneDescCursor = 0;
    std::unique_ptr<Buffer>                                       gBuffer{nullptr};
    std::unique_ptr<Buffer>                                       gBufferScratch{nullptr};
    bool                                                          useRasterGBuffer = false;
};
