import AppKit
import DCPMakerKit
import SwiftUI

/// What the window shows before a project is open: new / open / verify on
/// the left, recent projects on the right. Choosing anything continues in
/// this same window.
struct StartView: View {
  @State private var recent = RecentProjects.shared
  @State private var selection: URL?
  @State private var cliVersion: String?
  @State private var cliMissing = false
  @State private var dropTargeted = false

  var body: some View {
    HStack(spacing: 0) {
      left
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(.background)
      Divider()
      recentList
        .frame(width: 320)
    }
    .navigationTitle(AppInfo.name)
    .dropDestination(for: URL.self) { urls, _ in
      guard let url = urls.first else { return false }
      AppRouter.shared.open(url)
      return true
    } isTargeted: { dropTargeted = $0 }
    .task { await checkCLI() }
  }

  // MARK: Left

  private var left: some View {
    VStack(spacing: 0) {
      Spacer(minLength: 30)
      Image(nsImage: NSApp.applicationIconImage)
        .resizable()
        .frame(width: 128, height: 128)
        .shadow(color: .black.opacity(0.15), radius: 8, y: 3)
      Text(AppInfo.name).font(.system(size: 34, weight: .bold)).padding(.top, 6)
      Text(versionLine).font(.callout).foregroundStyle(.secondary).padding(.top, 2)

      VStack(spacing: 6) {
        StartAction(symbol: "plus.square", title: "建立新專案", detail: "一步一步，從影片、聲音與字幕製作 SMPTE DCP") {
          ProjectFiles.create { AppRouter.shared.open($0) }
        }
        StartAction(symbol: "folder", title: "開啟專案…", detail: "接著做之前的 .dcpmaker 專案") {
          ProjectFiles.open { AppRouter.shared.open($0) }
        }
        StartAction(symbol: "checkmark.seal", title: "驗證 DCP 資料夾…", detail: "依 SMPTE Bv2.1 檢查任何 DCP") {
          ProjectFiles.chooseDCP { AppRouter.shared.open($0) }
        }
      }
      .frame(maxWidth: 400)
      .padding(.top, 30)

      flowStrip.padding(.top, 34)
      Spacer(minLength: 20)
      footer.padding(.bottom, 16)
    }
    .padding(.horizontal, 40)
  }

  /// The road ahead, so the steps are no surprise.
  private var flowStrip: some View {
    HStack(spacing: 6) {
      ForEach(FlowStep.allCases) { step in
        HStack(spacing: 5) {
          Text(verbatim: "\(step.number)")
            .font(.caption2.weight(.bold))
            .frame(width: 16, height: 16)
            .background(Circle().fill(Color.primary.opacity(0.08)))
          Text(step.title).font(.caption)
        }
        .foregroundStyle(.secondary)
        if step != FlowStep.allCases.last {
          Image(systemName: "chevron.right").font(.system(size: 8, weight: .semibold)).foregroundStyle(.tertiary)
        }
      }
    }
    .fixedSize()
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
    VStack(alignment: .leading, spacing: 0) {
      Text("最近的專案")
        .font(.subheadline.weight(.semibold))
        .foregroundStyle(.secondary)
        .padding(.horizontal, 18)
        .padding(.top, 16)
        .padding(.bottom, 6)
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
            Button("開啟") { AppRouter.shared.open(url) }
            Button("在 Finder 中顯示") { ProjectFiles.reveal(url) }
            Divider()
            Button("從列表移除") { recent.remove(url) }
          }
        } primaryAction: { urls in
          if let url = urls.first { AppRouter.shared.open(url) }
        }
      }
    }
    .frame(maxHeight: .infinity)
    .background(dropTargeted ? AnyShapeStyle(Color.accentColor.opacity(0.12)) : AnyShapeStyle(.regularMaterial))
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

private struct StartAction: View {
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
