#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef XR_USE_PLATFORM_WIN32
#define XR_USE_PLATFORM_WIN32
#endif
#ifndef XR_USE_GRAPHICS_API_D3D11
#define XR_USE_GRAPHICS_API_D3D11
#endif
#include <windows.h>
#include <d3d11.h>
#include <openxr/openxr_platform.h>
#endif

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

extern "C" XrResult XRAPI_CALL xrNegotiateLoaderRuntimeInterface(
    const XrNegotiateLoaderInfo *, XrNegotiateRuntimeRequest *);

#pragma pack(push, 1)
struct TestTrackingFrame {
    uint32_t magic;
    uint32_t version;
    uint32_t sequence;
    uint32_t flags;
    int64_t timestampNs;
    float position[3];
    float orientation[4];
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

#pragma pack(push, 1)
struct TestCompositorEye {
    uint64_t textureHandle;
    uint32_t arrayIndex;
    int32_t rectX, rectY, rectWidth, rectHeight;
    float orientation[4];
    float position[3];
    float fov[4];
};
struct TestCompositorFrame {
    uint32_t magic;
    uint32_t version;
    uint64_t sequence;
    uint32_t flags;
    int64_t displayTime;
    uint32_t blendMode;
    uint32_t viewCount;
    uint64_t sharedEventHandle;
    uint64_t sharedEventValue;
    TestCompositorEye eyes[2];
    uint64_t sequenceEnd;
};
#pragma pack(pop)
static_assert(sizeof(TestCompositorEye) == 72, "test eye packet ABI mismatch");
static_assert(sizeof(TestCompositorFrame) == 204, "test compositor packet ABI mismatch");

// Keep this local alias for SDK builds that omit the generated PFN typedef.
using PFN_MadeiraEnumerateInstanceVersion = XrResult (XRAPI_PTR *)(uint32_t *);

template <typename T>
T load(PFN_xrGetInstanceProcAddr gipa, XrInstance instance, const char *name) {
    PFN_xrVoidFunction function = nullptr;
    if (XR_FAILED(gipa(instance, name, &function)) || !function) return nullptr;
    return reinterpret_cast<T>(function);
}


#if defined(_WIN32)
static int runD3D11SwapchainSmoke() {
    _putenv_s("MADEIRA_OPENXR_D3D11_SWAPCHAIN_PREVIEW", "1");
    _putenv_s("MADEIRA_OPENXR_TEST_COMPOSITOR", "1");
    const auto compositorPath = std::filesystem::temp_directory_path() /
        "madeira-openxr-compositor-smoke.bin";
    std::error_code compositorError;
    std::filesystem::remove(compositorPath, compositorError);
    _putenv_s("MADEIRA_VR_COMPOSITOR_FILE", compositorPath.string().c_str());
    IDXGIFactory1 *factory = nullptr;
    IDXGIAdapter1 *adapter = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1),
                                  reinterpret_cast<void **>(&factory))) ||
        !factory) return 40;
    if (FAILED(factory->EnumAdapters1(0, &adapter)) || !adapter) return 40;
    factory->Release();
    ID3D11Device *device = nullptr;
    ID3D11DeviceContext *context = nullptr;
    D3D_FEATURE_LEVEL featureLevel{};
    if (FAILED(D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0,
                                 nullptr, 0, D3D11_SDK_VERSION,
                                 &device, &featureLevel, &context))) return 40;
    adapter->Release();

    XrNegotiateLoaderInfo loader{};
    loader.structType = XR_LOADER_INTERFACE_STRUCT_LOADER_INFO;
    loader.structVersion = XR_LOADER_INFO_STRUCT_VERSION;
    loader.structSize = sizeof(loader);
    loader.minInterfaceVersion = 1;
    loader.maxInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION;
    loader.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
    loader.maxApiVersion = XR_MAKE_VERSION(1, 1, 0);
    XrNegotiateRuntimeRequest runtime{};
    runtime.structType = XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST;
    runtime.structVersion = XR_RUNTIME_INFO_STRUCT_VERSION;
    runtime.structSize = sizeof(runtime);
    if (XR_FAILED(xrNegotiateLoaderRuntimeInterface(&loader, &runtime))) return 41;
    auto gipa = runtime.getInstanceProcAddr;

    auto enumerateVersion = load<PFN_MadeiraEnumerateInstanceVersion>(
        gipa, XR_NULL_HANDLE, "xrEnumerateInstanceVersion");
    uint32_t runtimeApiVersion = 0;
    if (!enumerateVersion) {
        std::cerr << "D3D11 smoke: xrEnumerateInstanceVersion was not returned by GIPA" << std::endl;
        return 6;
    }
    const XrResult versionResult = enumerateVersion(&runtimeApiVersion);
    if (XR_FAILED(versionResult) || runtimeApiVersion != XR_MAKE_VERSION(1, 0, 34)) {
        std::cerr << "D3D11 smoke: version query result=" << versionResult
                  << " apiVersion=0x" << std::hex << runtimeApiVersion
                  << " expected=0x" << XR_MAKE_VERSION(1, 0, 34) << std::dec << std::endl;
        return 6;
    }
    auto enumerateExtensions = load<PFN_xrEnumerateInstanceExtensionProperties>(
        gipa, XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties");
    auto createInstance = load<PFN_xrCreateInstance>(gipa, XR_NULL_HANDLE, "xrCreateInstance");
    if (!enumerateExtensions || !createInstance) return 42;
    uint32_t extensionCount = 0;
    if (XR_FAILED(enumerateExtensions(nullptr, 0, &extensionCount, nullptr)) ||
        extensionCount != 2) return 43;

    const char *extensions[] = {
        XR_MND_HEADLESS_EXTENSION_NAME,
        XR_KHR_D3D11_ENABLE_EXTENSION_NAME
    };
    XrInstanceCreateInfo instanceInfo{XR_TYPE_INSTANCE_CREATE_INFO};
    std::strncpy(instanceInfo.applicationInfo.applicationName, "Madeira D3D11 swapchain smoke",
                 XR_MAX_APPLICATION_NAME_SIZE - 1);
    instanceInfo.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 1, 0);
    instanceInfo.enabledExtensionCount = 2;
    instanceInfo.enabledExtensionNames = extensions;
    XrInstance instance = XR_NULL_HANDLE;
    if (XR_FAILED(createInstance(&instanceInfo, &instance))) return 44;

    auto getSystem = load<PFN_xrGetSystem>(gipa, instance, "xrGetSystem");
    auto getGraphicsRequirements = load<PFN_xrGetD3D11GraphicsRequirementsKHR>(
        gipa, instance, "xrGetD3D11GraphicsRequirementsKHR");
    auto createSession = load<PFN_xrCreateSession>(gipa, instance, "xrCreateSession");
    auto createReferenceSpace = load<PFN_xrCreateReferenceSpace>(gipa, instance, "xrCreateReferenceSpace");
    auto destroySpace = load<PFN_xrDestroySpace>(gipa, instance, "xrDestroySpace");
    auto beginSession = load<PFN_xrBeginSession>(gipa, instance, "xrBeginSession");
    auto waitFrame = load<PFN_xrWaitFrame>(gipa, instance, "xrWaitFrame");
    auto beginFrame = load<PFN_xrBeginFrame>(gipa, instance, "xrBeginFrame");
    auto endFrame = load<PFN_xrEndFrame>(gipa, instance, "xrEndFrame");
    auto endSession = load<PFN_xrEndSession>(gipa, instance, "xrEndSession");
    auto destroySession = load<PFN_xrDestroySession>(gipa, instance, "xrDestroySession");
    auto destroyInstance = load<PFN_xrDestroyInstance>(gipa, instance, "xrDestroyInstance");
    auto enumerateFormats = load<PFN_xrEnumerateSwapchainFormats>(gipa, instance, "xrEnumerateSwapchainFormats");
    auto createSwapchain = load<PFN_xrCreateSwapchain>(gipa, instance, "xrCreateSwapchain");
    auto destroySwapchain = load<PFN_xrDestroySwapchain>(gipa, instance, "xrDestroySwapchain");
    auto enumerateImages = load<PFN_xrEnumerateSwapchainImages>(gipa, instance, "xrEnumerateSwapchainImages");
    auto acquireImage = load<PFN_xrAcquireSwapchainImage>(gipa, instance, "xrAcquireSwapchainImage");
    auto waitImage = load<PFN_xrWaitSwapchainImage>(gipa, instance, "xrWaitSwapchainImage");
    auto releaseImage = load<PFN_xrReleaseSwapchainImage>(gipa, instance, "xrReleaseSwapchainImage");
    if (!getSystem || !createSession || !createReferenceSpace || !destroySpace ||
        !beginSession || !waitFrame || !beginFrame || !endFrame || !endSession ||
        !destroySession || !destroyInstance || !getGraphicsRequirements ||
        !enumerateFormats || !createSwapchain || !destroySwapchain ||
        !enumerateImages || !acquireImage || !waitImage || !releaseImage) return 45;

    XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO};
    systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId systemId = XR_NULL_SYSTEM_ID;
    if (XR_FAILED(getSystem(instance, &systemInfo, &systemId))) return 46;
    XrGraphicsRequirementsD3D11KHR graphicsRequirements{
        XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
    if (XR_FAILED(getGraphicsRequirements(instance, systemId, &graphicsRequirements)) ||
        graphicsRequirements.minFeatureLevel != D3D_FEATURE_LEVEL_11_0) return 61;

    XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};
    binding.device = device;
    XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO};
    sessionInfo.next = &binding;
    sessionInfo.systemId = systemId;
    XrSession session = XR_NULL_HANDLE;
    if (XR_FAILED(createSession(instance, &sessionInfo, &session))) return 47;
    XrSessionBeginInfo beginInfo{XR_TYPE_SESSION_BEGIN_INFO};
    beginInfo.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    if (XR_FAILED(beginSession(session, &beginInfo))) return 48;

    uint32_t formatCount = 0;
    if (XR_FAILED(enumerateFormats(session, 0, &formatCount, nullptr)) || formatCount != 2) return 49;
    XrSwapchainCreateInfo swapchainInfo{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    swapchainInfo.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT |
                               XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    swapchainInfo.format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swapchainInfo.sampleCount = 1;
    swapchainInfo.width = 256;
    swapchainInfo.height = 256;
    swapchainInfo.faceCount = 1;
    swapchainInfo.arraySize = 2;
    swapchainInfo.mipCount = 1;
    XrSwapchain swapchain = XR_NULL_HANDLE;
    if (XR_FAILED(createSwapchain(session, &swapchainInfo, &swapchain))) return 50;

    uint32_t imageCount = 0;
    if (XR_FAILED(enumerateImages(swapchain, 0, &imageCount, nullptr)) || imageCount != 3) return 51;
    std::vector<XrSwapchainImageD3D11KHR> images(imageCount);
    for (auto &image : images) image = {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR};
    if (XR_FAILED(enumerateImages(swapchain, imageCount, &imageCount,
        reinterpret_cast<XrSwapchainImageBaseHeader *>(images.data()))) ||
        !images[0].texture) return 52;
    D3D11_TEXTURE2D_DESC desc{};
    images[0].texture->GetDesc(&desc);
    if (desc.Width != 256 || desc.Height != 256 || desc.ArraySize != 2 ||
        desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM) return 53;

    XrSwapchainImageAcquireInfo acquireInfo{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    XrSwapchainImageWaitInfo waitInfo{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    waitInfo.timeout = XR_INFINITE_DURATION;
    XrSwapchainImageReleaseInfo releaseInfo{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    // Acquire the complete image ring before releasing anything. The runtime
    // must not hand the same image out twice while it is still acquired.
    uint32_t held[3] = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
    for (uint32_t i = 0; i < imageCount; ++i) {
        if (XR_FAILED(acquireImage(swapchain, &acquireInfo, &held[i])) ||
            held[i] >= imageCount) return 54;
        for (uint32_t j = 0; j < i; ++j)
            if (held[j] == held[i]) return 62;
    }
    uint32_t unavailable = UINT32_MAX;
    if (acquireImage(swapchain, &acquireInfo, &unavailable) != XR_ERROR_CALL_ORDER_INVALID)
        return 63;
    if (releaseImage(swapchain, &releaseInfo) != XR_ERROR_CALL_ORDER_INVALID)
        return 64;
    for (uint32_t i = 0; i < imageCount; ++i) {
        if (XR_FAILED(waitImage(swapchain, &waitInfo))) return 55;
        if (i == 0 && waitImage(swapchain, &waitInfo) != XR_ERROR_CALL_ORDER_INVALID)
            return 65;
        if (XR_FAILED(releaseImage(swapchain, &releaseInfo))) return 56;
    }

    // Exercise the OpenXR frame state machine independently of projection
    // presentation; the DXMT/iOS GPU bridge is covered by separate integration.
    XrFrameWaitInfo frameWaitInfo{XR_TYPE_FRAME_WAIT_INFO};
    XrFrameState frameState{XR_TYPE_FRAME_STATE};
    XrFrameBeginInfo frameBeginInfo{XR_TYPE_FRAME_BEGIN_INFO};
    XrFrameEndInfo frameEndInfo{XR_TYPE_FRAME_END_INFO};
    frameEndInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    if (XR_FAILED(waitFrame(session, &frameWaitInfo, &frameState)) ||
        frameState.shouldRender != XR_TRUE ||
        XR_FAILED(beginFrame(session, &frameBeginInfo))) return 66;
    frameEndInfo.displayTime = frameState.predictedDisplayTime;
    if (XR_FAILED(endFrame(session, &frameEndInfo))) return 67;

    for (int frame = 0; frame < 5; ++frame) {
        uint32_t index = UINT32_MAX;
        if (XR_FAILED(acquireImage(swapchain, &acquireInfo, &index)) || index >= imageCount)
            return 54;
        if (XR_FAILED(waitImage(swapchain, &waitInfo))) return 55;
        if (XR_FAILED(releaseImage(swapchain, &releaseInfo))) return 56;
    }

    // Submit a real two-view OpenXR projection layer. The test-only runtime
    // hooks replace only Metal object/event handles; packet publication,
    // validation, D3D11 image selection and the ACK wait are production code.
    XrReferenceSpaceCreateInfo spaceInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    spaceInfo.poseInReferenceSpace.orientation.w = 1.0f;
    XrSpace localSpace = XR_NULL_HANDLE;
    if (XR_FAILED(createReferenceSpace(session, &spaceInfo, &localSpace))) return 68;

    XrFrameWaitInfo projectionWait{XR_TYPE_FRAME_WAIT_INFO};
    XrFrameState projectionState{XR_TYPE_FRAME_STATE};
    XrFrameBeginInfo projectionBegin{XR_TYPE_FRAME_BEGIN_INFO};
    if (XR_FAILED(waitFrame(session, &projectionWait, &projectionState)) ||
        XR_FAILED(beginFrame(session, &projectionBegin))) return 69;

    std::array<XrCompositionLayerProjectionView, 2> projectionViews{{
        {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},
        {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}}};
    for (uint32_t eye = 0; eye < 2; ++eye) {
        projectionViews[eye].pose.orientation.w = 1.0f;
        projectionViews[eye].fov = {-0.7f, 0.7f, 0.7f, -0.7f};
        projectionViews[eye].subImage.swapchain = swapchain;
        projectionViews[eye].subImage.imageRect.offset = {0, 0};
        projectionViews[eye].subImage.imageRect.extent = {256, 256};
        projectionViews[eye].subImage.imageArrayIndex = eye;
    }
    XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    projection.space = localSpace;
    projection.viewCount = 2;
    projection.views = projectionViews.data();
    const XrCompositionLayerBaseHeader *layers[] = {
        reinterpret_cast<const XrCompositionLayerBaseHeader *>(&projection)};
    XrFrameEndInfo projectionEnd{XR_TYPE_FRAME_END_INFO};
    projectionEnd.displayTime = projectionState.predictedDisplayTime;
    projectionEnd.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    projectionEnd.layerCount = 1;
    projectionEnd.layers = layers;
    if (XR_FAILED(endFrame(session, &projectionEnd))) return 70;

    TestCompositorFrame packet{};
    {
        std::ifstream input(compositorPath, std::ios::binary);
        input.read(reinterpret_cast<char *>(&packet), sizeof(packet));
        if (!input || sizeof(packet) != 204) return 71;
    }
    if (packet.magic != 0x4D565246 || packet.version != 1 ||
        packet.sequence == 0 || (packet.sequence & 1u) != 0 ||
        packet.sequence != packet.sequenceEnd || packet.flags != 1 ||
        packet.displayTime != projectionState.predictedDisplayTime ||
        packet.blendMode != XR_ENVIRONMENT_BLEND_MODE_OPAQUE ||
        packet.viewCount != 2 || packet.sharedEventHandle != 1 ||
        packet.sharedEventValue != 1 ||
        packet.eyes[0].textureHandle == 0 || packet.eyes[1].textureHandle == 0 ||
        packet.eyes[0].arrayIndex != 0 || packet.eyes[1].arrayIndex != 1 ||
        packet.eyes[0].rectWidth != 256 || packet.eyes[1].rectHeight != 256)
        return 72;

    using AckWaitCountFn = uint32_t (*)();
    using AckWaitValueFn = uint64_t (*)();
    HMODULE runtimeModule = GetModuleHandleA("MadeiraOpenXRRuntime.dll");
    auto getAckWaitCount = runtimeModule ? reinterpret_cast<AckWaitCountFn>(
        GetProcAddress(runtimeModule, "MadeiraOpenXRTestGetAckWaitCount")) : nullptr;
    auto getAckWaitValue = runtimeModule ? reinterpret_cast<AckWaitValueFn>(
        GetProcAddress(runtimeModule, "MadeiraOpenXRTestGetAckWaitValue")) : nullptr;
    if (!getAckWaitCount || getAckWaitCount() != 1 || !getAckWaitValue ||
        getAckWaitValue() != packet.sequence)
        return 73;

    if (XR_FAILED(destroySpace(localSpace))) return 74;
    if (XR_FAILED(endSession(session))) return 57;
    if (XR_FAILED(destroySwapchain(swapchain))) return 58;
    if (XR_FAILED(destroySession(session))) return 59;
    if (XR_FAILED(destroyInstance(instance))) return 60;
    context->Release();
    device->Release();
    std::cout << "Madeira D3D11 graphics binding and swapchain lifecycle passed\n";
    return 0;
}
#endif

int main() {
    const auto trackingPath = std::filesystem::temp_directory_path() / "madeira-vr-smoke-frame.bin";
    TestTrackingFrame tracking{};
    tracking.magic = 0x4D565231;
    tracking.version = 1;
    tracking.sequence = 1;
    tracking.flags = 1;
    tracking.timestampNs = 123456789;
    tracking.position[0] = 0.2f;
    tracking.position[1] = 1.5f;
    tracking.position[2] = -0.3f;
    tracking.orientation[3] = 1.0f;
    tracking.leftButtons = 1u << 0;
    tracking.rightButtons = 1u << 1;
    tracking.leftTrigger = 0.75f;
    tracking.leftSqueeze = 0.2f;
    tracking.leftThumbX = 0.4f;
    tracking.leftThumbY = -0.3f;
    tracking.rightTrigger = 0.25f;
    tracking.rightSqueeze = 0.8f;
    tracking.rightThumbX = -0.5f;
    tracking.rightThumbY = 0.6f;
    {
        std::ofstream output(trackingPath, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char *>(&tracking), sizeof(tracking));
        if (!output || sizeof(tracking) != 92) return 1;
    }
#if defined(_WIN32)
    _putenv_s("MADEIRA_VR_TRACKING_FILE", trackingPath.string().c_str());
#else
    setenv("MADEIRA_VR_TRACKING_FILE", trackingPath.string().c_str(), 1);
#endif

    XrNegotiateLoaderInfo loader{};
    loader.structType = XR_LOADER_INTERFACE_STRUCT_LOADER_INFO;
    loader.structVersion = XR_LOADER_INFO_STRUCT_VERSION;
    loader.structSize = sizeof(loader);
    loader.minInterfaceVersion = 1;
    loader.maxInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION;
    loader.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
    loader.maxApiVersion = XR_MAKE_VERSION(1, 1, 0);

    XrNegotiateRuntimeRequest runtime{};
    runtime.structType = XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST;
    runtime.structVersion = XR_RUNTIME_INFO_STRUCT_VERSION;
    runtime.structSize = sizeof(runtime);
    if (XR_FAILED(xrNegotiateLoaderRuntimeInterface(&loader, &runtime)) ||
        runtime.runtimeInterfaceVersion != 1 || !runtime.getInstanceProcAddr) return 2;

    auto gipa = runtime.getInstanceProcAddr;
    auto enumerateExtensions = load<PFN_xrEnumerateInstanceExtensionProperties>(
        gipa, XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties");
    auto createInstance = load<PFN_xrCreateInstance>(gipa, XR_NULL_HANDLE, "xrCreateInstance");
    if (!enumerateExtensions || !createInstance) return 3;

    uint32_t extensionCount = 0;
    if (XR_FAILED(enumerateExtensions(nullptr, 0, &extensionCount, nullptr)) ||
        extensionCount != 1) return 4;

    const char *extensions[] = {XR_MND_HEADLESS_EXTENSION_NAME};
    XrInstanceCreateInfo createInfo{XR_TYPE_INSTANCE_CREATE_INFO};
    std::strncpy(createInfo.applicationInfo.applicationName, "Madeira OpenXR smoke",
                 XR_MAX_APPLICATION_NAME_SIZE - 1);
    createInfo.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 1, 0);
    createInfo.enabledExtensionCount = 1;
    createInfo.enabledExtensionNames = extensions;

    XrInstance instance = XR_NULL_HANDLE;
    if (XR_FAILED(createInstance(&createInfo, &instance)) || !instance) return 5;

    auto getInstanceProperties = load<PFN_xrGetInstanceProperties>(gipa, instance, "xrGetInstanceProperties");
    auto getSystem = load<PFN_xrGetSystem>(gipa, instance, "xrGetSystem");
    auto getSystemProperties = load<PFN_xrGetSystemProperties>(gipa, instance, "xrGetSystemProperties");
    auto createSession = load<PFN_xrCreateSession>(gipa, instance, "xrCreateSession");
    auto destroyInstance = load<PFN_xrDestroyInstance>(gipa, instance, "xrDestroyInstance");
    auto stringToPath = load<PFN_xrStringToPath>(gipa, instance, "xrStringToPath");
    auto createActionSet = load<PFN_xrCreateActionSet>(gipa, instance, "xrCreateActionSet");
    auto createAction = load<PFN_xrCreateAction>(gipa, instance, "xrCreateAction");
    auto suggestBindings = load<PFN_xrSuggestInteractionProfileBindings>(
        gipa, instance, "xrSuggestInteractionProfileBindings");
    if (!getInstanceProperties || !getSystem || !getSystemProperties || !createSession ||
        !destroyInstance || !stringToPath || !createActionSet || !createAction || !suggestBindings)
        return 6;

    XrInstanceProperties instanceProperties{XR_TYPE_INSTANCE_PROPERTIES};
    if (XR_FAILED(getInstanceProperties(instance, &instanceProperties)) ||
        std::strcmp(instanceProperties.runtimeName, "Madeira OpenXR Runtime") != 0) return 7;

    XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO};
    systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId systemId = XR_NULL_SYSTEM_ID;
    if (XR_FAILED(getSystem(instance, &systemInfo, &systemId)) || systemId == XR_NULL_SYSTEM_ID) return 8;

    XrSystemProperties systemProperties{XR_TYPE_SYSTEM_PROPERTIES};
    if (XR_FAILED(getSystemProperties(instance, systemId, &systemProperties)) ||
        systemProperties.trackingProperties.orientationTracking != XR_TRUE ||
        systemProperties.trackingProperties.positionTracking != XR_TRUE) return 9;

    XrPath profilePath = XR_NULL_PATH;
    XrPath leftHandPath = XR_NULL_PATH;
    XrPath leftButtonPath = XR_NULL_PATH;
    XrPath leftTriggerPath = XR_NULL_PATH;
    XrPath leftStickPath = XR_NULL_PATH;
    if (XR_FAILED(stringToPath(instance, "/interaction_profiles/oculus/touch_controller", &profilePath)) ||
        XR_FAILED(stringToPath(instance, "/user/hand/left", &leftHandPath)) ||
        XR_FAILED(stringToPath(instance, "/user/hand/left/input/a/click", &leftButtonPath)) ||
        XR_FAILED(stringToPath(instance, "/user/hand/left/input/trigger/value", &leftTriggerPath)) ||
        XR_FAILED(stringToPath(instance, "/user/hand/left/input/thumbstick", &leftStickPath))) return 10;

    XrActionSetCreateInfo setInfo{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::strncpy(setInfo.actionSetName, "gameplay", XR_MAX_ACTION_SET_NAME_SIZE - 1);
    std::strncpy(setInfo.localizedActionSetName, "Gameplay", XR_MAX_LOCALIZED_ACTION_SET_NAME_SIZE - 1);
    XrActionSet actionSet = XR_NULL_HANDLE;
    if (XR_FAILED(createActionSet(instance, &setInfo, &actionSet))) return 11;

    auto makeAction = [&](const char *name, XrActionType type, XrAction *out) {
        XrActionCreateInfo info{XR_TYPE_ACTION_CREATE_INFO};
        std::strncpy(info.actionName, name, XR_MAX_ACTION_NAME_SIZE - 1);
        std::strncpy(info.localizedActionName, name, XR_MAX_LOCALIZED_ACTION_NAME_SIZE - 1);
        info.actionType = type;
        info.countSubactionPaths = 1;
        info.subactionPaths = &leftHandPath;
        return createAction(actionSet, &info, out);
    };

    XrAction primaryAction = XR_NULL_HANDLE;
    XrAction triggerAction = XR_NULL_HANDLE;
    XrAction stickAction = XR_NULL_HANDLE;
    if (XR_FAILED(makeAction("primary_click", XR_ACTION_TYPE_BOOLEAN_INPUT, &primaryAction)) ||
        XR_FAILED(makeAction("trigger_value", XR_ACTION_TYPE_FLOAT_INPUT, &triggerAction)) ||
        XR_FAILED(makeAction("thumbstick", XR_ACTION_TYPE_VECTOR2F_INPUT, &stickAction))) return 12;

    XrActionSuggestedBinding suggestedBindings[] = {
        {primaryAction, leftButtonPath},
        {triggerAction, leftTriggerPath},
        {stickAction, leftStickPath}
    };
    XrInteractionProfileSuggestedBinding suggested{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    suggested.interactionProfile = profilePath;
    suggested.countSuggestedBindings = 3;
    suggested.suggestedBindings = suggestedBindings;
    if (XR_FAILED(suggestBindings(instance, &suggested))) return 13;

    XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO};
    sessionInfo.systemId = systemId;
    XrSession session = XR_NULL_HANDLE;
    if (XR_FAILED(createSession(instance, &sessionInfo, &session)) || !session) return 14;

    auto destroySession = load<PFN_xrDestroySession>(gipa, instance, "xrDestroySession");
    auto beginSession = load<PFN_xrBeginSession>(gipa, instance, "xrBeginSession");
    auto endSession = load<PFN_xrEndSession>(gipa, instance, "xrEndSession");
    auto attachSets = load<PFN_xrAttachSessionActionSets>(gipa, instance, "xrAttachSessionActionSets");
    auto syncActions = load<PFN_xrSyncActions>(gipa, instance, "xrSyncActions");
    auto getBoolean = load<PFN_xrGetActionStateBoolean>(gipa, instance, "xrGetActionStateBoolean");
    auto getFloat = load<PFN_xrGetActionStateFloat>(gipa, instance, "xrGetActionStateFloat");
    auto getVector = load<PFN_xrGetActionStateVector2f>(gipa, instance, "xrGetActionStateVector2f");
    auto createReferenceSpace = load<PFN_xrCreateReferenceSpace>(gipa, instance, "xrCreateReferenceSpace");
    auto destroySpace = load<PFN_xrDestroySpace>(gipa, instance, "xrDestroySpace");
    auto waitFrame = load<PFN_xrWaitFrame>(gipa, instance, "xrWaitFrame");
    auto beginFrame = load<PFN_xrBeginFrame>(gipa, instance, "xrBeginFrame");
    auto endFrame = load<PFN_xrEndFrame>(gipa, instance, "xrEndFrame");
    auto locateViews = load<PFN_xrLocateViews>(gipa, instance, "xrLocateViews");
    auto destroyAction = load<PFN_xrDestroyAction>(gipa, instance, "xrDestroyAction");
    auto destroyActionSet = load<PFN_xrDestroyActionSet>(gipa, instance, "xrDestroyActionSet");
    if (!destroySession || !beginSession || !endSession || !attachSets || !syncActions ||
        !getBoolean || !getFloat || !getVector || !createReferenceSpace || !destroySpace ||
        !waitFrame || !beginFrame || !endFrame || !locateViews || !destroyAction || !destroyActionSet)
        return 15;

    XrSessionActionSetsAttachInfo attachInfo{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attachInfo.countActionSets = 1;
    attachInfo.actionSets = &actionSet;
    if (XR_FAILED(attachSets(session, &attachInfo))) return 16;

    XrReferenceSpaceCreateInfo spaceInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    spaceInfo.poseInReferenceSpace.orientation.w = 1;
    XrSpace localSpace = XR_NULL_HANDLE;
    if (XR_FAILED(createReferenceSpace(session, &spaceInfo, &localSpace))) return 17;

    XrSessionBeginInfo beginInfo{XR_TYPE_SESSION_BEGIN_INFO};
    beginInfo.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    if (XR_FAILED(beginSession(session, &beginInfo))) return 18;

    XrFrameWaitInfo waitInfo{XR_TYPE_FRAME_WAIT_INFO};
    XrFrameState frameState{XR_TYPE_FRAME_STATE};
    if (XR_FAILED(waitFrame(session, &waitInfo, &frameState)) || frameState.shouldRender != XR_FALSE)
        return 19;

    XrViewLocateInfo locateInfo{XR_TYPE_VIEW_LOCATE_INFO};
    locateInfo.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    locateInfo.displayTime = frameState.predictedDisplayTime;
    locateInfo.space = localSpace;
    XrViewState viewState{XR_TYPE_VIEW_STATE};
    XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    uint32_t viewCount = 0;
    if (XR_FAILED(locateViews(session, &locateInfo, &viewState, 2, &viewCount, views)) ||
        viewCount != 2 ||
        (viewState.viewStateFlags & XR_VIEW_STATE_POSITION_TRACKED_BIT) == 0 ||
        views[0].pose.position.y < 1.49f || views[0].pose.position.y > 1.51f)
        return 20;

    XrFrameBeginInfo frameBegin{XR_TYPE_FRAME_BEGIN_INFO};
    XrFrameEndInfo frameEnd{XR_TYPE_FRAME_END_INFO};
    frameEnd.displayTime = frameState.predictedDisplayTime;
    frameEnd.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    if (XR_FAILED(beginFrame(session, &frameBegin)) || XR_FAILED(endFrame(session, &frameEnd)))
        return 21;

    XrActionsSyncInfo syncInfo{XR_TYPE_ACTIONS_SYNC_INFO};
    if (XR_FAILED(syncActions(session, &syncInfo))) return 22;

    XrActionStateGetInfo getInfo{XR_TYPE_ACTION_STATE_GET_INFO};
    getInfo.subactionPath = leftHandPath;
    getInfo.action = primaryAction;
    XrActionStateBoolean buttonState{XR_TYPE_ACTION_STATE_BOOLEAN};
    if (XR_FAILED(getBoolean(session, &getInfo, &buttonState)) ||
        buttonState.isActive != XR_TRUE || buttonState.currentState != XR_TRUE) return 23;

    getInfo.action = triggerAction;
    XrActionStateFloat triggerState{XR_TYPE_ACTION_STATE_FLOAT};
    if (XR_FAILED(getFloat(session, &getInfo, &triggerState)) ||
        triggerState.isActive != XR_TRUE || triggerState.currentState < 0.74f ||
        triggerState.currentState > 0.76f) return 24;

    getInfo.action = stickAction;
    XrActionStateVector2f stickState{XR_TYPE_ACTION_STATE_VECTOR2F};
    if (XR_FAILED(getVector(session, &getInfo, &stickState)) ||
        stickState.isActive != XR_TRUE || stickState.currentState.x < 0.39f ||
        stickState.currentState.x > 0.41f || stickState.currentState.y > -0.29f ||
        stickState.currentState.y < -0.31f) return 25;

    if (XR_FAILED(endSession(session))) return 26;
    if (XR_FAILED(destroySpace(localSpace))) return 27;
    if (XR_FAILED(destroySession(session))) return 28;
    if (XR_FAILED(destroyAction(primaryAction)) ||
        XR_FAILED(destroyAction(triggerAction)) ||
        XR_FAILED(destroyAction(stickAction))) return 29;
    if (XR_FAILED(destroyActionSet(actionSet))) return 30;
    if (XR_FAILED(destroyInstance(instance))) return 31;

    std::error_code error;
    std::filesystem::remove(trackingPath, error);
    std::cout << "Madeira OpenXR loader, tracked stereo views, actions and session loop passed\n";
#if defined(_WIN32)
    const int d3d11Result = runD3D11SwapchainSmoke();
    if (d3d11Result != 0)
        std::cerr << "Madeira D3D11 swapchain smoke failed at checkpoint "
                  << d3d11Result << '\\n';
    return d3d11Result;
#else
    return 0;
#endif
}
