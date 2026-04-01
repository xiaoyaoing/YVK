#include "RayTracingEditorRenderer.h"

#include "app/editor/EditorApplication.h"

RTRenderer& RayTracingEditorRendererBase::renderer() {
    return *mRenderer;
}

const RTRenderer& RayTracingEditorRendererBase::renderer() const {
    return *mRenderer;
}

void RayTracingEditorRendererBase::initialize(EditorApplication& editor) {
    mConfig = editor.getConfig();
    mRenderer = createRenderer();
    mRenderer->initialize(editor.getDevice(), mConfig);
}

void RayTracingEditorRendererBase::onActivated(EditorApplication&) {
    g_context->setFlipViewport(false);
}

void RayTracingEditorRendererBase::onSceneLoaded(EditorApplication& editor) {
    editor.finalizeSceneLoaded();
    renderer().onSceneLoaded(editor.getDevice(), *editor.getScene());
}

void RayTracingEditorRendererBase::onResize(EditorApplication&, uint32_t width, uint32_t height) {
    renderer().onResize(width, height);
}

void RayTracingEditorRendererBase::render(EditorApplication& editor, RenderGraph& renderGraph) {
    renderer().render(renderGraph, editor.getCamera());
}

void RayTracingEditorRendererBase::updateGui(EditorApplication&) {
    renderer().updateGui();
}

std::string RayTracingEditorRendererBase::getHdrImageToSave() const {
    return renderer().getHdrImageToSave();
}

std::unique_ptr<RTRenderer> PathTracingEditorRenderer::createRenderer() const {
    return std::make_unique<PathTracingRTRenderer>();
}

std::unique_ptr<RTRenderer> DDGIEditorRenderer::createRenderer() const {
    return std::make_unique<DDGIRTRenderer>();
}

std::unique_ptr<RTRenderer> RestirDIEditorRenderer::createRenderer() const {
    return std::make_unique<RestirDIRTRenderer>();
}
