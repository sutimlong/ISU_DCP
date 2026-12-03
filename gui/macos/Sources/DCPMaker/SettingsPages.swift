import DCPMakerKit
import SwiftUI
import UniformTypeIdentifiers

// MARK: - 影片設定

struct GeneralPage: View {
  @Bindable var store: ProjectStore

  private var reelChoice: Binding<Double> {
    Binding(get: { store.project.reelSeconds }, set: { store.project.reelSeconds = $0 })
  }

  var body: some View {
    Form {
      Section {
        TextField("片名", text: $store.project.title, prompt: Text("完整片名，顯示在放映伺服器上"))
        Picker("類型", selection: $store.project.kind) {
          ForEach(Vocabulary.kinds) { k in
            Text(k.title).tag(k.id)
          }
        }
        TextField("發行者", text: $store.project.issuer)
      } header: {
        Text("影片")
      }

      Section {
        Picker("畫幅", selection: $store.project.container) {
          ForEach(Vocabulary.containers) { c in Text(c.title).tag(c.id) }
        }
        .pickerStyle(.segmented)
        FramingPreview(container: store.project.container,
                       source: store.videoProbe.result?.video.map { ($0.width, $0.height) },
                       sar: store.videoProbe.result?.video?.sar ?? 1,
                       fit: store.project.fit)
        Picker("比例不同時", selection: $store.project.fit) {
          ForEach(Vocabulary.fits) { f in Text("\(f.title)（\(f.detail)）").tag(f.id) }
        }
        Picker("影格率", selection: $store.project.frameRate) {
          Text("與來源相同").tag(Int?.none)
          Divider()
          ForEach(Vocabulary.frameRates, id: \.self) { r in Text("\(r) fps").tag(Int?.some(r)) }
        }
        Picker("來源色彩", selection: $store.project.color) {
          ForEach(Vocabulary.colors) { c in Text(c.title).tag(c.id) }
        }
      } header: {
        Text("畫面")
      } footer: {
        FormNote(Vocabulary.containers.first { $0.id == store.project.container }?.detail ?? "")
      }

      Section {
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
        Text("編碼")
      } footer: {
        FormNote("DCI 上限 250 Mbps；150 Mbps 對 2K 已有餘裕。每段至少 1 秒，第一段建議長於 4 秒。")
      }

      Section {
        TextField("片名代碼", text: $store.project.isdcf.title, prompt: Text("例如 MYFILM（留白則取自片名）"))
        TextField("片商", text: $store.project.isdcf.studio, prompt: Text("例如 ISU"))
        TextField("製作單位", text: $store.project.isdcf.facility, prompt: Text("例如 ISU"))
        TextField("發行地區", text: $store.project.isdcf.territory, prompt: Text("INT 或 TW"))
        TextField("分級", text: $store.project.isdcf.rating, prompt: Text("選填"))
        Stepper("版本 \(store.project.isdcf.version)", value: $store.project.isdcf.version, in: 1...99)
        Toggle("自訂 ContentTitleText", isOn: Binding(
          get: { store.project.contentTitle != nil },
          set: { store.project.contentTitle = $0 ? (store.tracks?.contentTitle ?? "") : nil }))
        if store.project.contentTitle != nil {
          TextField("ContentTitleText", text: Binding(get: { store.project.contentTitle ?? "" },
                                                      set: { store.project.contentTitle = $0 }))
            .font(.system(.body, design: .monospaced))
        }
      } header: {
        Text("ISDCF 命名")
      } footer: {
        if let t = store.tracks?.contentTitle {
          FormNote("上次產生：\(t)").textSelection(.enabled)
        } else {
          FormNote("ContentTitleText 依 ISDCF Digital Cinema Naming Convention 自動產生。")
        }
      }

      Section("輸出") {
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
      }
    }
    .formStyle(.grouped)
  }
}

// MARK: - 影像

struct VideoPage: View {
  @Bindable var store: ProjectStore
  @State private var sequenceMode = false

  var body: some View {
    Form {
      Section {
        Picker("來源", selection: $sequenceMode) {
          Text("影片檔").tag(false)
          Text("圖片序列").tag(true)
        }
        .pickerStyle(.segmented)
      }
      if sequenceMode { sequenceSection } else { movieSection }
      if store.project.video != nil {
        Section("畫面配置") {
          FramingPreview(container: store.project.container,
                         source: store.videoProbe.result?.video.map { ($0.width, $0.height) },
                         sar: store.videoProbe.result?.video?.sar ?? 1, fit: store.project.fit)
        }
      }
    }
    .formStyle(.grouped)
    .onAppear { sequenceMode = store.project.video?.isSequence ?? false }
  }

  @ViewBuilder
  private var movieSection: some View {
    Section {
      if let url = store.videoURL, store.project.video?.isSequence == false {
        FileCard(url: url, symbol: "film", tint: .indigo,
                 onReplace: { if let u = ProjectFiles.chooseFile(title: "選擇影片", types: UTType.mediaFiles) { store.setVideo(u) } },
                 onRemove: { store.project.video = nil }) {
          probeView
        }
      } else {
        DropZone(title: "加入影片", message: "把影片檔拖曳到這裡。\nProRes、DNxHD、H.264、FFV1… FFmpeg 讀得到的都可以。",
                 symbol: "film.stack", types: UTType.mediaFiles) { store.setVideo($0) }
      }
    } header: {
      Text("影片檔")
    }
  }

  @ViewBuilder
  private var probeView: some View {
    switch store.videoProbe {
    case .loading: ProgressView().controlSize(.small)
    case .failed(let m): Label(m, systemImage: "exclamationmark.triangle").foregroundStyle(.orange).font(.callout)
    case .ok(let r):
      if let v = r.video {
        InfoGrid(rows: [
          ("解析度", "\(v.width) × \(v.height)" + (v.sar != 1 ? "（像素比 \(v.sampleAspectRatio[0]):\(v.sampleAspectRatio[1])）" : "")),
          ("影格率", "\(v.fpsText) fps"),
          ("長度", v.durationSeconds.map { "\(Timecode.duration(seconds: $0))（\(v.frameCount ?? 0) 格）" } ?? "未知"),
          ("編碼", "\(v.codec) · \(v.pixelFormat) · \(v.bits)-bit"),
        ])
        if v.frameRate.count == 2, v.frameRate[1] != 1 {
          Label("非整數影格率：會改標為 \(Int(v.fps.rounded())) fps，聲音同步加速 0.1%。", systemImage: "info.circle")
            .font(.caption).foregroundStyle(.secondary)
        }
      } else {
        Label("這個檔案沒有影像軌。", systemImage: "exclamationmark.triangle").foregroundStyle(.orange)
      }
    case .none: EmptyView()
    }
  }

  @ViewBuilder
  private var sequenceSection: some View {
    Section {
      LabeledContent("檔名樣式") {
        HStack {
          TextField("檔名樣式", text: Binding(
            get: { store.project.video?.sequence ?? "" },
            set: { store.project.video = .init(sequence: $0, frameRate: store.project.video?.frameRate?.first ?? 24,
                                                startNumber: store.project.video?.startNumber ?? 0) }),
            prompt: Text("frames/f_%06d.tif"))
            .labelsHidden()
            .font(.system(.body, design: .monospaced))
          Button("選擇第一張…") { chooseFirstFrame() }
        }
      }
      Picker("影格率", selection: Binding(
        get: { store.project.video?.frameRate?.first ?? 24 },
        set: { r in
          if var v = store.project.video, v.isSequence { v.frameRate = [r, 1]; store.project.video = v }
        })) {
        ForEach(Vocabulary.frameRates, id: \.self) { Text("\($0) fps").tag($0) }
      }
      Stepper("起始編號 \(store.project.video?.startNumber ?? 0)", value: Binding(
        get: { store.project.video?.startNumber ?? 0 },
        set: { n in if var v = store.project.video, v.isSequence { v.startNumber = n; store.project.video = v } }),
        in: 0...10_000_000)
    } header: {
      Text("圖片序列")
    } footer: {
      FormNote("TIFF、DPX、PNG、EXR 等，以 printf 樣式表示編號，例如 shot_%06d.tif。")
    }
  }

  /// "f_000001.tif" -> pattern "f_%06d.tif", start 1.
  private func chooseFirstFrame() {
    guard let u = ProjectFiles.chooseFile(title: "選擇序列的第一張圖", types: [.image, .tiff, .png, UTType(filenameExtension: "dpx") ?? .image,
                                                                         UTType(filenameExtension: "exr") ?? .image]) else { return }
    let name = u.deletingPathExtension().lastPathComponent
    guard let range = name.range(of: #"\d+$"#, options: .regularExpression) else { return }
    let digits = name[range]
    let pattern = String(name[..<range.lowerBound]) + "%0\(digits.count)d." + u.pathExtension
    let file = u.deletingLastPathComponent().appendingPathComponent(pattern)
    store.project.video = .init(sequence: store.store(file), frameRate: store.project.frameRate ?? 24, startNumber: Int(digits) ?? 0)
  }
}

// MARK: - 聲音

struct AudioPage: View {
  @Bindable var store: ProjectStore

  var body: some View {
    Form {
      Section {
        if let url = store.audioURL {
          FileCard(url: url, symbol: "waveform", tint: .pink,
                   onReplace: { if let u = ProjectFiles.chooseFile(title: "選擇聲音", types: UTType.audioFiles) { store.setAudio(u) } },
                   onRemove: { store.project.audio = [] }) {
            probeView
          }
        } else {
          DropZone(title: "加入聲音", message: "5.1 或 7.1 的 WAV，或含聲音的影片檔。\n可以直接用影像那個檔案。",
                   symbol: "speaker.wave.3", types: UTType.audioFiles) { store.setAudio($0) }
          if let v = store.videoURL, store.project.video?.isSequence == false {
            Button("使用影像檔中的聲音（\(v.lastPathComponent)）") { store.setAudio(v) }
          }
        }
      } header: {
        Text("聲音檔")
      }

      Section {
        LanguageField(title: "對白語言", tag: $store.project.soundLanguage, prompt: "例如 zh、cmn")
        TextField("ISDCF 語言代碼", text: $store.project.isdcf.audioLanguage, prompt: Text("留白則由對白語言推得"))
      } header: {
        Text("語言")
      } footer: {
        FormNote("寫入 CPL 的 MainSound Language 與 MCA 標籤（RFC 5646）。")
      }

      if store.audioURL != nil { mappingSection }
    }
    .formStyle(.grouped)
  }

  @ViewBuilder
  private var probeView: some View {
    switch store.audioProbe {
    case .loading: ProgressView().controlSize(.small)
    case .failed(let m): Label(m, systemImage: "exclamationmark.triangle").foregroundStyle(.orange).font(.callout)
    case .ok(let r):
      if let a = r.audio {
        InfoGrid(rows: [
          ("聲道", "\(a.channels) 聲道" + (a.layout.isEmpty || a.layout.contains("channel") ? "" : "（\(a.layout)）")),
          ("取樣", "\(a.sampleRate / 1000) kHz" + (a.bits > 0 ? " · \(a.bits)-bit" : "") + " · \(a.codec)"),
          ("輸出", "48 kHz · 24-bit · SMPTE Configuration 4（16 聲道）"),
        ])
        if a.sampleRate != 48000 {
          Label("會重新取樣為 48 kHz。", systemImage: "info.circle").font(.caption).foregroundStyle(.secondary)
        }
      } else {
        Label("這個檔案沒有聲音軌。", systemImage: "exclamationmark.triangle").foregroundStyle(.orange)
      }
    case .none: EmptyView()
    }
  }

  private var channelCount: Int { store.audioProbe.result?.audio?.channels ?? store.project.audio.first?.map?.count ?? 6 }

  @ViewBuilder
  private var mappingSection: some View {
    Section {
      Toggle("依聲道配置自動對應", isOn: Binding(
        get: { store.project.audio.first?.map == nil },
        set: { auto in
          guard !store.project.audio.isEmpty else { return }
          store.project.audio[0].map = auto ? nil : defaultMap(channelCount)
        }))
      if let map = store.project.audio.first?.map {
        ForEach(0..<map.count, id: \.self) { i in
          Picker(channelName(i), selection: Binding(
            get: { store.project.audio.first?.map?[safe: i] ?? "-" },
            set: { store.project.audio[0].map?[i] = $0 })) {
            ForEach(Vocabulary.channelTargets) { t in Text(t.title).tag(t.id) }
          }
        }
      }
    } header: {
      Text("聲道對應")
    } footer: {
      FormNote("自動對應以 SMPTE 順序（L R C LFE Ls Rs …）處理主聲道；有 HI/VI-N 或非標準順序時請手動指定。")
    }
  }

  private func channelName(_ i: Int) -> String {
    let names = store.audioProbe.result?.audio?.channelNames ?? []
    let n = names[safe: i].flatMap { $0 == "NONE" ? nil : $0 }
    return "來源聲道 \(i + 1)" + (n.map { "（\($0)）" } ?? "")
  }

  private func defaultMap(_ n: Int) -> [String] {
    let order = ["L", "R", "C", "LFE", "Ls", "Rs", "Lrs", "Rrs"]
    return (0..<n).map { $0 < order.count ? order[$0] : "-" }
  }
}

// MARK: - 字幕

struct SubtitlePage: View {
  @Bindable var store: ProjectStore

  private var sub: Binding<Project.Subtitle>? {
    guard store.project.subtitles.first != nil else { return nil }
    return Binding(get: { store.project.subtitles[0] }, set: { store.project.subtitles = [$0] })
  }

  var body: some View {
    Form {
      Section {
        if let url = store.subtitleURL {
          FileCard(url: url, symbol: "captions.bubble.fill", tint: .orange,
                   onReplace: { if let u = ProjectFiles.chooseFile(title: "選擇字幕", types: [.srt, .plainText]) { store.setSubtitle(u) } },
                   onRemove: { store.project.subtitles = [] }) {
            srtInfo
          }
        } else {
          DropZone(title: "加入字幕", message: "SubRip（.srt）字幕，UTF-8 或 UTF-16。\n會轉成 SMPTE Timed Text 並嵌入字型。",
                   symbol: "captions.bubble", types: [.srt, .plainText]) { store.setSubtitle($0) }
        }
      } header: {
        Text("字幕檔")
      }

      if let s = sub {
        Section {
          LanguageField(title: "字幕語言", tag: s.language)
          if s.wrappedValue.language.contains("-") {
            Label("ClairMeta 1.6.3 無法辨識帶子標籤的語言，若交付端用 ClairMeta 檢查，建議改用 zh。",
                  systemImage: "exclamationmark.triangle")
              .font(.caption).foregroundStyle(.orange)
          }
        } header: {
          Text("語言")
        }

        Section {
          if let f = store.fontURL {
            FileCard(url: f, symbol: "f.cursive", tint: .teal,
                     onReplace: { if let u = ProjectFiles.chooseFile(title: "選擇字型", types: UTType.fontFiles) { store.setFont(u) } },
                     onRemove: { store.project.subtitles[0].font = "" }) {
              fontInfo
            }
          } else {
            DropZone(title: "加入字型", message: "TrueType / OpenType 字型，必須含有字幕用到的每個字。\n只會嵌入用到的字形。",
                     symbol: "f.cursive", types: UTType.fontFiles) { store.setFont($0) }
          }
        } header: {
          Text("字型")
        }

        Section {
          Stepper("字級 \(s.wrappedValue.size) pt", value: s.size, in: 20...80)
          LabeledContent("距離底部") {
            HStack {
              Slider(value: s.vposition, in: 0...40, step: 0.5)
              Text(String(format: "%.1f%%", s.wrappedValue.vposition)).monospacedDigit().frame(width: 56, alignment: .trailing)
            }
          }
          LabeledContent("時間偏移") {
            HStack {
              Stepper(value: s.offsetFrames, in: -100_000...100_000) {
                Text("\(s.wrappedValue.offsetFrames) 格")
                  .monospacedDigit()
              }
              Text(offsetText(s.wrappedValue.offsetFrames)).foregroundStyle(.secondary).monospacedDigit()
            }
          }
        } header: {
          Text("樣式與時間")
        } footer: {
          FormNote("第一句字幕建議晚於 4 秒；每句至少 15 格、相鄰兩句間隔至少 2 格。")
        }
      }
    }
    .formStyle(.grouped)
  }

  private func offsetText(_ frames: Int) -> String {
    (frames < 0 ? "−" : "+") + Timecode.string(frames: abs(frames), fps: store.dcpFrameRate)
  }

  @ViewBuilder
  private var srtInfo: some View {
    switch store.subtitleProbe {
    case .loading: ProgressView().controlSize(.small)
    case .failed(let m): Label(m, systemImage: "exclamationmark.triangle").foregroundStyle(.orange).font(.callout)
    case .ok(let r):
      if let s = r.subtitle {
        InfoGrid(rows: [
          ("字幕", "\(s.cues) 句 · \(s.characters) 個不同字元"),
          ("時間", s.firstMs.map { first in
            "\(Timecode.duration(seconds: Double(first) / 1000)) – \(Timecode.duration(seconds: Double(s.lastMs ?? first) / 1000))"
          } ?? "—"),
        ])
        if let first = s.firstMs, first < 4000 {
          Label("第一句字幕早於 4 秒，部分伺服器會漏掉或顯示異常。", systemImage: "exclamationmark.triangle")
            .font(.caption).foregroundStyle(.orange)
        }
        ForEach(Array(s.findings.enumerated()), id: \.offset) { _, f in
          Label(f.message, systemImage: f.level == "error" ? "xmark.octagon" : "exclamationmark.triangle")
            .font(.caption).foregroundStyle(f.level == "error" ? .red : .orange)
        }
      }
    case .none: EmptyView()
    }
  }

  @ViewBuilder
  private var fontInfo: some View {
    VStack(alignment: .leading, spacing: 8) {
      if case .ok(let r) = store.fontProbe, let f = r.font {
        InfoGrid(rows: [("字型", f.family.isEmpty ? "（無名稱）" : f.family), ("字形", "\(f.glyphs) 個 · \(formatBytes(f.bytes))")])
      }
      if case .ok(let r) = store.subtitleProbe, let c = r.subtitle?.font {
        if c.missingCount == 0 {
          Label("涵蓋字幕用到的所有字元", systemImage: "checkmark.circle.fill").foregroundStyle(.green).font(.callout)
        } else {
          VStack(alignment: .leading, spacing: 4) {
            Label("缺少 \(c.missingCount) 個字，上機會變成空白", systemImage: "xmark.octagon.fill")
              .foregroundStyle(.red).font(.callout.weight(.medium))
            Text(c.missing).font(.title3).textSelection(.enabled).lineLimit(3)
          }
        }
      }
    }
  }
}

extension Array {
  subscript(safe i: Int) -> Element? { indices.contains(i) ? self[i] : nil }
}
