#include "AftermathCrashTracker.h"

#include "Common/DebugUtils.h"

#include <chrono>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <thread>

namespace {
std::string makeTimestamp() {
    using clock = std::chrono::system_clock;
    const auto now = clock::now();
    const auto time = clock::to_time_t(now);
    std::tm localTime{};
#ifdef _WIN32
    localtime_s(&localTime, &time);
#else
    localtime_r(&time, &localTime);
#endif

    std::ostringstream stream;
    stream << std::put_time(&localTime, "%Y%m%d_%H%M%S");
    return stream.str();
}

#if YVK_HAS_AFTERMATH
void writeBinaryFile(const std::filesystem::path& path, const void* data, uint32_t size) {
    std::ofstream file(path, std::ios::binary | std::ios::out);
    file.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
}
#endif
}

AftermathCrashTracker& AftermathCrashTracker::get() {
    static AftermathCrashTracker tracker;
    return tracker;
}

void AftermathCrashTracker::initialize(const std::string& appName, const std::string& appVersion) {
    applicationName = appName.empty() ? "Y-VK" : appName;
    applicationVersion = appVersion;
    crashDumpWritten.store(false);

#if YVK_HAS_AFTERMATH
    std::error_code error;
    std::filesystem::create_directories(dumpDirectory, error);

    const auto result = GFSDK_Aftermath_EnableGpuCrashDumps(
        GFSDK_Aftermath_Version_API,
        GFSDK_Aftermath_GpuCrashDumpWatchedApiFlags_Vulkan,
        GFSDK_Aftermath_GpuCrashDumpFeatureFlags_DeferDebugInfoCallbacks,
        gpuCrashDumpCallback,
        shaderDebugInfoCallback,
        descriptionCallback,
        nullptr,
        this);

    if (result == GFSDK_Aftermath_Result_Success || result == GFSDK_Aftermath_Result_FAIL_AlreadyInitialized) {
        enabled.store(true);
        LOGI("Nsight Aftermath initialized for Vulkan crash dumps");
    } else {
        enabled.store(false);
        LOGW("Nsight Aftermath initialization failed with result={}", static_cast<uint32_t>(result));
    }
#else
    enabled.store(false);
    LOGI("Nsight Aftermath SDK not available in this build");
#endif
}

void AftermathCrashTracker::shutdown() {
#if YVK_HAS_AFTERMATH
    if (enabled.exchange(false)) {
        const auto result = GFSDK_Aftermath_DisableGpuCrashDumps();
        if (result != GFSDK_Aftermath_Result_Success) {
            LOGW("Nsight Aftermath shutdown returned result={}", static_cast<uint32_t>(result));
        }
    }
#else
    enabled.store(false);
#endif
}

void AftermathCrashTracker::waitForCrashDump(uint32_t timeoutMs) {
#if YVK_HAS_AFTERMATH
    if (!enabled.load()) {
        return;
    }

    auto status = GFSDK_Aftermath_CrashDump_Status_Unknown;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        GFSDK_Aftermath_GetCrashDumpStatus(&status);
        if (status == GFSDK_Aftermath_CrashDump_Status_Finished ||
            status == GFSDK_Aftermath_CrashDump_Status_CollectingDataFailed) {
            break;
        }

        std::unique_lock<std::mutex> lock(mutex);
        if (conditionVariable.wait_for(lock, std::chrono::milliseconds(50), [this] { return crashDumpWritten.load(); })) {
            break;
        }
    }
#else
    (void)timeoutMs;
#endif
}

std::filesystem::path AftermathCrashTracker::makeDumpPath(const char* extension) const {
    return dumpDirectory / (applicationName + "_" + makeTimestamp() + extension);
}

#if YVK_HAS_AFTERMATH
void GFSDK_AFTERMATH_CALL AftermathCrashTracker::gpuCrashDumpCallback(const void* pGpuCrashDump, uint32_t gpuCrashDumpSize, void* pUserData) {
    reinterpret_cast<AftermathCrashTracker*>(pUserData)->onCrashDump(pGpuCrashDump, gpuCrashDumpSize);
}

void GFSDK_AFTERMATH_CALL AftermathCrashTracker::shaderDebugInfoCallback(const void* pShaderDebugInfo, uint32_t shaderDebugInfoSize, void* pUserData) {
    reinterpret_cast<AftermathCrashTracker*>(pUserData)->onShaderDebugInfo(pShaderDebugInfo, shaderDebugInfoSize);
}

void GFSDK_AFTERMATH_CALL AftermathCrashTracker::descriptionCallback(PFN_GFSDK_Aftermath_AddGpuCrashDumpDescription addDescription, void* pUserData) {
    reinterpret_cast<AftermathCrashTracker*>(pUserData)->onDescription(addDescription);
}

void AftermathCrashTracker::onCrashDump(const void* pGpuCrashDump, uint32_t gpuCrashDumpSize) {
    const auto path = makeDumpPath(".nv-gpudmp");
    writeBinaryFile(path, pGpuCrashDump, gpuCrashDumpSize);
    LOGE("Nsight Aftermath GPU crash dump written to {}", path.string());

    {
        std::lock_guard<std::mutex> lock(mutex);
        crashDumpWritten.store(true);
    }
    conditionVariable.notify_all();
}

void AftermathCrashTracker::onShaderDebugInfo(const void* pShaderDebugInfo, uint32_t shaderDebugInfoSize) {
    const auto path = makeDumpPath(".nvdbg");
    writeBinaryFile(path, pShaderDebugInfo, shaderDebugInfoSize);
    LOGI("Nsight Aftermath shader debug info written to {}", path.string());
}

void AftermathCrashTracker::onDescription(PFN_GFSDK_Aftermath_AddGpuCrashDumpDescription addDescription) const {
    addDescription(GFSDK_Aftermath_GpuCrashDumpDescriptionKey_ApplicationName, applicationName.c_str());
    if (!applicationVersion.empty()) {
        addDescription(GFSDK_Aftermath_GpuCrashDumpDescriptionKey_ApplicationVersion, applicationVersion.c_str());
    }
}
#endif
