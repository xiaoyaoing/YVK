#pragma once

#include "Common/RTConfing.h"
#include "Scene/SceneLoader/SceneLoadingConfig.h"
#include "../Integrators/Integrator.h"
#include "../scene/RTScene.h"

#include <memory>
#include <string>

class Device;
class RenderGraph;
class Scene;
class Camera;
class View;

class RTRenderer
{
public:
    virtual ~RTRenderer() = default;

    void        initialize(Device& device, const RTConfing& config);
    void        onSceneLoaded(Device& device, RTSceneEntry& rtSceneEntry, View* view);
    void        onResize(uint32_t width, uint32_t height);
    void        render(RenderGraph& renderGraph, Camera& camera);
    void        updateGui();
    void        configureSceneLoading(SceneLoadingConfig& sceneLoadingConfig, const RTConfing& config) const;
    std::string getHdrImageToSave() const;

    virtual const char*          getName() const = 0;
    virtual EIntegraotrType      getType() const = 0;
    virtual RTSceneResourceFlags getSceneResourceFlags() const { return RTSceneResourceFlags::Full; }

protected:
    virtual std::unique_ptr<Integrator> createIntegrator(Device& device, const RTConfing& config) const = 0;

private:
    std::unique_ptr<Integrator>   integrator;
    SceneUbo                      sceneUbo{};
    SceneUbo                      lastFrameSceneUbo{};
    RTSceneEntry*                 rtSceneEntry{nullptr};
};

class PathTracingRTRenderer final : public RTRenderer
{
public:
    const char*     getName() const override { return "Path Tracing"; }
    EIntegraotrType getType() const override { return ePathTracing; }

protected:
    std::unique_ptr<Integrator> createIntegrator(Device& device, const RTConfing& config) const override;
};

class DDGIRTRenderer final : public RTRenderer
{
public:
    const char*     getName() const override { return "DDGI"; }
    EIntegraotrType getType() const override { return eDDGI; }

protected:
    std::unique_ptr<Integrator> createIntegrator(Device& device, const RTConfing& config) const override;
};

class RestirDIRTRenderer final : public RTRenderer
{
public:
    const char*     getName() const override { return "ReSTIR DI"; }
    EIntegraotrType getType() const override { return eRestirDI; }

protected:
    std::unique_ptr<Integrator> createIntegrator(Device& device, const RTConfing& config) const override;
};
