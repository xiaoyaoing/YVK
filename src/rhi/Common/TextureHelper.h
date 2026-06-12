#pragma once

class SgImage;
namespace TextureHelper
{
    void           Initialize();
    void           Deinitialize();
    const SgImage* GetLogo();
    const SgImage* GetBlueNoise();

}// namespace TextureHelper
