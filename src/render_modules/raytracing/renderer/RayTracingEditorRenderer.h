#pragma once

#include "app/editor/Renderer.h"
#include "RayTracingRenderer.h"

class Scene;

class RayTracingEditorRendererBase : public EditorRenderer
{
public:
    void        initialize(EditorApplication& editor) override;
    void        onActivated(EditorApplication& editor) override;
    void        onSceneLoaded(EditorApplication& editor) override;
    void        onResize(EditorApplication& editor, uint32_t width, uint32_t height) override;
    void        render(EditorApplication& editor, RenderGraph& renderGraph) override;
    void        updateGui(EditorApplication& editor) override;
    std::string getHdrImageToSave() const override;

protected:
    virtual std::unique_ptr<RTRenderer> createRenderer() const = 0;
    RTRenderer&                         renderer();
    const RTRenderer&                   renderer() const;
    void                                markSceneBound(Scene* scene);
    bool                                needsSceneBinding(Scene* scene) const;

private:
    std::unique_ptr<RTRenderer> mRenderer;
    RTConfing                   mConfig;
    Scene*                      mBoundScene{nullptr};
};

class PathTracingEditorRenderer final : public RayTracingEditorRendererBase
{
public:
    std::string_view getName() const override { return "Path Tracing"; }

protected:
    std::unique_ptr<RTRenderer> createRenderer() const override;
};

class DDGIEditorRenderer final : public RayTracingEditorRendererBase
{
public:
    std::string_view getName() const override { return "DDGI"; }

protected:
    std::unique_ptr<RTRenderer> createRenderer() const override;
};

class RestirDIEditorRenderer final : public RayTracingEditorRendererBase
{
public:
    std::string_view getName() const override { return "ReSTIR DI"; }
    void             onSceneLoaded(EditorApplication& editor) override;

protected:
    std::unique_ptr<RTRenderer> createRenderer() const override;
};
