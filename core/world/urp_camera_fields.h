#pragma once

#include <array>

namespace shared_engine {

// Keep the special color and opaque texture overrides named. Their meaning
// must not depend on the ordering of unrelated post-processing settings.
struct UrpCameraFields {
    void* volumeLayerMask{};
    std::array<void*, 9> flags{};
    void* requiresColorTexture{};
    void* depthTextureOption{};
    void* opaqueTextureOption{};
    std::array<void*, 5> modes{};

    template<class Lookup>
    static UrpCameraFields Read(Lookup lookup) {
        return {
            lookup("m_VolumeLayerMask"),
            {lookup("m_RenderShadows"), lookup("m_RenderPostProcessing"), lookup("m_StopNaN"),
             lookup("m_Dithering"), lookup("m_ClearDepth"), lookup("m_AllowXRRendering"),
             lookup("m_AllowHDROutput"), lookup("m_UseScreenCoordOverride"), lookup("m_RequiresDepthTexture")},
            lookup("m_RequiresColorTexture"),
            lookup("m_RequiresDepthTextureOption"),
            lookup("m_RequiresOpaqueTextureOption"),
            {lookup("m_CameraType"), lookup("m_RendererIndex"), lookup("m_VolumeFrameworkUpdateModeOption"),
             lookup("m_Antialiasing"), lookup("m_AntialiasingQuality")}
        };
    }

    bool Complete() const noexcept {
        if (!volumeLayerMask || !requiresColorTexture || !depthTextureOption || !opaqueTextureOption) return false;
        for (auto* field : flags) if (!field) return false;
        for (auto* field : modes) if (!field) return false;
        return true;
    }
};

} // namespace shared_engine
