import DCPMakerKit
import SwiftUI

enum Page: String, Hashable, CaseIterable, Identifiable {
  case overview, general, video, audio, subtitles, markers, build, verify
  var id: String { rawValue }

  var title: String {
    switch self {
    case .overview: return "總覽"
    case .general: return "影片設定"
    case .video: return "影像"
    case .audio: return "聲音"
    case .subtitles: return "字幕"
    case .markers: return "標記"
    case .build: return "製作 DCP"
    case .verify: return "驗證報告"
    }
  }

  var symbol: String {
    switch self {
    case .overview: return "square.grid.2x2"
    case .general: return "slider.horizontal.3"
    case .video: return "film"
    case .audio: return "speaker.wave.3"
    case .subtitles: return "captions.bubble"
    case .markers: return "bookmark"
    case .build: return "hammer"
    case .verify: return "checkmark.seal"
    }
  }

  var readinessSection: Readiness.Section? {
    switch self {
    case .general: return .general
    case .video: return .video
    case .audio: return .audio
    case .subtitles: return .subtitles
    case .markers: return .markers
    default: return nil
    }
  }
}

/// A project window. The store is made once per window (not per view update).
struct ProjectWindow: View {
  let url: URL
  @State private var store: ProjectStore?

  var body: some View {
    Group {
      if let store {
        ProjectContent(store: store)
      } else {
        ProgressView().frame(minWidth: 900, minHeight: 600)
      }
    }
    .task(id: url) {
      if store == nil {
        store = ProjectStore(url: url)
        RecentProjects.shared.note(url)
      }
    }
  }
}

struct ProjectContent: View {
  @Bindable var store: ProjectStore
  @State private var page: Page?
  @State private var confirmRebuild = false

  init(store: ProjectStore, page: Page = .overview) {
    self.store = store
    _page = State(initialValue: page)
  }

  var body: some View {
    NavigationSplitView {
      sidebar
        .navigationSplitViewColumnWidth(min: 190, ideal: 215, max: 260)
    } detail: {
      detail
        .frame(minWidth: 640, minHeight: 560)
    }
    .navigationTitle(store.project.title.isEmpty ? store.url.deletingPathExtension().lastPathComponent : store.project.title)
    .navigationSubtitle(subtitle)
    .toolbar { toolbar }
    .confirmationDialog("要重新製作 DCP 嗎？", isPresented: $confirmRebuild, titleVisibility: .visible) {
      Button("重新製作") { startBuild(force: true) }
      Button("取消", role: .cancel) {}
    } message: {
      Text("輸出資料夾中先前由 DCPMaker 產生的檔案會被取代，其他檔案不會動到。")
    }
    .sheet(item: Binding(get: { store.passphraseRequest }, set: { if $0 == nil { store.answerPassphrase(nil) } })) { r in
      PassphraseSheet(creating: r.creating, keystore: r.keystore) { store.answerPassphrase($0) }
    }
    .handlesOpenQueue()
  }

  private var subtitle: String {
    let c = Vocabulary.title(store.project.container, in: Vocabulary.containers)
    var parts = [c, "\(store.dcpFrameRate) fps"]
    if store.isBuilding { parts.append("製作中…") }
    else if let e = store.saveError { parts.append("無法儲存：\(e)") }
    return parts.joined(separator: " · ")
  }

  // MARK: Sidebar

  private var sidebar: some View {
    List(selection: $page) {
      Section { row(.overview) }
      Section("設定") { row(.general) }
      Section("素材") {
        row(.video)
        row(.audio)
        row(.subtitles)
      }
      Section("時間軸") { row(.markers) }
      Section("產出") {
        row(.build)
        row(.verify)
      }
    }
    .listStyle(.sidebar)
  }

  @ViewBuilder
  private func row(_ p: Page) -> some View {
    let problems = p.readinessSection.map { s in store.readiness.items.filter { $0.section == s && !$0.ok && $0.required } } ?? []
    Label(p.title, systemImage: p.symbol)
      .badge(badge(for: p, problems: problems.count))
      .tag(p)
  }

  private func badge(for p: Page, problems: Int) -> Text? {
    switch p {
    case .build:
      if store.isBuilding, let s = store.steps.first(where: { $0.status == .running }), let f = s.fraction {
        return Text("\(Int(f * 100))%")
      }
      return nil
    case .verify:
      guard let r = store.verify.report else { return nil }
      return r.summary.errors > 0 ? Text("\(r.summary.errors)").foregroundStyle(.red) : Text("✓").foregroundStyle(.green)
    default:
      return problems > 0 ? Text("\(problems)").foregroundStyle(.orange) : nil
    }
  }

  // MARK: Detail

  @ViewBuilder
  private var detail: some View {
    if let error = store.loadError {
      ContentUnavailableView("無法讀取專案", systemImage: "exclamationmark.triangle", description: Text(error))
    } else {
      switch page ?? .overview {
      case .overview: OverviewPage(store: store, page: $page, build: requestBuild)
      case .general: GeneralPage(store: store)
      case .video: VideoPage(store: store)
      case .audio: AudioPage(store: store)
      case .subtitles: SubtitlePage(store: store)
      case .markers: MarkersPage(store: store)
      case .build: BuildPage(store: store, build: requestBuild)
      case .verify: ProjectVerifyPage(store: store)
      }
    }
  }

  // MARK: Toolbar

  @ToolbarContentBuilder
  private var toolbar: some ToolbarContent {
    ToolbarItemGroup(placement: .primaryAction) {
      if store.isBuilding {
        Button { store.cancelBuild() } label: { Label("停止", systemImage: "stop.fill") }
          .help("停止製作")
      } else {
        Button(action: requestBuild) { Label("製作 DCP", systemImage: "hammer.fill") }
          .help(store.readiness.canBuild ? "編碼、封裝、簽章並驗證" : "還有必填項目未完成")
          .disabled(!store.readiness.canBuild)
      }
      Button {
        guard let out = store.outputURL else { return }
        page = .verify
        Task { await store.verify.run(dcp: out) }
      } label: { Label("驗證", systemImage: "checkmark.seal") }
        .help("重新驗證輸出的 DCP")
        .disabled(store.outputURL == nil || store.isBuilding || store.verify.isRunning)
      Button {
        if let out = store.outputURL { ProjectFiles.reveal(out) } else { ProjectFiles.reveal(store.url) }
      } label: { Label("在 Finder 中顯示", systemImage: "folder") }
        .help(store.outputURL == nil ? "顯示專案檔" : "顯示輸出的 DCP")
    }
  }

  private func requestBuild() {
    guard store.readiness.canBuild, !store.isBuilding else {
      if !store.readiness.canBuild { page = .overview }
      return
    }
    if store.hasPreviousBuild { confirmRebuild = true } else { startBuild(force: false) }
  }

  private func startBuild(force: Bool) {
    page = .build
    store.build()
  }
}

// MARK: - Overview

struct OverviewPage: View {
  let store: ProjectStore
  @Binding var page: Page?
  let build: () -> Void

  var body: some View {
    ScrollView {
      VStack(alignment: .leading, spacing: 20) {
        hero
        HStack(alignment: .top, spacing: 16) {
          checklist
          lastResults
        }
      }
      .padding(24)
      .frame(maxWidth: 980)
      .frame(maxWidth: .infinity)
    }
  }

  private var hero: some View {
    let p = store.project
    return HStack(alignment: .center, spacing: 20) {
      ZStack {
        RoundedRectangle(cornerRadius: 18, style: .continuous)
          .fill(LinearGradient(colors: [Color(red: 0.20, green: 0.22, blue: 0.55), Color(red: 0.55, green: 0.25, blue: 0.55)],
                               startPoint: .topLeading, endPoint: .bottomTrailing))
        Image(systemName: "film.stack").font(.system(size: 40, weight: .light)).foregroundStyle(.white.opacity(0.92))
      }
      .frame(width: 112, height: 112)
      .shadow(color: .black.opacity(0.18), radius: 10, y: 4)

      VStack(alignment: .leading, spacing: 6) {
        Text(p.title.isEmpty ? "未命名影片" : p.title).font(.largeTitle.weight(.bold)).lineLimit(2)
        Text(store.tracks?.contentTitle ?? "ISDCF 片名會在編碼時產生")
          .font(.system(.callout, design: .monospaced)).foregroundStyle(.secondary).textSelection(.enabled).lineLimit(1)
        HStack(spacing: 8) {
          chip(Vocabulary.title(p.kind, in: Vocabulary.kinds), "theatermasks")
          chip(Vocabulary.title(p.container, in: Vocabulary.containers), "rectangle.ratio.16.to.9")
          chip("\(store.dcpFrameRate) fps", "timer")
          if let a = store.audioProbe.result?.audio { chip(a.channels >= 8 ? "7.1" : "5.1", "hifispeaker.2") }
          if let s = p.subtitles.first { chip("字幕 \(s.language)", "captions.bubble") }
        }
        .padding(.top, 4)
      }
      Spacer(minLength: 12)
      VStack(alignment: .trailing, spacing: 8) {
        Button(action: build) {
          Label(store.isBuilding ? "製作中…" : "製作 DCP", systemImage: "hammer.fill")
            .frame(minWidth: 120)
        }
        .buttonStyle(.borderedProminent)
        .controlSize(.large)
        .disabled(!store.readiness.canBuild || store.isBuilding)
        Text(store.readiness.canBuild ? "編碼 → 封裝簽章 → 驗證" : "完成必填項目後即可製作")
          .font(.caption).foregroundStyle(.secondary)
      }
    }
    .card(padding: 20)
  }

  private func chip(_ text: String, _ symbol: String) -> some View {
    Label(text, systemImage: symbol)
      .font(.caption.weight(.medium))
      .padding(.horizontal, 8)
      .padding(.vertical, 4)
      .background(Capsule().fill(Color.primary.opacity(0.06)))
  }

  private var checklist: some View {
    VStack(alignment: .leading, spacing: 10) {
      Text("準備項目").font(.headline)
      ForEach(store.readiness.items) { item in
        Button {
          page = Page.allCases.first { $0.readinessSection == item.section }
        } label: {
          HStack(alignment: .firstTextBaseline, spacing: 10) {
            StatusDot(ok: item.ok, required: item.required)
            VStack(alignment: .leading, spacing: 1) {
              Text(item.title).foregroundStyle(.primary)
              Text(item.detail).font(.caption).foregroundStyle(.secondary).lineLimit(2)
            }
            Spacer()
            Image(systemName: "chevron.right").font(.caption).foregroundStyle(.tertiary)
          }
          .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        if item.id != store.readiness.items.last?.id { Divider() }
      }
    }
    .card()
  }

  private var lastResults: some View {
    VStack(alignment: .leading, spacing: 14) {
      Text("最近結果").font(.headline)
      if let t = store.tracks {
        LabeledContent("輸出") {
          Button(URL(fileURLWithPath: t.output).lastPathComponent) { ProjectFiles.reveal(URL(fileURLWithPath: t.output)) }
            .buttonStyle(.link).lineLimit(1).truncationMode(.middle)
        }
        LabeledContent("長度", value: "\(Timecode.string(frames: t.totalFrames, fps: store.dcpFrameRate)) · \(t.reels.count) 段")
      } else {
        Text("尚未製作").foregroundStyle(.secondary)
      }
      Divider()
      if let r = store.verify.report {
        HStack(spacing: 10) {
          Image(systemName: r.summary.errors == 0 ? "checkmark.seal.fill" : "xmark.octagon.fill")
            .font(.title2).foregroundStyle(r.summary.errors == 0 ? .green : .red)
          VStack(alignment: .leading) {
            Text(r.summary.errors == 0 ? "符合 Bv2.1" : "有 \(r.summary.errors) 個錯誤").font(.headline)
            Text("\(r.summary.warnings) 個警告 · \(r.summary.infos) 則資訊").font(.caption).foregroundStyle(.secondary)
          }
        }
        Button("查看驗證報告") { page = .verify }.buttonStyle(.link)
      } else {
        Text("尚未驗證").foregroundStyle(.secondary)
      }
    }
    .card()
    .frame(width: 300)
  }
}
