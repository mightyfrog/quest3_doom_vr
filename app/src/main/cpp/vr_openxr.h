#pragma once

#include "vr_math.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <android_native_app_glue.h>
#include <cstdint>
#include <functional>
#include <vector>

#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#include <jni.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

namespace vr {

struct ControllerInput {
    bool leftPoseValid = false;
    Vec3 leftPos{};
    Quat leftRot{};

    bool rightPoseValid = false;
    Vec3 rightPos{};
    Quat rightRot{};

    bool hmdPoseValid = false;
    Vec3 hmdPos{};
    Quat hmdRot{};

    Vec2 leftStick{};
    Vec2 rightStick{};
    float leftTrigger = 0.0f;
    float rightTrigger = 0.0f;
    float leftSqueeze = 0.0f;
    float rightSqueeze = 0.0f;

    bool buttonA = false;
    bool buttonB = false;
    bool buttonX = false;
    bool buttonY = false;
    bool buttonMenu = false;
};

struct EyeRenderTarget {
    int eyeIndex = 0;
    int width = 0;
    int height = 0;
    XrPosef pose{};
    XrFovf fov{};
};

class OpenXRContext {
public:
    bool Init(android_app* app);
    void Shutdown();

    // Polls OpenXR events; returns false when the application should exit
    bool PollEvents();

    bool IsSessionRunning() const { return sessionRunning_; }
    bool IsSessionFocused() const { return sessionState_ == XR_SESSION_STATE_FOCUSED; }

    // Trigger Touch controller haptic pulse (hand: 0 = left, 1 = right)
    void TriggerHaptic(int hand, float amplitude, float durationSec);

    // Execute one complete OpenXR frame: WaitFrame -> PollActions -> BeginFrame -> Render both eyes -> EndFrame
    using PreRenderCallback = std::function<void(const ControllerInput&, double predictedTimeSec)>;
    using RenderEyeCallback = std::function<void(const EyeRenderTarget&)>;

    void RunFrame(const PreRenderCallback& preRender, const RenderEyeCallback& renderEye);

private:
    bool InitEGL();
    void ShutdownEGL();
    bool CreateInstance(android_app* app);
    bool CreateSession();
    bool CreateSwapchains();
    bool CreateActions();
    void PollActions(XrTime predictedTime, ControllerInput& outInput);

    struct SwapchainData {
        XrSwapchain handle = XR_NULL_HANDLE;
        int32_t width = 0;
        int32_t height = 0;
        std::vector<XrSwapchainImageOpenGLESKHR> images;
        std::vector<GLuint> depthRBs;
        std::vector<GLuint> fbos;
    };

    EGLDisplay eglDisplay_ = EGL_NO_DISPLAY;
    EGLConfig eglConfig_ = nullptr;
    EGLContext eglContext_ = EGL_NO_CONTEXT;
    EGLSurface eglSurface_ = EGL_NO_SURFACE;

    XrInstance instance_ = XR_NULL_HANDLE;
    XrSystemId systemId_ = XR_NULL_SYSTEM_ID;
    XrSession session_ = XR_NULL_HANDLE;
    XrSessionState sessionState_ = XR_SESSION_STATE_UNKNOWN;
    bool sessionRunning_ = false;
    bool exitRequested_ = false;

    XrSpace localSpace_ = XR_NULL_HANDLE;
    XrSpace viewSpace_ = XR_NULL_HANDLE;
    XrSpace handSpaces_[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};

    std::vector<XrViewConfigurationView> viewConfigs_;
    std::vector<SwapchainData> swapchains_;

    XrActionSet actionSet_ = XR_NULL_HANDLE;
    XrPath handPaths_[2] = {XR_NULL_PATH, XR_NULL_PATH};
    XrAction actPose_ = XR_NULL_HANDLE;
    XrAction actLeftStick_ = XR_NULL_HANDLE;
    XrAction actRightStick_ = XR_NULL_HANDLE;
    XrAction actLeftTrigger_ = XR_NULL_HANDLE;
    XrAction actRightTrigger_ = XR_NULL_HANDLE;
    XrAction actLeftSqueeze_ = XR_NULL_HANDLE;
    XrAction actRightSqueeze_ = XR_NULL_HANDLE;
    XrAction actButtonA_ = XR_NULL_HANDLE;
    XrAction actButtonB_ = XR_NULL_HANDLE;
    XrAction actButtonX_ = XR_NULL_HANDLE;
    XrAction actButtonY_ = XR_NULL_HANDLE;
    XrAction actButtonMenu_ = XR_NULL_HANDLE;
    XrAction actHaptic_ = XR_NULL_HANDLE;

    bool hasRefreshRateExt_ = false;
};

} // namespace vr
