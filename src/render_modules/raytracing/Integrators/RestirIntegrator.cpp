#include "RestirIntegrator.h"

#include "imgui.h"
#include "Common/Distrib.hpp"
#include "Common/ResourceCache.h"
#include "Core/CommandRecorder.h"
#include "Scene/Compoments/Camera.h"

namespace
{
    constexpr const char* kRestirDiOutputName = "restir_di_output";
    constexpr const char* kRestirGiOutputName = "restir_gi_output";

    uint32_t frameUniformRandom(const uint32_t frameNum)
    {
        // Match RTXDI JenkinsHash(frameIndex) used for temporal uniform random.
        uint32_t x = frameNum;
        x          = (x + 0x7ed55d16u) + (x << 12u);
        x          = (x ^ 0xc761c23cu) ^ (x >> 19u);
        x          = (x + 0x165667b1u) + (x << 5u);
        x          = (x + 0xd3a2646cu) ^ (x << 9u);
        x          = (x + 0xfd7046c5u) + (x << 3u);
        x          = (x ^ 0xb55a4f09u) ^ (x >> 16u);
        return x;
    }

    struct RestirCombinePC
    {
        uint32_t enable_di;
        uint32_t enable_gi;
        uint32_t enable_accumulation;
        uint32_t frame_num_from_view_changed;
        uint32_t debug_mode;
    };
}// namespace

RestirIntegrator::RestirIntegrator(Device& device) : Integrator(device)
{
    gbufferRtLayout = std::make_unique<PipelineLayout>(device, ShaderPipelineKey{
                                                                   "Raytracing/RestirDI/gbuffer_only.rgen",
                                                                   "Raytracing/PT/miss.rmiss",
                                                                   "Raytracing/PT/miss_shadow.rmiss",
                                                                   "Raytracing/PT/closesthit.rchit",
                                                                   "Raytracing/ray.rahit",
                                                               });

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

    giInitialLayout  = std::make_unique<PipelineLayout>(device, ShaderPipelineKey{
                                                                   "Raytracing/RestirGI/initial_sample_gi.rgen",
                                                                   "Raytracing/PT/miss.rmiss",
                                                                   "Raytracing/PT/miss_shadow.rmiss",
                                                                   "Raytracing/PT/closesthit.rchit",
                                                                   "Raytracing/ray.rahit",
                                                               });
    giTemporalLayout = std::make_unique<PipelineLayout>(device, ShaderPipelineKey{
                                                                    "Raytracing/RestirGI/tempor_reuse_gi.rgen",
                                                                    "Raytracing/PT/miss.rmiss",
                                                                    "Raytracing/PT/miss_shadow.rmiss",
                                                                    "Raytracing/PT/closesthit.rchit",
                                                                    "Raytracing/ray.rahit",
                                                                });
    giSpatialLayout  = std::make_unique<PipelineLayout>(device, ShaderPipelineKey{
                                                                   "Raytracing/RestirGI/spatial_reuse_gi.rgen",
                                                                   "Raytracing/PT/miss.rmiss",
                                                                   "Raytracing/PT/miss_shadow.rmiss",
                                                                   "Raytracing/PT/closesthit.rchit",
                                                                   "Raytracing/ray.rahit",
                                                               });
    giOutputLayout   = std::make_unique<PipelineLayout>(device, ShaderPipelineKey{
                                                                  "Raytracing/RestirGI/output_gi.rgen",
                                                                  "Raytracing/PT/miss.rmiss",
                                                                  "Raytracing/PT/miss_shadow.rmiss",
                                                                  "Raytracing/PT/closesthit.rchit",
                                                                  "Raytracing/ray.rahit",
                                                              });
}

void RestirIntegrator::init()
{
    Integrator::init();
    gbufferPass = std::make_unique<GBufferPass>();
    gbufferPass->init();
}

void RestirIntegrator::updateReservoirBinding(const std::array<std::unique_ptr<Buffer>, ReservoirCount>& buffers, uint32_t temporalSlot, uint32_t passSlot, uint32_t spatialSlot)
{
    if (temporalSlot >= ReservoirCount || passSlot >= ReservoirCount || spatialSlot >= ReservoirCount)
    {
        LOGE("ReSTIR reservoir slot index out of range: temporal={}, pass={}, spatial={}", temporalSlot, passSlot, spatialSlot);
        return;
    }
    if (!entry_ || !entry_->sceneDescBuffer)
    {
        LOGE("ReSTIR scene description buffer is not initialized during reservoir binding update");
        return;
    }
    if (!buffers[temporalSlot] || !buffers[passSlot] || !buffers[spatialSlot])
    {
        LOGE("ReSTIR reservoir buffer is null: temporal={}, pass={}, spatial={}", temporalSlot, passSlot, spatialSlot);
        return;
    }
    entry_->sceneDesc.restir_temporal_reservoir_addr = buffers[temporalSlot]->getDeviceAddress();
    entry_->sceneDesc.restir_pass_reservoir_addr     = buffers[passSlot]->getDeviceAddress();
    entry_->sceneDesc.restir_spatial_reservoir_addr  = buffers[spatialSlot]->getDeviceAddress();
    entry_->sceneDescBuffer->uploadData(&entry_->sceneDesc, sizeof(SceneDesc));
}

Buffer& RestirIntegrator::preparePassSceneDesc(const std::array<std::unique_ptr<Buffer>, ReservoirCount>& buffers, uint32_t temporalSlot, uint32_t passSlot, uint32_t spatialSlot)
{
    if (temporalSlot >= ReservoirCount || passSlot >= ReservoirCount || spatialSlot >= ReservoirCount)
    {
        LOGE("ReSTIR reservoir slot index out of range: temporal={}, pass={}, spatial={}", temporalSlot, passSlot, spatialSlot);
        CHECK_RESULT(false);
    }
    if (!buffers[temporalSlot] || !buffers[passSlot] || !buffers[spatialSlot])
    {
        LOGE("ReSTIR reservoir buffer is null: temporal={}, pass={}, spatial={}", temporalSlot, passSlot, spatialSlot);
        CHECK_RESULT(false);
    }
    auto& sceneDescBuffer = passSceneDescBuffers[passSceneDescCursor];
    if (!sceneDescBuffer)
    {
        LOGE("ReSTIR per-pass scene desc buffer not initialized: slot={}", passSceneDescCursor);
        CHECK_RESULT(false);
    }

    SceneDesc passSceneDesc                      = entry_->sceneDesc;
    passSceneDesc.restir_temporal_reservoir_addr = buffers[temporalSlot]->getDeviceAddress();
    passSceneDesc.restir_pass_reservoir_addr     = buffers[passSlot]->getDeviceAddress();
    passSceneDesc.restir_spatial_reservoir_addr  = buffers[spatialSlot]->getDeviceAddress();
    sceneDescBuffer->uploadData(&passSceneDesc, sizeof(SceneDesc));

    Buffer& result      = *sceneDescBuffer;
    passSceneDescCursor = (passSceneDescCursor + 1u) % PassSceneDescBufferCount;
    return result;
}

void RestirIntegrator::render(RenderGraph& renderGraph)
{
    if (pcPath.debug_mode > 3u)
    {
        pcPath.debug_mode = 0u;
    }
    passSceneDescCursor = 0;
    pcPath.light_num    = static_cast<uint32_t>(entry_->lights.size());

    if (!entry_->primAreaBuffersInitialized)
    {
        initLightAreaDistribution(renderGraph);
    }

    if (camera->moving())
        pcPath.frame_num_from_view_changed = 0;

    auto output = renderGraph.getBlackBoard().contains(RT_IMAGE_NAME) ? renderGraph.getBlackBoard().getHandle(RT_IMAGE_NAME) : renderGraph.createTexture(RT_IMAGE_NAME, {width, height, TextureUsage::STORAGE | TextureUsage::TRANSFER_SRC | TextureUsage::SAMPLEABLE, VK_FORMAT_R32G32B32A32_SFLOAT});
    if (!renderGraph.getBlackBoard().contains(RT_IMAGE_NAME))
    {
        renderGraph.getBlackBoard().put(RT_IMAGE_NAME, output);
    }

    if (pcPath.enable_di == 0 && pcPath.enable_gi == 0)
    {
        pcPath.enable_gi = 1;
    }
    const bool runDi = pcPath.enable_di > 0;
    const bool runGi = pcPath.enable_gi > 0;

    auto gbufferHandle          = renderGraph.importBuffer("restir_gbuffer_pingpong", gBuffer.get());
    auto importReservoirHandles = [&renderGraph](const char* baseName, const std::array<std::unique_ptr<Buffer>, ReservoirCount>& buffers)
    {
        std::array<RenderGraphHandle, ReservoirCount> handles{};
        for (uint32_t i = 0; i < ReservoirCount; ++i)
        {
            handles[i] = renderGraph.importBuffer(std::string(baseName) + "_" + std::to_string(i), buffers[i].get());
        }
        return handles;
    };
    std::array<RenderGraphHandle, ReservoirCount> diReservoirHandles{};
    std::array<RenderGraphHandle, ReservoirCount> giReservoirHandles{};
    if (runDi)
    {
        diReservoirHandles = importReservoirHandles("restir_di_reservoir", reservoirBuffers);
    }
    if (runGi)
    {
        giReservoirHandles = importReservoirHandles("restir_gi_reservoir", giReservoirBuffers);
    }

    if (useRasterGBuffer && gBufferScratch)
    {
        auto scratchHandle = renderGraph.importBuffer("restir_gbuffer_scratch", gBufferScratch.get());
        gbufferPass->renderToBuffer(renderGraph, scratchHandle);

        struct CopyGBufferPC
        {
            uint32_t dst_offset;
            uint32_t count;
        };

        renderGraph.addComputePass(
            "ReSTIR GBuffer Copy",
            [scratchHandle, gbufferHandle](RenderGraph::Builder& builder, ComputePassSettings& settings)
            {
                builder.readBuffer(scratchHandle, RenderGraphBuffer::Usage::READ);
                builder.writeBuffer(gbufferHandle, RenderGraphBuffer::Usage::STORAGE);
            },
            [this](RenderPassContext& context)
            {
                auto&         recorder = context.recorder;
                CopyGBufferPC pc{
                    .dst_offset = pcPath.gbuffer_current_index * width * height,
                    .count      = width * height,
                };
                recorder.bindShaders({"Raytracing/RestirDI/copy_gbuffer.comp"});
                recorder.bindBuffer(0, *gBufferScratch).bindBuffer(1, *gBuffer).bindPushConstants(pc).dispatch((pc.count + 63u) / 64u, 1, 1);
            });
    }
    else
    {
        renderGraph.addRaytracingPass(
            "ReSTIR GBuffer",
            [this, gbufferHandle](RenderGraph::Builder& builder, RaytracingPassSettings& settings)
            {
                settings.accel                       = &entry_->tlas;
                settings.pipelineLayout              = gbufferRtLayout.get();
                settings.rTPipelineSettings.dims     = {width, height, 1};
                settings.rTPipelineSettings.maxDepth = 2;
                builder.writeBuffer(gbufferHandle, RenderGraphBuffer::Usage::STORAGE);
            },
            [this](RenderPassContext& context)
            {
                auto& recorder = context.recorder;
                bindRaytracingResources(recorder);
                recorder.bindPushConstants(pcPath);
                recorder.traceRay({width, height, 1});
            });
    }

    auto addRestirChain = [this, &renderGraph, gbufferHandle](
                              const char*                                                passPrefix,
                              const std::array<std::unique_ptr<Buffer>, ReservoirCount>& buffers,
                              std::array<RenderGraphHandle, ReservoirCount>              bufferHandles,
                              const RestirDIPC&                                          chainPc,
                              const RenderGraphHandle                                    chainOutput,
                              const std::string&                                         chainOutputName)
    {
        const bool runTemporalPass = chainPc.do_temporal_reuse > 0 && chainPc.frame_num > 0;
        const bool runSpatialPass  = chainPc.do_spatial_reuse > 0;

        const uint32_t  temporalInputSlot   = ReservoirWorkA;
        const uint32_t  temporalOutputSlot  = ReservoirWorkB;
        const uint32_t  spatialInputSlot    = runTemporalPass ? temporalOutputSlot : ReservoirWorkA;
        const uint32_t  spatialOutputSlot   = spatialInputSlot == ReservoirWorkA ? ReservoirWorkB : ReservoirWorkA;
        const uint32_t  finalInputSlot      = runSpatialPass ? spatialOutputSlot : spatialInputSlot;
        const bool      isGi                = chainPc.restir_mode == 1;
        PipelineLayout* chainInitialLayout  = isGi ? giInitialLayout.get() : initialLayout.get();
        PipelineLayout* chainTemporalLayout = isGi ? giTemporalLayout.get() : temporalLayout.get();
        PipelineLayout* chainSpatialLayout  = isGi ? giSpatialLayout.get() : spatialLayout.get();
        PipelineLayout* chainOutputLayout   = isGi ? giOutputLayout.get() : outputLayout.get();

        const auto* buffersPtr = &buffers;
        if (chainPc.do_temporal_reuse == 0)
        {
            // RenderGraph currently culls resources by read-ref count.
            // When temporal reuse is disabled, history can become write-only and be reported as unused.
            renderGraph.setOutput(bufferHandles[ReservoirHistory]);
        }

        renderGraph.addRaytracingPass(
            std::string(passPrefix) + " Initial Sample",
            [this, chainOutput, chainInitialLayout, bufferHandles, gbufferHandle](RenderGraph::Builder& builder, RaytracingPassSettings& settings)
            {
                settings.accel                       = &entry_->tlas;
                settings.pipelineLayout              = chainInitialLayout;
                settings.rTPipelineSettings.dims     = {width, height, 1};
                settings.rTPipelineSettings.maxDepth = 5;
                builder.writeTexture(chainOutput, RenderGraphTexture::Usage::STORAGE);
                builder.readBuffer(gbufferHandle, RenderGraphBuffer::Usage::READ);
                builder.writeBuffer(bufferHandles[ReservoirWorkA], RenderGraphBuffer::Usage::STORAGE);
            },
            [this, &renderGraph, buffersPtr, chainPc, chainOutputName](RenderPassContext& context)
            {
                auto&   recorder      = context.recorder;
                Buffer& passSceneDesc = preparePassSceneDesc(*buffersPtr, ReservoirHistory, ReservoirWorkA, ReservoirWorkB);
                bindRaytracingResources(recorder, &passSceneDesc);
                recorder.bindPushConstants(chainPc);
                recorder.bindImage(0, renderGraph.getBlackBoard().getImageView(chainOutputName));
                recorder.traceRay({width, height, 1});
            });

        if (runTemporalPass)
        {
            renderGraph.addRaytracingPass(
                std::string(passPrefix) + " Temporal",
                [this, chainOutput, chainTemporalLayout, bufferHandles, gbufferHandle, temporalInputSlot, temporalOutputSlot](RenderGraph::Builder& builder, RaytracingPassSettings& settings)
                {
                    settings.accel                       = &entry_->tlas;
                    settings.pipelineLayout              = chainTemporalLayout;
                    settings.rTPipelineSettings.dims     = {width, height, 1};
                    settings.rTPipelineSettings.maxDepth = 5;
                    builder.writeTexture(chainOutput, RenderGraphTexture::Usage::STORAGE);
                    builder.readBuffer(gbufferHandle, RenderGraphBuffer::Usage::READ);
                    builder.readBuffer(bufferHandles[ReservoirHistory], RenderGraphBuffer::Usage::READ);
                    builder.readBuffer(bufferHandles[temporalInputSlot], RenderGraphBuffer::Usage::READ);
                    builder.writeBuffer(bufferHandles[temporalOutputSlot], RenderGraphBuffer::Usage::STORAGE);
                },
                [this, &renderGraph, buffersPtr, chainPc, chainOutputName, temporalInputSlot, temporalOutputSlot](RenderPassContext& context)
                {
                    auto&   recorder      = context.recorder;
                    Buffer& passSceneDesc = preparePassSceneDesc(*buffersPtr, ReservoirHistory, temporalInputSlot, temporalOutputSlot);
                    bindRaytracingResources(recorder, &passSceneDesc);
                    recorder.bindPushConstants(chainPc);
                    recorder.bindImage(0, renderGraph.getBlackBoard().getImageView(chainOutputName));
                    recorder.traceRay({width, height, 1});
                });
        }

        if (runSpatialPass)
        {
            renderGraph.addRaytracingPass(
                std::string(passPrefix) + " Spatial",
                [this, chainOutput, chainSpatialLayout, bufferHandles, gbufferHandle, spatialInputSlot, spatialOutputSlot](RenderGraph::Builder& builder, RaytracingPassSettings& settings)
                {
                    settings.accel                       = &entry_->tlas;
                    settings.pipelineLayout              = chainSpatialLayout;
                    settings.rTPipelineSettings.dims     = {width, height, 1};
                    settings.rTPipelineSettings.maxDepth = 5;
                    builder.writeTexture(chainOutput, RenderGraphTexture::Usage::STORAGE);
                    builder.readBuffer(gbufferHandle, RenderGraphBuffer::Usage::READ);
                    builder.readBuffer(bufferHandles[spatialInputSlot], RenderGraphBuffer::Usage::READ);
                    builder.writeBuffer(bufferHandles[spatialOutputSlot], RenderGraphBuffer::Usage::STORAGE);
                },
                [this, &renderGraph, buffersPtr, chainPc, chainOutputName, spatialInputSlot, spatialOutputSlot](RenderPassContext& context)
                {
                    auto&   recorder      = context.recorder;
                    Buffer& passSceneDesc = preparePassSceneDesc(*buffersPtr, ReservoirHistory, spatialInputSlot, spatialOutputSlot);
                    bindRaytracingResources(recorder, &passSceneDesc);
                    recorder.bindPushConstants(chainPc);
                    recorder.bindImage(0, renderGraph.getBlackBoard().getImageView(chainOutputName));
                    recorder.traceRay({width, height, 1});
                });
        }

        const std::string finalPassName = chainPc.restir_mode == 1 ? "Restir GI Pass" : "Restir DI Pass";
        renderGraph.addRaytracingPass(
            finalPassName,
            [this, chainOutput, chainOutputLayout, bufferHandles, gbufferHandle, finalInputSlot, runTemporalPass](RenderGraph::Builder& builder, RaytracingPassSettings& settings)
            {
                settings.accel                       = &entry_->tlas;
                settings.pipelineLayout              = chainOutputLayout;
                settings.rTPipelineSettings.dims     = {width, height, 1};
                settings.rTPipelineSettings.maxDepth = 5;
                builder.writeTexture(chainOutput, RenderGraphTexture::Usage::STORAGE);
                builder.readBuffer(gbufferHandle, RenderGraphBuffer::Usage::READ);
                builder.readBuffer(bufferHandles[finalInputSlot], RenderGraphBuffer::Usage::READ);
                if (!runTemporalPass)
                {
                    // Keep history reservoir alive in RenderGraph when this frame doesn't read it.
                    // Otherwise the graph culler treats write-only imported resources as "unused".
                    builder.readBuffer(bufferHandles[ReservoirHistory], RenderGraphBuffer::Usage::READ);
                }
                builder.writeBuffer(bufferHandles[ReservoirHistory], RenderGraphBuffer::Usage::STORAGE);
            },
            [this, &renderGraph, buffersPtr, chainPc, chainOutputName, finalInputSlot](RenderPassContext& context)
            {
                auto&   recorder      = context.recorder;
                Buffer& passSceneDesc = preparePassSceneDesc(*buffersPtr, ReservoirHistory, finalInputSlot, finalInputSlot);
                bindRaytracingResources(recorder, &passSceneDesc);
                recorder.bindPushConstants(chainPc);
                recorder.bindImage(0, renderGraph.getBlackBoard().getImageView(chainOutputName));
                recorder.traceRay({width, height, 1});
            });
    };

    const auto outputFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
    auto       diOutput     = renderGraph.getBlackBoard().contains(kRestirDiOutputName) ? renderGraph.getBlackBoard().getHandle(kRestirDiOutputName) : renderGraph.createTexture(kRestirDiOutputName, {width, height, TextureUsage::STORAGE | TextureUsage::SAMPLEABLE, outputFormat});
    auto       giOutput     = renderGraph.getBlackBoard().contains(kRestirGiOutputName) ? renderGraph.getBlackBoard().getHandle(kRestirGiOutputName) : renderGraph.createTexture(kRestirGiOutputName, {width, height, TextureUsage::STORAGE | TextureUsage::SAMPLEABLE, outputFormat});
    if (!renderGraph.getBlackBoard().contains(kRestirDiOutputName))
    {
        renderGraph.getBlackBoard().put(kRestirDiOutputName, diOutput);
    }
    if (!renderGraph.getBlackBoard().contains(kRestirGiOutputName))
    {
        renderGraph.getBlackBoard().put(kRestirGiOutputName, giOutput);
    }

    if (runDi)
    {
        RestirDIPC diPc                       = pcPath;
        diPc.do_temporal_reuse                = diReuseSettings.do_temporal_reuse;
        diPc.do_spatial_reuse                 = diReuseSettings.do_spatial_reuse;
        diPc.spatial_sample_count             = diReuseSettings.spatial_sample_count;
        diPc.temporal_depth_threshold         = diReuseSettings.temporal_depth_threshold;
        diPc.temporal_normal_threshold        = diReuseSettings.temporal_normal_threshold;
        diPc.temporal_search_radius           = diReuseSettings.temporal_search_radius;
        diPc.spatial_depth_threshold          = diReuseSettings.spatial_depth_threshold;
        diPc.spatial_normal_threshold         = diReuseSettings.spatial_normal_threshold;
        diPc.spatial_sampling_radius          = diReuseSettings.spatial_sampling_radius;
        diPc.enable_material_similarity       = diReuseSettings.enable_material_similarity;
        diPc.max_history_length               = diReuseSettings.max_history_length;
        diPc.gi_temporal_bias_correction_mode = 0;
        diPc.gi_spatial_bias_correction_mode  = 0;
        diPc.gi_max_reservoir_age             = 255;
        diPc.gi_enable_permutation_sampling   = 0;
        diPc.gi_enable_fallback_sampling      = 0;
        diPc.gi_uniform_random_number         = 0;
        diPc.gi_enable_final_visibility       = 0;
        diPc.restir_mode                      = 0;
        diPc.output_additive                  = 0;
        diPc.enable_accumulation              = 0;
        addRestirChain("ReSTIR DI", reservoirBuffers, diReservoirHandles, diPc, diOutput, kRestirDiOutputName);
    }

    if (runGi)
    {
        RestirDIPC giPc                       = pcPath;
        giPc.do_temporal_reuse                = giReuseSettings.do_temporal_reuse;
        giPc.do_spatial_reuse                 = giReuseSettings.do_spatial_reuse;
        giPc.spatial_sample_count             = giReuseSettings.spatial_sample_count;
        giPc.temporal_depth_threshold         = giReuseSettings.temporal_depth_threshold;
        giPc.temporal_normal_threshold        = giReuseSettings.temporal_normal_threshold;
        giPc.temporal_search_radius           = giReuseSettings.temporal_search_radius;
        giPc.spatial_depth_threshold          = giReuseSettings.spatial_depth_threshold;
        giPc.spatial_normal_threshold         = giReuseSettings.spatial_normal_threshold;
        giPc.spatial_sampling_radius          = giReuseSettings.spatial_sampling_radius;
        giPc.enable_material_similarity       = giReuseSettings.enable_material_similarity;
        giPc.max_history_length               = giReuseSettings.max_history_length;
        giPc.gi_temporal_bias_correction_mode = giReuseSettings.temporal_bias_correction_mode;
        giPc.gi_spatial_bias_correction_mode  = giReuseSettings.spatial_bias_correction_mode;
        giPc.gi_max_reservoir_age             = giReuseSettings.max_reservoir_age;
        giPc.gi_enable_permutation_sampling   = giReuseSettings.enable_permutation_sampling;
        giPc.gi_enable_fallback_sampling      = giReuseSettings.enable_fallback_sampling;
        giPc.gi_uniform_random_number         = frameUniformRandom(giPc.frame_num);
        giPc.gi_enable_final_visibility       = pcPath.gi_enable_final_visibility;
        giPc.restir_mode                      = 1;
        giPc.output_additive                  = 0;
        giPc.enable_accumulation              = 0;
        addRestirChain("ReSTIR GI", giReservoirBuffers, giReservoirHandles, giPc, giOutput, kRestirGiOutputName);
    }

    renderGraph.addComputePass(
        "ReSTIR Combine",
        [this, output, runDi, runGi, diOutput, giOutput](RenderGraph::Builder& builder, ComputePassSettings& settings)
        {
            builder.writeTexture(output, RenderGraphTexture::Usage::STORAGE);
            builder.readTexture(diOutput, RenderGraphTexture::Usage::SAMPLEABLE);
            builder.readTexture(giOutput, RenderGraphTexture::Usage::SAMPLEABLE);
        },
        [this, &renderGraph, runDi, runGi](RenderPassContext& context)
        {
            auto&           recorder = context.recorder;
            const auto&     sampler  = device.getResourceCache().requestSampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_FILTER_LINEAR, 1);
            RestirCombinePC combinePc{
                .enable_di                   = runDi ? 1u : 0u,
                .enable_gi                   = runGi ? 1u : 0u,
                .enable_accumulation         = pcPath.enable_accumulation,
                .frame_num_from_view_changed = pcPath.frame_num_from_view_changed,
                .debug_mode                  = pcPath.debug_mode,
            };
            recorder.bindShaders({"Raytracing/RestirDI/restir_combine.comp"});
            recorder.bindImageSampler(0, renderGraph.getBlackBoard().getImageView(kRestirDiOutputName), sampler)
                .bindImageSampler(1, renderGraph.getBlackBoard().getImageView(kRestirGiOutputName), sampler)
                .bindImage(0, renderGraph.getBlackBoard().getImageView(RT_IMAGE_NAME))
                .bindPushConstants(combinePc)
                .dispatch((width + 7) / 8, (height + 7) / 8, 1);

            pcPath.frame_num++;
            pcPath.frame_num_from_view_changed++;
            pcPath.gbuffer_current_index ^= 1u;
        });
}

void RestirIntegrator::initScene(RTSceneEntry& entry)
{
    Integrator::initScene(entry);

    for (uint32_t i = 0; i < ReservoirCount; i++)
    {
        reservoirBuffers[i] = std::make_unique<Buffer>(
            device,
            sizeof(RestirReservoir) * width * height,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            VMA_MEMORY_USAGE_GPU_ONLY);
        giReservoirBuffers[i] = std::make_unique<Buffer>(
            device,
            sizeof(RestirGIReservoir) * width * height,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            VMA_MEMORY_USAGE_GPU_ONLY);
    }
    gBuffer        = std::make_unique<Buffer>(device, sizeof(GBuffer) * width * height * 2, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VMA_MEMORY_USAGE_GPU_ONLY);
    gBufferScratch = std::make_unique<Buffer>(
        device,
        sizeof(GBuffer) * width * height,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VMA_MEMORY_USAGE_GPU_ONLY);
    for (uint32_t i = 0; i < PassSceneDescBufferCount; ++i)
    {
        passSceneDescBuffers[i] = std::make_unique<Buffer>(
            device,
            sizeof(SceneDesc),
            VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VMA_MEMORY_USAGE_CPU_TO_GPU);
    }
    passSceneDescCursor          = 0;
    entry.sceneDesc.gbuffer_addr = gBuffer->getDeviceAddress();
    updateReservoirBinding(reservoirBuffers, ReservoirHistory, ReservoirWorkA, ReservoirWorkB);

    if (!entry_->primAreaBuffersInitialized)
    {
        RenderGraph warmupGraph(device);
        initLightAreaDistribution(warmupGraph);
    }

    pcPath.light_num                        = entry.lights.size();
    pcPath.max_depth                        = 1;
    pcPath.min_depth                        = 0;
    pcPath.enable_accumulation              = 0;
    pcPath.frame_num                        = 0;
    pcPath.do_spatial_reuse                 = true;
    pcPath.do_temporal_reuse                = true;
    pcPath.spatial_sample_count             = 0;
    pcPath.temporal_depth_threshold         = 0.1f;
    pcPath.temporal_normal_threshold        = 0.5f;
    pcPath.spatial_depth_threshold          = 0.1f;
    pcPath.spatial_normal_threshold         = 0.5f;
    pcPath.spatial_sampling_radius          = 10.0f;
    pcPath.temporal_search_radius           = 4;
    pcPath.enable_material_similarity       = 1;
    pcPath.gbuffer_current_index            = 0;
    pcPath.max_history_length               = 20;
    pcPath.per_frame_light_sample_count     = 4;
    pcPath.per_frame_brdf_sample_count      = 0;
    pcPath.enable_di                        = 1;
    pcPath.enable_gi                        = 1;
    pcPath.restir_mode                      = 0;
    pcPath.output_additive                  = 0;
    pcPath.gi_sample_count                  = 1;
    pcPath.gi_scale                         = 1.0f;
    pcPath.gi_temporal_bias_correction_mode = 1;
    pcPath.gi_spatial_bias_correction_mode  = 1;
    pcPath.gi_max_reservoir_age             = 30;
    pcPath.gi_enable_permutation_sampling   = 0;
    pcPath.gi_enable_fallback_sampling      = 1;
    pcPath.gi_uniform_random_number         = 0;
    pcPath.gi_enable_final_visibility       = 1;
    pcPath.debug_mode                       = 0;
    pcPath.debug_scale                      = 1.0f;

    diReuseSettings                      = ReuseSettings{};
    giReuseSettings                      = ReuseSettings{};
    diReuseSettings.do_temporal_reuse    = 1;
    diReuseSettings.do_spatial_reuse     = 1;
    diReuseSettings.spatial_sample_count = 1;// RTXDI DI default
    giReuseSettings.do_temporal_reuse    = 1;
    giReuseSettings.do_spatial_reuse     = 1;
    giReuseSettings.spatial_sample_count = 2;// RTXDI GI default
    // Align GI temporal defaults with RTXDI official defaults (ReSTIRGI.cpp).
    giReuseSettings.temporal_depth_threshold      = 0.1f;
    giReuseSettings.temporal_normal_threshold     = 0.6f;
    giReuseSettings.max_history_length            = 8;
    giReuseSettings.max_reservoir_age             = 30;
    giReuseSettings.temporal_bias_correction_mode = 1;// Basic
    giReuseSettings.enable_permutation_sampling   = 0;// official default: false
    giReuseSettings.enable_fallback_sampling      = 1;// official default: true
}

void RestirIntegrator::onResize(uint32_t newWidth, uint32_t newHeight)
{
    if (newWidth == width && newHeight == height)
    {
        return;
    }
    Integrator::onResize(newWidth, newHeight);
    if (!entry_ || !entry_->sceneDescBuffer)
    {
        return;
    }

    for (uint32_t i = 0; i < ReservoirCount; i++)
    {
        reservoirBuffers[i] = std::make_unique<Buffer>(
            device,
            sizeof(RestirReservoir) * width * height,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            VMA_MEMORY_USAGE_GPU_ONLY);
        giReservoirBuffers[i] = std::make_unique<Buffer>(
            device,
            sizeof(RestirGIReservoir) * width * height,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            VMA_MEMORY_USAGE_GPU_ONLY);
    }

    gBuffer = std::make_unique<Buffer>(
        device,
        sizeof(GBuffer) * width * height * 2,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VMA_MEMORY_USAGE_GPU_ONLY);
    gBufferScratch = std::make_unique<Buffer>(
        device,
        sizeof(GBuffer) * width * height,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VMA_MEMORY_USAGE_GPU_ONLY);
    passSceneDescCursor            = 0;
    entry_->sceneDesc.gbuffer_addr = gBuffer->getDeviceAddress();
    updateReservoirBinding(reservoirBuffers, ReservoirHistory, ReservoirWorkA, ReservoirWorkB);

    pcPath.frame_num                   = 0;
    pcPath.frame_num_from_view_changed = 0;
    pcPath.gbuffer_current_index       = 0;
}

void RestirIntegrator::onUpdateGUI()
{
    Integrator::onUpdateGUI();
    const uint32_t prevEnableDi         = pcPath.enable_di;
    const uint32_t prevEnableGi         = pcPath.enable_gi;
    const uint32_t prevDiTemporal       = diReuseSettings.do_temporal_reuse;
    const uint32_t prevDiSpatial        = diReuseSettings.do_spatial_reuse;
    const uint32_t prevGiTemporal       = giReuseSettings.do_temporal_reuse;
    const uint32_t prevGiSpatial        = giReuseSettings.do_spatial_reuse;
    const bool     prevUseRasterGBuffer = useRasterGBuffer;

    ImGui::SeparatorText("ReSTIR");
    ImGui::Checkbox("Enable DI", reinterpret_cast<bool*>(&pcPath.enable_di));
    ImGui::Checkbox("Enable GI", reinterpret_cast<bool*>(&pcPath.enable_gi));
    if (pcPath.enable_di == 0 && pcPath.enable_gi == 0)
    {
        pcPath.enable_gi = 1;
    }

    if (pcPath.enable_di != prevEnableDi || pcPath.enable_gi != prevEnableGi)
    {
        // Lightweight history reset on DI/GI mode switch.
        pcPath.frame_num                   = 0;
        pcPath.frame_num_from_view_changed = 0;
        pcPath.gbuffer_current_index       = 0;
    }

    bool enableAccumulation = pcPath.enable_accumulation > 0;
    if (ImGui::Checkbox("Enable Accumulation", &enableAccumulation))
    {
        pcPath.enable_accumulation         = enableAccumulation ? 1u : 0u;
        pcPath.frame_num_from_view_changed = 0;
    }
    ImGui::Checkbox("Use Raster GBuffer Pass", &useRasterGBuffer);

    static const char* kDebugModes[] = {
        "Final Lighting",
        "Primary BSDF f",
        "Primary BSDF pdf",
        "Secondary Radiance",
    };
    int debugMode = static_cast<int>(pcPath.debug_mode);
    if (ImGui::Combo("Debug mode", &debugMode, kDebugModes, IM_ARRAYSIZE(kDebugModes)))
    {
        pcPath.debug_mode                  = static_cast<uint>(debugMode);
        pcPath.frame_num_from_view_changed = 0;
    }
    ImGui::SliderFloat("Debug scale", &pcPath.debug_scale, 0.01f, 100.0f, "%.3f", ImGuiSliderFlags_Logarithmic);

    if (pcPath.enable_di > 0)
    {
        ImGui::SeparatorText("ReSTIR DI");
        ImGui::SliderInt("Per frame DI light sample count", reinterpret_cast<int*>(&pcPath.per_frame_light_sample_count), 1, 64);
        ImGui::SliderInt("Per frame DI BRDF sample count", reinterpret_cast<int*>(&pcPath.per_frame_brdf_sample_count), 0, 64);
        ImGui::Checkbox("DI temporal reuse", reinterpret_cast<bool*>(&diReuseSettings.do_temporal_reuse));
        ImGui::Checkbox("DI spatial reuse", reinterpret_cast<bool*>(&diReuseSettings.do_spatial_reuse));

        if (diReuseSettings.do_temporal_reuse || diReuseSettings.do_spatial_reuse)
        {
            ImGui::SliderInt("DI max history length", reinterpret_cast<int*>(&diReuseSettings.max_history_length), 0, 100);
        }
        if (diReuseSettings.do_temporal_reuse)
        {
            ImGui::SliderFloat("DI temporal depth threshold", &diReuseSettings.temporal_depth_threshold, 0.001f, 1.0f, "%.4f", ImGuiSliderFlags_Logarithmic);
            ImGui::SliderFloat("DI temporal normal threshold", &diReuseSettings.temporal_normal_threshold, 0.0f, 1.1f);
            ImGui::SliderInt("DI temporal search radius", reinterpret_cast<int*>(&diReuseSettings.temporal_search_radius), 0, 16);
        }
        if (diReuseSettings.do_spatial_reuse)
        {
            ImGui::SliderInt("DI spatial sample count", reinterpret_cast<int*>(&diReuseSettings.spatial_sample_count), 0, 32);
            ImGui::SliderFloat("DI spatial depth threshold", &diReuseSettings.spatial_depth_threshold, 0.001f, 1.0f, "%.4f", ImGuiSliderFlags_Logarithmic);
            ImGui::SliderFloat("DI spatial normal threshold", &diReuseSettings.spatial_normal_threshold, 0.0f, 1.1f);
            ImGui::SliderFloat("DI spatial radius", &diReuseSettings.spatial_sampling_radius, 1.0f, 32.0f);
            ImGui::Checkbox("DI material similarity", reinterpret_cast<bool*>(&diReuseSettings.enable_material_similarity));
        }
    }

    if (pcPath.enable_gi > 0)
    {
        ImGui::SeparatorText("ReSTIR GI");
        ImGui::SliderInt("Per frame GI sample count", reinterpret_cast<int*>(&pcPath.gi_sample_count), 1, 64);
        ImGui::SliderFloat("GI scale", &pcPath.gi_scale, 0.0f, 10.0f);
        ImGui::Checkbox("GI final visibility", reinterpret_cast<bool*>(&pcPath.gi_enable_final_visibility));
        ImGui::Checkbox("GI temporal reuse", reinterpret_cast<bool*>(&giReuseSettings.do_temporal_reuse));
        ImGui::Checkbox("GI spatial reuse", reinterpret_cast<bool*>(&giReuseSettings.do_spatial_reuse));

        if (giReuseSettings.do_temporal_reuse || giReuseSettings.do_spatial_reuse)
        {
            ImGui::SliderInt("GI max history length", reinterpret_cast<int*>(&giReuseSettings.max_history_length), 0, 100);
        }
        if (giReuseSettings.do_temporal_reuse)
        {
            ImGui::SliderFloat("GI temporal depth threshold", &giReuseSettings.temporal_depth_threshold, 0.001f, 1.0f, "%.4f", ImGuiSliderFlags_Logarithmic);
            ImGui::SliderFloat("GI temporal normal threshold", &giReuseSettings.temporal_normal_threshold, 0.0f, 1.1f);
            ImGui::SliderInt("GI temporal search radius", reinterpret_cast<int*>(&giReuseSettings.temporal_search_radius), 0, 16);
            ImGui::SliderInt("GI max reservoir age", reinterpret_cast<int*>(&giReuseSettings.max_reservoir_age), 0, 255);
            ImGui::Checkbox("GI temporal permutation sampling", reinterpret_cast<bool*>(&giReuseSettings.enable_permutation_sampling));
            ImGui::Checkbox("GI temporal fallback sampling", reinterpret_cast<bool*>(&giReuseSettings.enable_fallback_sampling));
            static const char* kGiBiasModes[] = {"Off", "Basic", "Ray Traced"};
            ImGui::Combo("GI temporal bias correction", reinterpret_cast<int*>(&giReuseSettings.temporal_bias_correction_mode), kGiBiasModes, IM_ARRAYSIZE(kGiBiasModes));
        }
        if (giReuseSettings.do_spatial_reuse)
        {
            ImGui::SliderInt("GI spatial sample count", reinterpret_cast<int*>(&giReuseSettings.spatial_sample_count), 0, 32);
            ImGui::SliderFloat("GI spatial depth threshold", &giReuseSettings.spatial_depth_threshold, 0.001f, 1.0f, "%.4f", ImGuiSliderFlags_Logarithmic);
            ImGui::SliderFloat("GI spatial normal threshold", &giReuseSettings.spatial_normal_threshold, 0.0f, 1.1f);
            ImGui::SliderFloat("GI spatial radius", &giReuseSettings.spatial_sampling_radius, 1.0f, 32.0f);
            ImGui::Checkbox("GI material similarity", reinterpret_cast<bool*>(&giReuseSettings.enable_material_similarity));
            static const char* kGiBiasModes[] = {"Off", "Basic", "Ray Traced"};
            ImGui::Combo("GI spatial bias correction", reinterpret_cast<int*>(&giReuseSettings.spatial_bias_correction_mode), kGiBiasModes, IM_ARRAYSIZE(kGiBiasModes));
        }
    }

    if (prevDiTemporal != diReuseSettings.do_temporal_reuse ||
        prevDiSpatial != diReuseSettings.do_spatial_reuse ||
        prevGiTemporal != giReuseSettings.do_temporal_reuse ||
        prevGiSpatial != giReuseSettings.do_spatial_reuse ||
        prevUseRasterGBuffer != useRasterGBuffer)
    {
        // Reuse mode or GBuffer source changed: restart history to avoid mixing incompatible history chains.
        pcPath.frame_num                   = 0;
        pcPath.frame_num_from_view_changed = 0;
        pcPath.gbuffer_current_index       = 0;
    }
}
