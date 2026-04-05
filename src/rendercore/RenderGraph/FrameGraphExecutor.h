#pragma once

class RenderGraph;
class CommandBuffer;

class FrameGraphExecutor {
public:
    static void execute(RenderGraph& graph, CommandBuffer& commandBuffer);
};

