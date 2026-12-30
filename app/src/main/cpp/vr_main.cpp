// Meta Quest 3 OpenXR NativeActivity entry point + DoomGeneric VR bridge

#include "vr_doom_hooks.h"
#include "vr_math.h"
#include "vr_openxr.h"
#include "vr_renderer.h"

#include <android/asset_manager.h>
#include <android/log.h>
#include <android_native_app_glue.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

extern "C" {
#include "d_event.h"
#include "d_ticcmd.h"
#include "doomgeneric.h"
#include "doomkeys.h"
#include "doomstat.h"
#include "g_game.h"
#include "p_mobj.h"
#include "r_defs.h"
}

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "QuestDoomVR", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "QuestDoomVR", __VA_ARGS__)

namespace {

struct KeyEvent {
    int pressed;
    unsigned char key;
};

// Global VR runtime state shared between OpenXR loop and Doom C hooks
struct VRAppState {
    vr::OpenXRContext xr;
    vr::DoomVRRenderer renderer;

    bool doomInitialized = false;
    bool fatalError = false;
    bool appResumed = false;
    bool destroyRequested = false;

    std::chrono::steady_clock::time_point startTime;
    double lastFrameSec = 0.0;

    // Key queue for DG_GetKey (used for menus, automap, weapon switching)
    std::deque<KeyEvent> keyQueue;

    // VR locomotion & orientation state
    float vrYawOffset = 0.0f;
    bool needSyncStartAngle = false;
    vr::Vec3 hmdBasePos{0.0f, 0.0f, 0.0f};
    bool hmdBaseInitialized = false;

    // Cached controller input for Doom's G_BuildTiccmd and aiming hooks
    vr::ControllerInput curInput{};
    vr::ControllerInput prevInput{};

    bool vrAimActive = false;
    uint32_t vrAimDoomAngle = 0;
    int32_t vrAimDoomSlope = 0;
    uint32_t vrHeadDoomAngle = 0;
    int pendingWeaponDir = 0; // -1 prev, +1 next

    // Menu stick repeat debounce
    double lastMenuStickTime = 0.0;
};

VRAppState g_vr;

void PushKey(unsigned char key, bool pressed) {
    g_vr.keyQueue.push_back({pressed ? 1 : 0, key});
}

void PulseKey(unsigned char key) {
    PushKey(key, true);
    PushKey(key, false);
}

bool FileExists(const std::string& path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && st.st_size > 0;
}

bool ExtractAssetIfNeeded(AAssetManager* mgr, const char* assetName, const std::string& destPath) {
    if (FileExists(destPath)) return true;
    if (!mgr) return false;

    AAsset* asset = AAssetManager_open(mgr, assetName, AASSET_MODE_STREAMING);
    if (!asset) {
        LOGE("Failed to open APK asset: %s", assetName);
        return false;
    }

    FILE* fp = std::fopen(destPath.c_str(), "wb");
    if (!fp) {
        LOGE("Failed to create file: %s", destPath.c_str());
        AAsset_close(asset);
        return false;
    }

    std::vector<char> buf(256 * 1024);
    int bytesRead = 0;
    while ((bytesRead = AAsset_read(asset, buf.data(), buf.size())) > 0) {
        std::fwrite(buf.data(), 1, static_cast<size_t>(bytesRead), fp);
    }

    std::fclose(fp);
    AAsset_close(asset);
    LOGI("Extracted bundled asset %s -> %s", assetName, destPath.c_str());
    return true;
}

// Locate custom user WAD in external files dir first; otherwise extract & use bundled freedoom1.wad
std::string ResolveWadPath(android_app* app) {
    std::string internalDir = app->activity->internalDataPath ? app->activity->internalDataPath : "/data/local/tmp";
    std::string externalDir = app->activity->externalDataPath ? app->activity->externalDataPath : "";

    // Ensure directories exist and set cwd to internalDir so Doom saves configs/savegames cleanly
    mkdir(internalDir.c_str(), 0755);
    if (!externalDir.empty()) {
        mkdir(externalDir.c_str(), 0755);
    }
    chdir(internalDir.c_str());

    // Priority list for user-provided custom WADs in /sdcard/Android/data/org.mightyfrog.android.doom/files/
    static const char* kCandidateWads[] = {
        "doom.wad", "DOOM.WAD",
        "doom2.wad", "DOOM2.WAD",
        "plutonia.wad", "PLUTONIA.WAD",
        "tnt.wad", "TNT.WAD",
        "doom1.wad", "DOOM1.WAD",
        "freedoom2.wad", "FREEDOOM2.WAD",
        "freedoom1.wad", "FREEDOOM1.WAD",
    };

    if (!externalDir.empty()) {
        for (const char* name : kCandidateWads) {
            std::string candidate = externalDir + "/" + name;
            if (FileExists(candidate)) {
                LOGI("Using user-supplied WAD: %s", candidate.c_str());
                return candidate;
            }
        }
    }

    std::string bundledWad = internalDir + "/freedoom1.wad";
    ExtractAssetIfNeeded(app->activity->assetManager, "freedoom1.wad", bundledWad);
    LOGI("Using bundled Freedoom WAD: %s", bundledWad.c_str());
    return bundledWad;
}

bool IsPlaying3DLevel() {
    return g_vr.doomInitialized &&
           gamestate == GS_LEVEL &&
           !demoplayback &&
           players[consoleplayer].mo != nullptr;
}

bool IsMenuOrScreenMode() {
    if (!g_vr.doomInitialized) return true;
    return (gamestate != GS_LEVEL) || menuactive || automapactive || demoplayback;
}

void HandleAndroidCmd(android_app* app, int32_t cmd) {
    auto* state = static_cast<VRAppState*>(app->userData);
    switch (cmd) {
        case APP_CMD_RESUME:
            state->appResumed = true;
            break;
        case APP_CMD_PAUSE:
            state->appResumed = false;
            break;
        case APP_CMD_DESTROY:
            state->destroyRequested = true;
            break;
        default:
            break;
    }
}

void ProcessVRInputToDoom(const vr::ControllerInput& in, double nowSec, float dt) {
    const auto& prev = g_vr.prevInput;

    // 1. Menu / ESC toggle (Left Menu button)
    if (in.buttonMenu && !prev.buttonMenu) {
        PulseKey(KEY_ESCAPE);
    }

    // 2. If in Title / Menu / Intermission / Demo screen, map Touch controls to Doom menu keys
    if (IsMenuOrScreenMode()) {
        if ((in.buttonA && !prev.buttonA) || (in.rightTrigger > 0.65f && prev.rightTrigger <= 0.65f)) {
            PulseKey(KEY_ENTER);
        }
        if (in.buttonB && !prev.buttonB) {
            if (automapactive && !menuactive) {
                PulseKey(KEY_TAB);
            } else {
                PulseKey(KEY_ESCAPE);
            }
        }

        // Thumbstick navigation with clean repeat delay
        float navY = (std::fabs(in.leftStick.y) > std::fabs(in.rightStick.y)) ? in.leftStick.y : in.rightStick.y;
        float navX = (std::fabs(in.leftStick.x) > std::fabs(in.rightStick.x)) ? in.leftStick.x : in.rightStick.x;

        if (nowSec - g_vr.lastMenuStickTime > 0.22) {
            if (navY > 0.55f) {
                PulseKey(KEY_UPARROW);
                g_vr.lastMenuStickTime = nowSec;
            } else if (navY < -0.55f) {
                PulseKey(KEY_DOWNARROW);
                g_vr.lastMenuStickTime = nowSec;
            } else if (navX < -0.55f) {
                PulseKey(KEY_LEFTARROW);
                g_vr.lastMenuStickTime = nowSec;
            } else if (navX > 0.55f) {
                PulseKey(KEY_RIGHTARROW);
                g_vr.lastMenuStickTime = nowSec;
            }
        }

        g_vr.vrAimActive = false;
        g_vr.prevInput = in;
        return;
    }

    // 3. Active 3D VR Gameplay Controls
    // Fast analog smooth turn on right thumbstick X (responsive curve: precise small aims, rapid 360 deg/s full turn)
    constexpr float kTurnDeadzone = 0.12f;
    constexpr float kTurnSpeedRadPerSec = 2.0f * vr::kPi; // 360 deg/sec at full deflection (0.5s for 180 deg)
    const float rx = in.rightStick.x;
    if (std::fabs(rx) > kTurnDeadzone) {
        float mag = (std::fabs(rx) - kTurnDeadzone) / (1.0f - kTurnDeadzone);
        float curved = 0.25f * mag + 0.75f * mag * mag;
        float dir = (rx > 0.0f) ? 1.0f : -1.0f;
        g_vr.vrYawOffset -= dir * curved * kTurnSpeedRadPerSec * dt;
        while (g_vr.vrYawOffset > vr::kPi) g_vr.vrYawOffset -= 2.0f * vr::kPi;
        while (g_vr.vrYawOffset < -vr::kPi) g_vr.vrYawOffset += 2.0f * vr::kPi;
    }

    // Automap toggle on B button
    if (in.buttonB && !prev.buttonB) {
        PulseKey(KEY_TAB);
    }

    // Weapon cycle: X = previous weapon, Y = next weapon (or left/right grip click)
    if ((in.buttonX && !prev.buttonX) || (in.leftSqueeze > 0.7f && prev.leftSqueeze <= 0.7f)) {
        g_vr.pendingWeaponDir = -1;
    }
    if ((in.buttonY && !prev.buttonY) || (in.rightSqueeze > 0.7f && prev.rightSqueeze <= 0.7f)) {
        g_vr.pendingWeaponDir = 1;
    }

    // Sync initial VR yaw to map's player start facing right after level load
    if (g_vr.needSyncStartAngle && players[consoleplayer].mo != nullptr) {
        double doomStartRad = (static_cast<double>(players[consoleplayer].mo->angle) / 4294967296.0) * (2.0 * vr::kPi);
        float desiredGlYaw = static_cast<float>(doomStartRad - vr::kPi * 0.5);
        float hmdYaw = in.hmdPoseValid ? vr::QuatYaw(in.hmdRot) : 0.0f;
        g_vr.vrYawOffset = desiredGlYaw - hmdYaw;
        if (in.hmdPoseValid) {
            g_vr.hmdBasePos = in.hmdPos;
            g_vr.hmdBaseInitialized = true;
        }
        g_vr.needSyncStartAngle = false;
    }

    // Compute world-space HMD forward direction and right-controller 3D aim direction
    vr::Quat yawQuat = vr::Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, g_vr.vrYawOffset);

    vr::Quat headWorldRot = yawQuat * in.hmdRot;
    vr::Vec3 headFwd = headWorldRot.Rotate({0.0f, 0.0f, -1.0f});
    g_vr.vrHeadDoomAngle = vr::GLDirToDoomAngle(headFwd.x, headFwd.z);

    // Keep Doom player facing synced with HMD gaze so left-stick movement always matches head direction
    if (players[consoleplayer].mo != nullptr && players[consoleplayer].playerstate == PST_LIVE) {
        players[consoleplayer].mo->angle = g_vr.vrHeadDoomAngle;
    }

    if (in.rightPoseValid) {
        vr::Quat rightWorldRot = yawQuat * in.rightRot;
        vr::Vec3 aimDir = vr::Normalize(rightWorldRot.Rotate({0.0f, 0.0f, -1.0f}));
        g_vr.vrAimActive = true;
        g_vr.vrAimDoomAngle = vr::GLDirToDoomAngle(aimDir.x, aimDir.z);
        float horiz = std::hypot(aimDir.x, aimDir.z);
        float slope = (horiz > 0.05f) ? (aimDir.y / horiz) : 0.0f;
        slope = std::clamp(slope, -2.5f, 2.5f);
        g_vr.vrAimDoomSlope = static_cast<int32_t>(slope * 65536.0f);
    } else {
        g_vr.vrAimActive = false;
    }

    g_vr.prevInput = in;
}

vr::FrameRenderState BuildFrameRenderState(const vr::ControllerInput& in) {
    vr::FrameRenderState st{};
    const bool in3D = IsPlaying3DLevel();

    st.show3DWorld = in3D;
    st.showFloatingScreen = IsMenuOrScreenMode();
    st.showWristHud = in3D && !menuactive && !automapactive;
    st.vrYawOffset = g_vr.vrYawOffset;

    vr::Quat yawQuat = vr::Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, g_vr.vrYawOffset);

    if (in3D) {
        const mobj_t* mo = players[consoleplayer].mo;
        float px = static_cast<float>(mo->x) * vr::kFixedToFloat;
        float py = static_cast<float>(mo->y) * vr::kFixedToFloat;
        float pz = static_cast<float>(mo->z) * vr::kFixedToFloat;

        // Comfort-friendly eye height anchored to Doom player height (41 units) + live vertical HMD delta
        float eyeOffsetY = (players[consoleplayer].playerstate == PST_DEAD) ? (12.0f * vr::kDoomScale) : (41.0f * vr::kDoomScale);
        vr::Vec3 anchor = vr::DoomToGL(px, py, pz) + vr::Vec3{0.0f, eyeOffsetY, 0.0f};

        vr::Vec3 hmdRel{
            in.hmdPoseValid ? (in.hmdPos.x - g_vr.hmdBasePos.x) : 0.0f,
            in.hmdPoseValid ? (in.hmdPos.y - g_vr.hmdBasePos.y) : 0.0f,
            in.hmdPoseValid ? (in.hmdPos.z - g_vr.hmdBasePos.z) : 0.0f
        };
        // Clamp horizontal room-scale offset slightly so player can't poke camera straight through thin walls
        hmdRel.x = std::clamp(hmdRel.x, -0.35f, 0.35f);
        hmdRel.z = std::clamp(hmdRel.z, -0.35f, 0.35f);
        hmdRel.y = std::clamp(hmdRel.y, -0.75f, 0.45f);

        st.playerWorldPos = anchor + yawQuat.Rotate(hmdRel);

        if (in.leftPoseValid) {
            st.leftHandValid = true;
            vr::Vec3 rel{in.leftPos.x - g_vr.hmdBasePos.x, in.leftPos.y - g_vr.hmdBasePos.y, in.leftPos.z - g_vr.hmdBasePos.z};
            st.leftHandWorld = vr::Mat4::FromPose(anchor + yawQuat.Rotate(rel), yawQuat * in.leftRot);
        }
        if (in.rightPoseValid) {
            st.rightHandValid = true;
            vr::Vec3 rel{in.rightPos.x - g_vr.hmdBasePos.x, in.rightPos.y - g_vr.hmdBasePos.y, in.rightPos.z - g_vr.hmdBasePos.z};
            st.rightHandWorld = vr::Mat4::FromPose(anchor + yawQuat.Rotate(rel), yawQuat * in.rightRot);
            st.laserLength = 14.0f;
        }

        // Floating menu/automap positioned 1.9m in front of player's gaze when opened mid-game
        vr::Quat headYawOnly = vr::Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, g_vr.vrYawOffset + vr::QuatYaw(in.hmdRot));
        vr::Vec3 screenPos = st.playerWorldPos + headYawOnly.Rotate({0.0f, 0.0f, -1.9f});
        st.floatingScreenModel = vr::Mat4::FromPose(screenPos, headYawOnly);

        // Doom damage / bonus / radiation suit screen tints (kept subtle for VR comfort)
        const player_t& pl = players[consoleplayer];
        if (pl.damagecount > 0) {
            st.tintR = 0.85f; st.tintG = 0.05f; st.tintB = 0.05f;
            st.tintA = std::min(0.28f, static_cast<float>(pl.damagecount) * 0.006f);
        } else if (pl.bonuscount > 0) {
            st.tintR = 0.95f; st.tintG = 0.85f; st.tintB = 0.25f;
            st.tintA = std::min(0.18f, static_cast<float>(pl.bonuscount) * 0.015f);
        } else if (pl.powers[pw_ironfeet] > 0) {
            st.tintR = 0.1f; st.tintG = 0.75f; st.tintB = 0.2f;
            st.tintA = 0.12f;
        }
    } else {
        // Theater space for title screen / menus / intermission
        st.playerWorldPos = in.hmdPoseValid ? in.hmdPos : vr::Vec3{0.0f, 0.0f, 0.0f};
        st.floatingScreenModel = vr::Mat4::Translation({0.0f, 0.0f, -2.1f});
        if (in.rightPoseValid) {
            st.rightHandValid = true;
            st.rightHandWorld = vr::Mat4::FromPose(in.rightPos, in.rightRot);
            st.laserLength = 2.5f;
        }
    }

    return st;
}

} // namespace

// =========================================================================
// DoomGeneric Platform Callbacks + VR Hooks (C linkage)
// =========================================================================

extern "C" {

void DG_Init(void) {
    g_vr.startTime = std::chrono::steady_clock::now();
}

void DG_DrawFrame(void) {
    // Rendering is driven synchronously by OpenXR xrWaitFrame/xrBeginFrame/xrEndFrame
}

void DG_SleepMs(uint32_t ms) {
    usleep(ms * 1000);
}

uint32_t DG_GetTicksMs(void) {
    auto now = std::chrono::steady_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - g_vr.startTime).count();
    return static_cast<uint32_t>(ms);
}

int DG_GetKey(int* pressed, unsigned char* key) {
    if (g_vr.keyQueue.empty()) return 0;
    auto ev = g_vr.keyQueue.front();
    g_vr.keyQueue.pop_front();
    if (pressed) *pressed = ev.pressed;
    if (key) *key = ev.key;
    return 1;
}

void DG_SetWindowTitle(const char* title) {
    LOGI("Doom Title: %s", title ? title : "");
}

void VR_OnLevelLoaded(void) {
    g_vr.renderer.MarkLevelDirty();
    g_vr.needSyncStartAngle = true;
    LOGI("VR_OnLevelLoaded: queued 3D sector mesh rebuild");
}

int VR_ShouldSkipSoftware3D(void) {
    // Skip software 3D column rasterizer while our OpenGL ES 3.0 VR 3D world is active
    return (IsPlaying3DLevel() && !automapactive) ? 1 : 0;
}

void VR_ApplyTiccmd(void* ticcmd_ptr) {
    if (!IsPlaying3DLevel() || menuactive) return;

    auto* cmd = static_cast<ticcmd_t*>(ticcmd_ptr);
    const auto& in = g_vr.curInput;

    // Smooth VR locomotion (left thumbstick) with run boost on left trigger
    bool running = (in.leftTrigger > 0.35f);
    float maxFwd = running ? 50.0f : 28.0f;
    float maxSide = running ? 40.0f : 24.0f;

    float fwd = (std::fabs(in.leftStick.y) > 0.12f) ? in.leftStick.y : 0.0f;
    float strafe = (std::fabs(in.leftStick.x) > 0.12f) ? in.leftStick.x : 0.0f;

    int fwdVal = static_cast<int>(fwd * maxFwd);
    int sideVal = static_cast<int>(strafe * maxSide);

    cmd->forwardmove = static_cast<signed char>(std::clamp(static_cast<int>(cmd->forwardmove) + fwdVal, -50, 50));
    cmd->sidemove = static_cast<signed char>(std::clamp(static_cast<int>(cmd->sidemove) + sideVal, -50, 50));

    // Fire (right trigger) & Use (A button)
    if (in.rightTrigger > 0.45f) {
        cmd->buttons |= BT_ATTACK;
    }
    if (in.buttonA) {
        cmd->buttons |= BT_USE;
    }

    // Weapon cycling via X/Y or grip buttons
    if (g_vr.pendingWeaponDir != 0) {
        const player_t& pl = players[consoleplayer];
        static const weapontype_t order[] = {
            wp_fist, wp_chainsaw, wp_pistol, wp_shotgun, wp_supershotgun,
            wp_chaingun, wp_missile, wp_plasma, wp_bfg
        };
        constexpr int count = static_cast<int>(sizeof(order) / sizeof(order[0]));
        weapontype_t cur = (pl.pendingweapon != wp_nochange) ? pl.pendingweapon : pl.readyweapon;
        int idx = 0;
        for (int i = 0; i < count; ++i) {
            if (order[i] == cur) { idx = i; break; }
        }
        for (int step = 0; step < count; ++step) {
            idx = (idx + g_vr.pendingWeaponDir + count) % count;
            weapontype_t w = order[idx];
            if (w == wp_supershotgun && gamemode != commercial) continue;
            if (pl.weaponowned[w]) {
                cmd->buttons |= BT_CHANGE;
                cmd->buttons |= (static_cast<int>(w) << BT_WEAPONSHIFT);
                break;
            }
        }
        g_vr.pendingWeaponDir = 0;
    }
}

int VR_GetAimOverride(uint32_t* out_angle, int32_t* out_slope) {
    if (!g_vr.vrAimActive || !IsPlaying3DLevel()) return 0;
    if (out_angle) *out_angle = g_vr.vrAimDoomAngle;
    if (out_slope) *out_slope = g_vr.vrAimDoomSlope;
    return 1;
}

uint32_t VR_GetAimAngle(uint32_t fallback_angle) {
    if (!g_vr.vrAimActive || !IsPlaying3DLevel()) return fallback_angle;
    return g_vr.vrAimDoomAngle;
}

void VR_OnWeaponFired(int weapon_type) {
    g_vr.renderer.OnWeaponFired(weapon_type);
    float amp = 0.55f;
    float dur = 0.08f;
    if (weapon_type == wp_shotgun || weapon_type == wp_supershotgun || weapon_type == wp_missile || weapon_type == wp_bfg) {
        amp = 0.95f;
        dur = 0.14f;
    } else if (weapon_type == wp_chaingun || weapon_type == wp_plasma) {
        amp = 0.45f;
        dur = 0.05f;
    }
    g_vr.xr.TriggerHaptic(1, amp, dur);
}

void VR_OnPlayerDamaged(int damage) {
    float amp = std::clamp(static_cast<float>(damage) / 50.0f, 0.25f, 0.9f);
    g_vr.xr.TriggerHaptic(0, amp, 0.15f);
    g_vr.xr.TriggerHaptic(1, amp * 0.8f, 0.15f);
}

void VR_OnFatalError(const char* message) {
    LOGE("Doom fatal error: %s", message ? message : "(null)");
    g_vr.fatalError = true;
}

// =========================================================================
// Android NativeActivity Entry Point
// =========================================================================

void android_main(struct android_app* app) {
    LOGI("=== Quest 3 Doom VR starting ===");
    app->userData = &g_vr;
    app->onAppCmd = HandleAndroidCmd;

    if (!g_vr.xr.Init(app)) {
        LOGE("OpenXR initialization failed. Exiting.");
        return;
    }

    if (!g_vr.renderer.Init()) {
        LOGE("DoomVRRenderer initialization failed. Exiting.");
        g_vr.xr.Shutdown();
        return;
    }

    // Resolve WAD (custom external WAD or bundled Freedoom Phase 1) and boot Doom engine
    std::string wadPath = ResolveWadPath(app);
    std::string arg0 = "questdoomvr";
    std::string arg1 = "-iwad";
    std::string arg2 = wadPath;
    char* argv[] = { arg0.data(), arg1.data(), arg2.data(), nullptr };

    doomgeneric_Create(3, argv);
    g_vr.doomInitialized = true;
    LOGI("Doom engine initialized successfully with WAD: %s", wadPath.c_str());

    // Main OpenXR + Doom loop
    while (!g_vr.destroyRequested && !g_vr.fatalError) {
        int events = 0;
        android_poll_source* source = nullptr;
        int timeoutMs = (!g_vr.appResumed && !g_vr.xr.IsSessionRunning()) ? 100 : 0;

        while (ALooper_pollOnce(timeoutMs, nullptr, &events, reinterpret_cast<void**>(&source)) >= 0) {
            if (source) source->process(app, source);
            if (app->destroyRequested) {
                g_vr.destroyRequested = true;
                break;
            }
            timeoutMs = 0;
        }
        if (g_vr.destroyRequested) break;

        if (!g_vr.xr.PollEvents()) break;

        if (!g_vr.xr.IsSessionRunning()) {
            usleep(10000);
            continue;
        }

        vr::FrameRenderState frameState{};

        g_vr.xr.RunFrame(
            [&](const vr::ControllerInput& input, double predictedTimeSec) {
                float dt = (g_vr.lastFrameSec > 0.0)
                               ? static_cast<float>(std::clamp(predictedTimeSec - g_vr.lastFrameSec, 0.001, 0.05))
                               : (1.0f / 90.0f);
                g_vr.lastFrameSec = predictedTimeSec;
                g_vr.curInput = input;

                if (g_vr.xr.IsSessionFocused()) {
                    ProcessVRInputToDoom(input, predictedTimeSec, dt);
                }

                // Advance classic Doom simulation (35Hz internal tics handled automatically by TryRunTics)
                doomgeneric_Tick();

                frameState = BuildFrameRenderState(input);
                g_vr.renderer.BeginFrameUpdate(dt,
                                               reinterpret_cast<const uint32_t*>(DG_ScreenBuffer),
                                               DOOMGENERIC_RESX,
                                               DOOMGENERIC_RESY,
                                               frameState);
            },
            [&](const vr::EyeRenderTarget& eye) {
                vr::Mat4 proj = vr::Mat4::FromOpenXRFov(eye.fov, 0.05f, 300.0f);
                vr::Mat4 view = vr::Mat4::Identity();
                vr::Vec3 eyeWorldPos{};

                if (frameState.show3DWorld) {
                    const mobj_t* mo = players[consoleplayer].mo;
                    float px = static_cast<float>(mo->x) * vr::kFixedToFloat;
                    float py = static_cast<float>(mo->y) * vr::kFixedToFloat;
                    float pz = static_cast<float>(mo->z) * vr::kFixedToFloat;
                    float eyeOffsetY = (players[consoleplayer].playerstate == PST_DEAD)
                                           ? (12.0f * vr::kDoomScale)
                                           : (41.0f * vr::kDoomScale);
                    vr::Vec3 anchor = vr::DoomToGL(px, py, pz) + vr::Vec3{0.0f, eyeOffsetY, 0.0f};

                    vr::Vec3 eyeRel{
                        std::clamp(eye.pose.position.x - g_vr.hmdBasePos.x, -0.35f, 0.35f),
                        std::clamp(eye.pose.position.y - g_vr.hmdBasePos.y, -0.75f, 0.45f),
                        std::clamp(eye.pose.position.z - g_vr.hmdBasePos.z, -0.35f, 0.35f)
                    };
                    vr::Quat yawQuat = vr::Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, frameState.vrYawOffset);
                    eyeWorldPos = anchor + yawQuat.Rotate(eyeRel);
                    vr::Quat eyeWorldRot = yawQuat * vr::Quat::FromXr(eye.pose.orientation);
                    view = vr::Mat4::FromPoseInverse(eyeWorldPos, eyeWorldRot);
                } else {
                    eyeWorldPos = {eye.pose.position.x, eye.pose.position.y, eye.pose.position.z};
                    vr::Quat eyeRot = vr::Quat::FromXr(eye.pose.orientation);
                    view = vr::Mat4::FromPoseInverse(eyeWorldPos, eyeRot);
                }

                g_vr.renderer.RenderEye(proj, view, eyeWorldPos, frameState);
            });
    }

    LOGI("=== Quest 3 Doom VR shutting down ===");
    g_vr.renderer.Shutdown();
    g_vr.xr.Shutdown();
}

} // extern "C"
