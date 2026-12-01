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
    let sequence: UInt32
    let displayTime: Int64
    let eyes: [VRCompositorEyeFrame]
}

/// Reads the fixed-size, seqlock-protected frame packet written by the in-process
/// Windows OpenXR runtime. Texture handles are borrowed from DXMT swapchain
/// resources; the Objective-C shim takes a strong Metal reference before use.
final class VRCompositorFrameBridge {
    static let shared = VRCompositorFrameBridge()

    private static let byteCount = 180
    private let lock = NSLock()
    private var descriptor: Int32 = -1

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
        guard ftruncate(fd, off_t(Self.byteCount)) == 0 else {
            Darwin.close(fd)
            return false
        }

        descriptor = fd
        _ = setenv("MADEIRA_VR_COMPOSITOR_FILE", "V:\\madeira-vr-compositor.bin", 1)
        _ = setenv("MADEIRA_OPENXR_D3D11_SWAPCHAIN_PREVIEW", "1", 1)
        return true
    }

    func snapshot() -> VRCompositorFrame? {
        lock.lock()
        defer { lock.unlock() }
        guard descriptor >= 0 else { return nil }

        var sequenceBefore: UInt32 = 0
        let beforeRead = withUnsafeMutableBytes(of: &sequenceBefore) {
            Darwin.pread(descriptor, $0.baseAddress, $0.count, 8)
        }
        guard beforeRead == MemoryLayout<UInt32>.size,
              sequenceBefore != 0, sequenceBefore & 1 == 0 else { return nil }

        var bytes = [UInt8](repeating: 0, count: Self.byteCount)
        let packetRead = bytes.withUnsafeMutableBytes {
            Darwin.pread(descriptor, $0.baseAddress, $0.count, 0)
        }
        guard packetRead == Self.byteCount else { return nil }

        var sequenceAfter: UInt32 = 0
        let afterRead = withUnsafeMutableBytes(of: &sequenceAfter) {
            Darwin.pread(descriptor, $0.baseAddress, $0.count, 8)
        }
        guard afterRead == MemoryLayout<UInt32>.size,
              sequenceBefore == sequenceAfter,
              sequenceAfter == Self.u32(bytes, 8),
              sequenceAfter == Self.u32(bytes, 176),
              Self.u32(bytes, 0) == 0x4D565246,
              Self.u32(bytes, 4) == 1,
              Self.u32(bytes, 12) == 1,
              Self.u32(bytes, 28) == 2 else { return nil }

        var eyes: [VRCompositorEyeFrame] = []
        eyes.reserveCapacity(2)
        for index in 0..<2 {
            let base = 32 + index * 72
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
            displayTime: Int64(bitPattern: Self.u64(bytes, 16)),
            eyes: eyes
        )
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
