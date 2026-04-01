#include "RestirIntegrator.h"

#include "imgui.h"
#include "Common/Distrib.hpp"
#include "Common/ResourceCache.h"
#include "Scene/Compoments/Camera.h"

RestirIntegrator::RestirIntegrator(Device& device) : Integrator(device) {
    initialLayout = std::make_unique<PipelineLayout>(device, ShaderPipelineKey{
                                                                 "Raytracing/RestirDI/initial_sample.rgen",
                                                                 "Raytracing/PT/miss.rmiss",
                                                                 "Raytracing/PT/miss_shadow.rmiss",
                                                                 "Raytracing/PT/closesthit.rchit",
                                                                 "Raytracing/ray.rahit",
                                                             });

    temporalLayout = std::make_unique<PipelineLayout>(device, ShaderPipelineKey{
                                                                  "Raytracing/RestirDI/tempor_reuse.rgen",
                                                                  "Raytracing/PT/miss.rmiss",
                                                                  "Raytracing/PT/miss_shadow.rmiss",
                                                                  "Raytracing/PT/closesthit.rchit",
                                                                  "Raytracing/ray.rahit",
                                                              });

    spatialLayout = std::make_unique<PipelineLayout>(device, ShaderPipelineKey{
                                                                 "Raytracing/RestirDI/spatial_reuse.rgen",
                                                                 "Raytracing/PT/miss.rmiss",
                                                                 "Raytracing/PT/miss_shadow.rmiss",
                                                                 "Raytracing/PT/closesthit.rchit",
                                                                 "Raytracing/ray.rahit",
                                                             });

    outputLayout = std::make_unique<PipelineLayout>(device, ShaderPipelineKey{
                                                                "Raytracing/RestirDI/output.rgen",
                                                                "Raytracing/PT/miss.rmiss",
                                                                "Raytracing/PT/miss_shadow.rmiss",
                                                                "Raytracing/PT/closesthit.rchit",
                                                                "Raytracing/ray.rahit",
                                                            });
}

void RestirIntegrator::updateReservoirBinding(const std::array<std::unique_ptr<Buffer>, ReservoirCount>& buffers, uint32_t temporalSlot, uint32_t passSlot, uint32_t spatialSlot) {
    if (temporalSlot >= ReservoirCount || passSlot >= ReservoirCount || spatialSlot >= ReservoirCount) {
        LOGE("ReSTIR reservoir slot index out of range: temporal={}, pass={}, spatial={}", temporalSlot, passSlot, spatialSlot);
        return;
    }
    if (!buffers[temporalSlot] || !buffers[passSlot] || !buffers[spatialSlot]) {
        LOGE("ReSTIR reservoir buffer is null: temporal={}, pass={}, spatial={}", temporalSlot, passSlot, spatialSlot);
        return;
    }
    entry_->sceneDesc.restir_temporal_reservoir_addr = buffers[temporalSlot]->getDeviceAddress();
    entry_->sceneDesc.restir_pass_reservoir_addr     = buffers[passSlot]->getDeviceAddress();
    entry_->sceneDesc.restir_spatial_reservoir_addr  = buffers[spatialSlot]->getDeviceAddress();
    entry_->sceneDescBuffer->uploadData(&entry_->sceneDesc, sizeof(SceneDesc));
}

void RestirIntegrator::render(RenderGraph& renderGraph) {
    pcPath.light_num = static_cast<uint32_t>(entry_->lights.size());

    if (!entry_->primAreaBuffersInitialized) {
        initLightAreaDistribution(renderGraph);
    }

    if (camera->moving())
        pcPath.frame_num_from_view_changed = 0;

    auto output = renderGraph.getBlackBoard().contains(RT_IMAGE_NAME) ? renderGraph.getBlackBoard().getHandle(RT_IMAGE_NAME) : renderGraph.createTexture(RT_IMAGE_NAME, {width, height, TextureUsage::STORAGE | TextureUsage::TRANSFER_SRC | TextureUsage::SAMPLEABLE, VK_FORMAT_R32G32B32A32_SFLOAT});
    if (!renderGraph.getBlackBoard().contains(RT_IMAGE_NAME)) {
        renderGraph.getBlackBoard().put(RT_IMAGE_NAME, output);
    }

    if (pcPath.enable_di == 0 && pcPath.enable_gi == 0) {
        pcPath.enable_di = 1;
    }

    auto addRestirChain = [this, &renderGraph, output](
                              const char*                                                passPrefix,
                              const std::array<std::unique_ptr<Buffer>, ReservoirCount>& buffers,
                              const RestirDIPC&                                          chainPc,
                              bool                                                       advanceFrame) {
        const bool runTemporalPass = chainPc.do_temporal_reuse > 0 && chainPc.frame_num > 0;
        const bool runSpatialPass  = chainPc.do_spatial_reuse > 0;

        const uint32_t temporalInputSlot  = ReservoirWorkA;
        const uint32_t temporalOutputSlot = ReservoirWorkB;
        const uint32_t spatialInputSlot   = runTemporalPass ? temporalOutputSlot : ReservoirWorkA;
        const uint32_t spatialOutputSlot  = spatialInputSlot == ReservoirWorkA ? ReservoirWorkB : ReservoirWorkA;
        const uint32_t finalInputSlot     = runSpatialPass ? spatialOutputSlot : spatialInputSlot;

        const auto* buffersPtr = &buffers;

        renderGraph.addRaytracingPass(
            std::string(passPrefix) + " Initial Sample",
            [this, output](RenderGraph::Builder& builder, RaytracingPassSettings& settings) {
                settings.accel                       = &entry_->tlas;
                settings.pipelineLayout              = initialLayout.get();
                settings.rTPipelineSettings.dims     = {width, height, 1};
                settings.rTPipelineSettings.maxDepth = 5;
                builder.writeTexture(output, TextureUsage::STORAGE);
            },
            [this, &renderGraph, buffersPtr, chainPc](RenderPassContext& context) {
                updateReservoirBinding(*buffersPtr, ReservoirHistory, ReservoirWorkA, ReservoirWorkB);
                bindRaytracingResources(context.commandBuffer);
                renderContext->bindPushConstants(chainPc);
                renderContext->bindImage(0, renderGraph.getBlackBoard().getImageView(RT_IMAGE_NAME));
                renderContext->traceRay(context.commandBuffer, {width, height, 1});
            });

        if (runTemporalPass) {
            renderGraph.addRaytracingPass(
                std::string(passPrefix) + " Temporal",
                [this, output](RenderGraph::Builder& builder, RaytracingPassSettings& settings) {
                    settings.accel                       = &entry_->tlas;
                    settings.pipelineLayout              = temporalLayout.get();
                    settings.rTPipelineSettings.dims     = {width, height, 1};
                    settings.rTPipelineSettings.maxDepth = 5;
                    builder.writeTexture(output, TextureUsage::STORAGE);
                },
                [this, &renderGraph, buffersPtr, chainPc, temporalInputSlot, temporalOutputSlot](RenderPassContext& context) {
                    updateReservoirBinding(*buffersPtr, ReservoirHistory, temporalInputSlot, temporalOutputSlot);
                    bindRaytracingResources(context.commandBuffer);
                    renderContext->bindPushConstants(chainPc);
                    renderContext->bindImage(0, renderGraph.getBlackBoard().getImageView(RT_IMAGE_NAME));
                    renderContext->traceRay(context.commandBuffer, {width, height, 1});
                });
        }

        if (runSpatialPass) {
            renderGraph.addRaytracingPass(
                std::string(passPrefix) + " Spatial",
                [this, output](RenderGraph::Builder& builder, RaytracingPassSettings& settings) {
                    settings.accel                       = &entry_->tlas;
                    settings.pipelineLayout              = spatialLayout.get();
                    settings.rTPipelineSettings.dims     = {width, height, 1};
                    settings.rTPipelineSettings.maxDepth = 5;
                    builder.writeTexture(output, TextureUsage::STORAGE);
                },
                [this, &renderGraph, buffersPtr, chainPc, spatialInputSlot, spatialOutputSlot](RenderPassContext& context) {
                    updateReservoirBinding(*buffersPtr, ReservoirHistory, spatialInputSlot, spatialOutputSlot);
                    bindRaytracingResources(context.commandBuffer);
                    renderContext->bindPushConstants(chainPc);
                    renderContext->bindImage(0, renderGraph.getBlackBoard().getImageView(RT_IMAGE_NAME));
                    renderContext->traceRay(context.commandBuffer, {width, height, 1});
                });
        }

        const std::string finalPassName = chainPc.restir_mode == 1 ? "Restir GI Pass" : "Restir DI Pass";
        renderGraph.addRaytracingPass(
            finalPassName,
            [this, output](RenderGraph::Builder& builder, RaytracingPassSettings& settings) {
                settings.accel                       = &entry_->tlas;
                settings.pipelineLayout              = outputLayout.get();
                settings.rTPipelineSettings.dims     = {width, height, 1};
                settings.rTPipelineSettings.maxDepth = 5;
                builder.writeTexture(output, TextureUsage::STORAGE);
            },
            [this, &renderGraph, buffersPtr, chainPc, finalInputSlot, advanceFrame](RenderPassContext& context) {
                updateReservoirBinding(*buffersPtr, ReservoirHistory, finalInputSlot, finalInputSlot);
                bindRaytracingResources(context.commandBuffer);
                renderContext->bindPushConstants(chainPc);
                renderContext->bindImage(0, renderGraph.getBlackBoard().getImageView(RT_IMAGE_NAME));
                renderContext->traceRay(context.commandBuffer, {width, height, 1});
                if (advanceFrame) {
                    pcPath.frame_num++;
                    pcPath.frame_num_from_view_changed++;
                    pcPath.gbuffer_current_index ^= 1u;
                }
            });
    };

    const bool runDi = pcPath.enable_di > 0;
    const bool runGi = pcPath.enable_gi > 0;

    if (runDi) {
        RestirDIPC diPc      = pcPath;
        diPc.restir_mode     = 0;
        diPc.output_additive = 0;
        addRestirChain("ReSTIR DI", reservoirBuffers, diPc, !runGi);
    }

    if (runGi) {
        RestirDIPC giPc      = pcPath;
        giPc.restir_mode     = 1;
        giPc.output_additive = runDi ? 1 : 0;
        addRestirChain("ReSTIR GI", giReservoirBuffers, giPc, true);
    }
}

void RestirIntegrator::initScene(RTSceneEntry& entry) {
    Integrator::initScene(entry);

    for (uint32_t i = 0; i < ReservoirCount; i++) {
        reservoirBuffers[i] = std::make_unique<Buffer>(
            device,
            sizeof(RestirReservoir) * width * height,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            VMA_MEMORY_USAGE_GPU_ONLY);
        giReservoirBuffers[i] = std::make_unique<Buffer>(
            device,
            sizeof(RestirReservoir) * width * height,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            VMA_MEMORY_USAGE_GPU_ONLY);
    }
    gBuffer = std::make_unique<Buffer>(device, sizeof(GBuffer) * width * height * 2, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VMA_MEMORY_USAGE_GPU_ONLY);

    entry.sceneDesc.gbuffer_addr = gBuffer->getDeviceAddress();
    updateReservoirBinding(reservoirBuffers, ReservoirHistory, ReservoirWorkA, ReservoirWorkB);

    pcPath.light_num                    = entry.lights.size();
    pcPath.max_depth                    = 1;
    pcPath.min_depth                    = 0;
    pcPath.enable_accumulation          = 1;
    pcPath.frame_num                    = 0;
    pcPath.do_spatial_reuse             = false;
    pcPath.do_temporal_reuse            = false;
    pcPath.spatial_sample_count         = 0;
    pcPath.temporal_depth_threshold     = 0.1f;
    pcPath.temporal_normal_threshold    = 0.5f;
    pcPath.spatial_depth_threshold      = 0.1f;
    pcPath.spatial_normal_threshold     = 0.5f;
    pcPath.spatial_sampling_radius      = 10.0f;
    pcPath.temporal_search_radius       = 4;
    pcPath.enable_material_similarity   = 1;
    pcPath.gbuffer_current_index        = 0;
    pcPath.max_history_length           = 20;
    pcPath.per_frame_light_sample_count = 4;
    pcPath.per_frame_brdf_sample_count  = 0;
    pcPath.enable_di                    = 1;
    pcPath.enable_gi                    = 0;
    pcPath.restir_mode                  = 0;
    pcPath.output_additive              = 0;
    pcPath.gi_sample_count              = 2;
    pcPath.gi_scale                     = 1.0f;
    pcPath.debug_mode                   = 0;
    pcPath.debug_scale                  = 1.0f;
}

void RestirIntegrator::onResize(uint32_t newWidth, uint32_t newHeight) {
    if (newWidth == width && newHeight == height) {
        return;
    }
    Integrator::onResize(newWidth, newHeight);
    if (!entry_) {
        return;
    }

    for (uint32_t i = 0; i < ReservoirCount; i++) {
        reservoirBuffers[i] = std::make_unique<Buffer>(
            device,
            sizeof(RestirReservoir) * width * height,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            VMA_MEMORY_USAGE_GPU_ONLY);
        giReservoirBuffers[i] = std::make_unique<Buffer>(
            device,
            sizeof(RestirReservoir) * width * height,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            VMA_MEMORY_USAGE_GPU_ONLY);
    }

    gBuffer = std::make_unique<Buffer>(
        device,
        sizeof(GBuffer) * width * height * 2,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VMA_MEMORY_USAGE_GPU_ONLY);

    entry_->sceneDesc.gbuffer_addr = gBuffer->getDeviceAddress();
    updateReservoirBinding(reservoirBuffers, ReservoirHistory, ReservoirWorkA, ReservoirWorkB);

    pcPath.frame_num                   = 0;
    pcPath.frame_num_from_view_changed = 0;
    pcPath.gbuffer_current_index       = 0;
}

void RestirIntegrator::onUpdateGUI() {
    Integrator::onUpdateGUI();
    ImGui::Checkbox("Enable DI", reinterpret_cast<bool*>(&pcPath.enable_di));
    ImGui::Checkbox("Enable GI", reinterpret_cast<bool*>(&pcPath.enable_gi));
    if (pcPath.enable_di == 0 && pcPath.enable_gi == 0) {
        pcPath.enable_di = 1;
    }
    ImGui::Checkbox("Do temporal reuse", reinterpret_cast<bool*>(&pcPath.do_temporal_reuse));
    ImGui::Checkbox("Do spatial reuse", reinterpret_cast<bool*>(&pcPath.do_spatial_reuse));
    bool enableAccumulation = pcPath.enable_accumulation > 0;
    if (ImGui::Checkbox("Enable Accumulation", &enableAccumulation)) {
        pcPath.enable_accumulation = enableAccumulation ? 1u : 0u;
        pcPath.frame_num_from_view_changed = 0;
    }
    ImGui::SliderInt("Spatial sample count", reinterpret_cast<int*>(&pcPath.spatial_sample_count), 1, 32);
    ImGui::SliderFloat("Temporal depth threshold", &pcPath.temporal_depth_threshold, 0.001f, 1.0f, "%.4f", ImGuiSliderFlags_Logarithmic);
    ImGui::SliderFloat("Temporal normal threshold", &pcPath.temporal_normal_threshold, 0.0f, 1.0f);
    ImGui::SliderInt("Temporal search radius", reinterpret_cast<int*>(&pcPath.temporal_search_radius), 0, 16);
    ImGui::SliderFloat("Spatial depth threshold", &pcPath.spatial_depth_threshold, 0.001f, 1.0f, "%.4f", ImGuiSliderFlags_Logarithmic);
    ImGui::SliderFloat("Spatial normal threshold", &pcPath.spatial_normal_threshold, 0.0f, 1.0f);
    ImGui::SliderFloat("Spatial radius", &pcPath.spatial_sampling_radius, 1.0f, 32.0f);
    ImGui::Checkbox("Material similarity", reinterpret_cast<bool*>(&pcPath.enable_material_similarity));
    ImGui::SliderInt("Max history length", reinterpret_cast<int*>(&pcPath.max_history_length), 1, 100);
    ImGui::SliderInt("Per frame DI light sample count", reinterpret_cast<int*>(&pcPath.per_frame_light_sample_count), 1, 64);
    ImGui::SliderInt("Per frame DI BRDF sample count", reinterpret_cast<int*>(&pcPath.per_frame_brdf_sample_count), 0, 64);
    ImGui::SliderInt("Per frame GI sample count", reinterpret_cast<int*>(&pcPath.gi_sample_count), 1, 64);
    ImGui::SliderFloat("GI scale", &pcPath.gi_scale, 0.0f, 10.0f);
    ImGui::Separator();
    ImGui::TextUnformatted("ReSTIR Debug View");
    static const char* kDebugModes[] = {
        "Final Lighting",
        "Selected Light Id",
        "Reservoir W",
        "Reservoir M",
        "Reservoir P-Hat",
        "Reservoir W Sum",
    };
    int debugMode = static_cast<int>(pcPath.debug_mode);
    if (ImGui::Combo("Debug mode", &debugMode, kDebugModes, IM_ARRAYSIZE(kDebugModes))) {
        pcPath.debug_mode = static_cast<uint>(debugMode);
    }
    ImGui::SliderFloat("Debug scale", &pcPath.debug_scale, 0.01f, 100.0f, "%.3f", ImGuiSliderFlags_Logarithmic);
}
