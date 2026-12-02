import SwiftUI
import UIKit
import QuartzCore

/// Captures a three-finger tap without cancelling normal SwiftUI button touches.
private final class ThreeFingerTapCaptureView: UIView, UIGestureRecognizerDelegate {
    var onTripleTap: (() -> Void)?

    private var tripleTapRecognizer: UITapGestureRecognizer!
    private weak var attachedWindow: UIWindow?

    override init(frame: CGRect) {
        super.init(frame: frame)
        backgroundColor = .clear
        isOpaque = false
        isUserInteractionEnabled = false
        tripleTapRecognizer = UITapGestureRecognizer(target: self, action: #selector(handleTripleTap))
        tripleTapRecognizer.numberOfTouchesRequired = 3
        tripleTapRecognizer.numberOfTapsRequired = 1
        tripleTapRecognizer.cancelsTouchesInView = false
        tripleTapRecognizer.delegate = self
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    override func didMoveToWindow() {
        super.didMoveToWindow()
        if attachedWindow !== window {
            attachedWindow?.removeGestureRecognizer(tripleTapRecognizer)
            attachedWindow = window
            window?.addGestureRecognizer(tripleTapRecognizer)
        }
    }

    override func point(inside point: CGPoint, with event: UIEvent?) -> Bool { false }

    func gestureRecognizer(
        _ gestureRecognizer: UIGestureRecognizer,
        shouldRecognizeSimultaneouslyWith otherGestureRecognizer: UIGestureRecognizer
    ) -> Bool { true }

    @objc private func handleTripleTap() { onTripleTap?() }
}

private struct ThreeFingerTapOverlay: UIViewRepresentable {
    let onTripleTap: () -> Void

    func makeUIView(context: Context) -> ThreeFingerTapCaptureView {
        let view = ThreeFingerTapCaptureView(frame: .zero)
        view.onTripleTap = onTripleTap
        return view
    }

    func updateUIView(_ view: ThreeFingerTapCaptureView, context: Context) {
        view.onTripleTap = onTripleTap
    }
}

private struct VRStereoSurface: UIViewRepresentable {
    func makeUIView(context: Context) -> VRDiagnosticMetalView {
        let view = VRDiagnosticMetalView(frame: .zero)
        view.start()
        return view
    }

    func updateUIView(_ uiView: VRDiagnosticMetalView, context: Context) {}

    static func dismantleUIView(_ uiView: VRDiagnosticMetalView, coordinator: ()) {
        uiView.stopDisplay()
    }
}

/// Internal diagnostic screen opened with madeira://vr-test.
/// The SBS output is intended for a simple phone viewer and is not a calibrated headset profile.
struct VRTestScreen: View {
    var onReady: (() -> Void)? = nil
    var onLaunchProbe: (() -> Void)? = nil
    @Environment(\.dismiss) private var dismiss
    @State private var wineSessionActive = false
    @State private var didSignalReady = false
    @State private var trackingStartupTimedOut = false
    @State private var showDiagnostics = false
    @AppStorage("madeiraVRSteamLaunch") private var launchSteamInVR = false

    private func latestProbeLogLine() -> String? {
        guard let documents = FileManager.default.urls(
            for: .documentDirectory, in: .userDomainMask
        ).first else { return nil }
        let logURL = documents
            .appendingPathComponent("wine", isDirectory: true)
            .appendingPathComponent("drive_c", isDirectory: true)
            .appendingPathComponent("madeira-openxr-probe.log")
        guard let contents = try? String(contentsOf: logURL, encoding: .utf8) else {
            return nil
        }
        return contents.split(whereSeparator: \.isNewline).last.map(String.init)
    }

    private func waitForTracking(_ attemptsRemaining: Int = 80) {
        guard !didSignalReady else { return }
        if VRRuntimeSession.shared.snapshot() != nil {
            didSignalReady = true
            // Let the full-screen presentation and landscape geometry settle before
            // the Wine/JIT launch sequence starts touching the shared Metal surface.
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.25) {
                wineSessionActive = onReady != nil
                onReady?()
            }
        } else if attemptsRemaining > 0 {
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.1) {
                waitForTracking(attemptsRemaining - 1)
            }
        } else {
            trackingStartupTimedOut = true
        }
    }

    var body: some View {
        ZStack {
            Color.black.ignoresSafeArea()
            VRStereoSurface()
                .ignoresSafeArea()

            ThreeFingerTapOverlay {
                showDiagnostics.toggle()
            }
            .ignoresSafeArea()

            VStack(spacing: 12) {
                TimelineView(.periodic(from: .now, by: 0.5)) { _ in
                    let running = wine_process_is_running() != 0
                    HStack {
                        Button("閉じる") { dismiss() }
                            .font(.system(size: 15, weight: .semibold))
                            .padding(.horizontal, 14)
                            .padding(.vertical, 9)
                            .background(.ultraThinMaterial, in: Capsule())
                            .disabled(running)

                        Spacer(minLength: 8)

                        Menu {
                            if let onLaunchProbe {
                                Button {
                                    dismiss()
                                    DispatchQueue.main.asyncAfter(deadline: .now() + 0.35) {
                                        onLaunchProbe()
                                    }
                                } label: {
                                    Label("同梱OpenXRテストを起動", systemImage: "play.fill")
                                }
                                .disabled(running)
                            }

                            Toggle("SteamのOpenXRゲームをVR起動", isOn: $launchSteamInVR)

                            Button {
                                showDiagnostics.toggle()
                            } label: {
                                Label(
                                    showDiagnostics ? "診断情報を隠す" : "診断情報を表示",
                                    systemImage: "waveform.path.ecg"
                                )
                            }

                            Button {
                                VRRuntimeSession.shared.recenter()
                            } label: {
                                Label("正面を再設定", systemImage: "scope")
                            }

                            Button {
                                if VRRuntimeSession.shared.isRunning {
                                    VRRuntimeSession.shared.stop()
                                } else {
                                    _ = VRRuntimeSession.shared.start()
                                }
                            } label: {
                                Label(
                                    VRRuntimeSession.shared.isRunning ? "追跡停止" : "追跡再開",
                                    systemImage: VRRuntimeSession.shared.isRunning ? "pause.circle" : "play.circle"
                                )
                            }
                        } label: {
                            Label("VR操作", systemImage: "slider.horizontal.3")
                                .font(.system(size: 15, weight: .semibold))
                                .padding(.horizontal, 14)
                                .padding(.vertical, 9)
                                .background(.ultraThinMaterial, in: Capsule())
                        }
                    }
                    .onChange(of: running) { _, value in
                        wineSessionActive = value
                    }
                }

                Spacer()

                if showDiagnostics {
                    TimelineView(.periodic(from: .now, by: 0.5)) { _ in
                    let running = wine_process_is_running() != 0
                    let probeLine = latestProbeLogLine()
                    let frameAge = VRRuntimeSession.shared.snapshot().map {
                        max(0, CACurrentMediaTime() - $0.tracking.timestamp)
                    }
                    VStack(spacing: 4) {
                        Text(VRRuntimeSession.shared.isTrackingAvailable ? "ARKit 6DoF: TRACKING" : "ARKit 6DoF: WAITING")
                            .font(.system(size: 12, weight: .bold, design: .monospaced))
                        Text("コントローラー: \(VRRuntimeSession.shared.connectedControllerCount)台 / Tracking: \(VRRuntimeSession.shared.isRunning ? "ON" : "OFF")")
                            .font(.system(size: 10, design: .monospaced))
                        if trackingStartupTimedOut {
                            Text("ARKit追跡の準備が完了しませんでした。カメラ権限と周囲の明るさを確認してください。")
                                .font(.system(size: 10, design: .monospaced))
                                .lineLimit(3)
                        }
                        if running {
                            Text("OpenXRゲーム実行中 — 表示画面を閉じないでください")
                                .font(.system(size: 10, design: .monospaced))
                        }
                        if let probeLine {
                            Text(probeLine)
                                .font(.system(size: 10, design: .monospaced))
                                .lineLimit(2)
                        } else if let error = VRRuntimeSession.shared.lastTrackingError {
                            Text(error)
                                .font(.system(size: 10, design: .monospaced))
                                .lineLimit(2)
                        } else {
                            Text("左右眼 Metal 表示 / ARKit 6DoF")
                                .font(.system(size: 10, design: .monospaced))
                        }
                    }
                    .foregroundStyle(.white.opacity(0.9))
                    .padding(10)
                    .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 12))
                    }
                }
            }
            .padding()
        }
        .preferredColorScheme(.dark)
        .statusBarHidden()
        .interactiveDismissDisabled(wineSessionActive)
        .onAppear {
            VRInterfaceOrientationLock.setLocked(true)
            // VRStereoSurface.makeUIView starts ARKit and the Metal display link.
            // Do not launch Wine merely because the SwiftUI sheet appeared: wait
            // for a fresh, usable 6DoF sample from ARKit first.
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.45) {
                waitForTracking()
            }
        }
        .onDisappear {
            VRInterfaceOrientationLock.setLocked(false)
            if wine_process_is_running() == 0 {
                VRRuntimeSession.shared.stop()
            }
        }
    }
}
