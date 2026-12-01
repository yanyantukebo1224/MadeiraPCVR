import SwiftUI
import UIKit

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

    var body: some View {
        ZStack {
            Color.black.ignoresSafeArea()
            VRStereoSurface()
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

                TimelineView(.periodic(from: .now, by: 0.5)) { _ in
                    let running = wine_process_is_running() != 0
                    let probeLine = latestProbeLogLine()
                    VStack(spacing: 4) {
                        Text(VRRuntimeSession.shared.isTrackingAvailable ? "ARKit 6DoF: TRACKING" : "ARKit 6DoF: WAITING")
                            .font(.system(size: 12, weight: .bold, design: .monospaced))
                        Text("コントローラー: \(VRRuntimeSession.shared.connectedControllerCount)台 / Tracking: \(VRRuntimeSession.shared.isRunning ? "ON" : "OFF")")
                            .font(.system(size: 10, design: .monospaced))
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
            .padding()
        }
        .preferredColorScheme(.dark)
        .statusBarHidden()
        .interactiveDismissDisabled(wineSessionActive)
        .onAppear {
            // VRStereoSurface.makeUIView starts ARKit and the 16 ms tracking
            // publisher. Defer the optional launch callback one run-loop turn
            // so the Metal display link is installed before Wine begins.
            DispatchQueue.main.async {
                if onReady != nil { wineSessionActive = true }
                onReady?()
            }
        }
    }
}
