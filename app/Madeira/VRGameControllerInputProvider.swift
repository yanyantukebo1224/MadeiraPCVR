import Foundation
import GameController

/// Reads standard GameController profiles without taking ownership of their event handlers.
/// Madeira's existing GamepadInput remains responsible for the Windows/XInput path.
final class VRGameControllerInputProvider {
    private let lock = NSLock()
    private var assignments: [VRHandedness: GCController] = [:]

    /// Controllers currently visible to GameController. The caller chooses which
    /// physical device represents the left and right VR hand.
    func connectedControllers() -> [GCController] {
        GCController.controllers()
    }

    func assign(_ controller: GCController?, to handedness: VRHandedness) {
        lock.lock()
        assignments[handedness] = controller
        lock.unlock()
    }

    func assignedController(for handedness: VRHandedness) -> GCController? {
        lock.lock()
        defer { lock.unlock() }
        return assignments[handedness]
    }

    func clearAssignments() {
        lock.lock()
        assignments.removeAll()
        lock.unlock()
    }

    func snapshot(
        for handedness: VRHandedness,
        at timestamp: TimeInterval
    ) -> VRPhysicalControllerState? {
        lock.lock()
        let controller = assignments[handedness]
        lock.unlock()

        guard let profile = controller?.extendedGamepad else { return nil }

        var buttons: VRControllerButtons = []
        if profile.buttonA.isPressed { buttons.insert(.primary) }
        if profile.buttonB.isPressed { buttons.insert(.secondary) }
        if profile.buttonMenu.isPressed || profile.buttonOptions?.isPressed == true {
            buttons.insert(.menu)
        }

        let stick = handedness == .left ? profile.leftThumbstick : profile.rightThumbstick
        let trigger = handedness == .left ? profile.leftTrigger : profile.rightTrigger
        let shoulder = handedness == .left ? profile.leftShoulder : profile.rightShoulder

        // Standard GCController profiles expose stick axes but not a uniform click control.

        return VRPhysicalControllerState(
            handedness: handedness,
            pose: nil, // Standard gamepads do not expose a room-scale position.
            buttons: buttons,
            trigger: trigger.value,
            squeeze: shoulder.value,
            thumbstick: SIMD2<Float>(stick.xAxis.value, stick.yAxis.value),
            timestamp: timestamp
        )
    }
}
