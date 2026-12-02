import Foundation
import Darwin
import Metal
import simd

struct VRCompositorEyeFrame {
    let textureHandle: UInt64
    let arrayIndex: UInt32
    let rect: SIMD4<Int32> // x, y, width, height
    let orientation: SIMD4<Float> // x, y, z, w
    let position: SIMD3<Float>
    let fov: SIMD4<Float> // left, right, up, down
}

struct VRCompositorFrame {
    let sequence: UInt64
    let isActive: Bool
    let runtimeRestarted: Bool
    let displayTime: Int64
    let sharedEventHandle: UInt64
    let sharedEventValue: UInt64
    let eyes: [VRCompositorEyeFrame]
}

/// Reads the fixed-size, seqlock-protected frame packet written by the in-process
/// Windows OpenXR runtime. Texture handles are borrowed from DXMT swapchain
/// resources; the Objective-C shim takes a strong Metal reference before use.
final class VRCompositorFrameBridge {
    static let shared = VRCompositorFrameBridge()

    private static let byteCount = 204
    private let lock = NSLock()
    private var descriptor: Int32 = -1
    private var acknowledgementEvent: MTLSharedEvent?
    private var lastPresentedSequence: UInt64 = 0
    private var lastSeenSequence: UInt64 = 0
    private var inFlightSequence: UInt64 = 0
    private var lastObservedSequence: UInt64 = 0
    private var lastObservedDisplayTime: Int64 = 0

    private init() {}

    @discardableResult
    func prepare() -> Bool {
        lock.lock()
        defer { lock.unlock() }
        if descriptor >= 0 { return true }

        let url = FileManager.default.temporaryDirectory
            .appendingPathComponent("madeira-vr-compositor.bin")
        let fd = Darwin.open(url.path, O_CREAT | O_RDWR | O_CLOEXEC, S_IRUSR | S_IWUSR)
        guard fd >= 0 else { return false }
        guard ftruncate(fd, 0) == 0,
              ftruncate(fd, off_t(Self.byteCount)) == 0 else {
            Darwin.close(fd)
            return false
        }

        guard let device = MTLCreateSystemDefaultDevice(),
              let acknowledgementEvent = device.makeSharedEvent() else {
            Darwin.close(fd)
            return false
        }
        acknowledgementEvent.label = "Madeira OpenXR compositor acknowledgement"
        self.acknowledgementEvent = acknowledgementEvent
        // The raw Metal object handles below are valid only for the in-process
        // backend. Remote Metal handles belong to another address space.
        _ = unsetenv("DXMT_REMOTE_METAL")
        descriptor = fd
        let eventObject = acknowledgementEvent as AnyObject
        let eventHandle = UInt64(UInt(bitPattern: Unmanaged.passUnretained(eventObject).toOpaque()))
        _ = setenv("MADEIRA_VR_COMPOSITOR_ACK_EVENT", String(eventHandle), 1)
        _ = setenv("MADEIRA_VR_COMPOSITOR_FILE", "V:\\madeira-vr-compositor.bin", 1)
        _ = setenv("MADEIRA_OPENXR_D3D11_SWAPCHAIN_PREVIEW", "1", 1)
        return true
    }

    func snapshot() -> VRCompositorFrame? {
        lock.lock()
        defer { lock.unlock() }
        guard descriptor >= 0 else { return nil }

        var sequenceBefore: UInt64 = 0
        let beforeRead = withUnsafeMutableBytes(of: &sequenceBefore) {
            Darwin.pread(descriptor, $0.baseAddress, $0.count, 8)
        }
        guard beforeRead == MemoryLayout<UInt64>.size,
              sequenceBefore != 0, sequenceBefore & 1 == 0 else { return nil }

        var bytes = [UInt8](repeating: 0, count: Self.byteCount)
        let packetRead = bytes.withUnsafeMutableBytes {
            Darwin.pread(descriptor, $0.baseAddress, $0.count, 0)
        }
        guard packetRead == Self.byteCount else { return nil }

        var sequenceAfter: UInt64 = 0
        let afterRead = withUnsafeMutableBytes(of: &sequenceAfter) {
            Darwin.pread(descriptor, $0.baseAddress, $0.count, 8)
        }
        guard afterRead == MemoryLayout<UInt64>.size,
              sequenceBefore == sequenceAfter,
              sequenceAfter == Self.u64(bytes, 8),
              sequenceAfter == Self.u64(bytes, 196),
              Self.u32(bytes, 0) == 0x4D565246,
              Self.u32(bytes, 4) == 1,
              inFlightSequence == 0 else { return nil }

        let packetDisplayTime = Int64(bitPattern: Self.u64(bytes, 20))
        let runtimeRestarted = lastObservedSequence != 0 &&
            (sequenceAfter < lastObservedSequence ||
             (sequenceAfter == lastObservedSequence && packetDisplayTime > lastObservedDisplayTime))
        if runtimeRestarted {
            lastPresentedSequence = 0
            lastSeenSequence = 0
        }
        lastObservedSequence = sequenceAfter
        lastObservedDisplayTime = packetDisplayTime

        guard sequenceAfter != lastPresentedSequence,
              sequenceAfter != lastSeenSequence else { return nil }
        let flags = Self.u32(bytes, 16)
        if flags == 0 {
            lastSeenSequence = sequenceAfter
            return VRCompositorFrame(
                sequence: sequenceAfter,
                isActive: false,
                runtimeRestarted: runtimeRestarted,
                displayTime: packetDisplayTime,
                sharedEventHandle: 0,
                sharedEventValue: 0,
                eyes: []
            )
        }
        guard flags == 1, Self.u32(bytes, 32) == 2,
              Self.u64(bytes, 36) != 0 else { return nil }

        var eyes: [VRCompositorEyeFrame] = []
        eyes.reserveCapacity(2)
        for index in 0..<2 {
            let base = 52 + index * 72
            let rect = SIMD4<Int32>(
                Int32(bitPattern: Self.u32(bytes, base + 12)),
                Int32(bitPattern: Self.u32(bytes, base + 16)),
                Int32(bitPattern: Self.u32(bytes, base + 20)),
                Int32(bitPattern: Self.u32(bytes, base + 24))
            )
            let orientation = SIMD4<Float>(
                Self.f32(bytes, base + 28),
                Self.f32(bytes, base + 32),
                Self.f32(bytes, base + 36),
                Self.f32(bytes, base + 40)
            )
            let position = SIMD3<Float>(
                Self.f32(bytes, base + 44),
                Self.f32(bytes, base + 48),
                Self.f32(bytes, base + 52)
            )
            let fov = SIMD4<Float>(
                Self.f32(bytes, base + 56),
                Self.f32(bytes, base + 60),
                Self.f32(bytes, base + 64),
                Self.f32(bytes, base + 68)
            )
            eyes.append(VRCompositorEyeFrame(
                textureHandle: Self.u64(bytes, base),
                arrayIndex: Self.u32(bytes, base + 8),
                rect: rect,
                orientation: orientation,
                position: position,
                fov: fov
            ))
        }

        guard eyes.allSatisfy({ $0.textureHandle != 0 }) else { return nil }
        return VRCompositorFrame(
            sequence: sequenceAfter,
            isActive: true,
            runtimeRestarted: runtimeRestarted,
            displayTime: packetDisplayTime,
            sharedEventHandle: Self.u64(bytes, 36),
            sharedEventValue: Self.u64(bytes, 44),
            eyes: eyes
        )
    }

    @discardableResult
    func encodeAcknowledgement(for frame: VRCompositorFrame, on command: MTLCommandBuffer) -> Bool {
        guard frame.isActive, let acknowledgementEvent else { return false }
        lock.lock()
        guard inFlightSequence == 0 else {
            lock.unlock()
            return false
        }
        inFlightSequence = frame.sequence
        lock.unlock()

        let acknowledgementValue = frame.sequence
        command.encodeSignalEvent(acknowledgementEvent, value: acknowledgementValue)
        command.addCompletedHandler { [weak self] buffer in
            self?.completeFrame(
                sequence: frame.sequence,
                acknowledged: acknowledgementEvent.signaledValue >= acknowledgementValue
            )
        }
        return true
    }

    /// Acknowledge a frame that the compositor intentionally dropped before
    /// sampling any DXMT texture. This unblocks xrEndFrame and swapchain reuse
    /// while keeping the GPU-read acknowledgement semantics intact.
    @discardableResult
    func encodeDroppedFrameAcknowledgement(
        for frame: VRCompositorFrame,
        on command: MTLCommandBuffer
    ) -> Bool {
        guard frame.isActive, let acknowledgementEvent else { return false }
        lock.lock()
        guard inFlightSequence == 0 else {
            lock.unlock()
            return false
        }
        inFlightSequence = frame.sequence
        lock.unlock()

        let value = frame.sequence
        command.encodeSignalEvent(acknowledgementEvent, value: value)
        command.addCompletedHandler { [weak self] _ in
            self?.completeFrame(
                sequence: frame.sequence,
                acknowledged: acknowledgementEvent.signaledValue >= value
            )
        }
        return true
    }

    private func completeFrame(sequence: UInt64, acknowledged: Bool) {
        lock.lock()
        defer { lock.unlock() }
        guard inFlightSequence == sequence else { return }
        if acknowledged {
            lastPresentedSequence = sequence
        }
        inFlightSequence = 0
    }

    private static func u32(_ bytes: [UInt8], _ offset: Int) -> UInt32 {
        UInt32(bytes[offset]) |
        (UInt32(bytes[offset + 1]) << 8) |
        (UInt32(bytes[offset + 2]) << 16) |
        (UInt32(bytes[offset + 3]) << 24)
    }

    private static func u64(_ bytes: [UInt8], _ offset: Int) -> UInt64 {
        UInt64(u32(bytes, offset)) | (UInt64(u32(bytes, offset + 4)) << 32)
    }

    private static func f32(_ bytes: [UInt8], _ offset: Int) -> Float {
        Float(bitPattern: u32(bytes, offset))
    }

    deinit {
        if descriptor >= 0 { Darwin.close(descriptor) }
    }
}
