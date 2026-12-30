#include "vr_renderer.h"

#include <android/log.h>
#include <algorithm>
#include <cmath>
#include <cstring>

extern "C" {
#include "doomdata.h"
#include "doomdef.h"
#include "doomstat.h"
#include "p_mobj.h"
#include "r_data.h"
#include "r_defs.h"
#include "r_sky.h"
#include "r_state.h"
#include "w_wad.h"
}

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "QuestDoomVR", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "QuestDoomVR", __VA_ARGS__)

namespace vr {

namespace {

const char* kWorldVS = R"(#version 300 es
precision highp float;
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in float aLight;
layout(location = 3) in float aAlpha;

uniform mat4 uVP;

out vec2 vUV;
out float vLight;
out float vAlpha;
out vec3 vWorldPos;

void main() {
    vUV = aUV;
    vLight = aLight;
    vAlpha = aAlpha;
    vWorldPos = aPos;
    gl_Position = uVP * vec4(aPos, 1.0);
}
)";

const char* kWorldFS = R"(#version 300 es
precision highp float;
in vec2 vUV;
in float vLight;
in float vAlpha;
in vec3 vWorldPos;

uniform sampler2D uTex;
uniform vec3 uCamPos;
uniform vec4 uTint;
uniform int uUseFog;

out vec4 fragColor;

void main() {
    vec4 tex = texture(uTex, vUV);
    if (tex.a < 0.5) discard;

    float light = clamp(vLight, 0.04, 1.0);
    if (uUseFog != 0) {
        // Doom-inspired distance diminishing light (darker sectors dim faster with distance)
        float dist = length(vWorldPos - uCamPos);
        float dimRate = mix(0.065, 0.008, light);
        float atten = 1.0 / (1.0 + dist * dimRate);
        // Subtle close-range player lantern boost like vanilla Doom
        float nearBoost = clamp(1.0 - dist * 0.14, 0.0, 1.0) * 0.12;
        light = clamp(light * atten + nearBoost, 0.03, 1.0);
    }

    vec3 col = tex.rgb * light;
    col = mix(col, uTint.rgb, uTint.a);
    fragColor = vec4(col, tex.a * vAlpha);
}
)";

const char* kSkyVS = R"(#version 300 es
precision highp float;
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in float aLight;
layout(location = 3) in float aAlpha;

uniform mat4 uVP;
out vec2 vUV;

void main() {
    vUV = aUV;
    gl_Position = uVP * vec4(aPos, 1.0);
}
)";

const char* kSkyFS = R"(#version 300 es
precision highp float;
in vec2 vUV;
uniform sampler2D uTex;
out vec4 fragColor;

void main() {
    vec4 tex = texture(uTex, vUV);
    fragColor = vec4(tex.rgb, 1.0);
}
)";

const char* kColorVS = R"(#version 300 es
precision highp float;
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aColor;

uniform mat4 uVP;
out vec4 vColor;

void main() {
    vColor = aColor;
    gl_Position = uVP * vec4(aPos, 1.0);
}
)";

const char* kColorFS = R"(#version 300 es
precision highp float;
in vec4 vColor;
uniform float uLightScale;
out vec4 fragColor;

void main() {
    fragColor = vec4(vColor.rgb * uLightScale, vColor.a);
}
)";

GLuint CompileShader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        LOGE("Shader compile error: %s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

GLuint LinkProgram(const char* vsSrc, const char* fsSrc) {
    GLuint vs = CompileShader(GL_VERTEX_SHADER, vsSrc);
    GLuint fs = CompileShader(GL_FRAGMENT_SHADER, fsSrc);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return 0;
    }
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetProgramInfoLog(p, sizeof(log), nullptr, log);
        LOGE("Program link error: %s", log);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

inline void PushQuad(std::vector<WorldVertex>& buf,
                     const Vec3& p0, float u0, float v0,
                     const Vec3& p1, float u1, float v1,
                     const Vec3& p2, float u2, float v2,
                     const Vec3& p3, float u3, float v3,
                     float light, float alpha) {
    buf.push_back({p0.x, p0.y, p0.z, u0, v0, light, alpha});
    buf.push_back({p1.x, p1.y, p1.z, u1, v1, light, alpha});
    buf.push_back({p2.x, p2.y, p2.z, u2, v2, light, alpha});

    buf.push_back({p0.x, p0.y, p0.z, u0, v0, light, alpha});
    buf.push_back({p2.x, p2.y, p2.z, u2, v2, light, alpha});
    buf.push_back({p3.x, p3.y, p3.z, u3, v3, light, alpha});
}

inline float ClampLight(int doomLight, int extraLight) {
    float l = static_cast<float>(doomLight + extraLight * 20) / 255.0f;
    return std::max(0.04f, std::min(1.0f, l));
}

} // namespace

bool DoomVRRenderer::Init() {
    if (!CompileShaders()) return false;

    glGenVertexArrays(1, &vaoWorld_);
    glGenBuffers(1, &vboWorld_);
    glBindVertexArray(vaoWorld_);
    glBindBuffer(GL_ARRAY_BUFFER, vboWorld_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(WorldVertex), reinterpret_cast<void*>(0));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(WorldVertex), reinterpret_cast<void*>(12));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, sizeof(WorldVertex), reinterpret_cast<void*>(20));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(WorldVertex), reinterpret_cast<void*>(24));

    glGenVertexArrays(1, &vaoColor_);
    glGenBuffers(1, &vboColor_);
    glBindVertexArray(vaoColor_);
    glBindBuffer(GL_ARRAY_BUFFER, vboColor_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(ColorVertex), reinterpret_cast<void*>(0));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(ColorVertex), reinterpret_cast<void*>(12));

    glBindVertexArray(0);

    glGenTextures(1, &screenTex_);
    glBindTexture(GL_TEXTURE_2D, screenTex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    LOGI("DoomVRRenderer initialized successfully");
    return true;
}

bool DoomVRRenderer::CompileShaders() {
    worldProg_ = LinkProgram(kWorldVS, kWorldFS);
    skyProg_ = LinkProgram(kSkyVS, kSkyFS);
    colorProg_ = LinkProgram(kColorVS, kColorFS);
    if (!worldProg_ || !skyProg_ || !colorProg_) return false;

    uWorldVP_ = glGetUniformLocation(worldProg_, "uVP");
    uWorldCamPos_ = glGetUniformLocation(worldProg_, "uCamPos");
    uWorldTex_ = glGetUniformLocation(worldProg_, "uTex");
    uWorldTint_ = glGetUniformLocation(worldProg_, "uTint");
    uWorldUseFog_ = glGetUniformLocation(worldProg_, "uUseFog");

    uSkyVP_ = glGetUniformLocation(skyProg_, "uVP");
    uSkyTex_ = glGetUniformLocation(skyProg_, "uTex");

    uColorVP_ = glGetUniformLocation(colorProg_, "uVP");
    uColorLight_ = glGetUniformLocation(colorProg_, "uLightScale");
    return true;
}

void DoomVRRenderer::Shutdown() {
    weaponRenderer_.Shutdown();
    texCache_.ClearAll();
    if (screenTex_) { glDeleteTextures(1, &screenTex_); screenTex_ = 0; }
    if (vboWorld_) { glDeleteBuffers(1, &vboWorld_); vboWorld_ = 0; }
    if (vaoWorld_) { glDeleteVertexArrays(1, &vaoWorld_); vaoWorld_ = 0; }
    if (vboColor_) { glDeleteBuffers(1, &vboColor_); vboColor_ = 0; }
    if (vaoColor_) { glDeleteVertexArrays(1, &vaoColor_); vaoColor_ = 0; }
    if (worldProg_) { glDeleteProgram(worldProg_); worldProg_ = 0; }
    if (skyProg_) { glDeleteProgram(skyProg_); skyProg_ = 0; }
    if (colorProg_) { glDeleteProgram(colorProg_); colorProg_ = 0; }
}

void DoomVRRenderer::MarkLevelDirty() {
    levelDirty_ = true;
}

void DoomVRRenderer::OnWeaponFired(int weaponType) {
    weaponRenderer_.OnWeaponFired(weaponType);
}

void DoomVRRenderer::RebuildLevelGeometry() {
    levelDirty_ = false;
    sectorMeshes_.clear();

    if (numsectors <= 0 || sectors == nullptr || lines == nullptr) return;

    sectorMeshes_.resize(static_cast<size_t>(numsectors));

    // Build directed boundary edges per sector from all linedefs
    std::vector<std::vector<DirectedEdge>> secEdges(static_cast<size_t>(numsectors));

    for (int i = 0; i < numlines; ++i) {
        const line_t& ln = lines[i];
        if (!ln.v1 || !ln.v2) continue;

        int32_t x1 = ln.v1->x >> 16;
        int32_t y1 = ln.v1->y >> 16;
        int32_t x2 = ln.v2->x >> 16;
        int32_t y2 = ln.v2->y >> 16;
        if (x1 == x2 && y1 == y2) continue;

        int frontIdx = ln.frontsector ? static_cast<int>(ln.frontsector - sectors) : -1;
        int backIdx = ln.backsector ? static_cast<int>(ln.backsector - sectors) : -1;

        // Skip self-referencing interior decoration lines
        if (frontIdx == backIdx) continue;

        if (frontIdx >= 0 && frontIdx < numsectors) {
            // Front sector is on the right of v1->v2, so v2->v1 keeps interior on the left (CCW outer)
            secEdges[frontIdx].push_back({x2, y2, x1, y1});
        }
        if (backIdx >= 0 && backIdx < numsectors) {
            // Back sector is on the left of v1->v2
            secEdges[backIdx].push_back({x1, y1, x2, y2});
        }
    }

    size_t totalTris = 0;
    for (int s = 0; s < numsectors; ++s) {
        sectorMeshes_[s].tris = TriangulateSectorEdges(secEdges[s]);
        totalTris += sectorMeshes_[s].tris.size();
    }

    LOGI("Rebuilt 3D level geometry: %d sectors, %zu floor/ceiling triangles", numsectors, totalTris);
}

void DoomVRRenderer::UploadScreenTexture(const uint32_t* rgba, int w, int h) {
    if (!rgba || w <= 0 || h <= 0) return;
    glBindTexture(GL_TEXTURE_2D, screenTex_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (w != screenTexW_ || h != screenTexH_) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        screenTexW_ = w;
        screenTexH_ = h;
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    }
}

void DoomVRRenderer::BuildSkyDome(const Vec3& camPos) {
    skyVerts_.clear();
    int translatedSky = (texturetranslation && skytexture >= 0) ? texturetranslation[skytexture] : skytexture;
    const GLTextureInfo& skyInfo = texCache_.GetWallTexture(translatedSky);
    skyTexId_ = skyInfo.id;

    constexpr int kSegs = 24;
    constexpr float kRadius = 180.0f;
    constexpr float kTopY = 90.0f;
    constexpr float kBotY = -30.0f;
    constexpr float kRepeatU = 4.0f;

    for (int i = 0; i < kSegs; ++i) {
        float a0 = (static_cast<float>(i) / kSegs) * 2.0f * kPi;
        float a1 = (static_cast<float>(i + 1) / kSegs) * 2.0f * kPi;
        float u0 = (static_cast<float>(i) / kSegs) * kRepeatU;
        float u1 = (static_cast<float>(i + 1) / kSegs) * kRepeatU;

        Vec3 p0{camPos.x + std::cos(a0) * kRadius, camPos.y + kBotY, camPos.z + std::sin(a0) * kRadius};
        Vec3 p1{camPos.x + std::cos(a1) * kRadius, camPos.y + kBotY, camPos.z + std::sin(a1) * kRadius};
        Vec3 p2{camPos.x + std::cos(a1) * kRadius, camPos.y + kTopY, camPos.z + std::sin(a1) * kRadius};
        Vec3 p3{camPos.x + std::cos(a0) * kRadius, camPos.y + kTopY, camPos.z + std::sin(a0) * kRadius};

        PushQuad(skyVerts_, p0, u0, 1.0f, p1, u1, 1.0f, p2, u1, 0.0f, p3, u0, 0.0f, 1.0f, 1.0f);

        // Cap the top of the sky cylinder cleanly using top sky color row
        Vec3 zenith{camPos.x, camPos.y + kTopY + 25.0f, camPos.z};
        skyVerts_.push_back({p3.x, p3.y, p3.z, u0, 0.02f, 1.0f, 1.0f});
        skyVerts_.push_back({p2.x, p2.y, p2.z, u1, 0.02f, 1.0f, 1.0f});
        skyVerts_.push_back({zenith.x, zenith.y, zenith.z, (u0 + u1) * 0.5f, 0.01f, 1.0f, 1.0f});
    }
}

void DoomVRRenderer::BuildDynamicWorldBatches(const Vec3& camPos) {
    opaqueBatches_.clear();
    alphaBatches_.clear();

    if (numsectors <= 0 || !sectors || !lines) return;
    if (levelDirty_ || sectorMeshes_.size() != static_cast<size_t>(numsectors)) {
        RebuildLevelGeometry();
    }

    int extraLight = players[consoleplayer].extralight;
    if (players[consoleplayer].fixedcolormap) {
        extraLight = 12; // Invulnerability / Light amp visor fullbright
    }

    // 1. Sectors (Floors & Ceilings)
    for (int s = 0; s < numsectors; ++s) {
        const sector_t& sec = sectors[s];
        const auto& mesh = sectorMeshes_[s];
        if (mesh.tris.empty()) continue;

        float floorY = static_cast<float>(sec.floorheight) * kFixedToFloat * kDoomScale;
        float ceilY = static_cast<float>(sec.ceilingheight) * kFixedToFloat * kDoomScale;
        float light = ClampLight(sec.lightlevel, extraLight);

        // Floor
        if (sec.floorpic != skyflatnum) {
            int flatNum = flattranslation ? flattranslation[sec.floorpic] : sec.floorpic;
            const GLTextureInfo& ftex = texCache_.GetFlatTexture(flatNum);
            auto& buf = opaqueBatches_[ftex.id];
            for (const auto& t : mesh.tris) {
                Vec3 a = DoomToGL(t.a.x, t.a.y, 0.0f); a.y = floorY;
                Vec3 b = DoomToGL(t.b.x, t.b.y, 0.0f); b.y = floorY;
                Vec3 c = DoomToGL(t.c.x, t.c.y, 0.0f); c.y = floorY;
                buf.push_back({a.x, a.y, a.z, t.a.x / 64.0f, -t.a.y / 64.0f, light, 1.0f});
                buf.push_back({c.x, c.y, c.z, t.c.x / 64.0f, -t.c.y / 64.0f, light, 1.0f});
                buf.push_back({b.x, b.y, b.z, t.b.x / 64.0f, -t.b.y / 64.0f, light, 1.0f});
            }
        }

        // Ceiling
        if (sec.ceilingpic != skyflatnum) {
            int flatNum = flattranslation ? flattranslation[sec.ceilingpic] : sec.ceilingpic;
            const GLTextureInfo& ctex = texCache_.GetFlatTexture(flatNum);
            auto& buf = opaqueBatches_[ctex.id];
            for (const auto& t : mesh.tris) {
                Vec3 a = DoomToGL(t.a.x, t.a.y, 0.0f); a.y = ceilY;
                Vec3 b = DoomToGL(t.b.x, t.b.y, 0.0f); b.y = ceilY;
                Vec3 c = DoomToGL(t.c.x, t.c.y, 0.0f); c.y = ceilY;
                buf.push_back({a.x, a.y, a.z, t.a.x / 64.0f, -t.a.y / 64.0f, light, 1.0f});
                buf.push_back({b.x, b.y, b.z, t.b.x / 64.0f, -t.b.y / 64.0f, light, 1.0f});
                buf.push_back({c.x, c.y, c.z, t.c.x / 64.0f, -t.c.y / 64.0f, light, 1.0f});
            }
        }
    }

    // Helper to emit a wall quad with exact Doom texture pegging and subtle fake contrast
    auto emitWall = [&](float x1, float y1, float x2, float y2,
                        float botDoomZ, float topDoomZ,
                        int rawTexNum, float texOff, float rowOff,
                        float pegAnchorZ, bool pegBottom,
                        float light, bool clampMid) {
        if (rawTexNum <= 0 || topDoomZ <= botDoomZ) return;
        int texNum = texturetranslation ? texturetranslation[rawTexNum] : rawTexNum;
        const GLTextureInfo& tex = texCache_.GetWallTexture(texNum);
        float texW = static_cast<float>(std::max(1, tex.width));
        float texH = static_cast<float>(std::max(1, tex.height));

        float dx = x2 - x1;
        float dy = y2 - y1;
        float len = std::hypot(dx, dy);
        if (len < 0.01f) return;

        // Classic Doom fake contrast for crisp architectural readability in VR
        float contrast = 1.0f;
        if (std::fabs(dy) < 0.5f) contrast = 0.92f;
        else if (std::fabs(dx) < 0.5f) contrast = 1.06f;
        float finalLight = std::min(1.0f, light * contrast);

        float u0 = texOff / texW;
        float u1 = (texOff + len) / texW;

        float vTop = 0.0f, vBot = 1.0f;
        if (clampMid) {
            float drawTop = pegBottom ? (botDoomZ + texH + rowOff) : (topDoomZ + rowOff);
            float drawBot = drawTop - texH;
            float clippedTop = std::min(topDoomZ, drawTop);
            float clippedBot = std::max(botDoomZ, drawBot);
            if (clippedTop <= clippedBot) return;
            vTop = (drawTop - clippedTop) / texH;
            vBot = (drawTop - clippedBot) / texH;
            botDoomZ = clippedBot;
            topDoomZ = clippedTop;
        } else if (pegBottom) {
            vBot = 1.0f + rowOff / texH;
            vTop = vBot - (topDoomZ - botDoomZ) / texH;
        } else {
            vTop = (pegAnchorZ - topDoomZ + rowOff) / texH;
            vBot = (pegAnchorZ - botDoomZ + rowOff) / texH;
        }

        Vec3 p0 = DoomToGL(x1, y1, botDoomZ);
        Vec3 p1 = DoomToGL(x2, y2, botDoomZ);
        Vec3 p2 = DoomToGL(x2, y2, topDoomZ);
        Vec3 p3 = DoomToGL(x1, y1, topDoomZ);

        auto& batch = (tex.hasAlpha || clampMid) ? alphaBatches_[tex.id] : opaqueBatches_[tex.id];
        PushQuad(batch, p0, u0, vBot, p1, u1, vBot, p2, u1, vTop, p3, u0, vTop, finalLight, 1.0f);
    };

    // 2. Walls (1-sided & 2-sided upper/lower/middle)
    for (int i = 0; i < numlines; ++i) {
        const line_t& ln = lines[i];
        if (!ln.v1 || !ln.v2 || ln.sidenum[0] < 0) continue;

        float x1 = static_cast<float>(ln.v1->x) * kFixedToFloat;
        float y1 = static_cast<float>(ln.v1->y) * kFixedToFloat;
        float x2 = static_cast<float>(ln.v2->x) * kFixedToFloat;
        float y2 = static_cast<float>(ln.v2->y) * kFixedToFloat;

        const side_t& front = sides[ln.sidenum[0]];
        const sector_t* fSec = ln.frontsector;
        const sector_t* bSec = ln.backsector;
        if (!fSec) continue;

        float fFloor = static_cast<float>(fSec->floorheight) * kFixedToFloat;
        float fCeil = static_cast<float>(fSec->ceilingheight) * kFixedToFloat;
        float fLight = ClampLight(fSec->lightlevel, extraLight);
        float fTexOff = static_cast<float>(front.textureoffset) * kFixedToFloat;
        float fRowOff = static_cast<float>(front.rowoffset) * kFixedToFloat;

        if (!bSec || ln.sidenum[1] < 0) {
            // 1-sided solid wall
            bool pegBot = (ln.flags & ML_DONTPEGBOTTOM) != 0;
            emitWall(x1, y1, x2, y2, fFloor, fCeil, front.midtexture, fTexOff, fRowOff, fCeil, pegBot, fLight, false);
        } else {
            const side_t& back = sides[ln.sidenum[1]];
            float bFloor = static_cast<float>(bSec->floorheight) * kFixedToFloat;
            float bCeil = static_cast<float>(bSec->ceilingheight) * kFixedToFloat;
            float bLight = ClampLight(bSec->lightlevel, extraLight);
            float bTexOff = static_cast<float>(back.textureoffset) * kFixedToFloat;
            float bRowOff = static_cast<float>(back.rowoffset) * kFixedToFloat;

            bool bothSkyCeil = (fSec->ceilingpic == skyflatnum && bSec->ceilingpic == skyflatnum);
            bool dontPegTop = (ln.flags & ML_DONTPEGTOP) != 0;
            bool dontPegBot = (ln.flags & ML_DONTPEGBOTTOM) != 0;

            // Front Upper
            if (fCeil > bCeil && !bothSkyCeil) {
                emitWall(x1, y1, x2, y2, bCeil, fCeil, front.toptexture, fTexOff, fRowOff, fCeil, !dontPegTop, fLight, false);
            }
            // Front Lower
            if (bFloor > fFloor) {
                emitWall(x1, y1, x2, y2, fFloor, bFloor, front.bottomtexture, fTexOff, fRowOff,
                         dontPegBot ? fCeil : bFloor, false, fLight, false);
            }
            // Front Transparent Mid (gratings, rails)
            if (front.midtexture > 0) {
                float openBot = std::max(fFloor, bFloor);
                float openTop = std::min(fCeil, bCeil);
                emitWall(x1, y1, x2, y2, openBot, openTop, front.midtexture, fTexOff, fRowOff, openTop, dontPegBot, fLight, true);
            }

            // Back Upper (reversed v2 -> v1)
            if (bCeil > fCeil && !bothSkyCeil) {
                emitWall(x2, y2, x1, y1, fCeil, bCeil, back.toptexture, bTexOff, bRowOff, bCeil, !dontPegTop, bLight, false);
            }
            // Back Lower
            if (fFloor > bFloor) {
                emitWall(x2, y2, x1, y1, bFloor, fFloor, back.bottomtexture, bTexOff, bRowOff,
                         dontPegBot ? bCeil : fFloor, false, bLight, false);
            }
            // Back Transparent Mid
            if (back.midtexture > 0) {
                float openBot = std::max(fFloor, bFloor);
                float openTop = std::min(fCeil, bCeil);
                emitWall(x2, y2, x1, y1, openBot, openTop, back.midtexture, bTexOff, bRowOff, openTop, dontPegBot, bLight, true);
            }
        }
    }

    // 3. Sprites (Monsters, Items, Projectiles, Decorations)
    const mobj_t* playerMo = players[consoleplayer].mo;
    float camDoomX = camPos.x / kDoomScale;
    float camDoomY = -camPos.z / kDoomScale;

    for (int s = 0; s < numsectors; ++s) {
        const sector_t& sec = sectors[s];
        float secLight = ClampLight(sec.lightlevel, extraLight);
        float secFloorY = static_cast<float>(sec.floorheight) * kFixedToFloat * kDoomScale;

        for (mobj_t* mo = sec.thinglist; mo != nullptr; mo = mo->snext) {
            if (mo == playerMo) continue;
            if (mo->sprite < 0 || mo->sprite >= numsprites) continue;

            const spritedef_t& sprdef = sprites[mo->sprite];
            int frameIdx = mo->frame & FF_FRAMEMASK;
            if (frameIdx < 0 || frameIdx >= sprdef.numframes || !sprdef.spriteframes) continue;

            const spriteframe_t& sf = sprdef.spriteframes[frameIdx];

            float mx = static_cast<float>(mo->x) * kFixedToFloat;
            float my = static_cast<float>(mo->y) * kFixedToFloat;
            float mz = static_cast<float>(mo->z) * kFixedToFloat;

            int rot = 0;
            if (sf.rotate) {
                // Compute Doom angle from object to camera for accurate 8-way facing
                float angToCam = std::atan2(camDoomY - my, camDoomX - mx);
                if (angToCam < 0.0f) angToCam += 2.0f * kPi;
                uint32_t doomAng = static_cast<uint32_t>((angToCam / (2.0f * kPi)) * 4294967296.0);
                // Doom angle difference matching R_ProjectSprite
                uint32_t diff = doomAng - mo->angle + (static_cast<uint32_t>(ANG45) / 2u) * 9u;
                rot = static_cast<int>((diff >> 29) & 7);
            }

            int lumpNum = firstspritelump + sf.lump[rot];
            bool flip = sf.flip[rot] != 0;

            const GLTextureInfo& stex = texCache_.GetSpriteTexture(lumpNum);
            if (stex.width <= 0 || stex.height <= 0) continue;

            Vec3 objCenter = DoomToGL(mx, my, mz);
            // Horizontal vector perpendicular to camera->object so sprites stay upright in VR
            Vec3 toCam{camPos.x - objCenter.x, 0.0f, camPos.z - objCenter.z};
            float distSq = toCam.x * toCam.x + toCam.z * toCam.z;
            if (distSq < 1e-5f) continue;
            Vec3 fwd = toCam * (1.0f / std::sqrt(distSq));
            Vec3 right = Cross({0.0f, 1.0f, 0.0f}, fwd); // Points to viewer's right

            float leftW = static_cast<float>(stex.leftOffset) * kDoomScale;
            float rightW = static_cast<float>(stex.width - stex.leftOffset) * kDoomScale;
            float topY = (mz + static_cast<float>(stex.topOffset)) * kDoomScale;
            float botY = topY - static_cast<float>(stex.height) * kDoomScale;

            // Keep grounded sprites from clipping too deeply into the floor in VR
            if (botY < secFloorY - 0.05f && std::fabs(mz - static_cast<float>(sec.floorheight) * kFixedToFloat) < 4.0f) {
                float lift = (secFloorY - 0.02f) - botY;
                botY += lift;
                topY += lift;
            }

            Vec3 p0{objCenter.x - right.x * leftW, botY, objCenter.z - right.z * leftW};
            Vec3 p1{objCenter.x + right.x * rightW, botY, objCenter.z + right.z * rightW};
            Vec3 p2{objCenter.x + right.x * rightW, topY, objCenter.z + right.z * rightW};
            Vec3 p3{objCenter.x - right.x * leftW, topY, objCenter.z - right.z * leftW};

            float u0 = flip ? 1.0f : 0.0f;
            float u1 = flip ? 0.0f : 1.0f;
            float light = (mo->frame & FF_FULLBRIGHT) ? 1.0f : secLight;
            float alpha = (mo->flags & MF_SHADOW) ? 0.42f : 1.0f;

            auto& batch = (alpha < 0.99f) ? alphaBatches_[stex.id] : opaqueBatches_[stex.id];
            PushQuad(batch, p0, u0, 1.0f, p1, u1, 1.0f, p2, u1, 0.0f, p3, u0, 0.0f, light, alpha);
        }
    }
}

void DoomVRRenderer::BeginFrameUpdate(float dt,
                                      const uint32_t* dgScreenBuffer,
                                      int screenW,
                                      int screenH,
                                      const FrameRenderState& state) {
    weaponRenderer_.Update(dt);

    if (dgScreenBuffer && (state.showFloatingScreen || state.showWristHud)) {
        UploadScreenTexture(dgScreenBuffer, screenW, screenH);
    }

    weaponSolidVerts_.clear();
    weaponGlowVerts_.clear();

    if (state.show3DWorld) {
        BuildSkyDome(state.playerWorldPos);
        BuildDynamicWorldBatches(state.playerWorldPos);

        currentPlayerLight_ = 0.8f;
        if (players[consoleplayer].mo && players[consoleplayer].mo->subsector &&
            players[consoleplayer].mo->subsector->sector) {
            currentPlayerLight_ = ClampLight(players[consoleplayer].mo->subsector->sector->lightlevel,
                                             players[consoleplayer].extralight);
        }

        if (state.rightHandValid) {
            int curWeapon = static_cast<int>(players[consoleplayer].readyweapon);
            weaponRenderer_.BuildLaserSight(curWeapon, state.rightHandWorld, state.laserLength, weaponGlowVerts_);
        }
    } else {
        // In title/menu screen, render simple pointer ray from right controller
        if (state.rightHandValid) {
            weaponRenderer_.BuildPointerGeometry(state.rightHandWorld, 3.0f,
                                                 weaponSolidVerts_, weaponGlowVerts_);
        }
    }
}

void DoomVRRenderer::DrawTexturedBatches(const Mat4& vp,
                                         const Vec3& camPos,
                                         const std::unordered_map<GLuint, std::vector<WorldVertex>>& batches,
                                         bool alphaBlend) {
    if (batches.empty()) return;

    glUseProgram(worldProg_);
    glUniformMatrix4fv(uWorldVP_, 1, GL_FALSE, vp.m);
    glUniform3f(uWorldCamPos_, camPos.x, camPos.y, camPos.z);
    glUniform1i(uWorldTex_, 0);
    glUniform1i(uWorldUseFog_, 1);

    if (alphaBlend) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    } else {
        glDisable(GL_BLEND);
    }

    glBindVertexArray(vaoWorld_);
    glBindBuffer(GL_ARRAY_BUFFER, vboWorld_);
    glActiveTexture(GL_TEXTURE0);

    for (const auto& kv : batches) {
        if (kv.second.empty()) continue;
        glBindTexture(GL_TEXTURE_2D, kv.first);
        glBufferData(GL_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(kv.second.size() * sizeof(WorldVertex)),
                     kv.second.data(),
                     GL_STREAM_DRAW);
        glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(kv.second.size()));
    }

    glBindVertexArray(0);
    if (alphaBlend) glDisable(GL_BLEND);
}

void DoomVRRenderer::DrawColorVerts(const Mat4& vp, const std::vector<ColorVertex>& verts, bool additive) {
    if (verts.empty()) return;
    glUseProgram(colorProg_);
    glUniformMatrix4fv(uColorVP_, 1, GL_FALSE, vp.m);
    glUniform1f(uColorLight_, 1.0f);

    if (additive) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        glDepthMask(GL_FALSE);
    } else {
        glDisable(GL_BLEND);
    }

    glBindVertexArray(vaoColor_);
    glBindBuffer(GL_ARRAY_BUFFER, vboColor_);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(verts.size() * sizeof(ColorVertex)),
                 verts.data(),
                 GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(verts.size()));
    glBindVertexArray(0);

    if (additive) {
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }
}

void DoomVRRenderer::DrawQuadPanel(const Mat4& vp,
                                   const Mat4& model,
                                   GLuint texId,
                                   float width,
                                   float height,
                                   float u0, float v0, float u1, float v1,
                                   float alpha) {
    float hw = width * 0.5f;
    float hh = height * 0.5f;

    Mat4 mvp = vp * model;
    WorldVertex verts[6] = {
        {-hw, -hh, 0.0f, u0, v1, 1.0f, alpha},
        { hw, -hh, 0.0f, u1, v1, 1.0f, alpha},
        { hw,  hh, 0.0f, u1, v0, 1.0f, alpha},
        {-hw, -hh, 0.0f, u0, v1, 1.0f, alpha},
        { hw,  hh, 0.0f, u1, v0, 1.0f, alpha},
        {-hw,  hh, 0.0f, u0, v0, 1.0f, alpha},
    };

    glUseProgram(worldProg_);
    glUniformMatrix4fv(uWorldVP_, 1, GL_FALSE, mvp.m);
    glUniform3f(uWorldCamPos_, 0.0f, 0.0f, 0.0f);
    glUniform1i(uWorldTex_, 0);
    glUniform4f(uWorldTint_, 0.0f, 0.0f, 0.0f, 0.0f);
    glUniform1i(uWorldUseFog_, 0);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texId);
    glBindVertexArray(vaoWorld_);
    glBindBuffer(GL_ARRAY_BUFFER, vboWorld_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindVertexArray(0);
    glDisable(GL_BLEND);
}

void DoomVRRenderer::RenderEye(const Mat4& proj,
                               const Mat4& view,
                               const Vec3& eyeWorldPos,
                               const FrameRenderState& state) {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glDisable(GL_CULL_FACE); // Safe against non-standard Doom sector windings

    if (state.show3DWorld) {
        glClearColor(0.03f, 0.02f, 0.02f, 1.0f);
    } else {
        // Dark atmospheric VR theater backdrop for title/menus
        glClearColor(0.02f, 0.015f, 0.025f, 1.0f);
    }
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    Mat4 vp = proj * view;

    if (state.show3DWorld) {
        // 1. Sky dome (no depth write)
        if (!skyVerts_.empty() && skyTexId_ != 0) {
            glDepthMask(GL_FALSE);
            glUseProgram(skyProg_);
            glUniformMatrix4fv(uSkyVP_, 1, GL_FALSE, vp.m);
            glUniform1i(uSkyTex_, 0);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, skyTexId_);
            glBindVertexArray(vaoWorld_);
            glBindBuffer(GL_ARRAY_BUFFER, vboWorld_);
            glBufferData(GL_ARRAY_BUFFER,
                         static_cast<GLsizeiptr>(skyVerts_.size() * sizeof(WorldVertex)),
                         skyVerts_.data(), GL_STREAM_DRAW);
            glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(skyVerts_.size()));
            glBindVertexArray(0);
            glDepthMask(GL_TRUE);
        }

        // 2. Opaque world geometry (walls, floors, ceilings, sprites)
        glUseProgram(worldProg_);
        glUniform4f(uWorldTint_, state.tintR, state.tintG, state.tintB, state.tintA);
        DrawTexturedBatches(vp, eyeWorldPos, opaqueBatches_, false);

        // 3. Alpha/translucent geometry (gratings, Spectres)
        DrawTexturedBatches(vp, eyeWorldPos, alphaBatches_, true);

        // 4. 3D Voxel Weapons (from active WAD psprites), left hand & laser sight
        if (state.rightHandValid) {
            texCache_.InitPalette();
            weaponRenderer_.RenderVoxelWeapons(vp, state.rightHandWorld, currentPlayerLight_,
                                               texCache_.GetPaletteRGB(), colorProg_, uColorVP_, uColorLight_);
        }
        DrawColorVerts(vp, weaponSolidVerts_, false);
        DrawColorVerts(vp, weaponGlowVerts_, true);

        // 5. Left-hand floating Doom status bar HUD (HP, Armor, Ammo, Keys, Doomguy face)
        if (state.showWristHud && state.leftHandValid && screenTex_ != 0) {
            Quat wristTilt = Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, -0.65f);
            Mat4 hudModel = state.leftHandWorld *
                            Mat4::Translation({0.0f, 0.06f, -0.02f}) *
                            Mat4::FromQuat(wristTilt);
            // Status bar occupies the bottom 32/200 (16%) of the Doom framebuffer (v = 0.84..1.0)
            DrawQuadPanel(vp, hudModel, screenTex_, 0.28f, 0.056f, 0.0f, 0.84f, 1.0f, 1.0f, 0.94f);
        }
    } else {
        // Draw controller ray even in title/menu mode
        DrawColorVerts(vp, weaponSolidVerts_, false);
        DrawColorVerts(vp, weaponGlowVerts_, true);
    }

    // 6. Floating 2D Screen (Title screen, Pause Menu, Intermission, Automap)
    if (state.showFloatingScreen && screenTex_ != 0) {
        // Render floating UI on top of 3D world when menu is open during gameplay
        if (state.show3DWorld) {
            glClear(GL_DEPTH_BUFFER_BIT);
        }
        DrawQuadPanel(vp, state.floatingScreenModel, screenTex_, 2.2f, 1.375f, 0.0f, 0.0f, 1.0f, 1.0f, 0.96f);
    }
}

} // namespace vr
