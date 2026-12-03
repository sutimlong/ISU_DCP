import AppKit
import DCPMakerKit
import SwiftUI

/// `DCPMaker --snapshot <dir> [--project <file>]`: draws every screen into
/// PNG files, in light and dark, without showing a window on screen. Used to
/// check the interface where nobody can look at it.
@MainActor
enum Snapshot {
  static let window = CGSize(width: 1180, height: 800)

  static func render(into dir: URL) async {
    try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
    for w in NSApp.windows { w.orderOut(nil) }
    let args = CommandLine.arguments
    let project = args.firstIndex(of: "--project").flatMap { i in
      i + 1 < args.count ? URL(fileURLWithPath: args[i + 1]) : nil
    }
    let store = project.map { ProjectStore(url: $0) }
    var check: DCPCheck?
    if let store {
      await settle(store)
      // A player layer cannot be captured: show a still from the middle of the film instead.
      await store.preview.showForSnapshot(fraction: 0.4)
      print("preview \(store.preview.mode), \(store.preview.clock.frameCount ?? -1) frames, frame \(store.preview.frame)")
      if let out = store.outputURL {
        check = DCPCheck(url: out)
        await check?.runOnce()
      }
    }
    // A project with nothing in it yet: step 1 as a newcomer sees it.
    let emptyURL = FileManager.default.temporaryDirectory.appendingPathComponent("DCPMaker-snapshot-\(UUID().uuidString).dcpmaker")
    try? Project(title: "未命名影片").save(to: emptyURL)
    defer { try? FileManager.default.removeItem(at: emptyURL) }
    let empty = ProjectStore(url: emptyURL)

    for dark in [false, true] {
      let look = dark ? "dark" : "light"
      await shot(StartView(), window, "start-\(look)", dark: dark, dir: dir)
      await shot(ProjectFlowView(store: empty), window, "new-project-\(look)", dark: dark, dir: dir)
      if let store {
        for step in FlowStep.allCases where step != .build {
          await shot(ProjectFlowView(store: store, step: step), window, "step\(step.number)-\(step.rawValue)-\(look)",
                     dark: dark, dir: dir)
        }
        await shot(ProjectFlowView(store: store, step: .build), window, "step6-build-\(look)", dark: dark, dir: dir)
        store.snapshotBuild(true)
        await shot(ProjectFlowView(store: store, step: .build), window, "step6-build-running-\(look)", dark: dark, dir: dir)
        store.snapshotBuild(false)
      }
      if let check {
        await shot(DCPCheckView(check: check), window, "check-dcp-\(look)", dark: dark, dir: dir)
      }
      await shot(PassphraseSheet(creating: true, keystore: AppEnvironment.keystore()) { _ in }, CGSize(width: 480, height: 420),
                 "passphrase-\(look)", dark: dark, dir: dir, frame: false)
      await shot(GeneralSettings().frame(width: 560), CGSize(width: 560, height: 300), "settings-general-\(look)", dark: dark, dir: dir, frame: false)
      await shot(SigningSettings().frame(width: 560), CGSize(width: 560, height: 470), "settings-signing-\(look)", dark: dark, dir: dir, frame: false)
      await shot(VerifySettings().frame(width: 560), CGSize(width: 560, height: 320), "settings-verify-\(look)", dark: dark, dir: dir, frame: false)
    }
    store?.close()
    print("snapshots in \(dir.path)")
  }

  /// Waits for the source probes and the preview (at most 30 s).
  private static func settle(_ store: ProjectStore) async {
    for _ in 0..<300 {
      let states = [store.videoProbe, store.audioProbe, store.subtitleProbe, store.fontProbe]
      if !states.contains(.loading) { break }
      try? await Task.sleep(for: .milliseconds(100))
    }
    await store.preview.settle()
  }

  private static func shot<V: View>(_ view: V, _ size: CGSize, _ name: String, dark: Bool, dir: URL, frame: Bool = true) async {
    let window = OffscreenWindow(
      contentRect: NSRect(origin: .zero, size: size),
      styleMask: frame ? [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView] : [.borderless],
      backing: .buffered, defer: false)
    window.isReleasedWhenClosed = false
    window.appearance = NSAppearance(named: dark ? .darkAqua : .aqua)
    let host = NSHostingView(rootView: view.background(Color(nsColor: .windowBackgroundColor)))
    host.sceneBridgingOptions = .all
    window.contentView = host
    window.setFrame(NSRect(x: -30000, y: -30000, width: size.width, height: size.height), display: false)
    window.orderFrontRegardless()
    try? await Task.sleep(for: .milliseconds(1200))
    host.layoutSubtreeIfNeeded()

    let target: NSView = frame ? (host.superview ?? host) : host
    if let rep = target.bitmapImageRepForCachingDisplay(in: target.bounds) {
      target.cacheDisplay(in: target.bounds, to: rep)
      if let png = rep.representation(using: .png, properties: [:]) {
        try? png.write(to: dir.appendingPathComponent(name + ".png"))
      }
    }
    window.orderOut(nil)
    window.contentView = nil
    window.close()
  }
}

/// `DCPMaker --build-check <project>`: runs 製作 DCP exactly as the button
/// does (encode with progress, package and sign, verify) without a window,
/// prints every step and exits 0 when all of them finished.
@MainActor
enum BuildCheck {
  static func run(_ url: URL) async -> Int32 {
    let store = ProjectStore(url: url)
    if let e = store.loadError {
      print("cannot load: \(e)")
      return 2
    }
    for item in store.readiness.items where !item.ok {
      print("readiness \(item.required ? "missing" : "advice") \(item.id): \(item.detail)")
    }
    print("landing step \(store.landingStep.rawValue)")
    guard store.readiness.canBuild else { return 2 }
    var fractions: [Double] = []
    store.build()
    let start = Date()
    while Date().timeIntervalSince(start) < 1800 {
      try? await Task.sleep(for: .milliseconds(100))
      if let f = store.steps.first(where: { $0.id == "picture" })?.fraction, fractions.last != f { fractions.append(f) }
      if store.passphraseRequest != nil {
        print("keystore needs a passphrase: use a keystore without one for the check")
        store.answerPassphrase(nil)
      }
      if !store.steps.isEmpty && !store.isBuilding { break }
    }
    print("picture progress updates: \(fractions.count), last \(fractions.last.map { String(format: "%.2f", $0) } ?? "-")")
    if let r = store.pictureRate { print(String(format: "picture rate %.1f frames/s", r)) }
    for s in store.steps { print("step \(s.id) \(s.status) \(s.detail)") }
    for w in store.encodeWarnings { print("warning line: \(w)") }
    if let e = store.buildError { print("build error: \(e)") }
    if let r = store.verify.report {
      print("verify \(r.summary.errors) errors, \(r.summary.warnings) warnings, \(r.summary.infos) infos")
    }
    print("output \(store.outputURL?.path ?? "-")")
    print("build succeeded \(store.buildSucceeded), landing step now \(store.landingStep.rawValue)")
    return store.buildSucceeded ? 0 : 1
  }
}

/// `DCPMaker --preview-check <file> [--stills]`: loads the preview of a movie
/// (or, with a % pattern, an image sequence) the way the 影像 step does,
/// seeks, plays and steps without a window, and exits 0 when the frame
/// counter did what was asked. `--stills` skips the system player.
@MainActor
enum PreviewCheck {
  static func run(_ url: URL, stills: Bool) async -> Int32 {
    let model = PreviewModel()
    model.forceStills = stills
    let args = CommandLine.arguments
    if url.path.contains("%") {
      let start = args.firstIndex(of: "--start-number").flatMap { $0 + 1 < args.count ? Int(args[$0 + 1]) : nil } ?? 0
      model.load(PreviewSource(url: url, isSequence: true, sequenceRate: 24, startNumber: start), video: nil)
    } else {
      let probe = try? await AppEnvironment.cli().json(ProbeResult.self, ["probe", url.path])
      model.load(PreviewSource(url: url), video: probe?.video)
    }
    await model.settle()
    print("mode \(model.mode), \(String(format: "%.3f", model.clock.fps)) fps, \(model.clock.frameCount ?? -1) frames")
    guard model.hasPicture, let first = model.poster else {
      print("no picture: \(model.stillError ?? "nothing was shown")")
      return 1
    }
    print("first picture \(Int(first.representations.first?.pixelsWide ?? 0)) x \(Int(first.representations.first?.pixelsHigh ?? 0))")

    var ok = true
    let target = model.clock.clamp(min(100, (model.clock.lastFrame ?? 100)))
    model.seek(to: target)
    try? await Task.sleep(for: .milliseconds(1500))
    await model.settle()
    print("seek to \(target) -> frame \(model.frame)")
    ok = ok && model.frame == target

    if model.mode == .player, let player = model.player {
      let at = player.currentTime().seconds
      let want = model.clock.seconds(ofFrame: target)
      print(String(format: "player time %.4f s, frame %d starts at %.4f s", at, target, want))
      ok = ok && abs(at - want) < 0.5 / model.clock.fps

      model.muted = true
      model.seek(to: 0)
      try? await Task.sleep(for: .milliseconds(700))
      model.togglePlay()
      try? await Task.sleep(for: .milliseconds(2000))
      let played = model.frame
      print("played 2 s from the start -> frame \(played), playing \(model.isPlaying)")
      ok = ok && played > Int(model.clock.fps * 0.8) && played < Int(model.clock.fps * 2.6)
      model.pause()
      try? await Task.sleep(for: .milliseconds(300))
      let stopped = model.frame
      model.step(by: 1)
      try? await Task.sleep(for: .milliseconds(700))
      print("paused at \(stopped), one step -> \(model.frame)")
      ok = ok && model.frame == stopped + 1 && !model.isPlaying
    } else {
      // Stills: the picture on screen is the frame asked for, and not the first one again.
      let changed = model.poster?.tiffRepresentation != first.tiffRepresentation
      print("still shows frame \(model.posterFrame ?? -1); differs from frame 0: \(changed)"
        + (model.stillError.map { ", error: \($0)" } ?? ""))
      ok = ok && model.posterFrame == target && (changed || target == 0) && model.stillError == nil
      // One step back is one frame back.
      model.step(by: -1)
      try? await Task.sleep(for: .milliseconds(400))
      await model.settle()
      print("one step back -> frame \(model.frame), still shows \(model.posterFrame ?? -1)")
      ok = ok && model.frame == max(0, target - 1) && model.posterFrame == model.frame
    }
    model.close()
    print(ok ? "preview ok" : "preview FAILED")
    return ok ? 0 : 1
  }
}

/// A window that may sit outside every screen.
private final class OffscreenWindow: NSWindow {
  override func constrainFrameRect(_ frameRect: NSRect, to screen: NSScreen?) -> NSRect { frameRect }
}

extension ProjectStore {
  /// For `--snapshot` only: a build caught part way through the picture.
  func snapshotBuild(_ on: Bool) {
    guard on else {
      resetSnapshotBuild()
      return
    }
    setSnapshotBuild()
  }
}

extension PreviewModel {
  /// For `--snapshot` only: a still from `fraction` of the way through.
  func showForSnapshot(fraction: Double) async {
    guard hasPicture, let last = clock.lastFrame else { return }
    let n = Int(Double(last) * fraction)
    seek(to: n)
    if mode == .player {
      makePoster(frame: n)
      for _ in 0..<100 {
        try? await Task.sleep(for: .milliseconds(100))
        if posterFrame == n { break }
      }
    } else {
      try? await Task.sleep(for: .milliseconds(300))
      await settle()
    }
  }
}
