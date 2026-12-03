import AVFoundation
import AppKit
import DCPMakerKit
import SwiftUI

/// What the preview shows: a movie file, or the pattern of an image sequence.
struct PreviewSource: Equatable {
  var url: URL
  var isSequence = false
  var sequenceRate = 24
  var startNumber = 0
}

/// The picture of the project, playable where the system can play it.
///
/// A file AVFoundation plays (ProRes, H.264, HEVC … in MOV or MP4) gets a
/// real player with sound. Anything else FFmpeg reads (MKV, FFV1, image
/// sequences …) is shown one frame at a time: `dcpmaker frame` decodes the
/// frame under the scrubber. Frame numbers are source frames, which are also
/// DCP frames (see PreviewClock).
@MainActor @Observable
final class PreviewModel {
  enum Mode: Equatable {
    case none             // no picture in the project
    case loading
    case player           // the system player
    case stills           // single frames from dcpmaker
  }

  private(set) var mode: Mode = .none
  private(set) var clock = PreviewClock(rate: [24, 1], frameCount: nil)
  private(set) var frame = 0
  private(set) var isPlaying = false
  /// Player: the frame shown before playback starts. Stills: the frame on screen.
  private(set) var poster: NSImage?
  /// The frame `poster` shows.
  @ObservationIgnored private(set) var posterFrame: Int?
  private(set) var stillBusy = false
  private(set) var stillError: String?
  var muted = false {
    didSet { player?.isMuted = muted }
  }

  @ObservationIgnored private(set) var player: AVPlayer?
  @ObservationIgnored private var asset: AVURLAsset?
  @ObservationIgnored private var source: PreviewSource?
  @ObservationIgnored private var loaded: Key?
  @ObservationIgnored private var generation = 0
  @ObservationIgnored private var timeObserver: Any?
  @ObservationIgnored private var endObserver: NSObjectProtocol?
  @ObservationIgnored private var loadTask: Task<Void, Never>?
  @ObservationIgnored private var posterTask: Task<Void, Never>?
  @ObservationIgnored private var stillTask: Task<Void, Never>?
  @ObservationIgnored private var seeking = false
  @ObservationIgnored private var chase: Int?
  /// `--preview-check --stills`: skip the system player.
  @ObservationIgnored var forceStills = false

  private struct Key: Equatable {
    var source: PreviewSource?
    var rate: [Int]?
    var count: Int?
  }

  var hasPicture: Bool { mode == .player || mode == .stills }

  // MARK: Loading

  /// The project's picture changed and its probe is still running.
  func prepare() {
    teardown()
    loaded = nil
    mode = .loading
  }

  /// Shows `source`. `video` is the probe of a movie file, when there is one:
  /// its frame rate and length are FFmpeg's, the same the encoder will use.
  func load(_ source: PreviewSource?, video: ProbeResult.VideoInfo?) {
    let key = Key(source: source, rate: video?.frameRate, count: video?.frameCount)
    guard key != loaded else { return }
    teardown()
    loaded = key
    self.source = source
    guard let source else {
      mode = .none
      return
    }
    mode = .loading
    generation += 1
    let gen = generation

    if source.isSequence {
      let count = SequenceFiles.count(pattern: source.url.path, start: source.startNumber)
      clock = PreviewClock(rate: [source.sequenceRate, 1], frameCount: count)
      if count == 0 {
        mode = .stills
        stillError = "找不到符合檔名樣式的圖片"
      } else {
        startStills()
      }
      return
    }

    let url = source.url
    let stillsOnly = forceStills
    loadTask = Task { [weak self] in
      let movie = stillsOnly ? MovieFacts() : await PreviewModel.movieFacts(of: url)
      guard let self, self.generation == gen, !Task.isCancelled else { return }
      let nominal = movie.nominalFrameRate
      if let v = video {
        self.clock = PreviewClock(rate: v.frameRate, frameCount: v.frameCount)
      } else if movie.playable, nominal > 0 {
        let whole = nominal.rounded()
        let rate = abs(nominal - whole) < 0.01 ? [Int(whole), 1] : [Int((nominal * 1000).rounded()), 1000]
        let seconds = movie.seconds
        self.clock = PreviewClock(rate: rate, frameCount: seconds.isFinite ? Int((seconds * nominal).rounded()) : nil)
      }
      if movie.playable { self.startPlayer(AVURLAsset(url: url)) } else { self.startStills() }
    }
  }

  /// What `load` asks the system about a movie file before it chooses the player.
  private struct MovieFacts: Sendable {
    var playable = false
    var nominalFrameRate = 0.0
    var seconds = 0.0
  }

  /// Reads the file's header away from the main actor and brings back plain
  /// values only. A track must not cross over: AVAssetTrack is not Sendable in
  /// the macOS 15 SDK, and Swift 6 refuses to hand one to the main actor.
  private nonisolated static func movieFacts(of url: URL) async -> MovieFacts {
    let asset = AVURLAsset(url: url)
    do {
      guard try await asset.load(.isPlayable), let track = try await asset.loadTracks(withMediaType: .video).first else {
        return MovieFacts()
      }
      let nominal = Double(try await track.load(.nominalFrameRate))
      let seconds = try await asset.load(.duration).seconds
      return MovieFacts(playable: true, nominalFrameRate: nominal, seconds: seconds)
    } catch {
      return MovieFacts()
    }
  }

  /// Stops playback and lets go of the file (the project is closing).
  func close() {
    teardown()
    loaded = nil
    source = nil
    mode = .none
  }

  private func teardown() {
    generation += 1
    loadTask?.cancel()
    posterTask?.cancel()
    stillTask?.cancel()
    loadTask = nil
    posterTask = nil
    stillTask = nil
    if let p = player {
      p.pause()
      if let o = timeObserver { p.removeTimeObserver(o) }
    }
    if let o = endObserver { NotificationCenter.default.removeObserver(o) }
    timeObserver = nil
    endObserver = nil
    player = nil
    asset = nil
    poster = nil
    posterFrame = nil
    isPlaying = false
    seeking = false
    chase = nil
    stillBusy = false
    stillError = nil
    frame = 0
  }

  // MARK: Player

  private func startPlayer(_ asset: AVURLAsset) {
    let item = AVPlayerItem(asset: asset)
    let p = AVPlayer(playerItem: item)
    p.isMuted = muted
    p.actionAtItemEnd = .pause
    self.asset = asset
    player = p
    timeObserver = p.addPeriodicTimeObserver(forInterval: CMTime(value: 1, timescale: 30), queue: .main) { [weak self] t in
      let seconds = t.seconds
      MainActor.assumeIsolated { self?.tick(seconds) }
    }
    endObserver = NotificationCenter.default.addObserver(forName: AVPlayerItem.didPlayToEndTimeNotification, object: item,
                                                         queue: .main) { [weak self] _ in
      MainActor.assumeIsolated { self?.isPlaying = false }
    }
    frame = 0
    mode = .player
    makePoster(frame: 0)
  }

  private func tick(_ seconds: Double) {
    guard !seeking, chase == nil else { return }
    frame = clock.frame(atSeconds: seconds)
  }

  /// A still of frame `n` for the time before the player has drawn anything
  /// (and for `--snapshot`, where a player layer cannot be captured).
  func makePoster(frame n: Int) {
    guard let asset else { return }
    let shown = clock.clamp(n)
    let t = clock.time(ofFrame: shown)
    let gen = generation
    posterTask?.cancel()
    posterTask = Task { [weak self] in
      guard let image = await PreviewModel.still(of: asset, at: CMTime(value: t.value, timescale: t.timescale)) else { return }
      guard let self, self.generation == gen, !Task.isCancelled else { return }
      self.poster = NSImage(cgImage: image, size: .zero)
      self.posterFrame = shown
    }
  }

  /// Exactly the frame at `time`, at most 1600 pixels wide or high.
  private nonisolated static func still(of asset: AVURLAsset, at time: CMTime) async -> CGImage? {
    let generator = AVAssetImageGenerator(asset: asset)
    generator.appliesPreferredTrackTransform = true
    generator.maximumSize = CGSize(width: 1600, height: 1600)
    generator.requestedTimeToleranceBefore = .zero
    generator.requestedTimeToleranceAfter = .zero
    return try? await generator.image(at: time).image
  }

  func togglePlay() {
    guard mode == .player, let player else { return }
    if isPlaying {
      pause()
      return
    }
    if let last = clock.lastFrame, frame >= last { seek(to: 0) }
    player.play()
    isPlaying = true
  }

  func pause() {
    player?.pause()
    isPlaying = false
  }

  // MARK: Position

  /// Shows frame `n` (clamped to the source).
  func seek(to n: Int) {
    let f = clock.clamp(n)
    frame = f
    switch mode {
    case .player:
      chase = f
      if !seeking { chaseSeek() }
    case .stills:
      requestStill()
    default:
      break
    }
  }

  func step(by frames: Int) {
    pause()
    seek(to: frame + frames)
  }

  /// One exact seek at a time; a newer target waits for the one in flight.
  private func chaseSeek() {
    guard let player, let target = chase else { return }
    chase = nil
    seeking = true
    let t = clock.time(ofFrame: target)
    player.seek(to: CMTime(value: t.value, timescale: t.timescale), toleranceBefore: .zero, toleranceAfter: .zero) {
      [weak self] _ in
      Task { @MainActor in
        guard let self else { return }
        self.seeking = false
        if self.chase != nil { self.chaseSeek() }
      }
    }
  }

  // MARK: Stills

  private func startStills() {
    frame = 0
    mode = .stills
    requestStill()
  }

  private func requestStill(delay: Duration = .milliseconds(120)) {
    guard let source else { return }
    let n = frame
    stillTask?.cancel()
    stillTask = Task { [weak self] in
      if delay > .zero { try? await Task.sleep(for: delay) }  // let a drag settle
      guard !Task.isCancelled else { return }
      await self?.loadStill(n, source)
    }
  }

  private func loadStill(_ n: Int, _ source: PreviewSource) async {
    let gen = generation
    stillBusy = true
    defer {
      if generation == gen, n == frame { stillBusy = false }
    }
    let out = FileManager.default.temporaryDirectory.appendingPathComponent("DCPMaker-frame-\(UUID().uuidString).png")
    defer { try? FileManager.default.removeItem(at: out) }
    var args = ["frame", source.url.path, String(n), out.path, "--width", "1600"]
    if source.isSequence {
      args += ["--sequence", "--rate", String(source.sequenceRate), "--start-number", String(source.startNumber)]
    }
    do {
      let result = try await AppEnvironment.cli().run(args)
      guard generation == gen, !Task.isCancelled else { return }
      if result.succeeded, let image = NSImage(contentsOf: out) {
        poster = image
        posterFrame = n
        stillError = nil
      } else {
        stillError = CLI.message(from: result.stderr)
      }
    } catch {
      if generation == gen { stillError = error.localizedDescription }
    }
  }

  /// Waits until the first picture is there (snapshots and checks), at most `seconds`.
  func settle(seconds: Double = 20) async {
    for _ in 0..<Int(seconds * 20) {
      if mode == .none || (hasPicture && poster != nil && !stillBusy) || stillError != nil { return }
      try? await Task.sleep(for: .milliseconds(50))
    }
  }
}

// MARK: - Views

/// An AVPlayerLayer in a view.
private struct PlayerSurface: NSViewRepresentable {
  let player: AVPlayer
  let fill: Bool

  final class Surface: NSView {
    let playerLayer = AVPlayerLayer()

    override init(frame: NSRect) {
      super.init(frame: frame)
      layer = playerLayer
      wantsLayer = true
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("not used") }
  }

  func makeNSView(context: Context) -> Surface {
    let v = Surface(frame: .zero)
    v.playerLayer.player = player
    v.playerLayer.videoGravity = fill ? .resizeAspectFill : .resizeAspect
    return v
  }

  func updateNSView(_ v: Surface, context: Context) {
    if v.playerLayer.player !== player { v.playerLayer.player = player }
    v.playerLayer.videoGravity = fill ? .resizeAspectFill : .resizeAspect
  }
}

/// The picture inside the DCP container, as the screen will show it (black
/// bars or cropping included), with transport controls underneath.
struct PreviewPane: View {
  let preview: PreviewModel
  let container: String
  let fit: String
  /// DCP frame rate, for the time code.
  let fps: Int
  var maxHeight: CGFloat = 320

  var body: some View {
    VStack(spacing: 10) {
      screen
      if preview.hasPicture { transport }
      if let note {
        Text(note).font(.caption).foregroundStyle(.secondary).frame(maxWidth: .infinity, alignment: .leading)
      }
    }
    .padding(.vertical, 4)
    .onDisappear { preview.pause() }
  }

  private var note: String? {
    if let e = preview.stillError { return "無法顯示這一格：\(e)" }
    if preview.mode == .stills { return "這個格式無法即時播放；拖動時間軸可以逐格檢視（由 dcpmaker 解碼）。" }
    return nil
  }

  private var screen: some View {
    let (cw, ch) = Vocabulary.containerSize(container)
    let fill = fit == "fill"
    return Color.black
      .overlay {
        if let image = preview.poster {
          Image(nsImage: image)
            .resizable()
            .aspectRatio(contentMode: fill ? .fill : .fit)
            .frame(maxWidth: .infinity, maxHeight: .infinity)
        }
      }
      .overlay {
        if preview.mode == .player, let player = preview.player {
          PlayerSurface(player: player, fill: fill)
        }
      }
      .overlay {
        if preview.mode == .loading || (preview.stillBusy && preview.poster == nil) {
          ProgressView().controlSize(.small).colorScheme(.dark)
        }
      }
      .clipped()
      .aspectRatio(CGFloat(cw) / CGFloat(ch), contentMode: .fit)
      .frame(maxHeight: maxHeight)
      .clipShape(RoundedRectangle(cornerRadius: 8, style: .continuous))
      .overlay(alignment: .topLeading) {
        Text(verbatim: "\(Vocabulary.title(container, in: Vocabulary.containers)) · \(cw) × \(ch)")
          .font(.caption2.weight(.semibold))
          .foregroundStyle(.white.opacity(0.9))
          .padding(.horizontal, 7)
          .padding(.vertical, 3)
          .background(Capsule().fill(.black.opacity(0.55)))
          .padding(8)
      }
      .overlay(RoundedRectangle(cornerRadius: 8, style: .continuous).strokeBorder(Color.primary.opacity(0.12), lineWidth: 0.5))
      .frame(maxWidth: .infinity)
      .accessibilityLabel("DCP 畫面預覽")
  }

  private var transport: some View {
    HStack(spacing: 12) {
      if preview.mode == .player {
        Button { preview.togglePlay() } label: {
          Image(systemName: preview.isPlaying ? "pause.fill" : "play.fill").font(.title3).frame(width: 22)
        }
        .help(preview.isPlaying ? "暫停" : "播放")
      }
      Button { preview.step(by: -1) } label: { Image(systemName: "backward.frame.fill") }
        .help("上一格")
      Button { preview.step(by: 1) } label: { Image(systemName: "forward.frame.fill") }
        .help("下一格")
      if let last = preview.clock.lastFrame, last > 0 {
        Slider(value: Binding(get: { Double(preview.frame) }, set: { preview.seek(to: Int($0.rounded())) }),
               in: 0...Double(last)) { editing in
          if editing { preview.pause() }
        }
        .controlSize(.small)
      } else {
        Spacer()
      }
      VStack(alignment: .trailing, spacing: 0) {
        Text(Timecode.string(frames: preview.frame, fps: fps)).font(.system(.body, design: .monospaced))
        Text(verbatim: "第 \(preview.frame) 格" + (preview.clock.frameCount.map { "／\($0)" } ?? ""))
          .font(.caption).monospacedDigit().foregroundStyle(.secondary)
      }
      .frame(minWidth: 118, alignment: .trailing)
      if preview.mode == .player {
        Button { preview.muted.toggle() } label: {
          Image(systemName: preview.muted ? "speaker.slash.fill" : "speaker.wave.2.fill").frame(width: 20)
        }
        .help(preview.muted ? "開啟聲音" : "靜音（播放的是影片檔本身的聲音）")
      }
    }
    .buttonStyle(.borderless)
  }
}
