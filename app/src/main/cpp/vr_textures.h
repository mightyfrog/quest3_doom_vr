#pragma once

#include <GLES3/gl3.h>
#include <cstdint>
#include <unordered_map>

namespace vr {

struct GLTextureInfo {
    GLuint id = 0;
    int width = 0;
    int height = 0;
    int leftOffset = 0;
    int topOffset = 0;
    bool hasAlpha = false;
};

class TextureCache {
public:
    void InitPalette();
    void ClearAll();

    // Wall texture from Doom textures[] index (already translated if animated)
    const GLTextureInfo& GetWallTexture(int texNum);

    // 64x64 flat texture from Doom flat index (relative to firstflat)
    const GLTextureInfo& GetFlatTexture(int flatNum);

    // Sprite patch from Doom lump index (firstspritelump + sf->lump[rot])
    const GLTextureInfo& GetSpriteTexture(int lumpNum);

    // Fallback 1x1 white texture for untextured 3D geometry (weapons, laser, etc.)
    GLuint GetWhiteTexture();

    const uint8_t* GetPaletteRGB() const { return palette_; }

private:
    GLuint UploadRGBA(int w, int h, const uint8_t* rgba, bool clampToEdge);

    uint8_t palette_[256 * 3]{};
    bool paletteLoaded_ = false;
    GLuint whiteTex_ = 0;

    std::unordered_map<int, GLTextureInfo> wallCache_;
    std::unordered_map<int, GLTextureInfo> flatCache_;
    std::unordered_map<int, GLTextureInfo> spriteCache_;
};

} // namespace vr
