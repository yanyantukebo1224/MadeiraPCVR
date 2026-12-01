#!/usr/bin/env python3
"""Structural checks for the independent OpenXR runtime bootstrap."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
runtime = (ROOT / "openxr-runtime/src/runtime.cpp").read_text()
cmake = (ROOT / "openxr-runtime/CMakeLists.txt").read_text()
manifest = (ROOT / "openxr-runtime/runtime_manifest.json").read_text()
smoke = (ROOT / "openxr-runtime/tests/runtime_smoke.cpp").read_text()
readme = (ROOT / "openxr-runtime/README.md").read_text()
wine_bridge = (ROOT / "app/Madeira/WineProcessBridge.m").read_text()
tracking_bridge = (ROOT / "app/Madeira/VRTrackingFileBridge.swift").read_text()
session = (ROOT / "app/Madeira/VRRuntimeSession.swift").read_text()
build_script = (ROOT / "build/openxr-runtime/build.sh").read_text()
component_spec = (ROOT / "tools/build/runtime-components.json").read_text()
component_builder = (ROOT / "tools/build/build-runtime-component.sh").read_text()

for token in (
    "xrNegotiateLoaderRuntimeInterface",
    "xrGetInstanceProcAddr",
    "xrEnumerateInstanceExtensionProperties",
    "xrCreateInstance",
    "xrGetSystem",
    "xrEnumerateViewConfigurations",
    "xrEnumerateViewConfigurationViews",
    "xrCreateSession",
    "xrWaitFrame",
    "xrBeginFrame",
    "xrEndFrame",
    "xrLocateViews",
    "xrCreateReferenceSpace",
    "xrLocateSpace",
    "xrPollEvent",
    "xrGetActionStateBoolean",
    "xrGetActionStateFloat",
    "xrGetActionStateVector2f",
    "xrStringToPath",
    "readTrackingFrame",
):
    assert token in runtime, f"OpenXR runtime missing {token}"

assert "XR_MND_HEADLESS_EXTENSION_NAME" in runtime
assert "xrEnumerateSwapchainFormats" in runtime
assert "xrCreateSwapchain" in runtime and "xrEnumerateSwapchainImages" in runtime
assert "xrAcquireSwapchainImage" in runtime and "xrWaitSwapchainImage" in runtime
assert "xrReleaseSwapchainImage" in runtime and "xrDestroySwapchain" in runtime
assert "XR_KHR_D3D11_ENABLE_EXTENSION_NAME" in runtime
assert "ID3D11Device" in runtime and "CreateTexture2D" in runtime
assert "kRuntimeApiVersion = XR_MAKE_VERSION(1, 0, 34)" in runtime
assert "runtime.runtimeApiVersion" in smoke
assert "xrEnumerateInstanceVersion" not in runtime
assert "xrGetD3D11GraphicsRequirementsKHR" in runtime
assert "IDXGIFactory1" in runtime and "D3D_FEATURE_LEVEL_11_0" in runtime
assert "D3D11_QUERY_EVENT" in runtime
assert "NOMINMAX" in runtime
assert "D3D11_ASYNC_GETDATA_DONOTFLUSH" not in runtime
assert "MadeiraCompositorFrame" in runtime
assert "sizeof(MadeiraCompositorFrame) == 204" in runtime
assert "nativeMetalTextureHandle" in runtime
assert "nativeSharedEventInfo" in runtime
assert "waitForCompositorAck" in runtime
assert "compositorAckValues" in runtime
assert "MADEIRA_VR_COMPOSITOR_FILE" in runtime
assert "MADEIRA_VR_COMPOSITOR_ACK_EVENT" in runtime
assert "openxr-d3d11-smoke:" in (ROOT / ".github/workflows/build.yml").read_text()
assert "runD3D11SwapchainSmoke" in smoke
assert "runD3D11SwapchainSmoke" in smoke
assert "MADEIRA_OPENXR_D3D11_SWAPCHAIN_PREVIEW" in readme
assert "XR_FALSE" in runtime and "trackingProperties.orientationTracking" in runtime
assert "XR_ERROR_GRAPHICS_DEVICE_INVALID" in runtime
assert "leftButtons" in runtime and "rightThumbY" in runtime
assert "release-1.1.65" in cmake
assert "MadeiraOpenXRRuntime.dll" in manifest
assert "arm64ec-w64-mingw32-clang++" in build_script
assert "MadeiraOpenXRRuntime.dll" in build_script
assert '"openxr-runtime"' in component_spec
assert "openxr-runtime) bash" in component_builder
assert "xrNegotiateLoaderRuntimeInterface" in manifest
assert "xrNegotiateLoaderRuntimeInterface" in smoke
assert "xrGetActionStateBoolean" in runtime and "xrGetActionStateVector2f" in runtime
assert "V:\\\\madeira-vr-tracking.bin" in tracking_bridge
assert "MADEIRA_VR_TRACKING_DIR" in tracking_bridge
assert "madeira_ensure_dosdevice_link" in wine_bridge
assert '@"M:\\\\arm64ec-windows\\\\MadeiraOpenXRRuntime.json"' in wine_bridge
assert "startBridgePublisher()" in session
assert "not yet a validated game-test build" in readme.lower()
print("Independent OpenXR runtime bootstrap checks passed.")
