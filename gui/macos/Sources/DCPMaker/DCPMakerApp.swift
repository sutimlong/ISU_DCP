import AppKit
import DCPMakerKit
import SwiftUI
import UniformTypeIdentifiers

@main
struct DCPMakerApp: App {
  @NSApplicationDelegateAdaptor(AppDelegate.self) private var delegate

  var body: some Scene {
    // One window for everything: the start screen, the steps of a project
    // and the check of a DCP folder all happen in it.
    Window(AppInfo.name, id: "main") {
      RootView()
    }
    .defaultSize(width: 1180, height: 800)
    .windowResizability(.contentMinSize)
    .defaultPosition(.center)
    .commands { AppCommands() }

    Settings {
      SettingsView()
    }
  }
}

final class AppDelegate: NSObject, NSApplicationDelegate {
  func applicationDidFinishLaunching(_ notification: Notification) {
    let args = CommandLine.arguments
    func value(_ flag: String) -> String? {
      args.firstIndex(of: flag).flatMap { $0 + 1 < args.count ? args[$0 + 1] : nil }
    }
    if let project = value("--build-check") {
      Task { @MainActor in
        for w in NSApp.windows { w.orderOut(nil) }
        exit(await BuildCheck.run(URL(fileURLWithPath: project)))
      }
    } else if let file = value("--preview-check") {
      Task { @MainActor in
        for w in NSApp.windows { w.orderOut(nil) }
        exit(await PreviewCheck.run(URL(fileURLWithPath: file), stills: args.contains("--stills")))
      }
    } else if let dir = value("--snapshot") {
      Task { @MainActor in
        await Snapshot.render(into: URL(fileURLWithPath: dir))
        NSApp.terminate(nil)
      }
    }
  }

  /// Finder: double-click on a .dcpmaker file, or something dropped on the Dock icon.
  func application(_ application: NSApplication, open urls: [URL]) {
    Task { @MainActor in
      if let url = urls.last { AppRouter.shared.open(url) }
    }
  }

  func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { false }

  /// dcpmaker must not keep encoding after the app is gone.
  func applicationWillTerminate(_ notification: Notification) {
    MainActor.assumeIsolated { AppRouter.shared.project?.cancelBuild() }
  }
}

/// File > 新增專案… / 開啟專案… / 驗證 DCP 資料夾… / 回到開始畫面
struct AppCommands: Commands {
  var body: some Commands {
    CommandGroup(replacing: .newItem) {
      Button("新增專案…") { ProjectFiles.create { AppRouter.shared.open($0) } }
        .keyboardShortcut("n")
      Button("開啟專案…") { ProjectFiles.open { AppRouter.shared.open($0) } }
        .keyboardShortcut("o")
      Divider()
      Button("驗證 DCP 資料夾…") { ProjectFiles.chooseDCP { AppRouter.shared.open($0) } }
        .keyboardShortcut("v", modifiers: [.command, .shift])
      Divider()
      Button("回到開始畫面") { AppRouter.shared.showStart() }
        .keyboardShortcut("1", modifiers: [.command, .shift])
    }
  }
}

/// A DCP folder being checked on its own (not the output of the open project).
@MainActor
final class DCPCheck {
  let url: URL
  let model = VerifyModel(reportBase: nil)
  private var started = false

  init(url: URL) { self.url = url }

  func runOnce() async {
    guard !started else { return }
    started = true
    await model.run(dcp: url)
  }
}

/// What the one window shows. Opening a project, checking a DCP folder and
/// going back to the start all replace its content: nothing opens a second
/// window.
@MainActor @Observable
final class AppRouter {
  static let shared = AppRouter()

  enum Mode {
    case start
    case project(ProjectStore)
    case check(DCPCheck)
  }

  private(set) var mode: Mode = .start
  /// Brings the window back when it was closed (set by RootView).
  @ObservationIgnored var showWindow: (() -> Void)?

  var project: ProjectStore? {
    if case .project(let s) = mode { return s }
    return nil
  }

  static func isDCPFolder(_ url: URL) -> Bool {
    var dir: ObjCBool = false
    guard FileManager.default.fileExists(atPath: url.path, isDirectory: &dir), dir.boolValue else { return false }
    return ["ASSETMAP.xml", "ASSETMAP"].contains { FileManager.default.fileExists(atPath: url.appendingPathComponent($0).path) }
  }

  /// Opens a project file or a DCP folder, from a menu, the start screen, a drop or Finder.
  func open(_ url: URL) {
    showWindow?()
    if let current = project, current.url.standardizedFileURL == url.standardizedFileURL { return }
    let isDCP = AppRouter.isDCPFolder(url)
    if !isDCP {
      do {
        _ = try Project.load(from: url)
      } catch {
        let alert = NSAlert()
        alert.messageText = "無法開啟「\(url.lastPathComponent)」"
        var dir: ObjCBool = false
        let folder = FileManager.default.fileExists(atPath: url.path, isDirectory: &dir) && dir.boolValue
        alert.informativeText = folder ? "這個資料夾沒有 ASSETMAP.xml，不是 DCP。" : error.localizedDescription
        alert.runModal()
        return
      }
    }
    guard leaveCurrent() else { return }
    if isDCP {
      mode = .check(DCPCheck(url: url))
    } else {
      RecentProjects.shared.note(url)
      mode = .project(ProjectStore(url: url))
    }
  }

  func showStart() {
    showWindow?()
    guard leaveCurrent() else { return }
    mode = .start
  }

  /// Saves and closes what is open. A running build is never dropped without asking.
  private func leaveCurrent() -> Bool {
    switch mode {
    case .start:
      return true
    case .check(let check):
      check.model.cancel()
      return true
    case .project(let store):
      if store.isBuilding {
        let alert = NSAlert()
        alert.messageText = "正在製作 DCP"
        alert.informativeText = "離開這個專案會停止製作，已編碼的部分下次要重新開始。"
        alert.addButton(withTitle: "繼續製作")
        alert.addButton(withTitle: "停止並離開")
        guard alert.runModal() == .alertSecondButtonReturn else { return false }
        store.cancelBuild()
      }
      store.close()
      return true
    }
  }

  /// `--snapshot` only: shows a state without the checks above.
  func setForSnapshot(_ mode: Mode) { self.mode = mode }
}

/// The content of the window.
struct RootView: View {
  @State private var router = AppRouter.shared
  @Environment(\.openWindow) private var openWindow

  var body: some View {
    Group {
      switch router.mode {
      case .start:
        StartView()
      case .project(let store):
        ProjectFlowView(store: store).id(ObjectIdentifier(store))
      case .check(let check):
        DCPCheckView(check: check).id(ObjectIdentifier(check))
      }
    }
    .frame(minWidth: 1000, minHeight: 680)
    .onAppear { router.showWindow = { openWindow(id: "main") } }
  }
}

/// Preference keys (UserDefaults; the Settings window edits them).
enum Pref {
  static let dcpmakerPath = "dcpmakerPath"
  static let keystorePath = "keystorePath"
  static let clairmetaPython = "clairmetaPython"
  static let runClairMeta = "runClairMeta"
  static let threads = "threads"
  static let verifyAfterBuild = "verifyAfterBuild"
  static let recentProjects = "recentProjects"
}

extension UTType {
  /// A dcpmaker project: the JSON file of docs/project.schema.json.
  static let dcpmakerProject = UTType(exportedAs: "tw.edu.isu.dcpmaker.project", conformingTo: .json)
}

enum AppError: LocalizedError {
  case noCLI
  var errorDescription: String? {
    switch self {
    case .noCLI: return "找不到 dcpmaker 命令列工具。請在「設定 › 一般」指定它的位置。"
    }
  }
}

/// How the app runs the CLI: binary, keystore, passphrase, PATH for ClairMeta.
@MainActor
enum AppEnvironment {
  static var defaults: UserDefaults { .standard }

  static func cliURL() -> URL? { CLI.locate(override: defaults.string(forKey: Pref.dcpmakerPath)) }

  static func keystore() -> URL {
    if let p = defaults.string(forKey: Pref.keystorePath), !p.isEmpty {
      return URL(fileURLWithPath: (p as NSString).expandingTildeInPath)
    }
    return CLI.defaultKeystore()
  }

  static var clairmetaPython: String? {
    guard defaults.bool(forKey: Pref.runClairMeta), let p = defaults.string(forKey: Pref.clairmetaPython), !p.isEmpty
    else { return nil }
    return (p as NSString).expandingTildeInPath
  }

  static var threads: Int { defaults.integer(forKey: Pref.threads) }

  static var verifyAfterBuild: Bool { defaults.object(forKey: Pref.verifyAfterBuild) as? Bool ?? true }

  static func cli(passphrase: String? = nil) throws -> CLI {
    guard let exe = cliURL() else { throw AppError.noCLI }
    var env = ["DCPMAKER_KEYSTORE": keystore().path]
    if let p = passphrase { env["DCPMAKER_KEY_PASSPHRASE"] = p }
    // ClairMeta runs asdcp-info: the bundle carries a copy next to dcpmaker
    // (Contents/Helpers), a development build keeps it in _deps.
    var path = [exe.deletingLastPathComponent().path,
                exe.deletingLastPathComponent().appendingPathComponent("_deps/asdcplib-install/bin").path]
    path += (ProcessInfo.processInfo.environment["PATH"] ?? "/usr/bin:/bin").split(separator: ":").map(String.init)
    path += ["/opt/homebrew/bin", "/usr/local/bin"]
    env["PATH"] = path.joined(separator: ":")
    return CLI(executable: exe, environment: env)
  }
}

/// Recently opened projects, newest first.
@MainActor @Observable
final class RecentProjects {
  static let shared = RecentProjects()
  private(set) var urls: [URL]

  private init() {
    let paths = UserDefaults.standard.stringArray(forKey: Pref.recentProjects) ?? []
    urls = paths.map { URL(fileURLWithPath: $0) }
  }

  func note(_ url: URL) {
    urls.removeAll { $0.standardizedFileURL == url.standardizedFileURL }
    urls.insert(url, at: 0)
    urls = Array(urls.prefix(12))
    UserDefaults.standard.set(urls.map(\.path), forKey: Pref.recentProjects)
  }

  func remove(_ url: URL) {
    urls.removeAll { $0 == url }
    UserDefaults.standard.set(urls.map(\.path), forKey: Pref.recentProjects)
  }

  var existing: [URL] { urls.filter { FileManager.default.fileExists(atPath: $0.path) } }
}

/// Open and save panels.
@MainActor
enum ProjectFiles {
  static func create(then open: @escaping (URL) -> Void) {
    let panel = NSSavePanel()
    panel.title = "新增專案"
    panel.message = "專案檔會存放影片設定；素材可以放在同一個資料夾。"
    panel.prompt = "建立"
    panel.nameFieldLabel = "專案名稱："
    panel.nameFieldStringValue = "未命名影片"
    panel.allowedContentTypes = [.dcpmakerProject]
    panel.canCreateDirectories = true
    guard panel.runModal() == .OK, let url = panel.url else { return }
    var project = Project(title: url.deletingPathExtension().lastPathComponent)
    project.soundLanguage = "zh"
    do {
      try project.save(to: url)
      RecentProjects.shared.note(url)
      open(url)
    } catch {
      NSAlert(error: error).runModal()
    }
  }

  static func open(then open: @escaping (URL) -> Void) {
    let panel = NSOpenPanel()
    panel.title = "開啟專案"
    panel.allowedContentTypes = [.dcpmakerProject, .json]
    panel.allowsMultipleSelection = false
    guard panel.runModal() == .OK, let url = panel.url else { return }
    do {
      _ = try Project.load(from: url)
      RecentProjects.shared.note(url)
      open(url)
    } catch {
      let alert = NSAlert()
      alert.messageText = "無法開啟「\(url.lastPathComponent)」"
      alert.informativeText = error.localizedDescription
      alert.runModal()
    }
  }

  static func chooseDCP(then open: @escaping (URL) -> Void) {
    let panel = NSOpenPanel()
    panel.title = "選擇要驗證的 DCP 資料夾"
    panel.message = "選擇含有 ASSETMAP.xml 的資料夾。"
    panel.prompt = "驗證"
    panel.canChooseDirectories = true
    panel.canChooseFiles = false
    guard panel.runModal() == .OK, let url = panel.url else { return }
    open(url)
  }

  static func chooseFile(title: String, types: [UTType], directory: URL? = nil) -> URL? {
    let panel = NSOpenPanel()
    panel.title = title
    panel.allowedContentTypes = types
    panel.directoryURL = directory
    return panel.runModal() == .OK ? panel.url : nil
  }

  static func chooseFolder(title: String, directory: URL? = nil) -> URL? {
    let panel = NSOpenPanel()
    panel.title = title
    panel.canChooseDirectories = true
    panel.canChooseFiles = false
    panel.canCreateDirectories = true
    panel.directoryURL = directory
    return panel.runModal() == .OK ? panel.url : nil
  }

  static func reveal(_ url: URL) {
    NSWorkspace.shared.activateFileViewerSelecting([url])
  }
}
