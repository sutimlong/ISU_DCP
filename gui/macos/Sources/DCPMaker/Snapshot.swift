import AppKit
import DCPMakerKit
import SwiftUI

/// `DCPMaker --snapshot <dir> [--project <file>]`: draws every screen into
/// PNG files, in light and dark, without showing a window on screen. Used to
/// check the interface where nobody can look at it.
@MainActor
enum Snapshot {
  static func render(into dir: URL) async {
    try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
    for w in NSApp.windows { w.orderOut(nil) }
    let args = CommandLine.arguments
    let project = args.firstIndex(of: "--project").flatMap { i in
      i + 1 < args.count ? URL(fileURLWithPath: args[i + 1]) : nil
    }
    let store = project.map { ProjectStore(url: $0) }
    if let store { await settle(store) }

    for dark in [false, true] {
      let look = dark ? "dark" : "light"
      await shot(WelcomeView(), CGSize(width: 770, height: 460), "welcome-\(look)", dark: dark, dir: dir, frame: false)
      if let store {
        for page in Page.allCases where page != .build {
          await shot(ProjectContent(store: store, page: page), CGSize(width: 1180, height: 780),
                     "project-\(page.rawValue)-\(look)", dark: dark, dir: dir)
        }
        store.snapshotBuild(true)
        await shot(ProjectContent(store: store, page: .build), CGSize(width: 1180, height: 780),
                   "project-build-\(look)", dark: dark, dir: dir)
        store.snapshotBuild(false)
        await shot(ProjectContent(store: store, page: .build), CGSize(width: 1180, height: 780),
                   "project-build-idle-\(look)", dark: dark, dir: dir)
      }
      await shot(PassphraseSheet(creating: true, keystore: AppEnvironment.keystore()) { _ in }, CGSize(width: 480, height: 420),
                 "passphrase-\(look)", dark: dark, dir: dir, frame: false)
      await shot(GeneralSettings().frame(width: 560), CGSize(width: 560, height: 300), "settings-general-\(look)", dark: dark, dir: dir, frame: false)
      await shot(SigningSettings().frame(width: 560), CGSize(width: 560, height: 470), "settings-signing-\(look)", dark: dark, dir: dir, frame: false)
      await shot(VerifySettings().frame(width: 560), CGSize(width: 560, height: 320), "settings-verify-\(look)", dark: dark, dir: dir, frame: false)
    }
    print("snapshots in \(dir.path)")
  }

  /// Waits for the source probes to finish (at most 30 s).
  private static func settle(_ store: ProjectStore) async {
    for _ in 0..<300 {
      let states = [store.videoProbe, store.audioProbe, store.subtitleProbe, store.fontProbe]
      if !states.contains(.loading) { break }
      try? await Task.sleep(for: .milliseconds(100))
    }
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
    let ok = store.buildError == nil && store.steps.allSatisfy { $0.status == .done || $0.status == .skipped }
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
