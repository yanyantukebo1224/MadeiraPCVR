#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>

#include <cstring>
#include <iostream>

extern "C" XrResult XRAPI_CALL xrNegotiateLoaderRuntimeInterface(
    const XrNegotiateLoaderInfo *, XrNegotiateRuntimeRequest *);

template <typename T>
T load(PFN_xrGetInstanceProcAddr gipa, XrInstance instance, const char *name) {
    PFN_xrVoidFunction function = nullptr;
    if (XR_FAILED(gipa(instance, name, &function)) || !function) return nullptr;
    return reinterpret_cast<T>(function);
}

int main() {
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
        runtime.runtimeInterfaceVersion != 1 || !runtime.getInstanceProcAddr) {
        std::cerr << "loader/runtime negotiation failed\n";
        return 1;
    }

    auto enumerateExtensions = load<PFN_xrEnumerateInstanceExtensionProperties>(
        runtime.getInstanceProcAddr, XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties");
    auto createInstance = load<PFN_xrCreateInstance>(
        runtime.getInstanceProcAddr, XR_NULL_HANDLE, "xrCreateInstance");
    if (!enumerateExtensions || !createInstance) return 2;

    uint32_t extensionCount = 0;
    if (XR_FAILED(enumerateExtensions(nullptr, 0, &extensionCount, nullptr)) ||
        extensionCount != 1) return 3;

    const char *extensions[] = {XR_MND_headless_EXTENSION_NAME};
    XrInstanceCreateInfo createInfo{XR_TYPE_INSTANCE_CREATE_INFO};
    std::strncpy(createInfo.applicationInfo.applicationName, "Madeira OpenXR smoke",
                 XR_MAX_APPLICATION_NAME_SIZE - 1);
    createInfo.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 34);
    createInfo.enabledExtensionCount = 1;
    createInfo.enabledExtensionNames = extensions;

    XrInstance instance = XR_NULL_HANDLE;
    if (XR_FAILED(createInstance(&createInfo, &instance)) || !instance) return 4;

    auto getSystem = load<PFN_xrGetSystem>(runtime.getInstanceProcAddr, instance, "xrGetSystem");
    auto createSession = load<PFN_xrCreateSession>(runtime.getInstanceProcAddr, instance, "xrCreateSession");
    auto destroyInstance = load<PFN_xrDestroyInstance>(runtime.getInstanceProcAddr, instance, "xrDestroyInstance");
    if (!getSystem || !createSession || !destroyInstance) return 5;

    XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO};
    systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId systemId = XR_NULL_SYSTEM_ID;
    if (XR_FAILED(getSystem(instance, &systemInfo, &systemId)) || systemId == XR_NULL_SYSTEM_ID) return 6;

    XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO};
    sessionInfo.systemId = systemId;
    XrSession session = XR_NULL_HANDLE;
    if (XR_FAILED(createSession(instance, &sessionInfo, &session)) || !session) return 7;

    auto destroySession = load<PFN_xrDestroySession>(runtime.getInstanceProcAddr, instance, "xrDestroySession");
    if (!destroySession || XR_FAILED(destroySession(session))) return 8;
    if (XR_FAILED(destroyInstance(instance))) return 9;

    std::cout << "Madeira OpenXR loader/session bootstrap passed\n";
    return 0;
}
