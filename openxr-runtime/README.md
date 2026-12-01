# Madeira OpenXR Runtime bootstrap

This is an independently implemented OpenXR runtime target, not a wrapper around
Monado or another runtime. It uses Khronos OpenXR headers for ABI correctness and
implements its own loader negotiation, dispatch, instance/system discovery,
stereo view configuration, headless session lifecycle, frame loop, event queue,
and reference-space handles.

## Build

```sh
cmake -S openxr-runtime -B build/openxr-runtime -DBUILD_TESTING=ON
cmake --build build/openxr-runtime
ctest --test-dir build/openxr-runtime --output-on-failure
```

The build fetches the Khronos OpenXR-SDK 1.1.65 headers. On Windows the target is
named `MadeiraOpenXRRuntime.dll`; `runtime_manifest.json` is the runtime manifest
template.

## Current boundary — not game-ready

This is the loader/API bootstrap milestone only. It advertises
`XR_MND_headless` and intentionally does **not** advertise D3D11, D3D12, Vulkan,
or OpenGL graphics extensions. It does not yet implement graphics swapchains, haptics, or tracked controller
poses. Pose actions report inactive until a tracked controller/hand pose provider
exists. It reports tracking as unavailable rather than fabricating valid head
poses.

A Windows VR game cannot render through this milestone yet. The next required implementation is D3D11/D3D12 swapchain allocation, image
acquisition/release, and local DXMT/Metal presentation. The runtime must
only advertise those graphics extensions after that path is real.
