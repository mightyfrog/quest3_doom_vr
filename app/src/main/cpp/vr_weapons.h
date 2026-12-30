#pragma once

#include "vr_math.h"
#include <GLES3/gl3.h>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace vr {

struct ColorVertex {
    float x, y, z;
    float r, g, b, a;
};

// Generates 3D voxel-extruded weapons directly from the active WAD's psprites
// (preserving per-WAD designs, firing/reload/switch animations, and muzzle flashes),
// plus laser sight beam and menu pointer geometry.
class WeaponRenderer3D {
public:
    void OnWeaponFired(int weaponType);
    void Update(float dt);
    void Shutdown();

    // Renders the active WAD's ps_weapon and ps_flash sprites as 3D voxel meshes in right-controller space
    void RenderVoxelWeapons(const Mat4& vp,
                            const Mat4& controllerWorld,
                            float sectorLight,
                            const uint8_t* paletteRGB,
                            GLuint colorProg,
                            GLint uColorVP,
                            GLint uColorLight);

    // Builds red 6DoF laser sight beam for non-melee weapons
    void BuildLaserSight(int weaponType,
                         const Mat4& controllerWorld,
                         float laserLength,
                         std::vector<ColorVertex>& outGlowTris) const;

    // Builds simple controller pointer + beam for non-3D title/menu screens
    void BuildPointerGeometry(const Mat4& controllerWorld,
                              float laserLength,
                              std::vector<ColorVertex>& outSolidTris,
                              std::vector<ColorVertex>& outGlowTris) const;

private:
    struct VoxelMesh {
        GLuint vao = 0;
        GLuint vbo = 0;
        GLsizei vertexCount = 0;
    };

    const VoxelMesh& GetOrBuildVoxelMesh(int lumpNum, bool isFlash, const uint8_t* paletteRGB);

    std::unordered_map<int, VoxelMesh> voxelCache_;
    float recoil_ = 0.0f;
    float muzzleFlash_ = 0.0f;
    int lastWeapon_ = 1;
};

} // namespace vr
