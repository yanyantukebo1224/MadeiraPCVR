# Madeira DXMT patches

Changes to DXMT that live in this repository until they are in DXMT's own repository. apply.sh applies them in filename order before the native DXMT, i386 and Windows runtime builds; it skips a patch that is already applied, and apply.sh --revert takes them out. The DXMT submodule pin does not change.

| Patch | What it changes |
|---|---|
| 0001-d3d9-index-range-per-draw.patch | A 32-bit Direct3D 9 indexed draw copies only the index bytes it reads, instead of the whole index buffer before every draw after a lock. |
| 0002-openxr-metal-texture-export.patch | Exposes the borrowed native Metal texture handle behind a DXMT D3D11 resource, the DXMT queue's completion shared event/value, and a wait function for the iOS compositor acknowledgement event. This lets the independent OpenXR runtime bridge GPU resources without CPU pixel readback and prevents a swapchain image being reused before the compositor has finished sampling it. |

Patch 0002 is tied to the current DXMT submodule pin. It must be applied and built for the ARM64EC D3D11 DLL used by Wine. The host WARP smoke test does not contain these private exports; it validates only the generic D3D11 binding and swapchain API. The app clears DXMT_REMOTE_METAL before the Wine runtime starts because these handles are raw Objective-C object pointers valid only in the same process. The in-process Metal handle bridge still requires an iOS/DXMT build and hardware validation.
