#pragma once
#include <array>
#include "Integrator.h"
#include "Raytracing/RestirDI/di_commons.h"
class RestirIntegrator : public Integrator {
public:
    RestirIntegrator(Device& device);
    void render(RenderGraph& renderGraph) override;
    void initScene(RTSceneEntry& entry) override;
    void onResize(uint32_t newWidth, uint32_t newHeight) override;
    void onUpdateGUI() override;

protected:
    enum ReservoirSlot : uint32_t {
        ReservoirHistory = 0,
        ReservoirWorkA   = 1,
        ReservoirWorkB   = 2,
        ReservoirCount   = 3
    };

    RestirDIPC pcPath{};
    void       updateReservoirBinding(const std::array<std::unique_ptr<Buffer>, ReservoirCount>& buffers, uint32_t temporalSlot, uint32_t passSlot, uint32_t spatialSlot);

    std::unique_ptr<PipelineLayout> initialLayout;
    std::unique_ptr<PipelineLayout> temporalLayout;
    std::unique_ptr<PipelineLayout> spatialLayout;
    std::unique_ptr<PipelineLayout> outputLayout;

    std::array<std::unique_ptr<Buffer>, ReservoirCount> reservoirBuffers{};
    std::array<std::unique_ptr<Buffer>, ReservoirCount> giReservoirBuffers{};
    std::unique_ptr<Buffer>                             gBuffer{nullptr};
};
