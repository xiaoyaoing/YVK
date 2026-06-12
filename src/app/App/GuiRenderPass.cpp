#include "Gui/Gui.h"

#include "Common/VkCommon.h"
#include "RenderGraph/RenderGraph.h"
#include "Core/CommandRecorder.h"
#include "Core/RenderContext.h"
#include "Common/Log.h"
#include "imgui.h"
#include <algorithm>

void Gui::addGuiPass(RenderGraph& graph)
{
    graph.addGraphicPass(
        "Gui Pass",
        [&graph](RenderGraph::Builder& builder, GraphicPassSettings& settings)
        {
            auto renderOutput = graph.getBlackBoard()[RENDER_VIEW_PORT_IMAGE_NAME];
            auto swapChain    = graph.importTexture("swap_chain", &g_context->getSwapChainImage(), true);
            builder.readTexture(renderOutput, RenderGraphTexture::Usage::SAMPLEABLE);
            builder.writeTexture(swapChain, RenderGraphTexture::Usage::COLOR_ATTACHMENT);
            builder.declare(RenderGraphPassDescriptor({swapChain}, RenderGraphSubpassInfo{.outputAttachments = {swapChain}}));
        },
        [this](RenderPassContext& context)
        {
            ImDrawData* imDrawData   = ImGui::GetDrawData();
            int32_t     vertexOffset = 0;
            int32_t     indexOffset  = 0;
            if ((!imDrawData) || (imDrawData->CmdListsCount == 0))
            {
                return;
            }
            const ImGuiIO& io              = ImGui::GetIO();
            const auto     swapchainExtent = g_context->getSwapChainExtent();
            auto&          recorder        = context.recorder;

            recorder.getPipelineState().setPipelineLayout(*pipelineLayout).setVertexInputState(vertexInputState).setColorBlendState(colorBlendState).setRasterizationState({.cullMode = VK_CULL_MODE_NONE});

            pushConstBlock.scale        = glm::vec2(2.0f / io.DisplaySize.x, 2.0f / io.DisplaySize.y);
            pushConstBlock.translate    = glm::vec2(-1.0f);
            pushConstBlock.flipViewPort = g_context->getFlipViewport();

            recorder.bindPushConstants(pushConstBlock);

            context.commandBuffer.setViewport(0, {vkCommon::initializers::viewport(static_cast<float>(swapchainExtent.width), static_cast<float>(swapchainExtent.height), 0.0f, 1.0f, g_context->getFlipViewport())});
            context.commandBuffer.setScissor(0, {vkCommon::initializers::rect2D(static_cast<float>(swapchainExtent.width), static_cast<float>(swapchainExtent.height), 0, 0)});

            std::vector<const Buffer*> vertexBuffers = {mvertexBuffer.buffer};

            context.commandBuffer.bindVertexBuffer(vertexBuffers, {mvertexBuffer.offset});
            context.commandBuffer.bindIndicesBuffer(*mIndexBuffer.buffer, mIndexBuffer.offset);

            for (int32_t i = 0; i < imDrawData->CmdListsCount; i++)
            {
                const ImDrawList* cmd_list = imDrawData->CmdLists[i];
                for (int32_t j = 0; j < cmd_list->CmdBuffer.Size; j++)
                {
                    const ImDrawCmd* pcmd = &cmd_list->CmdBuffer[j];

                    const ImageView* texture = nullptr;
                    if (pcmd->GetTexID() == Gui::getFontTextureId())
                    {
                        texture = &fontTexture->getImage().getVkImageView();
                    }
                    else if (pcmd->GetTexID() == Gui::getViewportTextureId())
                    {
                        texture = &g_context->getCurHwtexture().getVkImageView();
                    }
                    if (!texture)
                    {
                        LOGE("GuiRenderPass unresolved texture id {}", pcmd->GetTexID());
                        continue;
                    }
                    recorder.bindImageSampler(0, *texture, fontTexture->getSampler());

                    VkRect2D scissorRect;
                    scissorRect.offset.x      = std::max((int32_t)(pcmd->ClipRect.x), 0);
                    scissorRect.offset.y      = std::max((int32_t)(pcmd->ClipRect.y), 0);
                    scissorRect.extent.width  = std::min(static_cast<uint32_t>(std::max(pcmd->ClipRect.z - pcmd->ClipRect.x, 0.0f)), swapchainExtent.width - static_cast<uint32_t>(scissorRect.offset.x));
                    scissorRect.extent.height = std::min(static_cast<uint32_t>(std::max(pcmd->ClipRect.w - pcmd->ClipRect.y, 0.0f)), swapchainExtent.height - static_cast<uint32_t>(scissorRect.offset.y));
                    context.commandBuffer.setScissor(0, {scissorRect});
                    recorder.flushAndDrawIndexed(pcmd->ElemCount, 1, indexOffset, vertexOffset, 0);
                    indexOffset += pcmd->ElemCount;
                }
                vertexOffset += cmd_list->VtxBuffer.Size;
            }
        });
}
