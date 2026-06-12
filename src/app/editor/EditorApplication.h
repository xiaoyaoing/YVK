#pragma once

#include "app/App/Application.h"
#include "Renderer.h"
#include "RendererRegistry.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <cstdint>

enum class RTSceneResourceFlags : uint32_t;
struct RTSceneEntry;

class EditorApplication : public Application
{
public:
    EditorApplication();
    explicit EditorApplication(std::string defaultRenderer);
    ~EditorApplication() override;

    void        prepare() override;
    void        onSceneLoaded() override;
    void        onResize(uint32_t width, uint32_t height) override;
    void        onRenderTargetResize(uint32_t width, uint32_t height) override;
    void        onUpdateGUI() override;
    void        drawFrame(RenderGraph& renderGraph) override;
    std::string getLdrImageToSave() override;
    std::string getHdrImageToSave() override;

    Device&                 getDevice();
    RenderContext&          getRenderContext();
    Scene*                  getScene();
    Camera&                 getCamera();
    std::shared_ptr<Camera> getCameraHandle();
    View*                   getView();
    Gui*                    getGui();
    RTConfing&              getConfig();
    const RTConfing&        getConfig() const;
    bool                    isSceneFinalized() const { return !sceneFirstLoad; }

    void requireDeviceExtension(const char* extension, bool optional = true) { addDeviceExtension(extension, optional); }
    void requireInstanceExtension(const char* extension, bool optional = true) { addInstanceExtension(extension, optional); }

    void finalizeSceneLoaded();
    RTSceneEntry* requestRTSceneEntry(RTSceneResourceFlags flags);
    void          invalidateRTSceneEntry();

protected:
    void update() override;

private:
    EditorRenderer&       currentRenderer();
    const EditorRenderer& currentRenderer() const;
    EditorRenderer&       ensureRendererInitialized(int index);
    void                  initializeRendererMetadata();
    void                  selectRenderer(int index);
    void                  applyPendingRendererSelection();
    void                  activateRenderer(int index);
    std::string           resolveDefaultScenePath() const;
    void                  setupEditorSceneLoading();

    std::vector<std::unique_ptr<EditorRenderer>> mRenderers;
    std::vector<std::string>                     mRendererNames;
    std::vector<std::optional<VkExtent2D>>       mRendererTargetExtents;
    int                                          mCurrentRendererIndex = 0;
    std::optional<int>                           mPendingRendererIndex;
    Scene*                                       mRTSceneOwnerScene{nullptr};
    RTSceneResourceFlags                         mRTSceneFlags{};
    std::shared_ptr<RTSceneEntry>                mRTSceneEntry{nullptr};
    std::string                                  mCurrentScenePath;
    std::string                                  mDefaultRendererName;
};
