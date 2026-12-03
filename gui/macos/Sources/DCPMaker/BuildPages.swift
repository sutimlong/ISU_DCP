import DCPMakerKit
import SwiftUI

// MARK: - 標記

struct MarkersPage: View {
  @Bindable var store: ProjectStore
  @State private var editing: [String: String] = [:]

  private var sorted: [(label: String, frame: Int)] {
    store.project.markers.map { ($0.key, $0.value) }.sorted { $0.frame < $1.frame || ($0.frame == $1.frame && $0.label < $1.label) }
  }

  private var fps: Int { store.dcpFrameRate }

  var body: some View {
    Form {
      Section {
        if sorted.isEmpty {
          Text("尚未加入標記").foregroundStyle(.secondary)
        }
        ForEach(sorted, id: \.label) { m in
          HStack(spacing: 12) {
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
            Text(verbatim: "第 \(m.frame) 格").monospacedDigit().foregroundStyle(.secondary).frame(width: 90, alignment: .trailing)
            Button(role: .destructive) { store.project.markers[m.label] = nil } label: { Image(systemName: "minus.circle.fill") }
              .buttonStyle(.borderless).foregroundStyle(.red)
          }
        }
        Menu {
          ForEach(Vocabulary.markerLabels.filter { store.project.markers[$0.id] == nil && !["FFOC", "LFOC"].contains($0.id) }) { l in
            Button("\(l.id)　\(l.detail)") { store.project.markers[l.id] = suggestedFrame(for: l.id) }
          }
        } label: {
          Label("加入標記", systemImage: "plus")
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

  private func suggestedFrame(for label: String) -> Int {
    let total = store.tracks?.totalFrames ?? store.videoProbe.result?.video?.frameCount ?? 0
    switch label {
    case "FFEC", "FFMC": return max(0, total - 60 * fps)
    case "LFEC", "LFMC", "LFOB": return max(0, total - 1)
    default: return 0
    }
  }
}

// MARK: - 製作 DCP

struct BuildPage: View {
  let store: ProjectStore
  let build: () -> Void
  @State private var showLog = false

  var body: some View {
    ScrollView {
      VStack(alignment: .leading, spacing: 18) {
        PageHeader(title: "製作 DCP", subtitle: "影像編碼成 JPEG 2000、聲音轉成 24-bit PCM，封裝成 SMPTE DCP 並以 XML-DSig 簽章。",
                   symbol: "hammer.fill", tint: .indigo)
        if store.steps.isEmpty {
          idle
        } else {
          stepsCard
          if let e = store.buildError, !store.isBuilding {
            Label(e, systemImage: "xmark.octagon.fill")
              .foregroundStyle(.red)
              .textSelection(.enabled)
              .card()
          }
          if !store.encodeWarnings.isEmpty { warningsCard }
          logCard
        }
      }
      .padding(24)
      .frame(maxWidth: 900)
      .frame(maxWidth: .infinity)
    }
  }

  private var idle: some View {
    VStack(spacing: 14) {
      Image(systemName: "film.stack").font(.system(size: 44, weight: .light)).foregroundStyle(.secondary)
      Text(store.readiness.canBuild ? "一切就緒" : "還有必填項目未完成").font(.title3.weight(.semibold))
      Text(store.readiness.canBuild ? "按下「製作 DCP」開始。兩分鐘的 2K 影片約需數分鐘。"
                                    : store.readiness.problems.filter(\.required).map(\.title).joined(separator: "、"))
        .foregroundStyle(.secondary)
      Button(action: build) { Label("製作 DCP", systemImage: "hammer.fill").frame(minWidth: 140) }
        .buttonStyle(.borderedProminent).controlSize(.large)
        .disabled(!store.readiness.canBuild)
    }
    .frame(maxWidth: .infinity)
    .padding(.vertical, 40)
    .card()
  }

  private var stepsCard: some View {
    VStack(alignment: .leading, spacing: 0) {
      ForEach(store.steps) { step in
        StepRow(step: step, rate: step.id == "picture" ? store.pictureRate : nil,
                remaining: step.id == "picture" ? store.pictureRemaining : nil)
        if step.id != store.steps.last?.id { Divider().padding(.leading, 44) }
      }
      Divider().padding(.vertical, 6)
      HStack {
        if store.isBuilding {
          ProgressView().controlSize(.small)
          Text("製作中…").foregroundStyle(.secondary)
          Spacer()
          Button("停止", role: .destructive) { store.cancelBuild() }
        } else {
          if let out = store.outputURL, store.buildError == nil {
            Label("完成", systemImage: "checkmark.circle.fill").foregroundStyle(.green)
            Spacer()
            Button("在 Finder 中顯示") { ProjectFiles.reveal(out) }
          } else {
            Spacer()
          }
          Button("再次製作", action: build).disabled(!store.readiness.canBuild)
        }
      }
      .padding(.top, 4)
    }
    .card()
  }

  private var warningsCard: some View {
    VStack(alignment: .leading, spacing: 6) {
      Label("編碼時的警告", systemImage: "exclamationmark.triangle.fill").foregroundStyle(.orange).font(.headline)
      ForEach(Array(store.encodeWarnings.enumerated()), id: \.offset) { _, w in
        Text(w).font(.callout).textSelection(.enabled)
      }
    }
    .card()
  }

  private var logCard: some View {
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
        .frame(height: 220)
        .background(RoundedRectangle(cornerRadius: 8).fill(Color.black.opacity(0.04)))
        .onChange(of: store.log.last?.id) { _, id in
          if let id { proxy.scrollTo(id, anchor: .bottom) }
        }
      }
    } label: {
      Text("詳細記錄（\(store.log.count) 行）").font(.headline)
    }
    .card()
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
