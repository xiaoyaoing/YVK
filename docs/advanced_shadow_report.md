# Advanced Shadow 技术报告

本次实现面向 PBR raster 管线，目标是把阴影模式做成全局配置，并完成三条可切换路径：

- `ShadowMap / CSM`：传统 shadow map，方向光走 CSM，spot/point 走各自 depth map。
- `Virtual Shadow Map`：在现有 2D shadow texture 资源上实现 page/tile 化采样与半影过滤，用于验证 VSM 管线形态。
- `Inline Ray Tracing`：在 fragment shader 中使用 `rayQueryEXT` 直接查询 TLAS，实现硬阴影可见性测试。

## 1. 全局 Shadow Mode

Shadow mode 已从单灯光属性中移除，改为 `View` 级全局配置。

实现位置：

- `src/engine/Core/View.h`
- `src/engine/Core/View.cpp`
- `src/engine/Scene/Compoments/SgLight.h`

GUI 中现在只有一个全局 `Shadow Mode` combo。`View::updateLight()` 上传 light UBO 时，把当前全局模式写入 `Light.shadow_desc.padding.x`，所有 direct lights 使用同一个 mode。每盏灯仍保留 `Use shadow`，用于控制该灯是否参与 shadow pass。

## 2. ShadowMap / CSM

方向光使用 4 级 cascaded shadow maps，每级生成一张 `2048 x 2048` depth texture。

核心流程：

1. 从主相机 near/far 和场景包围盒估计 shadow distance。
2. 使用 practical split scheme 计算 4 个 cascade split，当前 lambda 为 `0.65`。
3. 对每个 split slice 获取 frustum corners。
4. 在 light space 中构建稳定正交投影。
5. 做 texel snapping，降低相机平移时的 shimmering。
6. 把 4 个 cascade matrix、split 和 shadow texture index 写入 `CascadeShadowDesc`。

Shader 侧通过 view-space depth 选择 cascade：

```glsl
float viewDepth = abs((per_frame.view * vec4(worldPos, 1.0)).z);
```

然后投影到对应 cascade shadow map，并进入 PCSS 过滤。

## 3. PCSS

PCSS 已替换固定半径 PCF，用 16 点 poisson disk 完成 blocker search 和最终过滤。

实现位置：

- `shaders/shadow.glsl`

核心函数：

- `findAverageBlockerDepth`
- `filterPCF`
- `filterPCSS`
- `sampleDirectionalCSMShadow`
- `sampleSingleShadowMap`
- `samplePointShadow`

当前 penumbra 由 receiver depth 和 average blocker depth 推导，近接触处保持较硬，远离遮挡物逐渐变软。

## 4. Spot Shadow

Spot light 使用单张 perspective depth texture。

流程：

1. 用 spot `position` 和 `direction` 构建 light view。
2. 用 `outer_cone_angle * 2` 构建 perspective projection。
3. `range` 作为 far plane，未配置时用场景尺度估计。
4. 渲染 `SpotShadowMap` depth pass。
5. 上传 `shadow_matrix` 和 `shadow_index`。
6. shader 侧复用 PCSS。

Spot light 的 UBO layout 已修正：

- `info.x`：light type
- `info.y`：spot inner cone cosine
- `info.z`：shadow texture index
- `info.w`：directional cascade count 或 spot outer cone cosine

## 5. Point Shadow

Point light 使用 6 张 2D face shadow maps，而不是 cubemap。这样可以复用现有 render graph texture/import/bind 路径。

流程：

1. 为 point light 的 `+X/-X/+Y/-Y/+Z/-Z` 六个方向生成 perspective light matrix。
2. 每个 face 渲染一张 `2048 x 2048` depth texture。
3. `PointShadowDesc` 保存 6 个 matrix 和 6 个 texture index。
4. shader 根据 `worldPos - light.position` 选择主轴 face。
5. 选中 face 后走 PCSS。

实现位置：

- `src/rendercore/RenderPasses/ShadowMapPass.cpp`
- `src/engine/Scene/Compoments/SgLight.h`
- `shaders/shadow.glsl`

## 6. Virtual Shadow Map

当前 VSM 是基于现有 2D shadow texture 的 virtual page/tile 采样模型，重点是跑通全局 mode、page-local filtering 和跨 light type 的采样分发。

实现位置：

- `shaders/shadow.glsl`

核心函数：

- `sampleVirtualShadowMap2D`
- `sampleDirectionalVirtualShadowMap`
- `samplePointVirtualShadowMap`

实现特征：

- 固定 page texel count 为 `128`。
- 按 shadow UV 映射到 page。
- page 边缘使用小半径 PCF，避免页边界采样不稳定。
- page 内部仍做 blocker search，并把 filter radius 限制在 page 尺度内。

这不是完整 sparse residency VSM，不包含 GPU page table、反馈 buffer、物理页分配和缓存淘汰；但在现有 renderer 架构中已经完成了 VSM mode 的运行时分发和 page 化采样路径。

## 7. Inline Ray Tracing Shadow

Inline RT 使用 Vulkan Ray Query，在 PBR fragment shader 中直接查询 TLAS。

实现位置：

- `shaders/shadow.glsl`
- `shaders/defered_pbr.frag`
- `shaders/forward_lighting.frag`
- `src/render_modules/pbr/PbrRenderer.cpp`
- `src/engine/Core/View.cpp`
- `src/rhi/Core/Device/Device.cpp`
- `src/app/editor/RendererRegistry.cpp`

管线流程：

1. PBR renderer 在 scene loaded 后调用 `RTSceneBuilder::build()` 构建 BLAS/TLAS。
2. `View::setInlineRayTracingTlas()` 保存 TLAS 指针。
3. `View::bindViewShading()` 在 set 3 binding 0 绑定 acceleration structure。
4. PBR shader 启用 `GL_EXT_ray_query`。
5. `shadow.glsl` 声明：

```glsl
layout(set = 3, binding = 0) uniform accelerationStructureEXT tlas;
```

6. `sampleInlineRayTracingShadow()` 根据 light type 计算 ray direction 和 tMax。
7. 调用 `rayQueryInitializeEXT` / `rayQueryProceedEXT`。
8. 若 committed intersection 为空则 lit，否则 shadowed。

Ray flags：

```glsl
gl_RayFlagsTerminateOnFirstHitEXT |
gl_RayFlagsOpaqueEXT |
gl_RayFlagsSkipClosestHitShaderEXT
```

设备侧已补齐：

- `VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME`
- `VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME`
- `VK_KHR_RAY_QUERY_EXTENSION_NAME`
- `VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME`
- `VkPhysicalDeviceRayQueryFeaturesKHR::rayQuery = VK_TRUE`
- `VkPhysicalDeviceAccelerationStructureFeaturesKHR::accelerationStructure = VK_TRUE`

## 8. 测试场景

默认启动现在使用：

- Renderer：`PBR`
- Scene：`resources/render.json` 中的 Sponza，即 `E:\code\Y-VK\resources\Sponza\glTF\Sponza.gltf`

PBR renderer 会自动补测试灯：

- `CSM Test Sun`：directional light，开启 shadow。
- `PCSS Test Spot`：spot light，开启 perspective shadow map。
- `PCSS Test Point`：point light，开启 6-face shadow。
- `IBL`：环境光。

应用失焦后不再跳过 `Application::update()`，后台启动也会持续渲染。

## 9. 验证

已执行：

```powershell
glslangValidator -V --target-env vulkan1.2 shaders/forward_lighting.frag
glslangValidator -V --target-env vulkan1.2 -DDIRECT_LIGHTING shaders/defered_pbr.frag
cmake --build build_vs2022_debug --config Debug --target yvk_editor -- /m
```

结果：

- forward PBR shader 编译通过。
- deferred direct-lighting shader 编译通过。
- `yvk_editor.exe` 构建通过。
- 后台启动验证可加载 Sponza 并创建支持 Ray Query 的 PBR pipeline。

构建末尾仍有项目已有的 post-build `pwsh.exe` 不存在提示，但 `target/bin/Debug/yvk_editor.exe` 已正常生成。
