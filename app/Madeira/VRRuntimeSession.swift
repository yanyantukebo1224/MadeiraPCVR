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

/// Owns iOS tracking/input providers and publishes coherent frames to the separate
/// Windows OpenXR runtime loaded inside Wine.
final class VRRuntimeSession {
    static let shared = VRRuntimeSession()
    private let trackingProvider: VRARKitTrackingProvider
    private let controllerProvider: VRGameControllerInputProvider
    private let lock = NSLock()
    private var running = false
    private var bridgePublisher: DispatchSourceTimer?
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
    var connectedControllerCount: Int {
        GCController.controllers().filter { $0.extendedGamepad != nil }.count
    }
    var lastTrackingError: String? { trackingProvider.lastError }

    /// Starts local ARKit tracking and observes GameController devices.
    @discardableResult
    func start() -> Bool {
        lock.lock()
        let alreadyRunning = running
        lock.unlock()
        if alreadyRunning {
            startBridgePublisher()
            return true
        }

        guard trackingProvider.start() else { return false }
        lock.lock()
        running = true
        lock.unlock()
        assignNewControllers()
        startBridgePublisher()
        return true
    }

    func stop() {
        lock.lock()
        let wasRunning = running
        running = false
        let publisher = bridgePublisher
        bridgePublisher = nil
        lock.unlock()
        publisher?.cancel()
        VRTrackingFileBridge.shared.publishUnavailable()
        if wasRunning { trackingProvider.stop() }
    }

    private func startBridgePublisher() {
        lock.lock()
        let alreadyPublishing = bridgePublisher != nil
        lock.unlock()
        if alreadyPublishing { return }

        _ = VRTrackingFileBridge.shared.prepare()
        let timer = DispatchSource.makeTimerSource(
            queue: DispatchQueue(label: "Madeira.VR.BridgePublisher", qos: .userInteractive)
        )
        timer.schedule(deadline: .now(), repeating: .milliseconds(16), leeway: .milliseconds(2))
        timer.setEventHandler { [weak self] in
            guard let self else { return }
            if let frame = self.snapshot() {
                VRTrackingFileBridge.shared.publish(frame)
            } else {
                VRTrackingFileBridge.shared.publishUnavailable()
            }
        }
        lock.lock()
        if bridgePublisher == nil {
            bridgePublisher = timer
            lock.unlock()
            timer.resume()
        } else {
            lock.unlock()
            timer.cancel()
        }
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
        guard isRunning, trackingProvider.isTrackingAvailable, let tracking = trackingProvider.snapshot() else { return nil }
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
        let left = controllerProvider.assignedController(for: .left)
        let right = controllerProvider.assignedController(for: .right)
        let leftConnected = left.flatMap { assigned in connected.first(where: { $0 === assigned }) }
        let rightConnected = right.flatMap { assigned in connected.first(where: { $0 === assigned }) }

        if leftConnected == nil {
            let rightIdentifier = rightConnected.map(ObjectIdentifier.init)
            let candidate = connected.first(where: { candidate in
                rightIdentifier != ObjectIdentifier(candidate)
            })
            controllerProvider.assign(candidate, to: .left)
        }
        if rightConnected == nil {
            let currentLeft = controllerProvider.assignedController(for: .left)
            let leftIdentifier = currentLeft.map(ObjectIdentifier.init)
            let candidate = connected.first(where: { candidate in
                leftIdentifier != ObjectIdentifier(candidate)
            })
            controllerProvider.assign(candidate, to: .right)
        }
    }

    private func removeDisconnectedControllers() {
        let connected = GCController.controllers().filter { $0.extendedGamepad != nil }
        for handedness in [VRHandedness.left, .right] {
            if let assigned = controllerProvider.assignedController(for: handedness),
               connected.contains(where: { $0 === assigned }) {
                continue
            }
            controllerProvider.assign(nil, to: handedness)
        }
        assignNewControllers()
    }
}
