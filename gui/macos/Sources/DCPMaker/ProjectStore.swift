import AppKit
import DCPMakerKit
import Foundation
import Observation

/// What a probe of one source file gave.
enum ProbeState: Equatable {
  case none
  case loading
  case ok(ProbeResult)
  case failed(String)

  var result: ProbeResult? {
    if case .ok(let r) = self { return r }
    return nil
  }
}

/// One step of "製作 DCP".
struct BuildStep: Identifiable, Equatable {
  enum Status: Equatable { case pending, running, done, failed, skipped, cancelled }
  let id: String
  let title: String
  let symbol: String
  var status: Status = .pending
  var detail: String = ""
  var fraction: Double?
}

struct LogLine: Identifiable, Equatable {
  enum Kind { case info, warning, error }
  let id: Int
  let text: String
  let kind: Kind
}

/// A request for the keystore passphrase, answered by a sheet.
struct PassphraseRequest: Identifiable {
  let id = UUID()
  let creating: Bool       // a new keystore is about to be made
  let keystore: URL
  let answer: CheckedContinuation<(String, Bool)?, Never>
}

/// The open project: the file, its autosave, source probes, the preview and
/// the build / verify runs. All work goes through the dcpmaker CLI.
@MainActor @Observable
final class ProjectStore {
  let url: URL
  var folder: URL { url.deletingLastPathComponent() }

  var project: Project {
    didSet {
      guard project != oldValue else { return }
      scheduleSave()
      refreshProbes(old: oldValue)
    }
  }
  private(set) var loadError: String?
  private(set) var saveError: String?
  private(set) var lastSaved: Date?
  @ObservationIgnored private var saveTask: Task<Void, Never>?

  private(set) var videoProbe: ProbeState = .none
  private(set) var audioProbe: ProbeState = .none
  private(set) var subtitleProbe: ProbeState = .none
  private(set) var fontProbe: ProbeState = .none

  private(set) var steps: [BuildStep] = []
  private(set) var isBuilding = false
  private(set) var buildError: String?
  private(set) var buildFinished: Date?
  private(set) var log: [LogLine] = []
  private(set) var encodeWarnings: [String] = []
  private(set) var pictureRate: Double?
  private(set) var pictureRemaining: TimeInterval?
  private(set) var tracks: EncodedTracks?
  var passphraseRequest: PassphraseRequest?
  @ObservationIgnored private var job: CLI.Job?
  @ObservationIgnored private var pictureStart: Date?

  let verify: VerifyModel
  let preview = PreviewModel()

  init(url: URL) {
    self.url = url
    var p = Project(title: url.deletingPathExtension().lastPathComponent)
    var problem: String?
    do { p = try Project.load(from: url) } catch { problem = error.localizedDescription }
    project = p
    loadError = problem
    verify = VerifyModel(reportBase: url)
    tracks = EncodedTracks.load(projectURL: url)
    verify.loadSaved()
    refreshProbes(old: nil)
  }

  // MARK: - Paths

  func resolve(_ stored: String) -> URL { ProjectPath.resolve(stored, projectFolder: folder) }
  func store(_ file: URL) -> String { ProjectPath.stored(file, projectFolder: folder) }

  var videoURL: URL? { project.video?.path.map(resolve) }
  var audioURL: URL? { project.audio.first.map { resolve($0.path) } }
  var subtitleURL: URL? { project.subtitles.first.map { resolve($0.path) } }
  var fontURL: URL? { project.subtitles.first.flatMap { $0.font.isEmpty ? nil : resolve($0.font) } }
  var outputURL: URL? { tracks.map { URL(fileURLWithPath: $0.output) } }

  /// Frame rate of the DCP: the project's, else the source's (integer rates only).
  var dcpFrameRate: Int {
    if let r = project.frameRate { return r }
    if let v = videoProbe.result?.video { return max(1, Int(v.fps.rounded())) }
    if let r = project.video?.frameRate, r.count == 2, r[1] > 0 { return r[0] / r[1] }
    return 24
  }

  var readiness: Readiness {
    Readiness.check(project, subtitleFontMissing: subtitleProbe.result?.subtitle?.font?.missingCount)
  }

  // MARK: - Flow

  func progress(of step: FlowStep) -> Flow.Progress {
    Flow.progress(of: step, project: project, readiness: readiness)
  }

  /// The step a project opens at.
  var landingStep: FlowStep {
    Flow.landing(project: project, readiness: readiness, hasOutput: tracks != nil && verify.report != nil)
  }

  /// The last build in this session ran to the end.
  var buildSucceeded: Bool {
    !isBuilding && !steps.isEmpty && buildError == nil && steps.allSatisfy { $0.status == .done || $0.status == .skipped }
  }

  /// Leaving the project: write it out and let go of the picture.
  func close() {
    saveNow()
    preview.close()
  }

  // MARK: - Saving

  private func scheduleSave() {
    saveTask?.cancel()
    saveTask = Task { [weak self] in
      try? await Task.sleep(for: .milliseconds(400))
      guard !Task.isCancelled else { return }
      self?.saveNow()
    }
  }

  func saveNow() {
    saveTask?.cancel()
    saveTask = nil
    do {
      try project.save(to: url)
      lastSaved = Date()
      saveError = nil
    } catch {
      saveError = error.localizedDescription
    }
  }

  // MARK: - Probes

  private func refreshProbes(old: Project?) {
    if old?.video != project.video {
      if let v = project.video, let path = v.path {
        preview.prepare()
        probe(resolve(path), into: \.videoProbe)
      } else {
        videoProbe = .none
        updatePreview()
      }
    }
    if old?.audio.first?.path != project.audio.first?.path {
      if let a = audioURL { probe(a, into: \.audioProbe) } else { audioProbe = .none }
    }
    let oldSub = old?.subtitles.first
    let sub = project.subtitles.first
    if oldSub?.path != sub?.path || oldSub?.font != sub?.font {
      if let s = subtitleURL { probe(s, font: fontURL, into: \.subtitleProbe) } else { subtitleProbe = .none }
      if let f = fontURL { probe(f, into: \.fontProbe) } else { fontProbe = .none }
    }
  }

  private func probe(_ file: URL, font: URL? = nil, into key: ReferenceWritableKeyPath<ProjectStore, ProbeState>) {
    self[keyPath: key] = .loading
    Task {
      do {
        let cli = try AppEnvironment.cli()
        var args = ["probe", file.path]
        if let f = font { args += ["--font", f.path] }
        let r = try await cli.json(ProbeResult.self, args)
        guard stillWanted(file, key) else { return }
        self[keyPath: key] = .ok(r)
      } catch {
        guard stillWanted(file, key) else { return }
        self[keyPath: key] = .failed(error.localizedDescription)
      }
      if key == \.videoProbe { updatePreview() }
    }
  }

  /// False when the picture was replaced while its probe was running.
  private func stillWanted(_ file: URL, _ key: ReferenceWritableKeyPath<ProjectStore, ProbeState>) -> Bool {
    key != \.videoProbe || videoURL == file
  }

  /// Points the preview at the project's picture (after its probe, for a movie).
  private func updatePreview() {
    guard let v = project.video else {
      preview.load(nil, video: nil)
      return
    }
    if let pattern = v.sequence {
      preview.load(PreviewSource(url: resolve(pattern), isSequence: true, sequenceRate: v.frameRate?.first ?? 24,
                                 startNumber: v.startNumber ?? 0), video: nil)
    } else if let path = v.path {
      if case .loading = videoProbe { return }  // the probe's answer brings us back here
      preview.load(PreviewSource(url: resolve(path)), video: videoProbe.result?.video)
    }
  }

  func reprobeAll() { refreshProbes(old: nil) }

  // MARK: - Editing helpers

  func setVideo(_ file: URL) { project.video = .init(path: store(file)) }

  func setAudio(_ file: URL) {
    if project.audio.isEmpty {
      project.audio = [.init(path: store(file))]
    } else {
      project.audio[0] = .init(path: store(file))
    }
  }

  func setSubtitle(_ file: URL) {
    if var s = project.subtitles.first {
      s.path = store(file)
      project.subtitles = [s]
    } else {
      project.subtitles = [.init(path: store(file), language: "zh", font: "")]
    }
  }

  func setFont(_ file: URL) {
    guard var s = project.subtitles.first else { return }
    s.font = store(file)
    project.subtitles = [s]
  }

  // MARK: - Build: encode, package (signed), verify

  var hasPreviousBuild: Bool { tracks != nil }

  func build() {
    guard !isBuilding else { return }
    Task { await runBuild() }
  }

  func cancelBuild() {
    job?.cancel()
    verify.cancel()
  }

  private func appendLog(_ text: String, _ kind: LogLine.Kind = .info) {
    log.append(LogLine(id: (log.last?.id ?? 0) + 1, text: text, kind: kind))
    if log.count > 3000 { log.removeFirst(log.count - 3000) }
  }

  private func setStep(_ id: String, _ status: BuildStep.Status, detail: String? = nil, fraction: Double?? = nil) {
    guard let i = steps.firstIndex(where: { $0.id == id }) else { return }
    steps[i].status = status
    if let d = detail { steps[i].detail = d }
    if let f = fraction { steps[i].fraction = f }
  }

  private func runBuild() async {
    saveNow()
    isBuilding = true
    buildError = nil
    buildFinished = nil
    log = []
    encodeWarnings = []
    pictureRate = nil
    pictureRemaining = nil
    steps = [
      BuildStep(id: "picture", title: "影像編碼", symbol: "film"),
      BuildStep(id: "sound", title: "聲音", symbol: "speaker.wave.3"),
      BuildStep(id: "subtitles", title: "字幕", symbol: "captions.bubble"),
      BuildStep(id: "package", title: "封裝與簽章", symbol: "signature"),
      BuildStep(id: "verify", title: "驗證", symbol: "checkmark.seal"),
    ]
    if project.subtitles.isEmpty { setStep("subtitles", .skipped, detail: "沒有字幕") }
    defer {
      isBuilding = false
      job = nil
      buildFinished = Date()
    }

    // The signing key first, so nothing asks for it halfway through.
    let keystore = AppEnvironment.keystore()
    var passphrase: String?
    let state = KeystoreState.of(keystore)
    if state != .plain {
      if let saved = Keychain.passphrase(for: keystore) {
        passphrase = saved
      } else {
        guard let (text, remember) = await askPassphrase(creating: state == .missing, keystore: keystore) else {
          cancelRemaining(from: "picture")
          buildError = "已取消：需要簽章金鑰庫的密語。"
          return
        }
        passphrase = text
        if remember && !text.isEmpty { Keychain.store(text, for: keystore) }
      }
    }

    let cli: CLI
    do {
      cli = try AppEnvironment.cli(passphrase: passphrase)
    } catch {
      buildError = error.localizedDescription
      cancelRemaining(from: "picture")
      return
    }

    // 1. encode
    var args = ["encode", url.path, "--progress", "--force"]
    if AppEnvironment.threads > 0 { args += ["--threads", String(AppEnvironment.threads)] }
    setStep("picture", .running, detail: "準備中…")
    pictureStart = Date()
    guard await run(cli, args, step: "picture") else { return }
    tracks = EncodedTracks.load(projectURL: url)

    // 2. package
    setStep("package", .running, detail: "寫入 CPL、PKL、ASSETMAP 並簽章…")
    guard await run(cli, ["package", url.path], step: "package") else {
      if state == .encrypted { Keychain.remove(for: keystore) }  // ask again next time
      return
    }
    setStep("package", .done, detail: KeystoreState.of(keystore) == .plain ? "已簽章（私鑰未加密）" : "已簽章")

    // 3. verify
    guard AppEnvironment.verifyAfterBuild, let out = outputURL else {
      setStep("verify", .skipped, detail: "未設定在製作後驗證")
      return
    }
    setStep("verify", .running, detail: "重新計算雜湊並檢查 Bv2.1 規則…")
    await verify.run(dcp: out, cli: cli)
    if let r = verify.report {
      let s = r.summary
      setStep("verify", s.errors == 0 ? .done : .failed,
              detail: "\(s.errors) 個錯誤、\(s.warnings) 個警告")
    } else {
      setStep("verify", .failed, detail: verify.error ?? "沒有產生報告")
    }
  }

  private func cancelRemaining(from id: String) {
    var on = false
    for s in steps where s.id == id || on {
      on = true
      if s.status == .pending || s.status == .running { setStep(s.id, .cancelled) }
    }
  }

  private func askPassphrase(creating: Bool, keystore: URL) async -> (String, Bool)? {
    await withCheckedContinuation { c in
      passphraseRequest = PassphraseRequest(creating: creating, keystore: keystore, answer: c)
    }
  }

  func answerPassphrase(_ answer: (String, Bool)?) {
    guard let r = passphraseRequest else { return }
    passphraseRequest = nil
    r.answer.resume(returning: answer)
  }

  /// Runs one CLI command; progress lines drive the encode steps.
  private func run(_ cli: CLI, _ args: [String], step: String) async -> Bool {
    let job = CLI.Job(cli: cli, arguments: args, directory: folder)
    self.job = job
    var lastErrors: [String] = []
    var status: Int32 = -1
    do {
      for try await event in job.events() {
        switch event {
        case .line(.stdout, let line):
          if let p = ProgressLine.parse(line) { apply(p) } else { appendLog(line) }
        case .line(.stderr, let line):
          let kind: LogLine.Kind = line.hasPrefix("error ") || line.hasPrefix("dcpmaker ") ? .error
            : line.hasPrefix("warning") ? .warning : .info
          if kind == .warning { encodeWarnings.append(line) }
          appendLog(line, kind)
          lastErrors.append(line)
          if lastErrors.count > 20 { lastErrors.removeFirst() }
        case .exit(let s):
          status = s
        }
      }
    } catch {
      buildError = error.localizedDescription
    }
    if status == 0 { return true }
    if job.wasCancelled {
      buildError = "已停止。"
      for s in steps where s.status == .running || s.status == .pending { setStep(s.id, .cancelled) }
    } else {
      let message = CLI.message(from: lastErrors.joined(separator: "\n"))
      buildError = message
      if let running = steps.first(where: { $0.status == .running }) {
        setStep(running.id, .failed, detail: message)
      } else {
        setStep(step, .failed, detail: message)
      }
      for s in steps where s.status == .pending { setStep(s.id, .cancelled) }
    }
    return false
  }

  // MARK: - Snapshot states (Snapshot.swift)

  func setSnapshotBuild() {
    steps = [
      BuildStep(id: "picture", title: "影像編碼", symbol: "film", status: .running, detail: "1786 / 2880 格", fraction: 0.62),
      BuildStep(id: "sound", title: "聲音", symbol: "speaker.wave.3"),
      BuildStep(id: "subtitles", title: "字幕", symbol: "captions.bubble"),
      BuildStep(id: "package", title: "封裝與簽章", symbol: "signature"),
      BuildStep(id: "verify", title: "驗證", symbol: "checkmark.seal"),
    ]
    isBuilding = true
    buildError = nil
    pictureRate = 21.4
    pictureRemaining = 51
    log = (0..<6).map { LogLine(id: $0, text: "reel \($0 / 3 + 1): frame \($0 * 300) encoded", kind: .info) }
  }

  func resetSnapshotBuild() {
    steps = []
    isBuilding = false
    pictureRate = nil
    pictureRemaining = nil
    log = []
  }

  private func apply(_ p: ProgressLine) {
    switch p.phase {
    case "picture":
      let elapsed = Date().timeIntervalSince(pictureStart ?? Date())
      if p.done > 0, elapsed > 0.5 {
        pictureRate = Double(p.done) / elapsed
        if let t = p.total, let rate = pictureRate, rate > 0 { pictureRemaining = Double(t - p.done) / rate }
      }
      let detail = p.total.map { "\(p.done) / \($0) 格" } ?? "\(p.done) 格"
      let finished = p.total != nil && p.done >= p.total! && p.done > 0
      setStep("picture", finished ? .done : .running, detail: detail, fraction: p.fraction)
      if finished { pictureRemaining = nil }
    case "sound":
      setStep("sound", p.done >= 1 ? .done : .running, detail: p.done >= 1 ? "48 kHz · 24-bit · 已分段" : "混音並切成各段…")
    case "subtitles":
      setStep("subtitles", p.done >= 1 ? .done : .running,
              detail: p.done >= 1 ? "SMPTE Timed Text，字型已子集化" : "轉換字幕…")
    default:
      break
    }
  }
}

/// A verification run and its report, for a project or any DCP folder.
@MainActor @Observable
final class VerifyModel {
  private(set) var report: VerifyReport?
  private(set) var isRunning = false
  private(set) var error: String?
  private(set) var status = ""
  private(set) var finished: Date?
  @ObservationIgnored private var job: CLI.Job?
  /// Reports go next to the project (`<stem>.verify.json/.html`) or into a temporary folder.
  let jsonURL: URL
  let htmlURL: URL

  init(reportBase: URL?) {
    if let base = reportBase {
      let stem = base.deletingPathExtension()
      jsonURL = stem.appendingPathExtension("verify.json")
      htmlURL = stem.appendingPathExtension("verify.html")
    } else {
      let dir = FileManager.default.temporaryDirectory.appendingPathComponent("DCPMaker-\(UUID().uuidString)")
      try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
      jsonURL = dir.appendingPathComponent("verify.json")
      htmlURL = dir.appendingPathComponent("verify.html")
    }
  }

  func loadSaved() {
    report = try? VerifyReport.load(from: jsonURL)
    if report != nil {
      finished = (try? jsonURL.resourceValues(forKeys: [.contentModificationDateKey]))?.contentModificationDate
    }
  }

  func cancel() { job?.cancel() }

  func run(dcp: URL, cli: CLI? = nil) async {
    guard !isRunning else { return }
    isRunning = true
    error = nil
    status = "準備中…"
    defer {
      isRunning = false
      job = nil
      finished = Date()
    }
    let runner: CLI
    do { runner = try cli ?? AppEnvironment.cli() } catch {
      self.error = error.localizedDescription
      return
    }
    try? FileManager.default.removeItem(at: jsonURL)
    var args = ["verify", dcp.path, "--json", jsonURL.path, "--html", htmlURL.path]
    if let python = AppEnvironment.clairmetaPython { args += ["--clairmeta", "--python", python] }
    let job = CLI.Job(cli: runner, arguments: args)
    self.job = job
    var stderr: [String] = []
    do {
      for try await event in job.events() {
        if case .line(.stderr, let line) = event {
          status = Self.describe(line)
          stderr.append(line)
          if stderr.count > 20 { stderr.removeFirst() }
        }
      }
    } catch {
      self.error = error.localizedDescription
    }
    if job.wasCancelled {
      error = "已停止。"
      return
    }
    do {
      report = try VerifyReport.load(from: jsonURL)
    } catch {
      self.error = CLI.message(from: stderr.joined(separator: "\n"))
    }
  }

  /// "hashing j2c_….mxf" -> "計算雜湊：j2c_….mxf"
  static func describe(_ line: String) -> String {
    let map = [("hashing ", "計算雜湊："), ("checking frames of ", "檢查影格："), ("checking audio of ", "檢查聲音："),
               ("checking ", "檢查："), ("running ClairMeta", "執行 ClairMeta")]
    for (prefix, text) in map where line.hasPrefix(prefix) {
      return text + line.dropFirst(prefix.count).trimmingCharacters(in: .whitespaces)
    }
    return line
  }
}
