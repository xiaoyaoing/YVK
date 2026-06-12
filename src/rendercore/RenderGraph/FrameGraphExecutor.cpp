#include "FrameGraphExecutor.h"

#include "RenderGraph.h"
#include "Core/CommandBuffer.h"
#include "Core/CommandRecorder.h"
#include "Core/RenderContext.h"

#include <chrono>
#include <exception>
#include <future>
#include <unordered_set>

namespace
{
    class ScopedRecordingState
    {
    public:
        ScopedRecordingState(RenderContext& context, RenderContext::RecordingState* state)
            : context(context)
        {
            context.pushRecordingState(state);
        }
        ~ScopedRecordingState()
        {
            context.popRecordingState();
        }

    private:
        RenderContext& context;
    };
}// namespace

void FrameGraphExecutor::execute(RenderGraph& graph, CommandBuffer& commandBuffer)
{
    graph.mFrameProfile.samples.clear();
    graph.mFrameProfile.totalCpuMs      = 0.0;
    graph.mFrameProfile.activePassCount = 0;

    graph.compile();

    using Clock                              = std::chrono::high_resolution_clock;
    const auto                    graphStart = graph.mProfilingEnabled ? Clock::now() : Clock::time_point{};
    std::unordered_set<PassNode*> preDevirtualizedPasses;
    auto                          first = graph.mPassNodes.begin();
    while (first != graph.mActivePassNodesEnd)
    {
        const auto pass = *first;
        auto       next = first;
        ++next;
        first++;
        if (graph.mProfilingEnabled)
        {
            graph.mFrameProfile.activePassCount++;
        }

        if (!preDevirtualizedPasses.contains(pass))
        {
            for (const auto& resource : pass->devirtualize)
            {
                resource->devirtualize();
            }
        }
        pass->resolveResourceUsages(graph, commandBuffer);
        const int  gpuSampleIndex = (graph.mProfilingEnabled && g_context) ? g_context->beginPassTimestamp(commandBuffer, pass->getName(), pass->getType()) : -1;
        const auto passStart      = graph.mProfilingEnabled ? Clock::now() : Clock::time_point{};
        const bool canAsyncRecord = false;
        if (canAsyncRecord && g_context)
        {
            CommandBuffer& secondaryCmd = g_context->allocateSecondaryCommandBuffer(commandBuffer.getQueueFlag());
            secondaryCmd.beginRecord(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
            auto asyncRecord = std::async(std::launch::async, [&graph, pass, &secondaryCmd]()
                                          {
                auto recorder = g_context->createRecorder(secondaryCmd);
                ScopedRecordingState scoped(*g_context, &recorder.getRecordingState());
                pass->execute(graph, secondaryCmd, recorder);
                secondaryCmd.endRecord(); });

            if (next != graph.mActivePassNodesEnd)
            {
                PassNode* nextPass = *next;
                if (!preDevirtualizedPasses.contains(nextPass))
                {
                    for (const auto& resource : nextPass->devirtualize)
                    {
                        resource->devirtualize();
                    }
                    preDevirtualizedPasses.insert(nextPass);
                }
            }

            try
            {
                asyncRecord.get();
            }
            catch (const std::exception& e)
            {
                LOGE("Async frame graph recording failed in pass '{}': {}", pass->getName(), e.what());
            }
            catch (...)
            {
                LOGE("Async frame graph recording failed in pass '{}': unknown exception", pass->getName());
            }
            const VkCommandBuffer secondaryHandle = secondaryCmd.getHandle();
            vkCmdExecuteCommands(commandBuffer.getHandle(), 1, &secondaryHandle);
        }
        else
        {
            if (g_context)
            {
                auto                 recorder = g_context->createRecorder(commandBuffer);
                ScopedRecordingState scoped(*g_context, &recorder.getRecordingState());
                pass->execute(graph, commandBuffer, recorder);
            }
            else
            {
                pass->execute(graph, commandBuffer);
            }
        }
        if (graph.mProfilingEnabled && g_context)
        {
            g_context->endPassTimestamp(commandBuffer, gpuSampleIndex);
        }
        if (graph.mProfilingEnabled)
        {
            const auto passEnd = Clock::now();
            const auto passMs  = std::chrono::duration<double, std::milli>(passEnd - passStart).count();
            graph.mFrameProfile.samples.push_back(RenderGraph::PassProfileSample{
                .name  = pass->getName(),
                .type  = pass->getType(),
                .cpuMs = passMs,
            });
        }

        for (const auto& resourceNode : pass->destroy)
        {
            resourceNode->destroy();
        }
    }

    if (graph.mProfilingEnabled)
    {
        graph.mFrameProfile.totalCpuMs = std::chrono::duration<double, std::milli>(Clock::now() - graphStart).count();
    }
}
