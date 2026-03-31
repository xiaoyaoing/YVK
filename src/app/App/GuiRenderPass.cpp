#include "Gui/Gui.h"

#include "RenderGraph/RenderGraph.h"
#include "Core/RenderContext.h"
#include "imgui.h"
#include <algorithm>

void Gui::addGuiPass(RenderGraph& graph) {
    auto& renderContext = *g_context;
    graph.addGraphicPass(
        "Gui Pass",
        [&graph](RenderGraph::Builder& builder, GraphicPassSettings& settings) {
            auto renderOutput = graph.getBlackBoard()[RENDER_VIEW_PORT_IMAGE_NAME];
            auto swapChain    = graph.importTexture("swap_chain", &g_context->getSwapChainImage(), true);
            builder.readTexture(renderOutput, RenderGraphTexture::Usage::SAMPLEABLE);
            builder.writeTexture(swapChain, RenderGraphTexture::Usage::COLOR_ATTACHMENT);
            builder.declare(RenderGraphPassDescriptor({swapChain}, RenderGraphSubpassInfo{.outputAttachments = {swapChain}}));
        },
        [&renderContext, this](const RenderPassContext& context) {
            ImDrawData* imDrawData   = ImGui::GetDrawData();
            int32_t     vertexOffset = 0;
            int32_t     indexOffset  = 0;
            if ((!imDrawData) || (imDrawData->CmdListsCount == 0)) {
                return;
            }
            const ImGuiIO& io = ImGui::GetIO();

            renderContext.getPipelineState().setPipelineLayout(*pipelineLayout).setVertexInputState(vertexInputState).setColorBlendState(colorBlendState).setRasterizationState({.cullMode = VK_CULL_MODE_NONE});

            pushConstBlock.scale        = glm::vec2(2.0f / io.DisplaySize.x, 2.0f / io.DisplaySize.y);
            pushConstBlock.translate    = glm::vec2(-1.0f);
            pushConstBlock.flipViewPort = g_context->getFlipViewport();

            renderContext.bindPushConstants(pushConstBlock);

            std::vector<const Buffer*> vertexBuffers = {mvertexBuffer.buffer};

            context.commandBuffer.bindVertexBuffer(vertexBuffers, {mvertexBuffer.offset});
            context.commandBuffer.bindIndicesBuffer(*mIndexBuffer.buffer, mIndexBuffer.offset);

            for (int32_t i = 0; i < imDrawData->CmdListsCount; i++) {
                const ImDrawList* cmd_list = imDrawData->CmdLists[i];
                for (int32_t j = 0; j < cmd_list->CmdBuffer.Size; j++) {
                    const ImDrawCmd* pcmd = &cmd_list->CmdBuffer[j];

                    auto texture = static_cast<ImageView*>(pcmd->GetTexID());
                    renderContext.bindImageSampler(0, *texture, fontTexture->getSampler());

                    VkRect2D scissorRect;
                    scissorRect.offset.x      = std::max((int32_t)(pcmd->ClipRect.x), 0);
                    scissorRect.offset.y      = std::max((int32_t)(pcmd->ClipRect.y), 0);
                    scissorRect.extent.width  = (uint32_t)(pcmd->ClipRect.z - pcmd->ClipRect.x);
                    scissorRect.extent.height = (uint32_t)(pcmd->ClipRect.w - pcmd->ClipRect.y);
                    renderContext.flushAndDrawIndexed(context.commandBuffer, pcmd->ElemCount, 1, indexOffset, vertexOffset, 0);
                    indexOffset += pcmd->ElemCount;
                }
                vertexOffset += cmd_list->VtxBuffer.Size;
            }
        });
}
