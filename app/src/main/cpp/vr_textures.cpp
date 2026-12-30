#include "vr_textures.h"

#include <cstring>
#include <vector>

extern "C" {
#include "doomtype.h"
#include "i_swap.h"
#include "r_data.h"
#include "r_state.h"
#include "v_patch.h"
#include "w_wad.h"
#include "z_zone.h"

int VR_GetNumTextures(void);
void VR_GetTextureDimensions(int texnum, int* out_w, int* out_h);
void VR_RenderTextureRGBA(int texnum, const uint8_t* palette_rgb, uint8_t* out_rgba);
}

namespace vr {

void TextureCache::InitPalette() {
    if (paletteLoaded_) return;
    int lump = W_CheckNumForName(const_cast<char*>("PLAYPAL"));
    if (lump >= 0) {
        const uint8_t* pal = static_cast<const uint8_t*>(W_CacheLumpNum(lump, PU_CACHE));
        std::memcpy(palette_, pal, 256 * 3);
        paletteLoaded_ = true;
    } else {
        for (int i = 0; i < 256; ++i) {
            palette_[i * 3 + 0] = static_cast<uint8_t>(i);
            palette_[i * 3 + 1] = static_cast<uint8_t>(i);
            palette_[i * 3 + 2] = static_cast<uint8_t>(i);
        }
        paletteLoaded_ = true;
    }
}

void TextureCache::ClearAll() {
    for (auto& kv : wallCache_) {
        if (kv.second.id) glDeleteTextures(1, &kv.second.id);
    }
    for (auto& kv : flatCache_) {
        if (kv.second.id) glDeleteTextures(1, &kv.second.id);
    }
    for (auto& kv : spriteCache_) {
        if (kv.second.id) glDeleteTextures(1, &kv.second.id);
    }
    wallCache_.clear();
    flatCache_.clear();
    spriteCache_.clear();

    if (whiteTex_) {
        glDeleteTextures(1, &whiteTex_);
        whiteTex_ = 0;
    }
}

GLuint TextureCache::GetWhiteTexture() {
    if (whiteTex_ != 0) return whiteTex_;
    uint8_t px[4] = {255, 255, 255, 255};
    whiteTex_ = UploadRGBA(1, 1, px, true);
    return whiteTex_;
}

GLuint TextureCache::UploadRGBA(int w, int h, const uint8_t* rgba, bool clampToEdge) {
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glGenerateMipmap(GL_TEXTURE_2D);

    // Crisp retro pixel look with smooth distance mipmapping to prevent VR shimmering/aliasing
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, clampToEdge ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, clampToEdge ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    return tex;
}

const GLTextureInfo& TextureCache::GetWallTexture(int texNum) {
    InitPalette();
    auto it = wallCache_.find(texNum);
    if (it != wallCache_.end()) return it->second;

    GLTextureInfo info{};
    int w = 0, h = 0;
    VR_GetTextureDimensions(texNum, &w, &h);
    if (w > 0 && h > 0) {
        std::vector<uint8_t> rgba(static_cast<size_t>(w) * static_cast<size_t>(h) * 4, 0);
        VR_RenderTextureRGBA(texNum, palette_, rgba.data());

        bool hasAlpha = false;
        for (size_t i = 3; i < rgba.size(); i += 4) {
            if (rgba[i] < 255) {
                hasAlpha = true;
                break;
            }
        }
        info.id = UploadRGBA(w, h, rgba.data(), false);
        info.width = w;
        info.height = h;
        info.hasAlpha = hasAlpha;
    } else {
        info.id = GetWhiteTexture();
        info.width = 64;
        info.height = 64;
    }

    auto [inserted, _] = wallCache_.emplace(texNum, info);
    return inserted->second;
}

const GLTextureInfo& TextureCache::GetFlatTexture(int flatNum) {
    InitPalette();
    auto it = flatCache_.find(flatNum);
    if (it != flatCache_.end()) return it->second;

    GLTextureInfo info{};
    info.width = 64;
    info.height = 64;

    int lump = firstflat + flatNum;
    if (lump >= 0 && lump < static_cast<int>(numlumps) && W_LumpLength(lump) >= 4096) {
        const uint8_t* flat = static_cast<const uint8_t*>(W_CacheLumpNum(lump, PU_CACHE));
        uint8_t rgba[64 * 64 * 4];
        for (int i = 0; i < 4096; ++i) {
            uint8_t idx = flat[i];
            rgba[i * 4 + 0] = palette_[idx * 3 + 0];
            rgba[i * 4 + 1] = palette_[idx * 3 + 1];
            rgba[i * 4 + 2] = palette_[idx * 3 + 2];
            rgba[i * 4 + 3] = 255;
        }
        info.id = UploadRGBA(64, 64, rgba, false);
    } else {
        info.id = GetWhiteTexture();
    }

    auto [inserted, _] = flatCache_.emplace(flatNum, info);
    return inserted->second;
}

const GLTextureInfo& TextureCache::GetSpriteTexture(int lumpNum) {
    InitPalette();
    auto it = spriteCache_.find(lumpNum);
    if (it != spriteCache_.end()) return it->second;

    GLTextureInfo info{};
    if (lumpNum >= 0 && lumpNum < static_cast<int>(numlumps)) {
        const patch_t* patch = static_cast<const patch_t*>(W_CacheLumpNum(lumpNum, PU_CACHE));
        int w = SHORT(patch->width);
        int h = SHORT(patch->height);
        info.width = w;
        info.height = h;
        info.leftOffset = SHORT(patch->leftoffset);
        info.topOffset = SHORT(patch->topoffset);
        info.hasAlpha = true;

        if (w > 0 && h > 0 && w <= 1024 && h <= 1024) {
            std::vector<uint8_t> rgba(static_cast<size_t>(w) * static_cast<size_t>(h) * 4, 0);
            for (int x = 0; x < w; ++x) {
                const column_t* col = reinterpret_cast<const column_t*>(
                    reinterpret_cast<const uint8_t*>(patch) + LONG(patch->columnofs[x]));
                int prevDelta = -1;
                while (col->topdelta != 0xff) {
                    int top = col->topdelta;
                    if (top <= prevDelta) top += prevDelta;
                    prevDelta = top;
                    const uint8_t* src = reinterpret_cast<const uint8_t*>(col) + 3;
                    for (int j = 0; j < col->length; ++j) {
                        int y = top + j;
                        if (y >= 0 && y < h) {
                            uint8_t idx = src[j];
                            uint8_t* dst = rgba.data() + (static_cast<size_t>(y) * w + x) * 4;
                            dst[0] = palette_[idx * 3 + 0];
                            dst[1] = palette_[idx * 3 + 1];
                            dst[2] = palette_[idx * 3 + 2];
                            dst[3] = 255;
                        }
                    }
                    col = reinterpret_cast<const column_t*>(
                        reinterpret_cast<const uint8_t*>(col) + col->length + 4);
                }
            }
            info.id = UploadRGBA(w, h, rgba.data(), true);
        } else {
            info.id = GetWhiteTexture();
        }
    } else {
        info.id = GetWhiteTexture();
    }

    auto [inserted, _] = spriteCache_.emplace(lumpNum, info);
    return inserted->second;
}

} // namespace vr
