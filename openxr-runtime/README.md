# Madeira OpenXR Runtime

Madeira implements its own OpenXR runtime. Khronos headers provide ABI definitions; loader negotiation, dispatch, system/session lifecycle, tracking, input actions, swapchains and the compositor bridge are implemented here.

## Implemented path

- OpenXR loader negotiation and xrGetInstanceProcAddr dispatch.
- HMD system discovery and stereo view configuration.
- Head pose and controller input sourced from the iOS tracking bridge.
- Reference spaces, action sets, paths, boolean/float/vector2f actions and the session frame/event loop.
- Windows XR_KHR_D3D11_enable preview, gated by MADEIRA_OPENXR_D3D11_SWAPCHAIN_PREVIEW=1.
- D3D11 graphics requirements query, DXGI adapter-LUID validation, triple-buffered stereo-array textures, image enumeration and acquire/wait/release.
- A Madeira DXMT patch exports borrowed native MTLTexture handles for those D3D11 swapchain images. Before publishing a frame, it ends a D3D11 event query to place an explicit completion marker after the game's submitted commands, then publishes the matching DXMT shared-event value. xrEndFrame accepts one opaque stereo projection layer and publishes both eye descriptors to the iOS process through a seqlock-protected frame packet.
- The iOS Metal compositor imports the native textures and samples each new frame once into an app-owned SBS Metal texture, then blits that cached result to the display drawable on later refreshes. It does not read pixels back to the CPU or route frames through a bitmap.
- Two shared-event directions protect GPU lifetime: the compositor waits for DXMT's event before sampling, then signals a 64-bit monotonic frame acknowledgement after sampling. The runtime waits for that acknowledgement before allowing the game to reacquire and overwrite the same swapchain image. The iOS reader consumes each packet once; it never resamples a released game texture on later display refreshes. Because the file is a single-slot mailbox, xrEndFrame blocks on the iOS acknowledgement before publishing the next frame; this prevents a 90/60 Hz producer/consumer mismatch from silently overwriting an unconsumed packet. The runtime targets 60 Hz to match iPhone16e. The committed 64-bit packet sequence is also the ACK value. Before publishing, the runtime queries the app-owned shared event's signaled-value watermark and chooses the next even sequence above it, so a Wine runtime restart cannot reuse a value that the iOS event has already signaled. New swapchain texture handles are imported and stale handles are pruned; a changed shared-event handle invalidates the cached imports.

The ARM64EC OpenXR loader DLL is built from the same pinned Khronos SDK and packaged beside the custom runtime, so Wine games can load the runtime manifest without relying on a game's private loader copy. The build also packages a small x64 D3D11 stereo probe executable that exercises the real loader, runtime, swapchain and compositor path. The DXMT patch is applied automatically by the repository's DXMT build scripts and is stored in build/dxmt-patches/0002-openxr-metal-texture-export.patch. It does not modify the pinned DXMT submodule commit. The app clears DXMT_REMOTE_METAL before Wine starts: these object handles are deliberately in-process pointers, not remote-daemon handles.

## Supported preview boundary

This is a serious integration prototype, **not yet a validated game-test build**.

- Graphics: D3D11 through the patched Madeira DXMT DLL only.
- Projection: one XrCompositionLayerProjection, exactly two views, opaque blend mode, single-sample RGBA8/BGRA8 swapchain textures, array size up to two.
- The Windows system-D3D11 adapter smoke test validates the D3D11 binding, swapchain image-ring ownership, frame lifecycle, two-view projection packet layout and ACK backpressure. Its fake Metal handles and ACK provider are compiled only when BUILD_TESTING=ON; the shipping ARM64EC build explicitly uses BUILD_TESTING=OFF. A separate CI job checks that the DXMT patch applies cleanly to the exact pinned submodule source. These checks validate the OpenXR/runtime side but do not validate the custom DXMT Metal-handle export on an Apple GPU.
- The iOS SBS surface is currently a direct eye-image compositor. Lens distortion, headset-specific optics, late pose reprojection, depth layers, quad layers, haptics, tracked controller poses and articulated hand tracking are not implemented.
- D3D12 graphics binding and non-D3D11 graphics APIs are not implemented.
- A game must use the OpenXR D3D11 runtime and render into the runtime's swapchain. A conventional desktop window is not converted into VR.

The OpenXR D3D11 probe is built by `build/openxr-runtime/build.sh` and copied into `app/Madeira/arm64ec-windows/MadeiraOpenXRProbe.exe`, which is already included as the app's `arm64ec-windows` resource folder. On first use, Madeira copies it into the Wine prefix automatically; users do not need to download or manually install a separate test executable. The VR hub has a one-tap OpenXR probe launch. The Steam OpenXR mode can start an installed Steam App ID with the native compositor already visible, reusing Madeira Dock and the existing Steam login/library/download path. This does not translate OpenVR/SteamVR-only games: those still need a SteamVR/OpenVR compatibility layer. The iOS build and physical iPhone 16e game test still need end-to-end validation.

## Build and tests

    cmake -S openxr-runtime -B build/openxr-runtime -DBUILD_TESTING=ON
    cmake --build build/openxr-runtime
    ctest --test-dir build/openxr-runtime --output-on-failure

The build fetches Khronos OpenXR-SDK 1.1.65 headers. On Windows the runtime target is MadeiraOpenXRRuntime.dll; runtime_manifest.json is the manifest template. CI has Linux core and Windows WARP swapchain smoke jobs. Passing source checks or those smoke tests does not establish iOS compilation or hardware compatibility.
