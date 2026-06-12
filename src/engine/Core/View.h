#pragma once
#include "rhi/Core/Buffer.h"
// #include "RenderContext.h"
#include "Scene/Compoments/Camera.h"
#include "Scene/Compoments/RenderPrimitive.h"
#include "Scene/Compoments/SgLight.h"

class CommandBuffer;
class CommandRecorder;
struct GltfMaterial;
class Scene;
class Texture;
class ImageView;
class Sampler;
struct Accel;

enum AlphaMode
{
    OPAQUE = 0,
    MASK,
    BLEND
};

class View
{
public:
    View(Device& device);
    void  setScene(Scene* scene);
    void  setCamera(const Camera* camera);
    View& bindViewBuffer(CommandRecorder& recorder);
    View& bindViewShading(CommandRecorder& recorder);
    int   bindTexture(const ImageView& imageView, const Sampler& sampler);
    View& bindViewGeom(CommandRecorder& recorder);

    void drawPrimitives(CommandRecorder& recorder);

    using PrimitiveSelectFunc = std::function<bool(const Primitive& primitive)>;
    void drawPrimitives(CommandRecorder& recorder, const PrimitiveSelectFunc& selectFunc, bool forceSelect = false);

    void       drawPrimitivesUseSeparateBuffers(CommandRecorder& recorder);
    void       setLightDirty(bool dirty) { lightDirty = dirty; }
    ShadowMode getShadowMode() const { return mShadowMode; }
    void       setShadowMode(ShadowMode mode);
    void       setInlineRayTracingTlas(const Accel* tlas) { mInlineRayTracingTlas = tlas; }

    void updateGui();
    void perFrameUpdate();

    const Camera* getCamera() const;

    using PrimitiveCallBack = std::function<void(Primitive& primitive)>;
    void                    IteratorPrimitives(const PrimitiveCallBack& callback) const;
    std::vector<Primitive*> getMVisiblePrimitives() const;
    void                    setMVisiblePrimitives(const std::vector<Primitive*>& mVisiblePrimitives);
    std::vector<SgLight>&   getLights();
    Scene*                  getScene() { return mScene; }
    const Scene*            getScene() const { return mScene; }

    AlphaMode                 getAlphaMode(const Primitive& primitive) const;
    std::vector<GltfMaterial> GetMMaterials() const;

protected:
    struct PerViewUnifom
    {
        glm::mat4 view_proj;
        glm::mat4 inv_view_proj;
        glm::mat4 proj;
        glm::mat4 view;
        glm::mat4 inv_proj;
        glm::mat4 inv_view;

        glm::vec3 camera_pos;
        uint32_t  light_count;

        glm::ivec2 resolution;
        glm::ivec2 inv_resolution;

        float roughnessScale    = 1.f;
        float normalScale       = 1.f;
        float roughnessOverride = -1.f;
        int   overrideRoughness = 0;

        bool operator!=(const PerViewUnifom& other) const
        {
            return memcmp(this, &other, sizeof(PerViewUnifom)) != 0;
        }
    };

    struct ExternalTextureBinding
    {
        const ImageView* imageView{nullptr};
        const Sampler*   sampler{nullptr};
    };

protected:
    void updateLight(bool updateAllLightBuffer = false);

    const Camera*                        mCamera{nullptr};
    std::vector<uint32_t>                mVisiblePrimitiveIndices;
    std::vector<uint32_t>                mSceneTextureIndices;
    std::vector<ExternalTextureBinding>  mExternalTextureBindings;
    std::vector<GltfMaterial>            mMaterials;
    Scene*                               mScene{nullptr};
    Device&                              mDevice;
    std::unique_ptr<Buffer>              mPerViewBuffer;
    std::unique_ptr<Buffer>              mMaterialBuffer;
    VkDeviceSize                         mMaterialBufferSize{0};
    PerViewUnifom                        mPerViewUniform;
    std::vector<std::unique_ptr<Buffer>> mLightBuffer;

    bool         lightDirty{false};
    ShadowMode   mShadowMode{ShadowMode::ShadowMap};
    const Accel* mInlineRayTracingTlas{nullptr};
};
