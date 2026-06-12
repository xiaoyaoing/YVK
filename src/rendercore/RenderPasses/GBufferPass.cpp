#include "GBufferPass.h"

#include "imgui.h"
#include "Common/ResourceCache.h"
#include "Core/CommandRecorder.h"
#include "Core/RenderContext.h"
#include "Core/View.h"
#include "Scene/Scene.h"
#include "RenderGraph/RenderGraph.h"

struct RasterLightingPassPushConstant
{
    float     exposure        = 4.5f;
    float     gamma           = 2.2f;
    float     scaleIBLAmbient = 1.0f;
    float     prefilteredCubeMipLevels;
    int       debugMode;
    int       padding[3];
    glm::mat4 iblRotation{1.0f};
};

struct RasterCompositePushConstant
{
    int debugMode = 0;
    int padding[3]{};
};

enum class RasterLightingDebugMode : int
{
    Composite       = 0,
    Direct          = 1,
    GI              = 2,
    CSMCascades     = 3,
    CSMReceiverDepth = 4,
    CSMMapDepth     = 5,
    CSMDepthDelta   = 6,
    CSMShadowUV     = 7,
    CSMShadowZRange = 8,
};

static constexpr const char* kRasterLightingDebugModeNames =
    "Composite\0"
    "Direct\0"
    "GI\0"
    "CSM Cascades\0"
    "CSM Receiver Depth\0"
    "CSM Map Depth\0"
    "CSM Depth Delta\0"
    "CSM Shadow UV\0"
    "CSM Shadow Z Range\0";

static const SgLight* getSkyLightFromView(const View* view)
{
    if (!view || !view->getScene())
    {
        return nullptr;
    }
    return view->getScene()->getFirstLightByType(LIGHT_TYPE::Sky);
}

static bool hasIblLighting(const View& view)
{
    return getSkyLightFromView(&view) != nullptr;
}

static uint32_t toIndex(RasterGIMethod method)
{
    return static_cast<uint32_t>(method);
}

static uint32_t toDirectIndex(ShadowMode shadowMode)
{
    return shadowMode == ShadowMode::InlineRayTracing ? 1u : 0u;
}

static ShaderPipelineKey getRasterDirectLightingShaderKey(bool enableInlineRtShadow)
{
    if (enableInlineRtShadow)
    {
        return ShaderPipelineKey{"full_screen.vert", {"pbrLab/lighting_direct.frag", {"ENABLE_INLINE_RT_SHADOW"}}};
    }
    return ShaderPipelineKey{"full_screen.vert", "pbrLab/lighting_direct.frag"};
}

static ShaderPipelineKey getRasterGIShaderKey(RasterGIMethod method)
{
    if (method == RasterGIMethod::Ibl)
    {
        return ShaderPipelineKey{"full_screen.vert", "pbrLab/lighting_gi_ibl.frag"};
    }
    return ShaderPipelineKey{"full_screen.vert", "pbrLab/lighting_gi_none.frag"};
}

void GBufferPass::init()
{
    // mNormal = std::make_unique<SgImage>(device,"normal",VKExt, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VMA_MEMORY_USAGE_GPU_ONLY);
    Device& device  = g_context->getDevice();
    mPipelineLayout = std::make_unique<PipelineLayout>(device, ShaderPipelineKey{"defered_one_scene_buffer.vert", "defered_pbr.frag"});
}
void ForwardPass::render(RenderGraph& rg)
{
    rg.addGraphicPass(
        "ForwardPass", [&](RenderGraph::Builder& builder, GraphicPassSettings& settings)
        {
            auto& blackBoard = rg.getBlackBoard();
            auto  output     = blackBoard.getHandle(RENDER_VIEW_PORT_IMAGE_NAME);
            auto  depth = rg.createTexture(DEPTH_IMAGE_NAME, {.extent = g_context->getViewPortExtent(), .useage = TextureUsage::DEPTH_ATTACHMENT | TextureUsage::SAMPLEABLE});

            builder.writeTextures({output}, RenderGraphTexture::Usage::COLOR_ATTACHMENT).writeTextures({depth}, RenderGraphTexture::Usage::DEPTH_ATTACHMENT);
            builder.readTexture(output);

            RenderGraphPassDescriptor desc{};
            desc.setTextures({output, depth}).addSubpass({.outputAttachments = {output,depth}});
            builder.declare(desc); },
        [&](RenderPassContext& context)
        {
            auto& recorder = context.recorder;
            auto& view = requireView();

            recorder.getPipelineState().setPipelineLayout(*mPipelineLayout);
            view.bindViewBuffer(recorder).bindViewShading(recorder).bindViewGeom(recorder);

            auto& blackBoard     = rg.getBlackBoard();
            auto& irradianceCube = blackBoard.getImageView("irradianceCube");
            auto& prefilterCube  = blackBoard.getImageView("prefilterCube");
            auto& brdfLUT        = blackBoard.getImageView("brdfLUT");

            RasterLightingPassPushConstant constant;
            constant.prefilteredCubeMipLevels = prefilterCube.getImage().getMipLevelCount();
            if (const auto* sky = getSkyLightFromView(&view)) {
                constant.scaleIBLAmbient = sky->lightProperties.intensity;
                constant.iblRotation = sky->lightProperties.world_matrix;
            }
            recorder.bindPushConstants(constant);

            auto& irradianceCubeSampler = g_context->getDevice().getResourceCache().requestSampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_FILTER_LINEAR, irradianceCube.getImage().getMipLevelCount());
            auto& prefilterCubeSampler  = g_context->getDevice().getResourceCache().requestSampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_FILTER_LINEAR, prefilterCube.getImage().getMipLevelCount());
            auto& brdfLUTSampler        = g_context->getDevice().getResourceCache().requestSampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_FILTER_LINEAR, 1);
            recorder.bindImageSampler(0, irradianceCube, irradianceCubeSampler).bindImageSampler(1, prefilterCube, prefilterCubeSampler).bindImageSampler(2, brdfLUT, brdfLUTSampler);

            recorder.getPipelineState().setDepthStencilState({.depthCompareOp = VK_COMPARE_OP_LESS});
            view.drawPrimitives(recorder, [&view](const Primitive& primitive) { return view.getAlphaMode(primitive) == AlphaMode::OPAQUE; });

            ColorBlendAttachmentState colorBlendAttachmentState{};
            colorBlendAttachmentState.blendEnable = VK_TRUE;
            //Blend mode for glass
            colorBlendAttachmentState.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            colorBlendAttachmentState.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            colorBlendAttachmentState.colorBlendOp        = VK_BLEND_OP_ADD;
            colorBlendAttachmentState.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            colorBlendAttachmentState.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
            colorBlendAttachmentState.alphaBlendOp        = VK_BLEND_OP_ADD;

            auto blendState        = recorder.getPipelineState().getColorBlendState();
            blendState.attachments = std::vector<ColorBlendAttachmentState>{colorBlendAttachmentState};
            recorder.getPipelineState().setColorBlendState(blendState);

            recorder.getPipelineState().setDepthStencilState({.depthTestEnable = false});
            view.drawPrimitives(recorder, [&view](const Primitive& primitive) { return view.getAlphaMode(primitive) == AlphaMode::BLEND; }); });
}
void ForwardPass::init()
{
    PassBase::init();
    ShaderPipelineKey shadersPath{"defered_one_scene_buffer.vert", "forward_lighting.frag"};
    mPipelineLayout = std::make_unique<PipelineLayout>(g_context->getDevice(), shadersPath);
}

void RasterLightingPass::init()
{
    PassBase::init();
    auto& resourceCache = g_context->getDevice().getResourceCache();
    mDirectPipelineLayouts[0] = &resourceCache.requestPipelineLayout(getRasterDirectLightingShaderKey(false));
    mDirectPipelineLayouts[1] = &resourceCache.requestPipelineLayout(getRasterDirectLightingShaderKey(true));
    mGIPipelineLayouts[toIndex(RasterGIMethod::None)] = &resourceCache.requestPipelineLayout(getRasterGIShaderKey(RasterGIMethod::None));
    mGIPipelineLayouts[toIndex(RasterGIMethod::Ibl)]  = &resourceCache.requestPipelineLayout(getRasterGIShaderKey(RasterGIMethod::Ibl));
    mCompositePipelineLayout = &resourceCache.requestPipelineLayout(ShaderPipelineKey{"full_screen.vert", "pbrLab/lighting_composite.frag"});
}

void RasterLightingPass::render(RenderGraph& rg)
{
    const bool enableIbl = hasIblLighting(requireView());
    auto&      blackBoard = rg.getBlackBoard();
    auto       directLighting = rg.createTexture("directLighting",
                                           {.extent = g_context->getViewPortExtent(),
                                            .useage = TextureUsage::SUBPASS_INPUT | TextureUsage::COLOR_ATTACHMENT | TextureUsage::SAMPLEABLE});
    auto       giLighting = rg.createTexture("giLighting",
                                      {.extent = g_context->getViewPortExtent(),
                                       .useage = TextureUsage::SUBPASS_INPUT | TextureUsage::COLOR_ATTACHMENT | TextureUsage::SAMPLEABLE});

    rg.addGraphicPass(
        "RasterDirectLightingPass", [&, directLighting](RenderGraph::Builder& builder, GraphicPassSettings& settings)
        {
            auto& blackBoard = rg.getBlackBoard();
            auto  depth      = blackBoard[DEPTH_IMAGE_NAME];
            auto  normal     = blackBoard["normal"];
            auto  diffuse    = blackBoard["diffuse"];
            auto  emission   = blackBoard["emission"];

            builder.readTextures({diffuse, normal, emission, depth});
            builder.writeTexture(directLighting);

            RenderGraphPassDescriptor desc{};
            desc.setTextures({directLighting, diffuse, normal, emission, depth})
                .addSubpass({.inputAttachments = {diffuse, normal, emission, depth}, .outputAttachments = {directLighting}, .disableDepthTest = true});
            builder.declare(desc);
        },
        [&, directLighting](RenderPassContext& context)
        {
            auto& recorder   = context.recorder;
            auto& view       = requireView();
            auto& blackBoard = rg.getBlackBoard();
            recorder.getPipelineState()
                .setPipelineLayout(*mDirectPipelineLayouts[toDirectIndex(view.getShadowMode())])
                .setRasterizationState({.cullMode = VK_CULL_MODE_NONE})
                .setDepthStencilState({.depthTestEnable = false});

            RasterCompositePushConstant constant;
            constant.debugMode = debugMode;
            recorder.bindPushConstants(constant);

            view.bindViewBuffer(recorder).bindViewShading(recorder);
            recorder.bindImage(0, blackBoard.getImageView("diffuse"))
                .bindImage(1, blackBoard.getImageView("normal"))
                .bindImage(2, blackBoard.getImageView("emission"))
                .bindImage(3, blackBoard.getImageView(DEPTH_IMAGE_NAME))
                .flushAndDraw(3, 1, 0, 0);
        });

    rg.addGraphicPass(
        "RasterGIPass", [&, enableIbl, giLighting](RenderGraph::Builder& builder, GraphicPassSettings& settings)
        {
            auto& blackBoard = rg.getBlackBoard();
            auto  depth      = blackBoard[DEPTH_IMAGE_NAME];
            auto  normal     = blackBoard["normal"];
            auto  diffuse    = blackBoard["diffuse"];
            auto  emission   = blackBoard["emission"];

            builder.readTextures({diffuse, normal, emission, depth});
            if (enableIbl)
            {
                builder.readTextures({blackBoard.getHandle("irradianceCube"), blackBoard.getHandle("prefilterCube"), blackBoard.getHandle("brdfLUT")}, RenderGraphTexture::Usage::SAMPLEABLE);
            }
            builder.writeTexture(giLighting);

            RenderGraphPassDescriptor desc{};
            desc.setTextures({giLighting, diffuse, normal, emission, depth})
                .addSubpass({.inputAttachments = {diffuse, normal, emission, depth}, .outputAttachments = {giLighting}, .disableDepthTest = true});
            builder.declare(desc);
        },
        [&, enableIbl, giLighting](RenderPassContext& context)
        {
            auto& recorder   = context.recorder;
            auto& view       = requireView();
            auto& blackBoard = rg.getBlackBoard();
            const auto giMethod = enableIbl ? RasterGIMethod::Ibl : RasterGIMethod::None;

            recorder.getPipelineState()
                .setPipelineLayout(*mGIPipelineLayouts[toIndex(giMethod)])
                .setRasterizationState({.cullMode = VK_CULL_MODE_NONE})
                .setDepthStencilState({.depthTestEnable = false});

            view.bindViewBuffer(recorder);

            RasterLightingPassPushConstant constant;
            constant.debugMode = debugMode;
            if (enableIbl)
            {
                auto& irradianceCube = blackBoard.getImageView("irradianceCube");
                auto& prefilterCube  = blackBoard.getImageView("prefilterCube");
                auto& brdfLUT        = blackBoard.getImageView("brdfLUT");
                constant.prefilteredCubeMipLevels = prefilterCube.getImage().getMipLevelCount();
                if (const auto* sky = getSkyLightFromView(&view))
                {
                    constant.scaleIBLAmbient = sky->lightProperties.intensity;
                    constant.iblRotation     = sky->lightProperties.world_matrix;
                }

                auto& irradianceCubeSampler = g_context->getDevice().getResourceCache().requestSampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_FILTER_LINEAR, irradianceCube.getImage().getMipLevelCount());
                auto& prefilterCubeSampler  = g_context->getDevice().getResourceCache().requestSampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_FILTER_LINEAR, prefilterCube.getImage().getMipLevelCount());
                auto& brdfLUTSampler        = g_context->getDevice().getResourceCache().requestSampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_FILTER_LINEAR, 1);
                recorder.bindImageSampler(0, irradianceCube, irradianceCubeSampler)
                    .bindImageSampler(1, prefilterCube, prefilterCubeSampler)
                    .bindImageSampler(2, brdfLUT, brdfLUTSampler)
                    .bindImageSampler(3, prefilterCube, prefilterCubeSampler);
            }
            recorder.bindPushConstants(constant);

            recorder.bindImage(0, blackBoard.getImageView("diffuse"))
                .bindImage(1, blackBoard.getImageView("normal"))
                .bindImage(2, blackBoard.getImageView("emission"))
                .bindImage(3, blackBoard.getImageView(DEPTH_IMAGE_NAME))
                .flushAndDraw(3, 1, 0, 0);
        });

    rg.addGraphicPass(
        "RasterLightingCompositePass", [&, directLighting, giLighting](RenderGraph::Builder& builder, GraphicPassSettings& settings)
        {
            auto& blackBoard = rg.getBlackBoard();
            auto  output     = blackBoard.getHandle(RENDER_VIEW_PORT_IMAGE_NAME);

            builder.readTextures({directLighting, giLighting});
            builder.writeTexture(output);

            RenderGraphPassDescriptor desc{};
            desc.setTextures({output, directLighting, giLighting})
                .addSubpass({.inputAttachments = {directLighting, giLighting}, .outputAttachments = {output}, .disableDepthTest = true});
            builder.declare(desc);
        },
        [&, directLighting, giLighting](RenderPassContext& context)
        {
            auto& recorder   = context.recorder;
            auto& blackBoard = rg.getBlackBoard();
            recorder.getPipelineState()
                .setPipelineLayout(*mCompositePipelineLayout)
                .setRasterizationState({.cullMode = VK_CULL_MODE_NONE})
                .setDepthStencilState({.depthTestEnable = false});

            RasterCompositePushConstant constant;
            constant.debugMode = debugMode;
            recorder.bindPushConstants(constant);

            recorder.bindImage(0, blackBoard.getImageView("directLighting"))
                .bindImage(1, blackBoard.getImageView("giLighting"))
                .flushAndDraw(3, 1, 0, 0);
        });
}

void RasterLightingPass::updateGui()
{
    ImGui::Combo("Debug Mode", &debugMode, kRasterLightingDebugModeNames);
}

void RasterDirectLightingPass::init()
{
    PassBase::init();
    auto& resourceCache = g_context->getDevice().getResourceCache();
    mPipelineLayouts[0] = &resourceCache.requestPipelineLayout(getRasterDirectLightingShaderKey(false));
    mPipelineLayouts[1] = &resourceCache.requestPipelineLayout(getRasterDirectLightingShaderKey(true));
}

void RasterDirectLightingPass::render(RenderGraph& rg)
{
    auto directLighting = rg.createTexture("directLighting",
                                           {.extent = g_context->getViewPortExtent(),
                                            .useage = TextureUsage::SUBPASS_INPUT | TextureUsage::COLOR_ATTACHMENT | TextureUsage::SAMPLEABLE});

    rg.addGraphicPass(
        "RasterDirectLightingPass", [&, directLighting](RenderGraph::Builder& builder, GraphicPassSettings& settings)
        {
            auto& blackBoard = rg.getBlackBoard();
            auto  depth      = blackBoard[DEPTH_IMAGE_NAME];
            auto  normal     = blackBoard["normal"];
            auto  diffuse    = blackBoard["diffuse"];
            auto  emission   = blackBoard["emission"];

            builder.readTextures({diffuse, normal, emission, depth});
            builder.writeTexture(directLighting);

            RenderGraphPassDescriptor desc{};
            desc.setTextures({directLighting, diffuse, normal, emission, depth})
                .addSubpass({.inputAttachments = {diffuse, normal, emission, depth}, .outputAttachments = {directLighting}, .disableDepthTest = true});
            builder.declare(desc);
        },
        [&, directLighting](RenderPassContext& context)
        {
            auto& recorder   = context.recorder;
            auto& view       = requireView();
            auto& blackBoard = rg.getBlackBoard();
            recorder.getPipelineState()
                .setPipelineLayout(*mPipelineLayouts[toDirectIndex(view.getShadowMode())])
                .setRasterizationState({.cullMode = VK_CULL_MODE_NONE})
                .setDepthStencilState({.depthTestEnable = false});

            RasterCompositePushConstant constant;
            constant.debugMode = debugMode;
            recorder.bindPushConstants(constant);

            view.bindViewBuffer(recorder).bindViewShading(recorder);
            recorder.bindImage(0, blackBoard.getImageView("diffuse"))
                .bindImage(1, blackBoard.getImageView("normal"))
                .bindImage(2, blackBoard.getImageView("emission"))
                .bindImage(3, blackBoard.getImageView(DEPTH_IMAGE_NAME))
                .flushAndDraw(3, 1, 0, 0);
        });
}

void RasterDirectLightingPass::updateGui()
{
    ImGui::Combo("Debug Mode", &debugMode, kRasterLightingDebugModeNames);
}

void RasterGIPass::init()
{
    PassBase::init();
    auto& resourceCache = g_context->getDevice().getResourceCache();
    mPipelineLayouts[toIndex(RasterGIMethod::None)] = &resourceCache.requestPipelineLayout(getRasterGIShaderKey(RasterGIMethod::None));
    mPipelineLayouts[toIndex(RasterGIMethod::Ibl)]  = &resourceCache.requestPipelineLayout(getRasterGIShaderKey(RasterGIMethod::Ibl));
}

void RasterGIPass::render(RenderGraph& rg)
{
    const bool enableIbl = mMethod == RasterGIMethod::Ibl && hasIblLighting(requireView());
    auto       giLighting = rg.createTexture("giLighting",
                                       {.extent = g_context->getViewPortExtent(),
                                        .useage = TextureUsage::SUBPASS_INPUT | TextureUsage::COLOR_ATTACHMENT | TextureUsage::SAMPLEABLE});

    rg.addGraphicPass(
        "RasterGIPass", [&, enableIbl, giLighting](RenderGraph::Builder& builder, GraphicPassSettings& settings)
        {
            auto& blackBoard = rg.getBlackBoard();
            auto  depth      = blackBoard[DEPTH_IMAGE_NAME];
            auto  normal     = blackBoard["normal"];
            auto  diffuse    = blackBoard["diffuse"];
            auto  emission   = blackBoard["emission"];

            builder.readTextures({diffuse, normal, emission, depth});
            if (enableIbl)
            {
                builder.readTextures({blackBoard.getHandle("irradianceCube"), blackBoard.getHandle("prefilterCube"), blackBoard.getHandle("brdfLUT")}, RenderGraphTexture::Usage::SAMPLEABLE);
            }
            builder.writeTexture(giLighting);

            RenderGraphPassDescriptor desc{};
            desc.setTextures({giLighting, diffuse, normal, emission, depth})
                .addSubpass({.inputAttachments = {diffuse, normal, emission, depth}, .outputAttachments = {giLighting}, .disableDepthTest = true});
            builder.declare(desc);
        },
        [&, enableIbl, giLighting](RenderPassContext& context)
        {
            auto& recorder   = context.recorder;
            auto& view       = requireView();
            auto& blackBoard = rg.getBlackBoard();
            const auto method = enableIbl ? RasterGIMethod::Ibl : RasterGIMethod::None;

            recorder.getPipelineState()
                .setPipelineLayout(*mPipelineLayouts[toIndex(method)])
                .setRasterizationState({.cullMode = VK_CULL_MODE_NONE})
                .setDepthStencilState({.depthTestEnable = false});

            view.bindViewBuffer(recorder);

            RasterLightingPassPushConstant constant;
            constant.debugMode = debugMode;
            if (enableIbl)
            {
                auto& irradianceCube = blackBoard.getImageView("irradianceCube");
                auto& prefilterCube  = blackBoard.getImageView("prefilterCube");
                auto& brdfLUT        = blackBoard.getImageView("brdfLUT");
                constant.prefilteredCubeMipLevels = prefilterCube.getImage().getMipLevelCount();
                if (const auto* sky = getSkyLightFromView(&view))
                {
                    constant.scaleIBLAmbient = sky->lightProperties.intensity;
                    constant.iblRotation     = sky->lightProperties.world_matrix;
                }

                auto& irradianceCubeSampler = g_context->getDevice().getResourceCache().requestSampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_FILTER_LINEAR, irradianceCube.getImage().getMipLevelCount());
                auto& prefilterCubeSampler  = g_context->getDevice().getResourceCache().requestSampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_FILTER_LINEAR, prefilterCube.getImage().getMipLevelCount());
                auto& brdfLUTSampler        = g_context->getDevice().getResourceCache().requestSampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_FILTER_LINEAR, 1);
                recorder.bindImageSampler(0, irradianceCube, irradianceCubeSampler)
                    .bindImageSampler(1, prefilterCube, prefilterCubeSampler)
                    .bindImageSampler(2, brdfLUT, brdfLUTSampler)
                    .bindImageSampler(3, prefilterCube, prefilterCubeSampler);
            }
            recorder.bindPushConstants(constant);

            recorder.bindImage(0, blackBoard.getImageView("diffuse"))
                .bindImage(1, blackBoard.getImageView("normal"))
                .bindImage(2, blackBoard.getImageView("emission"))
                .bindImage(3, blackBoard.getImageView(DEPTH_IMAGE_NAME))
                .flushAndDraw(3, 1, 0, 0);
        });
}

void RasterGIPass::updateGui()
{
}

void RasterCompositePass::init()
{
    PassBase::init();
    mPipelineLayout = &g_context->getDevice().getResourceCache().requestPipelineLayout(ShaderPipelineKey{"full_screen.vert", "pbrLab/lighting_composite.frag"});
}

void RasterCompositePass::render(RenderGraph& rg)
{
    rg.addGraphicPass(
        "RasterLightingCompositePass", [&](RenderGraph::Builder& builder, GraphicPassSettings& settings)
        {
            auto& blackBoard      = rg.getBlackBoard();
            auto  output          = blackBoard.getHandle(RENDER_VIEW_PORT_IMAGE_NAME);
            auto  directLighting  = blackBoard.getHandle("directLighting");
            auto  giLighting      = blackBoard.getHandle("giLighting");

            builder.readTextures({directLighting, giLighting});
            builder.writeTexture(output);

            RenderGraphPassDescriptor desc{};
            desc.setTextures({output, directLighting, giLighting})
                .addSubpass({.inputAttachments = {directLighting, giLighting}, .outputAttachments = {output}, .disableDepthTest = true});
            builder.declare(desc);
        },
        [&](RenderPassContext& context)
        {
            auto& recorder   = context.recorder;
            auto& blackBoard = rg.getBlackBoard();
            recorder.getPipelineState()
                .setPipelineLayout(*mPipelineLayout)
                .setRasterizationState({.cullMode = VK_CULL_MODE_NONE})
                .setDepthStencilState({.depthTestEnable = false});

            RasterCompositePushConstant constant;
            constant.debugMode = debugMode;
            recorder.bindPushConstants(constant);

            recorder.bindImage(0, blackBoard.getImageView("directLighting"))
                .bindImage(1, blackBoard.getImageView("giLighting"))
                .flushAndDraw(3, 1, 0, 0);
        });
}

void RasterCompositePass::updateGui()
{
}

void GBufferPass::render(RenderGraph& rg)
{
    auto& blackBoard    = rg.getBlackBoard();
    auto& renderContext = g_context;
    rg.addGraphicPass(
        "GBufferPass", [&](RenderGraph::Builder& builder, GraphicPassSettings& settings)
        {
            auto diffuse = rg.createTexture("diffuse",
                                            {.extent             = renderContext->getViewPortExtent(),
                                             .useage = TextureUsage::SUBPASS_INPUT |
                                                       TextureUsage::COLOR_ATTACHMENT | TextureUsage::SAMPLEABLE});

            auto normal = rg.createTexture("normal",
                                           {.extent = renderContext->getViewPortExtent(),
                                            .useage = TextureUsage::SUBPASS_INPUT |
                                                      TextureUsage::COLOR_ATTACHMENT | TextureUsage::SAMPLEABLE

                                           });

            auto emission = rg.createTexture("emission",
                                             {.extent = renderContext->getViewPortExtent(),
                                              .useage = TextureUsage::SUBPASS_INPUT |
                                                        TextureUsage::COLOR_ATTACHMENT | TextureUsage::SAMPLEABLE});

            auto depth = rg.createTexture(DEPTH_IMAGE_NAME, {.extent = renderContext->getViewPortExtent(),
                .useage = TextureUsage::SUBPASS_INPUT | TextureUsage::DEPTH_ATTACHMENT | TextureUsage::SAMPLEABLE

                                                   });

         RenderGraphPassDescriptor desc({diffuse, normal, emission, depth}, {.outputAttachments = {diffuse, normal, emission}, .depthAttachment = depth});
            builder.declare(desc);

            builder.writeTextures({diffuse, normal, emission}, RenderGraphTexture::Usage::COLOR_ATTACHMENT)
                .writeTexture(depth, RenderGraphTexture::Usage::DEPTH_ATTACHMENT); },
        [&](RenderPassContext& context)
        {
            auto& recorder = context.recorder;
            recorder.getPipelineState().setPipelineLayout(*mPipelineLayout).setDepthStencilState({.depthCompareOp = VK_COMPARE_OP_LESS}).setRasterizationState({.cullMode =  VK_CULL_MODE_NONE});
            requireView().bindViewBuffer(recorder).bindViewShading(recorder).bindViewGeom(recorder).drawPrimitives(recorder); });
}

std::vector<std::string> outputToBufferDefines                  = {"OUTPUT_TO_BUFFER"};
std::vector<std::string> outputToBufferAndDirectLightingDefines = {"OUTPUT_TO_BUFFER", "DIRECT_LIGHTING"};

static ShaderPipelineKey CommonGBuffer                    = {"defered_one_scene_buffer.vert", "defered_pbr.frag"};
static ShaderPipelineKey GBufferToBuffer                  = {"defered_one_scene_buffer.vert", {"defered_pbr.frag", outputToBufferDefines}};
static ShaderPipelineKey GBufferToBufferAndDirectLighting = {"defered_one_scene_buffer.vert", {"defered_pbr.frag", outputToBufferAndDirectLightingDefines}};

void GBufferPass::renderToBuffer(RenderGraph& rg, RenderGraphHandle outputBuffer, RenderGraphHandle directLightingImage)
{

    rg.addComputePass("Clear GBuffer", [&](RenderGraph::Builder& builder, ComputePassSettings& settings)
                      { builder.writeBuffer(outputBuffer); },
                      [this, &rg, _outputBuffer = outputBuffer](RenderPassContext& context)
                      {
        auto& recorder = context.recorder;
        auto gbuffer = rg.getBuffer(_outputBuffer);
        recorder.bindBuffer(5, *gbuffer->getHwBuffer());
        recorder.bindShaders({"clearGBuffer.comp"});
        auto bufferCount = g_context->getViewPortExtent().width * g_context->getViewPortExtent().height;
        recorder.dispatch((bufferCount + 63) / 64, 1, 1); });

    rg.addGraphicPass(
        "GBufferPassToBuffer", [&](RenderGraph::Builder& builder, GraphicPassSettings& settings)
        {
            builder.writeBuffer(outputBuffer,RenderGraphBuffer::Usage::STORAGE);
            if(directLightingImage.isInitialized()) {
                builder.writeTexture(directLightingImage);
            }
            auto depth = rg.createTexture(DEPTH_IMAGE_NAME, {.extent = g_context->getViewPortExtent(), .useage = TextureUsage::DEPTH_ATTACHMENT | TextureUsage::SAMPLEABLE});
            builder.writeTexture(depth);
            RenderGraphPassDescriptor desc{};
            desc.setTextures(directLightingImage.isInitialized() ? std::vector{ directLightingImage, depth} : std::vector{depth});
            desc.addSubpass({.outputAttachments = directLightingImage.isInitialized() ? std::vector{directLightingImage} : std::vector<RenderGraphHandle>{}, .depthAttachment = depth});
            builder.declare(desc); },
        [this, _outputBuffer = outputBuffer, _directLightingImage = directLightingImage, &rg](RenderPassContext& context)
        {
            auto& recorder = context.recorder;

            recorder.bindBuffer(5,*rg.getBuffer(_outputBuffer)->getHwBuffer());

            recorder.bindShaders(_directLightingImage.isInitialized() ? GBufferToBufferAndDirectLighting : GBufferToBuffer);
            recorder.getPipelineState().setDepthStencilState({.depthCompareOp = VK_COMPARE_OP_LESS}).setRasterizationState({.cullMode =  VK_CULL_MODE_NONE});
            requireView().bindViewBuffer(recorder).bindViewShading(recorder).bindViewGeom(recorder).drawPrimitives(recorder); });
}
