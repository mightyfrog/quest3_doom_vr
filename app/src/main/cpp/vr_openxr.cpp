#include "vr_openxr.h"

#include <android/log.h>
#include <algorithm>
#include <cstring>
#include <string>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "QuestDoomVR", __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, "QuestDoomVR", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "QuestDoomVR", __VA_ARGS__)

#define XR_CHECK(call)                                                     \
    do {                                                                   \
        XrResult _res = (call);                                            \
        if (XR_FAILED(_res)) {                                             \
            LOGE("OpenXR call failed (%d): %s", static_cast<int>(_res), #call); \
            return false;                                                  \
        }                                                                  \
    } while (0)

namespace vr {

bool OpenXRContext::Init(android_app* app) {
    if (!InitEGL()) {
        LOGE("Failed to initialize EGL");
        return false;
    }
    if (!CreateInstance(app)) {
        LOGE("Failed to create OpenXR instance");
        return false;
    }
    if (!CreateSession()) {
        LOGE("Failed to create OpenXR session");
        return false;
    }
    if (!CreateSwapchains()) {
        LOGE("Failed to create OpenXR swapchains");
        return false;
    }
    if (!CreateActions()) {
        LOGE("Failed to create OpenXR actions");
        return false;
    }

    LOGI("OpenXR initialized successfully for Meta Quest");
    return true;
}

void OpenXRContext::Shutdown() {
    for (auto& sc : swapchains_) {
        if (!sc.fbos.empty()) glDeleteFramebuffers(static_cast<GLsizei>(sc.fbos.size()), sc.fbos.data());
        if (!sc.depthRBs.empty()) glDeleteRenderbuffers(static_cast<GLsizei>(sc.depthRBs.size()), sc.depthRBs.data());
        if (sc.handle != XR_NULL_HANDLE) xrDestroySwapchain(sc.handle);
    }
    swapchains_.clear();

    for (int i = 0; i < 2; ++i) {
        if (handSpaces_[i] != XR_NULL_HANDLE) {
            xrDestroySpace(handSpaces_[i]);
            handSpaces_[i] = XR_NULL_HANDLE;
        }
    }
    if (localSpace_ != XR_NULL_HANDLE) { xrDestroySpace(localSpace_); localSpace_ = XR_NULL_HANDLE; }
    if (viewSpace_ != XR_NULL_HANDLE) { xrDestroySpace(viewSpace_); viewSpace_ = XR_NULL_HANDLE; }
    if (actionSet_ != XR_NULL_HANDLE) { xrDestroyActionSet(actionSet_); actionSet_ = XR_NULL_HANDLE; }
    if (session_ != XR_NULL_HANDLE) { xrDestroySession(session_); session_ = XR_NULL_HANDLE; }
    if (instance_ != XR_NULL_HANDLE) { xrDestroyInstance(instance_); instance_ = XR_NULL_HANDLE; }

    ShutdownEGL();
}

bool OpenXRContext::InitEGL() {
    eglDisplay_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (eglDisplay_ == EGL_NO_DISPLAY) return false;

    EGLint major = 0, minor = 0;
    if (!eglInitialize(eglDisplay_, &major, &minor)) return false;

    const EGLint configAttribs[] = {
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 0,
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_NONE
    };

    EGLint numConfigs = 0;
    if (!eglChooseConfig(eglDisplay_, configAttribs, &eglConfig_, 1, &numConfigs) || numConfigs < 1) {
        LOGE("eglChooseConfig failed");
        return false;
    }

    const EGLint ctxAttribs[] = {
        EGL_CONTEXT_CLIENT_VERSION, 3,
        EGL_NONE
    };
    eglContext_ = eglCreateContext(eglDisplay_, eglConfig_, EGL_NO_CONTEXT, ctxAttribs);
    if (eglContext_ == EGL_NO_CONTEXT) {
        LOGE("eglCreateContext failed");
        return false;
    }

    const EGLint pbufAttribs[] = {
        EGL_WIDTH, 16,
        EGL_HEIGHT, 16,
        EGL_NONE
    };
    eglSurface_ = eglCreatePbufferSurface(eglDisplay_, eglConfig_, pbufAttribs);
    if (eglSurface_ == EGL_NO_SURFACE) {
        LOGE("eglCreatePbufferSurface failed");
        return false;
    }

    if (!eglMakeCurrent(eglDisplay_, eglSurface_, eglSurface_, eglContext_)) {
        LOGE("eglMakeCurrent failed");
        return false;
    }

    LOGI("EGL %d.%d initialized, GL_RENDERER: %s", major, minor, glGetString(GL_RENDERER));
    return true;
}

void OpenXRContext::ShutdownEGL() {
    if (eglDisplay_ != EGL_NO_DISPLAY) {
        eglMakeCurrent(eglDisplay_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (eglSurface_ != EGL_NO_SURFACE) eglDestroySurface(eglDisplay_, eglSurface_);
        if (eglContext_ != EGL_NO_CONTEXT) eglDestroyContext(eglDisplay_, eglContext_);
        eglTerminate(eglDisplay_);
    }
    eglDisplay_ = EGL_NO_DISPLAY;
    eglContext_ = EGL_NO_CONTEXT;
    eglSurface_ = EGL_NO_SURFACE;
}

bool OpenXRContext::CreateInstance(android_app* app) {
    // Initialize Android OpenXR loader first
    PFN_xrInitializeLoaderKHR pfnInitLoader = nullptr;
    XrResult r = xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR",
                                       reinterpret_cast<PFN_xrVoidFunction*>(&pfnInitLoader));
    if (XR_SUCCEEDED(r) && pfnInitLoader != nullptr) {
        XrLoaderInitInfoAndroidKHR loaderInfo{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
        loaderInfo.applicationVM = app->activity->vm;
        loaderInfo.applicationContext = app->activity->clazz;
        XR_CHECK(pfnInitLoader(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&loaderInfo)));
    }

    // Check available extensions
    uint32_t extCount = 0;
    xrEnumerateInstanceExtensionProperties(nullptr, 0, &extCount, nullptr);
    std::vector<XrExtensionProperties> exts(extCount, {XR_TYPE_EXTENSION_PROPERTIES});
    if (extCount > 0) {
        xrEnumerateInstanceExtensionProperties(nullptr, extCount, &extCount, exts.data());
    }

    auto hasExt = [&](const char* name) {
        for (const auto& e : exts) {
            if (std::strcmp(e.extensionName, name) == 0) return true;
        }
        return false;
    };

    std::vector<const char*> enabledExts = {
        XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME,
        XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME,
    };

    hasRefreshRateExt_ = hasExt(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    if (hasRefreshRateExt_) {
        enabledExts.push_back(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    }

    XrInstanceCreateInfoAndroidKHR androidCI{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    androidCI.applicationVM = app->activity->vm;
    androidCI.applicationActivity = app->activity->clazz;

    XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
    ci.next = &androidCI;
    std::strncpy(ci.applicationInfo.applicationName, "Quest3DoomVR", XR_MAX_APPLICATION_NAME_SIZE - 1);
    ci.applicationInfo.applicationVersion = 1;
    std::strncpy(ci.applicationInfo.engineName, "DoomGenericOpenXR", XR_MAX_ENGINE_NAME_SIZE - 1);
    ci.applicationInfo.engineVersion = 1;
    ci.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    ci.enabledExtensionCount = static_cast<uint32_t>(enabledExts.size());
    ci.enabledExtensionNames = enabledExts.data();

    XR_CHECK(xrCreateInstance(&ci, &instance_));

    XrSystemGetInfo sysInfo{XR_TYPE_SYSTEM_GET_INFO};
    sysInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XR_CHECK(xrGetSystem(instance_, &sysInfo, &systemId_));

    return true;
}

bool OpenXRContext::CreateSession() {
    // OpenXR spec mandates calling xrGetOpenGLESGraphicsRequirementsKHR before xrCreateSession
    PFN_xrGetOpenGLESGraphicsRequirementsKHR pfnGetReqs = nullptr;
    XR_CHECK(xrGetInstanceProcAddr(instance_, "xrGetOpenGLESGraphicsRequirementsKHR",
                                   reinterpret_cast<PFN_xrVoidFunction*>(&pfnGetReqs)));
    XrGraphicsRequirementsOpenGLESKHR reqs{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
    XR_CHECK(pfnGetReqs(instance_, systemId_, &reqs));

    XrGraphicsBindingOpenGLESAndroidKHR binding{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
    binding.display = eglDisplay_;
    binding.config = eglConfig_;
    binding.context = eglContext_;

    XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
    sci.next = &binding;
    sci.systemId = systemId_;
    XR_CHECK(xrCreateSession(instance_, &sci, &session_));

    // Request 90 Hz on Quest 3 if supported
    if (hasRefreshRateExt_) {
        PFN_xrRequestDisplayRefreshRateFB pfnReqRate = nullptr;
        if (XR_SUCCEEDED(xrGetInstanceProcAddr(instance_, "xrRequestDisplayRefreshRateFB",
                                               reinterpret_cast<PFN_xrVoidFunction*>(&pfnReqRate))) && pfnReqRate) {
            pfnReqRate(session_, 90.0f);
        }
    }

    XrReferenceSpaceCreateInfo spaceCI{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    spaceCI.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    spaceCI.poseInReferenceSpace.orientation.w = 1.0f;
    XR_CHECK(xrCreateReferenceSpace(session_, &spaceCI, &localSpace_));

    spaceCI.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    XR_CHECK(xrCreateReferenceSpace(session_, &spaceCI, &viewSpace_));

    return true;
}

bool OpenXRContext::CreateSwapchains() {
    uint32_t viewCount = 0;
    XR_CHECK(xrEnumerateViewConfigurationViews(instance_, systemId_,
                                               XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                               0, &viewCount, nullptr));
    viewConfigs_.assign(viewCount, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
    XR_CHECK(xrEnumerateViewConfigurationViews(instance_, systemId_,
                                               XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                               viewCount, &viewCount, viewConfigs_.data()));

    uint32_t fmtCount = 0;
    XR_CHECK(xrEnumerateSwapchainFormats(session_, 0, &fmtCount, nullptr));
    std::vector<int64_t> formats(fmtCount);
    XR_CHECK(xrEnumerateSwapchainFormats(session_, fmtCount, &fmtCount, formats.data()));

    int64_t chosenFormat = formats[0];
    for (int64_t f : formats) {
        if (f == GL_SRGB8_ALPHA8) { chosenFormat = f; break; }
    }
    if (chosenFormat != GL_SRGB8_ALPHA8) {
        for (int64_t f : formats) {
            if (f == GL_RGBA8) { chosenFormat = f; break; }
        }
    }

    swapchains_.resize(viewCount);
    for (uint32_t i = 0; i < viewCount; ++i) {
        auto& sc = swapchains_[i];
        sc.width = static_cast<int32_t>(viewConfigs_[i].recommendedImageRectWidth);
        sc.height = static_cast<int32_t>(viewConfigs_[i].recommendedImageRectHeight);

        XrSwapchainCreateInfo sci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        sci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        sci.format = chosenFormat;
        sci.sampleCount = 1;
        sci.width = static_cast<uint32_t>(sc.width);
        sci.height = static_cast<uint32_t>(sc.height);
        sci.faceCount = 1;
        sci.arraySize = 1;
        sci.mipCount = 1;
        XR_CHECK(xrCreateSwapchain(session_, &sci, &sc.handle));

        uint32_t imgCount = 0;
        XR_CHECK(xrEnumerateSwapchainImages(sc.handle, 0, &imgCount, nullptr));
        sc.images.assign(imgCount, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
        XR_CHECK(xrEnumerateSwapchainImages(sc.handle, imgCount, &imgCount,
                                            reinterpret_cast<XrSwapchainImageBaseHeader*>(sc.images.data())));

        sc.depthRBs.resize(imgCount);
        sc.fbos.resize(imgCount);
        glGenRenderbuffers(static_cast<GLsizei>(imgCount), sc.depthRBs.data());
        glGenFramebuffers(static_cast<GLsizei>(imgCount), sc.fbos.data());

        for (uint32_t j = 0; j < imgCount; ++j) {
            glBindRenderbuffer(GL_RENDERBUFFER, sc.depthRBs[j]);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, sc.width, sc.height);

            glBindFramebuffer(GL_FRAMEBUFFER, sc.fbos[j]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sc.images[j].image, 0);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, sc.depthRBs[j]);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        LOGI("Swapchain eye %u created: %dx%d (%u images)", i, sc.width, sc.height, imgCount);
    }

    return true;
}

bool OpenXRContext::CreateActions() {
    XrActionSetCreateInfo asci{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::strncpy(asci.actionSetName, "doom_vr_controls", XR_MAX_ACTION_SET_NAME_SIZE - 1);
    std::strncpy(asci.localizedActionSetName, "Doom VR Controls", XR_MAX_LOCALIZED_ACTION_SET_NAME_SIZE - 1);
    asci.priority = 0;
    XR_CHECK(xrCreateActionSet(instance_, &asci, &actionSet_));

    XR_CHECK(xrStringToPath(instance_, "/user/hand/left", &handPaths_[0]));
    XR_CHECK(xrStringToPath(instance_, "/user/hand/right", &handPaths_[1]));

    auto makeAction = [&](const char* name, const char* loc, XrActionType type,
                          uint32_t subCount, const XrPath* subs, XrAction* out) -> bool {
        XrActionCreateInfo aci{XR_TYPE_ACTION_CREATE_INFO};
        aci.actionType = type;
        std::strncpy(aci.actionName, name, XR_MAX_ACTION_NAME_SIZE - 1);
        std::strncpy(aci.localizedActionName, loc, XR_MAX_LOCALIZED_ACTION_NAME_SIZE - 1);
        aci.countSubactionPaths = subCount;
        aci.subactionPaths = subs;
        return XR_SUCCEEDED(xrCreateAction(actionSet_, &aci, out));
    };

    if (!makeAction("hand_pose", "Hand Pose", XR_ACTION_TYPE_POSE_INPUT, 2, handPaths_, &actPose_)) return false;
    if (!makeAction("left_stick", "Move", XR_ACTION_TYPE_VECTOR2F_INPUT, 0, nullptr, &actLeftStick_)) return false;
    if (!makeAction("right_stick", "Turn", XR_ACTION_TYPE_VECTOR2F_INPUT, 0, nullptr, &actRightStick_)) return false;
    if (!makeAction("left_trigger", "Run", XR_ACTION_TYPE_FLOAT_INPUT, 0, nullptr, &actLeftTrigger_)) return false;
    if (!makeAction("right_trigger", "Fire", XR_ACTION_TYPE_FLOAT_INPUT, 0, nullptr, &actRightTrigger_)) return false;
    if (!makeAction("left_squeeze", "Left Grip", XR_ACTION_TYPE_FLOAT_INPUT, 0, nullptr, &actLeftSqueeze_)) return false;
    if (!makeAction("right_squeeze", "Right Grip", XR_ACTION_TYPE_FLOAT_INPUT, 0, nullptr, &actRightSqueeze_)) return false;
    if (!makeAction("btn_a", "Use / Confirm", XR_ACTION_TYPE_BOOLEAN_INPUT, 0, nullptr, &actButtonA_)) return false;
    if (!makeAction("btn_b", "Automap / Back", XR_ACTION_TYPE_BOOLEAN_INPUT, 0, nullptr, &actButtonB_)) return false;
    if (!makeAction("btn_x", "Previous Weapon", XR_ACTION_TYPE_BOOLEAN_INPUT, 0, nullptr, &actButtonX_)) return false;
    if (!makeAction("btn_y", "Next Weapon", XR_ACTION_TYPE_BOOLEAN_INPUT, 0, nullptr, &actButtonY_)) return false;
    if (!makeAction("btn_menu", "Menu", XR_ACTION_TYPE_BOOLEAN_INPUT, 0, nullptr, &actButtonMenu_)) return false;
    if (!makeAction("haptic", "Haptic Feedback", XR_ACTION_TYPE_VIBRATION_OUTPUT, 2, handPaths_, &actHaptic_)) return false;

    auto pathOf = [&](const char* str) -> XrPath {
        XrPath p = XR_NULL_PATH;
        xrStringToPath(instance_, str, &p);
        return p;
    };

    // Bindings for Meta Quest Touch / Touch Plus controllers
    std::vector<XrActionSuggestedBinding> bindings = {
        {actPose_, pathOf("/user/hand/left/input/aim/pose")},
        {actPose_, pathOf("/user/hand/right/input/aim/pose")},
        {actLeftStick_, pathOf("/user/hand/left/input/thumbstick")},
        {actRightStick_, pathOf("/user/hand/right/input/thumbstick")},
        {actLeftTrigger_, pathOf("/user/hand/left/input/trigger/value")},
        {actRightTrigger_, pathOf("/user/hand/right/input/trigger/value")},
        {actLeftSqueeze_, pathOf("/user/hand/left/input/squeeze/value")},
        {actRightSqueeze_, pathOf("/user/hand/right/input/squeeze/value")},
        {actButtonA_, pathOf("/user/hand/right/input/a/click")},
        {actButtonB_, pathOf("/user/hand/right/input/b/click")},
        {actButtonX_, pathOf("/user/hand/left/input/x/click")},
        {actButtonY_, pathOf("/user/hand/left/input/y/click")},
        {actButtonMenu_, pathOf("/user/hand/left/input/menu/click")},
        {actHaptic_, pathOf("/user/hand/left/output/haptic")},
        {actHaptic_, pathOf("/user/hand/right/output/haptic")},
    };

    XrInteractionProfileSuggestedBinding suggested{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    suggested.interactionProfile = pathOf("/interaction_profiles/oculus/touch_controller");
    suggested.suggestedBindings = bindings.data();
    suggested.countSuggestedBindings = static_cast<uint32_t>(bindings.size());
    XR_CHECK(xrSuggestInteractionProfileBindings(instance_, &suggested));

    XrSessionActionSetsAttachInfo attachInfo{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attachInfo.countActionSets = 1;
    attachInfo.actionSets = &actionSet_;
    XR_CHECK(xrAttachSessionActionSets(session_, &attachInfo));

    for (int i = 0; i < 2; ++i) {
        XrActionSpaceCreateInfo spCI{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        spCI.action = actPose_;
        spCI.subactionPath = handPaths_[i];
        spCI.poseInActionSpace.orientation.w = 1.0f;
        XR_CHECK(xrCreateActionSpace(session_, &spCI, &handSpaces_[i]));
    }

    return true;
}

bool OpenXRContext::PollEvents() {
    XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(instance_, &ev) == XR_SUCCESS) {
        switch (ev.type) {
            case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED: {
                auto* sc = reinterpret_cast<XrEventDataSessionStateChanged*>(&ev);
                sessionState_ = sc->state;
                LOGI("OpenXR session state -> %d", static_cast<int>(sessionState_));

                if (sessionState_ == XR_SESSION_STATE_READY) {
                    XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
                    bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                    if (XR_SUCCEEDED(xrBeginSession(session_, &bi))) {
                        sessionRunning_ = true;
                    }
                } else if (sessionState_ == XR_SESSION_STATE_STOPPING) {
                    xrEndSession(session_);
                    sessionRunning_ = false;
                } else if (sessionState_ == XR_SESSION_STATE_EXITING ||
                           sessionState_ == XR_SESSION_STATE_LOSS_PENDING) {
                    exitRequested_ = true;
                    sessionRunning_ = false;
                }
                break;
            }
            case XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING:
                exitRequested_ = true;
                break;
            default:
                break;
        }
        ev = {XR_TYPE_EVENT_DATA_BUFFER};
    }
    return !exitRequested_;
}

void OpenXRContext::TriggerHaptic(int hand, float amplitude, float durationSec) {
    if (!sessionRunning_ || sessionState_ != XR_SESSION_STATE_FOCUSED) return;
    if (hand < 0 || hand > 1) return;

    XrHapticVibration vib{XR_TYPE_HAPTIC_VIBRATION};
    vib.amplitude = std::max(0.0f, std::min(1.0f, amplitude));
    vib.duration = static_cast<XrDuration>(durationSec * 1e9f);
    vib.frequency = XR_FREQUENCY_UNSPECIFIED;

    XrHapticActionInfo hi{XR_TYPE_HAPTIC_ACTION_INFO};
    hi.action = actHaptic_;
    hi.subactionPath = handPaths_[hand];
    xrApplyHapticFeedback(session_, &hi, reinterpret_cast<const XrHapticBaseHeader*>(&vib));
}

void OpenXRContext::PollActions(XrTime predictedTime, ControllerInput& out) {
    out = ControllerInput{};

    // Always locate HMD in local space
    XrSpaceLocation hmdLoc{XR_TYPE_SPACE_LOCATION};
    if (XR_SUCCEEDED(xrLocateSpace(viewSpace_, localSpace_, predictedTime, &hmdLoc))) {
        constexpr XrSpaceLocationFlags kValidFlags =
            XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
        if ((hmdLoc.locationFlags & kValidFlags) == kValidFlags) {
            out.hmdPoseValid = true;
            out.hmdPos = {hmdLoc.pose.position.x, hmdLoc.pose.position.y, hmdLoc.pose.position.z};
            out.hmdRot = Quat::FromXr(hmdLoc.pose.orientation);
        }
    }

    if (sessionState_ != XR_SESSION_STATE_FOCUSED) return;

    XrActiveActionSet activeSet{actionSet_, XR_NULL_PATH};
    XrActionsSyncInfo syncInfo{XR_TYPE_ACTIONS_SYNC_INFO};
    syncInfo.countActiveActionSets = 1;
    syncInfo.activeActionSets = &activeSet;
    if (XR_FAILED(xrSyncActions(session_, &syncInfo))) return;

    // Locate left and right hands
    for (int i = 0; i < 2; ++i) {
        XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
        if (XR_SUCCEEDED(xrLocateSpace(handSpaces_[i], localSpace_, predictedTime, &loc))) {
            constexpr XrSpaceLocationFlags kValid =
                XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
            if ((loc.locationFlags & kValid) == kValid) {
                if (i == 0) {
                    out.leftPoseValid = true;
                    out.leftPos = {loc.pose.position.x, loc.pose.position.y, loc.pose.position.z};
                    out.leftRot = Quat::FromXr(loc.pose.orientation);
                } else {
                    out.rightPoseValid = true;
                    out.rightPos = {loc.pose.position.x, loc.pose.position.y, loc.pose.position.z};
                    out.rightRot = Quat::FromXr(loc.pose.orientation);
                }
            }
        }
    }

    auto readVec2 = [&](XrAction act) -> Vec2 {
        XrActionStateVector2f st{XR_TYPE_ACTION_STATE_VECTOR2F};
        XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
        gi.action = act;
        if (XR_SUCCEEDED(xrGetActionStateVector2f(session_, &gi, &st)) && st.isActive) {
            return {st.currentState.x, st.currentState.y};
        }
        return {0.0f, 0.0f};
    };

    auto readFloat = [&](XrAction act) -> float {
        XrActionStateFloat st{XR_TYPE_ACTION_STATE_FLOAT};
        XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
        gi.action = act;
        if (XR_SUCCEEDED(xrGetActionStateFloat(session_, &gi, &st)) && st.isActive) {
            return st.currentState;
        }
        return 0.0f;
    };

    auto readBool = [&](XrAction act) -> bool {
        XrActionStateBoolean st{XR_TYPE_ACTION_STATE_BOOLEAN};
        XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
        gi.action = act;
        if (XR_SUCCEEDED(xrGetActionStateBoolean(session_, &gi, &st)) && st.isActive) {
            return st.currentState == XR_TRUE;
        }
        return false;
    };

    out.leftStick = readVec2(actLeftStick_);
    out.rightStick = readVec2(actRightStick_);
    out.leftTrigger = readFloat(actLeftTrigger_);
    out.rightTrigger = readFloat(actRightTrigger_);
    out.leftSqueeze = readFloat(actLeftSqueeze_);
    out.rightSqueeze = readFloat(actRightSqueeze_);
    out.buttonA = readBool(actButtonA_);
    out.buttonB = readBool(actButtonB_);
    out.buttonX = readBool(actButtonX_);
    out.buttonY = readBool(actButtonY_);
    out.buttonMenu = readBool(actButtonMenu_);
}

void OpenXRContext::RunFrame(const PreRenderCallback& preRender, const RenderEyeCallback& renderEye) {
    if (!sessionRunning_) return;

    XrFrameWaitInfo waitInfo{XR_TYPE_FRAME_WAIT_INFO};
    XrFrameState frameState{XR_TYPE_FRAME_STATE};
    if (XR_FAILED(xrWaitFrame(session_, &waitInfo, &frameState))) return;

    XrFrameBeginInfo beginInfo{XR_TYPE_FRAME_BEGIN_INFO};
    if (XR_FAILED(xrBeginFrame(session_, &beginInfo))) return;

    ControllerInput input{};
    PollActions(frameState.predictedDisplayTime, input);

    if (preRender) {
        preRender(input, static_cast<double>(frameState.predictedDisplayTime) * 1e-9);
    }

    std::vector<XrCompositionLayerBaseHeader*> layers;
    XrCompositionLayerProjection projLayer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    std::vector<XrCompositionLayerProjectionView> projViews;

    if (frameState.shouldRender == XR_TRUE) {
        XrViewLocateInfo locateInfo{XR_TYPE_VIEW_LOCATE_INFO};
        locateInfo.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        locateInfo.displayTime = frameState.predictedDisplayTime;
        locateInfo.space = localSpace_;

        XrViewState viewState{XR_TYPE_VIEW_STATE};
        uint32_t viewCount = static_cast<uint32_t>(swapchains_.size());
        std::vector<XrView> views(viewCount, {XR_TYPE_VIEW});

        if (XR_SUCCEEDED(xrLocateViews(session_, &locateInfo, &viewState, viewCount, &viewCount, views.data())) &&
            (viewState.viewStateFlags & (XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT)) ==
                (XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT)) {

            projViews.resize(viewCount, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW});

            for (uint32_t i = 0; i < viewCount; ++i) {
                auto& sc = swapchains_[i];
                uint32_t imgIdx = 0;
                XrSwapchainImageAcquireInfo acqInfo{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
                if (XR_FAILED(xrAcquireSwapchainImage(sc.handle, &acqInfo, &imgIdx))) continue;

                XrSwapchainImageWaitInfo waitImg{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
                waitImg.timeout = XR_INFINITE_DURATION;
                xrWaitSwapchainImage(sc.handle, &waitImg);

                glBindFramebuffer(GL_FRAMEBUFFER, sc.fbos[imgIdx]);
                glViewport(0, 0, sc.width, sc.height);

                EyeRenderTarget target{};
                target.eyeIndex = static_cast<int>(i);
                target.width = sc.width;
                target.height = sc.height;
                target.pose = views[i].pose;
                target.fov = views[i].fov;

                if (renderEye) {
                    renderEye(target);
                }

                glBindFramebuffer(GL_FRAMEBUFFER, 0);

                XrSwapchainImageReleaseInfo relInfo{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                xrReleaseSwapchainImage(sc.handle, &relInfo);

                projViews[i].pose = views[i].pose;
                projViews[i].fov = views[i].fov;
                projViews[i].subImage.swapchain = sc.handle;
                projViews[i].subImage.imageRect.offset = {0, 0};
                projViews[i].subImage.imageRect.extent = {sc.width, sc.height};
                projViews[i].subImage.imageArrayIndex = 0;
            }

            projLayer.space = localSpace_;
            projLayer.viewCount = viewCount;
            projLayer.views = projViews.data();
            layers.push_back(reinterpret_cast<XrCompositionLayerBaseHeader*>(&projLayer));
        }
    }

    XrFrameEndInfo endInfo{XR_TYPE_FRAME_END_INFO};
    endInfo.displayTime = frameState.predictedDisplayTime;
    endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    endInfo.layerCount = static_cast<uint32_t>(layers.size());
    endInfo.layers = layers.data();
    xrEndFrame(session_, &endInfo);
}

} // namespace vr
