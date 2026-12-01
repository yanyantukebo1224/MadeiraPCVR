// Copyright (c) 2026 MadeiraPCVR contributors.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>

#include <chrono>
#include <cstring>
#include <deque>
#include <mutex>
#include <new>
#include <vector>

#if defined(_WIN32)
#define MADEIRA_EXPORT extern "C" __declspec(dllexport)
#else
#define MADEIRA_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace {

constexpr XrSystemId kSystemId = 1;
constexpr XrTime kFramePeriod = 11'111'111; // 90 Hz in OpenXR nanoseconds.

struct InstanceState {
    bool headlessEnabled = false;
    uint32_t sessionCount = 0;
    std::mutex mutex;
    std::deque<XrEventDataSessionStateChanged> events;
};

struct SessionState {
    InstanceState *instance = nullptr;
    XrSession handle = XR_NULL_HANDLE;
    bool running = false;
    bool frameWaited = false;
    bool frameBegun = false;
    XrTime predictedDisplayTime = 0;
};

struct SpaceState {
    SessionState *session = nullptr;
    XrReferenceSpaceType type = XR_REFERENCE_SPACE_TYPE_LOCAL;
    XrPosef poseInReferenceSpace{{0, 0, 0, 1}, {0, 0, 0}};
};

InstanceState *instanceState(XrInstance handle) {
    return reinterpret_cast<InstanceState *>(handle);
}
SessionState *sessionState(XrSession handle) {
    return reinterpret_cast<SessionState *>(handle);
}
SpaceState *spaceState(XrSpace handle) {
    return reinterpret_cast<SpaceState *>(handle);
}

XrTime monotonicNow() {
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    return static_cast<XrTime>(ns);
}

void queueSessionEvent(SessionState *session, XrSessionState state) {
    XrEventDataSessionStateChanged event{};
    event.type = XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED;
    event.next = nullptr;
    event.session = session->handle;
    event.time = monotonicNow();
    event.state = state;

    std::lock_guard<std::mutex> guard(session->instance->mutex);
    session->instance->events.push_back(event);
}

XrResult enumerateOneExtension(
    uint32_t capacity,
    uint32_t *count,
    XrExtensionProperties *properties
) {
    if (!count) return XR_ERROR_VALIDATION_FAILURE;
    *count = 1;
    if (capacity == 0) return XR_SUCCESS;
    if (!properties) return XR_ERROR_VALIDATION_FAILURE;
    if (capacity < 1) return XR_ERROR_SIZE_INSUFFICIENT;
    if (properties[0].type != XR_TYPE_EXTENSION_PROPERTIES) return XR_ERROR_VALIDATION_FAILURE;

    std::strncpy(properties[0].extensionName, XR_MND_headless_EXTENSION_NAME, XR_MAX_EXTENSION_NAME_SIZE - 1);
    properties[0].extensionName[XR_MAX_EXTENSION_NAME_SIZE - 1] = '\0';
    properties[0].specVersion = XR_MND_headless_SPEC_VERSION;
    return XR_SUCCESS;
}

} // namespace

extern "C" {

XRAPI_ATTR XrResult XRAPI_CALL xrGetInstanceProcAddr(
    XrInstance instance,
    const char *name,
    PFN_xrVoidFunction *function
);

XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateInstanceExtensionProperties(
    const char *layerName,
    uint32_t propertyCapacityInput,
    uint32_t *propertyCountOutput,
    XrExtensionProperties *properties
) {
    if (layerName && layerName[0] != '\0') return XR_ERROR_API_LAYER_NOT_PRESENT;
    return enumerateOneExtension(propertyCapacityInput, propertyCountOutput, properties);
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateInstance(
    const XrInstanceCreateInfo *createInfo,
    XrInstance *instance
) {
    if (!createInfo || !instance || createInfo->type != XR_TYPE_INSTANCE_CREATE_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    if (createInfo->enabledApiLayerCount != 0) return XR_ERROR_API_LAYER_NOT_PRESENT;
    if (createInfo->applicationInfo.apiVersion < XR_MAKE_VERSION(1, 0, 0) ||
        XR_VERSION_MAJOR(createInfo->applicationInfo.apiVersion) != 1)
        return XR_ERROR_API_VERSION_UNSUPPORTED;

    auto *state = new (std::nothrow) InstanceState();
    if (!state) return XR_ERROR_OUT_OF_MEMORY;

    for (uint32_t i = 0; i < createInfo->enabledExtensionCount; ++i) {
        const char *extension = createInfo->enabledExtensionNames[i];
        if (!extension) {
            delete state;
            return XR_ERROR_VALIDATION_FAILURE;
        }
        if (std::strcmp(extension, XR_MND_headless_EXTENSION_NAME) == 0) {
            state->headlessEnabled = true;
        } else {
            delete state;
            return XR_ERROR_EXTENSION_NOT_PRESENT;
        }
    }

    *instance = reinterpret_cast<XrInstance>(state);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrDestroyInstance(XrInstance instance) {
    if (instance == XR_NULL_HANDLE) return XR_ERROR_HANDLE_INVALID;
    auto *state = instanceState(instance);
    if (state->sessionCount != 0) return XR_ERROR_CALL_ORDER_INVALID;
    delete state;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetSystem(
    XrInstance instance,
    const XrSystemGetInfo *getInfo,
    XrSystemId *systemId
) {
    if (!instance || !getInfo || !systemId || getInfo->type != XR_TYPE_SYSTEM_GET_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    if (getInfo->formFactor != XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY)
        return XR_ERROR_FORM_FACTOR_UNSUPPORTED;
    *systemId = kSystemId;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetSystemProperties(
    XrInstance instance,
    XrSystemId systemId,
    XrSystemProperties *properties
) {
    if (!instance || systemId != kSystemId || !properties ||
        properties->type != XR_TYPE_SYSTEM_PROPERTIES)
        return XR_ERROR_VALIDATION_FAILURE;

    properties->systemId = kSystemId;
    properties->vendorId = 0x4D445241; // "MDRA"
    std::strncpy(properties->systemName, "Madeira iPhone VR", XR_MAX_SYSTEM_NAME_SIZE - 1);
    properties->systemName[XR_MAX_SYSTEM_NAME_SIZE - 1] = '\0';
    properties->graphicsProperties.maxSwapchainImageWidth = 0;
    properties->graphicsProperties.maxSwapchainImageHeight = 0;
    properties->graphicsProperties.maxLayerCount = 0;
    properties->trackingProperties.orientationTracking = XR_FALSE;
    properties->trackingProperties.positionTracking = XR_FALSE;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateViewConfigurations(
    XrInstance instance,
    XrSystemId systemId,
    uint32_t capacity,
    uint32_t *count,
    XrViewConfigurationType *types
) {
    if (!instance || systemId != kSystemId || !count) return XR_ERROR_VALIDATION_FAILURE;
    *count = 1;
    if (capacity == 0) return XR_SUCCESS;
    if (!types) return XR_ERROR_VALIDATION_FAILURE;
    types[0] = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateViewConfigurationViews(
    XrInstance instance,
    XrSystemId systemId,
    XrViewConfigurationType viewType,
    uint32_t capacity,
    uint32_t *count,
    XrViewConfigurationView *views
) {
    if (!instance || systemId != kSystemId || !count ||
        viewType != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
        return XR_ERROR_VALIDATION_FAILURE;
    *count = 2;
    if (capacity == 0) return XR_SUCCESS;
    if (!views) return XR_ERROR_VALIDATION_FAILURE;
    if (capacity < 2) return XR_ERROR_SIZE_INSUFFICIENT;

    for (uint32_t i = 0; i < 2; ++i) {
        if (views[i].type != XR_TYPE_VIEW_CONFIGURATION_VIEW) return XR_ERROR_VALIDATION_FAILURE;
        views[i].recommendedImageRectWidth = 1024;
        views[i].maxImageRectWidth = 2048;
        views[i].recommendedImageRectHeight = 1024;
        views[i].maxImageRectHeight = 2048;
        views[i].recommendedSwapchainSampleCount = 1;
        views[i].maxSwapchainSampleCount = 1;
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateEnvironmentBlendModes(
    XrInstance instance,
    XrSystemId systemId,
    XrViewConfigurationType viewType,
    uint32_t capacity,
    uint32_t *count,
    XrEnvironmentBlendMode *modes
) {
    if (!instance || systemId != kSystemId || !count ||
        viewType != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
        return XR_ERROR_VALIDATION_FAILURE;
    *count = 1;
    if (capacity == 0) return XR_SUCCESS;
    if (!modes) return XR_ERROR_VALIDATION_FAILURE;
    modes[0] = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateSession(
    XrInstance instance,
    const XrSessionCreateInfo *createInfo,
    XrSession *session
) {
    if (!instance || !createInfo || !session ||
        createInfo->type != XR_TYPE_SESSION_CREATE_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    if (createInfo->systemId != kSystemId) return XR_ERROR_SYSTEM_INVALID;

    auto *owner = instanceState(instance);
    // The first runtime milestone is deliberately headless. Do not pretend a
    // D3D/Metal graphics binding is available until swapchain interop exists.
    if (!owner->headlessEnabled) return XR_ERROR_GRAPHICS_DEVICE_INVALID;

    auto *state = new (std::nothrow) SessionState();
    if (!state) return XR_ERROR_OUT_OF_MEMORY;
    state->instance = owner;
    state->handle = reinterpret_cast<XrSession>(state);
    ++owner->sessionCount;
    *session = state->handle;
    queueSessionEvent(state, XR_SESSION_STATE_READY);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrDestroySession(XrSession session) {
    if (!session) return XR_ERROR_HANDLE_INVALID;
    auto *state = sessionState(session);
    if (state->running) return XR_ERROR_SESSION_RUNNING;
    if (state->instance->sessionCount > 0) --state->instance->sessionCount;
    delete state;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrBeginSession(
    XrSession session,
    const XrSessionBeginInfo *beginInfo
) {
    if (!session || !beginInfo || beginInfo->type != XR_TYPE_SESSION_BEGIN_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *state = sessionState(session);
    if (state->running) return XR_ERROR_SESSION_RUNNING;
    if (beginInfo->primaryViewConfigurationType != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
        return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
    state->running = true;
    queueSessionEvent(state, XR_SESSION_STATE_FOCUSED);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrEndSession(XrSession session) {
    if (!session) return XR_ERROR_HANDLE_INVALID;
    auto *state = sessionState(session);
    if (!state->running) return XR_ERROR_SESSION_NOT_RUNNING;
    state->running = false;
    state->frameWaited = false;
    state->frameBegun = false;
    queueSessionEvent(state, XR_SESSION_STATE_STOPPING);
    queueSessionEvent(state, XR_SESSION_STATE_IDLE);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrWaitFrame(
    XrSession session,
    const XrFrameWaitInfo *waitInfo,
    XrFrameState *frameState
) {
    if (!session || !waitInfo || !frameState ||
        waitInfo->type != XR_TYPE_FRAME_WAIT_INFO ||
        frameState->type != XR_TYPE_FRAME_STATE)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *state = sessionState(session);
    if (!state->running) return XR_ERROR_SESSION_NOT_RUNNING;
    if (state->frameWaited || state->frameBegun) return XR_ERROR_CALL_ORDER_INVALID;

    state->predictedDisplayTime = monotonicNow() + kFramePeriod;
    state->frameWaited = true;
    frameState->predictedDisplayTime = state->predictedDisplayTime;
    frameState->predictedDisplayPeriod = kFramePeriod;
    frameState->shouldRender = XR_FALSE; // Headless milestone: no graphics swapchain yet.
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrBeginFrame(
    XrSession session,
    const XrFrameBeginInfo *beginInfo
) {
    if (!session || !beginInfo || beginInfo->type != XR_TYPE_FRAME_BEGIN_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *state = sessionState(session);
    if (!state->running) return XR_ERROR_SESSION_NOT_RUNNING;
    if (!state->frameWaited || state->frameBegun) return XR_ERROR_CALL_ORDER_INVALID;
    state->frameBegun = true;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrEndFrame(
    XrSession session,
    const XrFrameEndInfo *endInfo
) {
    if (!session || !endInfo || endInfo->type != XR_TYPE_FRAME_END_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *state = sessionState(session);
    if (!state->running) return XR_ERROR_SESSION_NOT_RUNNING;
    if (!state->frameBegun) return XR_ERROR_CALL_ORDER_INVALID;
    if (endInfo->layerCount != 0) return XR_ERROR_LAYER_INVALID;
    state->frameBegun = false;
    state->frameWaited = false;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrLocateViews(
    XrSession session,
    const XrViewLocateInfo *locateInfo,
    XrViewState *viewState,
    uint32_t capacity,
    uint32_t *count,
    XrView *views
) {
    if (!session || !locateInfo || !viewState || !count ||
        locateInfo->type != XR_TYPE_VIEW_LOCATE_INFO ||
        viewState->type != XR_TYPE_VIEW_STATE)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *state = sessionState(session);
    if (!state->running) return XR_ERROR_SESSION_NOT_RUNNING;
    if (locateInfo->viewConfigurationType != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
        return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
    if (locateInfo->space == XR_NULL_HANDLE) return XR_ERROR_HANDLE_INVALID;

    *count = 2;
    viewState->viewStateFlags = 0; // No tracking data is claimed by the headless bootstrap.
    if (capacity == 0) return XR_SUCCESS;
    if (!views) return XR_ERROR_VALIDATION_FAILURE;
    if (capacity < 2) return XR_ERROR_SIZE_INSUFFICIENT;

    for (uint32_t i = 0; i < 2; ++i) {
        if (views[i].type != XR_TYPE_VIEW) return XR_ERROR_VALIDATION_FAILURE;
        views[i].pose.orientation = {0, 0, 0, 1};
        views[i].pose.position = {i == 0 ? -0.032f : 0.032f, 0, 0};
        views[i].fov = {-0.7853982f, 0.7853982f, 0.7853982f, -0.7853982f};
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateReferenceSpace(
    XrSession session,
    const XrReferenceSpaceCreateInfo *createInfo,
    XrSpace *space
) {
    if (!session || !createInfo || !space ||
        createInfo->type != XR_TYPE_REFERENCE_SPACE_CREATE_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *owner = sessionState(session);
    if (!owner->running) return XR_ERROR_SESSION_NOT_RUNNING;
    if (createInfo->referenceSpaceType != XR_REFERENCE_SPACE_TYPE_VIEW &&
        createInfo->referenceSpaceType != XR_REFERENCE_SPACE_TYPE_LOCAL &&
        createInfo->referenceSpaceType != XR_REFERENCE_SPACE_TYPE_STAGE)
        return XR_ERROR_REFERENCE_SPACE_UNSUPPORTED;

    auto *state = new (std::nothrow) SpaceState();
    if (!state) return XR_ERROR_OUT_OF_MEMORY;
    state->session = owner;
    state->type = createInfo->referenceSpaceType;
    state->poseInReferenceSpace = createInfo->poseInReferenceSpace;
    *space = reinterpret_cast<XrSpace>(state);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrLocateSpace(
    XrSpace space,
    XrSpace baseSpace,
    XrTime time,
    XrSpaceLocation *location
) {
    if (!space || !baseSpace || !location || location->type != XR_TYPE_SPACE_LOCATION)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *source = spaceState(space);
    auto *base = spaceState(baseSpace);
    if (source->session != base->session) return XR_ERROR_HANDLE_INVALID;
    if (time <= 0) return XR_ERROR_TIME_INVALID;
    location->locationFlags = 0; // Tracking bridge will set validity/tracked flags.
    location->pose = source->poseInReferenceSpace;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrDestroySpace(XrSpace space) {
    if (!space) return XR_ERROR_HANDLE_INVALID;
    delete spaceState(space);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrPollEvent(
    XrInstance instance,
    XrEventDataBuffer *eventData
) {
    if (!instance || !eventData || eventData->type != XR_TYPE_EVENT_DATA_BUFFER)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *state = instanceState(instance);
    std::lock_guard<std::mutex> guard(state->mutex);
    if (state->events.empty()) return XR_EVENT_UNAVAILABLE;

    const auto event = state->events.front();
    state->events.pop_front();
    std::memset(eventData, 0, sizeof(*eventData));
    std::memcpy(eventData, &event, sizeof(event));
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetInstanceProcAddr(
    XrInstance instance,
    const char *name,
    PFN_xrVoidFunction *function
) {
    if (!name || !function) return XR_ERROR_VALIDATION_FAILURE;
    *function = nullptr;

#define MADEIRA_XR_PROC(proc) \
    if (std::strcmp(name, #proc) == 0) { \
        *function = reinterpret_cast<PFN_xrVoidFunction>(&proc); \
        return XR_SUCCESS; \
    }

    MADEIRA_XR_PROC(xrGetInstanceProcAddr)
    MADEIRA_XR_PROC(xrEnumerateInstanceExtensionProperties)
    MADEIRA_XR_PROC(xrCreateInstance)
    MADEIRA_XR_PROC(xrDestroyInstance)
    MADEIRA_XR_PROC(xrGetSystem)
    MADEIRA_XR_PROC(xrGetSystemProperties)
    MADEIRA_XR_PROC(xrEnumerateViewConfigurations)
    MADEIRA_XR_PROC(xrEnumerateViewConfigurationViews)
    MADEIRA_XR_PROC(xrEnumerateEnvironmentBlendModes)
    MADEIRA_XR_PROC(xrCreateSession)
    MADEIRA_XR_PROC(xrDestroySession)
    MADEIRA_XR_PROC(xrBeginSession)
    MADEIRA_XR_PROC(xrEndSession)
    MADEIRA_XR_PROC(xrWaitFrame)
    MADEIRA_XR_PROC(xrBeginFrame)
    MADEIRA_XR_PROC(xrEndFrame)
    MADEIRA_XR_PROC(xrLocateViews)
    MADEIRA_XR_PROC(xrCreateReferenceSpace)
    MADEIRA_XR_PROC(xrLocateSpace)
    MADEIRA_XR_PROC(xrDestroySpace)
    MADEIRA_XR_PROC(xrPollEvent)

#undef MADEIRA_XR_PROC
    (void)instance;
    return XR_ERROR_FUNCTION_UNSUPPORTED;
}

MADEIRA_EXPORT XrResult XRAPI_CALL xrNegotiateLoaderRuntimeInterface(
    const XrNegotiateLoaderInfo *loaderInfo,
    XrNegotiateRuntimeRequest *runtimeRequest
) {
    if (!loaderInfo || !runtimeRequest) return XR_ERROR_INITIALIZATION_FAILED;
    if (loaderInfo->structType != XR_LOADER_INTERFACE_STRUCT_LOADER_INFO ||
        loaderInfo->structVersion != XR_LOADER_INFO_STRUCT_VERSION ||
        loaderInfo->structSize != sizeof(XrNegotiateLoaderInfo) ||
        runtimeRequest->structType != XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST ||
        runtimeRequest->structVersion != XR_RUNTIME_INFO_STRUCT_VERSION ||
        runtimeRequest->structSize != sizeof(XrNegotiateRuntimeRequest))
        return XR_ERROR_INITIALIZATION_FAILED;

    constexpr uint32_t interfaceVersion = 1;
    constexpr XrVersion apiVersion = XR_MAKE_VERSION(1, 0, 34);
    if (loaderInfo->minInterfaceVersion > interfaceVersion ||
        loaderInfo->maxInterfaceVersion < interfaceVersion ||
        loaderInfo->minApiVersion > apiVersion ||
        loaderInfo->maxApiVersion < apiVersion)
        return XR_ERROR_INITIALIZATION_FAILED;

    runtimeRequest->runtimeInterfaceVersion = interfaceVersion;
    runtimeRequest->runtimeApiVersion = apiVersion;
    runtimeRequest->getInstanceProcAddr = &xrGetInstanceProcAddr;
    return XR_SUCCESS;
}

} // extern "C"
