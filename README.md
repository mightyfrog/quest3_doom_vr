English | [日本語](README.ja.md)

# Quest 3 Doom VR (OpenXR Native Port)

A **native OpenXR + OpenGL ES 3.0 full 6DoF VR port of Doom** for Meta Quest 3 / 3S / 2 / Pro.
Built on top of the `doomgeneric` Doom engine core, it features real-time stereoscopic 3D WAD rendering, independent right-controller 6DoF aiming and firing, real-time 3D voxel-extruded weapons from the active WAD, haptic feedback, and an OpenSL ES stereo SFX mixer with a lightweight `MUS` music synthesizer.

## Screenshots

| Menu | Gameplay |
| :---: | :---: |
| ![Menu](screenshots/1.jpg) | ![Gameplay](screenshots/2.jpg) |

## Features

- **Full 6DoF Stereoscopic VR**: Independent per-eye OpenXR 1.1 (`XR_KHR_opengl_es_enable`) rendering with 90 Hz refresh-rate request.
- **Native Doom Engine**: Runs full WAD gameplay logic—doors, lifts, crushers, enemy AI, animated textures, status bar, and saves—via the native C engine.
- **Independent 6DoF Aiming & 3D Voxel Weapons**:
  - Aim and shoot independently with the right Touch controller (horizontal yaw + vertical pitch).
  - Extrudes the active WAD's authentic weapon sprites (`ps_weapon` and `ps_flash`, including firing, reload, weapon-switch animations, and muzzle flashes) into real-time 3D voxel meshes held in your right hand.
  - Red laser sight beam for ranged weapons and Touch controller haptic feedback on firing and taking damage.
- **Left-Hand Floating HUD**: Displays the classic Doom status bar (health, armor, ammo, keys, and Doomguy's face) anchored at the left controller position during gameplay.
- **Audio**: OpenSL ES 16-channel stereo mixer playing WAD `DS*` sound effects, plus a built-in lightweight Doom `MUS` music synthesizer.
- **Bundled Freedoom & Custom WAD Support**: Ships with the open-source Freedoom Phase 1 (`freedoom1.wad`) ready to play out of the box, and automatically prioritizes user-supplied WAD files pushed via `adb`.

## Controls (Meta Quest Touch / Touch Plus)

### 3D Gameplay
| Input | Action |
|---|---|
| **Left Thumbstick** | Smooth movement / strafing relative to head (HMD) gaze |
| **Right Thumbstick (Left / Right)** | Fast analog smooth turn (hold to turn continuously) |
| **Right Trigger** | Fire (shoots along the right controller's laser) |
| **Left Trigger** | Run |
| **A Button** | Use (open doors / activate switches) |
| **B Button** | Toggle Automap |
| **X / Y Buttons (or Left / Right Grip)** | Previous / Next weapon |
| **Left Menu Button** | Toggle Doom Menu (ESC) |

### Title Screen / Menus
| Input | Action |
|---|---|
| **Left / Right Thumbstick** | Navigate menu |
| **A Button / Right Trigger** | Confirm (Enter) |
| **B Button / Left Menu Button** | Back / Toggle Menu (ESC) |

## Build Requirements & Instructions

### Prerequisites
- **JDK**: 17–21
- **Android SDK**: `compileSdk 35` (`platforms;android-35`)
- **Android NDK**: `27.3.13750724`
- **CMake**: `3.22.1`

### Build
Set the `ANDROID_HOME` environment variable (or create a `local.properties` file in the project root with `sdk.dir=...`), then run:

**Windows (PowerShell):**
```powershell
.\gradlew.bat assembleDebug
```

**macOS / Linux:**
```bash
./gradlew assembleDebug
```

Output APK: `app/build/outputs/apk/debug/app-debug.apk`

## Installation on Meta Quest 3

1. Enable Developer Mode on your Meta Quest 3 and connect it to your PC via USB-C.
2. Install the APK:
   ```powershell
   adb install -r app/build/outputs/apk/debug/app-debug.apk
   ```
3. On Quest 3, open **App Library**, filter by **Unknown Sources**, and launch **Doom VR (Quest 3)**.

## Using Custom WADs (`doom.wad`, `doom2.wad`, etc.)

Push your own WAD file to the app's external files directory. On the next launch, it will automatically take priority over the bundled `freedoom1.wad` (no storage permission prompt required):

```powershell
adb shell mkdir -p /sdcard/Android/data/org.mightyfrog.android.doom/files
adb push doom.wad /sdcard/Android/data/org.mightyfrog.android.doom/files/doom.wad
```

Supported filenames (in priority order): `doom.wad`, `doom2.wad`, `plutonia.wad`, `tnt.wad`, `doom1.wad`, `freedoom2.wad`, `freedoom1.wad`

## Licenses

- The engine (derived from `doomgeneric`) is licensed under the **GNU General Public License v2.0 (GPL-2.0)**. See [LICENSE](LICENSE) for full terms.
- See [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md) for license details and attributions covering the bundled Freedoom `freedoom1.wad` asset and external dependencies.
