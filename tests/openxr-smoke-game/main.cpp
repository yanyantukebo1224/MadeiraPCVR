#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {
FILE *gLog = nullptr;

void logLine(const char *format, ...) {
    char line[1024]{};
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    OutputDebugStringA(line);
    OutputDebugStringA("\n");
    if (gLog) {
        fprintf(gLog, "%s\n", line);
        fflush(gLog);
    }
}

template <typename T>
bool loadFunction(PFN_xrGetInstanceProcAddr gipa, XrInstance instance,
                  const char *name, T *function) {
    PFN_xrVoidFunction raw = nullptr;
    const XrResult result = gipa(instance, name, &raw);
    if (XR_FAILED(result) || !raw) {
        logLine("OpenXR function unavailable: %s (result=%d)", name, result);
        return false;
    }
    *function = reinterpret_cast<T>(raw);
    return true;
}

#define LOAD_XR(name) \
    do { \
        if (!loadFunction(gipa, instance, "xr" #name, &xr##name)) \
            return 20; \
    } while (0)

bool waitForReady(PFN_xrPollEvent pollEvent, PFN_xrBeginSession beginSession,
                  XrInstance instance, XrSession session) {
    for (int attempt = 0; attempt < 300; ++attempt) {
        XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
        while (pollEvent(instance, &event) == XR_SUCCESS) {
            if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                const auto *changed =
                    reinterpret_cast<const XrEventDataSessionStateChanged *>(&event);
                if (changed->session == session &&
                    changed->state == XR_SESSION_STATE_READY) {
                    XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO};
                    begin.primaryViewConfigurationType =
                        XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                    const XrResult result = beginSession(session, &begin);
                    logLine("xrBeginSession: %d", result);
                    return XR_SUCCEEDED(result);
                }
            }
            event = {XR_TYPE_EVENT_DATA_BUFFER};
        }
        Sleep(10);
    }
    logLine("Timed out waiting for XR_SESSION_STATE_READY");
    return false;
}

void releaseViews(std::vector<std::array<ID3D11RenderTargetView *, 2>> &views) {
    for (auto &pair : views) {
        for (auto *view : pair) {
            if (view) view->Release();
        }
    }
}
} // namespace

int main() {
    gLog = fopen("C:\\madeira-openxr-probe.log", "w");
    logLine("Madeira OpenXR D3D11 stereo probe starting");

    HMODULE loader = LoadLibraryW(L"openxr_loader.dll");
    if (!loader) {
        logLine("LoadLibrary(openxr_loader.dll) failed: %lu", GetLastError());
        return 1;
    }
    auto gipa = reinterpret_cast<PFN_xrGetInstanceProcAddr>(
        GetProcAddress(loader, "xrGetInstanceProcAddr"));
    if (!gipa) {
        logLine("xrGetInstanceProcAddr export missing");
        FreeLibrary(loader);
        return 2;
    }

    PFN_xrEnumerateInstanceExtensionProperties xrEnumerateInstanceExtensionProperties{};
    PFN_xrCreateInstance xrCreateInstance{};
    if (!loadFunction(gipa, XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties",
                      &xrEnumerateInstanceExtensionProperties) ||
        !loadFunction(gipa, XR_NULL_HANDLE, "xrCreateInstance", &xrCreateInstance)) {
        FreeLibrary(loader);
        return 3;
    }

    uint32_t extensionCount = 0;
    XrResult result = xrEnumerateInstanceExtensionProperties(
        nullptr, 0, &extensionCount, nullptr);
    if (XR_FAILED(result)) {
        logLine("xrEnumerateInstanceExtensionProperties failed: %d", result);
        FreeLibrary(loader);
        return 4;
    }
    std::vector<XrExtensionProperties> extensions(extensionCount);
    for (auto &extension : extensions) extension.type = XR_TYPE_EXTENSION_PROPERTIES;
    result = xrEnumerateInstanceExtensionProperties(
        nullptr, extensionCount, &extensionCount, extensions.data());
    if (XR_FAILED(result)) {
        logLine("OpenXR extension enumeration failed: %d", result);
        FreeLibrary(loader);
        return 5;
    }
    bool hasD3D11 = false;
    for (const auto &extension : extensions) {
        if (strcmp(extension.extensionName, XR_KHR_D3D11_ENABLE_EXTENSION_NAME) == 0)
            hasD3D11 = true;
    }
    if (!hasD3D11) {
        logLine("Runtime does not advertise XR_KHR_D3D11_enable");
        FreeLibrary(loader);
        return 6;
    }

    const char *enabledExtensions[] = {XR_KHR_D3D11_ENABLE_EXTENSION_NAME};
    XrInstanceCreateInfo instanceInfo{XR_TYPE_INSTANCE_CREATE_INFO};
    strncpy(instanceInfo.applicationInfo.applicationName,
            "Madeira OpenXR D3D11 Probe", XR_MAX_APPLICATION_NAME_SIZE - 1);
    strncpy(instanceInfo.applicationInfo.engineName,
            "Madeira", XR_MAX_ENGINE_NAME_SIZE - 1);
    instanceInfo.applicationInfo.applicationVersion = 1;
    instanceInfo.applicationInfo.engineVersion = 1;
    instanceInfo.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 1, 0);
    instanceInfo.enabledExtensionCount = 1;
    instanceInfo.enabledExtensionNames = enabledExtensions;

    XrInstance instance = XR_NULL_HANDLE;
    result = xrCreateInstance(&instanceInfo, &instance);
    if (XR_FAILED(result)) {
        logLine("xrCreateInstance failed: %d", result);
        FreeLibrary(loader);
        return 7;
    }

    PFN_xrDestroyInstance xrDestroyInstance{};
    PFN_xrGetSystem xrGetSystem{};
    PFN_xrGetD3D11GraphicsRequirementsKHR xrGetD3D11GraphicsRequirements{};
    PFN_xrCreateSession xrCreateSession{};
    PFN_xrDestroySession xrDestroySession{};
    PFN_xrBeginSession xrBeginSession{};
    PFN_xrEndSession xrEndSession{};
    PFN_xrRequestExitSession xrRequestExitSession{};
    PFN_xrPollEvent xrPollEvent{};
    PFN_xrEnumerateViewConfigurationViews xrEnumerateViewConfigurationViews{};
    PFN_xrCreateReferenceSpace xrCreateReferenceSpace{};
    PFN_xrDestroySpace xrDestroySpace{};
    PFN_xrEnumerateSwapchainFormats xrEnumerateSwapchainFormats{};
    PFN_xrCreateSwapchain xrCreateSwapchain{};
    PFN_xrDestroySwapchain xrDestroySwapchain{};
    PFN_xrEnumerateSwapchainImages xrEnumerateSwapchainImages{};
    PFN_xrAcquireSwapchainImage xrAcquireSwapchainImage{};
    PFN_xrWaitSwapchainImage xrWaitSwapchainImage{};
    PFN_xrReleaseSwapchainImage xrReleaseSwapchainImage{};
    PFN_xrWaitFrame xrWaitFrame{};
    PFN_xrBeginFrame xrBeginFrame{};
    PFN_xrLocateViews xrLocateViews{};
    PFN_xrEndFrame xrEndFrame{};
    if (!loadFunction(gipa, instance, "xrDestroyInstance", &xrDestroyInstance) ||
        !loadFunction(gipa, instance, "xrGetSystem", &xrGetSystem) ||
        !loadFunction(gipa, instance, "xrGetD3D11GraphicsRequirementsKHR",
                      &xrGetD3D11GraphicsRequirements)) {
        xrDestroyInstance(instance);
        FreeLibrary(loader);
        return 8;
    }

    XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO};
    systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId systemId = XR_NULL_SYSTEM_ID;
    result = xrGetSystem(instance, &systemInfo, &systemId);
    if (XR_FAILED(result)) {
        logLine("xrGetSystem failed: %d", result);
        xrDestroyInstance(instance);
        FreeLibrary(loader);
        return 9;
    }

    XrGraphicsRequirementsD3D11KHR requirements{
        XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
    result = xrGetD3D11GraphicsRequirements(instance, systemId, &requirements);
    if (XR_FAILED(result)) {
        logLine("xrGetD3D11GraphicsRequirementsKHR failed: %d", result);
        xrDestroyInstance(instance);
        FreeLibrary(loader);
        return 10;
    }

    IDXGIFactory1 *factory = nullptr;
    IDXGIAdapter1 *adapter = nullptr;
    ID3D11Device *device = nullptr;
    ID3D11DeviceContext *context = nullptr;
    D3D_FEATURE_LEVEL featureLevel{};
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1),
                                  reinterpret_cast<void **>(&factory))) ||
        !factory || FAILED(factory->EnumAdapters1(0, &adapter)) || !adapter) {
        logLine("DXGI adapter enumeration failed");
        if (factory) factory->Release();
        xrDestroyInstance(instance);
        FreeLibrary(loader);
        return 11;
    }
    factory->Release();

    DXGI_ADAPTER_DESC1 adapterDesc{};
    adapter->GetDesc1(&adapterDesc);
    if (adapterDesc.AdapterLuid.HighPart != requirements.adapterLuid.HighPart ||
        adapterDesc.AdapterLuid.LowPart != requirements.adapterLuid.LowPart) {
        logLine("DXGI adapter LUID does not match the OpenXR runtime requirement");
        adapter->Release();
        xrDestroyInstance(instance);
        FreeLibrary(loader);
        return 12;
    }

    const D3D_FEATURE_LEVEL requestedLevels[] = {D3D_FEATURE_LEVEL_11_0};
    const HRESULT deviceResult = D3D11CreateDevice(
        adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, requestedLevels, 1,
        D3D11_SDK_VERSION, &device, &featureLevel, &context);
    adapter->Release();
    if (FAILED(deviceResult) || !device || !context ||
        featureLevel < requirements.minFeatureLevel) {
        logLine("D3D11CreateDevice failed or feature level too low: 0x%08lx", deviceResult);
        if (context) context->Release();
        if (device) device->Release();
        xrDestroyInstance(instance);
        FreeLibrary(loader);
        return 13;
    }

    LOAD_XR(CreateSession);
    LOAD_XR(DestroySession);
    LOAD_XR(BeginSession);
    LOAD_XR(EndSession);
    LOAD_XR(RequestExitSession);
    LOAD_XR(PollEvent);
    LOAD_XR(EnumerateViewConfigurationViews);
    LOAD_XR(CreateReferenceSpace);
    LOAD_XR(DestroySpace);
    LOAD_XR(EnumerateSwapchainFormats);
    LOAD_XR(CreateSwapchain);
    LOAD_XR(DestroySwapchain);
    LOAD_XR(EnumerateSwapchainImages);
    LOAD_XR(AcquireSwapchainImage);
    LOAD_XR(WaitSwapchainImage);
    LOAD_XR(ReleaseSwapchainImage);
    LOAD_XR(WaitFrame);
    LOAD_XR(BeginFrame);
    LOAD_XR(LocateViews);
    LOAD_XR(EndFrame);

    XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};
    binding.device = device;
    XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO};
    sessionInfo.next = &binding;
    sessionInfo.systemId = systemId;
    XrSession session = XR_NULL_HANDLE;
    result = xrCreateSession(instance, &sessionInfo, &session);
    if (XR_FAILED(result)) {
        logLine("xrCreateSession failed: %d", result);
        context->Release(); device->Release(); xrDestroyInstance(instance);
        FreeLibrary(loader);
        return 14;
    }

    if (!waitForReady(xrPollEvent, xrBeginSession, instance, session)) {
        xrDestroySession(session);
        context->Release(); device->Release(); xrDestroyInstance(instance);
        FreeLibrary(loader);
        return 15;
    }

    XrReferenceSpaceCreateInfo spaceInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    spaceInfo.poseInReferenceSpace.orientation.w = 1.0f;
    XrSpace localSpace = XR_NULL_HANDLE;
    result = xrCreateReferenceSpace(session, &spaceInfo, &localSpace);
    if (XR_FAILED(result)) {
        logLine("xrCreateReferenceSpace failed: %d", result);
        xrEndSession(session);
        xrDestroySession(session);
        context->Release(); device->Release(); xrDestroyInstance(instance);
        FreeLibrary(loader);
        return 16;
    }

    uint32_t viewCount = 0;
    result = xrEnumerateViewConfigurationViews(instance, systemId,
        XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &viewCount, nullptr);
    if (XR_FAILED(result) || viewCount != 2) {
        logLine("Expected two stereo views, got %u (result=%d)", viewCount, result);
        xrDestroySpace(localSpace); xrEndSession(session); xrDestroySession(session);
        context->Release(); device->Release(); xrDestroyInstance(instance);
        FreeLibrary(loader);
        return 17;
    }
    std::array<XrViewConfigurationView, 2> configViews{{
        {XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}}};
    result = xrEnumerateViewConfigurationViews(instance, systemId,
        XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &viewCount, configViews.data());
    if (XR_FAILED(result)) {
        logLine("xrEnumerateViewConfigurationViews failed: %d", result);
        xrDestroySpace(localSpace); xrEndSession(session); xrDestroySession(session);
        context->Release(); device->Release(); xrDestroyInstance(instance);
        FreeLibrary(loader);
        return 18;
    }

    const uint32_t width = (std::min)(configViews[0].recommendedImageRectWidth,
                                      configViews[1].recommendedImageRectWidth);
    const uint32_t height = (std::min)(configViews[0].recommendedImageRectHeight,
                                       configViews[1].recommendedImageRectHeight);
    uint32_t formatCount = 0;
    result = xrEnumerateSwapchainFormats(session, 0, &formatCount, nullptr);
    if (XR_FAILED(result) || formatCount == 0) {
        logLine("xrEnumerateSwapchainFormats failed: %d", result);
        xrDestroySpace(localSpace); xrEndSession(session); xrDestroySession(session);
        context->Release(); device->Release(); xrDestroyInstance(instance);
        FreeLibrary(loader);
        return 19;
    }
    std::vector<int64_t> formats(formatCount);
    result = xrEnumerateSwapchainFormats(session, formatCount, &formatCount, formats.data());
    if (XR_FAILED(result)) {
        logLine("Swapchain format query failed: %d", result);
        xrDestroySpace(localSpace); xrEndSession(session); xrDestroySession(session);
        context->Release(); device->Release(); xrDestroyInstance(instance);
        FreeLibrary(loader);
        return 21;
    }
    int64_t selectedFormat = 0;
    for (int64_t format : formats) {
        if (format == DXGI_FORMAT_R8G8B8A8_UNORM ||
            format == DXGI_FORMAT_B8G8R8A8_UNORM) {
            selectedFormat = format;
            break;
        }
    }
    if (!selectedFormat) {
        logLine("Runtime offered no supported RGBA8/BGRA8 swapchain format");
        xrDestroySpace(localSpace); xrEndSession(session); xrDestroySession(session);
        context->Release(); device->Release(); xrDestroyInstance(instance);
        FreeLibrary(loader);
        return 22;
    }

    XrSwapchainCreateInfo swapchainInfo{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    swapchainInfo.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT |
                               XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    swapchainInfo.format = selectedFormat;
    swapchainInfo.sampleCount = 1;
    swapchainInfo.width = width;
    swapchainInfo.height = height;
    swapchainInfo.faceCount = 1;
    swapchainInfo.arraySize = 2;
    swapchainInfo.mipCount = 1;
    XrSwapchain swapchain = XR_NULL_HANDLE;
    result = xrCreateSwapchain(session, &swapchainInfo, &swapchain);
    if (XR_FAILED(result)) {
        logLine("xrCreateSwapchain failed: %d", result);
        xrDestroySpace(localSpace); xrEndSession(session); xrDestroySession(session);
        context->Release(); device->Release(); xrDestroyInstance(instance);
        FreeLibrary(loader);
        return 23;
    }

    uint32_t imageCount = 0;
    result = xrEnumerateSwapchainImages(swapchain, 0, &imageCount, nullptr);
    if (XR_FAILED(result) || imageCount < 2) {
        logLine("Swapchain image enumeration failed: count=%u result=%d", imageCount, result);
        xrDestroySwapchain(swapchain); xrDestroySpace(localSpace);
        xrEndSession(session); xrDestroySession(session);
        context->Release(); device->Release(); xrDestroyInstance(instance);
        FreeLibrary(loader);
        return 24;
    }
    std::vector<XrSwapchainImageD3D11KHR> images(imageCount);
    for (auto &image : images) image = {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR};
    result = xrEnumerateSwapchainImages(swapchain, imageCount, &imageCount,
        reinterpret_cast<XrSwapchainImageBaseHeader *>(images.data()));
    if (XR_FAILED(result)) {
        logLine("D3D11 swapchain image query failed: %d", result);
        xrDestroySwapchain(swapchain); xrDestroySpace(localSpace);
        xrEndSession(session); xrDestroySession(session);
        context->Release(); device->Release(); xrDestroyInstance(instance);
        FreeLibrary(loader);
        return 25;
    }

    std::vector<std::array<ID3D11RenderTargetView *, 2>> renderTargets(
        imageCount, std::array<ID3D11RenderTargetView *, 2>{nullptr, nullptr});
    for (uint32_t imageIndex = 0; imageIndex < imageCount; ++imageIndex) {
        for (uint32_t eye = 0; eye < 2; ++eye) {
            D3D11_RENDER_TARGET_VIEW_DESC viewDesc{};
            viewDesc.Format = static_cast<DXGI_FORMAT>(selectedFormat);
            viewDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
            viewDesc.Texture2DArray.MipSlice = 0;
            viewDesc.Texture2DArray.FirstArraySlice = eye;
            viewDesc.Texture2DArray.ArraySize = 1;
            const HRESULT viewResult = device->CreateRenderTargetView(
                images[imageIndex].texture, &viewDesc,
                &renderTargets[imageIndex][eye]);
            if (FAILED(viewResult)) {
                logLine("CreateRenderTargetView failed: 0x%08lx", viewResult);
                releaseViews(renderTargets);
                xrDestroySwapchain(swapchain); xrDestroySpace(localSpace);
                xrEndSession(session); xrDestroySession(session);
                context->Release(); device->Release(); xrDestroyInstance(instance);
                FreeLibrary(loader);
                return 26;
            }
        }
    }

    logLine("OpenXR probe ready: %ux%u, %u swapchain images, format=0x%llx",
            width, height, imageCount, static_cast<unsigned long long>(selectedFormat));

    uint64_t frameNumber = 0;
    for (; frameNumber < 1800; ++frameNumber) {
        XrFrameWaitInfo waitInfo{XR_TYPE_FRAME_WAIT_INFO};
        XrFrameState frameState{XR_TYPE_FRAME_STATE};
        result = xrWaitFrame(session, &waitInfo, &frameState);
        if (XR_FAILED(result)) {
            logLine("xrWaitFrame failed: %d", result);
            break;
        }
        XrFrameBeginInfo beginInfo{XR_TYPE_FRAME_BEGIN_INFO};
        result = xrBeginFrame(session, &beginInfo);
        if (XR_FAILED(result)) {
            logLine("xrBeginFrame failed: %d", result);
            break;
        }

        if (!frameState.shouldRender) {
            XrFrameEndInfo endInfo{XR_TYPE_FRAME_END_INFO};
            endInfo.displayTime = frameState.predictedDisplayTime;
            endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
            xrEndFrame(session, &endInfo);
            continue;
        }

        XrViewState viewState{XR_TYPE_VIEW_STATE};
        XrViewLocateInfo locateInfo{XR_TYPE_VIEW_LOCATE_INFO};
        locateInfo.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        locateInfo.displayTime = frameState.predictedDisplayTime;
        locateInfo.space = localSpace;
        std::array<XrView, 2> locatedViews{{
            {XR_TYPE_VIEW}, {XR_TYPE_VIEW}}};
        uint32_t locatedCount = 0;
        result = xrLocateViews(session, &locateInfo, &viewState, 2,
                               &locatedCount, locatedViews.data());
        if (XR_FAILED(result) || locatedCount != 2) {
            logLine("xrLocateViews failed: count=%u result=%d", locatedCount, result);
            XrFrameEndInfo endInfo{XR_TYPE_FRAME_END_INFO};
            endInfo.displayTime = frameState.predictedDisplayTime;
            endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
            xrEndFrame(session, &endInfo);
            break;
        }

        XrSwapchainImageAcquireInfo acquireInfo{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        uint32_t imageIndex = 0;
        result = xrAcquireSwapchainImage(swapchain, &acquireInfo, &imageIndex);
        if (XR_FAILED(result) || imageIndex >= renderTargets.size()) {
            logLine("xrAcquireSwapchainImage failed: %d", result);
            XrFrameEndInfo endInfo{XR_TYPE_FRAME_END_INFO};
            endInfo.displayTime = frameState.predictedDisplayTime;
            endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
            xrEndFrame(session, &endInfo);
            break;
        }
        XrSwapchainImageWaitInfo imageWait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        imageWait.timeout = XR_INFINITE_DURATION;
        result = xrWaitSwapchainImage(swapchain, &imageWait);
        if (XR_FAILED(result)) {
            logLine("xrWaitSwapchainImage failed: %d", result);
            XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
            xrReleaseSwapchainImage(swapchain, &release);
            XrFrameEndInfo endInfo{XR_TYPE_FRAME_END_INFO};
            endInfo.displayTime = frameState.predictedDisplayTime;
            endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
            xrEndFrame(session, &endInfo);
            break;
        }

        const float phase = static_cast<float>(frameNumber) * 0.035f;
        const float leftColor[4] = {
            0.04f, 0.18f + 0.18f * std::sin(phase), 0.82f, 1.0f};
        const float rightColor[4] = {
            0.82f, 0.12f + 0.18f * std::cos(phase), 0.035f, 1.0f};
        context->ClearRenderTargetView(renderTargets[imageIndex][0], leftColor);
        context->ClearRenderTargetView(renderTargets[imageIndex][1], rightColor);

        XrSwapchainImageReleaseInfo releaseInfo{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        result = xrReleaseSwapchainImage(swapchain, &releaseInfo);
        if (XR_FAILED(result)) {
            logLine("xrReleaseSwapchainImage failed: %d", result);
            XrFrameEndInfo endInfo{XR_TYPE_FRAME_END_INFO};
            endInfo.displayTime = frameState.predictedDisplayTime;
            endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
            xrEndFrame(session, &endInfo);
            break;
        }

        std::array<XrCompositionLayerProjectionView, 2> projectionViews{{
            {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},
            {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}}};
        for (uint32_t eye = 0; eye < 2; ++eye) {
            projectionViews[eye].pose = locatedViews[eye].pose;
            projectionViews[eye].fov = locatedViews[eye].fov;
            projectionViews[eye].subImage.swapchain = swapchain;
            projectionViews[eye].subImage.imageRect.offset = {0, 0};
            projectionViews[eye].subImage.imageRect.extent = {
                static_cast<int32_t>(width), static_cast<int32_t>(height)};
            projectionViews[eye].subImage.imageArrayIndex = eye;
        }
        XrCompositionLayerProjection projectionLayer{
            XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        projectionLayer.space = localSpace;
        projectionLayer.viewCount = 2;
        projectionLayer.views = projectionViews.data();
        const XrCompositionLayerBaseHeader *layers[] = {
            reinterpret_cast<const XrCompositionLayerBaseHeader *>(&projectionLayer)};
        XrFrameEndInfo endInfo{XR_TYPE_FRAME_END_INFO};
        endInfo.displayTime = frameState.predictedDisplayTime;
        endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        endInfo.layerCount = 1;
        endInfo.layers = layers;
        result = xrEndFrame(session, &endInfo);
        if (XR_FAILED(result)) {
            logLine("xrEndFrame failed: %d", result);
            break;
        }
        if ((frameNumber % 60) == 0)
            logLine("OpenXR compositor frame %llu",
                    static_cast<unsigned long long>(frameNumber));
    }

    logLine("OpenXR probe finished after %llu frames",
            static_cast<unsigned long long>(frameNumber));
    xrRequestExitSession(session);
    for (int attempt = 0; attempt < 100; ++attempt) {
        XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
        bool stopping = false;
        while (xrPollEvent(instance, &event) == XR_SUCCESS) {
            if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                const auto *changed =
                    reinterpret_cast<const XrEventDataSessionStateChanged *>(&event);
                if (changed->session == session &&
                    changed->state == XR_SESSION_STATE_STOPPING)
                    stopping = true;
            }
            event = {XR_TYPE_EVENT_DATA_BUFFER};
        }
        if (stopping) break;
        Sleep(10);
    }
    xrEndSession(session);
    releaseViews(renderTargets);
    xrDestroySwapchain(swapchain);
    xrDestroySpace(localSpace);
    xrDestroySession(session);
    context->Release();
    device->Release();
    xrDestroyInstance(instance);
    FreeLibrary(loader);
    logLine("Madeira OpenXR D3D11 stereo probe complete");
    if (gLog) fclose(gLog);
    return 0;
}
