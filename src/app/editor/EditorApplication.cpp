#include "EditorApplication.h"

#include "Common/Config.h"
#include "Common/FIleUtils.h"
#include "Common/VkCommon.h"
#include "render_modules/raytracing/scene/RTSceneBuilder.h"
#include "imgui.h"

#include <utility>

namespace
{
    bool hasAllRTSceneFlags(RTSceneResourceFlags current, RTSceneResourceFlags requested)
    {
        const auto currentBits   = static_cast<uint32_t>(current);
        const auto requestedBits = static_cast<uint32_t>(requested);
        return (currentBits & requestedBits) == requestedBits;
    }

    std::string getCornellBoxPath(const RTConfing& config)
    {
        const std::string candidates[] = {
            "resources/cornellBox.gltf",
            "./resources/cornellBox.gltf",
            FileUtils::getResourcePath("cornellBox.gltf"),
            FileUtils::getResourcePath("/cornellBox.gltf"),
            config.getScenePath(),
        };

        for (const auto& candidate : candidates)
        {
            if (!candidate.empty() && FileUtils::fileExists(candidate))
            {
                return candidate;
            }
        }

        return config.getScenePath();
    }
}// namespace

EditorApplication::EditorApplication()
    : EditorApplication(std::string(RendererNames::Pbr))
{
}

EditorApplication::EditorApplication(std::string defaultRenderer)
    : Application(
          "YVK Editor",
          RTConfing(FileUtils::getResourcePath("render.json")).getWindowWidth(),
          RTConfing(FileUtils::getResourcePath("render.json")).getWindowHeight(),
          RTConfing(FileUtils::getResourcePath("render.json"))),
      mDefaultRendererName(std::move(defaultRenderer))
{
    for (const auto& descriptor : getRendererRegistry())
    {
        descriptor.configureEditor(*this);
    }
}

EditorApplication::~EditorApplication()
{
    if (device)
    {
        device->waitIdle();
    }
    mRTSceneEntry.reset();
    mRTSceneOwnerScene = nullptr;
    mRTSceneFlags      = RTSceneResourceFlags::None;
}

Device&                 EditorApplication::getDevice() { return *device; }
RenderContext&          EditorApplication::getRenderContext() { return *renderContext; }
Scene*                  EditorApplication::getScene() { return scene.get(); }
Camera&                 EditorApplication::getCamera() { return *camera; }
std::shared_ptr<Camera> EditorApplication::getCameraHandle() { return camera; }
View*                   EditorApplication::getView() { return view.get(); }
Gui*                    EditorApplication::getGui() { return gui.get(); }
RTConfing&              EditorApplication::getConfig() { return config; }
const RTConfing&        EditorApplication::getConfig() const { return config; }

EditorRenderer& EditorApplication::ensureRendererInitialized(int index)
{
    if (!mRenderers[index])
    {
        mRenderers[index] = getRendererRegistry()[index].create();
        mRenderers[index]->initialize(*this);
        if (scene && scene->getLoadCompleteInfo().GetSceneLoaded())
        {
            mRenderers[index]->onSceneLoaded(*this);
        }
    }
    return *mRenderers[index];
}

EditorRenderer& EditorApplication::currentRenderer()
{
    return ensureRendererInitialized(mCurrentRendererIndex);
}

const EditorRenderer& EditorApplication::currentRenderer() const
{
    return *mRenderers[mCurrentRendererIndex];
}

void EditorApplication::initializeRendererMetadata()
{
    mRenderers.clear();
    mRenderers.resize(getRendererRegistry().size());
    mRendererNames.clear();
    mRendererTargetExtents.clear();
    mRendererTargetExtents.resize(getRendererRegistry().size());
    for (const auto& descriptor : getRendererRegistry())
    {
        mRendererNames.emplace_back(std::string(descriptor.name));
    }

    for (int i = 0; i < static_cast<int>(mRendererNames.size()); ++i)
    {
        if (mRendererNames[i] == mDefaultRendererName)
        {
            mCurrentRendererIndex = i;
            break;
        }
    }
}

void EditorApplication::setupEditorSceneLoading()
{
    sceneLoadingConfig                         = {};
    sceneLoadingConfig.requiredVertexAttribute = {POSITION_ATTRIBUTE_NAME, INDEX_ATTRIBUTE_NAME, NORMAL_ATTRIBUTE_NAME, TEXCOORD_ATTRIBUTE_NAME};
    sceneLoadingConfig.enableMergeDrawCalls    = false;
    sceneLoadingConfig.indexType               = VK_INDEX_TYPE_UINT32;
    sceneLoadingConfig.bufferAddressAble       = true;
    sceneLoadingConfig.bufferForAccel          = true;
    sceneLoadingConfig.bufferForStorage        = true;
    sceneLoadingConfig.loadLight               = true;
}

std::string EditorApplication::resolveDefaultScenePath() const
{
    return config.getScenePath().empty() ? getCornellBoxPath(config) : config.getScenePath();
}

void EditorApplication::selectRenderer(int index)
{
    if (index < 0 || index >= static_cast<int>(mRenderers.size()) || index == mCurrentRendererIndex)
    {
        return;
    }

    mPendingRendererIndex = index;
}

void EditorApplication::activateRenderer(int index)
{
    if (index < 0 || index >= static_cast<int>(mRenderers.size()) || index == mCurrentRendererIndex)
    {
        return;
    }

    mCurrentRendererIndex = index;
    mPresentTexture       = RENDER_VIEW_PORT_IMAGE_NAME;
    auto& renderer        = ensureRendererInitialized(mCurrentRendererIndex);
    renderer.onActivated(*this);

    if (scene && scene->getLoadCompleteInfo().GetSceneLoaded())
    {
        const VkExtent2D extent = getRenderContext().getViewPortExtent();
        renderer.onResize(*this, extent.width, extent.height);
        mRendererTargetExtents[mCurrentRendererIndex] = extent;
    }
}

void EditorApplication::applyPendingRendererSelection()
{
    if (!mPendingRendererIndex)
    {
        return;
    }

    const int index = *mPendingRendererIndex;
    mPendingRendererIndex.reset();

    if (index < 0 || index >= static_cast<int>(mRenderers.size()) || index == mCurrentRendererIndex)
    {
        return;
    }

    getDevice().waitIdle();
    activateRenderer(index);
}

void EditorApplication::update()
{
    applyPendingRendererSelection();
    Application::update();
}

void EditorApplication::prepare()
{
    Application::prepare();
    initializeRendererMetadata();
    setupEditorSceneLoading();
    mCurrentScenePath = resolveDefaultScenePath();
    loadScene(mCurrentScenePath);
    ensureRendererInitialized(mCurrentRendererIndex).onActivated(*this);
}

void EditorApplication::finalizeSceneLoaded()
{
    Application::onSceneLoaded();
}

RTSceneEntry* EditorApplication::requestRTSceneEntry(RTSceneResourceFlags flags)
{
    Scene* currentScene = getScene();
    if (!currentScene || flags == RTSceneResourceFlags::None)
    {
        return nullptr;
    }

    const bool sceneChanged = mRTSceneOwnerScene != currentScene;
    const bool missingEntry = !mRTSceneEntry;
    const bool missingFlags = !hasAllRTSceneFlags(mRTSceneFlags, flags);
    if (sceneChanged || missingEntry || missingFlags)
    {
        getDevice().waitIdle();
        mRTSceneEntry      = RTSceneBuilder::build(getDevice(), *currentScene, flags);
        mRTSceneOwnerScene = currentScene;
        mRTSceneFlags      = flags;
    }

    return mRTSceneEntry.get();
}

void EditorApplication::invalidateRTSceneEntry()
{
    getDevice().waitIdle();
    mRTSceneEntry.reset();
    mRTSceneOwnerScene = nullptr;
    mRTSceneFlags      = RTSceneResourceFlags::None;
}

void EditorApplication::onSceneLoaded()
{
    invalidateRTSceneEntry();
    for (auto& extent : mRendererTargetExtents)
    {
        extent.reset();
    }
    auto& renderer = currentRenderer();
    renderer.onSceneLoaded(*this);

    const VkExtent2D extent = getRenderContext().getViewPortExtent();
    renderer.onResize(*this, extent.width, extent.height);
    mRendererTargetExtents[mCurrentRendererIndex] = extent;
}

void EditorApplication::onResize(uint32_t width, uint32_t height)
{
    Application::onResize(width, height);
}

void EditorApplication::onRenderTargetResize(uint32_t width, uint32_t height)
{
    if (mCurrentRendererIndex < 0 || mCurrentRendererIndex >= static_cast<int>(mRenderers.size()))
    {
        return;
    }

    if (!scene || !scene->getLoadCompleteInfo().GetSceneLoaded())
    {
        return;
    }

    auto& renderer = ensureRendererInitialized(mCurrentRendererIndex);
    renderer.onResize(*this, width, height);
    mRendererTargetExtents[mCurrentRendererIndex] = VkExtent2D{width, height};
}

void EditorApplication::drawFrame(RenderGraph& renderGraph)
{
    currentRenderer().render(*this, renderGraph);
}

void EditorApplication::onUpdateGUI()
{
    ImGui::Text("Renderer Count: %d", static_cast<int>(mRendererNames.size()));
    if (!mRendererNames.empty())
    {
        if (mCurrentRendererIndex < 0 || mCurrentRendererIndex >= static_cast<int>(mRendererNames.size()))
        {
            mCurrentRendererIndex = 0;
        }

        const char* preview = mRendererNames[mCurrentRendererIndex].c_str();
        if (ImGui::BeginCombo("Renderer###renderer_select_combo", preview))
        {
            for (int i = 0; i < static_cast<int>(mRendererNames.size()); ++i)
            {
                const bool isSelected = (i == mCurrentRendererIndex);
                if (ImGui::Selectable(mRendererNames[i].c_str(), isSelected))
                {
                    selectRenderer(i);
                }
                if (isSelected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
    }

    ImGui::Text("Current: %s", mRendererNames.empty() ? "<none>" : mRendererNames[mCurrentRendererIndex].c_str());
    ImGui::Text("Scene: %s", mCurrentScenePath.empty() ? "<none>" : mCurrentScenePath.c_str());
    if (ImGui::Button("Reload Scene") && !mCurrentScenePath.empty())
    {
        loadScene(mCurrentScenePath);
    }
    ImGui::Separator();
    currentRenderer().updateGui(*this);
}

std::string EditorApplication::getLdrImageToSave()
{
    return currentRenderer().getLdrImageToSave();
}

std::string EditorApplication::getHdrImageToSave()
{
    return currentRenderer().getHdrImageToSave();
}
