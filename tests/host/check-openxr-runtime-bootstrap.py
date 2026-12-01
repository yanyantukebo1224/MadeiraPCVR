#!/usr/bin/env python3
"""Structural checks for the independent OpenXR runtime bootstrap."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
runtime = (ROOT / "openxr-runtime/src/runtime.cpp").read_text()
cmake = (ROOT / "openxr-runtime/CMakeLists.txt").read_text()
manifest = (ROOT / "openxr-runtime/runtime_manifest.json").read_text()
smoke = (ROOT / "openxr-runtime/tests/runtime_smoke.cpp").read_text()
readme = (ROOT / "openxr-runtime/README.md").read_text()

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

assert "XR_MND_headless_EXTENSION_NAME" in runtime
assert "XR_FALSE" in runtime and "trackingProperties.orientationTracking" in runtime
assert "XR_ERROR_GRAPHICS_DEVICE_INVALID" in runtime
assert "leftButtons" in runtime and "rightThumbY" in runtime
assert "release-1.1.65" in cmake
assert "MadeiraOpenXRRuntime.dll" in manifest
assert "xrNegotiateLoaderRuntimeInterface" in manifest
assert "xrNegotiateLoaderRuntimeInterface" in smoke
assert "not game-ready" in readme.lower()
print("Independent OpenXR runtime bootstrap checks passed.")
