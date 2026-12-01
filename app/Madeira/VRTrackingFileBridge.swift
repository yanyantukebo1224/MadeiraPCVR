import Foundation
import Darwin
import simd

/// Publishes the latest native tracking sample to a small file-backed ABI shared
/// with the Windows OpenXR runtime running inside Wine in the same iOS process.
final class VRTrackingFileBridge {
    static let shared = VRTrackingFileBridge()

    private let lock = NSLock()
    private var descriptor: Int32 = -1
    private var sequence: UInt32 = 0
    private let byteCount = 52

    private init() {}

    /// Must be called before a Wine game process is launched so the guest inherits
    /// MADEIRA_VR_TRACKING_FILE. Wine's Z: drive maps the iOS filesystem root.
    @discardableResult
    func prepare() -> Bool {
        lock.lock()
        defer { lock.unlock() }
        if descriptor >= 0 { return true }

        let url = FileManager.default.temporaryDirectory
            .appendingPathComponent("madeira-vr-tracking.bin")
        let fd = Darwin.open(url.path, O_CREAT | O_RDWR | O_CLOEXEC, S_IRUSR | S_IWUSR)
        guard fd >= 0 else { return false }
        guard ftruncate(fd, off_t(byteCount)) == 0 else {
            Darwin.close(fd)
            return false
        }

        descriptor = fd
        let guestPath = "Z:" + url.path.replacingOccurrences(of: "/", with: "\\")
        _ = setenv("MADEIRA_VR_TRACKING_FILE", guestPath, 1)
        publishLocked(frame: nil, trackingAvailable: false)
        return true
    }

    func publish(_ frame: VRTrackingFrame, trackingAvailable: Bool) {
        lock.lock()
        defer { lock.unlock() }
        guard descriptor >= 0 else { return }
        publishLocked(frame: frame, trackingAvailable: trackingAvailable)
    }

    func publishUnavailable() {
        lock.lock()
        defer { lock.unlock() }
        guard descriptor >= 0 else { return }
        publishLocked(frame: nil, trackingAvailable: false)
    }

    private func publishLocked(frame: VRTrackingFrame?, trackingAvailable: Bool) {
        sequence &+= 1
        var data = Data()
        data.reserveCapacity(byteCount)

        append(UInt32(0x4D565231), to: &data) // "MVR1"
        append(UInt32(1), to: &data)
        append(sequence, to: &data)
        append(UInt32(trackingAvailable ? 1 : 0), to: &data)

        let timestamp = frame.map { Int64($0.timestamp * 1_000_000_000) } ?? 0
        append(timestamp, to: &data)

        let position = frame?.headPose.position ?? .zero
        let orientation = frame?.headPose.orientation ?? simd_quatf(real: 1, imag: .zero)
        append(position.x, to: &data)
        append(position.y, to: &data)
        append(position.z, to: &data)
        append(orientation.imag.x, to: &data)
        append(orientation.imag.y, to: &data)
        append(orientation.imag.z, to: &data)
        append(orientation.real, to: &data)

        guard data.count == byteCount else { return }
        _ = data.withUnsafeBytes { bytes in
            guard let base = bytes.baseAddress else { return -1 }
            return Darwin.pwrite(descriptor, base, bytes.count, 0)
        }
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
