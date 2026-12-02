#!/usr/bin/env python3
"""Host-side structural checks for the native iPhone VR foundation."""

from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
APP = ROOT / "app" / "Madeira"
PROJECT = ROOT / "app" / "Madeira.xcodeproj" / "project.pbxproj"

required = {
    "VRRuntimeCore.swift",
    "VRARKitTrackingProvider.swift",
    "VRGameControllerInputProvider.swift",
    "VRRuntimeSession.swift",
    "VRTrackingFileBridge.swift",
}
missing = sorted(name for name in required if not (APP / name).is_file())
if missing:
    sys.exit(f"missing VR runtime source files: {', '.join(missing)}")

project = PROJECT.read_text(encoding="utf-8")
for name in required:
    if name not in project:
        sys.exit(f"{name} is not registered in the Xcode project")
    if f"{name} in Sources" not in project:
        sys.exit(f"{name} is not included in a Sources build phase")

session = (APP / "VRRuntimeSession.swift").read_text(encoding="utf-8")
for token in (
    "func start()",
    "func stop()",
    "func recenter()",
    "func snapshot()",
    "GCControllerDidConnect",
    "GCControllerDidDisconnect",
    "CACurrentMediaTime()",
    "startBridgePublisher()",
    "VRTrackingFileBridge.shared.publish(frame)",
):
    if token not in session:
        sys.exit(f"VRRuntimeSession is missing expected integration: {token}")

tracking = (APP / "VRARKitTrackingProvider.swift").read_text(encoding="utf-8")
for token in (
    "ARWorldTrackingConfiguration",
    "session(_ session: ARSession, didUpdate frame: ARFrame)",
    "func recenter()",
    "sessionWasInterrupted",
):
    if token not in tracking:
        sys.exit(f"ARKit provider is missing expected tracking behavior: {token}")

plist = (APP / "Info.plist").read_text(encoding="utf-8")
if "<key>NSCameraUsageDescription</key>" not in plist:
    sys.exit("Info.plist is missing NSCameraUsageDescription")

print("Native iPhone VR foundation: project wiring and API structure OK")
