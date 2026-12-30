#pragma once

#include "vr_math.h"
#include "vr_textures.h"
#include "vr_triangulate.h"
#include "vr_weapons.h"

#include <GLES3/gl3.h>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace vr {

struct WorldVertex {
    float x, y, z;
    float u, v;
    float light;
    float alpha;
};

struct FrameRenderState {
    // Player & HMD tracking in world space
    Vec3 playerWorldPos;   // Player eye anchor in GL world space
    float vrYawOffset = 0.0f;

    // Controller poses in GL world space (valid flags indicate active tracking)
    bool leftHandValid = false;
    Mat4 leftHandWorld = Mat4::Identity();

    bool rightHandValid = false;
    Mat4 rightHandWorld = Mat4::Identity();
    float laserLength = 12.0f;

    // Current Doom UI mode
    bool show3DWorld = false;
    bool showFloatingScreen = true;
    bool showWristHud = false;

    // Floating screen anchor in HMD/world space
    Mat4 floatingScreenModel = Mat4::Identity();

    // Screen tint from Doom palette effects (damage red, bonus gold, radsuit green)
    float tintR = 0.0f, tintG = 0.0f, tintB = 0.0f, tintA = 0.0f;
};

class DoomVRRenderer {
public:
    bool Init();
    void Shutdown();

    // Called from VR_OnLevelLoaded (safe to call from game tick; marks geometry dirty)
    void MarkLevelDirty();

    // Called when weapon fires
    void OnWeaponFired(int weaponType);

    // Per-frame update (dt in seconds, uploads DG_ScreenBuffer if changed, builds frame batches)
    void BeginFrameUpdate(float dt,
                          const uint32_t* dgScreenBuffer,
                          int screenW,
                          int screenH,
                          const FrameRenderState& state);

    // Render one eye into the currently bound OpenXR swapchain FBO
    void RenderEye(const Mat4& proj,
                   const Mat4& view,
                   const Vec3& eyeWorldPos,
                   const FrameRenderState& state);

private:
    struct SectorMesh {
        std::vector<Tri2D> tris;
    };

    bool CompileShaders();
    void RebuildLevelGeometry();
    void BuildDynamicWorldBatches(const Vec3& camPos);
    void BuildSkyDome(const Vec3& camPos);
    void UploadScreenTexture(const uint32_t* rgba, int w, int h);

    void DrawTexturedBatches(const Mat4& vp,
                             const Vec3& camPos,
                             const std::unordered_map<GLuint, std::vector<WorldVertex>>& batches,
                             bool alphaBlend);
    void DrawColorVerts(const Mat4& vp, const std::vector<ColorVertex>& verts, bool additive);
    void DrawQuadPanel(const Mat4& vp,
                       const Mat4& model,
                       GLuint texId,
                       float width,
                       float height,
                       float u0, float v0, float u1, float v1,
                       float alpha);

    // Shaders & GL objects
    GLuint worldProg_ = 0;
    GLuint colorProg_ = 0;
    GLuint skyProg_ = 0;

    GLint uWorldVP_ = -1;
    GLint uWorldCamPos_ = -1;
    GLint uWorldTex_ = -1;
    GLint uWorldTint_ = -1;
    GLint uWorldUseFog_ = -1;

    GLint uColorVP_ = -1;
    GLint uColorLight_ = -1;
    GLint uSkyVP_ = -1;
    GLint uSkyTex_ = -1;

    GLuint vaoWorld_ = 0;
    GLuint vboWorld_ = 0;
    GLuint vaoColor_ = 0;
    GLuint vboColor_ = 0;

    GLuint screenTex_ = 0;
    int screenTexW_ = 0;
    int screenTexH_ = 0;

    TextureCache texCache_;
    WeaponRenderer3D weaponRenderer_;

    bool levelDirty_ = false;
    std::vector<SectorMesh> sectorMeshes_;

    // Per-frame dynamic batches (rebuilt once per frame, drawn for both eyes!)
    std::unordered_map<GLuint, std::vector<WorldVertex>> opaqueBatches_;
    std::unordered_map<GLuint, std::vector<WorldVertex>> alphaBatches_;
    std::vector<WorldVertex> skyVerts_;
    GLuint skyTexId_ = 0;

    std::vector<ColorVertex> weaponSolidVerts_;
    std::vector<ColorVertex> weaponGlowVerts_;
    float currentPlayerLight_ = 0.8f;
};

} // namespace vr
