#include <GFSDK_Aftermath_GpuCrashDumpDecoding.h>

#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <vector>

namespace
{
    std::vector<uint8_t> ReadBinary(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary);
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

    std::string ShaderDebugInfoIdentifierToString(const GFSDK_Aftermath_ShaderDebugInfoIdentifier& identifier)
    {
        std::ostringstream stream;
        stream << std::hex << std::setfill('0')
               << std::setw(16) << identifier.id[0]
               << "_"
               << std::setw(16) << identifier.id[1];
        return stream.str();
    }

    struct DecodeContext
    {
        std::filesystem::path dumpDirectory;
    };

    void GFSDK_AFTERMATH_CALL ShaderDebugInfoLookup(const GFSDK_Aftermath_ShaderDebugInfoIdentifier* identifier,
                                                    PFN_GFSDK_Aftermath_SetData                     setShaderDebugInfo,
                                                    void*                                           userData)
    {
        if (!identifier || !setShaderDebugInfo || !userData)
        {
            return;
        }

        auto& context = *static_cast<DecodeContext*>(userData);
        const auto path = context.dumpDirectory / ("shader_debug_info_" + ShaderDebugInfoIdentifierToString(*identifier) + ".nvdbg");
        const auto data = ReadBinary(path);
        if (!data.empty())
        {
            setShaderDebugInfo(data.data(), static_cast<uint32_t>(data.size()));
        }
    }
}

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::cerr << "Usage: aftermath_decode <dump.nv-gpudmp> [output.json]\n";
        return 1;
    }

    const std::filesystem::path dumpPath = argv[1];
    const std::filesystem::path outputPath = argc >= 3 ? std::filesystem::path(argv[2])
                                                       : dumpPath.parent_path() / (dumpPath.stem().string() + ".json");

    const auto dump = ReadBinary(dumpPath);
    if (dump.empty())
    {
        std::cerr << "Failed to read dump: " << dumpPath << "\n";
        return 1;
    }

    GFSDK_Aftermath_GpuCrashDump_Decoder decoder{};
    auto result = GFSDK_Aftermath_GpuCrashDump_CreateDecoder(
        GFSDK_Aftermath_Version_API,
        dump.data(),
        static_cast<uint32_t>(dump.size()),
        &decoder);
    if (result != GFSDK_Aftermath_Result_Success)
    {
        std::cerr << "CreateDecoder failed: " << static_cast<uint32_t>(result) << "\n";
        return 1;
    }

    DecodeContext context{dumpPath.parent_path()};
    uint32_t jsonSize = 0;
    result = GFSDK_Aftermath_GpuCrashDump_GenerateJSON(
        decoder,
        GFSDK_Aftermath_GpuCrashDumpDecoderFlags_ALL_INFO,
        GFSDK_Aftermath_GpuCrashDumpFormatterFlags_UTF8_OUTPUT,
        ShaderDebugInfoLookup,
        nullptr,
        nullptr,
        &context,
        &jsonSize);
    if (result != GFSDK_Aftermath_Result_Success || jsonSize == 0)
    {
        std::cerr << "GenerateJSON failed: " << static_cast<uint32_t>(result) << "\n";
        GFSDK_Aftermath_GpuCrashDump_DestroyDecoder(decoder);
        return 1;
    }

    std::vector<char> json(jsonSize);
    result = GFSDK_Aftermath_GpuCrashDump_GetJSON(decoder, jsonSize, json.data());
    GFSDK_Aftermath_GpuCrashDump_DestroyDecoder(decoder);
    if (result != GFSDK_Aftermath_Result_Success)
    {
        std::cerr << "GetJSON failed: " << static_cast<uint32_t>(result) << "\n";
        return 1;
    }

    std::ofstream output(outputPath, std::ios::binary);
    output.write(json.data(), static_cast<std::streamsize>(json.size()));
    std::cout << outputPath << "\n";
    return 0;
}
