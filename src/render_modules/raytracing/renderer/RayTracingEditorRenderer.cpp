#include "RayTracingEditorRenderer.h"

#include "app/editor/EditorApplication.h"
#include "Scene/RuntimeSceneManager.h"

#include <algorithm>
#include <cctype>

RTRenderer& RayTracingEditorRendererBase::renderer()
{
    return *mRenderer;
}

const RTRenderer& RayTracingEditorRendererBase::renderer() const
{
    return *mRenderer;
}

void RayTracingEditorRendererBase::markSceneBound(Scene* scene)
{
    mBoundScene = scene;
}

bool RayTracingEditorRendererBase::needsSceneBinding(Scene* scene) const
{
    return scene != nullptr && mBoundScene != scene;
}

void RayTracingEditorRendererBase::initialize(EditorApplication& editor)
{
    mConfig   = editor.getConfig();
    mRenderer = createRenderer();
    mRenderer->initialize(editor.getDevice(), mConfig);
}

void RayTracingEditorRendererBase::onActivated(EditorApplication& editor)
{
    g_context->setFlipViewport(false);
    Scene* scene = editor.getScene();
    if (scene && scene->getLoadCompleteInfo().GetSceneLoaded() && needsSceneBinding(scene))
    {
        onSceneLoaded(editor);
    }
}

void RayTracingEditorRendererBase::onSceneLoaded(EditorApplication& editor)
{
    if (!editor.isSceneFinalized())
    {
        editor.finalizeSceneLoaded();
    }
    Scene* scene = editor.getScene();
    RTSceneEntry* entry = editor.requestRTSceneEntry(renderer().getSceneResourceFlags());
    if (!entry)
    {
        return;
    }
    renderer().onSceneLoaded(editor.getDevice(), *entry, editor.getView());
    markSceneBound(scene);
}

void RayTracingEditorRendererBase::onResize(EditorApplication&, uint32_t width, uint32_t height)
{
    renderer().onResize(width, height);
}

void RayTracingEditorRendererBase::render(EditorApplication& editor, RenderGraph& renderGraph)
{
    renderer().render(renderGraph, editor.getCamera());
}

void RayTracingEditorRendererBase::updateGui(EditorApplication&)
{
    renderer().updateGui();
}

std::string RayTracingEditorRendererBase::getHdrImageToSave() const
{
    return renderer().getHdrImageToSave();
}

std::unique_ptr<RTRenderer> PathTracingEditorRenderer::createRenderer() const
{
    return std::make_unique<PathTracingRTRenderer>();
}

std::unique_ptr<RTRenderer> DDGIEditorRenderer::createRenderer() const
{
    return std::make_unique<DDGIRTRenderer>();
}

void RestirDIEditorRenderer::onSceneLoaded(EditorApplication& editor)
{
    if (!editor.isSceneFinalized())
    {
        editor.finalizeSceneLoaded();
    }

    Scene* scene = editor.getScene();
    if (scene)
    {
        std::string lowerPath = scene->getPath().string();
        std::transform(lowerPath.begin(), lowerPath.end(), lowerPath.begin(), [](unsigned char c)
                       { return static_cast<char>(std::tolower(c)); });
        if (lowerPath.find("sponza") != std::string::npos)
        {
            RuntimeSceneManager::addSponzaRestirPointLight(*scene);
            editor.invalidateRTSceneEntry();
        }
    }

    RTSceneEntry* entry = editor.requestRTSceneEntry(renderer().getSceneResourceFlags());
    if (!entry)
    {
        return;
    }
    renderer().onSceneLoaded(editor.getDevice(), *entry, editor.getView());
    markSceneBound(scene);
}

std::unique_ptr<RTRenderer> RestirDIEditorRenderer::createRenderer() const
{
    return std::make_unique<RestirDIRTRenderer>();
}
