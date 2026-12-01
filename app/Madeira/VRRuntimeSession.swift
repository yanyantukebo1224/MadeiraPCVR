import Foundation
import GameController
import QuartzCore

/// A single local VR sample assembled from ARKit and physical controller input.
/// All timestamps use the host monotonic clock (ARFrame.timestamp / CACurrentMediaTime).
struct VRRuntimeFrame: Sendable {
    var timestamp: TimeInterval
    var tracking: VRTrackingFrame
    var leftController: VRUnifiedControllerState
    var rightController: VRUnifiedControllerState
}

/// Owns the iOS-side tracking and input providers and exposes one coherent snapshot API.
/// This is the native runtime foundation; it does not claim to implement OpenXR yet.
final class VRRuntimeSession {
    private let trackingProvider: VRARKitTrackingProvider
    private let controllerProvider: VRGameControllerInputProvider
    private let lock = NSLock()
    private var running = false
    private var observers: [NSObjectProtocol] = []

    init(
        trackingProvider: VRARKitTrackingProvider = VRARKitTrackingProvider(),
        controllerProvider: VRGameControllerInputProvider = VRGameControllerInputProvider()
    ) {
        self.trackingProvider = trackingProvider
        self.controllerProvider = controllerProvider

        let center = NotificationCenter.default
        observers.append(center.addObserver(
            forName: .GCControllerDidConnect,
            object: nil,
            queue: .main
        ) { [weak self] _ in self?.assignNewControllers() })
        observers.append(center.addObserver(
            forName: .GCControllerDidDisconnect,
            object: nil,
            queue: .main
        ) { [weak self] _ in self?.removeDisconnectedControllers() })
    }

    deinit {
        stop()
        observers.forEach(NotificationCenter.default.removeObserver)
    }

    var isRunning: Bool {
        lock.lock()
        defer { lock.unlock() }
        return running
    }

    var isTrackingAvailable: Bool { trackingProvider.isTrackingAvailable }
    var lastTrackingError: String? { trackingProvider.lastError }

    /// Starts local ARKit tracking and observes GameController devices.
    @discardableResult
    func start() -> Bool {
        guard trackingProvider.start() else { return false }
        lock.lock()
        running = true
        lock.unlock()
        assignNewControllers()
        return true
    }

    func stop() {
        lock.lock()
        let wasRunning = running
        running = false
        lock.unlock()
        if wasRunning { trackingProvider.stop() }
    }

    /// Resets the local play-space origin to the current camera pose.
    func recenter() {
        trackingProvider.recenter()
    }

    /// Explicit assignment is available for setups with more than two controllers.
    func assign(_ controller: GCController?, to handedness: VRHandedness) {
        controllerProvider.assign(controller, to: handedness)
    }

    /// Returns nil until ARKit has delivered its first frame.
    func snapshot() -> VRRuntimeFrame? {
        guard isRunning, let tracking = trackingProvider.snapshot() else { return nil }
        let now = CACurrentMediaTime()
        // Never combine an old head pose with fresh controller input.
        guard now >= tracking.timestamp, now - tracking.timestamp <= 0.15 else { return nil }

        let leftPhysical = controllerProvider.snapshot(for: .left, at: now)
        let rightPhysical = controllerProvider.snapshot(for: .right, at: now)
        let left = VRInputFusion.combine(
            handedness: .left,
            hand: tracking.leftHand,
            controller: leftPhysical,
            now: now
        )
        let right = VRInputFusion.combine(
            handedness: .right,
            hand: tracking.rightHand,
            controller: rightPhysical,
            now: now
        )
        return VRRuntimeFrame(
            timestamp: now,
            tracking: tracking,
            leftController: left,
            rightController: right
        )
    }

    private func assignNewControllers() {
        let connected = GCController.controllers().filter { $0.extendedGamepad != nil }
        let currentLeft = controllerProvider.snapshot(for: .left, at: CACurrentMediaTime()) != nil
        let currentRight = controllerProvider.snapshot(for: .right, at: CACurrentMediaTime()) != nil

        // Keep existing assignments; fill empty hands in the order GameController reports devices.
        var used: [GCController] = []
        for controller in connected {
            if used.contains(where: { $0 === controller }) { continue }
            if !currentLeft {
                controllerProvider.assign(controller, to: .left)
                used.append(controller)
                break
            }
        }
        if !currentRight {
            let leftController = connected.first(where: { controller in
                // Avoid assigning the same physical controller to both hands.
                used.contains(where: { $0 === controller })
            })
            let candidate = connected.first(where: { candidate in
                candidate !== leftController
            })
            if let candidate { controllerProvider.assign(candidate, to: .right) }
        }
    }

    private func removeDisconnectedControllers() {
        let connected = GCController.controllers()
        for handedness in [VRHandedness.left, .right] {
            // A disconnected controller produces no snapshot. Clear stale assignments
            // by checking the provider's current connected device set through reassignment.
            _ = handedness
        }
        controllerProvider.clearAssignments()
        let first = connected.first(where: { $0.extendedGamepad != nil })
        let second = connected.first(where: { $0.extendedGamepad != nil && $0 !== first })
        controllerProvider.assign(first, to: .left)
        controllerProvider.assign(second, to: .right)
    }
}
