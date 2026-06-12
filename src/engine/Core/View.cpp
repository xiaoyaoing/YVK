#include "View.h"

#include "imgui.h"
#include "rhi/Core/CommandRecorder.h"
#include "rhi/Core/RenderContext.h"
#include "Gui/Gui.h"
#include "Scene/Scene.h"
#include "Scene/Compoments/SgLight.h"
#include <cmath>

namespace
{
    const char* lightTypeName(LIGHT_TYPE type)
    {
        switch (type)
        {
            case LIGHT_TYPE::Directional:
                return "Directional";
            case LIGHT_TYPE::Point:
                return "Point";
            case LIGHT_TYPE::Spot:
                return "Spot";
            case LIGHT_TYPE::Area:
                return "Area";
            case LIGHT_TYPE::Sky:
                return "Sky";
            default:
                return "Unknown";
        }
    }

    glm::mat4 eulerDegreesToMatrix(const glm::vec3& eulerDeg)
    {
        const float x  = glm::radians(eulerDeg.x);
        const float y  = glm::radians(eulerDeg.y);
        const float z  = glm::radians(eulerDeg.z);
        const float cx = std::cos(x), sx = std::sin(x);
        const float cy = std::cos(y), sy = std::sin(y);
        const float cz = std::cos(z), sz = std::sin(z);

        glm::mat4 rx(1.0f);
        rx[1][1] = cx;
        rx[1][2] = sx;
        rx[2][1] = -sx;
        rx[2][2] = cx;

        glm::mat4 ry(1.0f);
        ry[0][0] = cy;
        ry[0][2] = -sy;
        ry[2][0] = sy;
        ry[2][2] = cy;

        glm::mat4 rz(1.0f);
        rz[0][0] = cz;
        rz[0][1] = sz;
        rz[1][0] = -sz;
        rz[1][1] = cz;

        return ry * rx * rz;
    }

    bool isDirectLightType(LIGHT_TYPE type)
    {
        return type == LIGHT_TYPE::Directional || type == LIGHT_TYPE::Point || type == LIGHT_TYPE::Spot;
    }

    const char* shadowModeName(ShadowMode mode)
    {
        switch (mode)
        {
            case ShadowMode::ShadowMap:
                return "ShadowMap / CSM";
            case ShadowMode::SingleShadowMap:
                return "Single Shadow Map";
            case ShadowMode::VirtualShadowMap:
                return "Virtual Shadow Map";
            case ShadowMode::InlineRayTracing:
                return "Inline Ray Tracing";
            case ShadowMode::Disabled:
                return "Disabled";
            default:
                return "Unknown";
        }
    }
}// namespace

constexpr size_t CONFIG_MAX_LIGHT_COUNT = 64;

View::View(Device& device) : mDevice(device)
{
    mLightBuffer.resize(g_context->getSwapChainImageCount());
    for (auto& lightBuffer : mLightBuffer)
    {
        lightBuffer = std::make_unique<Buffer>(device, sizeof(LightUib) * CONFIG_MAX_LIGHT_COUNT, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VMA_MEMORY_USAGE_CPU_ONLY);
    }
    mPerViewBuffer = std::make_unique<Buffer>(device, sizeof(PerViewUnifom), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU);
}
void View::setScene(Scene* scene)
{
    mScene = scene;

    mVisiblePrimitiveIndices.clear();
    mSceneTextureIndices.clear();
    mExternalTextureBindings.clear();
    mMaterials.clear();

    const auto& primitives = mScene->getPrimitives();
    mVisiblePrimitiveIndices.reserve(primitives.size());
    for (uint32_t i = 0; i < primitives.size(); ++i)
    {
        mVisiblePrimitiveIndices.emplace_back(i);
    }

    const auto& textures = mScene->getTextures();
    mSceneTextureIndices.reserve(textures.size());
    for (uint32_t i = 0; i < textures.size(); ++i)
    {
        mSceneTextureIndices.emplace_back(i);
    }
    mMaterials = scene->getGltfMaterials();

    lightDirty = true;
    updateLight(true);
}
void View::setCamera(const Camera* camera)
{
    mCamera = camera;
}

View& View::bindViewBuffer(CommandRecorder& recorder)
{
    PerViewUnifom perViewUnifom{};
    perViewUnifom.view_proj     = mCamera->viewProj();
    perViewUnifom.proj          = mCamera->proj();
    perViewUnifom.view          = mCamera->view();
    perViewUnifom.inv_view_proj = glm::inverse(perViewUnifom.view_proj);
    perViewUnifom.inv_proj      = glm::inverse(perViewUnifom.proj);
    perViewUnifom.inv_view      = glm::inverse(perViewUnifom.view);

    perViewUnifom.resolution     = glm::ivec2(g_context->getViewPortExtent().width, g_context->getViewPortExtent().height);
    perViewUnifom.inv_resolution = glm::vec2(1.0f / perViewUnifom.resolution.x, 1.0f / perViewUnifom.resolution.y);
    uint32_t directLightCount    = 0;
    for (const auto& light : getLights())
    {
        if (isLightVisibleInRaster(light) && isDirectLightType(light.type))
        {
            ++directLightCount;
        }
    }
    perViewUnifom.light_count       = directLightCount;
    perViewUnifom.camera_pos        = mCamera->getPosition();
    perViewUnifom.roughnessScale    = mPerViewUniform.roughnessScale;
    perViewUnifom.normalScale       = mPerViewUniform.normalScale;
    perViewUnifom.roughnessOverride = mPerViewUniform.roughnessOverride;
    perViewUnifom.overrideRoughness = mPerViewUniform.overrideRoughness;

    if (perViewUnifom != mPerViewUniform)
    {
        mPerViewBuffer->uploadData(&perViewUnifom, sizeof(PerViewUnifom), 0);
        mPerViewUniform = perViewUnifom;
    }
    //perViewUnif

    recorder.bindBuffer(static_cast<uint32_t>(UniformBindingPoints::PER_VIEW), *mPerViewBuffer, 0, mPerViewBuffer->getSize(), 0);

    return *this;
}

View& View::bindViewShading(CommandRecorder& recorder)
{

    if (lightDirty) updateLight(true);
    recorder.bindBuffer(static_cast<uint32_t>(UniformBindingPoints::LIGHTS), *mLightBuffer[g_context->getActiveFrameIndex()], 0, mLightBuffer[g_context->getActiveFrameIndex()]->getSize(), 0);
    if (mInlineRayTracingTlas)
    {
        recorder.bindAcceleration(0, *mInlineRayTracingTlas, static_cast<uint32_t>(DescriptorSetPoints::ACCELERATION));
    }

    auto               materials          = GetMMaterials();
    const VkDeviceSize materialBufferSize = sizeof(GltfMaterial) * materials.size();
    if (materialBufferSize > 0)
    {
        if (!mMaterialBuffer || mMaterialBufferSize < materialBufferSize)
        {
            mMaterialBuffer     = std::make_unique<Buffer>(mDevice, materialBufferSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU);
            mMaterialBufferSize = materialBufferSize;
        }
        mMaterialBuffer->uploadData(materials.data(), materialBufferSize, 0);
        recorder.bindBuffer(3, *mMaterialBuffer, 0, materialBufferSize);
    }

    const auto& textures     = mScene->getTextures();
    uint32_t    bindingIndex = 0;
    for (const uint32_t textureIndex : mSceneTextureIndices)
    {
        if (textureIndex >= textures.size())
        {
            continue;
        }
        const auto& texture = *textures[textureIndex];
        recorder.bindImageSampler(6, texture.getImage().getVkImageView(), texture.getSampler(), 0, bindingIndex++);
    }

    for (const auto& binding : mExternalTextureBindings)
    {
        if (!binding.imageView || !binding.sampler)
        {
            continue;
        }
        recorder.bindImageSampler(6, *binding.imageView, *binding.sampler, 0, bindingIndex++);
    }

    //bind shadow maps
    return *this;
}
int View::bindTexture(const ImageView& imageView, const Sampler& sampler)
{
    mExternalTextureBindings.emplace_back(ExternalTextureBinding{
        .imageView = &imageView,
        .sampler   = &sampler,
    });
    return static_cast<int>(mSceneTextureIndices.size() + mExternalTextureBindings.size() - 1);
}

View& View::bindViewGeom(CommandRecorder& recorder)
{
    if (mScene->getBufferRate() == BufferRate::PER_SCENE)
        recorder.bindScene(*mScene);
    return *this;
}
void View::drawPrimitives(CommandRecorder& recorder)
{
    if (mScene->getBufferRate() == BufferRate::PER_PRIMITIVE)
    {
        drawPrimitivesUseSeparateBuffers(recorder);
        return;
    }
    uint32_t instance_count = 0;

    if (mScene->getMergeDrawCall())
    {
        uint32      indexCount = 0;
        const auto& primitives = mScene->getPrimitives();
        for (const uint32_t primitiveIndex : mVisiblePrimitiveIndices)
        {
            const auto& primitive = *primitives[primitiveIndex];
            indexCount += primitive.indexCount;
        }
        recorder.flushAndDrawIndexed(indexCount, 1, 0, 0, instance_count);
    }
    else
    {
        const auto& primitives = mScene->getPrimitives();
        for (const uint32_t primitiveIndex : mVisiblePrimitiveIndices)
        {
            const auto& primitive = *primitives[primitiveIndex];
            recorder.flushAndDrawIndexed(primitive.indexCount, 1, primitive.firstIndex, primitive.firstVertex, instance_count++);
        }
    }
}
void View::drawPrimitives(CommandRecorder& recorder, const PrimitiveSelectFunc& selectFunc, bool forceSelect)
{
    if (mScene->getMergeDrawCall())
    {
        if (forceSelect)
            LOGE("forceSelect is not supported in merge draw call mode");
        return drawPrimitives(recorder);
    }

    int         instance_count = 0;
    const auto& primitives     = mScene->getPrimitives();
    for (const uint32_t primitiveIndex : mVisiblePrimitiveIndices)
    {
        const auto& primitive = *primitives[primitiveIndex];
        if (selectFunc(primitive))
        {
            recorder.flushAndDrawIndexed(primitive.indexCount, 1, primitive.firstIndex, primitive.firstVertex, instance_count);
        }
        instance_count++;
    }
}
void View::drawPrimitivesUseSeparateBuffers(CommandRecorder& recorder)
{
    auto&    commandBuffer  = recorder.getCommandBuffer();
    uint32_t instance_count = 0;
    //Here first binding hard code
    //Fix me
    commandBuffer.bindVertexBuffer(3, mScene->getPrimitiveIdBuffer(), {0});
    recorder.bindBuffer(static_cast<uint32_t>(UniformBindingPoints::PRIM_INFO), mScene->getUniformBuffer(), 0, mScene->getUniformBuffer().getSize());
    const auto& primitives = mScene->getPrimitives();
    for (const uint32_t primitiveIndex : mVisiblePrimitiveIndices)
    {
        const auto& primitive = *primitives[primitiveIndex];
        recorder.bindPrimitiveGeom(primitive);
        recorder.flushAndDrawIndexed(primitive.indexCount, 1, 0, 0, instance_count++);
        //  return;
    }
}

void View::updateGui()
{
    bool changed = false;

    auto& lights             = getLights();
    int   rasterVisibleCount = 0;
    for (const auto& light : lights)
    {
        if (isLightVisibleInRaster(light))
        {
            ++rasterVisibleCount;
        }
    }
    ImGui::Text("Lights: total %d, raster %d", static_cast<int>(lights.size()), rasterVisibleCount);
    int         globalShadowMode = static_cast<int>(mShadowMode);
    const char* shadowModes[]    = {"ShadowMap / CSM", "Single Shadow Map", "Virtual Shadow Map", "Inline Ray Tracing", "Disabled"};
    if (ImGui::Combo("Shadow Mode", &globalShadowMode, shadowModes, 5))
    {
        setShadowMode(static_cast<ShadowMode>(globalShadowMode));
        changed = true;
    }
    if (ImGui::CollapsingHeader("Lights"))
    {
        for (size_t i = 0; i < lights.size(); ++i)
        {
            auto& light = lights[i];
            if (!isLightVisibleInRaster(light))
            {
                continue;
            }
            ImGui::PushID(static_cast<int>(i));

            const std::string defaultName = std::string(lightTypeName(light.type)) + "##" + std::to_string(i);
            std::string       header      = light.name.empty() ? defaultName : light.name + "##" + std::to_string(i);
            if (ImGui::TreeNode(header.c_str()))
            {
                ImGui::Text("Type: %s", lightTypeName(light.type));
                ImGui::Text("Name: %s", light.name.empty() ? "(unnamed)" : light.name.c_str());
                changed |= ImGui::ColorEdit3("Color", &light.lightProperties.color.x);
                changed |= ImGui::SliderFloat("Intensity", &light.lightProperties.intensity, 0.0f, 20.0f, "%.2f");

                if (light.type == LIGHT_TYPE::Directional)
                {
                    changed |= ImGui::SliderFloat3("Direction", &light.lightProperties.direction.x, -1.0f, 1.0f, "%.2f");
                    changed |= ImGui::Checkbox("Use shadow", &light.lightProperties.use_shadow);
                    if (glm::length(light.lightProperties.direction) > 1e-4f)
                    {
                        light.lightProperties.direction = glm::normalize(light.lightProperties.direction);
                    }
                }
                else if (light.type == LIGHT_TYPE::Point)
                {
                    changed |= ImGui::SliderFloat3("Position", &light.lightProperties.position.x, -100.0f, 100.0f, "%.2f");
                    changed |= ImGui::SliderFloat("Range", &light.lightProperties.range, 0.0f, 500.0f, "%.2f");
                    changed |= ImGui::Checkbox("Use shadow", &light.lightProperties.use_shadow);
                }
                else if (light.type == LIGHT_TYPE::Spot)
                {
                    changed |= ImGui::SliderFloat3("Position", &light.lightProperties.position.x, -100.0f, 100.0f, "%.2f");
                    changed |= ImGui::SliderFloat3("Direction", &light.lightProperties.direction.x, -1.0f, 1.0f, "%.2f");
                    changed |= ImGui::SliderFloat("Range", &light.lightProperties.range, 0.0f, 500.0f, "%.2f");
                    changed |= ImGui::SliderFloat("Inner Cone", &light.lightProperties.inner_cone_angle, 0.0f, 1.57f, "%.3f");
                    changed |= ImGui::SliderFloat("Outer Cone", &light.lightProperties.outer_cone_angle, 0.0f, 1.57f, "%.3f");
                    changed |= ImGui::Checkbox("Use shadow", &light.lightProperties.use_shadow);
                    if (glm::length(light.lightProperties.direction) > 1e-4f)
                    {
                        light.lightProperties.direction = glm::normalize(light.lightProperties.direction);
                    }
                }
                else if (light.type == LIGHT_TYPE::Sky)
                {
                    changed |= ImGui::SliderFloat3("IBL Rotation XYZ", &light.lightProperties.direction.x, -180.0f, 180.0f, "%.1f");
                    light.lightProperties.world_matrix = eulerDegreesToMatrix(light.lightProperties.direction);
                }
                else
                {
                    ImGui::Text("This light type is read-only in current GUI.");
                }

                ImGui::TreePop();
            }

            ImGui::PopID();
        }
    }

    changed |= ImGui::SliderFloat("Rough Scale", &mPerViewUniform.roughnessScale, 0.0f, 5.0f);
    changed |= ImGui::SliderFloat("Normal Scale", &mPerViewUniform.normalScale, 0.0f, 1.0f);
    changed |= ImGui::SliderFloat("Roughness Override value", &mPerViewUniform.roughnessOverride, 0.0f, 1.0f);
    changed |= ImGui::Checkbox("Override Roughness", reinterpret_cast<bool*>(&mPerViewUniform.overrideRoughness));

    if (changed)
    {
        lightDirty = true;
    }
}
void View::perFrameUpdate()
{
    mExternalTextureBindings.clear();
}

void View::setShadowMode(ShadowMode mode)
{
    if (mShadowMode == mode)
    {
        return;
    }
    mShadowMode = mode;
    lightDirty  = true;
    for (auto& light : getLights())
    {
        light.lightProperties.shadow_index = -1;
        light.lightProperties.csm_desc.cascade_shadow_indices = glm::vec4(-1.0f);
        light.lightProperties.csm_desc.cascade_splits = glm::vec4(0.0f);
        light.lightProperties.csm_desc.cascade_depth_params = glm::vec4(0.0f);
        light.lightProperties.point_shadow_desc.face_shadow_indices0 = glm::vec4(-1.0f);
        light.lightProperties.point_shadow_desc.face_shadow_indices1 = glm::vec4(-1.0f);
        light.lightProperties.point_shadow_desc.params = glm::vec4(0.0f);
    }
    if (mShadowMode != ShadowMode::InlineRayTracing)
    {
        mInlineRayTracingTlas = nullptr;
    }
}

const Camera* View::getCamera() const
{
    return mCamera;
}
void View::IteratorPrimitives(const PrimitiveCallBack& callback) const
{
    const auto& primitives = mScene->getPrimitives();
    for (const uint32_t primitiveIndex : mVisiblePrimitiveIndices)
    {
        callback(*primitives[primitiveIndex]);
    }
}

std::vector<Primitive*> View::getMVisiblePrimitives() const
{
    std::vector<Primitive*> visiblePrimitives;
    const auto&             primitives = mScene->getPrimitives();
    visiblePrimitives.reserve(mVisiblePrimitiveIndices.size());
    for (const uint32_t primitiveIndex : mVisiblePrimitiveIndices)
    {
        visiblePrimitives.emplace_back(primitives[primitiveIndex].get());
    }
    return visiblePrimitives;
}
void View::setMVisiblePrimitives(const std::vector<Primitive*>& mVisiblePrimitives)
{
    mVisiblePrimitiveIndices.clear();
    const auto& primitives = mScene->getPrimitives();
    mVisiblePrimitiveIndices.reserve(mVisiblePrimitives.size());
    for (const Primitive* targetPrimitive : mVisiblePrimitives)
    {
        for (uint32_t primitiveIndex = 0; primitiveIndex < primitives.size(); ++primitiveIndex)
        {
            if (primitives[primitiveIndex].get() == targetPrimitive)
            {
                mVisiblePrimitiveIndices.emplace_back(primitiveIndex);
                break;
            }
        }
    }
}

std::vector<SgLight>& View::getLights()
{
    if (!mScene)
    {
        static std::vector<SgLight> empty{};
        return empty;
    }
    return mScene->getLights();
}
AlphaMode View::getAlphaMode(const Primitive& primitive) const
{
    return static_cast<AlphaMode>(mMaterials[primitive.materialIndex].alphaMode);
}

std::vector<GltfMaterial> View::GetMMaterials() const
{
    return mMaterials;
}
void View::updateLight(bool updateAllLightBuffer)
{
    if (getLights().empty())
        return;
    std::vector<LightUib> lights;
    lights.reserve(getLights().size());
    for (const auto& light : getLights())
    {
        if (!isLightVisibleInRaster(light))
        {
            continue;
        }
        if (!isDirectLightType(light.type))
        {
            continue;
        }
        LightUib lightUib;
        switch (light.type)
        {
            case LIGHT_TYPE::Point:
                lightUib = {
                    .color     = glm::vec4(light.lightProperties.color, light.lightProperties.intensity),
                    .position  = glm::vec4(light.lightProperties.position, 1),
                    .direction = glm::vec4(0.0f),
                    .info      = glm::vec4(2)};
                break;
            case LIGHT_TYPE::Directional:
                lightUib = {
                    .color     = glm::vec4(light.lightProperties.color, light.lightProperties.intensity),
                    .direction = glm::vec4(light.lightProperties.direction, 1),
                    .info      = glm::vec4(1)};
                break;
            case LIGHT_TYPE::Spot:
            {
                const float innerCone = light.lightProperties.inner_cone_angle > 0.0f ? light.lightProperties.inner_cone_angle : glm::radians(18.0f);
                const float outerCone = light.lightProperties.outer_cone_angle > 0.0f ? light.lightProperties.outer_cone_angle : glm::radians(28.0f);
                const float innerCos  = std::cos(std::min(innerCone, outerCone));
                const float outerCos  = std::cos(std::max(innerCone, outerCone));
                lightUib              = {
                                 .color     = glm::vec4(light.lightProperties.color, light.lightProperties.intensity),
                                 .position  = glm::vec4(light.lightProperties.position, 1),
                                 .direction = glm::vec4(light.lightProperties.direction, light.lightProperties.range),
                                 .info      = glm::vec4(3, innerCos, 0, outerCos)};
            }
            break;
            default:
                break;//todo
        }
        lightUib.info.z = mShadowMode == ShadowMode::Disabled
                              ? -1.0f
                              : mShadowMode == ShadowMode::InlineRayTracing
                              ? (light.lightProperties.use_shadow ? 0.0f : -1.0f)
                              : static_cast<float>(light.lightProperties.shadow_index);
        if (light.type == LIGHT_TYPE::Directional)
        {
            uint32_t cascadeCount = 0;
            if ((mShadowMode == ShadowMode::ShadowMap || mShadowMode == ShadowMode::VirtualShadowMap) && light.lightProperties.shadow_index >= 0)
            {
                for (uint32_t i = 0; i < MAX_SHADOW_CASCADES; ++i)
                {
                    if (light.lightProperties.csm_desc.cascade_shadow_indices[i] >= 0.0f)
                    {
                        cascadeCount = i + 1;
                    }
                }
            }
            lightUib.info.w = static_cast<float>(cascadeCount);
        }
        lightUib.shadow_matrix         = light.lightProperties.shadow_matrix;
        lightUib.shadow_desc           = light.lightProperties.shadow_desc;
        lightUib.shadow_desc.padding.x = static_cast<float>(mShadowMode);
        lightUib.csm_desc              = light.lightProperties.csm_desc;
        lightUib.point_shadow_desc     = light.lightProperties.point_shadow_desc;
        lights.emplace_back(lightUib);
    }
    if (!updateAllLightBuffer)
    {
        auto& currentLightBuffer = mLightBuffer[g_context->getActiveFrameIndex()];
        currentLightBuffer->uploadData(lights.data(), lights.size() * sizeof(LightUib), 0);
    }
    else
    {
        for (uint32_t i = 0; i < g_context->getSwapChainImageCount(); i++)
        {
            mLightBuffer[i]->uploadData(lights.data(), lights.size() * sizeof(LightUib), 0);
        }
    }
    lightDirty = false;
}
