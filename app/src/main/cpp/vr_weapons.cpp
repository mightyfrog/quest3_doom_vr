#include "vr_weapons.h"

#include <android/log.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

extern "C" {
#include "doomstat.h"
#include "doomtype.h"
#include "i_swap.h"
#include "p_pspr.h"
#include "r_state.h"
#include "v_patch.h"
#include "w_wad.h"
#include "z_zone.h"
}

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "QuestDoomVR", __VA_ARGS__)

namespace vr {

namespace {

constexpr float kPixelSize = 0.0022f; // 2.2 mm per Doom weapon sprite pixel

Vec3 TransformPoint(const Mat4& m, const Vec3& p) {
    return {
        m.m[0] * p.x + m.m[4] * p.y + m.m[8] * p.z + m.m[12],
        m.m[1] * p.x + m.m[5] * p.y + m.m[9] * p.z + m.m[13],
        m.m[2] * p.x + m.m[6] * p.y + m.m[10] * p.z + m.m[14]
    };
}

inline float SrgbToLinear(uint8_t c) {
    return std::pow(static_cast<float>(c) / 255.0f, 2.2f);
}

inline void PushVoxelQuad(std::vector<ColorVertex>& out,
                          const Vec3& p0, const Vec3& p1,
                          const Vec3& p2, const Vec3& p3,
                          float r, float g, float b, float shade) {
    const float cr = std::min(1.0f, r * shade);
    const float cg = std::min(1.0f, g * shade);
    const float cb = std::min(1.0f, b * shade);
    out.push_back({p0.x, p0.y, p0.z, cr, cg, cb, 1.0f});
    out.push_back({p1.x, p1.y, p1.z, cr, cg, cb, 1.0f});
    out.push_back({p2.x, p2.y, p2.z, cr, cg, cb, 1.0f});
    out.push_back({p0.x, p0.y, p0.z, cr, cg, cb, 1.0f});
    out.push_back({p2.x, p2.y, p2.z, cr, cg, cb, 1.0f});
    out.push_back({p3.x, p3.y, p3.z, cr, cg, cb, 1.0f});
}

void AddBox(std::vector<ColorVertex>& out,
            const Mat4& xf,
            const Vec3& center,
            const Vec3& halfExtents,
            float r, float g, float b, float a) {
    const float hx = halfExtents.x, hy = halfExtents.y, hz = halfExtents.z;
    Vec3 corners[8] = {
        {center.x - hx, center.y - hy, center.z - hz},
        {center.x + hx, center.y - hy, center.z - hz},
        {center.x + hx, center.y + hy, center.z - hz},
        {center.x - hx, center.y + hy, center.z - hz},
        {center.x - hx, center.y - hy, center.z + hz},
        {center.x + hx, center.y - hy, center.z + hz},
        {center.x + hx, center.y + hy, center.z + hz},
        {center.x - hx, center.y + hy, center.z + hz},
    };
    for (int i = 0; i < 8; ++i) corners[i] = TransformPoint(xf, corners[i]);

    struct Face { int idx[6]; float shade; };
    static const Face faces[6] = {
        {{0, 3, 2, 0, 2, 1}, 0.85f}, // -Z front
        {{4, 5, 6, 4, 6, 7}, 0.75f}, // +Z back
        {{3, 7, 6, 3, 6, 2}, 1.00f}, // +Y top
        {{0, 1, 5, 0, 5, 4}, 0.55f}, // -Y bottom
        {{1, 2, 6, 1, 6, 5}, 0.90f}, // +X right
        {{0, 4, 7, 0, 7, 3}, 0.70f}, // -X left
    };

    for (const auto& f : faces) {
        float cr = std::min(1.0f, r * f.shade);
        float cg = std::min(1.0f, g * f.shade);
        float cb = std::min(1.0f, b * f.shade);
        for (int k = 0; k < 6; ++k) {
            const Vec3& p = corners[f.idx[k]];
            out.push_back({p.x, p.y, p.z, cr, cg, cb, a});
        }
    }
}

} // namespace

void WeaponRenderer3D::OnWeaponFired(int weaponType) {
    lastWeapon_ = weaponType;
    switch (weaponType) {
        case 0: recoil_ = 0.04f; muzzleFlash_ = 0.0f; break;   // fist
        case 1: recoil_ = 0.025f; muzzleFlash_ = 0.07f; break; // pistol
        case 2: recoil_ = 0.055f; muzzleFlash_ = 0.11f; break; // shotgun
        case 3: recoil_ = 0.018f; muzzleFlash_ = 0.06f; break; // chaingun
        case 4: recoil_ = 0.065f; muzzleFlash_ = 0.16f; break; // missile
        case 5: recoil_ = 0.022f; muzzleFlash_ = 0.08f; break; // plasma
        case 6: recoil_ = 0.075f; muzzleFlash_ = 0.22f; break; // bfg
        case 7: recoil_ = 0.015f; muzzleFlash_ = 0.0f; break;  // chainsaw
        case 8: recoil_ = 0.068f; muzzleFlash_ = 0.13f; break; // supershotgun
        default: recoil_ = 0.03f; muzzleFlash_ = 0.08f; break;
    }
}

void WeaponRenderer3D::Update(float dt) {
    recoil_ = std::max(0.0f, recoil_ - dt * 0.35f);
    muzzleFlash_ = std::max(0.0f, muzzleFlash_ - dt);
}

void WeaponRenderer3D::Shutdown() {
    for (auto& kv : voxelCache_) {
        if (kv.second.vbo) glDeleteBuffers(1, &kv.second.vbo);
        if (kv.second.vao) glDeleteVertexArrays(1, &kv.second.vao);
    }
    voxelCache_.clear();
}

const WeaponRenderer3D::VoxelMesh& WeaponRenderer3D::GetOrBuildVoxelMesh(int lumpNum,
                                                                         bool isFlash,
                                                                         const uint8_t* paletteRGB) {
    const int cacheKey = (lumpNum << 1) | (isFlash ? 1 : 0);
    auto it = voxelCache_.find(cacheKey);
    if (it != voxelCache_.end()) return it->second;

    VoxelMesh mesh{};
    if (!paletteRGB || lumpNum < 0 || lumpNum >= static_cast<int>(numlumps)) {
        auto [inserted, _] = voxelCache_.emplace(cacheKey, mesh);
        return inserted->second;
    }

    const patch_t* patch = static_cast<const patch_t*>(W_CacheLumpNum(lumpNum, PU_CACHE));
    if (!patch) {
        auto [inserted, _] = voxelCache_.emplace(cacheKey, mesh);
        return inserted->second;
    }

    const int w = static_cast<int16_t>(SHORT(patch->width));
    const int h = static_cast<int16_t>(SHORT(patch->height));
    const int16_t leftOff = static_cast<int16_t>(SHORT(patch->leftoffset));
    const int16_t topOff = static_cast<int16_t>(SHORT(patch->topoffset));

    if (w <= 0 || h <= 0 || w > 512 || h > 512) {
        auto [inserted, _] = voxelCache_.emplace(cacheKey, mesh);
        return inserted->second;
    }

    std::vector<uint8_t> opaque(static_cast<size_t>(w) * static_cast<size_t>(h), 0);
    std::vector<uint8_t> colorIdx(static_cast<size_t>(w) * static_cast<size_t>(h), 0);

    for (int x = 0; x < w; ++x) {
        const column_t* col = reinterpret_cast<const column_t*>(
            reinterpret_cast<const uint8_t*>(patch) + LONG(patch->columnofs[x]));
        int prevDelta = -1;
        while (col->topdelta != 0xff) {
            int top = col->topdelta;
            if (top <= prevDelta) top += prevDelta; // DeePsea tall patch support
            prevDelta = top;
            const uint8_t* src = reinterpret_cast<const uint8_t*>(col) + 3;
            for (int j = 0; j < col->length; ++j) {
                int y = top + j;
                if (y >= 0 && y < h) {
                    const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
                    opaque[idx] = 1;
                    colorIdx[idx] = src[j];
                }
            }
            col = reinterpret_cast<const column_t*>(
                reinterpret_cast<const uint8_t*>(col) + col->length + 4);
        }
    }

    auto isOpaque = [&](int x, int y) -> bool {
        if (x < 0 || x >= w || y < 0 || y >= h) return false;
        return opaque[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] != 0;
    };

    const float halfDepth = isFlash ? 0.010f : 0.024f;
    const float z0 = -halfDepth;
    const float z1 = halfDepth;

    std::vector<ColorVertex> verts;
    verts.reserve(static_cast<size_t>(w) * static_cast<size_t>(h) * 12);

    for (int py = 0; py < h; ++py) {
        const float yTop = (168.0f - (32.0f - static_cast<float>(topOff) + static_cast<float>(py))) * kPixelSize;
        const float yBot = yTop - kPixelSize;

        for (int px = 0; px < w; ++px) {
            const size_t idx = static_cast<size_t>(py) * static_cast<size_t>(w) + static_cast<size_t>(px);
            if (!opaque[idx]) continue;

            const uint8_t palIdx = colorIdx[idx];
            // Convert sRGB palette bytes to linear so colors match GL_SRGB8_ALPHA8 world textures
            const float r = SrgbToLinear(paletteRGB[palIdx * 3 + 0]);
            const float g = SrgbToLinear(paletteRGB[palIdx * 3 + 1]);
            const float b = SrgbToLinear(paletteRGB[palIdx * 3 + 2]);

            const float x0 = ((-160.0f - static_cast<float>(leftOff)) + static_cast<float>(px)) * kPixelSize;
            const float x1 = x0 + kPixelSize;

            // Front (+Z) and back (-Z) faces
            PushVoxelQuad(verts, {x0, yBot, z1}, {x1, yBot, z1}, {x1, yTop, z1}, {x0, yTop, z1}, r, g, b, 1.00f);
            PushVoxelQuad(verts, {x1, yBot, z0}, {x0, yBot, z0}, {x0, yTop, z0}, {x1, yTop, z0}, r, g, b, 0.78f);

            // Exposed perimeter side faces only (huge vertex reduction, crisp 3D extrusion)
            if (!isOpaque(px - 1, py)) { // Left (-X)
                PushVoxelQuad(verts, {x0, yBot, z0}, {x0, yBot, z1}, {x0, yTop, z1}, {x0, yTop, z0}, r, g, b, 0.72f);
            }
            if (!isOpaque(px + 1, py)) { // Right (+X)
                PushVoxelQuad(verts, {x1, yBot, z1}, {x1, yBot, z0}, {x1, yTop, z0}, {x1, yTop, z1}, r, g, b, 0.88f);
            }
            if (!isOpaque(px, py - 1)) { // Top (+Y; py increases downward)
                PushVoxelQuad(verts, {x0, yTop, z1}, {x1, yTop, z1}, {x1, yTop, z0}, {x0, yTop, z0}, r, g, b, 1.00f);
            }
            if (!isOpaque(px, py + 1)) { // Bottom (-Y)
                PushVoxelQuad(verts, {x0, yBot, z0}, {x1, yBot, z0}, {x1, yBot, z1}, {x0, yBot, z1}, r, g, b, 0.58f);
            }
        }
    }

    if (!verts.empty()) {
        glGenVertexArrays(1, &mesh.vao);
        glGenBuffers(1, &mesh.vbo);
        glBindVertexArray(mesh.vao);
        glBindBuffer(GL_ARRAY_BUFFER, mesh.vbo);
        glBufferData(GL_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(verts.size() * sizeof(ColorVertex)),
                     verts.data(),
                     GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(ColorVertex), reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(ColorVertex), reinterpret_cast<void*>(12));
        glBindVertexArray(0);
        mesh.vertexCount = static_cast<GLsizei>(verts.size());
    }

    LOGI("Built 3D voxel weapon mesh: lump=%d flash=%d %dx%d off=(%d,%d) verts=%d",
         lumpNum, isFlash ? 1 : 0, w, h, static_cast<int>(leftOff), static_cast<int>(topOff),
         static_cast<int>(mesh.vertexCount));

    auto [inserted, _] = voxelCache_.emplace(cacheKey, mesh);
    return inserted->second;
}

void WeaponRenderer3D::RenderVoxelWeapons(const Mat4& vp,
                                          const Mat4& controllerWorld,
                                          float sectorLight,
                                          const uint8_t* paletteRGB,
                                          GLuint colorProg,
                                          GLint uColorVP,
                                          GLint uColorLight) {
    if (!paletteRGB || !sprites || numsprites <= 0) return;

    const player_t& pl = players[consoleplayer];
    const Mat4 baseMount = controllerWorld *
                           Mat4::Translation({0.0f, 0.02f, -0.22f + recoil_}) *
                           Mat4::FromQuat(Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, -0.18f + recoil_ * 3.0f));

    glUseProgram(colorProg);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);

    for (int i = 0; i < NUMPSPRITES; ++i) {
        const pspdef_t* psp = &pl.psprites[i];
        if (!psp->state) continue;

        const int sprIdx = static_cast<int>(psp->state->sprite);
        if (sprIdx < 0 || sprIdx >= numsprites) continue;

        const spritedef_t& sprdef = sprites[sprIdx];
        const int frameIdx = psp->state->frame & FF_FRAMEMASK;
        if (frameIdx < 0 || frameIdx >= sprdef.numframes || !sprdef.spriteframes) continue;

        const spriteframe_t& sprframe = sprdef.spriteframes[frameIdx];
        const int lumpNum = firstspritelump + sprframe.lump[0];
        const bool flip = sprframe.flip[0] != 0;
        const bool isFlash = (i == ps_flash);

        const VoxelMesh& mesh = GetOrBuildVoxelMesh(lumpNum, isFlash, paletteRGB);
        if (mesh.vao == 0 || mesh.vertexCount <= 0) continue;

        const float sx_f = static_cast<float>(psp->sx) * kFixedToFloat;
        const float sy_f = static_cast<float>(psp->sy) * kFixedToFloat;
        const float dx = sx_f * kPixelSize;
        const float dy = -(sy_f - 32.0f) * kPixelSize;
        const float dz = isFlash ? -0.036f : 0.0f;

        Mat4 model = baseMount * Mat4::Translation({dx, dy, dz});
        if (flip) {
            model = model * Mat4::Scale({-1.0f, 1.0f, 1.0f});
        }
        const Mat4 mvp = vp * model;

        const float lightScale = (isFlash || (psp->state->frame & FF_FULLBRIGHT))
                                     ? 1.0f
                                     : std::max(0.35f, sectorLight);

        glUniformMatrix4fv(uColorVP, 1, GL_FALSE, mvp.m);
        glUniform1f(uColorLight, lightScale);
        glBindVertexArray(mesh.vao);
        glDrawArrays(GL_TRIANGLES, 0, mesh.vertexCount);
    }

    glBindVertexArray(0);
}

void WeaponRenderer3D::BuildLaserSight(int weaponType,
                                       const Mat4& controllerWorld,
                                       float laserLength,
                                       std::vector<ColorVertex>& outGlowTris) const {
    // Skip laser sight for melee weapons (fist / chainsaw)
    if (weaponType == 0 || weaponType == 7 || laserLength <= 0.05f) return;
    const float muzzleZ = -0.26f;
    const float muzzleY = 0.03f;
    const float halfLen = laserLength * 0.5f;
    AddBox(outGlowTris, controllerWorld,
           {0.0f, muzzleY, muzzleZ - halfLen},
           {0.0022f, 0.0022f, halfLen},
           1.0f, 0.12f, 0.10f, 0.72f);
}

void WeaponRenderer3D::BuildPointerGeometry(const Mat4& controllerWorld,
                                            float laserLength,
                                            std::vector<ColorVertex>& outSolidTris,
                                            std::vector<ColorVertex>& outGlowTris) const {
    AddBox(outSolidTris, controllerWorld, {0.0f, -0.01f, -0.02f}, {0.018f, 0.020f, 0.065f},
           0.26f, 0.28f, 0.32f, 1.0f);
    BuildLaserSight(1, controllerWorld, laserLength, outGlowTris);
}

} // namespace vr
