#pragma once

#include "Vulkan.h"
#include "Shader/Shader.h"
#include "RenderContext.h"

class Buffer;
class ImageView;
class Sampler;
class CommandBuffer;
class PipelineState;
class Scene;
class Primitive;
struct Accel;

class CommandRecorder
{
public:
    CommandRecorder(RenderContext& context, CommandBuffer& commandBuffer);
    RenderContext::RecordingState&       getRecordingState();
    const RenderContext::RecordingState& getRecordingState() const;
    CommandBuffer&                       getCommandBuffer();
    const CommandBuffer&                 getCommandBuffer() const;

    PipelineState& getPipelineState();

    CommandRecorder& bindBuffer(uint32_t binding, const Buffer& buffer, VkDeviceSize offset = 0, VkDeviceSize range = 0, uint32_t setId = -1, uint32_t arrayElement = 0);
    CommandRecorder& bindAcceleration(uint32_t binding, const Accel& acceleration, uint32_t setId = -1, uint32_t arrayElement = 0);
    CommandRecorder& bindImageSampler(uint32_t binding, const ImageView& view, const Sampler& sampler, uint32_t setId = -1, uint32_t arrayElement = 0);
    CommandRecorder& bindImage(uint32_t binding, const ImageView& view, uint32_t setId = -1, uint32_t arrayElement = 0);
    CommandRecorder& bindSampler(uint32_t binding, const Sampler& sampler, uint32_t setId = -1, uint32_t arrayElement = 0);

    template<typename T>
    CommandRecorder& bindPushConstants(const T& pushConstants)
    {
        context.bindPushConstants(recordingState, toBytes(pushConstants));
        return *this;
    }

    CommandRecorder& bindShaders(const ShaderPipelineKey& shaderKey);
    CommandRecorder& bindScene(const Scene& scene);
    CommandRecorder& bindPrimitiveGeom(const Primitive& primitive);
    CommandRecorder& bindPrimitiveShading(const Primitive& primitive);
    CommandRecorder& flushAndDrawIndexed(uint32_t indexCount, uint32_t instanceCount = 1, uint32_t firstIndex = 0, uint32_t vertexOffset = 0, uint32_t firstInstance = 0);
    CommandRecorder& flushAndDraw(uint32_t vertexCount, uint32_t instanceCount = 1, uint32_t firstVertex = 0, uint32_t firstInstance = 0);
    CommandRecorder& flushAndDrawMeshTasks(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ);
    void             traceRay(VkExtent3D dims);
    void             dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ);

private:
    RenderContext::RecordingState recordingState{};
    RenderContext&                context;
    CommandBuffer&                commandBuffer;
};
