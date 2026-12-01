#!/usr/bin/env python3
"""Structural checks for the native SBS stereo diagnostic path."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
renderer = (ROOT / "app/Madeira/VRStereoRenderer.swift").read_text()
screen = (ROOT / "app/Madeira/VRTestScreen.swift").read_text()
app = (ROOT / "app/Madeira/MadeiraApp.swift").read_text()
project = (ROOT / "app/Madeira.xcodeproj/project.pbxproj").read_text()

required_renderer = [
    "leftEye", "rightEye", "interpupillaryDistance",
    "horizontalFieldOfView", "vr_scene_vertex", "vr_composite_vertex",
    "simd_inverse(worldFromEye)", "command.present(drawable)",
]
for token in required_renderer:
    assert token in renderer, f"stereo renderer missing {token}"

required_screen = [
    "VRDiagnosticMetalView", "VRRuntimeSession.shared.start()",
    "VRRuntimeSession.shared.recenter()", "正面を再設定",
]
for token in required_screen:
    assert token in screen, f"VR diagnostic screen missing {token}"

assert 'url.host == "vr-test"' in app, "madeira://vr-test route missing"
for filename in ("VRStereoRenderer.swift", "VRTestScreen.swift"):
    assert filename in project, f"{filename} is not registered in the Xcode project"

print("Native SBS stereo diagnostic integration checks passed.")
