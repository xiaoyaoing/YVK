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

CommandBuffer& CommandRecorder::getCommandBuffer() {
    return commandBuffer;
}

const CommandBuffer& CommandRecorder::getCommandBuffer() const {
    return commandBuffer;
}

PipelineState& CommandRecorder::getPipelineState() {
    return recordingState.pipelineState;
}

CommandRecorder& CommandRecorder::bindBuffer(uint32_t binding, const Buffer& buffer, VkDeviceSize offset, VkDeviceSize range, uint32_t setId, uint32_t arrayElement) {
    context.bindBuffer(recordingState, binding, buffer, offset, range, setId, arrayElement);
    return *this;
}

CommandRecorder& CommandRecorder::bindAcceleration(uint32_t binding, const Accel& acceleration, uint32_t setId, uint32_t arrayElement) {
    context.bindAcceleration(recordingState, binding, acceleration, setId, arrayElement);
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

CommandRecorder& CommandRecorder::bindScene(const Scene& scene) {
    context.bindScene(commandBuffer, scene);
    return *this;
}

CommandRecorder& CommandRecorder::bindPrimitiveGeom(const Primitive& primitive) {
    context.bindPrimitiveGeom(commandBuffer, primitive);
    return *this;
}

CommandRecorder& CommandRecorder::bindPrimitiveShading(const Primitive& primitive) {
    context.bindPrimitiveShading(commandBuffer, primitive);
    return *this;
}

CommandRecorder& CommandRecorder::flushAndDrawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, uint32_t vertexOffset, uint32_t firstInstance) {
    context.flushAndDrawIndexed(commandBuffer, indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
    return *this;
}

CommandRecorder& CommandRecorder::flushAndDraw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance) {
    context.flushAndDraw(commandBuffer, vertexCount, instanceCount, firstVertex, firstInstance);
    return *this;
}

CommandRecorder& CommandRecorder::flushAndDrawMeshTasks(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ) {
    context.flushAndDrawMeshTasks(commandBuffer, groupCountX, groupCountY, groupCountZ);
    return *this;
}

void CommandRecorder::traceRay(VkExtent3D dims) {
    context.traceRay(recordingState, commandBuffer, dims);
}

void CommandRecorder::dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ) {
    context.flushAndDispatch(recordingState, commandBuffer, groupCountX, groupCountY, groupCountZ);
}
