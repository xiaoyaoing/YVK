#pragma once

#include "../scene/RTScene.h"

class RTSceneUtil {
public:
    static std::shared_ptr<RTSceneEntry> convertScene(Device& device, Scene& scene);
};
