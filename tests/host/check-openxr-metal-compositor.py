#!/usr/bin/env python3
"""Structural checks for the native DXMT-to-Metal OpenXR compositor bridge."""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[2]
runtime = (ROOT / "openxr-runtime/src/runtime.cpp").read_text()
smoke = (ROOT / "openxr-runtime/tests/runtime_smoke.cpp").read_text()
vr_screen = (ROOT / "app/Madeira/VRTestScreen.swift").read_text()
content_view = (ROOT / "app/Madeira/ContentView.swift").read_text()
patch = (ROOT / "build/dxmt-patches/0002-openxr-metal-texture-export.patch").read_text()
bridge = (ROOT / "app/Madeira/VRCompositorFrameBridge.swift").read_text()
renderer = (ROOT / "app/Madeira/VRStereoRenderer.swift").read_text()
shim_h = (ROOT / "app/Madeira/IOSDisplayShim.h").read_text()
shim_m = (ROOT / "app/Madeira/IOSDisplayShim.m").read_text()
tracking = (ROOT / "app/Madeira/VRTrackingFileBridge.swift").read_text()
project = (ROOT / "app/Madeira.xcodeproj/project.pbxproj").read_text()
workflow = (ROOT / ".github/workflows/build.yml").read_text()
patch_apply = (ROOT / "build/dxmt-patches/apply.sh").read_text()
windows_build = (ROOT / "build/windows-runtime/build.sh").read_text()

for token in (
    "madeira_dxmt_get_metal_texture_handle",
    "madeira_dxmt_get_shared_event_info",
    "madeira_dxmt_wait_for_compositor_ack",
    "madeira_dxmt_get_shared_event_value",
    "queryDesc.Query = D3D11_QUERY_EVENT",
    "context->End(completion)",
    "completion->Release()",
    "WMT::SharedEvent",
    "WMT::SharedEvent event;",
    "event.handle = static_cast<obj_handle_t>(eventHandle)",
    "dxmt::MTLD3D11Device",
):
    assert token in patch, f"DXMT patch missing {token}"

patch_lines = patch.splitlines()
for index, line in enumerate(patch_lines):
    match = re.match(r"@@ -(\d+),(\d+) \+(\d+),(\d+) @@", line)
    if not match:
        continue
    expected_old, expected_new = int(match.group(2)), int(match.group(4))
    actual_old = actual_new = 0
    for patch_line in patch_lines[index + 1:]:
        if patch_line.startswith("diff --git "):
            break
        if patch_line.startswith(" "):
            actual_old += 1
            actual_new += 1
        elif patch_line.startswith("-"):
            actual_old += 1
        elif patch_line.startswith("+"):
            actual_new += 1
    assert (actual_old, actual_new) == (expected_old, expected_new), (
        f"DXMT patch hunk count mismatch at {line}: "
        f"actual {(actual_old, actual_new)}"
    )

for token in (
    "sizeof(MadeiraEyeLayer) == 72",
    "sizeof(MadeiraCompositorFrame) == 204",
    "offsetof(MadeiraCompositorFrame, sequence) == 8",
    "offsetof(MadeiraCompositorFrame, sharedEventHandle) == 36",
    "offsetof(MadeiraCompositorFrame, eyes) == 52",
    "offsetof(MadeiraCompositorFrame, sequenceEnd) == 196",
    "nativeMetalTextureHandle",
    "nativeSharedEventInfo",
    "waitForCompositorAck",
    "XR_TYPE_COMPOSITION_LAYER_PROJECTION",
    "XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW",
    "writeCompositorFrame",
    "compositorAckValues",
    "compositorWriteMutex",
    "lastCompositorAckTime",
    "XR_ERROR_TIME_INVALID",
    "kFramePeriod = 16'666'667",
    "Single-slot mailbox",
    "using MadeiraGetSharedEventValue = BOOL (WINAPI *)(uint64_t, uint64_t *)",
    "compositorAckSignaledValue(ackHandle, &ackWatermark)",
    "std::max(previous + 2u, (ackWatermark + 2u) & ~uint64_t{1})",
    "writeCompositorFrame(const MadeiraCompositorFrame &source, uint64_t *publishedSequence = nullptr)",
    "if (ok && publishedSequence) *publishedSequence = committed",
    "compositorAckValues[usedImages[eye]] = publishedSequence",
    "waitForCompositorAck(ackHandle, publishedSequence, 10)",
    "std::isfinite(value)",
    "view.next != nullptr",
    "projection->layerFlags != 0",
    "MADEIRA_OPENXR_TESTING",
    "MADEIRA_OPENXR_TEST_COMPOSITOR",
    "gTestCompositorAckWaitCount",
    "MadeiraOpenXRTestGetAckWaitCount",
    "MadeiraOpenXRTestGetAckWaitValue",
):
    assert token in runtime, f"OpenXR compositor runtime missing {token}"

for token in (
    "byteCount = 204",
    "Self.u64(bytes, 196)",
    "let base = 52 + index * 72",
    "sharedEventHandle: Self.u64(bytes, 36)",
    "sharedEventValue: Self.u64(bytes, 44)",
    "MADEIRA_VR_COMPOSITOR_ACK_EVENT",
    "encodeAcknowledgement",
    "command.encodeSignalEvent",
    "let acknowledgementValue = frame.sequence",
    "lastPresentedSequence",
    "inFlightSequence",
    "runtimeRestarted",
):
    assert token in bridge, f"iOS compositor frame bridge missing {token}"

for token in (
    "encodeWaitForEvent",
    "madeira_vr_copy_metal_shared_event",
    "madeira_vr_copy_metal_texture",
    "makeTextureView",
    "drawGameFrame",
    "cachedGameOutputTexture",
    "drawCachedGameOutput",
    "makeBlitCommandEncoder",
    "gameFrame.runtimeRestarted",
    r"frame.eyes.map(\.textureHandle)",
    "acknowledgeDroppedFrame",
    "encodeDroppedFrameAcknowledgement",
    "DXMT eye-texture import failed",
    "CAMetalLayer returned no drawable",
):
    assert token in renderer, f"Metal compositor renderer missing {token}"

assert "madeira_vr_copy_metal_texture" in shim_h
assert "madeira_vr_copy_metal_shared_event" in shim_h
assert "madeira_vr_copy_metal_texture" in shim_m
assert "madeira_vr_copy_metal_shared_event" in shim_m
assert "VRCompositorFrameBridge.shared.prepare()" in tracking
assert 'unsetenv("DXMT_REMOTE_METAL")' in bridge
assert "VRCompositorFrameBridge.swift in Sources" in project
for token in ("var onReady: (() -> Void)?", "onReady?()", "interactiveDismissDisabled(wineSessionActive)",
              ".disabled(running)", "latestProbeLogLine()", "madeira-openxr-probe.log"):
    assert token in vr_screen, f"VR compositor screen lifecycle missing {token}"
for token in ("launchOpenXRProbe()", "VRTestScreen(onReady:", "MadeiraOpenXRProbe.exe",
              "openXRProbePending = true", "Opening the native compositor before launching the local OpenXR probe."):
    assert token in content_view, f"OpenXR probe launch flow missing {token}"
assert "apply --check" in patch_apply
assert "build/dxmt-patches/apply.sh" in windows_build
assert "dxmt-openxr-patch-check:" in workflow
assert "git submodule update --init --depth 1 dxmt" in workflow
assert "git -C dxmt diff --check" in workflow
assert "Check native OpenXR Metal compositor bridge" in workflow
assert "MADEIRA_OPENXR_TESTING=1" in (ROOT / "openxr-runtime/CMakeLists.txt").read_text()
for token in ("held[3]", "XR_ERROR_CALL_ORDER_INVALID", "XR_TYPE_FRAME_WAIT_INFO",
              "XR_TYPE_FRAME_BEGIN_INFO", "frameState.shouldRender != XR_TRUE",
              "TestCompositorFrame", "XR_TYPE_COMPOSITION_LAYER_PROJECTION",
              "MadeiraOpenXRTestGetAckWaitCount", "MadeiraOpenXRTestGetAckWaitValue", "packet.sequenceEnd", "getAckWaitValue() != packet.sequence"):
    assert token in smoke, f"Windows D3D11 smoke test missing {token}"
assert "openxr_loader.dll" in (ROOT / "build/openxr-runtime/build.sh").read_text()
assert "openxr_loader.dll" in (ROOT / "tools/build/runtime-components.json").read_text()
assert "openxr-runtime" in workflow
assert '["dock","windows","openxr-runtime","mesa-d3d12","vulkan-pe"]' in workflow
assert "MadeiraOpenXRProbe.exe" in (ROOT / "build/openxr-runtime/build.sh").read_text()
assert "MadeiraOpenXRProbe.exe" in (ROOT / "tools/build/runtime-components.json").read_text()
assert "OpenXR D3D11 stereo probe" in content_view
assert "frameNumber < 1800" in (ROOT / "tests/openxr-smoke-game/main.cpp").read_text()
assert "openXRProbePending" in content_view
assert "VRTestScreen(onReady:" in content_view
assert "beforeWineProcess: (() -> Bool)?" in content_view
assert "installOpenXRProbeIntoPrefix()" in content_view
assert "MadeiraOpenXRProbe.exe" in content_view
assert "startVRSteamDock(" in content_view
assert 'UserDefaults.standard.bool(forKey: "madeiraVRSteamLaunch")' in content_view
assert 'MADEIRA_OPENXR_D3D11_SWAPCHAIN_PREVIEW", "1"' in content_view
assert 'AppStorage("madeiraVRSteamLaunch")' in vr_screen
assert "SteamのOpenXRゲームをVR起動" in vr_screen
assert "DispatchQueue.main.asyncAfter(" in vr_screen
assert "waitForTracking()" in vr_screen
assert "trackingStartupTimedOut" in vr_screen
assert "onReady?()" in vr_screen
runtime_cmake = (ROOT / "openxr-runtime/CMakeLists.txt").read_text()
assert "add_subdirectory" in runtime_cmake
assert "XRAPI_DLL_EXPORT" in runtime_cmake
assert "BUILD_WITH_SYSTEM_JSONCPP OFF" in runtime_cmake
assert "tests/openxr-smoke-game/**" in (ROOT / "tools/build/runtime-components.json").read_text()
print("Native OpenXR Metal compositor bridge checks passed.")
