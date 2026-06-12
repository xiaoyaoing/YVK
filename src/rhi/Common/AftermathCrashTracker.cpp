#include "AftermathCrashTracker.h"

#include "Common/DebugUtils.h"

#include <chrono>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <thread>
#include <vector>

namespace
{
    std::string makeTimestamp()
    {
        using clock     = std::chrono::system_clock;
        const auto now  = clock::now();
        const auto time = clock::to_time_t(now);
        std::tm    localTime{};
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
    void writeBinaryFile(const std::filesystem::path& path, const void* data, uint32_t size)
    {
        std::ofstream file(path, std::ios::binary | std::ios::out);
        file.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    }

    std::vector<uint8_t> readBinaryFile(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary | std::ios::in);
        if (!file)
        {
            return {};
        }

        file.seekg(0, std::ios::end);
        const auto size = file.tellg();
        if (size <= 0)
        {
            return {};
        }

        std::vector<uint8_t> data(static_cast<size_t>(size));
        file.seekg(0, std::ios::beg);
        file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size));
        return data;
    }

    std::string shaderDebugInfoIdentifierToString(const GFSDK_Aftermath_ShaderDebugInfoIdentifier& identifier)
    {
        std::ostringstream stream;
        stream << std::hex << std::setfill('0')
               << std::setw(16) << identifier.id[0]
               << "_"
               << std::setw(16) << identifier.id[1];
        return stream.str();
    }
#endif
}// namespace

AftermathCrashTracker& AftermathCrashTracker::get()
{
    static AftermathCrashTracker tracker;
    return tracker;
}

void AftermathCrashTracker::initialize(const std::string& appName, const std::string& appVersion)
{
    applicationName    = appName.empty() ? "Y-VK" : appName;
    applicationVersion = appVersion;
    crashDumpWritten.store(false);

#if YVK_HAS_AFTERMATH
    std::error_code error;
    std::filesystem::create_directories(dumpDirectory, error);

    const auto result = GFSDK_Aftermath_EnableGpuCrashDumps(
        GFSDK_Aftermath_Version_API,
        GFSDK_Aftermath_GpuCrashDumpWatchedApiFlags_Vulkan,
        GFSDK_Aftermath_GpuCrashDumpFeatureFlags_Default,
        gpuCrashDumpCallback,
        shaderDebugInfoCallback,
        descriptionCallback,
        nullptr,
        this);

    if (result == GFSDK_Aftermath_Result_Success || result == GFSDK_Aftermath_Result_FAIL_AlreadyInitialized)
    {
        enabled.store(true);
        LOGI("Nsight Aftermath initialized for Vulkan crash dumps");
    }
    else
    {
        enabled.store(false);
        LOGW("Nsight Aftermath initialization failed with result={}", static_cast<uint32_t>(result));
    }
#else
    enabled.store(false);
    LOGI("Nsight Aftermath SDK not available in this build");
#endif
}

void AftermathCrashTracker::shutdown()
{
#if YVK_HAS_AFTERMATH
    if (enabled.exchange(false))
    {
        const auto result = GFSDK_Aftermath_DisableGpuCrashDumps();
        if (result != GFSDK_Aftermath_Result_Success)
        {
            LOGW("Nsight Aftermath shutdown returned result={}", static_cast<uint32_t>(result));
        }
    }
#else
    enabled.store(false);
#endif
}

void AftermathCrashTracker::waitForCrashDump(uint32_t timeoutMs)
{
#if YVK_HAS_AFTERMATH
    if (!enabled.load())
    {
        return;
    }

    auto       status   = GFSDK_Aftermath_CrashDump_Status_Unknown;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline)
    {
        GFSDK_Aftermath_GetCrashDumpStatus(&status);
        if (status == GFSDK_Aftermath_CrashDump_Status_Finished ||
            status == GFSDK_Aftermath_CrashDump_Status_CollectingDataFailed)
        {
            break;
        }

        std::unique_lock<std::mutex> lock(mutex);
        if (conditionVariable.wait_for(lock, std::chrono::milliseconds(50), [this]
                                       { return crashDumpWritten.load(); }))
        {
            break;
        }
    }
#else
    (void)timeoutMs;
#endif
}

std::filesystem::path AftermathCrashTracker::makeDumpPath(const char* extension) const
{
    return dumpDirectory / (applicationName + "_" + makeTimestamp() + extension);
}

std::filesystem::path AftermathCrashTracker::makeShaderDebugInfoPath(const std::string& identifier) const
{
    return dumpDirectory / ("shader_debug_info_" + identifier + ".nvdbg");
}

#if YVK_HAS_AFTERMATH
void GFSDK_AFTERMATH_CALL AftermathCrashTracker::gpuCrashDumpCallback(const void* pGpuCrashDump, uint32_t gpuCrashDumpSize, void* pUserData)
{
    reinterpret_cast<AftermathCrashTracker*>(pUserData)->onCrashDump(pGpuCrashDump, gpuCrashDumpSize);
}

void GFSDK_AFTERMATH_CALL AftermathCrashTracker::shaderDebugInfoCallback(const void* pShaderDebugInfo, uint32_t shaderDebugInfoSize, void* pUserData)
{
    reinterpret_cast<AftermathCrashTracker*>(pUserData)->onShaderDebugInfo(pShaderDebugInfo, shaderDebugInfoSize);
}

void GFSDK_AFTERMATH_CALL AftermathCrashTracker::descriptionCallback(PFN_GFSDK_Aftermath_AddGpuCrashDumpDescription addDescription, void* pUserData)
{
    reinterpret_cast<AftermathCrashTracker*>(pUserData)->onDescription(addDescription);
}

void GFSDK_AFTERMATH_CALL AftermathCrashTracker::shaderDebugInfoLookupCallback(const GFSDK_Aftermath_ShaderDebugInfoIdentifier* pIdentifier, PFN_GFSDK_Aftermath_SetData setShaderDebugInfo, void* pUserData)
{
    if (!pIdentifier || !setShaderDebugInfo || !pUserData)
    {
        return;
    }
    reinterpret_cast<AftermathCrashTracker*>(pUserData)->onShaderDebugInfoLookup(*pIdentifier, setShaderDebugInfo);
}

void AftermathCrashTracker::onCrashDump(const void* pGpuCrashDump, uint32_t gpuCrashDumpSize)
{
    const auto path = makeDumpPath(".nv-gpudmp");
    writeBinaryFile(path, pGpuCrashDump, gpuCrashDumpSize);
    LOGI("Nsight Aftermath GPU crash dump written to {}", path.string());
    writeCrashDumpJson(path, pGpuCrashDump, gpuCrashDumpSize);

    {
        std::lock_guard<std::mutex> lock(mutex);
        crashDumpWritten.store(true);
    }
    conditionVariable.notify_all();
}

void AftermathCrashTracker::onShaderDebugInfo(const void* pShaderDebugInfo, uint32_t shaderDebugInfoSize)
{
    GFSDK_Aftermath_ShaderDebugInfoIdentifier identifier{};
    const auto identifierResult = GFSDK_Aftermath_GetShaderDebugInfoIdentifier(
        GFSDK_Aftermath_Version_API,
        pShaderDebugInfo,
        shaderDebugInfoSize,
        &identifier);

    const std::string identifierString = identifierResult == GFSDK_Aftermath_Result_Success
                                             ? shaderDebugInfoIdentifierToString(identifier)
                                             : makeTimestamp();
    const auto path = makeShaderDebugInfoPath(identifierString);
    writeBinaryFile(path, pShaderDebugInfo, shaderDebugInfoSize);

    {
        std::lock_guard<std::mutex> lock(mutex);
        shaderDebugInfoPaths[identifierString] = path;
    }

    LOGI("Nsight Aftermath shader debug info {} written to {}", identifierString, path.string());
}

void AftermathCrashTracker::onDescription(PFN_GFSDK_Aftermath_AddGpuCrashDumpDescription addDescription) const
{
    addDescription(GFSDK_Aftermath_GpuCrashDumpDescriptionKey_ApplicationName, applicationName.c_str());
    if (!applicationVersion.empty())
    {
        addDescription(GFSDK_Aftermath_GpuCrashDumpDescriptionKey_ApplicationVersion, applicationVersion.c_str());
    }
}

void AftermathCrashTracker::onShaderDebugInfoLookup(const GFSDK_Aftermath_ShaderDebugInfoIdentifier& identifier, PFN_GFSDK_Aftermath_SetData setShaderDebugInfo)
{
    const std::string identifierString = shaderDebugInfoIdentifierToString(identifier);
    std::filesystem::path path;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto it = shaderDebugInfoPaths.find(identifierString);
        if (it != shaderDebugInfoPaths.end())
        {
            path = it->second;
        }
    }

    if (path.empty())
    {
        const auto candidate = makeShaderDebugInfoPath(identifierString);
        if (std::filesystem::exists(candidate))
        {
            path = candidate;
        }
    }

    if (path.empty())
    {
        LOGW("Nsight Aftermath shader debug info lookup missed {}", identifierString);
        return;
    }

    const auto data = readBinaryFile(path);
    if (data.empty())
    {
        LOGW("Nsight Aftermath shader debug info {} could not be read from {}", identifierString, path.string());
        return;
    }

    setShaderDebugInfo(data.data(), static_cast<uint32_t>(data.size()));
}

void AftermathCrashTracker::writeCrashDumpJson(const std::filesystem::path& dumpPath, const void* pGpuCrashDump, uint32_t gpuCrashDumpSize)
{
    GFSDK_Aftermath_GpuCrashDump_Decoder decoder{};
    auto result = GFSDK_Aftermath_GpuCrashDump_CreateDecoder(
        GFSDK_Aftermath_Version_API,
        pGpuCrashDump,
        gpuCrashDumpSize,
        &decoder);
    if (result != GFSDK_Aftermath_Result_Success)
    {
        LOGW("Nsight Aftermath failed to create crash dump decoder, result={}", static_cast<uint32_t>(result));
        return;
    }

    uint32_t jsonSize = 0;
    result            = GFSDK_Aftermath_GpuCrashDump_GenerateJSON(
        decoder,
        GFSDK_Aftermath_GpuCrashDumpDecoderFlags_ALL_INFO,
        GFSDK_Aftermath_GpuCrashDumpFormatterFlags_UTF8_OUTPUT,
        shaderDebugInfoLookupCallback,
        nullptr,
        nullptr,
        this,
        &jsonSize);
    if (result != GFSDK_Aftermath_Result_Success || jsonSize == 0)
    {
        LOGW("Nsight Aftermath failed to generate crash dump JSON, result={}", static_cast<uint32_t>(result));
        GFSDK_Aftermath_GpuCrashDump_DestroyDecoder(decoder);
        return;
    }

    std::vector<char> json(jsonSize);
    result = GFSDK_Aftermath_GpuCrashDump_GetJSON(decoder, jsonSize, json.data());
    if (result != GFSDK_Aftermath_Result_Success)
    {
        LOGW("Nsight Aftermath failed to read crash dump JSON, result={}", static_cast<uint32_t>(result));
        GFSDK_Aftermath_GpuCrashDump_DestroyDecoder(decoder);
        return;
    }

    const auto jsonPath = dumpPath.parent_path() / (dumpPath.stem().string() + ".json");
    std::ofstream file(jsonPath, std::ios::out | std::ios::binary);
    file.write(json.data(), static_cast<std::streamsize>(json.size()));
    LOGE("Nsight Aftermath GPU crash dump JSON written to {}", jsonPath.string());

    GFSDK_Aftermath_GpuCrashDump_DestroyDecoder(decoder);
}
#endif
