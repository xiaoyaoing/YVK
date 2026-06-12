#include "EditorApplication.h"

#include <iostream>
#include <optional>
#include <string>
#include <string_view>

namespace
{

    void printUsage(const char* exeName)
    {
        std::cout << "Usage: " << exeName << " [--help] [--renderer <name>]\n";
        std::cout << "Launches the editor and lets you switch renderers from the GUI.\n";
        std::cout << "Renderer names: albedo, pbr, vxgi, pt, ddgi, restir.\n";
    }

    bool wantsHelp(int argc, char** argv)
    {
        for (int i = 1; i < argc; ++i)
        {
            const std::string_view arg = argv[i];
            if (arg == "--help" || arg == "-h")
            {
                return true;
            }
        }
        return false;
    }

    std::optional<std::string> getRendererArgument(int argc, char** argv)
    {
        for (int i = 1; i < argc; ++i)
        {
            const std::string_view arg = argv[i];
            if ((arg == "--renderer" || arg == "-r") && i + 1 < argc)
            {
                return std::string(argv[i + 1]);
            }
        }
        return std::nullopt;
    }

}// namespace

int main(int argc, char** argv)
{
    if (wantsHelp(argc, argv))
    {
        printUsage(argv[0]);
        return 0;
    }

    EditorApplication editor(getRendererArgument(argc, argv).value_or(std::string(RendererNames::Pbr)));
    editor.prepare();
    editor.mainloop();
    return 0;
}
