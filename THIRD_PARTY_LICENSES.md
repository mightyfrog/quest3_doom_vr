# Third-Party Licenses

This project bundles or depends on the following open-source components:

## 1. doomgeneric (Doom Engine Core)
- **Location**: `third_party/doomgeneric-master/`
- **License**: GNU General Public License v2.0 (GPL-2.0)
- **License text**: [third_party/doomgeneric-master/LICENSE](third_party/doomgeneric-master/LICENSE) (also copied to root [LICENSE](LICENSE))
- **Upstream**: https://github.com/ozkl/doomgeneric

## 2. Freedoom Phase 1 (`freedoom1.wad`, v0.13.0)
- **Location**: `app/src/main/assets/freedoom1.wad`
- **License**: BSD 3-Clause License
- **License text**: [third_party/freedoom/COPYING.txt](third_party/freedoom/COPYING.txt)
- **Credits**: [third_party/freedoom/CREDITS.txt](third_party/freedoom/CREDITS.txt)
- **Upstream**: https://github.com/freedoom/freedoom

## 3. Khronos OpenXR Loader for Android
- **Dependency**: `org.khronos.openxr:openxr_loader_for_android:1.1.65` (fetched from Maven Central during Gradle build; not vendored in this repository)
- **License**: Apache License 2.0
- **Upstream**: https://github.com/KhronosGroup/OpenXR-SDK-Source
