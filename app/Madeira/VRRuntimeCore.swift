import Foundation
import simd

/// Handedness is expressed in the runtime's coordinate system, not a game-specific mapping.
enum VRHandedness: String, Sendable {
    case left
    case right
}

/// A rigid pose in meters, using a right-handed coordinate system.
struct VRPose: Sendable {
    var position: SIMD3<Float>
    var orientation: simd_quatf

    static let identity = VRPose(
        position: .zero,
        orientation: simd_quatf(real: 1, imag: .zero)
    )
}

/// Source of the pose selected for a unified controller.
enum VRPoseSource: String, Sendable {
    case handTracking
    case trackedController
    case unavailable
}

/// A generic five-finger hand state. Finger curl values are normalized to 0...1.
struct VRHandState: Sendable {
    var pose: VRPose
    var fingerCurl: [Float]
    var confidence: Float
    var timestamp: TimeInterval

    init(
        pose: VRPose,
        fingerCurl: [Float],
        confidence: Float,
        timestamp: TimeInterval
    ) {
        self.pose = pose
        self.fingerCurl = Array(fingerCurl.prefix(5)).map { min(1, max(0, $0)) }
        self.confidence = min(1, max(0, confidence))
        self.timestamp = timestamp
    }
}

/// Buttons are intentionally semantic and independent of XInput/OpenXR numeric values.
struct VRControllerButtons: OptionSet, Sendable {
    let rawValue: UInt32

    static let primary      = Self(rawValue: 1 << 0)
    static let secondary    = Self(rawValue: 1 << 1)
    static let menu         = Self(rawValue: 1 << 2)
    static let stickClick   = Self(rawValue: 1 << 3)
    static let thumbrest    = Self(rawValue: 1 << 4)
    static let system       = Self(rawValue: 1 << 5)
}

/// Physical controls are kept separate from tracking so either source can be replaced.
struct VRPhysicalControllerState: Sendable {
    var handedness: VRHandedness
    var pose: VRPose?
    var buttons: VRControllerButtons
    var trigger: Float
    var squeeze: Float
    var thumbstick: SIMD2<Float>
    var timestamp: TimeInterval

    init(
        handedness: VRHandedness,
        pose: VRPose? = nil,
        buttons: VRControllerButtons = [],
        trigger: Float = 0,
        squeeze: Float = 0,
        thumbstick: SIMD2<Float> = .zero,
        timestamp: TimeInterval
    ) {
        self.handedness = handedness
        self.pose = pose
        self.buttons = buttons
        self.trigger = min(1, max(0, trigger))
        self.squeeze = min(1, max(0, squeeze))
        self.thumbstick = SIMD2(
            min(1, max(-1, thumbstick.x)),
            min(1, max(-1, thumbstick.y))
        )
        self.timestamp = timestamp
    }
}

/// The fused controller presented to applications through a future OpenXR action layer.
struct VRUnifiedControllerState: Sendable {
    var handedness: VRHandedness
    var pose: VRPose?
    var poseSource: VRPoseSource
    var buttons: VRControllerButtons
    var trigger: Float
    var squeeze: Float
    var thumbstick: SIMD2<Float>
    var fingerCurl: [Float]
    var timestamp: TimeInterval
}

/// A timestamp-consistent tracking sample from the headset.
struct VRTrackingFrame: Sendable {
    var timestamp: TimeInterval
    var headPose: VRPose
    var leftHand: VRHandState?
    var rightHand: VRHandState?

    func hand(_ handedness: VRHandedness) -> VRHandState? {
        handedness == .left ? leftHand : rightHand
    }
}

/// Combines hand-derived pose/fingers with physical-controller controls.
///
/// Hand tracking owns pose when it is recent and confident. The physical controller
/// owns buttons, trigger, squeeze and thumbstick. A tracked physical pose is used as
/// a fallback when the corresponding hand is not currently visible.
enum VRInputFusion {
    struct Configuration: Sendable {
        var maximumHandAge: TimeInterval = 0.12
        var maximumControllerAge: TimeInterval = 0.25
        var minimumHandConfidence: Float = 0.45
    }

    static func combine(
        handedness: VRHandedness,
        hand: VRHandState?,
        controller: VRPhysicalControllerState?,
        now: TimeInterval,
        configuration: Configuration = Configuration()
    ) -> VRUnifiedControllerState {
        let freshHand: VRHandState? = {
            guard let hand,
                  now >= hand.timestamp,
                  now - hand.timestamp <= configuration.maximumHandAge,
                  hand.confidence >= configuration.minimumHandConfidence else { return nil }
            return hand
        }()

        let freshController: VRPhysicalControllerState? = {
            guard let controller,
                  controller.handedness == handedness,
                  now >= controller.timestamp,
                  now - controller.timestamp <= configuration.maximumControllerAge else { return nil }
            return controller
        }()

        let pose = freshHand.map(\.pose) ?? freshController?.pose
        let source: VRPoseSource = freshHand != nil
            ? .handTracking
            : (freshController?.pose == nil ? .unavailable : .trackedController)

        return VRUnifiedControllerState(
            handedness: handedness,
            pose: pose,
            poseSource: source,
            buttons: freshController?.buttons ?? [],
            trigger: freshController?.trigger ?? 0,
            squeeze: freshController?.squeeze ?? 0,
            thumbstick: freshController?.thumbstick ?? .zero,
            fingerCurl: freshHand?.fingerCurl ?? [],
            timestamp: now
        )
    }
}
