import AppKit
import DCPMakerKit
import SwiftUI

/// The first window: new / open / verify on the left, recent projects on the right.
struct WelcomeView: View {
  @Environment(\.openWindow) private var openWindow
  @Environment(\.dismissWindow) private var dismissWindow
  @State private var recent = RecentProjects.shared
  @State private var selection: URL?
  @State private var cliVersion: String?
  @State private var cliMissing = false
  @State private var dropTargeted = false

  var body: some View {
    HStack(spacing: 0) {
      left
        .frame(width: 470)
      recentList
        .frame(width: 300)
    }
    .frame(height: 460)
    .ignoresSafeArea()
    .handlesOpenQueue()
    .task { await checkCLI() }
  }

  // MARK: Left

  private var left: some View {
    VStack(spacing: 0) {
      Spacer(minLength: 34)
      Image(nsImage: NSApp.applicationIconImage)
        .resizable()
        .frame(width: 128, height: 128)
        .shadow(color: .black.opacity(0.15), radius: 8, y: 3)
      Text("DCPMaker").font(.system(size: 34, weight: .bold)).padding(.top, 6)
      Text(versionLine).font(.callout).foregroundStyle(.secondary).padding(.top, 2)
      Spacer(minLength: 26)
      VStack(spacing: 6) {
        WelcomeAction(symbol: "plus.square", title: "建立新專案", detail: "從影片、聲音與字幕製作 SMPTE DCP") {
          ProjectFiles.create { open($0) }
        }
        WelcomeAction(symbol: "folder", title: "開啟專案…", detail: "開啟 .dcpmaker 或 dcpmaker 的 JSON 專案") {
          ProjectFiles.open { open($0) }
        }
        WelcomeAction(symbol: "checkmark.seal", title: "驗證 DCP 資料夾…", detail: "依 SMPTE Bv2.1 檢查任何 DCP") {
          ProjectFiles.chooseDCP { openWindow(id: "verify", value: $0) }
        }
      }
      .padding(.horizontal, 56)
      Spacer(minLength: 20)
      footer.padding(.bottom, 16)
    }
    .frame(maxHeight: .infinity)
    .background(.background)
  }

  private var versionLine: String {
    let app = Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String
    return app.map { "版本 \($0)" } ?? "開發版"
  }

  @ViewBuilder
  private var footer: some View {
    if cliMissing {
      HStack(spacing: 6) {
        Image(systemName: "exclamationmark.triangle.fill").foregroundStyle(.orange)
        Text("找不到 dcpmaker 命令列工具")
        SettingsLink { Text("設定…") }.buttonStyle(.link)
      }
      .font(.caption)
    } else if let v = cliVersion {
      Text(v).font(.caption).foregroundStyle(.tertiary)
    }
  }

  // MARK: Recent

  private var recentList: some View {
    Group {
      if recent.existing.isEmpty {
        VStack(spacing: 8) {
          Image(systemName: "clock").font(.system(size: 28, weight: .light)).foregroundStyle(.tertiary)
          Text("沒有最近的專案").foregroundStyle(.secondary)
          Text("把專案檔或 DCP 資料夾拖到這裡").font(.caption).foregroundStyle(.tertiary)
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
      } else {
        List(recent.existing, id: \.self, selection: $selection) { url in
          RecentRow(url: url)
        }
        .listStyle(.sidebar)
        .scrollContentBackground(.hidden)
        .contextMenu(forSelectionType: URL.self) { urls in
          if let url = urls.first {
            Button("開啟") { open(url) }
            Button("在 Finder 中顯示") { ProjectFiles.reveal(url) }
            Divider()
            Button("從列表移除") { recent.remove(url) }
          }
        } primaryAction: { urls in
          if let url = urls.first { open(url) }
        }
        .padding(.top, 28)
      }
    }
    .background(dropTargeted ? AnyShapeStyle(Color.accentColor.opacity(0.12)) : AnyShapeStyle(.regularMaterial))
    .dropDestination(for: URL.self) { urls, _ in
      for url in urls { OpenQueue.shared.pending.append(url) }
      return !urls.isEmpty
    } isTargeted: { dropTargeted = $0 }
  }

  // MARK: Actions

  private func open(_ url: URL) {
    RecentProjects.shared.note(url)
    openWindow(id: "project", value: url)
    dismissWindow(id: "welcome")
  }

  private func checkCLI() async {
    guard let cli = try? AppEnvironment.cli() else {
      cliMissing = true
      return
    }
    if let r = try? await cli.run(["version"]), r.succeeded {
      cliVersion = r.stdout.trimmingCharacters(in: .whitespacesAndNewlines).components(separatedBy: "\n").first
    } else {
      cliMissing = true
    }
  }
}

private struct WelcomeAction: View {
  let symbol: String
  let title: String
  let detail: String
  let action: () -> Void
  @State private var hover = false

  var body: some View {
    Button(action: action) {
      HStack(spacing: 14) {
        Image(systemName: symbol)
          .font(.system(size: 20, weight: .regular))
          .foregroundStyle(Color.accentColor)
          .frame(width: 32, height: 32)
        VStack(alignment: .leading, spacing: 1) {
          Text(title).font(.body.weight(.semibold))
          Text(detail).font(.caption).foregroundStyle(.secondary)
        }
        Spacer()
      }
      .padding(.horizontal, 12)
      .padding(.vertical, 8)
      .background(RoundedRectangle(cornerRadius: 8, style: .continuous).fill(Color.primary.opacity(hover ? 0.07 : 0)))
      .contentShape(Rectangle())
    }
    .buttonStyle(.plain)
    .onHover { hover = $0 }
  }
}

private struct RecentRow: View {
  let url: URL
  var body: some View {
    HStack(spacing: 10) {
      Image(nsImage: NSWorkspace.shared.icon(forFile: url.path))
        .resizable()
        .frame(width: 32, height: 32)
      VStack(alignment: .leading, spacing: 1) {
        Text(url.deletingPathExtension().lastPathComponent).font(.body.weight(.medium)).lineLimit(1)
        Text((url.deletingLastPathComponent().path as NSString).abbreviatingWithTildeInPath)
          .font(.caption).foregroundStyle(.secondary).lineLimit(1).truncationMode(.head)
      }
    }
    .padding(.vertical, 3)
    .help(url.path)
  }
}

// MARK: - Files from Finder

extension View {
  /// Opens projects (and DCP folders) that Finder or a drop handed to the app.
  func handlesOpenQueue() -> some View { modifier(OpenQueueHandler()) }
}

private struct OpenQueueHandler: ViewModifier {
  @Environment(\.openWindow) private var openWindow

  func body(content: Content) -> some View {
    content
      .onAppear(perform: drain)
      .onChange(of: OpenQueue.shared.pending) { _, _ in drain() }
  }

  private func drain() {
    while let url = OpenQueue.shared.take() {
      if OpenQueue.isDCPFolder(url) {
        openWindow(id: "verify", value: url)
      } else if (try? Project.load(from: url)) != nil {
        RecentProjects.shared.note(url)
        openWindow(id: "project", value: url)
      } else {
        let alert = NSAlert()
        alert.messageText = "無法開啟「\(url.lastPathComponent)」"
        alert.informativeText = "這不是 DCPMaker 專案，也不是含有 ASSETMAP.xml 的 DCP 資料夾。"
        alert.runModal()
      }
    }
  }
}
