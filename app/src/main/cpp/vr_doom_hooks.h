#ifndef VR_DOOM_HOOKS_H
#define VR_DOOM_HOOKS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Forward declarations matching Doom types without pulling all headers
struct ticcmd_s;

// Called at end of P_SetupLevel so the 3D VR renderer rebuilds level meshes
void VR_OnLevelLoaded(void);

// Called inside G_BuildTiccmd to inject VR locomotion, turning, and buttons
void VR_ApplyTiccmd(void* ticcmd_ptr);

// Returns 1 if 3D VR rendering is active and software 3D (R_RenderPlayerView) can be skipped
int VR_ShouldSkipSoftware3D(void);

// Returns 1 if the right VR controller provides a 3D aim override.
// out_angle is a Doom angle_t (uint32_t); out_slope is Doom fixed_t (int32_t) vertical tan(pitch).
int VR_GetAimOverride(uint32_t* out_angle, int32_t* out_slope);

// Returns controller aim angle if active, otherwise fallback_angle
uint32_t VR_GetAimAngle(uint32_t fallback_angle);

// Triggered when the player fires a weapon (for haptics, recoil, muzzle flash)
void VR_OnWeaponFired(int weapon_type);

// Triggered when the player takes damage (for haptics feedback)
void VR_OnPlayerDamaged(int damage);

// Called on I_Error so Android logs and gracefully flags fatal error
void VR_OnFatalError(const char* message);

#ifdef __cplusplus
}
#endif

#endif // VR_DOOM_HOOKS_H
