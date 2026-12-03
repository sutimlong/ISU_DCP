import DCPMakerKit
import SwiftUI

// MARK: - 步驟 5：標記

struct MarkersStep: View {
  @Bindable var store: ProjectStore
  @State private var editing: [String: String] = [:]

  private var sorted: [(label: String, frame: Int)] {
    store.project.markers.map { ($0.key, $0.value) }.sorted { $0.frame < $1.frame || ($0.frame == $1.frame && $0.label < $1.label) }
  }

  private var fps: Int { store.dcpFrameRate }
  private var preview: PreviewModel { store.preview }

  var body: some View {
    Form {
      if store.project.video != nil {
        Section {
          PreviewPane(preview: preview, container: store.project.container, fit: store.project.fit, fps: fps, maxHeight: 230)
        } header: {
          Text("預覽")
        } footer: {
          FormNote("拖動時間軸找到位置，再用「加入標記」或標記旁的 ⌖，把標記設在畫面上的這一格。")
        }
      }

      Section {
        if sorted.isEmpty {
          Text("尚未加入標記").foregroundStyle(.secondary)
        }
        ForEach(sorted, id: \.label) { m in
          HStack(spacing: 10) {
            Text(m.label).font(.system(.body, design: .monospaced).weight(.semibold)).frame(width: 52, alignment: .leading)
            Text(Vocabulary.markerLabels.first { $0.id == m.label }?.detail ?? "")
              .foregroundStyle(.secondary).lineLimit(1)
            Spacer()
            TextField("時間碼", text: Binding(
              get: { editing[m.label] ?? Timecode.string(frames: m.frame, fps: fps) },
              set: { editing[m.label] = $0 }))
              .labelsHidden()
              .font(.system(.body, design: .monospaced))
              .multilineTextAlignment(.trailing)
              .frame(width: 120)
              .onSubmit { commit(m.label) }
            Text(verbatim: "第 \(m.frame) 格").monospacedDigit().foregroundStyle(.secondary).frame(width: 84, alignment: .trailing)
            if preview.hasPicture {
              Button { preview.pause(); preview.seek(to: m.frame) } label: { Image(systemName: "eye") }
                .buttonStyle(.borderless).help("在預覽中看這一格")
              Button { store.project.markers[m.label] = preview.frame } label: { Image(systemName: "scope") }
                .buttonStyle(.borderless).help(Text(verbatim: "設為預覽目前的這一格（第 \(preview.frame) 格）"))
            }
            Button(role: .destructive) { store.project.markers[m.label] = nil } label: { Image(systemName: "minus.circle.fill") }
              .buttonStyle(.borderless).foregroundStyle(.red).help("移除標記")
          }
        }
        Menu {
          ForEach(Vocabulary.markerLabels.filter { store.project.markers[$0.id] == nil && !["FFOC", "LFOC"].contains($0.id) }) { l in
            Button("\(l.id)　\(l.detail)") { add(l.id) }
          }
        } label: {
          Label {
            Text(verbatim: preview.hasPicture && preview.frame > 0 ? "在第 \(preview.frame) 格加入標記" : "加入標記")
          } icon: {
            Image(systemName: "plus")
          }
        }
        .fixedSize()
      } header: {
        Text("CPL 標記")
      } footer: {
        FormNote("時間碼以 \(fps) fps 計，格式 HH:MM:SS:FF，或直接輸入格數後按 Return。FFOC 與 LFOC 會在封裝時自動加入（RDD 52 8.5）。")
      }

      if store.project.kind == "feature" {
        Section {
          HStack {
            StatusDot(ok: store.project.markers["FFEC"] != nil)
            Text("FFEC：片尾字幕開始的那一格")
          }
          HStack {
            StatusDot(ok: store.project.markers["FFMC"] != nil)
            Text("FFMC：滾動字幕開始的那一格（沒有滾動字幕時與 FFEC 相同）")
          }
        } header: {
          Text("劇情長片必填")
        }
      }
    }
    .formStyle(.grouped)
  }

  private func commit(_ label: String) {
    guard let text = editing[label] else { return }
    if let f = Timecode.frames(text, fps: fps) { store.project.markers[label] = f }
    editing[label] = nil
  }

  /// A new marker goes on the frame in the preview; before anything was
  /// scrubbed, on a likely place, which the preview then shows.
  private func add(_ label: String) {
    if preview.hasPicture, preview.frame > 0 {
      store.project.markers[label] = preview.frame
    } else {
      let f = suggestedFrame(for: label)
      store.project.markers[label] = f
      if preview.hasPicture { preview.seek(to: f) }
    }
  }

  private func suggestedFrame(for label: String) -> Int {
    let total = store.tracks?.totalFrames ?? store.videoProbe.result?.video?.frameCount ?? store.preview.clock.frameCount ?? 0
    switch label {
    case "FFEC", "FFMC": return max(0, total - 60 * fps)
    case "LFEC", "LFMC", "LFOB": return max(0, total - 1)
    default: return 0
    }
  }
}

// MARK: - 步驟 6：製作

struct BuildStepPage: View {
  @Bindable var store: ProjectStore
  /// Jumps to the step where a missing item is filled in.
  let go: (FlowStep) -> Void
  @State private var showLog = false
  @AppStorage(Pref.verifyAfterBuild) private var verifyAfterBuild = true

  private var reelChoice: Binding<Double> {
    Binding(get: { store.project.reelSeconds }, set: { store.project.reelSeconds = $0 })
  }

  var body: some View {
    Form {
      if !store.steps.isEmpty {
        progressSection
        if !store.encodeWarnings.isEmpty { warningsSection }
      } else if let out = store.outputURL {
        Section {
          doneRow(out, title: "上次做好的 DCP")
        }
      }
      if !store.isBuilding {
        checklistSection
        outputSection
        signingSection
      }
      if !store.steps.isEmpty { logSection }
    }
    .formStyle(.grouped)
  }

  // MARK: Progress

  private var progressSection: some View {
    Section {
      ForEach(store.steps) { step in
        StepRow(step: step, rate: step.id == "picture" ? store.pictureRate : nil,
                remaining: step.id == "picture" ? store.pictureRemaining : nil)
      }
      if store.isBuilding {
        EmptyView()
      } else if let e = store.buildError {
        Label(e, systemImage: "xmark.octagon.fill").foregroundStyle(.red).textSelection(.enabled)
      } else if let out = store.outputURL {
        doneRow(out, title: "DCP 做好了")
      }
    } header: {
      Text("進度")
    }
  }

  private func doneRow(_ out: URL, title: String) -> some View {
    HStack(spacing: 12) {
      Image(systemName: "checkmark.circle.fill").font(.title2).foregroundStyle(.green)
      VStack(alignment: .leading, spacing: 2) {
        Text(title).font(.body.weight(.semibold))
        Text(store.tracks?.contentTitle ?? out.lastPathComponent)
          .font(.system(.caption, design: .monospaced)).foregroundStyle(.secondary)
          .lineLimit(1).truncationMode(.middle).textSelection(.enabled)
      }
      Spacer()
      Button("在 Finder 中顯示") { ProjectFiles.reveal(out) }
    }
  }

  private var warningsSection: some View {
    Section {
      ForEach(Array(store.encodeWarnings.enumerated()), id: \.offset) { _, w in
        Text(w).font(.callout).textSelection(.enabled)
      }
    } header: {
      Label("編碼時的警告", systemImage: "exclamationmark.triangle.fill").foregroundStyle(.orange)
    }
  }

  private var logSection: some View {
    Section {
      DisclosureGroup(isExpanded: $showLog) {
        ScrollViewReader { proxy in
          ScrollView {
            LazyVStack(alignment: .leading, spacing: 1) {
              ForEach(store.log) { line in
                Text(line.text)
                  .font(.system(size: 11, design: .monospaced))
                  .foregroundStyle(line.kind == .error ? .red : line.kind == .warning ? .orange : .primary)
                  .frame(maxWidth: .infinity, alignment: .leading)
                  .id(line.id)
              }
            }
            .textSelection(.enabled)
            .padding(8)
          }
          .frame(height: 200)
          .background(RoundedRectangle(cornerRadius: 8).fill(Color.black.opacity(0.04)))
          .onChange(of: store.log.last?.id) { _, id in
            if let id { proxy.scrollTo(id, anchor: .bottom) }
          }
        }
      } label: {
        Text(verbatim: "詳細記錄（\(store.log.count) 行）")
      }
    }
  }

  // MARK: Before building

  private var checklistSection: some View {
    Section {
      ForEach(store.readiness.items) { item in
        Button {
          go(Flow.step(for: item.section))
        } label: {
          HStack(alignment: .firstTextBaseline, spacing: 10) {
            StatusDot(ok: item.ok, required: item.required)
            Text(item.title).foregroundStyle(.primary)
            Text(item.detail).font(.callout).foregroundStyle(item.ok || !item.required ? Color.secondary : Color.orange)
              .lineLimit(1).truncationMode(.tail)
            Spacer()
            Text("步驟 \(Flow.step(for: item.section).number)").font(.caption).foregroundStyle(.tertiary)
            Image(systemName: "chevron.right").font(.caption).foregroundStyle(.tertiary)
          }
          .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
      }
    } header: {
      HStack {
        Text("準備項目")
        Spacer()
        if store.readiness.canBuild {
          Label("可以製作了", systemImage: "checkmark.circle.fill").foregroundStyle(.green).font(.callout)
        } else {
          Label("按一下未完成的項目，回到那一步補上", systemImage: "exclamationmark.circle.fill")
            .foregroundStyle(.orange).font(.callout)
        }
      }
    }
  }

  private var outputSection: some View {
    Section {
      LabeledContent("DCP 資料夾") {
        HStack {
          Text(store.project.output.isEmpty ? "dcp/〈ISDCF 片名〉" : store.project.output)
            .lineLimit(1).truncationMode(.middle).foregroundStyle(store.project.output.isEmpty ? .secondary : .primary)
          Button("選擇…") {
            if let u = ProjectFiles.chooseFolder(title: "選擇輸出資料夾", directory: store.folder) {
              store.project.output = store.store(u)
            }
          }
          if !store.project.output.isEmpty {
            Button("預設") { store.project.output = "" }
          }
        }
      }
      LabeledContent("影像碼率") {
        HStack {
          Slider(value: Binding(get: { Double(store.project.targetMbps) },
                                set: { store.project.targetMbps = Int($0.rounded()) }),
                 in: 50...250, step: 10)
          Text("\(store.project.targetMbps) Mbps").monospacedDigit().frame(width: 76, alignment: .trailing)
        }
      }
      Picker("分段（Reel）", selection: reelChoice) {
        Text("單一段").tag(0.0)
        Text("每 10 分鐘").tag(600.0)
        Text("每 15 分鐘").tag(900.0)
        Text("每 20 分鐘").tag(1200.0)
        if ![0.0, 600, 900, 1200].contains(store.project.reelSeconds) {
          Text("每 \(Int(store.project.reelSeconds)) 秒").tag(store.project.reelSeconds)
        }
      }
    } header: {
      Text("輸出")
    } footer: {
      FormNote("預設放在專案檔旁邊的 dcp 資料夾。DCI 上限 250 Mbps；150 Mbps 對 2K 已有餘裕。")
    }
  }

  private var signingSection: some View {
    Section {
      LabeledContent("簽章憑證") {
        HStack {
          Text(keystoreText).foregroundStyle(.secondary)
          SettingsLink { Text("管理…") }
        }
      }
      Toggle("製作後自動驗證", isOn: $verifyAfterBuild)
    } header: {
      Text("簽章與驗證")
    } footer: {
      FormNote("CPL 與 PKL 會以 XML-DSig 簽章。密語存放在「鑰匙圈」，不會寫進專案檔。")
    }
  }

  private var keystoreText: String {
    switch KeystoreState.of(AppEnvironment.keystore()) {
    case .missing: return "第一次製作時建立，會請你設定密語"
    case .plain: return "已就緒（私鑰未加密）"
    case .encrypted: return "已就緒"
    }
  }
}

struct StepRow: View {
  let step: BuildStep
  let rate: Double?
  let remaining: TimeInterval?

  var body: some View {
    HStack(alignment: .center, spacing: 14) {
      icon.frame(width: 30)
      VStack(alignment: .leading, spacing: 5) {
        HStack {
          Text(step.title).font(.body.weight(.medium))
          Spacer()
          Text(trailing).font(.callout).monospacedDigit().foregroundStyle(.secondary)
        }
        if step.status == .running, let f = step.fraction {
          ProgressView(value: f).progressViewStyle(.linear)
        } else if step.status == .running {
          ProgressView().progressViewStyle(.linear)
        }
        if !step.detail.isEmpty {
          Text(step.detail).font(.caption).foregroundStyle(step.status == .failed ? .red : .secondary)
            .lineLimit(3).textSelection(.enabled)
        }
      }
    }
    .padding(.vertical, 10)
  }

  private var trailing: String {
    var parts: [String] = []
    if let r = rate, step.status == .running { parts.append(String(format: "%.1f 格/秒", r)) }
    if let t = remaining, step.status == .running, t.isFinite { parts.append("剩餘約 \(Timecode.duration(seconds: t))") }
    if step.status == .running, let f = step.fraction { parts.append("\(Int(f * 100))%") }
    return parts.joined(separator: " · ")
  }

  @ViewBuilder
  private var icon: some View {
    switch step.status {
    case .pending:
      Image(systemName: step.symbol).foregroundStyle(.tertiary).font(.title3)
    case .running:
      Image(systemName: step.symbol).foregroundStyle(Color.accentColor).font(.title3)
        .symbolEffect(.pulse, options: .repeating)
    case .done:
      Image(systemName: "checkmark.circle.fill").foregroundStyle(.green).font(.title3)
    case .failed:
      Image(systemName: "xmark.circle.fill").foregroundStyle(.red).font(.title3)
    case .skipped:
      Image(systemName: "minus.circle").foregroundStyle(.tertiary).font(.title3)
    case .cancelled:
      Image(systemName: "stop.circle").foregroundStyle(.secondary).font(.title3)
    }
  }
}

// MARK: - 金鑰庫密語

struct PassphraseSheet: View {
  let creating: Bool
  let keystore: URL
  let done: ((String, Bool)?) -> Void
  @State private var text = ""
  @State private var again = ""
  @State private var remember = true
  @State private var noPassphrase = false

  private var valid: Bool {
    if creating && noPassphrase { return true }
    if creating { return text.count >= 8 && text == again }
    return !text.isEmpty
  }

  var body: some View {
    VStack(alignment: .leading, spacing: 16) {
      HStack(spacing: 14) {
        Image(systemName: creating ? "signature" : "key.fill")
          .font(.system(size: 30)).foregroundStyle(Color.accentColor).frame(width: 44)
        VStack(alignment: .leading, spacing: 4) {
          Text(creating ? "建立簽章憑證" : "輸入金鑰庫密語").font(.title3.weight(.semibold))
          Text(creating
               ? "第一次封裝時會產生一組 ST 430-2 憑證鏈（根、中繼、簽章），用來簽署 CPL 與 PKL。請設定保護私鑰的密語。"
               : "簽章私鑰以密語加密。密語只會交給 dcpmaker，不會寫入專案檔。")
            .font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
        }
      }
      Form {
        if !(creating && noPassphrase) {
          SecureField("密語", text: $text, prompt: Text(creating ? "至少 8 個字元" : "密語"))
          if creating { SecureField("再輸入一次", text: $again, prompt: Text("確認密語")) }
        }
        if creating {
          Toggle("不設密語（私鑰以明文存放，只限本機權限保護）", isOn: $noPassphrase)
        }
        Toggle("記住在「鑰匙圈」中", isOn: $remember).disabled(creating && noPassphrase)
      }
      .formStyle(.grouped)
      .scrollContentBackground(.hidden)
      .scrollDisabled(true)
      .frame(height: creating ? 190 : 120)
      if creating && !noPassphrase && !text.isEmpty && (text.count < 8 || (!again.isEmpty && text != again)) {
        Text(text.count < 8 ? "密語至少 8 個字元。" : "兩次輸入不一致。").font(.caption).foregroundStyle(.orange)
      }
      Text("金鑰庫：\(keystore.path(percentEncoded: false))").font(.caption).foregroundStyle(.secondary)
      HStack {
        Spacer()
        Button("取消", role: .cancel) { done(nil) }.keyboardShortcut(.cancelAction)
        Button(creating ? "建立並繼續" : "繼續") {
          done((creating && noPassphrase) ? ("", false) : (text, remember))
        }
        .keyboardShortcut(.defaultAction)
        .disabled(!valid)
      }
    }
    .padding(22)
    .frame(width: 480)
  }
}
