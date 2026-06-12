#pragma once

#include "Renderer.h"

#include <functional>
#include <memory>
#include <string_view>
#include <vector>

class EditorApplication;

namespace RendererNames
{
    inline constexpr std::string_view Albedo      = "albedo";
    inline constexpr std::string_view Pbr         = "pbr";
    inline constexpr std::string_view Vxgi        = "vxgi";
    inline constexpr std::string_view PathTracing = "pt";
    inline constexpr std::string_view Ddgi        = "ddgi";
    inline constexpr std::string_view Restir      = "restir";
}// namespace RendererNames

struct RendererDescriptor
{
    std::string_view                                 name;
    std::string_view                                 description;
    std::function<void(EditorApplication&)>          configureEditor;
    std::function<std::unique_ptr<EditorRenderer>()> create;
};

const std::vector<RendererDescriptor>& getRendererRegistry();
