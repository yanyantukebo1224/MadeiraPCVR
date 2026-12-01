import Foundation
import ARKit
import simd

/// ARKit-backed head tracker. The output is expressed relative to the pose at
/// the most recent start/recenter, so callers receive a stable local play space.
final class VRARKitTrackingProvider: NSObject, ARSessionDelegate {
    private let session = ARSession()
    private let sessionQueue = DispatchQueue(label: "Madeira.VR.ARSession", qos: .userInteractive)
    private let lock = NSLock()

    private var referenceTransform: simd_float4x4?
    private var latest: VRTrackingFrame?
    private var trackingAvailable = false
    private var lastErrorDescription: String?

    var isSupported: Bool {
        ARWorldTrackingConfiguration.isSupported
    }

    var isTrackingAvailable: Bool {
        lock.lock()
        defer { lock.unlock() }
        return trackingAvailable
    }

    var lastError: String? {
        lock.lock()
        defer { lock.unlock() }
        return lastErrorDescription
    }

    override init() {
        super.init()
        session.delegateQueue = sessionQueue
        session.delegate = self
    }

    /// Starts world tracking. Returns false on devices without ARKit world tracking.
    @discardableResult
    func start() -> Bool {
        guard isSupported else { return false }

        let configuration = ARWorldTrackingConfiguration()
        configuration.worldAlignment = .gravity
        configuration.planeDetection = []
        configuration.isAutoFocusEnabled = true

        let formats = ARWorldTrackingConfiguration.supportedVideoFormats
        if let selected = formats
            .filter({ $0.framesPerSecond >= 60 })
            .min(by: {
                $0.imageResolution.width * $0.imageResolution.height <
                $1.imageResolution.width * $1.imageResolution.height
            }) {
            configuration.videoFormat = selected
        }

        _ = VRTrackingFileBridge.shared.prepare()
        sessionQueue.async { [weak self] in
            guard let self else { return }
            self.lock.lock()
            self.referenceTransform = nil
            self.latest = nil
            self.trackingAvailable = false
            self.lastErrorDescription = nil
            self.lock.unlock()
            self.session.run(configuration, options: [.resetTracking, .removeExistingAnchors])
        }
        return true
    }

    func stop() {
        sessionQueue.async { [weak self] in
            guard let self else { return }
            self.session.pause()
            self.lock.lock()
            self.trackingAvailable = false
            self.latest = nil
            self.lock.unlock()
            VRTrackingFileBridge.shared.publishUnavailable()
        }
    }

    /// Makes the current head pose the new origin without restarting the camera session.
    func recenter() {
        sessionQueue.async { [weak self] in
            guard let self, let frame = self.session.currentFrame else { return }
            self.lock.lock()
            self.referenceTransform = frame.camera.transform
            self.lock.unlock()
        }
    }

    func snapshot() -> VRTrackingFrame? {
        lock.lock()
        defer { lock.unlock() }
        return latest
    }

    func session(_ session: ARSession, didUpdate frame: ARFrame) {
        let transform = frame.camera.transform

        lock.lock()
        if referenceTransform == nil {
            referenceTransform = transform
        }
        let reference = referenceTransform ?? matrix_identity_float4x4
        lock.unlock()

        let localTransform = simd_inverse(reference) * transform
        let translation = localTransform.columns.3
        let orientation = simd_normalize(simd_quatf(localTransform))
        let pose = VRPose(
            position: SIMD3<Float>(translation.x, translation.y, translation.z),
            orientation: orientation
        )
        let trackingFrame = VRTrackingFrame(
            timestamp: frame.timestamp,
            headPose: pose,
            leftHand: nil,
            rightHand: nil
        )

        let available = frame.camera.trackingState == .normal
        lock.lock()
        latest = trackingFrame
        trackingAvailable = available
        lock.unlock()
        VRTrackingFileBridge.shared.publish(trackingFrame, trackingAvailable: available)
    }

    func session(_ session: ARSession, didFailWithError error: Error) {
        lock.lock()
        lastErrorDescription = error.localizedDescription
        trackingAvailable = false
        lock.unlock()
        VRTrackingFileBridge.shared.publishUnavailable()
    }

    func sessionWasInterrupted(_ session: ARSession) {
        lock.lock()
        trackingAvailable = false
        lock.unlock()
        VRTrackingFileBridge.shared.publishUnavailable()
    }

    func sessionInterruptionEnded(_ session: ARSession) {
        start()
    }
}
