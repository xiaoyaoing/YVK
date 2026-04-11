#pragma once

#include "Core/Vulkan.h"

#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <string>

#if YVK_HAS_AFTERMATH
#include <GFSDK_Aftermath_GpuCrashDump.h>
#endif

class AftermathCrashTracker {
public:
    static AftermathCrashTracker& get();

    void initialize(const std::string& applicationName, const std::string& applicationVersion = {});
    void shutdown();

    bool isEnabled() const { return enabled; }
    void waitForCrashDump(uint32_t timeoutMs);

private:
    AftermathCrashTracker() = default;

#if YVK_HAS_AFTERMATH
    static void GFSDK_AFTERMATH_CALL gpuCrashDumpCallback(const void* pGpuCrashDump, uint32_t gpuCrashDumpSize, void* pUserData);
    static void GFSDK_AFTERMATH_CALL shaderDebugInfoCallback(const void* pShaderDebugInfo, uint32_t shaderDebugInfoSize, void* pUserData);
    static void GFSDK_AFTERMATH_CALL descriptionCallback(PFN_GFSDK_Aftermath_AddGpuCrashDumpDescription addDescription, void* pUserData);

    void onCrashDump(const void* pGpuCrashDump, uint32_t gpuCrashDumpSize);
    void onShaderDebugInfo(const void* pShaderDebugInfo, uint32_t shaderDebugInfoSize);
    void onDescription(PFN_GFSDK_Aftermath_AddGpuCrashDumpDescription addDescription) const;
#endif

    std::filesystem::path makeDumpPath(const char* extension) const;

    std::string applicationName{"Y-VK"};
    std::string applicationVersion{};
    std::filesystem::path dumpDirectory{"aftermath_dumps"};

    std::atomic<bool> enabled{false};
    std::atomic<bool> crashDumpWritten{false};
    mutable std::mutex mutex{};
    std::condition_variable conditionVariable{};
};
