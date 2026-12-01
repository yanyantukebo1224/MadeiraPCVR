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

    auto gipa = runtime.getInstanceProcAddr;
    auto enumerateExtensions = load<PFN_xrEnumerateInstanceExtensionProperties>(
        gipa, XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties");
    auto createInstance = load<PFN_xrCreateInstance>(gipa, XR_NULL_HANDLE, "xrCreateInstance");
    if (!enumerateExtensions || !createInstance) return 2;

    uint32_t extensionCount = 0;
    if (XR_FAILED(enumerateExtensions(nullptr, 0, &extensionCount, nullptr)) ||
        extensionCount != 1) return 3;

    const char *extensions[] = {XR_MND_HEADLESS_EXTENSION_NAME};
    XrInstanceCreateInfo createInfo{XR_TYPE_INSTANCE_CREATE_INFO};
    std::strncpy(createInfo.applicationInfo.applicationName, "Madeira OpenXR smoke",
                 XR_MAX_APPLICATION_NAME_SIZE - 1);
    createInfo.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 34);
    createInfo.enabledExtensionCount = 1;
    createInfo.enabledExtensionNames = extensions;

    XrInstance instance = XR_NULL_HANDLE;
    if (XR_FAILED(createInstance(&createInfo, &instance)) || !instance) return 4;

    auto getInstanceProperties = load<PFN_xrGetInstanceProperties>(gipa, instance, "xrGetInstanceProperties");
    auto getSystem = load<PFN_xrGetSystem>(gipa, instance, "xrGetSystem");
    auto createSession = load<PFN_xrCreateSession>(gipa, instance, "xrCreateSession");
    auto destroyInstance = load<PFN_xrDestroyInstance>(gipa, instance, "xrDestroyInstance");
    if (!getInstanceProperties) return 5;
    XrInstanceProperties instanceProperties{XR_TYPE_INSTANCE_PROPERTIES};
    if (XR_FAILED(getInstanceProperties(instance, &instanceProperties)) ||
        std::strcmp(instanceProperties.runtimeName, "Madeira OpenXR Runtime") != 0) return 5;
    auto stringToPath = load<PFN_xrStringToPath>(gipa, instance, "xrStringToPath");
    auto createActionSet = load<PFN_xrCreateActionSet>(gipa, instance, "xrCreateActionSet");
    auto createAction = load<PFN_xrCreateAction>(gipa, instance, "xrCreateAction");
    auto suggestBindings = load<PFN_xrSuggestInteractionProfileBindings>(
        gipa, instance, "xrSuggestInteractionProfileBindings");
    if (!getSystem || !createSession || !destroyInstance || !stringToPath ||
        !createActionSet || !createAction || !suggestBindings) return 6;

    XrPath profilePath = XR_NULL_PATH;
    XrPath leftHandPath = XR_NULL_PATH;
    XrPath leftButtonPath = XR_NULL_PATH;
    if (XR_FAILED(stringToPath(instance, "/interaction_profiles/oculus/touch_controller", &profilePath)) ||
        XR_FAILED(stringToPath(instance, "/user/hand/left", &leftHandPath)) ||
        XR_FAILED(stringToPath(instance, "/user/hand/left/input/a/click", &leftButtonPath))) return 7;

    XrActionSetCreateInfo setInfo{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::strncpy(setInfo.actionSetName, "gameplay", XR_MAX_ACTION_SET_NAME_SIZE - 1);
    std::strncpy(setInfo.localizedActionSetName, "Gameplay", XR_MAX_LOCALIZED_ACTION_SET_NAME_SIZE - 1);
    XrActionSet actionSet = XR_NULL_HANDLE;
    if (XR_FAILED(createActionSet(instance, &setInfo, &actionSet))) return 8;

    XrActionCreateInfo actionInfo{XR_TYPE_ACTION_CREATE_INFO};
    std::strncpy(actionInfo.actionName, "primary_click", XR_MAX_ACTION_NAME_SIZE - 1);
    std::strncpy(actionInfo.localizedActionName, "Primary", XR_MAX_LOCALIZED_ACTION_NAME_SIZE - 1);
    actionInfo.actionType = XR_ACTION_TYPE_BOOLEAN_INPUT;
    actionInfo.countSubactionPaths = 1;
    actionInfo.subactionPaths = &leftHandPath;
    XrAction primaryAction = XR_NULL_HANDLE;
    if (XR_FAILED(createAction(actionSet, &actionInfo, &primaryAction))) return 9;

    XrActionSuggestedBinding suggestedBinding{primaryAction, leftButtonPath};
    XrInteractionProfileSuggestedBinding suggested{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    suggested.interactionProfile = profilePath;
    suggested.countSuggestedBindings = 1;
    suggested.suggestedBindings = &suggestedBinding;
    if (XR_FAILED(suggestBindings(instance, &suggested))) return 10;

    XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO};
    systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId systemId = XR_NULL_SYSTEM_ID;
    if (XR_FAILED(getSystem(instance, &systemInfo, &systemId)) || systemId == XR_NULL_SYSTEM_ID) return 11;

    XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO};
    sessionInfo.systemId = systemId;
    XrSession session = XR_NULL_HANDLE;
    if (XR_FAILED(createSession(instance, &sessionInfo, &session)) || !session) return 12;

    auto createReferenceSpace = load<PFN_xrCreateReferenceSpace>(gipa, instance, "xrCreateReferenceSpace");
    auto destroySpace = load<PFN_xrDestroySpace>(gipa, instance, "xrDestroySpace");
    auto waitFrame = load<PFN_xrWaitFrame>(gipa, instance, "xrWaitFrame");
    auto beginFrame = load<PFN_xrBeginFrame>(gipa, instance, "xrBeginFrame");
    auto endFrame = load<PFN_xrEndFrame>(gipa, instance, "xrEndFrame");
    auto locateViews = load<PFN_xrLocateViews>(gipa, instance, "xrLocateViews");
    if (!createReferenceSpace || !destroySpace || !waitFrame || !beginFrame || !endFrame || !locateViews)
        return 13;

    XrReferenceSpaceCreateInfo spaceInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    spaceInfo.poseInReferenceSpace.orientation.w = 1;
    XrSpace localSpace = XR_NULL_HANDLE;
    if (XR_FAILED(createReferenceSpace(session, &spaceInfo, &localSpace))) return 14;

    auto destroySession = load<PFN_xrDestroySession>(gipa, instance, "xrDestroySession");
    auto beginSession = load<PFN_xrBeginSession>(gipa, instance, "xrBeginSession");
    auto endSession = load<PFN_xrEndSession>(gipa, instance, "xrEndSession");
    auto attachSets = load<PFN_xrAttachSessionActionSets>(gipa, instance, "xrAttachSessionActionSets");
    auto syncActions = load<PFN_xrSyncActions>(gipa, instance, "xrSyncActions");
    auto getBoolean = load<PFN_xrGetActionStateBoolean>(gipa, instance, "xrGetActionStateBoolean");
    auto destroyAction = load<PFN_xrDestroyAction>(gipa, instance, "xrDestroyAction");
    auto destroyActionSet = load<PFN_xrDestroyActionSet>(gipa, instance, "xrDestroyActionSet");
    if (!destroySession || !beginSession || !endSession || !attachSets ||
        !syncActions || !getBoolean || !destroyAction || !destroyActionSet) return 15;

    XrSessionActionSetsAttachInfo attachInfo{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attachInfo.countActionSets = 1;
    attachInfo.actionSets = &actionSet;
    if (XR_FAILED(attachSets(session, &attachInfo))) return 16;

    XrSessionBeginInfo beginInfo{XR_TYPE_SESSION_BEGIN_INFO};
    beginInfo.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    if (XR_FAILED(beginSession(session, &beginInfo))) return 17;

    XrFrameWaitInfo waitInfo{XR_TYPE_FRAME_WAIT_INFO};
    XrFrameState frameState{XR_TYPE_FRAME_STATE};
    if (XR_FAILED(waitFrame(session, &waitInfo, &frameState)) || frameState.shouldRender != XR_FALSE)
        return 18;
    XrViewLocateInfo locateInfo{XR_TYPE_VIEW_LOCATE_INFO};
    locateInfo.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    locateInfo.displayTime = frameState.predictedDisplayTime;
    locateInfo.space = localSpace;
    XrViewState viewState{XR_TYPE_VIEW_STATE};
    XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    uint32_t viewCount = 0;
    if (XR_FAILED(locateViews(session, &locateInfo, &viewState, 2, &viewCount, views)) || viewCount != 2)
        return 19;
    XrFrameBeginInfo frameBegin{XR_TYPE_FRAME_BEGIN_INFO};
    XrFrameEndInfo frameEnd{XR_TYPE_FRAME_END_INFO};
    frameEnd.displayTime = frameState.predictedDisplayTime;
    frameEnd.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    if (XR_FAILED(beginFrame(session, &frameBegin)) || XR_FAILED(endFrame(session, &frameEnd)))
        return 20;

    XrActionsSyncInfo syncInfo{XR_TYPE_ACTIONS_SYNC_INFO};
    if (XR_FAILED(syncActions(session, &syncInfo))) return 21;

    XrActionStateGetInfo getInfo{XR_TYPE_ACTION_STATE_GET_INFO};
    getInfo.action = primaryAction;
    getInfo.subactionPath = leftHandPath;
    XrActionStateBoolean buttonState{XR_TYPE_ACTION_STATE_BOOLEAN};
    if (XR_FAILED(getBoolean(session, &getInfo, &buttonState)) || buttonState.isActive != XR_FALSE)
        return 22; // No native tracking file is present in the host smoke test.

    if (XR_FAILED(endSession(session))) return 23;
    if (XR_FAILED(destroySpace(localSpace))) return 24;
    if (XR_FAILED(destroySession(session))) return 25;
    if (XR_FAILED(destroyAction(primaryAction))) return 26;
    if (XR_FAILED(destroyActionSet(actionSet))) return 27;
    if (XR_FAILED(destroyInstance(instance))) return 28;

    std::cout << "Madeira OpenXR loader, headless session and action bootstrap passed\n";
    return 0;
}
