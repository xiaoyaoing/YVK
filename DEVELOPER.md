# Developer Notes

## 2026-04-11

### Commit Scope

This change set focuses on viewport stability, pooled image lifetime, GUI texture binding, and GPU crash diagnostics.

### Functional Changes

1. Replaced pooled image frame-age destruction with submit-based retirement.
   - Pooled images are no longer destroyed based on `unusedForNFrames`.
   - Free pooled images now enter a pending-retire state when released.
   - A graphics timeline semaphore is signaled on every graphics submit.
   - Released pooled images are assigned a `retireSubmitValue` after submit.
   - Actual destruction is allowed only after:
     - the graphics timeline completed value reaches the retire submit value, and
     - a minimum completed-submit lag window is satisfied.

2. Added cache invalidation before pooled image destruction.
   - Before trimming retired pooled images, framebuffer and descriptor caches are cleared.
   - This avoids reusing cached Vulkan objects that still reference destroyed images.

3. Converted GUI texture IDs to stable handles.
   - `ImGui::Image` no longer passes raw `ImageView*` through `ImTextureID`.
   - GUI uses stable texture IDs and resolves them to the current font or viewport image view during GUI pass execution.

4. Removed direct `RenderContext` bind wrappers from render passes.
   - Main pass paths and GUI pass now use `CommandRecorder` binding and flush paths directly.
   - This reduces global mutable binding state during pass execution.

5. Reduced long-lived raw pointer usage.
   - `View` now stores scene resource indices instead of long-lived raw scene pointers for textures and primitives.
   - `RenderTarget` stores attachment metadata instead of keeping long-lived `SgImage*`.

6. Added NVIDIA Nsight Aftermath integration.
   - Crash dumps can be generated on `VK_ERROR_DEVICE_LOST`.
   - Device diagnostic extensions are enabled on NVIDIA GPUs when available.
   - Dump output is written to `aftermath_dumps`.

7. Added a minimal albedo renderer for debugging.
   - A simple raster path was added to isolate render-path issues from ray tracing and ReSTIR.

8. Fixed scene reload and camera robustness issues found during debugging.
   - `View::setScene()` now clears stale cached scene references before repopulating.
   - Camera resize/viewport code now guards against invalid finite values.

### Important Behavioral Notes

- Timeline retirement solves the safety problem.
  - It answers when a pooled image is safe to destroy.

- Submit-lag retention solves the churn problem.
  - It prevents transient pooled images from being destroyed immediately after they become safe.

- The viewport image path remains special.
  - It is used as both a rendered output and a GUI-sampled texture.
  - If future destroy-related issues appear again, revisit viewport-specific lifetime policy before changing general pooled image retirement.

### Files Most Relevant To This Work

- `src/rhi/Common/ResourceCache.h`
- `src/rhi/Common/ResourceCache.cpp`
- `src/rhi/Core/RenderContext.h`
- `src/rhi/Core/RenderContext.cpp`
- `src/rhi/Core/Device/Device.cpp`
- `src/app/App/GuiRenderPass.cpp`
- `src/engine/Gui/Gui.h`
- `src/engine/Gui/Gui.cpp`
- `src/rhi/Core/RenderTarget.h`
- `src/rhi/Core/RenderTarget.cpp`
- `src/engine/Core/View.h`
- `src/engine/Core/View.cpp`
- `src/rhi/Common/AftermathCrashTracker.h`
- `src/rhi/Common/AftermathCrashTracker.cpp`

### Local Debugging Artifacts

- `resources/imgui.ini` is editor-local state and should not be treated as a code change.
- `third_party/nsight_aftermath` is a local SDK drop used for crash diagnostics.
