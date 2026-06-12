#pragma once

#include "RTScene.h"

class RTSceneBuilder
{
public:
    static std::shared_ptr<RTSceneEntry> build(Device& device, Scene& scene);
    static std::shared_ptr<RTSceneEntry> build(Device& device, Scene& scene, RTSceneResourceFlags flags);
    static std::shared_ptr<RTSceneEntry> buildAccelerationOnly(Device& device, Scene& scene);
    static void                          syncLights(Device& device, RTSceneEntry& entry);
};
