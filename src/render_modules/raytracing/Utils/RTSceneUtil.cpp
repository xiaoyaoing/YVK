#include "RTSceneUtil.h"

#include "../scene/RTSceneBuilder.h"

std::shared_ptr<RTSceneEntry> RTSceneUtil::convertScene(Device& device, Scene& scene)
{
    return RTSceneBuilder::build(device, scene);
}
