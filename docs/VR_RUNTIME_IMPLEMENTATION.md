# Native iPhone PCVR runtime implementation

This branch is for **local execution on the iPhone**. The Windows game, Wine,
FEX translation, DXMT/D3D12 translation, and the OpenXR runtime must all execute
inside Madeira on the phone. A PC may build the app, but it is not a render
server and no game frames are streamed from a PC.

## Current implementation status

| Area | Status |
|---|---|
| ARKit head-pose tracking | Initial implementation exists |
| File-backed ARKit/controller bridge to Wine | Initial binary bridge and 60 Hz publisher exist; guest path/device validation pending |
| Controller button/axis input | Initial GameController mapping exists; ordinary gamepads do not provide tracked 6DoF poses |
| Unified timestamped frame | Initial implementation exists |
| Tracking/session lifecycle and recenter | Initial implementation exists |
| Xcode target registration | Initial implementation exists |
| SBS stereo Metal diagnostic renderer | Implemented as a separate diagnostic path |
| In-app diagnostic entry | `madeira://vr-test` |
| Game-owned OpenXR swapchains | Not implemented; graphics extensions are deliberately not advertised |
| OpenXR action pose / haptics | Not implemented; pose actions remain inactive and haptics are not advertised |
| Custom OpenXR loader negotiation, dispatch, HMD discovery, headless session/frame loop, reference spaces and basic action input | Initial implementation exists; Linux smoke build pending |
| D3D11/D3D12-to-Metal swapchain interop | Not implemented |
| Real Windows VR game launch on iPhone | Not yet testable |

The diagnostic renderer is not the game's OpenXR graphics path and does not display a game's
swapchain. The separate custom OpenXR target now has a loader-negotiation and headless-session bootstrap, but it is not game-ready. It renders a local grid into two eye textures and composites them
side-by-side, while ARKit supplies the head pose. This validates the iOS
tracking-to-stereo-display path independently of the Windows graphics path.

## Required runtime architecture

### 1. Guest-facing OpenXR runtime

Implement a custom OpenXR 1.1 runtime as a Windows PE DLL loadable by Madeira's
Wine ARM64EC environment. It must expose the loader/runtime negotiation entry
point and a real `xrGetInstanceProcAddr` dispatch table. The active-runtime
manifest must resolve to this runtime inside the Wine prefix.

The first supported application profile is a seated/standing stereo HMD with
orientation and position tracking. The required core API surface includes:

- Instance and system discovery
- Stereo view configuration and view enumeration
- Session lifecycle and session-state events
- Predicted frame timing, begin/end frame
- View and reference-space location
- Swapchain creation, enumeration, acquire, wait, release
- Action sets, actions, suggested bindings, action sync and action-state reads
- Haptic calls with an explicit unsupported result until a device supports them

Unsupported extensions must not be advertised. Unsupported required graphics
bindings must fail clearly rather than returning fake success.

### 2. Native tracking bridge

The guest runtime must consume the timestamped iOS tracking/input frame. The
bridge must preserve the OpenXR time domain, coordinate handedness, pose
validity, and tracking-loss state. It must not synthesize controller positions
from ordinary gamepad axes.

ARKit head tracking is available in the current foundation. Hand tracking and
tracked controller poses remain separate follow-up providers; the runtime must
report them as unavailable until a real provider exists.

### 3. Graphics and stereo presentation

The game renders into runtime-owned OpenXR swapchain images. The graphics path
must use Madeira's local DXMT/D3D12-to-Metal implementation; it must not route
the game through a remote PC.

The first engineering task is to expose a safe bridge from guest D3D resources
to the iOS compositor. Preferred path: share the underlying Metal texture
without a CPU round-trip. A CPU-readable staging/readback path may be used as
an initial correctness fallback, but it must be measured and must not be
described as the final low-latency path.

The compositor consumes the two released eye images, applies per-eye view
poses and projection, then presents the calibrated phone-viewer layout. The
current SBS grid is only a diagnostic scene; lens distortion, IPD calibration,
and per-headset profiles are not yet implemented.

## Acceptance gates

1. **Native tracking:** live ARKit pose, stable recentering, tracking-loss recovery.
2. **Stereo preview:** two independently rendered eye images update from the same tracking frame.
3. **OpenXR loader:** a Windows OpenXR application can load the custom runtime and enumerate its HMD/system.
4. **OpenXR frame loop:** session events, predicted timing, view location, and action-state calls work.
5. **OpenXR graphics:** a game can acquire and render to two swapchain images, then release them for local presentation.
6. **Game test:** run an OpenXR sample application through Madeira on the iPhone; verify head movement, both eyes, and input before testing larger games.
7. **Device validation:** build/install on iPhone 16e and measure frame pacing, thermal behavior, memory use, and tracking latency.

A milestone is complete only when its relevant acceptance gate is tested. A
structural source check is not a substitute for an Xcode build or an on-device
test.
