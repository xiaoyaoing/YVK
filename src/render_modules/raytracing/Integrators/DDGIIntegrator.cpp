#include "DDGIIntegrator.h"

#include "imgui.h"
#include "Common/ResourceCache.h"
#include "Core/CommandRecorder.h"
#include "Core/View.h"
#include "Scene/Compoments/Camera.h"
#include "Scene/SceneLoader/SceneLoaderInterface.h"
#include "shaders/Raytracing/ddgi/ddgi_commons.h"

static ShaderKey kRaygen             = "Raytracing/ddgi/raygen.rgen";
static ShaderKey kClassify           = "Raytracing/ddgi/classify.comp";
static ShaderKey kSampleProbe        = "Raytracing/ddgi/sample_probe.comp";
static ShaderKey kPorbeRelocate      = "Raytracing/ddgi/probe_relocate.comp";
static ShaderKey kClosestHit         = "Raytracing/PT/closesthit.rchit";
static ShaderKey kMiss               = "Raytracing/PT/miss.rmiss";
static ShaderKey kMissShadow         = "Raytracing/PT/miss_shadow.rmiss";
static ShaderKey kRayAnyHit          = "Raytracing/ray.rahit";
static ShaderKey kVisualizeVert      = "Raytracing/ddgi/ddgi_debug.vert";
static ShaderKey kVisualizeFrag      = "Raytracing/ddgi/ddgi_debug.frag";
static ShaderKey kRadianceUpdate     = {"Raytracing/ddgi/ddgi_update_radiance.comp", {"UPDATE_RADIANCE"}};
static ShaderKey kDepthUpdate        = {"Raytracing/ddgi/ddgi_update_radiance.comp"};
static ShaderKey kPrimaryRayGen      = "Raytracing/primary_ray.rgen";
static ShaderKey kPrimaryRayGenDepth = {"Raytracing/primary_ray.rgen", {"WRITE_DEPTH"}};
static ShaderKey kShadowMapVert      = "shadows/shadowMap.vert";
static ShaderKey kShadowMapFrag      = "shadows/shadowMap.frag";

static ShaderPipelineKey GeneratePorbeRays = {
    kRaygen,
    kMiss,
    kMissShadow,
    kClosestHit,
    kRayAnyHit};

static ShaderPipelineKey PrimaryRayGen = {
    kPrimaryRayGen,
    kMiss,
    kMissShadow,
    kClosestHit,
    kRayAnyHit};

static ShaderPipelineKey PrimaryRayGenDepth = {
    kPrimaryRayGenDepth,
    kMiss,
    kMissShadow,
    kClosestHit,
    kRayAnyHit};

struct DDGIIntegrator::DDGIBuffers
{
    std::unique_ptr<Buffer>  probeRayData;
    std::unique_ptr<Buffer>  probeRayCount;
    std::unique_ptr<Buffer>  probeOffsets;
    std::unique_ptr<Buffer>  uboBuffer;
    std::unique_ptr<Buffer>  gbufferBuffer;
    std::unique_ptr<SgImage> ddgiIrradiance[2];
    std::unique_ptr<SgImage> ddgiDist[2];
};

struct Probe
{
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec3 color;
    float     distance;
    float     weight;
};

struct ProbeData
{
    std::vector<Probe>     probes;
    std::vector<glm::vec3> probeColors;
    std::vector<float>     probeDistances;
    std::vector<float>     probeWeights;
};

static std::string kProbeDataBufferName   = "probeDataBuffer";
static std::string kprobeOffsetBufferName = "probeOffsets";

void DDGIIntegrator::render(RenderGraph& renderGraph)
{
    pc_ray.light_num = static_cast<uint32_t>(entry_->lights.size());

    pc_ray.first_frame = frameCount == 0;
    pc_ray.frame_num   = frameCount;
    frameCount++;

    if (!entry_->primAreaBuffersInitialized)
    {
        initLightAreaDistribution(renderGraph);
    }

    renderGraph.setCutUnUsedResources(false);

    if (useRTGBuffer)
    {
        renderGraph.addRaytracingPass(
            "Generate Primary Rays",
            [&](RenderGraph::Builder& builder, RaytracingPassSettings& settings)
            {
                settings.accel                   = &entry_->tlas;
                settings.shaderPaths             = PrimaryRayGen;
                settings.rTPipelineSettings.dims = {width, height, 1};
                builder.writeTexture(RT_IMAGE_NAME, RenderGraphTexture::Usage::STORAGE);

                settings.rTPipelineSettings.maxDepth = 2;
            },
            [&](RenderPassContext& context)
            {
                auto& recorder = context.recorder;
                bindRaytracingResources(recorder);
                recorder.bindImage(0, renderGraph.getBlackBoard().getImageView(RT_IMAGE_NAME));
                recorder.bindPushConstants(pc_ray);
                recorder.traceRay(VkExtent3D{width, height, 1});
            });
    }
    else
    {
        auto gbufferBuffer = renderGraph.importBuffer("gbufferBuffer", buffers->gbufferBuffer.get());
        shadowMapPass->render(renderGraph);
        gbufferPass->renderToBuffer(renderGraph, gbufferBuffer, renderGraph.getBlackBoard().getHandle(RT_IMAGE_NAME));
    }

    auto radiance       = renderGraph.importTexture("ddgi_radiance_map", buffers->ddgiIrradiance[pong].get());
    auto depth_ddgi_map = renderGraph.importTexture("ddgi_depth_map", buffers->ddgiDist[pong].get());

    renderGraph.addRaytracingPass(
        "ddgi_probe_trace",
        [&](RenderGraph::Builder& builder, RaytracingPassSettings& settings)
        {
            settings.accel                       = &entry_->tlas;
            settings.shaderPaths                 = GeneratePorbeRays;
            settings.rTPipelineSettings.dims     = {width, height, 1};
            settings.rTPipelineSettings.maxDepth = 5;

            auto probeRayBuffer = renderGraph.importBuffer(kProbeDataBufferName, buffers->probeRayData.get());
            auto probeOffsets   = renderGraph.importBuffer(kprobeOffsetBufferName, buffers->probeOffsets.get());
            builder.writeBuffer(probeRayBuffer, RenderGraphBuffer::Usage::STORAGE);
            builder.readBuffer(probeOffsets, RenderGraphBuffer::Usage::READ);
            builder.readTexture(radiance, RenderGraphTexture::Usage::SAMPLEABLE).readTexture(depth_ddgi_map, RenderGraphTexture::Usage::SAMPLEABLE);
        },
        [&](RenderPassContext& context)
        {
            auto& recorder = context.recorder;
            bindRaytracingResources(recorder);
            auto& sampler = device.getResourceCache().requestSampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_FILTER_LINEAR, 1);
            recorder.bindImageSampler(0, renderGraph.getBlackBoard().getImageView("ddgi_radiance_map"), sampler)
                .bindImageSampler(1, renderGraph.getBlackBoard().getImageView("ddgi_depth_map"), sampler);
            recorder.bindBuffer(0, *buffers->uboBuffer)
                .bindBuffer(6, *buffers->probeRayData)
                .bindBuffer(7, *buffers->probeOffsets);
            uint probeCount = ubo.probe_counts.x * ubo.probe_counts.y * ubo.probe_counts.z;
            recorder.bindPushConstants(pc_ray);
            recorder.traceRay(VkExtent3D{probeCount, uint(ubo.rays_per_probe), 1});
        });

    renderGraph.addComputePass(
        "ddgi_update_radiance",
        [&](RenderGraph::Builder& builder, ComputePassSettings& settings)
        {
            builder.writeTexture(radiance, RenderGraphTexture::Usage::STORAGE);
            builder.readBuffer(renderGraph.getBlackBoard().getHandle(kProbeDataBufferName), RenderGraphBuffer::Usage::READ);
        },
        [&](RenderPassContext& context)
        {
            auto& recorder = context.recorder;
            recorder.bindImage(0, renderGraph.getBlackBoard().getImageView("ddgi_radiance_map"))
                .bindBuffer(6, renderGraph.getBlackBoard().getBuffer(kProbeDataBufferName))
                .bindBuffer(0, *buffers->uboBuffer);
            recorder.bindShaders({kRadianceUpdate})
                .bindPushConstants(pc_ray)
                .dispatch(ubo.probe_counts.x * ubo.probe_counts.y, ubo.probe_counts.z, 1);
        });

    renderGraph.addComputePass(
        "ddgi_update_depth",
        [&](RenderGraph::Builder& builder, ComputePassSettings& settings)
        {
            builder.writeTexture(depth_ddgi_map, RenderGraphTexture::Usage::STORAGE);
            builder.readBuffer(renderGraph.getBlackBoard().getHandle(kProbeDataBufferName), RenderGraphBuffer::Usage::READ);
        },
        [&](RenderPassContext& context)
        {
            auto& recorder = context.recorder;
            recorder.bindImage(0, renderGraph.getBlackBoard().getImageView("ddgi_depth_map"))
                .bindBuffer(6, renderGraph.getBlackBoard().getBuffer(kProbeDataBufferName))
                .bindBuffer(0, *buffers->uboBuffer);
            recorder.bindShaders({kDepthUpdate})
                .bindPushConstants(pc_ray)
                .dispatch((ubo.probe_counts.x * ubo.probe_counts.y * ubo.probe_counts.z + 31) / 32, 1, 1);
        });

    if (showIndirect)
        renderGraph.addComputePass(
            "ddgi_indirect_lighting",
            [&](RenderGraph::Builder& builder, ComputePassSettings& settings)
            {
                builder.readTexture("ddgi_radiance_map", RenderGraphTexture::Usage::SAMPLEABLE);
                builder.readTexture("ddgi_depth_map", RenderGraphTexture::Usage::SAMPLEABLE);
                builder.writeTexture(RT_IMAGE_NAME, RenderGraphTexture::Usage::STORAGE);
            },
            [&](RenderPassContext& context)
            {
                auto& recorder = context.recorder;
                auto& sampler  = device.getResourceCache().requestSampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_FILTER_LINEAR, 1);
                bindRaytracingResources(recorder);

                recorder.bindImageSampler(0, renderGraph.getBlackBoard().getImageView("ddgi_radiance_map"), sampler)
                    .bindImageSampler(1, renderGraph.getBlackBoard().getImageView("ddgi_depth_map"), sampler)
                    .bindBuffer(3, *entry_->sceneDescBuffer)
                    .bindBuffer(0, *buffers->uboBuffer)
                    .bindBuffer(1, *buffers->probeOffsets)
                    .bindImage(0, renderGraph.getBlackBoard().getImageView(RT_IMAGE_NAME))
                    .bindPushConstants(pc_ray);
                recorder.bindShaders({kSampleProbe})
                    .dispatch((width + 15) / 16, (height + 15) / 16, 1);
            });
    if (relocate)
        renderGraph.addComputePass("ddgi_relocate_probes", [&](RenderGraph::Builder& builder, ComputePassSettings& settings)
                                   {
                                   builder.readBuffer(renderGraph.getBlackBoard().getHandle(kProbeDataBufferName), RenderGraphBuffer::Usage::READ);
                                   builder.writeBuffer(renderGraph.getBlackBoard().getHandle(kprobeOffsetBufferName), RenderGraphBuffer::Usage::STORAGE); },
                                   [&](RenderPassContext& context)
                                   {
                                   auto& recorder = context.recorder;
                                   recorder.bindBuffer(0, *buffers->uboBuffer).bindBuffer(1, renderGraph.getBlackBoard().getBuffer(kprobeOffsetBufferName)).bindBuffer(2, renderGraph.getBlackBoard().getBuffer(kProbeDataBufferName));
                                   recorder.bindPushConstants(pc_ray);
                                   recorder.bindShaders({kPorbeRelocate}).dispatch(ubo.probe_counts.x * ubo.probe_counts.y, ubo.probe_counts.z, 1); });

    if (debugDDGI)
    {
        if (!renderGraph.getBlackBoard().contains(DEPTH_IMAGE_NAME))
            renderGraph.addGraphicPass(
                "Only Depth Pass",
                [&](RenderGraph::Builder& builder, GraphicPassSettings& settings)
                {
                    auto depth = renderGraph.createTexture(
                        DEPTH_IMAGE_NAME,
                        {.extent = g_context->getViewPortExtent(),
                         .useage = TextureUsage::DEPTH_ATTACHMENT | TextureUsage::SAMPLEABLE | TextureUsage::STORAGE,
                         .format = VK_FORMAT_D32_SFLOAT});
                    builder.writeTexture(depth, RenderGraphTexture::Usage::DEPTH_ATTACHMENT);
                    RenderGraphPassDescriptor desc;
                    desc.textures = {depth};
                    desc.addSubpass({.outputAttachments = {depth}});
                    builder.declare(desc);
                },
                [&](RenderPassContext& context)
                {
                    if (!mView)
                    {
                        LOGE("DDGIIntegrator requires View for debug raster passes");
                    }
                    auto& recorder = context.recorder;
                    recorder.bindShaders({kShadowMapVert, kShadowMapFrag}).bindPushConstants(camera->viewProj());
                    mView->bindViewGeom(recorder).drawPrimitives(recorder);
                });

        renderGraph.addGraphicPass(
            "Visualize ddgi_probe",
            [&](RenderGraph::Builder& builder, GraphicPassSettings& settings)
            {
                auto radiance = renderGraph.getBlackBoard().getHandle("ddgi_radiance_map");
                builder.readTexture(radiance, RenderGraphTexture::Usage::SAMPLEABLE);

                auto output = renderGraph.getBlackBoard().getHandle(RT_IMAGE_NAME);
                builder.readTexture(output, RenderGraphTexture::Usage::READ_ONLY);
                builder.writeTexture(output, RenderGraphTexture::Usage::COLOR_ATTACHMENT);
                auto depth = renderGraph.getBlackBoard().getHandle(DEPTH_IMAGE_NAME);
                builder.readTexture(depth, RenderGraphTexture::Usage::DEPTH_READ_ONLY);
                builder.writeTexture(depth, RenderGraphTexture::Usage::DEPTH_ATTACHMENT);

                RenderGraphPassDescriptor desc;
                desc.textures = {output, depth};
                desc.addSubpass({.outputAttachments = {output, depth}});
                builder.declare(desc);
            },
            [&](RenderPassContext& context)
            {
                auto& recorder = context.recorder;
                recorder.bindShaders({kVisualizeVert, kVisualizeFrag})
                    .getPipelineState()
                    .setRasterizationState({.cullMode = VK_CULL_MODE_BACK_BIT})
                    .setDepthStencilState({.depthTestEnable = true, .depthWriteEnable = true});
                recorder.bindBuffer(0, *buffers->uboBuffer).bindBuffer(1, *buffers->probeOffsets).bindBuffer(2, *entry_->sceneUboBuffer).bindImageSampler(0, renderGraph.getBlackBoard().getImageView("ddgi_radiance_map"), device.getResourceCache().requestSampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_FILTER_LINEAR, 1));
                uint probeCount = ubo.probe_counts.x * ubo.probe_counts.y * ubo.probe_counts.z;
                recorder.bindPrimitiveGeom(*spherePrimitive)
                    .flushAndDrawIndexed(spherePrimitive->indexCount, probeCount, 0, 0, 0);
            });
    }
}

void DDGIIntegrator::init()
{
    Integrator::init();
    gbufferPass = std::make_unique<GBufferPass>();
    gbufferPass->setView(mView);
    gbufferPass->init();
    shadowMapPass = std::make_unique<ShadowMapPass>();
    shadowMapPass->setView(mView);
    shadowMapPass->init();
    spherePrimitive = SceneLoaderInterface::loadSpecifyTypePrimitive(device, "sphere");
}

void DDGIIntegrator::initScene(RTSceneEntry& entry)
{
    Integrator::initScene(entry);
    ubo.probe_counts              = 1.1f * (entry.scene->getSceneBBox().max() - entry.scene->getSceneBBox().min()) / config.probe_distance;
    ubo.rays_per_probe            = config.rays_per_probe;
    ubo.depth_sharpness           = 50.f;
    ubo.normal_bias               = config.normal_bias;
    pc_ray.ddgi_normal_bias       = config.normal_bias;
    pc_ray.backface_threshold     = 0.25f;
    ubo.probe_distance            = config.probe_distance;
    ubo.view_bias                 = 0.1f;
    ubo.backface_threshold        = 0.25f;
    pc_ray.min_frontface_distance = 0.f;
    pc_ray.wrap_border            = 1;
    ubo.max_distance              = 1.5f * ((entry.scene->getSceneBBox().max() - entry.scene->getSceneBBox().min()) / vec3(ubo.probe_counts)).length();

    buffers = new DDGIBuffers();

    uint numProbes = ubo.probe_counts.x * ubo.probe_counts.y * ubo.probe_counts.z;

    buffers->probeRayData = std::make_unique<Buffer>(
        device,
        sizeof(DDGIRayData) * numProbes * ubo.rays_per_probe,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VMA_MEMORY_USAGE_GPU_ONLY);
    buffers->probeRayCount = std::make_unique<Buffer>(
        device,
        sizeof(uint32_t) * numProbes,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VMA_MEMORY_USAGE_GPU_ONLY);
    buffers->probeOffsets = std::make_unique<Buffer>(
        device,
        sizeof(vec3) * numProbes,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VMA_MEMORY_USAGE_GPU_ONLY);
    buffers->gbufferBuffer = std::make_unique<Buffer>(
        device,
        sizeof(GBuffer) * width * height,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VMA_MEMORY_USAGE_GPU_ONLY);
    LOGI("{} num probes", numProbes);

    entry_->sceneDesc.gbuffer_addr       = buffers->gbufferBuffer->getDeviceAddress();
    entry_->sceneDesc.ddgi_ray_data_addr = buffers->probeRayData->getDeviceAddress();
    entry_->sceneDescBuffer->uploadData(&entry_->sceneDesc, sizeof(entry_->sceneDesc));

    VkExtent3D irradianceImageExtent = {uint32(ubo.probe_counts.x * ubo.probe_counts.y * config.irradiance_texel_count), uint32(ubo.probe_counts.z * config.irradiance_texel_count), 1};
    ubo.irradiance_height            = irradianceImageExtent.height;
    ubo.irradiance_width             = irradianceImageExtent.width;
    ubo.probe_start_position         = entry.scene->getSceneBBox().min() + 0.5f * (entry.scene->getSceneBBox().max() - entry.scene->getSceneBBox().min()) / vec3(ubo.probe_counts);

    VkExtent3D depthImageExtent = {uint32(ubo.probe_counts.x * ubo.probe_counts.y * config.distance_texel_count), uint32(ubo.probe_counts.z * config.distance_texel_count), 1};
    ubo.depth_height            = depthImageExtent.height;
    ubo.depth_width             = depthImageExtent.width;

    buffers->uboBuffer = std::make_unique<Buffer>(
        device,
        sizeof(DDGIUbo),
        VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
        VMA_MEMORY_USAGE_CPU_TO_GPU,
        &ubo);

    buffers->ddgiIrradiance[0] = std::make_unique<SgImage>(
        device,
        "ddgi_irradiance0",
        irradianceImageExtent,
        VK_FORMAT_R16G16B16A16_SFLOAT,
        VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VMA_MEMORY_USAGE_GPU_ONLY,
        VK_IMAGE_VIEW_TYPE_2D);
    buffers->ddgiDist[0] = std::make_unique<SgImage>(
        device,
        "ddgi_dist0",
        depthImageExtent,
        VK_FORMAT_R16G16_SFLOAT,
        VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VMA_MEMORY_USAGE_GPU_ONLY,
        VK_IMAGE_VIEW_TYPE_2D);

    pc_ray.probe_rotation      = glm::mat4(1.0f);
    pc_ray.size_x              = width;
    pc_ray.size_y              = height;
    pc_ray.frame_num           = 0;
    pc_ray.light_num           = static_cast<uint32_t>(entry_->lights.size());
    pc_ray.enable_sample_bsdf  = 1;
    pc_ray.enable_sample_light = 1;
    pc_ray.max_depth           = 2;
    pc_ray.min_depth           = 0;
    pc_ray.probe_rotation      = glm::mat4(1.0f);
    pc_ray.first_frame         = 1;
    pc_ray.ddgi_show_direct    = 0;
    pc_ray.ddgi_indirect_scale = 1.0f;

    useRTGBuffer = config.use_rt_gbuffer;

    RenderGraph renderGraph(device);
    auto        commandBuffer = device.createCommandBuffer(VK_COMMAND_BUFFER_LEVEL_PRIMARY, true);
    vkCmdFillBuffer(commandBuffer.getHandle(), buffers->probeOffsets->getHandle(), 0, sizeof(vec3) * numProbes, 0);
    g_context->submit(commandBuffer);

    LOGI("DDGI Integrator initialized");
}

void DDGIIntegrator::onResize(uint32_t newWidth, uint32_t newHeight)
{
    if (newWidth == width && newHeight == height)
    {
        return;
    }
    Integrator::onResize(newWidth, newHeight);
    if (!buffers)
    {
        return;
    }

    buffers->gbufferBuffer = std::make_unique<Buffer>(
        device,
        sizeof(GBuffer) * width * height,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VMA_MEMORY_USAGE_GPU_ONLY);

    entry_->sceneDesc.gbuffer_addr = buffers->gbufferBuffer->getDeviceAddress();
    entry_->sceneDescBuffer->uploadData(&entry_->sceneDesc, sizeof(entry_->sceneDesc));

    pc_ray.size_x      = width;
    pc_ray.size_y      = height;
    pc_ray.first_frame = 1;
}

DDGIIntegrator::DDGIIntegrator(Device& device, DDGIConfig config) : Integrator(device)
{
    this->config = config;
}

void DDGIIntegrator::onUpdateGUI()
{
    Integrator::onUpdateGUI();
    ImGui::Checkbox("Debug DDGI", &debugDDGI);
    ImGui::Checkbox("Show indirect light", &showIndirect);
    ImGui::Checkbox("Show direct light", reinterpret_cast<bool*>(&pc_ray.ddgi_show_direct));
    ImGui::Checkbox("Warp Border", reinterpret_cast<bool*>(&pc_ray.wrap_border));
    ImGui::Checkbox("Relocate Probes", &relocate);
    ImGui::SliderFloat("indirect scale", &pc_ray.ddgi_indirect_scale, 0.0f, 10.0f);
    ImGui::SliderFloat("normal bias", &pc_ray.ddgi_normal_bias, 0.0f, 1.0f);
    ImGui::SliderFloat("backface threshold", &pc_ray.backface_threshold, 0.0f, 1.0f);
    ImGui::SliderFloat("min frontface distance", &pc_ray.min_frontface_distance, 0.0f, 1.0f);
    ImGui::Checkbox("Use RT GBuffer", &useRTGBuffer);
}
