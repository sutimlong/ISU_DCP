import DCPMakerKit
import SwiftUI

extension FlowStep {
  var title: String {
    switch self {
    case .picture: return "影像"
    case .sound: return "聲音"
    case .subtitles: return "字幕"
    case .details: return "影片資訊"
    case .markers: return "標記"
    case .build: return "製作"
    case .verify: return "驗證"
    }
  }

  /// The heading of the step's page.
  var heading: String {
    switch self {
    case .picture: return "加入影像"
    case .sound: return "加入聲音"
    case .subtitles: return "加入字幕"
    case .details: return "填寫影片資訊"
    case .markers: return "標出重要位置"
    case .build: return "製作 DCP"
    case .verify: return "驗證結果"
    }
  }

  var guidance: String {
    switch self {
    case .picture: return "選擇影片檔或圖片序列，在預覽中確認它在銀幕上的樣子。"
    case .sound: return "加入 5.1 或 7.1 的聲音，並設定對白語言。"
    case .subtitles: return "需要字幕就加入 SRT 與字型；不需要可以直接略過。"
    case .details: return "片名、類型與 ISDCF 命名，會顯示在放映伺服器上。"
    case .markers: return "在預覽中找到片頭、片尾字幕等位置並標記。劇情長片需要 FFEC 與 FFMC。"
    case .build: return "確認準備項目後開始：編碼、封裝、簽章，最後自動驗證。"
    case .verify: return "依 SMPTE Bv2.1 檢查做好的 DCP，通過就可以交付。"
    }
  }
}

/// A project, walked through step by step: the list of steps on the left,
/// the current step in the middle, and 上一步 / 繼續 at the bottom.
struct ProjectFlowView: View {
  @Bindable var store: ProjectStore
  @State private var step: FlowStep
  @State private var confirmRebuild = false

  init(store: ProjectStore, step: FlowStep? = nil) {
    self.store = store
    _step = State(initialValue: step ?? store.landingStep)
  }

  var body: some View {
    NavigationSplitView {
      StepList(store: store, step: $step)
        .navigationSplitViewColumnWidth(min: 215, ideal: 236, max: 290)
    } detail: {
      VStack(spacing: 0) {
        StepHeader(step: step)
        page
          .frame(maxWidth: .infinity, maxHeight: .infinity)
          // The steps' forms sit on the same background as the heading above them.
          .scrollContentBackground(.hidden)
        FlowBar(store: store, step: $step, build: requestBuild)
      }
      .background(Color(nsColor: .windowBackgroundColor))
      .frame(minWidth: 700, minHeight: 600)
    }
    .navigationTitle(store.project.title.isEmpty ? store.url.deletingPathExtension().lastPathComponent : store.project.title)
    .navigationSubtitle(subtitle)
    .toolbar {
      ToolbarItem(placement: .navigation) {
        Button { AppRouter.shared.showStart() } label: { Label("開始畫面", systemImage: "chevron.backward") }
          .help("關閉專案，回到開始畫面")
      }
      ToolbarItem(placement: .primaryAction) {
        Button {
          ProjectFiles.reveal(store.outputURL ?? store.url)
        } label: { Label("在 Finder 中顯示", systemImage: "folder") }
          .help(store.outputURL == nil ? "顯示專案檔" : "顯示輸出的 DCP")
      }
    }
    .confirmationDialog("要重新製作 DCP 嗎？", isPresented: $confirmRebuild, titleVisibility: .visible) {
      Button("重新製作") { startBuild() }
      Button("取消", role: .cancel) {}
    } message: {
      Text("輸出資料夾中先前由 \(AppInfo.name) 產生的檔案會被取代，其他檔案不會動到。")
    }
    .sheet(item: Binding(get: { store.passphraseRequest }, set: { if $0 == nil { store.answerPassphrase(nil) } })) { r in
      PassphraseSheet(creating: r.creating, keystore: r.keystore) { store.answerPassphrase($0) }
    }
    .onChange(of: store.isBuilding) { was, now in
      // A build that ran to the end leads straight on to its result.
      if was, !now, step == .build, store.buildSucceeded, store.verify.report != nil { step = .verify }
    }
  }

  private var subtitle: String {
    var parts = ["步驟 \(step.number)／\(FlowStep.allCases.count)　\(step.title)"]
    if store.isBuilding { parts.append("製作中…") } else if let e = store.saveError { parts.append("無法儲存：\(e)") }
    return parts.joined(separator: " · ")
  }

  @ViewBuilder
  private var page: some View {
    if let error = store.loadError {
      ContentUnavailableView("無法讀取專案", systemImage: "exclamationmark.triangle", description: Text(error))
    } else {
      switch step {
      case .picture: PictureStep(store: store)
      case .sound: SoundStep(store: store)
      case .subtitles: SubtitleStep(store: store)
      case .details: DetailsStep(store: store)
      case .markers: MarkersStep(store: store)
      case .build: BuildStepPage(store: store, go: { step = $0 })
      case .verify: ProjectVerifyPage(store: store)
      }
    }
  }

  private func requestBuild() {
    guard store.readiness.canBuild, !store.isBuilding else { return }
    if store.hasPreviousBuild { confirmRebuild = true } else { startBuild() }
  }

  private func startBuild() {
    step = .build
    store.build()
  }
}

// MARK: - The list of steps

private struct StepList: View {
  let store: ProjectStore
  @Binding var step: FlowStep

  var body: some View {
    ScrollView {
      VStack(alignment: .leading, spacing: 2) {
        caption("準備")
        ForEach(FlowStep.inputs) { row($0) }
        caption("產出").padding(.top, 10)
        row(.build)
        row(.verify)
      }
      .padding(.horizontal, 10)
      .padding(.vertical, 8)
    }
  }

  private func caption(_ text: String) -> some View {
    Text(text)
      .font(.caption.weight(.semibold))
      .foregroundStyle(.secondary)
      .padding(.horizontal, 8)
      .padding(.bottom, 2)
  }

  private func row(_ s: FlowStep) -> some View {
    StepRowButton(step: s, selected: s == step, glyph: store.glyph(for: s, current: step), summary: store.summary(of: s)) {
      step = s
    }
  }
}

/// What the circle in front of a step shows.
enum StepGlyph: Equatable {
  case number(active: Bool, dashed: Bool)
  case done
  case attention
  case failed
  case progress(Double?)
}

private struct StepRowButton: View {
  let step: FlowStep
  let selected: Bool
  let glyph: StepGlyph
  let summary: String
  let action: () -> Void
  @State private var hover = false

  var body: some View {
    Button(action: action) {
      HStack(spacing: 10) {
        StepGlyphView(glyph: glyph, number: step.number)
        VStack(alignment: .leading, spacing: 1) {
          Text(step.title).font(.body.weight(selected ? .semibold : .regular)).foregroundStyle(.primary)
          Text(summary).font(.caption).foregroundStyle(.secondary).lineLimit(1).truncationMode(.middle)
        }
        Spacer(minLength: 0)
      }
      .padding(.horizontal, 8)
      .padding(.vertical, 6)
      .frame(maxWidth: .infinity, alignment: .leading)
      .background(RoundedRectangle(cornerRadius: 7, style: .continuous)
        .fill(Color.primary.opacity(selected ? 0.10 : hover ? 0.05 : 0)))
      .contentShape(Rectangle())
    }
    .buttonStyle(.plain)
    .onHover { hover = $0 }
    .accessibilityLabel("步驟 \(step.number)：\(step.title)，\(summary)")
    .accessibilityAddTraits(selected ? .isSelected : [])
  }
}

struct StepGlyphView: View {
  let glyph: StepGlyph
  let number: Int
  var size: CGFloat = 24

  var body: some View {
    ZStack {
      switch glyph {
      case .number(let active, let dashed):
        if active {
          Circle().fill(Color.accentColor)
        } else {
          Circle().strokeBorder(Color.secondary.opacity(0.55), style: StrokeStyle(lineWidth: 1.2, dash: dashed ? [3, 2.5] : []))
        }
        Text(verbatim: "\(number)")
          .font(.system(size: size * 0.5, weight: .bold, design: .rounded))
          .foregroundStyle(active ? Color.white : Color.secondary)
      case .done:
        Image(systemName: "checkmark.circle.fill").resizable().foregroundStyle(.green)
      case .attention:
        Image(systemName: "exclamationmark.circle.fill").resizable().foregroundStyle(.orange)
      case .failed:
        Image(systemName: "xmark.circle.fill").resizable().foregroundStyle(.red)
      case .progress(let fraction):
        Circle().stroke(Color.accentColor.opacity(0.2), lineWidth: 3).padding(1.5)
        Circle().trim(from: 0, to: max(0.03, fraction ?? 0.25))
          .stroke(Color.accentColor, style: StrokeStyle(lineWidth: 3, lineCap: .round))
          .rotationEffect(.degrees(-90))
          .padding(1.5)
      }
    }
    .frame(width: size, height: size)
  }
}

extension ProjectStore {
  func glyph(for s: FlowStep, current: FlowStep) -> StepGlyph {
    switch s {
    case .build:
      if isBuilding { return .progress(steps.first { $0.status == .running }?.fraction) }
      if buildSucceeded || (steps.isEmpty && tracks != nil) { return s == current ? .number(active: true, dashed: false) : .done }
      if !steps.isEmpty, buildError != nil, s != current { return .failed }
      return .number(active: s == current, dashed: false)
    case .verify:
      if verify.isRunning { return .progress(nil) }
      if let r = verify.report, s != current { return r.summary.errors > 0 ? .failed : .done }
      return .number(active: s == current, dashed: false)
    default:
      switch Flow.mark(step: s, current: current, progress: progress(of: s)) {
      case .current: return .number(active: true, dashed: false)
      case .done: return .done
      case .attention: return .attention
      case .upcoming: return .number(active: false, dashed: false)
      case .optional: return .number(active: false, dashed: true)
      }
    }
  }

  /// One line under the step's name: what is in, or what is missing.
  func summary(of s: FlowStep) -> String {
    if FlowStep.inputs.contains(s), case .missing(let items) = progress(of: s) {
      return "還需要：" + items.joined(separator: "、")
    }
    switch s {
    case .picture:
      if let v = project.video {
        return (v.isSequence ? "圖片序列 · " : "") + (videoURL ?? resolve(v.sequence ?? "")).lastPathComponent
      }
      return "尚未加入"
    case .sound:
      let channels = audioProbe.result?.audio.map { $0.channels >= 8 ? "7.1" : $0.channels >= 6 ? "5.1" : "\($0.channels) 聲道" }
      return ([channels, project.soundLanguage.isEmpty ? nil : project.soundLanguage] as [String?])
        .compactMap { $0 }.joined(separator: " · ")
    case .subtitles:
      guard let sub = project.subtitles.first else { return "選填" }
      let cues = subtitleProbe.result?.subtitle.map { "\($0.cues) 句" }
      return ([sub.language, cues] as [String?]).compactMap { $0 }.joined(separator: " · ")
    case .details:
      return Vocabulary.title(project.kind, in: Vocabulary.kinds) + " · " + Vocabulary.title(project.container, in: Vocabulary.containers)
    case .markers:
      return project.markers.isEmpty ? "選填" : project.markers.keys.sorted().joined(separator: "、")
    case .build:
      if isBuilding {
        let running = steps.first { $0.status == .running }
        return (running?.title ?? "製作中") + (running?.fraction.map { " \(Int($0 * 100))%" } ?? "…")
      }
      if !steps.isEmpty, let e = buildError { return e }
      if tracks != nil { return "已完成" + (buildFinished.map { " · " + $0.formatted(date: .omitted, time: .shortened) } ?? "") }
      return readiness.canBuild ? "可以開始" : "準備項目未完成"
    case .verify:
      if verify.isRunning { return "驗證中…" }
      guard let r = verify.report else { return "製作後自動進行" }
      return r.summary.errors > 0 ? "\(r.summary.errors) 個錯誤" : r.summary.warnings > 0 ? "通過 · \(r.summary.warnings) 個警告" : "符合 Bv2.1"
    }
  }
}

// MARK: - Heading and bottom bar

private struct StepHeader: View {
  let step: FlowStep

  var body: some View {
    VStack(alignment: .leading, spacing: 3) {
      Text("步驟 \(step.number)／\(FlowStep.allCases.count)")
        .font(.caption.weight(.semibold))
        .foregroundStyle(Color.accentColor)
      Text(step.heading).font(.title.weight(.bold))
      Text(step.guidance).font(.callout).foregroundStyle(.secondary)
    }
    .frame(maxWidth: .infinity, alignment: .leading)
    .padding(.horizontal, 24)
    .padding(.top, 14)
    .padding(.bottom, 6)
  }
}

/// 上一步 on the left, what is still missing in the middle, the way forward on the right.
private struct FlowBar: View {
  let store: ProjectStore
  @Binding var step: FlowStep
  let build: () -> Void

  var body: some View {
    VStack(spacing: 0) {
      Divider()
      HStack(spacing: 12) {
        Button {
          if let p = step.previous { step = p }
        } label: {
          Label("上一步", systemImage: "chevron.backward")
        }
        .disabled(step.previous == nil)
        .keyboardShortcut("[", modifiers: .command)
        .help("上一步（⌘[）")

        // The spacer keeps 上一步 on the left and the actions on the right even without a hint.
        Spacer(minLength: 8)
        hint

        ForEach(Array(actions.enumerated()), id: \.offset) { _, a in
          if a.primary {
            Button(action: a.run) { actionLabel(a).frame(minWidth: 84) }
              .buttonStyle(.borderedProminent)
              .keyboardShortcut("]", modifiers: .command)
              .disabled(!a.enabled)
              .help(a.help)
          } else {
            Button(role: a.destructive ? .destructive : nil, action: a.run) { actionLabel(a) }
              .disabled(!a.enabled)
              .help(a.help)
          }
        }
      }
      .controlSize(.large)
      .padding(.horizontal, 20)
      .padding(.vertical, 12)
    }
    .background(.bar)
  }

  private struct Action {
    var title: String
    var symbol: String?
    var primary = false
    var destructive = false
    var enabled = true
    var help = ""
    var run: () -> Void
  }

  @ViewBuilder
  private func actionLabel(_ a: Action) -> some View {
    if let s = a.symbol, s.hasPrefix("chevron") {
      Label(a.title, systemImage: s).labelStyle(TrailingIconLabelStyle())
    } else if let s = a.symbol {
      Label(a.title, systemImage: s)
    } else {
      Text(a.title)
    }
  }

  private func advance() {
    if let n = step.next { step = n }
  }

  private var actions: [Action] {
    switch step {
    case .build:
      if store.isBuilding {
        return [Action(title: "停止", symbol: "stop.fill", destructive: true, help: "停止製作") { store.cancelBuild() }]
      }
      if store.tracks != nil, store.buildError == nil || store.steps.isEmpty {
        return [
          Action(title: "重新製作", enabled: store.readiness.canBuild, help: "用目前的設定再製作一次", run: build),
          Action(title: "查看驗證結果", symbol: "chevron.forward", primary: true, help: "下一步（⌘]）", run: advance),
        ]
      }
      return [Action(title: store.steps.isEmpty ? "製作 DCP" : "再試一次", symbol: "hammer.fill", primary: true,
                     enabled: store.readiness.canBuild, help: store.readiness.canBuild ? "編碼、封裝、簽章並驗證" : "還有必填項目未完成",
                     run: build)]
    case .verify:
      return [Action(title: "在 Finder 中顯示 DCP", symbol: "folder", primary: true, enabled: store.outputURL != nil,
                     help: "顯示做好的 DCP 資料夾") {
        if let out = store.outputURL { ProjectFiles.reveal(out) }
      }]
    default:
      let progress = store.progress(of: step)
      return [Action(title: progress == .optional ? "略過" : "繼續", symbol: "chevron.forward", primary: true,
                     enabled: Flow.canContinue(progress), help: "下一步（⌘]）", run: advance)]
    }
  }

  @ViewBuilder
  private var hint: some View {
    switch step {
    case .build:
      if store.isBuilding {
        Text("製作中，可以先看其他步驟，進度會留在左邊。").hintStyle()
      } else if !store.readiness.canBuild {
        Label("還需要：" + store.readiness.problems.filter(\.required).map(\.title).joined(separator: "、"),
              systemImage: "exclamationmark.circle.fill").hintStyle(.orange)
      } else if store.tracks == nil {
        Text("編碼 → 封裝與簽章 → 驗證").hintStyle()
      }
    case .verify:
      if store.outputURL == nil { Text("還沒有製作 DCP。").hintStyle() }
    default:
      switch store.progress(of: step) {
      case .missing(let items):
        Label("還需要：" + items.joined(separator: "、"), systemImage: "exclamationmark.circle.fill").hintStyle(.orange)
      case .optional:
        Text("這一步可以略過。").hintStyle()
      case .complete:
        Label("這一步完成了", systemImage: "checkmark.circle.fill").hintStyle(.green)
      }
    }
  }
}

private struct TrailingIconLabelStyle: LabelStyle {
  func makeBody(configuration: Configuration) -> some View {
    HStack(spacing: 5) {
      configuration.title
      configuration.icon.font(.caption.weight(.semibold))
    }
  }
}

private extension View {
  func hintStyle(_ tint: Color? = nil) -> some View {
    self.font(.callout)
      .foregroundStyle(tint.map { AnyShapeStyle($0) } ?? AnyShapeStyle(.secondary))
      .lineLimit(1)
      .truncationMode(.tail)
  }
}
