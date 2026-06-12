# Shadow Status

## Current modes

- `Disabled`: skips shadow pass and makes lighting return fully lit.
- `Single Shadow Map`: one orthographic directional shadow map over the scene bounds. This path currently works and is useful as the baseline.
- `ShadowMap / CSM`: four directional cascades selected by view-space depth.
- `Virtual Shadow Map`: experimental path using the same directional cascade texture indices.
- `Inline Ray Tracing`: uses inline ray query against TLAS for shadow visibility.

## CSM implementation

`cascade_matrices` is assigned in `src/rendercore/RenderPasses/ShadowMapPass.cpp`:

```cpp
light->lightProperties.csm_desc.cascade_matrices[cascadeIndex] = mvp;
light->lightProperties.csm_desc.cascade_splits[cascadeIndex] = splits[cascadeIndex + 1];
```

The current cascade matrix build is:

1. Split the main camera depth range into four cascades.
2. Build the cascade frustum from the main camera `view` and a split projection.
3. Transform the eight frustum corners into light space.
4. Fit a light-space AABB around those eight points.
5. Build an orthographic projection from that AABB.
6. Store `proj * lightView` in `cascade_matrices[cascadeIndex]`.

CSM resolution now follows the Unreal-style model: every cascade uses the same max resolution (`kCSMBaseShadowMapSize`, currently `2048`) instead of halving per cascade.

## Debug modes

The raster lighting debug combo uses named modes:

- `Composite`
- `Direct`
- `GI`
- `CSM Cascades`
- `CSM Receiver Depth`
- `CSM Map Depth`
- `CSM Depth Delta`
- `CSM Shadow UV`
- `CSM Shadow Z Range`

`CSM Receiver Depth`, `CSM Map Depth`, and `CSM Depth Delta` report yellow when the receiver projects outside shadow-map XY. Purple means no valid CSM directional light was found.

## Resource lifetime

Shadow depth textures are marked as render graph outputs with `rg.setOutput(depth)` because lighting samples them through external texture bindings. Without that, the render graph cannot see the later sampled read dependency.

## Current known issue

Single shadow map is correct, but CSM still needs visual validation. If CSM receiver/map debug remains yellow, the likely problem is still the cascade matrix or uploaded cascade data, not the generic shadow sampling path.

Debug builds include a CPU-side check in `getCascadeLightMVP()`: after building the cascade MVP, the eight source frustum corners are projected back through the matrix. A warning is logged if the matrix does not contain its own cascade frustum.

## Next checks

1. Run `RelWithDebInfo/yvk_editor.exe` and compare `Single Shadow Map` vs `ShadowMap / CSM`.
2. Check whether `CSM cascade frustum outside its own shadow matrix` appears in the log.
3. If CPU check passes but shader debug remains yellow, inspect `cascade_splits`, `cascade_shadow_indices`, and light UBO upload timing.
