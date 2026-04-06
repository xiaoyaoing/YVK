#pragma once

#include "Vulkan.h"
#include "Shader/Shader.h"
#include "RenderContext.h"

class Buffer;
class ImageView;
class Sampler;
class CommandBuffer;
class PipelineState;

class CommandRecorder {
public:
    CommandRecorder(RenderContext& context, CommandBuffer& commandBuffer);
    RenderContext::RecordingState& getRecordingState();
    const RenderContext::RecordingState& getRecordingState() const;

    PipelineState& getPipelineState();

    CommandRecorder& bindBuffer(uint32_t binding, const Buffer& buffer, VkDeviceSize offset = 0, VkDeviceSize range = 0, uint32_t setId = -1, uint32_t arrayElement = 0);
    CommandRecorder& bindImageSampler(uint32_t binding, const ImageView& view, const Sampler& sampler, uint32_t setId = -1, uint32_t arrayElement = 0);
    CommandRecorder& bindImage(uint32_t binding, const ImageView& view, uint32_t setId = -1, uint32_t arrayElement = 0);
    CommandRecorder& bindSampler(uint32_t binding, const Sampler& sampler, uint32_t setId = -1, uint32_t arrayElement = 0);

    template<typename T>
    CommandRecorder& bindPushConstants(const T& pushConstants) {
        context.bindPushConstants(recordingState, toBytes(pushConstants));
        return *this;
    }

    CommandRecorder& bindShaders(const ShaderPipelineKey& shaderKey);
    void traceRay(VkExtent3D dims);
    void dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ);

private:
    RenderContext::RecordingState recordingState{};
    RenderContext& context;
    CommandBuffer& commandBuffer;
};
