import AppKit
import DCPMakerKit
import SwiftUI
import UniformTypeIdentifiers

@main
struct DCPMakerApp: App {
  @NSApplicationDelegateAdaptor(AppDelegate.self) private var delegate

  var body: some Scene {
    Window("歡迎使用 DCPMaker", id: "welcome") {
      WelcomeView()
    }
    .windowStyle(.hiddenTitleBar)
    .windowResizability(.contentSize)
    .defaultPosition(.center)
    .commands { AppCommands() }

    WindowGroup("專案", id: "project", for: URL.self) { $url in
      if let url {
        ProjectWindow(url: url)
      }
    }
    .defaultSize(width: 1180, height: 780)

    WindowGroup("驗證 DCP", id: "verify", for: URL.self) { $url in
      if let url {
        VerifyWindow(dcp: url)
      }
    }
    .defaultSize(width: 980, height: 680)

    Settings {
      SettingsView()
    }
  }
}

final class AppDelegate: NSObject, NSApplicationDelegate {
  func applicationDidFinishLaunching(_ notification: Notification) {
    let args = CommandLine.arguments
    if let i = args.firstIndex(of: "--build-check"), i + 1 < args.count {
      Task { @MainActor in
        for w in NSApp.windows { w.orderOut(nil) }
        exit(await BuildCheck.run(URL(fileURLWithPath: args[i + 1])))
      }
      return
    }
    if let i = CommandLine.arguments.firstIndex(of: "--snapshot"), i + 1 < CommandLine.arguments.count {
      Task { @MainActor in
        await Snapshot.render(into: URL(fileURLWithPath: CommandLine.arguments[i + 1]))
        NSApp.terminate(nil)
      }
    }
  }

  /// Finder: double-click on a .dcpmaker file, or a file dropped on the Dock icon.
  func application(_ application: NSApplication, open urls: [URL]) {
    Task { @MainActor in
      for url in urls { OpenQueue.shared.pending.append(url) }
    }
  }

  func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { false }
}

/// File > 新增專案… / 開啟專案… / 驗證 DCP 資料夾…
struct AppCommands: Commands {
  @Environment(\.openWindow) private var openWindow

  var body: some Commands {
    CommandGroup(replacing: .newItem) {
      Button("新增專案…") { ProjectFiles.create { openWindow(id: "project", value: $0) } }
        .keyboardShortcut("n")
      Button("開啟專案…") { ProjectFiles.open { openWindow(id: "project", value: $0) } }
        .keyboardShortcut("o")
      Divider()
      Button("驗證 DCP 資料夾…") { ProjectFiles.chooseDCP { openWindow(id: "verify", value: $0) } }
        .keyboardShortcut("v", modifiers: [.command, .shift])
      Divider()
      Button("歡迎視窗") { openWindow(id: "welcome") }
        .keyboardShortcut("1", modifiers: [.command, .shift])
    }
  }
}

/// Files handed to the app by Finder, opened by whichever window sees them first.
@MainActor @Observable
final class OpenQueue {
  static let shared = OpenQueue()
  var pending: [URL] = []

  func take() -> URL? { pending.isEmpty ? nil : pending.removeFirst() }

  static func isDCPFolder(_ url: URL) -> Bool {
    var dir: ObjCBool = false
    guard FileManager.default.fileExists(atPath: url.path, isDirectory: &dir), dir.boolValue else { return false }
    return ["ASSETMAP.xml", "ASSETMAP"].contains { FileManager.default.fileExists(atPath: url.appendingPathComponent($0).path) }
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
