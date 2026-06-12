//
// Created by 鎵撳伐浜?on 2023/3/30.
//
#include "RenderContext.h"
#include "CommandRecorder.h"
#include "Core/CommandBuffer.h"
#include "Core/Device/Device.h"
#include "SwapChain.h"
#include "Queue.h"
#include "Core/Images/Image.h"
#include "RenderTarget.h"
#include "Core/View.h"
#include "ctpl_stl.h"
#include "Core/FrameBuffer.h"
#include "Core/Buffer.h"

#include "PlatForm/Window.h"
#include "Common/ResourceCache.h"
#include "Common/VkCommon.h"
#include "IO/ImageIO.h"
#include "Images/ImageUtil.h"
#include "Images/Sampler.h"
#include "RayTracing/Accel.h"
#include "RayTracing/SbtWarpper.h"

#include <limits>
#include <unordered_set>

RenderContext*                                                  g_context = nullptr;
static thread_local std::vector<RenderContext::RecordingState*> tlsRecordingStateStack;

namespace
{
    bool IsValidSurfaceExtent(VkExtent2D extent)
    {
        return extent.width > 0 && extent.height > 0 && extent.width != std::numeric_limits<uint32_t>::max() &&
               extent.height != std::numeric_limits<uint32_t>::max();
    }
}// namespace

RenderContext::RecordingState& RenderContext::currentRecordingState()
{
    if (!tlsRecordingStateStack.empty() && tlsRecordingStateStack.back())
    {
        return *tlsRecordingStateStack.back();
    }
    LOGE("RenderContext::currentRecordingState called without an active CommandRecorder/recording scope");
    CHECK_RESULT(false);
    return *tlsRecordingStateStack.back();
}

const RenderContext::RecordingState& RenderContext::currentRecordingState() const
{
    if (!tlsRecordingStateStack.empty() && tlsRecordingStateStack.back())
    {
        return *tlsRecordingStateStack.back();
    }
    LOGE("RenderContext::currentRecordingState called without an active CommandRecorder/recording scope");
    CHECK_RESULT(false);
    return *tlsRecordingStateStack.back();
}

void RenderContext::pushRecordingState(RecordingState* state)
{
    CHECK_RESULT(state != nullptr);
    tlsRecordingStateStack.push_back(state);
}

void RenderContext::popRecordingState()
{
    if (!tlsRecordingStateStack.empty())
    {
        tlsRecordingStateStack.pop_back();
    }
}

void FrameResource::reset()
{
    for (auto& it : bufferPools)
        it.second->reset();
    for (auto& it : commandPools)
        it.second->reset();
    nextSecondaryCommandBuffer.clear();
}

FrameResource::FrameResource(Device& device)
{
    this->device = &device;
    commandPools.emplace(
        VK_QUEUE_GRAPHICS_BIT,
        std::make_unique<CommandPool>(
            device,
            device.getQueueByFlag(VK_QUEUE_GRAPHICS_BIT, 0).getFamilyIndex(),
            CommandBuffer::ResetMode::ResetPool));
    commandPools.emplace(
        VK_QUEUE_TRANSFER_BIT,
        std::make_unique<CommandPool>(
            device,
            device.getQueueByFlag(VK_QUEUE_TRANSFER_BIT, 0).getFamilyIndex(),
            CommandBuffer::ResetMode::ResetPool));
    for (auto& it : supported_usage_map)
    {
        bufferPools.emplace(
            it.first,
            std::move(std::make_unique<BufferPool>(device, BUFFER_POOL_BLOCK_SIZE * it.second * 1024, it.first)));
    }

    VkSemaphoreCreateInfo semaphoreCreateInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VK_CHECK_RESULT(vkCreateSemaphore(device.getHandle(), &semaphoreCreateInfo, nullptr, &presentFinishedSem));
    VK_CHECK_RESULT(vkCreateSemaphore(device.getHandle(), &semaphoreCreateInfo, nullptr, &renderFinishedSem));

    VkQueryPoolCreateInfo queryPoolInfo{};
    queryPoolInfo.sType      = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    queryPoolInfo.queryType  = VK_QUERY_TYPE_TIMESTAMP;
    queryPoolInfo.queryCount = MAX_TIMESTAMP_QUERIES;
    VK_CHECK_RESULT(vkCreateQueryPool(device.getHandle(), &queryPoolInfo, nullptr, &timestampQueryPool));
}

FrameResource::~FrameResource()
{
    if (device && renderFinishedSem != VK_NULL_HANDLE)
    {
        vkDestroySemaphore(device->getHandle(), renderFinishedSem, nullptr);
    }
    if (device && presentFinishedSem != VK_NULL_HANDLE)
    {
        vkDestroySemaphore(device->getHandle(), presentFinishedSem, nullptr);
    }
    if (device && timestampQueryPool != VK_NULL_HANDLE)
    {
        vkDestroyQueryPool(device->getHandle(), timestampQueryPool, nullptr);
    }
}

RenderContext::RenderContext(Device& device, VkSurfaceKHR surface, Window& window)
    : device(device)
{
    swapchain = std::make_unique<SwapChain>(device, surface, window.getExtent());
    if (swapchain)
    {
        surfaceExtent = swapchain->getExtent();

        VkExtent3D extent{surfaceExtent.width, surfaceExtent.height, 1};

        for (auto& image_handle : swapchain->getImages())
        {
            hwTextures.emplace_back(device, image_handle, extent, swapchain->getImageFormat(), swapchain->getUseage());
        }
    }
    virtualViewport = std::make_unique<VirtualViewport>(device, surfaceExtent, 1);
    resizeVirtualViewportSubmitValues();

    VkSemaphoreCreateInfo semaphoreCreateInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};

    VkSemaphoreTypeCreateInfo timelineSemaphoreCreateInfo{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    timelineSemaphoreCreateInfo.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    timelineSemaphoreCreateInfo.initialValue  = 0;

    VkSemaphoreCreateInfo timelineSemaphoreInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    timelineSemaphoreInfo.pNext = &timelineSemaphoreCreateInfo;
    VK_CHECK_RESULT(
        vkCreateSemaphore(device.getHandle(), &timelineSemaphoreInfo, nullptr, &semaphores.graphicsTimelineSem));
    VK_CHECK_RESULT(
        vkCreateSemaphore(device.getHandle(), &semaphoreCreateInfo, nullptr, &semaphores.computeFinishedSem));

    VkSubmitInfo submit_info         = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit_info.signalSemaphoreCount = 1;
    submit_info.pSignalSemaphores    = &semaphores.computeFinishedSem;
    device.getQueueByFlag(VK_QUEUE_GRAPHICS_BIT, 0).submit({submit_info}, VK_NULL_HANDLE);

    for (uint32_t i = 0; i < getSwapChainImageCount(); i++)
    {
        frameResources.emplace_back(std::make_unique<FrameResource>(device));
        frameResources.back()->graphicCommandBuffer = std::make_unique<CommandBuffer>(
            frameResources.back()->commandPools.at(VK_QUEUE_GRAPHICS_BIT)->allocateCommandBuffer(VK_COMMAND_BUFFER_LEVEL_PRIMARY, false, VK_QUEUE_GRAPHICS_BIT));
    }

    maxPushConstantSize = device.getProperties().limits.maxPushConstantsSize;
    timestampPeriod     = device.getProperties().limits.timestampPeriod;
    timestampProfilingSupported =
        device.getProperties().limits.timestampComputeAndGraphics &&
        device.getQueueByFlag(VK_QUEUE_GRAPHICS_BIT, 0).getProp().timestampValidBits > 0;
    //virtualViewport     = std::make_unique<VirtualViewport>(device, VkExtent2D{1920, 1080}, getSwapChainImageCount());
}

RenderContext::~RenderContext()
{
    device.waitIdle();
    if (semaphores.graphicsTimelineSem != VK_NULL_HANDLE)
    {
        vkDestroySemaphore(device.getHandle(), semaphores.graphicsTimelineSem, nullptr);
    }
    if (semaphores.computeFinishedSem != VK_NULL_HANDLE)
    {
        vkDestroySemaphore(device.getHandle(), semaphores.computeFinishedSem, nullptr);
    }
}

void RenderContext::beginFrame()
{
    device.getResourceCache().beginPooledSgImageFrame();
    vkGetSemaphoreCounterValue(device.getHandle(), semaphores.graphicsTimelineSem, &completedGraphicsSubmitValue);
    device.getResourceCache().trimPooledSgImages(completedGraphicsSubmitValue);
    auto& frameResource = *frameResources[currentFrameIndex];
    waitForGraphicsSubmitValue(frameResource.graphicsSubmitValue);
    if (!virtualViewportSubmitValues.empty())
    {
        waitForGraphicsSubmitValue(virtualViewportSubmitValues[getCurrentVirtualViewportImageIndex()]);
    }
    frameResource.reset();
    if (swapchain)
    {
        VK_CHECK_RESULT(swapchain->acquireNextImage(swapchainImageIndex, frameResource.presentFinishedSem, VK_NULL_HANDLE));
    }
    frameActive = true;

    auto& commandBuffer = getGraphicCommandBuffer();
    commandBuffer.beginRecord(0);
    if (timestampProfilingSupported)
    {
        auto& frameResource              = *frameResources[currentFrameIndex];
        frameResource.nextTimestampQuery = 0;
        frameResource.pendingTimestampSamples.clear();
        commandBuffer.resetQueryPool(frameResource.timestampQueryPool, 0, FrameResource::MAX_TIMESTAMP_QUERIES);
    }

    commandBuffer.setViewport(0, {vkCommon::initializers::viewport(float(getViewPortExtent().width), float(getViewPortExtent().height), 0.0f, 1.0f, flipViewport)});
    commandBuffer.setScissor(0, {vkCommon::initializers::rect2D(float(getViewPortExtent().width), float(getViewPortExtent().height), 0, 0)});
}

void RenderContext::waitFrame()
{
}

void RenderContext::prepare()
{
}

void RenderContext::resizeVirtualViewportSubmitValues()
{
    const uint32_t imageCount = virtualViewport ? virtualViewport->getImageCount() : 0;
    virtualViewportSubmitValues.assign(imageCount, 0);
}

uint32_t RenderContext::getCurrentVirtualViewportImageIndex() const
{
    const uint32_t imageCount = virtualViewport ? virtualViewport->getImageCount() : 0;
    CHECK_RESULT(imageCount > 0);
    return currentFrameIndex % imageCount;
}

void RenderContext::waitForGraphicsSubmitValue(uint64_t submitValue)
{
    if (submitValue == 0 || submitValue <= completedGraphicsSubmitValue)
    {
        return;
    }

    VkSemaphoreWaitInfo waitInfo{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    waitInfo.semaphoreCount = 1;
    waitInfo.pSemaphores    = &semaphores.graphicsTimelineSem;
    waitInfo.pValues        = &submitValue;
    VK_CHECK_RESULT(vkWaitSemaphores(device.getHandle(), &waitInfo, UINT64_MAX));
    completedGraphicsSubmitValue = submitValue;
}

uint32_t RenderContext::getActiveFrameIndex() const
{
    return currentFrameIndex;
}

void RenderContext::submitAndPresent(CommandBuffer& commandBuffer, VkFence fence)
{
    getSwapChainImage().getVkImage().transitionLayout(commandBuffer, VulkanLayout::PRESENT);
    commandBuffer.endRecord();

    auto           queue         = device.getQueueByFlag(VK_QUEUE_GRAPHICS_BIT, 0);
    const uint64_t submitValue   = nextGraphicsSubmitValue++;
    auto&          frameResource = *frameResources[currentFrameIndex];

    VkSubmitInfo                  submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    VkPipelineStageFlags          waitStages[]   = {VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};
    VkSemaphore                   waitSems[]     = {frameResource.presentFinishedSem};
    uint64_t                      waitValues[]   = {0};
    VkSemaphore                   signalSems[]   = {frameResource.renderFinishedSem, semaphores.graphicsTimelineSem};
    uint64_t                      signalValues[] = {0, submitValue};
    VkTimelineSemaphoreSubmitInfo timelineSubmitInfo{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    timelineSubmitInfo.waitSemaphoreValueCount   = 1;
    timelineSubmitInfo.pWaitSemaphoreValues      = waitValues;
    timelineSubmitInfo.signalSemaphoreValueCount = 2;
    timelineSubmitInfo.pSignalSemaphoreValues    = signalValues;
    submitInfo.pNext                             = &timelineSubmitInfo;

    submitInfo.waitSemaphoreCount = 1;
    submitInfo.pWaitSemaphores    = waitSems;
    submitInfo.pWaitDstStageMask  = waitStages;

    submitInfo.signalSemaphoreCount = 2;
    submitInfo.pSignalSemaphores    = signalSems;

    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers    = commandBuffer.getHandlePointer();

    queue.submit({submitInfo}, fence);
    frameResource.graphicsSubmitValue = submitValue;
    if (!virtualViewportSubmitValues.empty())
    {
        virtualViewportSubmitValues[getCurrentVirtualViewportImageIndex()] = submitValue;
    }
    device.getResourceCache().retireReleasedPooledSgImages(submitValue);

    if (swapchain)
    {
        VkSwapchainKHR vk_swapchain = swapchain->getHandle();

        VkPresentInfoKHR present_info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};

        present_info.waitSemaphoreCount = 1;
        present_info.pWaitSemaphores    = &frameResource.renderFinishedSem;
        present_info.swapchainCount     = 1;
        present_info.pSwapchains        = &vk_swapchain;
        present_info.pImageIndices      = &swapchainImageIndex;

        if (queue.present(present_info) == VK_ERROR_OUT_OF_DATE_KHR)
        {
            handleSurfaceChanges();
        }

        frameActive = false;
    }
    resolveTimestampProfile(currentFrameIndex);
    vkGetSemaphoreCounterValue(device.getHandle(), semaphores.graphicsTimelineSem, &completedGraphicsSubmitValue);
    device.getResourceCache().trimPooledSgImages(completedGraphicsSubmitValue);
    currentFrameIndex = (currentFrameIndex + 1) % static_cast<uint32_t>(frameResources.size());
}

void RenderContext::submit(CommandBuffer& commandBuffer, bool waiteFence, VkQueueFlagBits queueFlags)
{
    commandBuffer.endRecord();
    auto queue = device.getQueueByFlag(queueFlags, 0);

    VkSubmitInfo         submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    VkPipelineStageFlags waitStages[] = {VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};

    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers    = commandBuffer.getHandlePointer();

    VkFence fence = VK_NULL_HANDLE;
    if (waiteFence)
    {
        VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        vkCreateFence(device.getHandle(), &fenceInfo, nullptr, &fence);
    }

    queue.submit({submitInfo}, fence);
    queue.wait();
    if (waiteFence)
    {
        vkWaitForFences(device.getHandle(), 1, &fence, VK_TRUE, UINT64_MAX);
    }
}

VkExtent2D RenderContext::getViewPortExtent() const
{
    CHECK_RESULT(virtualViewport != nullptr);
    return virtualViewport->getExtent();
}

VkExtent3D RenderContext::getViewPortExtent3D() const
{
    VkExtent3D extent{getViewPortExtent().width, getViewPortExtent().height, 1};
    return extent;
}

VkExtent2D RenderContext::getSwapChainExtent() const
{
    return surfaceExtent;
}
uint32_t RenderContext::getSwapChainImageCount() const
{
    return swapchain->getImageCount();
}

void RenderContext::setActiveFrameIdx(int idx)
{
    currentFrameIndex = idx;
}

bool RenderContext::isPrepared() const
{
    return prepared;
}

PipelineState& RenderContext::getPipelineState()
{
    return currentRecordingState().pipelineState;
}

SgImage& RenderContext::getCurHwtexture()
{
    return virtualViewport->getImage(currentFrameIndex);
}
SgImage& RenderContext::getSwapChainImage()
{
    return hwTextures[swapchainImageIndex];
}

// RenderContext & RenderContext::bindBuffer(uint32_t setId, const Buffer& buffer, VkDeviceSize offset, VkDeviceSize range,
//                                uint32_t binding, uint32_t array_element)
// {
//     resourceSets[setId].bindBuffer(buffer, offset, range, binding, array_element);
//     return *this;
// }

RenderContext& RenderContext::bindBuffer(RecordingState& state, uint32_t binding, const Buffer& buffer, VkDeviceSize offset, VkDeviceSize range, uint32_t setId, uint32_t array_element)
{
    if (range == 0) range = buffer.getSize();
    if (setId == -1)
        setId = static_cast<uint32_t>(DescriptorSetPoints::UNIFORM);
    state.resourceSetsDirty |= state.resourceSets[setId].bindBuffer(buffer, offset, range, binding, array_element);
    return *this;
}

RenderContext& RenderContext::bindImageSampler(RecordingState& state, uint32_t binding, const ImageView& view, const Sampler& sampler, uint32_t setId, uint32_t array_element)
{
    if (setId == -1)
        setId = static_cast<uint32_t>(DescriptorSetPoints::SAMPLER);
    // LOGI("RenderContext::bindImageSampler set={} binding={} arrayElement={} imageViewObj={} vkImageView={} sampler={}",
    //      setId,
    //      binding,
    //      array_element,
    //      reinterpret_cast<const void*>(&view),
    //      reinterpret_cast<const void*>(view.getHandle()),
    //      reinterpret_cast<const void*>(&sampler));
    state.resourceSetsDirty |= state.resourceSets[setId].bindImage(view, sampler, binding, array_element);
    return *this;
}

RenderContext& RenderContext::bindImage(RecordingState& state, uint32_t binding, const ImageView& view, uint32_t setId, uint32_t array_element)
{
    if (setId == -1)
        setId = static_cast<uint32_t>(DescriptorSetPoints::INPUT);
    state.resourceSetsDirty |= state.resourceSets[setId].bindInput(view, binding, array_element);
    return *this;
}
RenderContext& RenderContext::bindSampler(RecordingState& state, uint32_t binding, const Sampler& sampler, uint32_t setId, uint32_t array_element)
{
    if (setId == -1)
        setId = static_cast<uint32_t>(DescriptorSetPoints::SAMPLER);
    state.resourceSetsDirty |= state.resourceSets[setId].bindSampler(sampler, binding, array_element);
    return *this;
}

RenderContext& RenderContext::bindAcceleration(RecordingState& state, uint32_t binding, const Accel& acceleration, uint32_t setId, uint32_t array_element)
{
    if (setId == -1)
    {
        setId = static_cast<uint32_t>(DescriptorSetPoints::ACCELERATION);
    }
    state.resourceSetsDirty |= state.resourceSets[setId].bindAccel(acceleration, binding, array_element);
    return *this;
}

// RenderContext& RenderContext::bindMaterial(const Material& material) {
//     const uint32_t setId = static_cast<uint32_t>(DescriptorSetPoints::SAMPLER);
//     if (!pipelineState.getPipelineLayout().hasLayout(setId))
//         return *this;
//     auto& descriptorLayout = pipelineState.getPipelineLayout().getDescriptorLayout(setId);
//
//     for (auto& texture : material.textures) {
//         if (descriptorLayout.hasLayoutBinding(texture.first)) {
//             auto& binding = descriptorLayout.getLayoutBindingInfo(texture.first);
//             bindImageSampler(binding.binding, texture.second.image->getVkImageView(), texture.second.getSampler(), setId, 0);
//         }
//     }
//     return *this;
// }
RenderContext& RenderContext::bindView(const View& view)
{
    //materials and textures
    // auto             materials  = view.GetMMaterials();
    // BufferAllocation allocation = allocateBuffer(sizeof(GltfMaterial) * materials.size(), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    // allocation.buffer->uploadData(materials.data(), allocation.size, allocation.offset);
    // bindBuffer(2, *allocation.buffer, allocation.offset);
    //
    // const auto& textures = view.GetMTextures();
    // for (uint32_t i = 0; i < textures.size(); i++) {
    //     bindImageSampler(0, textures[i]->getImage().getVkImageView(), textures[i]->getSampler(), 1, i);
    // }
    return *this;
}

RenderContext& RenderContext::bindPrimitiveGeom(CommandBuffer& commandBuffer, const Primitive& primitive)
{
    auto&            pipelineState = currentRecordingState().pipelineState;
    VertexInputState vertexInputState;
    uint32_t         maxLoaction = 0;

    for (const auto& inputResource : pipelineState.getPipelineLayout().getShaderResources(ShaderResourceType::Input,
                                                                                          VK_SHADER_STAGE_VERTEX_BIT))
    {
        auto inputResourceName = inputResource.name;
        //resource name in shader is in_XXX,so we need to remove the prefix
        auto splitPos = inputResourceName.find("in_");
        if (splitPos != std::string::npos)
        {
            inputResourceName = inputResourceName.substr(splitPos + 3);
        }

        VertexAttribute attribute{};
        if (!primitive.getVertexAttribute(inputResourceName, &attribute))
        {
            if (inputResourceName != "primitive_id")
                LOGW("Primitive does not have vertex buffer for input resource {}", inputResourceName);
            continue;
        }
        VkVertexInputAttributeDescription vertex_attribute{};
        vertex_attribute.binding  = inputResource.location;
        vertex_attribute.format   = attribute.format;
        vertex_attribute.location = inputResource.location;
        vertex_attribute.offset   = attribute.offset;

        vertexInputState.attributes.push_back(vertex_attribute);

        VkVertexInputBindingDescription vertex_binding{};
        vertex_binding.binding = inputResource.location;
        vertex_binding.stride  = attribute.stride;

        vertexInputState.bindings.push_back(vertex_binding);

        if (primitive.hasVertexBuffer(inputResourceName))
        {
            std::vector<const Buffer*> buffers = {&primitive.getVertexBuffer(inputResourceName)};
            commandBuffer.bindVertexBuffer(inputResource.location, buffers, {0});
            maxLoaction = std::max(maxLoaction, inputResource.location);
        }
    }
    if (primitive.hasIndexBuffer())
        commandBuffer.bindIndicesBuffer(primitive.getIndexBuffer(), 0, primitive.getIndexType());
    InputAssemblyState inputAssemblyState = pipelineState.getInputAssemblyState();
    inputAssemblyState.topology           = GetVkPrimitiveTopology(primitive.primitiveType);

    // vertexInputState.attributes.push_back({.location = maxLoaction + 1, .binding = maxLoaction + 1, .format = VK_FORMAT_R32_UINT, .offset = 0});
    //  vertexInputState.bindings.push_back({.binding = maxLoaction + 1, .stride = sizeof(uint32_t), .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE});

    pipelineState.setVertexInputState(vertexInputState).setInputAssemblyState(inputAssemblyState);

    //  bindPushConstants(primitive);
    // bindBuffer(static_cast<uint32_t>(UniformBindingPoints::PRIM_INFO), primitive.getUniformBuffer(), 0, sizeof(PerPrimitiveUniform));
    return *this;
    // return bindMaterial(primitive.material);
}

RenderContext& RenderContext::bindScene(CommandBuffer& commandBuffer, const Scene& scene)
{
    auto&            pipelineState = currentRecordingState().pipelineState;
    VertexInputState vertexInputState;
    uint32_t         maxLoaction = 0;
    for (const auto& inputResource : pipelineState.getPipelineLayout().getShaderResources(ShaderResourceType::Input,
                                                                                          VK_SHADER_STAGE_VERTEX_BIT))
    {
        auto inputResourceName = inputResource.name;
        //resource name in shader is in_XXX,so we need to remove the prefix
        auto splitPos = inputResourceName.find("in_");
        if (splitPos != std::string::npos)
        {
            inputResourceName = inputResourceName.substr(splitPos + 3);
        }

        VertexAttribute attribute{};
        if (!scene.getVertexAttribute(inputResourceName, &attribute))
        {
            if (inputResourceName != "primitive_id")
                LOGW("Primitive does not have vertex buffer for input resource {}", inputResourceName);
            continue;
        }
        VkVertexInputAttributeDescription vertex_attribute{};
        vertex_attribute.binding  = inputResource.location;
        vertex_attribute.format   = attribute.format;
        vertex_attribute.location = inputResource.location;
        vertex_attribute.offset   = attribute.offset;

        vertexInputState.attributes.push_back(vertex_attribute);

        VkVertexInputBindingDescription vertex_binding{};
        vertex_binding.binding = inputResource.location;
        vertex_binding.stride  = attribute.stride;

        vertexInputState.bindings.push_back(vertex_binding);

        if (scene.hasVertexBuffer(inputResourceName))
        {
            std::vector<const Buffer*> buffers = {&scene.getVertexBuffer(inputResourceName)};
            commandBuffer.bindVertexBuffer(inputResource.location, buffers, {0});
            maxLoaction = std::max(maxLoaction, inputResource.location);
        }
    }

    if (scene.usePrimitiveIdBuffer())
    {
        vertexInputState.attributes.push_back({.location = maxLoaction + 1, .binding = maxLoaction + 1, .format = VK_FORMAT_R32_UINT, .offset = 0});
        vertexInputState.bindings.push_back({.binding = maxLoaction + 1, .stride = sizeof(uint32_t), .inputRate = scene.getMergeDrawCall() ? VK_VERTEX_INPUT_RATE_VERTEX : VK_VERTEX_INPUT_RATE_INSTANCE});
        std::vector<const Buffer*> buffers = {&scene.getPrimitiveIdBuffer()};
        commandBuffer.bindVertexBuffer(maxLoaction + 1, buffers, {0});
    }

    commandBuffer.bindIndicesBuffer(scene.getIndexBuffer(), 0, scene.getIndexType());

    pipelineState.setVertexInputState(vertexInputState);

    bindBuffer(currentRecordingState(), static_cast<uint32_t>(UniformBindingPoints::PRIM_INFO), scene.getUniformBuffer(), 0, scene.getUniformBuffer().getSize());
    return *this;
}
RenderContext& RenderContext::bindPrimitiveShading(CommandBuffer& commandBuffer, const Primitive& primitive)
{
    bindPushConstants(currentRecordingState(), toBytes(primitive.materialIndex));
    return *this;
}

const std::unordered_map<uint32_t, ResourceSet>& RenderContext::getResourceSets() const
{
    return currentRecordingState().resourceSets;
}

VkPipelineBindPoint RenderContext::getPipelineBindPoint() const
{
    return getPipelineBindPoint(currentRecordingState());
}

VkPipelineBindPoint RenderContext::getPipelineBindPoint(const RecordingState& state) const
{
    const auto& pipelineState = state.pipelineState;
    switch (pipelineState.getPipelineType())
    {
        case PIPELINE_TYPE::E_GRAPHICS:
            return VK_PIPELINE_BIND_POINT_GRAPHICS;
        case PIPELINE_TYPE::E_COMPUTE:
            return VK_PIPELINE_BIND_POINT_COMPUTE;
        case PIPELINE_TYPE::E_RAY_TRACING:
            return VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR;
        default:
            LOGE("pipeline bind point not support");
    }
    return VK_PIPELINE_BIND_POINT_GRAPHICS;
}

void RenderContext::flushDescriptorState(RecordingState& recordingState, CommandBuffer& commandBuffer, VkPipelineBindPoint pipeline_bind_point)
{
    auto& pipelineState  = recordingState.pipelineState;
    auto& pipelineLayout = pipelineState.getPipelineLayout();

    std::unordered_set<uint32_t> update_descriptor_sets;

    for (auto& set_it : pipelineLayout.getShaderSets())
    {
        uint32_t descriptor_set_id = set_it.first;

        auto descriptor_set_layout_it = recordingState.descriptorSetLayoutBindingState.find(descriptor_set_id);

        if (descriptor_set_layout_it != recordingState.descriptorSetLayoutBindingState.end())
        {
            if (descriptor_set_layout_it->second->getHandle() != pipelineLayout.getDescriptorLayout(descriptor_set_id).getHandle())
            {
                update_descriptor_sets.emplace(descriptor_set_id);
            }
        }
    }

    for (auto set_it = recordingState.descriptorSetLayoutBindingState.begin(); set_it != recordingState.descriptorSetLayoutBindingState.end();)
    {
        if (!pipelineLayout.hasLayout(set_it->first))
        {
            set_it = recordingState.descriptorSetLayoutBindingState.erase(set_it);
        }
        else
        {
            ++set_it;
        }
    }

    //Two case wee need to update descriptor sets
    //1. descriptor set layout has been changed
    //2. resourceSets is dirty
    if (recordingState.resourceSetsDirty || !update_descriptor_sets.empty())
    {

        recordingState.resourceSetsDirty = false;

        for (auto& resourceSetIt : recordingState.resourceSets)
        {

            //setId -> pair(binding,arrayElement)
            BindingMap<VkDescriptorBufferInfo>                       bufferInfos;
            BindingMap<VkDescriptorImageInfo>                        imageInfos;
            BindingMap<VkWriteDescriptorSetAccelerationStructureKHR> accelerationInfos;

            std::vector<uint32_t> dynamic_offsets;

            auto  descriptorSetID = resourceSetIt.first;
            auto& resourceSet     = resourceSetIt.second;

            if (!resourceSet.isDirty() && !update_descriptor_sets.contains(descriptorSetID))
                continue;

            resourceSet.clearDirty();

            if (!pipelineState.getPipelineLayout().hasLayout(descriptorSetID))
                continue;

            auto& descriptorSetLayout                                       = pipelineLayout.getDescriptorLayout(descriptorSetID);
            recordingState.descriptorSetLayoutBindingState[descriptorSetID] = &descriptorSetLayout;

            for (auto& bindingIt : resourceSet.getResourceBindings())
            {
                auto  bindingIndex     = bindingIt.first;
                auto& bindingResources = bindingIt.second;

                for (auto& elementIt : bindingResources)
                {
                    auto  arrayElement = elementIt.first;
                    auto& resourceInfo = elementIt.second;

                    auto& buffer    = resourceInfo.buffer;
                    auto& sampler   = resourceInfo.sampler;
                    auto& imageView = resourceInfo.image_view;
                    auto& accel     = resourceInfo.accel;

                    if (!descriptorSetLayout.hasLayoutBinding(bindingIndex) || descriptorSetLayout.getLayoutBindingInfo(bindingIndex).descriptorCount <= arrayElement)
                        continue;
                    auto& bindingInfo = descriptorSetLayout.getLayoutBindingInfo(bindingIndex);

                    if (buffer != nullptr)
                    {
                        if ((bindingInfo.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER ||
                             bindingInfo.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC) &&
                            (buffer->getUsageFlags() & VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT) == 0)
                        {
                            LOGE("Descriptor set {} binding {} expects uniform buffer, but buffer usage is 0x{:x}",
                                 descriptorSetID,
                                 bindingIndex,
                                 static_cast<uint32_t>(buffer->getUsageFlags()));
                        }

                        VkDescriptorBufferInfo bufferInfo{
                            .buffer = buffer->getHandle(), .offset = resourceInfo.offset, .range = resourceInfo.range};

                        bufferInfos[bindingIndex][arrayElement] = bufferInfo;
                    }

                    if (imageView != nullptr || sampler != nullptr)
                    {
                        VkDescriptorImageInfo imageInfo{
                            .imageLayout = resourceInfo.layout,
                        };

                        if (imageView)
                        {
                            imageInfo.imageView = imageView->getHandle();
                        }
                        if (sampler)
                            imageInfo.sampler = sampler->getHandle();

                        if (imageView != nullptr)
                        {
                            // Add image layout info based on descriptor type
                            switch (bindingInfo.descriptorType)
                            {
                                case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
                                    imageInfo.imageLayout = resourceInfo.layout;
                                    break;
                                case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
                                    if (isDepthOrStencilFormat(imageView->getFormat()))
                                    {
                                        imageInfo.imageLayout = resourceInfo.layout;
                                    }
                                    else
                                    {
                                        imageInfo.imageLayout = resourceInfo.layout;
                                    }
                                    break;
                                case VK_DESCRIPTOR_TYPE_SAMPLER:
                                    // imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                                    break;
                                case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
                                    imageInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
                                    break;

                                default:
                                    continue;
                            }
                        }
                        imageInfos[bindingIndex][arrayElement] = imageInfo;
                    }

                    if (accel != nullptr)
                    {
                        VkWriteDescriptorSetAccelerationStructureKHR accelInfo{
                            .sType                      = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
                            .accelerationStructureCount = 1,
                            .pAccelerationStructures    = &accel->accel};
                        accelerationInfos[bindingIndex][arrayElement] = accelInfo;
                    }
                }
            }
            auto& descriptorPool = device.getResourceCache().requestDescriptorPool(descriptorSetLayout);
            auto& descriptorSet  = device.getResourceCache().requestDescriptorSet(
                descriptorSetLayout, descriptorPool, bufferInfos, imageInfos, accelerationInfos);
            descriptorSet.update({});
            commandBuffer.bindDescriptorSets(pipeline_bind_point, pipelineLayout.getHandle(), descriptorSetID, {&descriptorSet}, dynamic_offsets);
        }
    }
}

void RenderContext::flushPipelineState(RecordingState& state, CommandBuffer& commandBuffer)
{
    auto& pipelineState = state.pipelineState;
    if (pipelineState.isDirty())
    {
        commandBuffer.bindPipeline(device.getResourceCache().requestPipeline(pipelineState),
                                   getPipelineBindPoint(state));
        pipelineState.clearDirty();
    }
}

void RenderContext::flushAndDrawIndexed(CommandBuffer& commandBuffer, uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, uint32_t vertexOffset, uint32_t firstInstance)
{
    flush(commandBuffer);
    commandBuffer.drawIndexed(indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
}

void RenderContext::flushAndDraw(CommandBuffer& commandBuffer, uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance)
{
    flush(commandBuffer);
    commandBuffer.draw(vertexCount, instanceCount, firstVertex, firstInstance);
}

void RenderContext::traceRay(RecordingState& state, CommandBuffer& commandBuffer, VkExtent3D dims)
{
    CHECK_RESULT((state.pipelineState.getPipelineType() == PIPELINE_TYPE::E_RAY_TRACING));
    if (dims.width == 0 || dims.height == 0 || dims.depth == 0)
    {
        dims = {getViewPortExtent().width, getViewPortExtent().height, 1};
    }
    flush(state, commandBuffer);
    auto& pipeline           = device.getResourceCache().requestPipeline(state.pipelineState);
    auto& sbtWarpper         = pipeline.getSbtWarpper();
    auto& shaderBindingTable = sbtWarpper.getRegions();
    vkCmdTraceRaysKHR(commandBuffer.getHandle(), &shaderBindingTable[0], &shaderBindingTable[1], &shaderBindingTable[2], &shaderBindingTable[3], dims.width, dims.height, dims.depth);
}

void RenderContext::flushAndDispatch(RecordingState& state, CommandBuffer& commandBuffer, uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ)
{
    flush(state, commandBuffer);
    vkCmdDispatch(commandBuffer.getHandle(), groupCountX, groupCountY, groupCountZ);
}
void RenderContext::flushAndDispatchMesh(CommandBuffer& commandBuffer, uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ)
{
    flush(commandBuffer);
    vkCmdDrawMeshTasksEXT(commandBuffer.getHandle(), groupCountX, groupCountY, groupCountZ);
}
void RenderContext::flushAndDrawMeshTasks(CommandBuffer& commandBuffer, uint groupCountX, uint groupCountY, uint groupCountZ)
{
    flush(commandBuffer);
    vkCmdDrawMeshTasksEXT(commandBuffer.getHandle(), groupCountX, groupCountY, groupCountZ);
}

void RenderContext::beginRenderPass(CommandBuffer& commandBuffer, RenderTarget& renderTarget, const std::vector<SubpassInfo>& subpassInfos)
{
    auto& pipelineState = currentRecordingState().pipelineState;
    auto& renderPass    = device.getResourceCache().requestRenderPass(renderTarget.getAttachments(), subpassInfos);
    auto& framebuffer   = device.getResourceCache().requestFrameBuffer(
        renderTarget, renderPass, renderTarget.getExtent());

    commandBuffer.beginRenderPass(renderPass, framebuffer, renderTarget.getDefaultClearValues(), {});

    ColorBlendState colorBlendState = pipelineState.getColorBlendState();
    colorBlendState.attachments.resize(renderPass.getColorOutputCount(0));
    pipelineState.setColorBlendState(colorBlendState);

    pipelineState.setRenderPass(renderPass);
    pipelineState.setSubpassIndex(0);
}

void RenderContext::nextSubpass(CommandBuffer& commandBuffer)
{
    auto& state         = currentRecordingState();
    auto& pipelineState = state.pipelineState;
    // clearPassResources();
    //   resourceSets.clear();
    state.pushConstants.clear();

    uint32_t subpassIdx = pipelineState.getSubpassIndex();
    pipelineState.setSubpassIndex(subpassIdx + 1);

    ColorBlendState colorBlendState = pipelineState.getColorBlendState();
    colorBlendState.attachments.resize(pipelineState.getRenderPass()->getColorOutputCount(subpassIdx + 1));
    pipelineState.setColorBlendState(colorBlendState);

    vkCmdNextSubpass(commandBuffer.getHandle(), {});
}

void RenderContext::flushPushConstantStage(RecordingState& state, CommandBuffer& commandBuffer)
{
    auto& pipelineState = state.pipelineState;
    // commandBuffer
    if (state.pushConstants.empty())
        return;

    auto& pipelineLayout    = pipelineState.getPipelineLayout();
    auto  pushConstantRange = pipelineLayout.getPushConstantRangeStage(state.pushConstants.size());

    if (pushConstantRange == 0)
    {
        pushConstantRange = pipelineLayout.getPushConstantRangeStage(state.pushConstants.size());
        LOGE("Push Constant Size is too large,device support {},but current size is {}", maxPushConstantSize, state.pushConstants.size());
    }
    vkCmdPushConstants(commandBuffer.getHandle(), pipelineLayout.getHandle(), pushConstantRange, 0, state.pushConstants.size(), state.pushConstants.data());
    state.pushConstants.clear();
}

void RenderContext::flush(CommandBuffer& commandBuffer)
{
    flush(currentRecordingState(), commandBuffer);
}

void RenderContext::flush(RecordingState& state, CommandBuffer& commandBuffer)
{
    flushPipelineState(state, commandBuffer);
    flushDescriptorState(state, commandBuffer, getPipelineBindPoint(state));
    flushPushConstantStage(state, commandBuffer);
}

void RenderContext::endRenderPass(CommandBuffer& commandBuffer, RenderTarget& renderTarget)
{
    auto& pipelineState = currentRecordingState().pipelineState;
    commandBuffer.endPass();
    // resourceSets.clear();

    // auto& finalLayouts = pipelineState.getRenderPass()->getAttachmentFinalLayouts();
    // for (uint32_t i = 0; i < finalLayouts.size(); i++) {
    //     renderTarget.getImage(i).setLayout(finalLayouts[i]);
    // }

    pipelineState.reset();
}
void RenderContext::resetViewport(CommandBuffer& commandBuffer)
{
    commandBuffer.setViewport(0, {vkCommon::initializers::viewport(float(getViewPortExtent().width), float(getViewPortExtent().height), 0.0f, 1.0f, flipViewport)});
    commandBuffer.setScissor(0, {vkCommon::initializers::rect2D(float(getViewPortExtent().width), float(getViewPortExtent().height), 0, 0)});
}

void RenderContext::clearPassResources(RecordingState& state)
{
    state.resourceSets.clear();
    state.pushConstants.clear();
    state.pipelineState.reset();
}
RenderContext& RenderContext::bindPushConstants(RecordingState& state, const std::vector<uint8_t>& pushConstants)
{
    auto size = pushConstants.size() + state.pushConstants.size();
    if (size > maxPushConstantSize)
    {
        LOGE("Push Constant Size is too large,device support {},but current size is {}", maxPushConstantSize, size);
    }
    state.pushConstants.insert(state.pushConstants.end(), pushConstants.begin(), pushConstants.end());
    return *this;
}
RenderContext& RenderContext::bindShaders(RecordingState& state, const ShaderPipelineKey& shaderKeys)
{
    auto& pipelineState  = state.pipelineState;
    auto& pipelineLayout = device.getResourceCache().requestPipelineLayout(shaderKeys);
    pipelineState.setPipelineLayout(pipelineLayout);
    return *this;
}

BufferAllocation RenderContext::allocateBuffer(VkDeviceSize allocateSize, VkBufferUsageFlags usage)
{
    auto& frameResource = frameResources[currentFrameIndex];
    // assert(frameResource.bufferPools.contains(usage), "Buffer usage not contained");
    return frameResource->bufferPools.at(usage)->AllocateBufferBlock(allocateSize);
}

CommandBuffer& RenderContext::getGraphicCommandBuffer()
{
    return *frameResources[currentFrameIndex]->graphicCommandBuffer;
}

CommandBuffer& RenderContext::getComputeCommandBuffer()
{
    return *frameResources[currentFrameIndex]->graphicCommandBuffer;
}

CommandBuffer& RenderContext::allocateSecondaryCommandBuffer(VkQueueFlags queueFlags)
{
    auto& frameResource     = *frameResources[currentFrameIndex];
    auto& commandBuffers    = frameResource.secondaryCommandBuffers[queueFlags];
    auto& nextCommandBuffer = frameResource.nextSecondaryCommandBuffer[queueFlags];

    if (nextCommandBuffer == commandBuffers.size())
    {
        commandBuffers.emplace_back(std::make_unique<CommandBuffer>(
            frameResource.commandPools.at(queueFlags)->allocateCommandBuffer(VK_COMMAND_BUFFER_LEVEL_SECONDARY, false, queueFlags)));
    }

    return *commandBuffers[nextCommandBuffer++];
}

CommandRecorder RenderContext::createRecorder(CommandBuffer& commandBuffer)
{
    return CommandRecorder(*this, commandBuffer);
}

Device& RenderContext::getDevice()
{
    return device;
}

void RenderContext::handleSurfaceChanges()
{
    VkSurfaceCapabilitiesKHR surface_properties;
    VK_CHECK_RESULT(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device.getPhysicalDevice(),
                                                              swapchain->getSurface(),
                                                              &surface_properties))

    // if (surfaceExtent.width != surface_properties.currentExtent.width || surfaceExtent.height != surface_properties.currentExtent.height) {
    if (!IsValidSurfaceExtent(surface_properties.currentExtent))
    {
        LOGW("Skip swapchain recreation for invalid surface extent {}x{}",
             surface_properties.currentExtent.width,
             surface_properties.currentExtent.height);
        return;
    }

    if (surfaceExtent.width == surface_properties.currentExtent.width &&
        surfaceExtent.height == surface_properties.currentExtent.height)
    {
        return;
    }

    device.waitIdle();
    surfaceExtent = surface_properties.currentExtent;
    recrateSwapChain(surfaceExtent);
    //  }
}

void RenderContext::recrateSwapChain(VkExtent2D extent)
{
    if (!IsValidSurfaceExtent(extent))
    {
        LOGW("Skip swapchain recreation for invalid requested extent {}x{}", extent.width, extent.height);
        return;
    }

    device.getResourceCache().clearFrameBuffers();
    //device.getResourceCache().clearSgImages();

    hwTextures.clear();

    auto surface = swapchain->getSurface();
    swapchain    = nullptr;
    swapchain    = std::make_unique<SwapChain>(device, surface, extent);

    if (swapchain)
    {
        surfaceExtent = swapchain->getExtent();

        VkExtent3D extent3d{surfaceExtent.width, surfaceExtent.height, 1};

        for (auto& image_handle : swapchain->getImages())
        {
            auto swapChainImage = Image(device, image_handle, extent3d, swapchain->getImageFormat(), swapchain->getUseage());
            hwTextures.emplace_back(device, image_handle, extent3d, swapchain->getImageFormat(), swapchain->getUseage());
        }
    }
}

bool RenderContext::resizeViewport(VkExtent2D extent)
{
    if (extent.width == 0 || extent.height == 0)
    {
        return false;
    }

    if (virtualViewport && virtualViewport->getExtent().width == extent.width && virtualViewport->getExtent().height == extent.height)
    {
        return false;
    }

    device.waitIdle();
    device.getResourceCache().clearFrameBuffers();
    if (!virtualViewport)
    {
        virtualViewport = std::make_unique<VirtualViewport>(device, extent, 1);
    }
    else
    {
        virtualViewport->resize(device, extent, 1);
    }
    resizeVirtualViewportSubmitValues();
    return true;
}

void RenderContext::copyBuffer(const Buffer& src, Buffer& dst)
{
    auto         commandBuffer = device.createCommandBuffer(VK_COMMAND_BUFFER_LEVEL_PRIMARY, true);
    VkBufferCopy copy_region   = {};
    copy_region.size           = src.getSize();
    vkCmdCopyBuffer(commandBuffer.getHandle(), src.getHandle(), dst.getHandle(), 1, &copy_region);
    submit(commandBuffer);
}
void RenderContext::setFlipViewport(bool flip)
{
    flipViewport = flip;
}
bool RenderContext::getFlipViewport() const
{
    return flipViewport;
}

bool RenderContext::isTimestampProfilingSupported() const
{
    return timestampProfilingSupported;
}

int RenderContext::beginPassTimestamp(CommandBuffer& commandBuffer, const std::string& name, RenderPassType type)
{
    if (!timestampProfilingSupported)
    {
        return -1;
    }

    auto& frameResource = *frameResources[currentFrameIndex];
    if (frameResource.nextTimestampQuery + 1 >= FrameResource::MAX_TIMESTAMP_QUERIES)
    {
        return -1;
    }

    const uint32_t beginQuery = frameResource.nextTimestampQuery++;
    const uint32_t endQuery   = frameResource.nextTimestampQuery++;
    frameResource.pendingTimestampSamples.push_back(FrameResource::TimestampSample{
        .name       = name,
        .type       = type,
        .beginQuery = beginQuery,
        .endQuery   = endQuery,
    });
    commandBuffer.writeTimestamp(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, frameResource.timestampQueryPool, beginQuery);
    return static_cast<int>(frameResource.pendingTimestampSamples.size() - 1);
}

void RenderContext::endPassTimestamp(CommandBuffer& commandBuffer, int sampleIndex)
{
    if (!timestampProfilingSupported || sampleIndex < 0)
    {
        return;
    }

    auto& frameResource = *frameResources[currentFrameIndex];
    if (sampleIndex >= static_cast<int>(frameResource.pendingTimestampSamples.size()))
    {
        return;
    }

    commandBuffer.writeTimestamp(
        VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
        frameResource.timestampQueryPool,
        frameResource.pendingTimestampSamples[sampleIndex].endQuery);
}

const FrameResource::TimestampProfile& RenderContext::getResolvedTimestampProfile() const
{
    return frameResources[currentFrameIndex]->resolvedTimestampProfile;
}

void RenderContext::resolveTimestampProfile(uint32_t frameIndex)
{
    auto& frameResource = *frameResources[frameIndex];
    frameResource.resolvedTimestampProfile.samples.clear();
    frameResource.resolvedTimestampProfile.totalGpuMs = 0.0;
    frameResource.resolvedTimestampProfile.supported  = timestampProfilingSupported;

    if (!timestampProfilingSupported || frameResource.pendingTimestampSamples.empty())
    {
        return;
    }

    std::vector<uint64_t> timestamps(frameResource.nextTimestampQuery, 0);
    VkResult              result = vkGetQueryPoolResults(
        device.getHandle(),
        frameResource.timestampQueryPool,
        0,
        frameResource.nextTimestampQuery,
        sizeof(uint64_t) * timestamps.size(),
        timestamps.data(),
        sizeof(uint64_t),
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);

    if (result != VK_SUCCESS)
    {
        return;
    }

    for (const auto& sample : frameResource.pendingTimestampSamples)
    {
        if (sample.beginQuery >= timestamps.size() || sample.endQuery >= timestamps.size())
        {
            continue;
        }

        const uint64_t beginTick = timestamps[sample.beginQuery];
        const uint64_t endTick   = timestamps[sample.endQuery];
        if (endTick < beginTick)
        {
            continue;
        }

        const double gpuMs = static_cast<double>(endTick - beginTick) * static_cast<double>(timestampPeriod) / 1000000.0;
        frameResource.resolvedTimestampProfile.samples.push_back(FrameResource::TimestampSample{
            .name       = sample.name,
            .type       = sample.type,
            .beginQuery = sample.beginQuery,
            .endQuery   = sample.endQuery,
            .gpuMs      = gpuMs,
        });
        frameResource.resolvedTimestampProfile.totalGpuMs += gpuMs;
    }
}
