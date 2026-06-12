#include "HizPass.h"

#include "Common/ResourceCache.h"
#include "Core/CommandRecorder.h"
#include "Core/RenderContext.h"
#include "RenderGraph/RenderGraph.h"

struct PushConstant
{
    glm::vec4 params;
};

void HizPass::render(RenderGraph& rg)
{
    rg.addComputePass(
        "Hiz Pass",
        [&](RenderGraph::Builder& builder, ComputePassSettings& settings)
        {
            auto depth           = rg.getBlackBoard().getHandle(DEPTH_IMAGE_NAME);
            auto depth_hierrachy = rg.getBlackBoard().getHandle("depth_hiz");
            //Layout will be handle explicitly
            builder.readTexture(depth, RenderGraphTexture::Usage::SAMPLEABLE).writeTexture(depth_hierrachy, RenderGraphTexture::Usage::NONE);
            settings.pipelineLayout = &rg.getDevice().getResourceCache().requestPipelineLayout(ShaderPipelineKey{"common/hiz.comp"});
        },
        [&](RenderPassContext& context)
        {
            auto&          recorder  = context.recorder;
            auto&          hierrachy = rg.getBlackBoard().getHwImage("depth_hiz");
            VkExtent2D     extent    = hierrachy.getExtent2D();
            const uint32_t level     = 0;
            recorder.bindImageSampler(0, rg.getBlackBoard().getImageView(DEPTH_IMAGE_NAME), rg.getDevice().getResourceCache().requestSampler());
            recorder.bindImage(0, hierrachy.getVkImageView(VK_IMAGE_VIEW_TYPE_MAX_ENUM, VK_FORMAT_UNDEFINED, level, 0, 1));
            const glm::ivec2 dispatchSize = glm::ivec2((extent.width + 7) / 8, (extent.height + 7) / 8);
            PushConstant     pushConstant{};
            pushConstant.params = glm::vec4(extent.width, extent.height, level, 0);
            recorder.bindPushConstants(pushConstant).dispatch(dispatchSize.x, dispatchSize.y, 1);
        });
}
