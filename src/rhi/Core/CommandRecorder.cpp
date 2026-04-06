#include "CommandRecorder.h"

#include "RenderContext.h"

CommandRecorder::CommandRecorder(RenderContext& context, CommandBuffer& commandBuffer)
    : context(context), commandBuffer(commandBuffer) {
}

RenderContext::RecordingState& CommandRecorder::getRecordingState() {
    return recordingState;
}

const RenderContext::RecordingState& CommandRecorder::getRecordingState() const {
    return recordingState;
}

PipelineState& CommandRecorder::getPipelineState() {
    return recordingState.pipelineState;
}

CommandRecorder& CommandRecorder::bindBuffer(uint32_t binding, const Buffer& buffer, VkDeviceSize offset, VkDeviceSize range, uint32_t setId, uint32_t arrayElement) {
    context.bindBuffer(recordingState, binding, buffer, offset, range, setId, arrayElement);
    return *this;
}

CommandRecorder& CommandRecorder::bindImageSampler(uint32_t binding, const ImageView& view, const Sampler& sampler, uint32_t setId, uint32_t arrayElement) {
    context.bindImageSampler(recordingState, binding, view, sampler, setId, arrayElement);
    return *this;
}

CommandRecorder& CommandRecorder::bindImage(uint32_t binding, const ImageView& view, uint32_t setId, uint32_t arrayElement) {
    context.bindImage(recordingState, binding, view, setId, arrayElement);
    return *this;
}

CommandRecorder& CommandRecorder::bindSampler(uint32_t binding, const Sampler& sampler, uint32_t setId, uint32_t arrayElement) {
    context.bindSampler(recordingState, binding, sampler, setId, arrayElement);
    return *this;
}

CommandRecorder& CommandRecorder::bindShaders(const ShaderPipelineKey& shaderKey) {
    context.bindShaders(recordingState, shaderKey);
    return *this;
}

void CommandRecorder::traceRay(VkExtent3D dims) {
    context.traceRay(recordingState, commandBuffer, dims);
}

void CommandRecorder::dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ) {
    context.flushAndDispatch(recordingState, commandBuffer, groupCountX, groupCountY, groupCountZ);
}
