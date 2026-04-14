# Y-VK

Y-VK is a Vulkan renderer playground built around a render graph. The project is used to experiment with hybrid rendering techniques, including deferred rasterization, PBR/IBL, ray tracing, DDGI, ReSTIR DI, and voxel cone tracing.

The main application is an ImGui based editor that can switch between renderer modules and reload scenes while running.

## Features

- Render graph based frame orchestration
- Deferred raster renderer with G-buffer, lighting, shadow map, bloom, and post-processing passes
- PBR and IBL rendering with KTX cubemap loading
- glTF and JSON scene loading
- Runtime scene reload from the editor
- ImGui editor UI with renderer switching and viewport rendering
- Vulkan ray tracing experiments:
  - Path tracing
  - DDGI
  - ReSTIR DI & GI
- Voxel cone tracing experiments:
  - Voxelization
  - Clipmap update and visualization
  - Direct lighting
  - Ambient occlusion
  - Indirect diffuse and indirect specular lighting
- Shader compilation and reflection through DXC, glslang, and SPIRV-Cross
- Texture loading for common image formats, KTX, and ASTC fallback decode
- EXR output saving
- Optional NVIDIA Nsight Aftermath crash dump support

## Requirements

- Windows
- Visual Studio 2022
- CMake 3.25 or newer
- Vulkan SDK
- A GPU and driver with the Vulkan features required by the selected renderer

Ray tracing renderers require Vulkan ray tracing support. VXGI and some debug paths may require additional optional device extensions.

## Build

Configure the Visual Studio 2022 project:

```powershell
cmake -S . -B target\build_vs2022 -G "Visual Studio 17 2022" -A x64
```

Build the editor:

```powershell
cmake --build target\build_vs2022 --target yvk_editor --config Debug --parallel 8
```

The editor executable is generated under:

```text
target\bin\Debug\yvk_editor.exe
```

For a release build, use `--config Release`.

## Running

Run the generated editor executable from the build output directory:

```powershell
.\target\bin\Debug\yvk_editor.exe
```

The CMake configure step embeds the current source directory for resource and shader lookup. The repository can be cloned to any path, but regenerate the build directory after moving the checkout.

## Dependencies

The main editor build uses the vendored libraries under `ext/`:

- GLFW for windowing and Vulkan surface creation
- GLM for math types and transforms
- spdlog for logging
- Vulkan Memory Allocator for GPU memory allocation
- volk for Vulkan function loading
- Dear ImGui for the editor UI
- nlohmann/json for JSON parsing
- tinygltf and tinyobjloader for scene/model loading
- stb, KTX, ASTC, and tinyexr for image loading, decoding, and EXR output
- DirectXShaderCompiler, glslang, and SPIRV-Cross for shader compilation and reflection
- CTPL for small local thread-pool usage

`meshoptimizer` and `metis` are currently used by sandbox Nanite code, but they are still added by the top-level `ext` CMake file.

Nsight Aftermath is optional. If `third_party/nsight_aftermath` is not present, the project builds with `YVK_HAS_AFTERMATH=0` and GPU crash dump capture is disabled.

## Repository Notes

Generated build output and runtime artifacts should stay out of Git:

- `target/`
- `build_vs2022/`
- `shaders/spvcachedFiles/`
- `_run*_stdout.log`
- `_run*_stderr.log`
- generated `.exr` outputs

`resources/imgui.ini` stores the editor layout. Commit it only when the intended default editor layout changes.

## References

- https://vulkan-tutorial.com/
- https://github.com/KhronosGroup/Vulkan-Samples
- https://github.com/SaschaWillems/Vulkan
