import Foundation
import Metal
import QuartzCore
import simd
import UIKit

/// Two independently rendered eye images composed side-by-side for a phone viewer.
/// The scene is deliberately diagnostic; game swapchain images are connected by
/// the OpenXR graphics bridge, not by copying this preview scene.
final class VRStereoRenderer {
    private struct Vertex {
        var position: SIMD4<Float>
        var color: SIMD4<Float>
    }

    private struct Uniforms {
        var mvp: simd_float4x4
    }

    private let device: MTLDevice
    private let queue: MTLCommandQueue
    private let scenePipeline: MTLRenderPipelineState
    private let compositePipeline: MTLRenderPipelineState
    private let sampler: MTLSamplerState
    private var leftEye: MTLTexture?
    private var rightEye: MTLTexture?
    private var gameTextureCache: [UInt64: MTLTexture] = [:]
    private var gameTextureViewCache: [String: MTLTexture] = [:]
    private var gameSharedEventHandle: UInt64 = 0
    private var gameSharedEvent: MTLSharedEvent?
    private var cachedGameOutput: MTLTexture?
    private var eyeSize = CGSize.zero
    private let vertices: [Vertex]

    var interpupillaryDistance: Float = 0.064
    var horizontalFieldOfView: Float = .pi / 2

    init?(layer: CAMetalLayer) {
        guard let device = MTLCreateSystemDefaultDevice(),
              let queue = device.makeCommandQueue() else { return nil }
        self.device = device
        self.queue = queue
        layer.device = device
        layer.pixelFormat = .bgra8Unorm
        layer.framebufferOnly = false
        layer.contentsScale = UIScreen.main.scale

        let source = Self.shaderSource
        guard let library = try? device.makeLibrary(source: source, options: nil),
              let sceneVertex = library.makeFunction(name: "vr_scene_vertex"),
              let sceneFragment = library.makeFunction(name: "vr_scene_fragment"),
              let compositeVertex = library.makeFunction(name: "vr_composite_vertex"),
              let compositeFragment = library.makeFunction(name: "vr_composite_fragment") else {
            return nil
        }

        let sceneDescriptor = MTLRenderPipelineDescriptor()
        sceneDescriptor.vertexFunction = sceneVertex
        sceneDescriptor.fragmentFunction = sceneFragment
        sceneDescriptor.colorAttachments[0].pixelFormat = .bgra8Unorm
        guard let scenePipeline = try? device.makeRenderPipelineState(descriptor: sceneDescriptor) else {
            return nil
        }
        self.scenePipeline = scenePipeline

        let compositeDescriptor = MTLRenderPipelineDescriptor()
        compositeDescriptor.vertexFunction = compositeVertex
        compositeDescriptor.fragmentFunction = compositeFragment
        compositeDescriptor.colorAttachments[0].pixelFormat = .bgra8Unorm
        guard let compositePipeline = try? device.makeRenderPipelineState(descriptor: compositeDescriptor) else {
            return nil
        }
        self.compositePipeline = compositePipeline

        let samplerDescriptor = MTLSamplerDescriptor()
        samplerDescriptor.minFilter = .linear
        samplerDescriptor.magFilter = .linear
        guard let sampler = device.makeSamplerState(descriptor: samplerDescriptor) else { return nil }
        self.sampler = sampler
        self.vertices = Self.makeDiagnosticGrid()
    }

    func resize(to drawableSize: CGSize) {
        let width = max(2, Int(drawableSize.width) / 2)
        let height = max(2, Int(drawableSize.height))
        let size = CGSize(width: width, height: height)
        guard size != eyeSize || leftEye == nil || rightEye == nil else { return }

        let descriptor = MTLTextureDescriptor.texture2DDescriptor(
            pixelFormat: .bgra8Unorm,
            width: width,
            height: height,
            mipmapped: false
        )
        descriptor.storageMode = .private
        descriptor.usage = [.renderTarget, .shaderRead]
        leftEye = device.makeTexture(descriptor: descriptor)
        rightEye = device.makeTexture(descriptor: descriptor)
        eyeSize = size
    }

    func draw(to layer: CAMetalLayer, frame: VRRuntimeFrame?, gameFrame: VRCompositorFrame? = nil) {
        if let gameFrame {
            if gameFrame.runtimeRestarted {
                cachedGameOutput = nil
                gameTextureCache.removeAll()
                gameTextureViewCache.removeAll()
                gameSharedEventHandle = 0
                gameSharedEvent = nil
            }
            if gameFrame.isActive {
                drawGameFrame(to: layer, frame: gameFrame)
                return
            }
            cachedGameOutput = nil
            gameTextureCache.removeAll()
            gameTextureViewCache.removeAll()
        }
        if cachedGameOutput != nil {
            drawCachedGameOutput(to: layer)
            return
        }
        guard let drawable = layer.nextDrawable(),
              let leftEye, let rightEye,
              let command = queue.makeCommandBuffer() else { return }

        let pose = frame?.tracking.headPose ?? .identity
        let aspect = Float(eyeSize.width / max(eyeSize.height, 1))
        let projection = Self.projection(
            horizontalFOV: horizontalFieldOfView,
            aspect: aspect,
            near: 0.05,
            far: 50
        )

        renderEye(
            texture: leftEye,
            pose: pose,
            eyeOffset: -interpupillaryDistance * 0.5,
            projection: projection,
            command: command
        )
        renderEye(
            texture: rightEye,
            pose: pose,
            eyeOffset: interpupillaryDistance * 0.5,
            projection: projection,
            command: command
        )
        composite(left: leftEye, right: rightEye, drawable: drawable, command: command)
        command.present(drawable)
        command.commit()
    }

    /// Samples each DXMT swapchain image once into an app-owned SBS texture.
    /// The source image can be acknowledged and reused after this pass; later
    /// display refreshes only blit the cached SBS result.
    private func drawGameFrame(to layer: CAMetalLayer, frame: VRCompositorFrame) {
        guard frame.eyes.count == 2 else {
            acknowledgeDroppedFrame(frame, reason: "projection did not contain two eyes")
            return
        }
        guard let drawable = layer.nextDrawable() else {
            acknowledgeDroppedFrame(frame, reason: "CAMetalLayer returned no drawable")
            return
        }
        guard let command = queue.makeCommandBuffer() else {
            NSLog("Madeira VR: unable to allocate a Metal command buffer for OpenXR frame %llu", frame.sequence)
            return
        }
        guard let sharedEvent = resolveSharedEvent(frame.sharedEventHandle) else {
            acknowledgeDroppedFrame(frame, reason: "DXMT shared-event import failed")
            return
        }
        guard let left = resolveGameTexture(frame.eyes[0]),
              let right = resolveGameTexture(frame.eyes[1]) else {
            acknowledgeDroppedFrame(frame, reason: "DXMT eye-texture import failed")
            return
        }
        guard let output = cachedGameOutputTexture(matching: drawable.texture) else {
            acknowledgeDroppedFrame(frame, reason: "could not allocate compositor output texture")
            return
        }

        command.encodeWaitForEvent(sharedEvent, value: frame.sharedEventValue)

        let activeHandles = Set(frame.eyes.map(\\.textureHandle))
        gameTextureCache = gameTextureCache.filter { activeHandles.contains($0.key) }
        gameTextureViewCache = gameTextureViewCache.filter { key, _ in
            activeHandles.contains { key.hasPrefix(String($0) + ":") }
        }

        let pass = MTLRenderPassDescriptor()
        pass.colorAttachments[0].texture = output
        pass.colorAttachments[0].loadAction = .clear
        pass.colorAttachments[0].storeAction = .store
        pass.colorAttachments[0].clearColor = MTLClearColor(red: 0, green: 0, blue: 0, alpha: 1)
        guard let encoder = command.makeRenderCommandEncoder(descriptor: pass) else {
            acknowledgeDroppedFrame(frame, reason: "could not create stereo render encoder")
            return
        }
        encoder.setRenderPipelineState(compositePipeline)
        encoder.setFragmentSamplerState(sampler, index: 0)
        compositeGameEye(frame.eyes[0], texture: left, eye: 0, encoder: encoder)
        compositeGameEye(frame.eyes[1], texture: right, eye: 1, encoder: encoder)
        encoder.endEncoding()

        guard let blit = command.makeBlitCommandEncoder() else {
            acknowledgeDroppedFrame(frame, reason: "could not create drawable blit encoder")
            return
        }
        blit.copy(
            from: output,
            sourceSlice: 0,
            sourceLevel: 0,
            sourceOrigin: MTLOrigin(x: 0, y: 0, z: 0),
            sourceSize: MTLSize(width: output.width, height: output.height, depth: 1),
            to: drawable.texture,
            destinationSlice: 0,
            destinationLevel: 0,
            destinationOrigin: MTLOrigin(x: 0, y: 0, z: 0)
        )
        blit.endEncoding()
        guard VRCompositorFrameBridge.shared.encodeAcknowledgement(for: frame, on: command) else {
            NSLog("Madeira VR: could not queue presentation ACK for OpenXR frame %llu", frame.sequence)
            return
        }
        command.present(drawable)
        command.commit()
    }

    /// If a source cannot be imported or the presentation surface is temporarily
    /// unavailable, release the OpenXR producer's single-slot mailbox without
    /// reading its swapchain texture. This is a safe dropped frame, not a fake
    /// presentation: no source GPU work is pending, so the ACK may be signalled
    /// immediately on the app's Metal queue.
    private func acknowledgeDroppedFrame(_ frame: VRCompositorFrame, reason: String) {
        guard let command = queue.makeCommandBuffer(),
              VRCompositorFrameBridge.shared.encodeDroppedFrameAcknowledgement(
                for: frame,
                on: command
              ) else {
            NSLog("Madeira VR: dropped OpenXR frame %llu but could not ACK it (%@)",
                  frame.sequence, reason)
            return
        }
        NSLog("Madeira VR: dropped OpenXR frame %llu (%@)", frame.sequence, reason)
        command.commit()
    }

    private func cachedGameOutputTexture(matching drawable: MTLTexture) -> MTLTexture? {
        if let cachedGameOutput,
           cachedGameOutput.width == drawable.width,
           cachedGameOutput.height == drawable.height,
           cachedGameOutput.pixelFormat == drawable.pixelFormat {
            return cachedGameOutput
        }
        let descriptor = MTLTextureDescriptor.texture2DDescriptor(
            pixelFormat: drawable.pixelFormat,
            width: drawable.width,
            height: drawable.height,
            mipmapped: false
        )
        descriptor.storageMode = .private
        descriptor.usage = [.renderTarget, .shaderRead]
        guard let texture = device.makeTexture(descriptor: descriptor) else { return nil }
        cachedGameOutput = texture
        return texture
    }

    private func drawCachedGameOutput(to layer: CAMetalLayer) {
        guard let cachedGameOutput,
              let drawable = layer.nextDrawable(),
              cachedGameOutput.width == drawable.texture.width,
              cachedGameOutput.height == drawable.texture.height,
              cachedGameOutput.pixelFormat == drawable.texture.pixelFormat,
              let command = queue.makeCommandBuffer(),
              let blit = command.makeBlitCommandEncoder() else { return }
        blit.copy(
            from: cachedGameOutput,
            sourceSlice: 0,
            sourceLevel: 0,
            sourceOrigin: MTLOrigin(x: 0, y: 0, z: 0),
            sourceSize: MTLSize(width: cachedGameOutput.width, height: cachedGameOutput.height, depth: 1),
            to: drawable.texture,
            destinationSlice: 0,
            destinationLevel: 0,
            destinationOrigin: MTLOrigin(x: 0, y: 0, z: 0)
        )
        blit.endEncoding()
        command.present(drawable)
        command.commit()
    }

    private func resolveSharedEvent(_ handle: UInt64) -> MTLSharedEvent? {
        guard handle != 0 else { return nil }
        if handle == gameSharedEventHandle, let gameSharedEvent {
            return gameSharedEvent
        }
        if gameSharedEventHandle != 0 {
            gameTextureCache.removeAll()
            gameTextureViewCache.removeAll()
            cachedGameOutput = nil
        }
        guard let imported = madeira_vr_copy_metal_shared_event(handle) else { return nil }
        gameSharedEventHandle = handle
        gameSharedEvent = imported
        return imported
    }

    private func resolveGameTexture(_ eye: VRCompositorEyeFrame) -> MTLTexture? {
        guard eye.textureHandle != 0 else { return nil }
        let base: MTLTexture
        if let cached = gameTextureCache[eye.textureHandle] {
            base = cached
        } else {
            guard let imported = madeira_vr_copy_metal_texture(eye.textureHandle) else { return nil }
            gameTextureCache[eye.textureHandle] = imported
            base = imported
        }

        guard Int(eye.arrayIndex) < base.arrayLength else { return nil }
        if base.textureType == .type2D && eye.arrayIndex == 0 {
            return base
        }
        let key = "\(eye.textureHandle):\(eye.arrayIndex)"
        if let cached = gameTextureViewCache[key] { return cached }
        let slice = Int(eye.arrayIndex)
        guard let view = base.makeTextureView(
            pixelFormat: base.pixelFormat,
            textureType: .type2D,
            levels: 0..<1,
            slices: slice..<(slice + 1)
        ) else { return nil }
        gameTextureViewCache[key] = view
        return view
    }

    private func compositeGameEye(
        _ eyeFrame: VRCompositorEyeFrame,
        texture: MTLTexture,
        eye: UInt32,
        encoder: MTLRenderCommandEncoder
    ) {
        let rect = eyeFrame.rect
        let uvRect = SIMD4<Float>(
            Float(rect.x) / Float(texture.width),
            Float(rect.y) / Float(texture.height),
            Float(rect.z) / Float(texture.width),
            Float(rect.w) / Float(texture.height)
        )
        var eyeIndex = eye
        var uvRectCopy = uvRect
        encoder.setVertexBytes(&eyeIndex, length: MemoryLayout<UInt32>.size, index: 0)
        encoder.setVertexBytes(&uvRectCopy, length: MemoryLayout<SIMD4<Float>>.stride, index: 1)
        encoder.setFragmentTexture(texture, index: 0)
        encoder.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 6)
    }

    private func renderEye(
        texture: MTLTexture,
        pose: VRPose,
        eyeOffset: Float,
        projection: simd_float4x4,
        command: MTLCommandBuffer
    ) {
        let eyeRotation = simd_float4x4(pose.orientation)
        let eyeTranslation = pose.position + simd_act(
            pose.orientation,
            SIMD3<Float>(eyeOffset, 0, 0)
        )
        var worldFromEye = eyeRotation
        worldFromEye.columns.3 = SIMD4<Float>(eyeTranslation.x, eyeTranslation.y, eyeTranslation.z, 1)
        let uniforms = Uniforms(mvp: projection * simd_inverse(worldFromEye))

        let pass = MTLRenderPassDescriptor()
        pass.colorAttachments[0].texture = texture
        pass.colorAttachments[0].loadAction = .clear
        pass.colorAttachments[0].storeAction = .store
        pass.colorAttachments[0].clearColor = MTLClearColor(red: 0.025, green: 0.035, blue: 0.06, alpha: 1)

        guard let encoder = command.makeRenderCommandEncoder(descriptor: pass) else { return }
        encoder.setRenderPipelineState(scenePipeline)
        vertices.withUnsafeBufferPointer { buffer in
            if let baseAddress = buffer.baseAddress {
                encoder.setVertexBytes(
                    UnsafeRawPointer(baseAddress),
                    length: MemoryLayout<Vertex>.stride * buffer.count,
                    index: 0
                )
            }
        }
        var uniformsCopy = uniforms
        encoder.setVertexBytes(&uniformsCopy, length: MemoryLayout<Uniforms>.stride, index: 1)
        encoder.drawPrimitives(type: .line, vertexStart: 0, vertexCount: vertices.count)
        encoder.endEncoding()
    }

    private func composite(
        left: MTLTexture,
        right: MTLTexture,
        drawable: CAMetalDrawable,
        command: MTLCommandBuffer
    ) {
        let pass = MTLRenderPassDescriptor()
        pass.colorAttachments[0].texture = drawable.texture
        pass.colorAttachments[0].loadAction = .clear
        pass.colorAttachments[0].storeAction = .store
        pass.colorAttachments[0].clearColor = MTLClearColor(red: 0, green: 0, blue: 0, alpha: 1)
        guard let encoder = command.makeRenderCommandEncoder(descriptor: pass) else { return }
        encoder.setRenderPipelineState(compositePipeline)
        encoder.setFragmentSamplerState(sampler, index: 0)

        var eye: UInt32 = 0
        var uvRect = SIMD4<Float>(0, 0, 1, 1)
        encoder.setVertexBytes(&eye, length: MemoryLayout<UInt32>.size, index: 0)
        encoder.setVertexBytes(&uvRect, length: MemoryLayout<SIMD4<Float>>.stride, index: 1)
        encoder.setFragmentTexture(left, index: 0)
        encoder.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 6)

        eye = 1
        encoder.setVertexBytes(&eye, length: MemoryLayout<UInt32>.size, index: 0)
        encoder.setVertexBytes(&uvRect, length: MemoryLayout<SIMD4<Float>>.stride, index: 1)
        encoder.setFragmentTexture(right, index: 0)
        encoder.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 6)
        encoder.endEncoding()
    }

    private static func projection(
        horizontalFOV: Float,
        aspect: Float,
        near: Float,
        far: Float
    ) -> simd_float4x4 {
        let halfWidth = tan(horizontalFOV * 0.5)
        let halfHeight = halfWidth / max(aspect, 0.01)
        let x = 1 / halfWidth
        let y = 1 / halfHeight
        let z = far / (near - far)
        return simd_float4x4(columns: (
            SIMD4<Float>(x, 0, 0, 0),
            SIMD4<Float>(0, y, 0, 0),
            SIMD4<Float>(0, 0, z, -1),
            SIMD4<Float>(0, 0, near * z, 0)
        ))
    }

    private static func makeDiagnosticGrid() -> [Vertex] {
        var result: [Vertex] = []
        let grid = SIMD4<Float>(0.18, 0.34, 0.48, 1)
        let axisX = SIMD4<Float>(0.95, 0.28, 0.25, 1)
        let axisZ = SIMD4<Float>(0.25, 0.8, 0.42, 1)
        func addLine(_ a: SIMD3<Float>, _ b: SIMD3<Float>, _ color: SIMD4<Float>) {
            result.append(Vertex(position: SIMD4(a.x, a.y, a.z, 1), color: color))
            result.append(Vertex(position: SIMD4(b.x, b.y, b.z, 1), color: color))
        }

        for i in -10...10 {
            let p = Float(i) * 0.5
            addLine(SIMD3(p, -1.5, -1), SIMD3(p, -1.5, -11), grid)
            addLine(SIMD3(-5, -1.5, -1 - p), SIMD3(5, -1.5, -1 - p), grid)
        }
        addLine(SIMD3(-5, -1.5, -2), SIMD3(5, -1.5, -2), axisX)
        addLine(SIMD3(0, -1.5, -1), SIMD3(0, -1.5, -11), axisZ)
        addLine(SIMD3(0, -1.5, -3), SIMD3(0, 1.5, -3), SIMD4(0.35, 0.55, 1, 1))
        return result
    }

    private static let shaderSource = """
    #include <metal_stdlib>
    using namespace metal;

    struct VRVertex { float4 position; float4 color; };
    struct VRUniforms { float4x4 mvp; };
    struct VRStage { float4 position [[position]]; float4 color; };

    vertex VRStage vr_scene_vertex(
        uint id [[vertex_id]],
        const device VRVertex *vertices [[buffer(0)]],
        constant VRUniforms &uniforms [[buffer(1)]]
    ) {
        VRStage out;
        out.position = uniforms.mvp * vertices[id].position;
        out.color = vertices[id].color;
        return out;
    }

    fragment float4 vr_scene_fragment(VRStage in [[stage_in]]) {
        return in.color;
    }

    struct CompositeStage {
        float4 position [[position]];
        float2 uv;
    };

    vertex CompositeStage vr_composite_vertex(
        uint id [[vertex_id]],
        constant uint &eye [[buffer(0)]],
        constant float4 &uvRect [[buffer(1)]]
    ) {
        const float2 leftPositions[6] = {
            float2(-1,-1), float2(0,-1), float2(0,1),
            float2(-1,-1), float2(0,1), float2(-1,1)
        };
        const float2 rightPositions[6] = {
            float2(0,-1), float2(1,-1), float2(1,1),
            float2(0,-1), float2(1,1), float2(0,1)
        };
        const float2 uvs[6] = {
            float2(0,1), float2(1,1), float2(1,0),
            float2(0,1), float2(1,0), float2(0,0)
        };
        CompositeStage out;
        out.position = float4(eye == 0 ? leftPositions[id] : rightPositions[id], 0, 1);
        out.uv = uvRect.xy + uvs[id] * uvRect.zw;
        return out;
    }

    fragment float4 vr_composite_fragment(
        CompositeStage in [[stage_in]],
        texture2d<float> eyeTexture [[texture(0)]],
        sampler textureSampler [[sampler(0)]]
    ) {
        return eyeTexture.sample(textureSampler, in.uv);
    }
    """
}

/// UIView owns the display link and the CAMetalLayer used for the phone's SBS preview.
final class VRDiagnosticMetalView: UIView {
    override class var layerClass: AnyClass { CAMetalLayer.self }
    private var metalLayer: CAMetalLayer { layer as! CAMetalLayer }
    private var renderer: VRStereoRenderer?
    private var displayLink: CADisplayLink?
    private var hasStartedTracking = false

    override init(frame: CGRect) {
        super.init(frame: frame)
        backgroundColor = .black
        contentScaleFactor = UIScreen.main.scale
        renderer = VRStereoRenderer(layer: metalLayer)
        metalLayer.drawableSize = CGSize(
            width: bounds.width * contentScaleFactor,
            height: bounds.height * contentScaleFactor
        )
    }

    required init?(coder: NSCoder) { fatalError("init(coder:) has not been implemented") }

    override func layoutSubviews() {
        super.layoutSubviews()
        metalLayer.drawableSize = CGSize(
            width: bounds.width * contentScaleFactor,
            height: bounds.height * contentScaleFactor
        )
        renderer?.resize(to: metalLayer.drawableSize)
    }

    func start() {
        guard displayLink == nil else { return }
        hasStartedTracking = VRRuntimeSession.shared.start()
        let link = CADisplayLink(target: self, selector: #selector(drawFrame))
        link.preferredFrameRateRange = CAFrameRateRange(minimum: 60, maximum: 120, preferred: 60)
        link.add(to: .main, forMode: .common)
        displayLink = link
    }

    func stopDisplay() {
        displayLink?.invalidate()
        displayLink = nil
    }

    func stop() {
        stopDisplay()
        if hasStartedTracking { VRRuntimeSession.shared.stop() }
        hasStartedTracking = false
    }

    @objc private func drawFrame() {
        renderer?.resize(to: metalLayer.drawableSize)
        renderer?.draw(
            to: metalLayer,
            frame: VRRuntimeSession.shared.snapshot(),
            gameFrame: VRCompositorFrameBridge.shared.snapshot()
        )
    }

    deinit {
        displayLink?.invalidate()
    }
}
