# Madeira OpenXR D3D11 stereo probe

This is a small x64 Windows executable built into the app bundle by
`build/openxr-runtime/build.sh`. It is a diagnostic workload, not a game.

It dynamically loads the bundled `openxr_loader.dll`, discovers the Madeira
runtime through the Wine prefix's ActiveRuntime registration, creates a
D3D11 device on the adapter selected by the runtime, and submits a two-view
`XR_KHR_D3D11_enable` projection layer.

Each frame clears the left and right array slices to different animated colors.
That deliberately avoids shader/compiler dependencies: seeing a stable blue
left half and red right half in the SBS compositor confirms that the loader,
runtime, D3D11 swapchain, DXMT Metal texture export, shared-event wait, iOS
Metal composition, and compositor acknowledgement path are connected.

## Launch

1. Enable JIT in Madeira.
2. Open the developer interface.
3. Tap **OpenXR D3D11 stereo probe**.
4. Keep the native SBS compositor screen open until the probe exits.

The launcher copies the probe into the Wine prefix and starts it only after
the compositor surface and ARKit tracking publisher are active. The probe
runs for up to 1800 submitted frames (about 30 seconds at 60 Hz), then requests session exit.

The Wine-side diagnostic log is written to
`C:\\madeira-openxr-probe.log` (inside the prefix's C: drive).

## What it does not prove

A successful color test proves the local D3D11-to-Metal stereo transport for
this controlled workload. It does not prove compatibility with arbitrary
commercial games, D3D12 OpenXR applications, action/controller input, lens
distortion, or headset-specific optical calibration. Those remain separate
milestones and require a device build and real game validation.
