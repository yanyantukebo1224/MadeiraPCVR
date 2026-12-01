// Copyright (c) 2026 MadeiraPCVR contributors.
// SPDX-License-Identifier: GPL-3.0-or-later

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#endif

#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>
#if defined(_WIN32)
#include <openxr/openxr_platform.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>
#include <mutex>
#include <new>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#if defined(_WIN32)
#define MADEIRA_EXPORT extern "C" __declspec(dllexport)
#else
#define MADEIRA_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace {

constexpr XrSystemId kSystemId = 1;
// Keep the loader negotiation and xrEnumerateInstanceVersion contract identical.
constexpr XrVersion kRuntimeApiVersion = XR_MAKE_VERSION(1, 0, 34);
constexpr XrTime kFramePeriod = 16'666'667; // 60 Hz: iPhone16e's native display cadence.

#pragma pack(push, 1)
struct MadeiraTrackingFrame {
    uint32_t magic;
    uint32_t version;
    uint32_t sequence;
    uint32_t flags;
    int64_t timestampNs;
    float position[3];
    float orientation[4]; // x, y, z, w
    uint32_t leftButtons;
    uint32_t rightButtons;
    float leftTrigger;
    float leftSqueeze;
    float leftThumbX;
    float leftThumbY;
    float rightTrigger;
    float rightSqueeze;
    float rightThumbX;
    float rightThumbY;
};
#pragma pack(pop)

constexpr uint32_t kTrackingMagic = 0x4D565231; // "MVR1"

#pragma pack(push, 1)
struct MadeiraEyeLayer {
    uint64_t textureHandle;
    uint32_t arrayIndex;
    int32_t rectX;
    int32_t rectY;
    int32_t rectWidth;
    int32_t rectHeight;
    float orientation[4];
    float position[3];
    float fov[4];
};
struct MadeiraCompositorFrame {
    uint32_t magic;
    uint32_t version;
    uint64_t sequence;
    uint32_t flags;
    int64_t displayTime;
    uint32_t blendMode;
    uint32_t viewCount;
    uint64_t sharedEventHandle;
    uint64_t sharedEventValue;
    MadeiraEyeLayer eyes[2];
    uint64_t sequenceEnd;
};
#pragma pack(pop)

constexpr uint32_t kCompositorMagic = 0x4D565246; // "MVRF"
static_assert(sizeof(MadeiraEyeLayer) == 72, "compositor eye ABI changed");
static_assert(sizeof(MadeiraCompositorFrame) == 204, "compositor bridge ABI changed");
static_assert(offsetof(MadeiraCompositorFrame, sequence) == 8, "compositor sequence offset changed");
static_assert(offsetof(MadeiraCompositorFrame, sharedEventHandle) == 36, "compositor event handle offset changed");
static_assert(offsetof(MadeiraCompositorFrame, eyes) == 52, "compositor eye array offset changed");
static_assert(offsetof(MadeiraCompositorFrame, sequenceEnd) == 196, "compositor sequence offset changed");

bool readTrackingFrame(MadeiraTrackingFrame *frame) {
    if (!frame) return false;
#if defined(_WIN32)
    char path[1024]{};
    const DWORD length = GetEnvironmentVariableA("MADEIRA_VR_TRACKING_FILE", path, sizeof(path));
    if (length == 0 || length >= sizeof(path)) return false;
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD bytesRead = 0;
    const BOOL ok = ReadFile(file, frame, sizeof(*frame), &bytesRead, nullptr);
    CloseHandle(file);
    return ok && bytesRead == sizeof(*frame) && frame->magic == kTrackingMagic &&
           frame->version == 1 && (frame->flags & 1u) != 0;
#else
    const char *path = std::getenv("MADEIRA_VR_TRACKING_FILE");
    if (!path || !*path) return false;
    std::ifstream file(path, std::ios::binary);
    if (!file.read(reinterpret_cast<char *>(frame), sizeof(*frame))) return false;
    return frame->magic == kTrackingMagic && frame->version == 1 && (frame->flags & 1u) != 0;
#endif
}

bool trackingBridgeConfigured() {
#if defined(_WIN32)
    return GetEnvironmentVariableA("MADEIRA_VR_TRACKING_FILE", nullptr, 0) > 0;
#else
    const char *path = std::getenv("MADEIRA_VR_TRACKING_FILE");
    return path && *path;
#endif
}

XrVector3f rotateVector(const XrQuaternionf &q, const XrVector3f &v) {
    const XrVector3f qv{q.x, q.y, q.z};
    const XrVector3f t{
        2.0f * (qv.y * v.z - qv.z * v.y),
        2.0f * (qv.z * v.x - qv.x * v.z),
        2.0f * (qv.x * v.y - qv.y * v.x)
    };
    return {
        v.x + q.w * t.x + (qv.y * t.z - qv.z * t.y),
        v.y + q.w * t.y + (qv.z * t.x - qv.x * t.z),
        v.z + q.w * t.z + (qv.x * t.y - qv.y * t.x)
    };
}

XrPosef headPoseFromFrame(const MadeiraTrackingFrame &frame) {
    XrPosef pose{};
    pose.orientation = {
        frame.orientation[0], frame.orientation[1],
        frame.orientation[2], frame.orientation[3]
    };
    pose.position = {frame.position[0], frame.position[1], frame.position[2]};
    return pose;
}

bool readControllerForPath(const MadeiraTrackingFrame &frame, const std::string &path,
                           uint32_t *buttons, float *trigger, float *squeeze,
                           XrVector2f *stick) {
    const bool left = path.find("/user/hand/left") != std::string::npos;
    const bool right = path.find("/user/hand/right") != std::string::npos;
    if (!left && !right) return false;
    if (left) {
        if (buttons) *buttons = frame.leftButtons;
        if (trigger) *trigger = frame.leftTrigger;
        if (squeeze) *squeeze = frame.leftSqueeze;
        if (stick) *stick = {frame.leftThumbX, frame.leftThumbY};
    } else {
        if (buttons) *buttons = frame.rightButtons;
        if (trigger) *trigger = frame.rightTrigger;
        if (squeeze) *squeeze = frame.rightSqueeze;
        if (stick) *stick = {frame.rightThumbX, frame.rightThumbY};
    }
    return true;
}

bool buttonForPath(const MadeiraTrackingFrame &frame, const std::string &path, bool *pressed) {
    uint32_t buttons = 0;
    float trigger = 0, squeeze = 0;
    if (!readControllerForPath(frame, path, &buttons, &trigger, &squeeze, nullptr)) return false;
    if (path.find("/trigger/click") != std::string::npos) *pressed = trigger >= 0.5f;
    else if (path.find("/squeeze/click") != std::string::npos) *pressed = squeeze >= 0.5f;
    else if (path.find("/menu/click") != std::string::npos) *pressed = (buttons & (1u << 2)) != 0;
    else if (path.find("/thumbstick/click") != std::string::npos) *pressed = (buttons & (1u << 3)) != 0;
    else if (path.find("/a/click") != std::string::npos || path.find("/x/click") != std::string::npos)
        *pressed = (buttons & (1u << 0)) != 0;
    else if (path.find("/b/click") != std::string::npos || path.find("/y/click") != std::string::npos)
        *pressed = (buttons & (1u << 1)) != 0;
    else if (path.find("/system/click") != std::string::npos) *pressed = (buttons & (1u << 5)) != 0;
    else return false;
    return true;
}

struct ActionSetState;
struct ActionState;

struct InstanceState {
    bool headlessEnabled = false;
#if defined(_WIN32)
    bool d3d11Enabled = false;
    bool hasD3D11AdapterLuid = false;
    LUID d3d11AdapterLuid{};
#endif
    uint32_t sessionCount = 0;
    XrPath nextPath = 1;
    XrPath currentInteractionProfile = XR_NULL_PATH;
    std::mutex mutex;
    std::deque<XrEventDataSessionStateChanged> events;
    std::unordered_map<std::string, XrPath> stringToPath;
    std::unordered_map<XrPath, std::string> pathToString;
    std::unordered_map<XrAction, std::vector<XrPath>> actionBindings;
};

struct ActionSetState {
    InstanceState *instance = nullptr;
    XrActionSet handle = XR_NULL_HANDLE;
    std::string name;
    std::vector<ActionState *> actions;
};

struct ActionState {
    ActionSetState *set = nullptr;
    XrAction handle = XR_NULL_HANDLE;
    XrActionType type = XR_ACTION_TYPE_BOOLEAN_INPUT;
    std::string name;
    std::vector<XrPath> subactionPaths;
};

#if defined(_WIN32)
struct SwapchainState;
#endif

struct SessionState {
    InstanceState *instance = nullptr;
#if defined(_WIN32)
    ID3D11Device *d3d11Device = nullptr;
    ID3D11DeviceContext *d3d11Context = nullptr;
    std::vector<SwapchainState *> swapchains;
#endif
    XrSession handle = XR_NULL_HANDLE;
    bool running = false;
    bool frameWaited = false;
    bool frameBegun = false;
    XrTime predictedDisplayTime = 0;
    XrTime lastSyncTime = 0;
    XrTime lastCompositorAckTime = 0;
    std::vector<ActionSetState *> actionSets;
};

std::string actionBindingString(InstanceState *instance, XrAction action, XrPath subactionPath) {
    const auto found = instance->actionBindings.find(action);
    if (found == instance->actionBindings.end()) return {};
    for (XrPath path : found->second) {
        const auto text = instance->pathToString.find(path);
        if (text == instance->pathToString.end()) continue;
        if (subactionPath == XR_NULL_PATH) return text->second;
        const auto subaction = instance->pathToString.find(subactionPath);
        if (subaction != instance->pathToString.end() &&
            text->second.find(subaction->second) == 0) return text->second;
    }
    return {};
}

bool actionSetAttached(const SessionState *session, const ActionSetState *set) {
    return std::find(session->actionSets.begin(), session->actionSets.end(), set) != session->actionSets.end();
}


#if defined(_WIN32)
struct SwapchainState {
    SessionState *session = nullptr;
    XrSwapchain handle = XR_NULL_HANDLE;
    std::vector<ID3D11Texture2D *> images;
    std::vector<ID3D11Query *> completionQueries;
    std::vector<uint8_t> imageStates; // 0 free, 1 acquired, 2 waited
    std::vector<bool> hasCompletionQueries;
    std::vector<uintptr_t> nativeTextureHandles;
    std::vector<uint64_t> compositorAckValues;
    std::deque<uint32_t> acquiredOrder;
    uint32_t nextImage = 0;
    uint32_t lastReleasedImage = UINT32_MAX;
    uint32_t arraySize = 1;
    uint32_t width = 0;
    uint32_t height = 0;
};

bool d3d11SwapchainPreviewEnabled() {
    char value[8]{};
    return GetEnvironmentVariableA("MADEIRA_OPENXR_D3D11_SWAPCHAIN_PREVIEW",
                                   value, sizeof(value)) > 0 &&
           value[0] == '1';
}
using MadeiraGetNativeMetalTextureHandle = uintptr_t (WINAPI *)(ID3D11Resource *);
using MadeiraGetSharedEventInfo = BOOL (WINAPI *)(ID3D11Device *, uintptr_t *, uint64_t *);
using MadeiraWaitForCompositorAck = BOOL (WINAPI *)(uint64_t, uint64_t, uint64_t);
using MadeiraGetSharedEventValue = BOOL (WINAPI *)(uint64_t, uint64_t *);

#if defined(MADEIRA_OPENXR_TESTING)
std::atomic<uint32_t> gTestCompositorAckWaitCount{0};
std::atomic<uint64_t> gTestCompositorAckWaitValue{0};
#endif

bool testCompositorEnabled() {
#if defined(MADEIRA_OPENXR_TESTING)
    char value[8]{};
    return GetEnvironmentVariableA("MADEIRA_OPENXR_TEST_COMPOSITOR",
                                   value, sizeof(value)) > 0 && value[0] == '1';
#else
    return false;
#endif
}

HMODULE dxmtD3D11Module() {
    return GetModuleHandleA("d3d11.dll");
}

uintptr_t nativeMetalTextureHandle(ID3D11Resource *resource) {
#if defined(MADEIRA_OPENXR_TESTING)
    if (testCompositorEnabled())
        return reinterpret_cast<uintptr_t>(resource);
#endif
    HMODULE module = dxmtD3D11Module();
    if (!module) return 0;
    auto getHandle = reinterpret_cast<MadeiraGetNativeMetalTextureHandle>(
        GetProcAddress(module, "madeira_dxmt_get_metal_texture_handle"));
    return getHandle ? getHandle(resource) : 0;
}

BOOL nativeSharedEventInfo(ID3D11Device *device, uintptr_t *eventHandle, uint64_t *eventValue) {
    if (!device || !eventHandle || !eventValue) return FALSE;
#if defined(MADEIRA_OPENXR_TESTING)
    if (testCompositorEnabled()) {
        *eventHandle = 1;
        *eventValue = 1;
        return TRUE;
    }
#endif
    HMODULE module = dxmtD3D11Module();
    if (!module) return FALSE;
    auto getInfo = reinterpret_cast<MadeiraGetSharedEventInfo>(
        GetProcAddress(module, "madeira_dxmt_get_shared_event_info"));
    return getInfo ? getInfo(device, eventHandle, eventValue) : FALSE;
}

uint64_t compositorAckEventHandle() {
#if defined(MADEIRA_OPENXR_TESTING)
    if (testCompositorEnabled()) return 1;
#endif
    char value[64]{};
    const DWORD length = GetEnvironmentVariableA("MADEIRA_VR_COMPOSITOR_ACK_EVENT",
                                                   value, sizeof(value));
    if (length == 0 || length >= sizeof(value)) return 0;
    return static_cast<uint64_t>(std::strtoull(value, nullptr, 10));
}

BOOL compositorAckSignaledValue(uint64_t eventHandle, uint64_t *value) {
    if (!eventHandle || !value) return FALSE;
#if defined(MADEIRA_OPENXR_TESTING)
    if (testCompositorEnabled()) {
        *value = 0;
        return TRUE;
    }
#endif
    HMODULE module = dxmtD3D11Module();
    if (!module) return FALSE;
    auto getValue = reinterpret_cast<MadeiraGetSharedEventValue>(
        GetProcAddress(module, "madeira_dxmt_get_shared_event_value"));
    return getValue ? getValue(eventHandle, value) : FALSE;
}

BOOL waitForCompositorAck(uint64_t eventHandle, uint64_t value, uint64_t timeoutMs) {
#if defined(MADEIRA_OPENXR_TESTING)
    if (testCompositorEnabled()) {
        ++gTestCompositorAckWaitCount;
        gTestCompositorAckWaitValue.store(value);
        return eventHandle == 1 && value != 0 ? TRUE : FALSE;
    }
#endif
    HMODULE module = dxmtD3D11Module();
    if (!module) return FALSE;
    auto wait = reinterpret_cast<MadeiraWaitForCompositorAck>(
        GetProcAddress(module, "madeira_dxmt_wait_for_compositor_ack"));
    return wait ? wait(eventHandle, value, timeoutMs) : FALSE;
}
bool compositorAckWaitAvailable() {
#if defined(MADEIRA_OPENXR_TESTING)
    if (testCompositorEnabled()) return true;
#endif
    HMODULE module = dxmtD3D11Module();
    return module && GetProcAddress(module, "madeira_dxmt_wait_for_compositor_ack") != nullptr;
}

bool writeCompositorFrame(const MadeiraCompositorFrame &source, uint64_t *publishedSequence = nullptr) {
    static std::mutex compositorWriteMutex;
    std::lock_guard<std::mutex> writeLock(compositorWriteMutex);
    char path[1024]{};
    const DWORD length = GetEnvironmentVariableA("MADEIRA_VR_COMPOSITOR_FILE",
                                                   path, sizeof(path));
    if (length == 0 || length >= sizeof(path)) return false;
    HANDLE file = CreateFileA(path, GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;

    auto writeAt = [file](LONGLONG offset, const void *data, DWORD size) {
        LARGE_INTEGER position{};
        position.QuadPart = offset;
        if (!SetFilePointerEx(file, position, nullptr, FILE_BEGIN)) return false;
        DWORD written = 0;
        return WriteFile(file, data, size, &written, nullptr) && written == size;
    };

    static std::atomic<uint64_t> commitSequence{0};
    MadeiraCompositorFrame frame = source;
    const uint64_t ackHandle = compositorAckEventHandle();
    uint64_t ackWatermark = 0;
    if (ackHandle != 0 && !compositorAckSignaledValue(ackHandle, &ackWatermark)) {
        CloseHandle(file);
        return false;
    }
    const uint64_t previous = commitSequence.load(std::memory_order_relaxed);
    if (ackWatermark > UINT64_MAX - 2u || previous > UINT64_MAX - 2u) {
        CloseHandle(file);
        return false;
    }
    uint64_t committed = std::max(previous + 2u, (ackWatermark + 2u) & ~uint64_t{1});
    if (committed == 0) committed = 2;
    commitSequence.store(committed, std::memory_order_relaxed);
    const uint64_t writing = committed - 1u;
    frame.sequence = writing;
    frame.sequenceEnd = writing;
    bool ok = writeAt(offsetof(MadeiraCompositorFrame, sequence), &writing, sizeof(writing));
    ok = ok && writeAt(0, &frame, sizeof(frame));
    ok = ok && writeAt(offsetof(MadeiraCompositorFrame, sequence), &committed, sizeof(committed));
    ok = ok && writeAt(offsetof(MadeiraCompositorFrame, sequenceEnd), &committed, sizeof(committed));
    if (ok && publishedSequence) *publishedSequence = committed;
    CloseHandle(file);
    return ok;
}
#endif

struct SpaceState {
    SessionState *session = nullptr;
    XrReferenceSpaceType type = XR_REFERENCE_SPACE_TYPE_LOCAL;
    XrPosef poseInReferenceSpace{{0, 0, 0, 1}, {0, 0, 0}};
    ActionState *action = nullptr;
    XrPath subactionPath = XR_NULL_PATH;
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

XrResult enumerateInstanceExtensions(
    uint32_t capacity,
    uint32_t *count,
    XrExtensionProperties *properties
) {
    if (!count) return XR_ERROR_VALIDATION_FAILURE;
#if defined(_WIN32)
    const uint32_t total = d3d11SwapchainPreviewEnabled() ? 2u : 1u;
#else
    const uint32_t total = 1u;
#endif
    *count = total;
    if (capacity == 0) return XR_SUCCESS;
    if (!properties) return XR_ERROR_VALIDATION_FAILURE;
    if (capacity < total) return XR_ERROR_SIZE_INSUFFICIENT;
    for (uint32_t i = 0; i < total; ++i) {
        if (properties[i].type != XR_TYPE_EXTENSION_PROPERTIES)
            return XR_ERROR_VALIDATION_FAILURE;
    }
    std::strncpy(properties[0].extensionName, XR_MND_HEADLESS_EXTENSION_NAME,
                 XR_MAX_EXTENSION_NAME_SIZE - 1);
    properties[0].extensionName[XR_MAX_EXTENSION_NAME_SIZE - 1] = '\0';
    properties[0].extensionVersion = XR_MND_headless_SPEC_VERSION;
#if defined(_WIN32)
    if (total > 1) {
        std::strncpy(properties[1].extensionName, XR_KHR_D3D11_ENABLE_EXTENSION_NAME,
                     XR_MAX_EXTENSION_NAME_SIZE - 1);
        properties[1].extensionName[XR_MAX_EXTENSION_NAME_SIZE - 1] = '\0';
        properties[1].extensionVersion = XR_KHR_D3D11_enable_SPEC_VERSION;
    }
#endif
    return XR_SUCCESS;
}

} // namespace

extern "C" {

#if defined(MADEIRA_OPENXR_TESTING)
__declspec(dllexport) uint32_t MadeiraOpenXRTestGetAckWaitCount() {
    return gTestCompositorAckWaitCount.load();
}
__declspec(dllexport) uint64_t MadeiraOpenXRTestGetAckWaitValue() {
    return gTestCompositorAckWaitValue.load();
}
#endif

XRAPI_ATTR XrResult XRAPI_CALL xrGetInstanceProcAddr(
    XrInstance instance,
    const char *name,
    PFN_xrVoidFunction *function
);

XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateInstanceVersion(
    uint32_t *apiVersion
) {
    if (!apiVersion) return XR_ERROR_VALIDATION_FAILURE;
    *apiVersion = kRuntimeApiVersion;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateInstanceExtensionProperties(
    const char *layerName,
    uint32_t propertyCapacityInput,
    uint32_t *propertyCountOutput,
    XrExtensionProperties *properties
) {
    if (layerName && layerName[0] != '\0') return XR_ERROR_API_LAYER_NOT_PRESENT;
    return enumerateInstanceExtensions(propertyCapacityInput, propertyCountOutput, properties);
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateInstance(
    const XrInstanceCreateInfo *createInfo,
    XrInstance *instance
) {
    if (!createInfo || !instance || createInfo->type != XR_TYPE_INSTANCE_CREATE_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    if (createInfo->enabledApiLayerCount != 0) return XR_ERROR_API_LAYER_NOT_PRESENT;
    if (createInfo->applicationInfo.apiVersion < XR_MAKE_VERSION(1, 0, 0) ||
        createInfo->applicationInfo.apiVersion > XR_MAKE_VERSION(1, 1, 0))
        return XR_ERROR_API_VERSION_UNSUPPORTED;

    auto *state = new (std::nothrow) InstanceState();
    if (!state) return XR_ERROR_OUT_OF_MEMORY;

    for (uint32_t i = 0; i < createInfo->enabledExtensionCount; ++i) {
        const char *extension = createInfo->enabledExtensionNames[i];
        if (!extension) {
            delete state;
            return XR_ERROR_VALIDATION_FAILURE;
        }
        if (std::strcmp(extension, XR_MND_HEADLESS_EXTENSION_NAME) == 0) {
            state->headlessEnabled = true;
#if defined(_WIN32)
        } else if (std::strcmp(extension, XR_KHR_D3D11_ENABLE_EXTENSION_NAME) == 0 &&
                   d3d11SwapchainPreviewEnabled()) {
            state->d3d11Enabled = true;
#endif
        } else {
            delete state;
            return XR_ERROR_EXTENSION_NOT_PRESENT;
        }
    }

    *instance = reinterpret_cast<XrInstance>(state);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetInstanceProperties(
    XrInstance instance,
    XrInstanceProperties *properties
) {
    if (!instance || !properties || properties->type != XR_TYPE_INSTANCE_PROPERTIES)
        return XR_ERROR_VALIDATION_FAILURE;
    properties->runtimeVersion = XR_MAKE_VERSION(1, 0, 34);
    std::strncpy(properties->runtimeName, "Madeira OpenXR Runtime", XR_MAX_RUNTIME_NAME_SIZE - 1);
    properties->runtimeName[XR_MAX_RUNTIME_NAME_SIZE - 1] = '\\0';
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
#if defined(_WIN32)
    const bool d3d11Available = instanceState(instance)->d3d11Enabled;
    properties->graphicsProperties.maxSwapchainImageWidth = d3d11Available ? 4096 : 0;
    properties->graphicsProperties.maxSwapchainImageHeight = d3d11Available ? 4096 : 0;
    properties->graphicsProperties.maxLayerCount = d3d11Available ? 16 : 0;
#else
    properties->graphicsProperties.maxSwapchainImageWidth = 0;
    properties->graphicsProperties.maxSwapchainImageHeight = 0;
    properties->graphicsProperties.maxLayerCount = 0;
#endif
    const XrBool32 trackingSupported = trackingBridgeConfigured() ? XR_TRUE : XR_FALSE;
    properties->trackingProperties.orientationTracking = trackingSupported;
    properties->trackingProperties.positionTracking = trackingSupported;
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

#if defined(_WIN32)
XRAPI_ATTR XrResult XRAPI_CALL xrGetD3D11GraphicsRequirementsKHR(
    XrInstance instance, XrSystemId systemId,
    XrGraphicsRequirementsD3D11KHR *requirements
) {
    if (!instance || systemId != kSystemId || !requirements ||
        requirements->type != XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR)
        return XR_ERROR_VALIDATION_FAILURE;
    if (!instanceState(instance)->d3d11Enabled) return XR_ERROR_FUNCTION_UNSUPPORTED;

    IDXGIFactory1 *factory = nullptr;
    HRESULT hr = CreateDXGIFactory1(__uuidof(IDXGIFactory1),
                                    reinterpret_cast<void **>(&factory));
    if (FAILED(hr) || !factory) return XR_ERROR_INITIALIZATION_FAILED;
    IDXGIAdapter1 *adapter = nullptr;
    hr = factory->EnumAdapters1(0, &adapter);
    factory->Release();
    if (FAILED(hr) || !adapter) return XR_ERROR_GRAPHICS_DEVICE_INVALID;
    DXGI_ADAPTER_DESC1 desc{};
    hr = adapter->GetDesc1(&desc);
    adapter->Release();
    if (FAILED(hr)) return XR_ERROR_GRAPHICS_DEVICE_INVALID;
    requirements->adapterLuid = desc.AdapterLuid;
    requirements->minFeatureLevel = D3D_FEATURE_LEVEL_11_0;
    instanceState(instance)->d3d11AdapterLuid = desc.AdapterLuid;
    instanceState(instance)->hasD3D11AdapterLuid = true;
    return XR_SUCCESS;
}
#else
XRAPI_ATTR XrResult XRAPI_CALL xrGetD3D11GraphicsRequirementsKHR(
    XrInstance, XrSystemId, void *
) { return XR_ERROR_FUNCTION_UNSUPPORTED; }
#endif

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
#if defined(_WIN32)
    ID3D11Device *device = nullptr;
    bool hasD3D11Binding = false;
    const XrBaseInStructure *next =
        reinterpret_cast<const XrBaseInStructure *>(createInfo->next);
    while (next) {
        if (next->type == XR_TYPE_GRAPHICS_BINDING_D3D11_KHR) {
            if (hasD3D11Binding) return XR_ERROR_VALIDATION_FAILURE;
            const auto *binding =
                reinterpret_cast<const XrGraphicsBindingD3D11KHR *>(next);
            device = binding->device;
            hasD3D11Binding = true;
        }
        next = next->next;
    }
    if (hasD3D11Binding) {
        if (!owner->d3d11Enabled || !device || !owner->hasD3D11AdapterLuid ||
            device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0)
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;
        IDXGIDevice *dxgiDevice = nullptr;
        HRESULT adapterResult = device->QueryInterface(
            __uuidof(IDXGIDevice), reinterpret_cast<void **>(&dxgiDevice));
        if (FAILED(adapterResult) || !dxgiDevice)
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;
        IDXGIAdapter *adapter = nullptr;
        adapterResult = dxgiDevice->GetAdapter(&adapter);
        dxgiDevice->Release();
        if (FAILED(adapterResult) || !adapter)
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;
        DXGI_ADAPTER_DESC adapterDesc{};
        adapterResult = adapter->GetDesc(&adapterDesc);
        adapter->Release();
        if (FAILED(adapterResult) ||
            adapterDesc.AdapterLuid.HighPart != owner->d3d11AdapterLuid.HighPart ||
            adapterDesc.AdapterLuid.LowPart != owner->d3d11AdapterLuid.LowPart)
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;
    } else if (!owner->headlessEnabled) {
        return XR_ERROR_GRAPHICS_DEVICE_INVALID;
    }
#else
    if (!owner->headlessEnabled) return XR_ERROR_GRAPHICS_DEVICE_INVALID;
#endif

    auto *state = new (std::nothrow) SessionState();
    if (!state) return XR_ERROR_OUT_OF_MEMORY;
    state->instance = owner;
    state->handle = reinterpret_cast<XrSession>(state);
#if defined(_WIN32)
    if (device) {
        device->AddRef();
        state->d3d11Device = device;
        device->GetImmediateContext(&state->d3d11Context);
    }
#endif
    ++owner->sessionCount;
    *session = state->handle;
    queueSessionEvent(state, XR_SESSION_STATE_READY);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrDestroySession(XrSession session) {
    if (!session) return XR_ERROR_HANDLE_INVALID;
    auto *state = sessionState(session);
    if (state->running) return XR_ERROR_SESSION_RUNNING;
#if defined(_WIN32)
    if (!state->swapchains.empty()) return XR_ERROR_CALL_ORDER_INVALID;
    if (state->d3d11Context) state->d3d11Context->Release();
    if (state->d3d11Device) state->d3d11Device->Release();
#endif
    if (state->instance->sessionCount > 0) --state->instance->sessionCount;
    delete state;
    return XR_SUCCESS;
}

#if defined(_WIN32)
XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateSwapchainFormats(
    XrSession session, uint32_t capacity, uint32_t *count, int64_t *formats
) {
    if (!session || !count) return XR_ERROR_VALIDATION_FAILURE;
    if (!sessionState(session)->d3d11Device) return XR_ERROR_GRAPHICS_DEVICE_INVALID;
    constexpr int64_t supported[] = {
        static_cast<int64_t>(DXGI_FORMAT_R8G8B8A8_UNORM),
        static_cast<int64_t>(DXGI_FORMAT_B8G8R8A8_UNORM)
    };
    *count = static_cast<uint32_t>(std::size(supported));
    if (capacity == 0) return XR_SUCCESS;
    if (!formats) return XR_ERROR_VALIDATION_FAILURE;
    if (capacity < *count) return XR_ERROR_SIZE_INSUFFICIENT;
    std::copy(std::begin(supported), std::end(supported), formats);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateSwapchain(
    XrSession session, const XrSwapchainCreateInfo *info, XrSwapchain *swapchain
) {
    if (!session || !info || !swapchain || info->type != XR_TYPE_SWAPCHAIN_CREATE_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *owner = sessionState(session);
    if (!owner->d3d11Device) return XR_ERROR_GRAPHICS_DEVICE_INVALID;
    if (info->width == 0 || info->height == 0 || info->width > 4096 ||
        info->height > 4096 || info->faceCount != 1 || info->mipCount != 1 ||
        info->arraySize == 0 || info->arraySize > 2 || info->sampleCount != 1)
        return XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED;
    const XrSwapchainUsageFlags supportedUsage =
        XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT |
        XR_SWAPCHAIN_USAGE_SAMPLED_BIT |
        XR_SWAPCHAIN_USAGE_UNORDERED_ACCESS_BIT |
        XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT |
        XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
    if ((info->usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) == 0 ||
        (info->usageFlags & ~supportedUsage) != 0)
        return XR_ERROR_VALIDATION_FAILURE;
    const DXGI_FORMAT format = static_cast<DXGI_FORMAT>(info->format);
    if (format != DXGI_FORMAT_R8G8B8A8_UNORM && format != DXGI_FORMAT_B8G8R8A8_UNORM)
        return XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED;

    auto *state = new (std::nothrow) SwapchainState();
    if (!state) return XR_ERROR_OUT_OF_MEMORY;
    state->session = owner;
    state->handle = reinterpret_cast<XrSwapchain>(state);
    state->arraySize = info->arraySize;
    state->width = info->width;
    state->height = info->height;
    constexpr uint32_t imageCount = 3;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = info->width;
    desc.Height = info->height;
    desc.MipLevels = 1;
    desc.ArraySize = info->arraySize;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    if (info->usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT)
        desc.BindFlags |= D3D11_BIND_RENDER_TARGET;
    if (info->usageFlags & XR_SWAPCHAIN_USAGE_SAMPLED_BIT)
        desc.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
    if (info->usageFlags & XR_SWAPCHAIN_USAGE_UNORDERED_ACCESS_BIT)
        desc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
    if (desc.BindFlags == 0) desc.BindFlags = D3D11_BIND_RENDER_TARGET;

    for (uint32_t i = 0; i < imageCount; ++i) {
        ID3D11Texture2D *texture = nullptr;
        const HRESULT hr = owner->d3d11Device->CreateTexture2D(&desc, nullptr, &texture);
        if (FAILED(hr) || !texture) {
            for (auto *created : state->images) created->Release();
            delete state;
            return XR_ERROR_RUNTIME_FAILURE;
        }
        D3D11_QUERY_DESC queryDesc{};
        queryDesc.Query = D3D11_QUERY_EVENT;
        ID3D11Query *query = nullptr;
        const HRESULT queryResult = owner->d3d11Device->CreateQuery(&queryDesc, &query);
        if (FAILED(queryResult) || !query) {
            texture->Release();
            for (auto *created : state->images) created->Release();
            for (auto *created : state->completionQueries) created->Release();
            delete state;
            return XR_ERROR_RUNTIME_FAILURE;
        }
        state->images.push_back(texture);
        state->completionQueries.push_back(query);
        state->imageStates.push_back(0);
        state->hasCompletionQueries.push_back(false);
        state->nativeTextureHandles.push_back(nativeMetalTextureHandle(texture));
        state->compositorAckValues.push_back(0);
    }
    owner->swapchains.push_back(state);
    *swapchain = state->handle;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrDestroySwapchain(XrSwapchain swapchain) {
    if (!swapchain) return XR_ERROR_HANDLE_INVALID;
    auto *state = reinterpret_cast<SwapchainState *>(swapchain);
    if (std::any_of(state->imageStates.begin(), state->imageStates.end(),
                    [](uint8_t value) { return value != 0; }))
        return XR_ERROR_CALL_ORDER_INVALID;
    auto &items = state->session->swapchains;
    items.erase(std::remove(items.begin(), items.end(), state), items.end());
    for (auto *query : state->completionQueries) if (query) query->Release();
    for (auto *image : state->images) if (image) image->Release();
    delete state;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateSwapchainImages(
    XrSwapchain swapchain, uint32_t capacity, uint32_t *count,
    XrSwapchainImageBaseHeader *images
) {
    if (!swapchain || !count) return XR_ERROR_VALIDATION_FAILURE;
    auto *state = reinterpret_cast<SwapchainState *>(swapchain);
    *count = static_cast<uint32_t>(state->images.size());
    if (capacity == 0) return XR_SUCCESS;
    if (!images) return XR_ERROR_VALIDATION_FAILURE;
    if (capacity < *count) return XR_ERROR_SIZE_INSUFFICIENT;
    for (uint32_t i = 0; i < *count; ++i) {
        auto *typedImages = reinterpret_cast<XrSwapchainImageD3D11KHR *>(images);
        if (typedImages[i].type != XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR)
            return XR_ERROR_VALIDATION_FAILURE;
        typedImages[i].texture = state->images[i];
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrAcquireSwapchainImage(
    XrSwapchain swapchain, const XrSwapchainImageAcquireInfo *info, uint32_t *index
) {
    if (!swapchain || !info || !index || info->type != XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *state = reinterpret_cast<SwapchainState *>(swapchain);
    if (!state->session->running) return XR_ERROR_SESSION_NOT_RUNNING;
    const uint32_t count = static_cast<uint32_t>(state->imageStates.size());
    for (uint32_t offset = 0; offset < count; ++offset) {
        const uint32_t candidate = (state->nextImage + offset) % count;
        if (state->imageStates[candidate] == 0) {
            state->imageStates[candidate] = 1;
            if (state->lastReleasedImage == candidate)
                state->lastReleasedImage = UINT32_MAX;
            state->acquiredOrder.push_back(candidate);
            state->nextImage = (candidate + 1) % count;
            *index = candidate;
            return XR_SUCCESS;
        }
    }
    return XR_ERROR_CALL_ORDER_INVALID;
}

XRAPI_ATTR XrResult XRAPI_CALL xrWaitSwapchainImage(
    XrSwapchain swapchain, const XrSwapchainImageWaitInfo *info
) {
    if (!swapchain || !info || info->type != XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO ||
        (info->timeout < 0 && info->timeout != XR_INFINITE_DURATION))
        return XR_ERROR_VALIDATION_FAILURE;
    auto *state = reinterpret_cast<SwapchainState *>(swapchain);
    if (state->acquiredOrder.empty()) return XR_ERROR_CALL_ORDER_INVALID;
    const uint32_t index = state->acquiredOrder.front();
    if (state->imageStates[index] != 1) return XR_ERROR_CALL_ORDER_INVALID;

    const ULONGLONG start = GetTickCount64();
    auto remainingTimeoutMs = [&]() -> uint64_t {
        if (info->timeout == XR_INFINITE_DURATION) return 10;
        const XrDuration elapsed =
            static_cast<XrDuration>((GetTickCount64() - start) * 1'000'000);
        if (elapsed >= info->timeout) return 0;
        const uint64_t remaining = static_cast<uint64_t>(info->timeout - elapsed);
        return std::min<uint64_t>(10, std::max<uint64_t>(1, (remaining + 999'999) / 1'000'000));
    };

    if (state->hasCompletionQueries[index]) {
        while (true) {
            const HRESULT result = state->session->d3d11Context->GetData(
                state->completionQueries[index], nullptr, 0, 0);
            if (result == S_OK) break;
            if (FAILED(result)) return XR_ERROR_RUNTIME_FAILURE;
            const uint64_t timeoutMs = remainingTimeoutMs();
            if (timeoutMs == 0) return XR_TIMEOUT_EXPIRED;
            Sleep(static_cast<DWORD>(timeoutMs));
        }
    }

    const uint64_t ackValue = state->compositorAckValues[index];
    if (ackValue != 0) {
        const uint64_t ackHandle = compositorAckEventHandle();
        if (ackHandle == 0) return XR_ERROR_RUNTIME_FAILURE;
        while (!waitForCompositorAck(ackHandle, ackValue, remainingTimeoutMs())) {
            if (remainingTimeoutMs() == 0) return XR_TIMEOUT_EXPIRED;
            Sleep(1);
        }
        state->compositorAckValues[index] = 0;
    }

    state->imageStates[index] = 2;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrReleaseSwapchainImage(
    XrSwapchain swapchain, const XrSwapchainImageReleaseInfo *info
) {
    if (!swapchain || !info || info->type != XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *state = reinterpret_cast<SwapchainState *>(swapchain);
    if (state->acquiredOrder.empty()) return XR_ERROR_CALL_ORDER_INVALID;
    const uint32_t index = state->acquiredOrder.front();
    if (state->imageStates[index] != 2) return XR_ERROR_CALL_ORDER_INVALID;
    state->session->d3d11Context->End(state->completionQueries[index]);
    state->hasCompletionQueries[index] = true;
    state->imageStates[index] = 0;
    state->lastReleasedImage = index;
    state->acquiredOrder.pop_front();
    return XR_SUCCESS;
}
#else
XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateSwapchainFormats(
    XrSession, uint32_t, uint32_t *, int64_t *
) { return XR_ERROR_FUNCTION_UNSUPPORTED; }
XRAPI_ATTR XrResult XRAPI_CALL xrCreateSwapchain(
    XrSession, const XrSwapchainCreateInfo *, XrSwapchain *
) { return XR_ERROR_FUNCTION_UNSUPPORTED; }
XRAPI_ATTR XrResult XRAPI_CALL xrDestroySwapchain(XrSwapchain) {
    return XR_ERROR_FUNCTION_UNSUPPORTED;
}
XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateSwapchainImages(
    XrSwapchain, uint32_t, uint32_t *, XrSwapchainImageBaseHeader *
) { return XR_ERROR_FUNCTION_UNSUPPORTED; }
XRAPI_ATTR XrResult XRAPI_CALL xrAcquireSwapchainImage(
    XrSwapchain, const XrSwapchainImageAcquireInfo *, uint32_t *
) { return XR_ERROR_FUNCTION_UNSUPPORTED; }
XRAPI_ATTR XrResult XRAPI_CALL xrWaitSwapchainImage(
    XrSwapchain, const XrSwapchainImageWaitInfo *
) { return XR_ERROR_FUNCTION_UNSUPPORTED; }
XRAPI_ATTR XrResult XRAPI_CALL xrReleaseSwapchainImage(
    XrSwapchain, const XrSwapchainImageReleaseInfo *
) { return XR_ERROR_FUNCTION_UNSUPPORTED; }
#endif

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
    queueSessionEvent(state, XR_SESSION_STATE_SYNCHRONIZED);
    queueSessionEvent(state, XR_SESSION_STATE_VISIBLE);
    queueSessionEvent(state, XR_SESSION_STATE_FOCUSED);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrRequestExitSession(XrSession session) {
    if (!session) return XR_ERROR_HANDLE_INVALID;
    auto *state = sessionState(session);
    if (!state->running) return XR_ERROR_SESSION_NOT_RUNNING;
    queueSessionEvent(state, XR_SESSION_STATE_STOPPING);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrEndSession(XrSession session) {
    if (!session) return XR_ERROR_HANDLE_INVALID;
    auto *state = sessionState(session);
    if (!state->running) return XR_ERROR_SESSION_NOT_RUNNING;
    state->running = false;
    state->frameWaited = false;
    state->frameBegun = false;
    state->lastSyncTime = 0;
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
#if defined(_WIN32)
    frameState->shouldRender = state->d3d11Device ? XR_TRUE : XR_FALSE;
#else
    frameState->shouldRender = XR_FALSE;
#endif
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
    if (endInfo->layerCount > 1 || (endInfo->layerCount && !endInfo->layers))
        return XR_ERROR_LAYER_INVALID;
#if defined(_WIN32)
    if (endInfo->layerCount == 1 && endInfo->displayTime <= state->lastCompositorAckTime)
        return XR_ERROR_TIME_INVALID;
#endif
#if defined(_WIN32)
    MadeiraCompositorFrame frame{};
    frame.magic = kCompositorMagic;
    frame.version = 1;
    frame.sequence = static_cast<uint64_t>(state->predictedDisplayTime / kFramePeriod);
    frame.flags = 0;
    frame.displayTime = endInfo->displayTime;
    frame.blendMode = static_cast<uint32_t>(endInfo->environmentBlendMode);
    frame.viewCount = 0;
    SwapchainState *usedSwapchains[2] = {nullptr, nullptr};
    uint32_t usedImages[2] = {UINT32_MAX, UINT32_MAX};

    if (endInfo->layerCount == 1) {
        if (endInfo->environmentBlendMode != XR_ENVIRONMENT_BLEND_MODE_OPAQUE)
            return XR_ERROR_ENVIRONMENT_BLEND_MODE_UNSUPPORTED;
        const XrCompositionLayerBaseHeader *base = endInfo->layers[0];
        if (!base || base->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION)
            return XR_ERROR_LAYER_INVALID;
        const auto *projection =
            reinterpret_cast<const XrCompositionLayerProjection *>(base);
        auto *layerSpace = spaceState(projection->space);
        if (!layerSpace || layerSpace->session != state || projection->viewCount != 2 ||
            !projection->views || projection->next != nullptr || projection->layerFlags != 0)
            return XR_ERROR_LAYER_INVALID;

        for (uint32_t eye = 0; eye < 2; ++eye) {
            const XrCompositionLayerProjectionView &view = projection->views[eye];
            if (view.type != XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW ||
                view.next != nullptr)
                return XR_ERROR_LAYER_INVALID;
            const XrPosef &pose = view.pose;
            const XrFovf &fov = view.fov;
            const float poseNorm = pose.orientation.x * pose.orientation.x +
                pose.orientation.y * pose.orientation.y +
                pose.orientation.z * pose.orientation.z +
                pose.orientation.w * pose.orientation.w;
            const auto finite = [](float value) { return std::isfinite(value); };
            if (!finite(pose.position.x) || !finite(pose.position.y) ||
                !finite(pose.position.z) || !finite(pose.orientation.x) ||
                !finite(pose.orientation.y) || !finite(pose.orientation.z) ||
                !finite(pose.orientation.w) || poseNorm < 0.5f || poseNorm > 1.5f)
                return XR_ERROR_POSE_INVALID;
            if (!finite(fov.angleLeft) || !finite(fov.angleRight) ||
                !finite(fov.angleUp) || !finite(fov.angleDown) ||
                fov.angleLeft >= fov.angleRight || fov.angleDown >= fov.angleUp ||
                fov.angleLeft <= -1.5708f || fov.angleRight >= 1.5708f ||
                fov.angleDown <= -1.5708f || fov.angleUp >= 1.5708f)
                return XR_ERROR_LAYER_INVALID;
            auto *swapchain = reinterpret_cast<SwapchainState *>(view.subImage.swapchain);
            if (!swapchain || swapchain->session != state ||
                std::find(state->swapchains.begin(), state->swapchains.end(), swapchain) ==
                    state->swapchains.end() ||
                swapchain->lastReleasedImage == UINT32_MAX ||
                swapchain->lastReleasedImage >= swapchain->nativeTextureHandles.size() ||
                view.subImage.imageArrayIndex >= swapchain->arraySize)
                return XR_ERROR_LAYER_INVALID;

            const XrRect2Di &rect = view.subImage.imageRect;
            if (rect.offset.x < 0 || rect.offset.y < 0 ||
                rect.extent.width <= 0 || rect.extent.height <= 0 ||
                static_cast<uint64_t>(rect.offset.x) + rect.extent.width > swapchain->width ||
                static_cast<uint64_t>(rect.offset.y) + rect.extent.height > swapchain->height)
                return XR_ERROR_SWAPCHAIN_RECT_INVALID;

            const uintptr_t textureHandle =
                swapchain->nativeTextureHandles[swapchain->lastReleasedImage];
            if (textureHandle == 0) return XR_ERROR_RUNTIME_FAILURE;
            MadeiraEyeLayer &out = frame.eyes[eye];
            out.textureHandle = static_cast<uint64_t>(textureHandle);
            out.arrayIndex = view.subImage.imageArrayIndex;
            usedSwapchains[eye] = swapchain;
            usedImages[eye] = swapchain->lastReleasedImage;
            out.rectX = rect.offset.x;
            out.rectY = rect.offset.y;
            out.rectWidth = rect.extent.width;
            out.rectHeight = rect.extent.height;
            out.orientation[0] = view.pose.orientation.x;
            out.orientation[1] = view.pose.orientation.y;
            out.orientation[2] = view.pose.orientation.z;
            out.orientation[3] = view.pose.orientation.w;
            out.position[0] = view.pose.position.x;
            out.position[1] = view.pose.position.y;
            out.position[2] = view.pose.position.z;
            out.fov[0] = view.fov.angleLeft;
            out.fov[1] = view.fov.angleRight;
            out.fov[2] = view.fov.angleUp;
            out.fov[3] = view.fov.angleDown;
        }
        uintptr_t sharedEventHandle = 0;
        uint64_t sharedEventValue = 0;
        if (!nativeSharedEventInfo(state->d3d11Device, &sharedEventHandle, &sharedEventValue) ||
            sharedEventHandle == 0 || sharedEventValue == 0 ||
            compositorAckEventHandle() == 0 || !compositorAckWaitAvailable())
            return XR_ERROR_RUNTIME_FAILURE;
        frame.sharedEventHandle = static_cast<uint64_t>(sharedEventHandle);
        frame.sharedEventValue = sharedEventValue;
        frame.flags = 1;
        frame.viewCount = 2;
    }
    uint64_t publishedSequence = 0;
    if (!writeCompositorFrame(frame, endInfo->layerCount == 1 ? &publishedSequence : nullptr) &&
        endInfo->layerCount != 0)
        return XR_ERROR_RUNTIME_FAILURE;
    if (endInfo->layerCount == 1) {
        // The seqlock's committed sequence is also the GPU acknowledgement
        // value. The Swift compositor signals this exact value after its
        // source-texture sample and cache copy have completed.
        for (uint32_t eye = 0; eye < 2; ++eye)
            usedSwapchains[eye]->compositorAckValues[usedImages[eye]] = publishedSequence;

        // Single-slot mailbox: keep the producer from publishing a new frame
        // until iOS has consumed this one. Use a bounded wait and return an
        // error rather than sleeping forever if the compositor has stopped.
        const uint64_t ackHandle = compositorAckEventHandle();
        if (ackHandle == 0) return XR_ERROR_RUNTIME_FAILURE;
        const ULONGLONG start = GetTickCount64();
        while (!waitForCompositorAck(ackHandle, publishedSequence, 10)) {
            if (GetTickCount64() - start >= 2000)
                return XR_ERROR_RUNTIME_FAILURE;
            Sleep(1);
        }
        state->lastCompositorAckTime = endInfo->displayTime;
    }
    for (auto *swapchain : state->swapchains)
        swapchain->lastReleasedImage = UINT32_MAX;
#endif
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
    auto *baseSpace = spaceState(locateInfo->space);
    if (!baseSpace || baseSpace->session != state) return XR_ERROR_HANDLE_INVALID;
    if (locateInfo->viewConfigurationType != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
        return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
    if (locateInfo->space == XR_NULL_HANDLE) return XR_ERROR_HANDLE_INVALID;

    *count = 2;
    MadeiraTrackingFrame tracking{};
    const bool hasTracking = readTrackingFrame(&tracking);
    viewState->viewStateFlags = hasTracking
        ? (XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT |
           XR_VIEW_STATE_ORIENTATION_TRACKED_BIT | XR_VIEW_STATE_POSITION_TRACKED_BIT)
        : 0;
    if (capacity == 0) return XR_SUCCESS;
    if (!views) return XR_ERROR_VALIDATION_FAILURE;
    if (capacity < 2) return XR_ERROR_SIZE_INSUFFICIENT;

    const XrPosef head = hasTracking ? headPoseFromFrame(tracking)
                                    : XrPosef{{0, 0, 0, 1}, {0, 0, 0}};
    for (uint32_t i = 0; i < 2; ++i) {
        if (views[i].type != XR_TYPE_VIEW) return XR_ERROR_VALIDATION_FAILURE;
        views[i].pose.orientation = head.orientation;
        const XrVector3f eyeOffset = rotateVector(
            head.orientation, XrVector3f{i == 0 ? -0.032f : 0.032f, 0, 0});
        views[i].pose.position = {
            head.position.x + eyeOffset.x,
            head.position.y + eyeOffset.y,
            head.position.z + eyeOffset.z
        };
        views[i].fov = {-0.7853982f, 0.7853982f, 0.7853982f, -0.7853982f};
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetReferenceSpaceBoundsRect(
    XrSession session,
    XrReferenceSpaceType referenceSpaceType,
    XrExtent2Df *bounds
) {
    if (!session || !bounds) return XR_ERROR_VALIDATION_FAILURE;
    if (!sessionState(session)->running) return XR_ERROR_SESSION_NOT_RUNNING;
    if (referenceSpaceType != XR_REFERENCE_SPACE_TYPE_STAGE)
        return XR_ERROR_REFERENCE_SPACE_UNSUPPORTED;
    bounds->width = 0;
    bounds->height = 0;
    return XR_SPACE_BOUNDS_UNAVAILABLE;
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
    if (!source->session->running) return XR_ERROR_SESSION_NOT_RUNNING;
    if (time <= 0) return XR_ERROR_TIME_INVALID;
    location->locationFlags = 0;
    location->pose = source->poseInReferenceSpace;
    if (source->action != nullptr) {
        location->locationFlags = 0; // No tracked controller/hand pose provider is active yet.
        return XR_SUCCESS;
    }
    if (source->type == XR_REFERENCE_SPACE_TYPE_VIEW) {
        MadeiraTrackingFrame tracking{};
        if (readTrackingFrame(&tracking)) {
            location->pose = headPoseFromFrame(tracking);
            location->locationFlags =
                XR_SPACE_LOCATION_ORIENTATION_VALID_BIT |
                XR_SPACE_LOCATION_POSITION_VALID_BIT |
                XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT |
                XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
        }
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrDestroySpace(XrSpace space) {
    if (!space) return XR_ERROR_HANDLE_INVALID;
    delete spaceState(space);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrStringToPath(
    XrInstance instance,
    const char *pathString,
    XrPath *path
) {
    if (!instance || !pathString || !path || pathString[0] != '/') return XR_ERROR_PATH_FORMAT_INVALID;
    auto *owner = instanceState(instance);
    std::lock_guard<std::mutex> guard(owner->mutex);
    const auto existing = owner->stringToPath.find(pathString);
    if (existing != owner->stringToPath.end()) {
        *path = existing->second;
        return XR_SUCCESS;
    }
    const XrPath value = owner->nextPath++;
    owner->stringToPath.emplace(pathString, value);
    owner->pathToString.emplace(value, pathString);
    *path = value;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrPathToString(
    XrInstance instance,
    XrPath path,
    uint32_t capacity,
    uint32_t *count,
    char *buffer
) {
    if (!instance || path == XR_NULL_PATH || !count) return XR_ERROR_VALIDATION_FAILURE;
    auto *owner = instanceState(instance);
    const auto found = owner->pathToString.find(path);
    if (found == owner->pathToString.end()) return XR_ERROR_PATH_INVALID;
    const uint32_t required = static_cast<uint32_t>(found->second.size() + 1);
    *count = required;
    if (capacity == 0) return XR_SUCCESS;
    if (!buffer) return XR_ERROR_VALIDATION_FAILURE;
    if (capacity < required) return XR_ERROR_SIZE_INSUFFICIENT;
    std::memcpy(buffer, found->second.c_str(), required);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateActionSet(
    XrInstance instance,
    const XrActionSetCreateInfo *createInfo,
    XrActionSet *actionSet
) {
    if (!instance || !createInfo || !actionSet ||
        createInfo->type != XR_TYPE_ACTION_SET_CREATE_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *state = new (std::nothrow) ActionSetState();
    if (!state) return XR_ERROR_OUT_OF_MEMORY;
    state->instance = instanceState(instance);
    state->name = createInfo->actionSetName;
    state->handle = reinterpret_cast<XrActionSet>(state);
    *actionSet = state->handle;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrDestroyActionSet(XrActionSet actionSet) {
    if (!actionSet) return XR_ERROR_HANDLE_INVALID;
    auto *state = reinterpret_cast<ActionSetState *>(actionSet);
    if (state->instance->sessionCount != 0) return XR_ERROR_CALL_ORDER_INVALID;
    for (auto *action : state->actions) {
        state->instance->actionBindings.erase(action->handle);
        delete action;
    }
    delete state;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateAction(
    XrActionSet actionSet,
    const XrActionCreateInfo *createInfo,
    XrAction *action
) {
    if (!actionSet || !createInfo || !action ||
        createInfo->type != XR_TYPE_ACTION_CREATE_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    switch (createInfo->actionType) {
        case XR_ACTION_TYPE_BOOLEAN_INPUT:
        case XR_ACTION_TYPE_FLOAT_INPUT:
        case XR_ACTION_TYPE_VECTOR2F_INPUT:
        case XR_ACTION_TYPE_POSE_INPUT:
        case XR_ACTION_TYPE_VIBRATION_OUTPUT:
            break;
        default:
            return XR_ERROR_ACTION_TYPE_MISMATCH;
    }
    auto *owner = reinterpret_cast<ActionSetState *>(actionSet);
    if (createInfo->countSubactionPaths > 0 && !createInfo->subactionPaths)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *state = new (std::nothrow) ActionState();
    if (!state) return XR_ERROR_OUT_OF_MEMORY;
    state->set = owner;
    state->type = createInfo->actionType;
    state->name = createInfo->actionName;
    if (createInfo->countSubactionPaths > 0) {
        if (!createInfo->subactionPaths) {
            delete state;
            return XR_ERROR_VALIDATION_FAILURE;
        }
        state->subactionPaths.assign(
            createInfo->subactionPaths,
            createInfo->subactionPaths + createInfo->countSubactionPaths
        );
    }
    state->handle = reinterpret_cast<XrAction>(state);
    owner->actions.push_back(state);
    *action = state->handle;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrDestroyAction(XrAction action) {
    if (!action) return XR_ERROR_HANDLE_INVALID;
    auto *state = reinterpret_cast<ActionState *>(action);
    if (state->set->instance->sessionCount != 0) return XR_ERROR_CALL_ORDER_INVALID;
    auto &actions = state->set->actions;
    actions.erase(std::remove(actions.begin(), actions.end(), state), actions.end());
    state->set->instance->actionBindings.erase(action);
    delete state;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrSuggestInteractionProfileBindings(
    XrInstance instance,
    const XrInteractionProfileSuggestedBinding *suggested
) {
    if (!instance || !suggested || suggested->type != XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *owner = instanceState(instance);
    if (suggested->countSuggestedBindings > 0 && !suggested->suggestedBindings)
        return XR_ERROR_VALIDATION_FAILURE;
    owner->currentInteractionProfile = suggested->interactionProfile;
    for (uint32_t i = 0; i < suggested->countSuggestedBindings; ++i) {
        const auto &binding = suggested->suggestedBindings[i];
        auto *action = reinterpret_cast<ActionState *>(binding.action);
        if (!action || action->set->instance != owner) return XR_ERROR_HANDLE_INVALID;
        owner->actionBindings[binding.action].push_back(binding.binding);
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrAttachSessionActionSets(
    XrSession session,
    const XrSessionActionSetsAttachInfo *attachInfo
) {
    if (!session || !attachInfo || attachInfo->type != XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *owner = sessionState(session);
    if (!owner->actionSets.empty()) return XR_ERROR_ACTIONSETS_ALREADY_ATTACHED;
    if (attachInfo->countActionSets == 0 || !attachInfo->actionSets)
        return XR_ERROR_VALIDATION_FAILURE;
    for (uint32_t i = 0; i < attachInfo->countActionSets; ++i) {
        auto *set = reinterpret_cast<ActionSetState *>(attachInfo->actionSets[i]);
        if (!set || set->instance != owner->instance) return XR_ERROR_HANDLE_INVALID;
        owner->actionSets.push_back(set);
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrSyncActions(
    XrSession session,
    const XrActionsSyncInfo *syncInfo
) {
    if (!session || !syncInfo || syncInfo->type != XR_TYPE_ACTIONS_SYNC_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *owner = sessionState(session);
    if (owner->actionSets.empty()) return XR_ERROR_ACTIONSET_NOT_ATTACHED;
    if (!owner->running) return XR_ERROR_SESSION_NOT_RUNNING;
    if (syncInfo->countActiveActionSets > 0 && !syncInfo->activeActionSets)
        return XR_ERROR_VALIDATION_FAILURE;
    owner->lastSyncTime = monotonicNow();
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetActionStateBoolean(
    XrSession session,
    const XrActionStateGetInfo *getInfo,
    XrActionStateBoolean *state
) {
    if (!session || !getInfo || !state || getInfo->type != XR_TYPE_ACTION_STATE_GET_INFO ||
        state->type != XR_TYPE_ACTION_STATE_BOOLEAN)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *owner = sessionState(session);
    auto *action = reinterpret_cast<ActionState *>(getInfo->action);
    if (!action || action->type != XR_ACTION_TYPE_BOOLEAN_INPUT) return XR_ERROR_ACTION_TYPE_MISMATCH;
    if (!owner->running) return XR_ERROR_SESSION_NOT_RUNNING;
    if (!actionSetAttached(owner, action->set)) return XR_ERROR_ACTIONSET_NOT_ATTACHED;
    if (owner->lastSyncTime == 0) return XR_ERROR_CALL_ORDER_INVALID;

    state->currentState = XR_FALSE;
    state->changedSinceLastSync = XR_FALSE;
    state->lastChangeTime = 0;
    state->isActive = XR_FALSE;

    MadeiraTrackingFrame frame{};
    const std::string path = actionBindingString(owner->instance, getInfo->action, getInfo->subactionPath);
    if (path.empty() || !readTrackingFrame(&frame)) return XR_SUCCESS;
    bool pressed = false;
    if (buttonForPath(frame, path, &pressed)) {
        state->currentState = pressed ? XR_TRUE : XR_FALSE;
        state->isActive = XR_TRUE;
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetActionStateFloat(
    XrSession session,
    const XrActionStateGetInfo *getInfo,
    XrActionStateFloat *state
) {
    if (!session || !getInfo || !state || getInfo->type != XR_TYPE_ACTION_STATE_GET_INFO ||
        state->type != XR_TYPE_ACTION_STATE_FLOAT)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *owner = sessionState(session);
    auto *action = reinterpret_cast<ActionState *>(getInfo->action);
    if (!action || action->type != XR_ACTION_TYPE_FLOAT_INPUT) return XR_ERROR_ACTION_TYPE_MISMATCH;
    if (!owner->running) return XR_ERROR_SESSION_NOT_RUNNING;
    if (!actionSetAttached(owner, action->set)) return XR_ERROR_ACTIONSET_NOT_ATTACHED;
    if (owner->lastSyncTime == 0) return XR_ERROR_CALL_ORDER_INVALID;

    state->currentState = 0;
    state->changedSinceLastSync = XR_FALSE;
    state->lastChangeTime = 0;
    state->isActive = XR_FALSE;
    MadeiraTrackingFrame frame{};
    const std::string path = actionBindingString(owner->instance, getInfo->action, getInfo->subactionPath);
    if (path.empty() || !readTrackingFrame(&frame)) return XR_SUCCESS;
    float trigger = 0, squeeze = 0;
    if (readControllerForPath(frame, path, nullptr, &trigger, &squeeze, nullptr)) {
        if (path.find("/trigger/value") != std::string::npos) {
            state->currentState = trigger;
            state->isActive = XR_TRUE;
        } else if (path.find("/squeeze/value") != std::string::npos) {
            state->currentState = squeeze;
            state->isActive = XR_TRUE;
        }
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetActionStateVector2f(
    XrSession session,
    const XrActionStateGetInfo *getInfo,
    XrActionStateVector2f *state
) {
    if (!session || !getInfo || !state || getInfo->type != XR_TYPE_ACTION_STATE_GET_INFO ||
        state->type != XR_TYPE_ACTION_STATE_VECTOR2F)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *owner = sessionState(session);
    auto *action = reinterpret_cast<ActionState *>(getInfo->action);
    if (!action || action->type != XR_ACTION_TYPE_VECTOR2F_INPUT) return XR_ERROR_ACTION_TYPE_MISMATCH;
    if (!owner->running) return XR_ERROR_SESSION_NOT_RUNNING;
    if (!actionSetAttached(owner, action->set)) return XR_ERROR_ACTIONSET_NOT_ATTACHED;
    if (owner->lastSyncTime == 0) return XR_ERROR_CALL_ORDER_INVALID;

    state->currentState = {0, 0};
    state->changedSinceLastSync = XR_FALSE;
    state->lastChangeTime = 0;
    state->isActive = XR_FALSE;
    MadeiraTrackingFrame frame{};
    const std::string path = actionBindingString(owner->instance, getInfo->action, getInfo->subactionPath);
    if (path.empty() || path.find("/thumbstick") == std::string::npos ||
        !readTrackingFrame(&frame)) return XR_SUCCESS;
    XrVector2f stick{};
    if (readControllerForPath(frame, path, nullptr, nullptr, nullptr, &stick)) {
        state->currentState = stick;
        state->isActive = XR_TRUE;
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetActionStatePose(
    XrSession session,
    const XrActionStateGetInfo *getInfo,
    XrActionStatePose *state
) {
    if (!session || !getInfo || !state || getInfo->type != XR_TYPE_ACTION_STATE_GET_INFO ||
        state->type != XR_TYPE_ACTION_STATE_POSE)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *owner = sessionState(session);
    auto *action = reinterpret_cast<ActionState *>(getInfo->action);
    if (!action || action->type != XR_ACTION_TYPE_POSE_INPUT) return XR_ERROR_ACTION_TYPE_MISMATCH;
    if (!owner->running) return XR_ERROR_SESSION_NOT_RUNNING;
    if (!actionSetAttached(owner, action->set)) return XR_ERROR_ACTIONSET_NOT_ATTACHED;
    if (owner->lastSyncTime == 0) return XR_ERROR_CALL_ORDER_INVALID;
    state->isActive = XR_FALSE; // GameController supplies no tracked hand/controller pose.
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateActionSpace(
    XrSession session,
    const XrActionSpaceCreateInfo *createInfo,
    XrSpace *space
) {
    if (!session || !createInfo || !space || createInfo->type != XR_TYPE_ACTION_SPACE_CREATE_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *owner = sessionState(session);
    auto *action = reinterpret_cast<ActionState *>(createInfo->action);
    if (!action || action->type != XR_ACTION_TYPE_POSE_INPUT) return XR_ERROR_ACTION_TYPE_MISMATCH;
    if (!actionSetAttached(owner, action->set)) return XR_ERROR_ACTIONSET_NOT_ATTACHED;
    auto *state = new (std::nothrow) SpaceState();
    if (!state) return XR_ERROR_OUT_OF_MEMORY;
    state->session = owner;
    state->type = XR_REFERENCE_SPACE_TYPE_VIEW;
    state->poseInReferenceSpace = createInfo->poseInActionSpace;
    state->action = action;
    state->subactionPath = createInfo->subactionPath;
    *space = reinterpret_cast<XrSpace>(state);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetCurrentInteractionProfile(
    XrSession session,
    XrPath topLevelUserPath,
    XrInteractionProfileState *profile
) {
    if (!session || !profile || profile->type != XR_TYPE_INTERACTION_PROFILE_STATE ||
        topLevelUserPath == XR_NULL_PATH)
        return XR_ERROR_VALIDATION_FAILURE;
    profile->interactionProfile = sessionState(session)->instance->currentInteractionProfile;
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateBoundSourcesForAction(
    XrSession session,
    const XrBoundSourcesForActionEnumerateInfo *info,
    uint32_t capacity,
    uint32_t *count,
    XrPath *sources
) {
    if (!session || !info || !count || info->type != XR_TYPE_BOUND_SOURCES_FOR_ACTION_ENUMERATE_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    const auto found = sessionState(session)->instance->actionBindings.find(info->action);
    const uint32_t required = found == sessionState(session)->instance->actionBindings.end()
        ? 0u : static_cast<uint32_t>(found->second.size());
    *count = required;
    if (capacity == 0 || required == 0) return XR_SUCCESS;
    if (!sources) return XR_ERROR_VALIDATION_FAILURE;
    if (capacity < required) return XR_ERROR_SIZE_INSUFFICIENT;
    std::copy(found->second.begin(), found->second.end(), sources);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrGetInputSourceLocalizedName(
    XrSession session,
    const XrInputSourceLocalizedNameGetInfo *info,
    uint32_t capacity,
    uint32_t *count,
    char *buffer
) {
    if (!session || !info || !count ||
        info->type != XR_TYPE_INPUT_SOURCE_LOCALIZED_NAME_GET_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    auto *owner = sessionState(session)->instance;
    const auto found = owner->pathToString.find(info->sourcePath);
    if (found == owner->pathToString.end()) return XR_ERROR_PATH_INVALID;
    const uint32_t required = static_cast<uint32_t>(found->second.size() + 1);
    *count = required;
    if (capacity == 0) return XR_SUCCESS;
    if (!buffer) return XR_ERROR_VALIDATION_FAILURE;
    if (capacity < required) return XR_ERROR_SIZE_INSUFFICIENT;
    std::memcpy(buffer, found->second.c_str(), required);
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
    MADEIRA_XR_PROC(xrEnumerateInstanceVersion)
    MADEIRA_XR_PROC(xrEnumerateInstanceExtensionProperties)
    MADEIRA_XR_PROC(xrCreateInstance)
    MADEIRA_XR_PROC(xrGetInstanceProperties)
    MADEIRA_XR_PROC(xrDestroyInstance)
    MADEIRA_XR_PROC(xrGetSystem)
    MADEIRA_XR_PROC(xrGetSystemProperties)
    MADEIRA_XR_PROC(xrEnumerateViewConfigurations)
    MADEIRA_XR_PROC(xrEnumerateViewConfigurationViews)
    MADEIRA_XR_PROC(xrEnumerateEnvironmentBlendModes)
    MADEIRA_XR_PROC(xrCreateSession)
    MADEIRA_XR_PROC(xrGetD3D11GraphicsRequirementsKHR)
    MADEIRA_XR_PROC(xrEnumerateSwapchainFormats)
    MADEIRA_XR_PROC(xrCreateSwapchain)
    MADEIRA_XR_PROC(xrDestroySwapchain)
    MADEIRA_XR_PROC(xrEnumerateSwapchainImages)
    MADEIRA_XR_PROC(xrAcquireSwapchainImage)
    MADEIRA_XR_PROC(xrWaitSwapchainImage)
    MADEIRA_XR_PROC(xrReleaseSwapchainImage)
    MADEIRA_XR_PROC(xrDestroySession)
    MADEIRA_XR_PROC(xrBeginSession)
    MADEIRA_XR_PROC(xrRequestExitSession)
    MADEIRA_XR_PROC(xrEndSession)
    MADEIRA_XR_PROC(xrWaitFrame)
    MADEIRA_XR_PROC(xrBeginFrame)
    MADEIRA_XR_PROC(xrEndFrame)
    MADEIRA_XR_PROC(xrLocateViews)
    MADEIRA_XR_PROC(xrCreateReferenceSpace)
    MADEIRA_XR_PROC(xrGetReferenceSpaceBoundsRect)
    MADEIRA_XR_PROC(xrCreateActionSpace)
    MADEIRA_XR_PROC(xrLocateSpace)
    MADEIRA_XR_PROC(xrDestroySpace)
    MADEIRA_XR_PROC(xrStringToPath)
    MADEIRA_XR_PROC(xrPathToString)
    MADEIRA_XR_PROC(xrCreateActionSet)
    MADEIRA_XR_PROC(xrDestroyActionSet)
    MADEIRA_XR_PROC(xrCreateAction)
    MADEIRA_XR_PROC(xrDestroyAction)
    MADEIRA_XR_PROC(xrSuggestInteractionProfileBindings)
    MADEIRA_XR_PROC(xrAttachSessionActionSets)
    MADEIRA_XR_PROC(xrSyncActions)
    MADEIRA_XR_PROC(xrGetActionStateBoolean)
    MADEIRA_XR_PROC(xrGetActionStateFloat)
    MADEIRA_XR_PROC(xrGetActionStateVector2f)
    MADEIRA_XR_PROC(xrGetActionStatePose)
    MADEIRA_XR_PROC(xrGetCurrentInteractionProfile)
    MADEIRA_XR_PROC(xrEnumerateBoundSourcesForAction)
    MADEIRA_XR_PROC(xrGetInputSourceLocalizedName)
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
    constexpr XrVersion apiVersion = kRuntimeApiVersion;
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
