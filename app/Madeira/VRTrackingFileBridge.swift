import Foundation
import Darwin
import simd

/// Publishes the latest native tracking and controller sample to a small file-backed ABI
/// shared with the Windows OpenXR runtime running inside Wine in the same iOS process.
final class VRTrackingFileBridge {
    static let shared = VRTrackingFileBridge()

    private let lock = NSLock()
    private var descriptor: Int32 = -1
    private var sequence: UInt32 = 0
    private let byteCount = 92

    private init() {}

    /// Must be called before a Wine game process is launched so the guest inherits
    /// MADEIRA_VR_TRACKING_FILE. Wine's V: drive is scoped to the bridge directory.
    @discardableResult
    func prepare() -> Bool {
        lock.lock()
        defer { lock.unlock() }
        if descriptor >= 0 { return VRCompositorFrameBridge.shared.prepare() }

        let url = FileManager.default.temporaryDirectory
            .appendingPathComponent("madeira-vr-tracking.bin")
        let fd = Darwin.open(url.path, O_CREAT | O_RDWR | O_CLOEXEC, S_IRUSR | S_IWUSR)
        guard fd >= 0 else { return false }
        guard ftruncate(fd, off_t(byteCount)) == 0 else {
            Darwin.close(fd)
            return false
        }

        guard VRCompositorFrameBridge.shared.prepare() else {
            Darwin.close(fd)
            return false
        }

        descriptor = fd
        _ = setenv("MADEIRA_VR_TRACKING_DIR", url.deletingLastPathComponent().path, 1)
        _ = setenv("MADEIRA_VR_TRACKING_FILE", "V:\\madeira-vr-tracking.bin", 1)
        publishLocked(frame: nil)
        return true
    }

    func publish(_ frame: VRRuntimeFrame) {
        lock.lock()
        defer { lock.unlock() }
        guard descriptor >= 0 else { return }
        publishLocked(frame: frame)
    }

    func publishUnavailable() {
        lock.lock()
        defer { lock.unlock() }
        guard descriptor >= 0 else { return }
        publishLocked(frame: nil)
    }

    private func publishLocked(frame: VRRuntimeFrame?) {
        sequence &+= 1
        var data = Data()
        data.reserveCapacity(byteCount)

        append(UInt32(0x4D565231), to: &data) // "MVR1"
        append(UInt32(1), to: &data)
        append(sequence, to: &data)
        append(UInt32(frame == nil ? 0 : 1), to: &data)

        let timestamp = frame.map { Int64($0.timestamp * 1_000_000_000) } ?? 0
        append(timestamp, to: &data)

        let pose = frame?.tracking.headPose ?? .identity
        append(pose.position.x, to: &data)
        append(pose.position.y, to: &data)
        append(pose.position.z, to: &data)
        append(pose.orientation.imag.x, to: &data)
        append(pose.orientation.imag.y, to: &data)
        append(pose.orientation.imag.z, to: &data)
        append(pose.orientation.real, to: &data)

        appendController(frame?.leftController, to: &data)
        appendController(frame?.rightController, to: &data)

        guard data.count == byteCount else { return }
        _ = data.withUnsafeBytes { bytes in
            guard let base = bytes.baseAddress else { return -1 }
            return Darwin.pwrite(descriptor, base, bytes.count, 0)
        }
    }

    private func appendController(_ state: VRUnifiedControllerState?, to data: inout Data) {
        append(state?.buttons.rawValue ?? 0, to: &data)
        append(state?.trigger ?? 0, to: &data)
        append(state?.squeeze ?? 0, to: &data)
        append(state?.thumbstick.x ?? 0, to: &data)
        append(state?.thumbstick.y ?? 0, to: &data)
    }

    private func append<T: FixedWidthInteger>(_ value: T, to data: inout Data) {
        var littleEndian = value.littleEndian
        withUnsafeBytes(of: &littleEndian) { data.append(contentsOf: $0) }
    }

    private func append(_ value: Float, to data: inout Data) {
        append(value.bitPattern, to: &data)
    }

    deinit {
        if descriptor >= 0 { Darwin.close(descriptor) }
    }
}
