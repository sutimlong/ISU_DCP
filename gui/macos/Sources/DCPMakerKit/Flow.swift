import Foundation

/// The steps of making a DCP, in the order the app walks through them:
/// five that collect what goes in, then build and verify.
public enum FlowStep: String, CaseIterable, Identifiable, Hashable, Sendable {
  case picture, sound, subtitles, details, markers, build, verify

  public var id: String { rawValue }

  /// 1 for the first step.
  public var number: Int { (FlowStep.allCases.firstIndex(of: self) ?? 0) + 1 }

  public var next: FlowStep? {
    let all = FlowStep.allCases
    guard let i = all.firstIndex(of: self), i + 1 < all.count else { return nil }
    return all[i + 1]
  }

  public var previous: FlowStep? {
    let all = FlowStep.allCases
    guard let i = all.firstIndex(of: self), i > 0 else { return nil }
    return all[i - 1]
  }

  /// The steps that collect material and settings.
  public static let inputs: [FlowStep] = [.picture, .sound, .subtitles, .details, .markers]
}

public enum Flow {
  /// How far one input step is.
  public enum Progress: Equatable, Sendable {
    case complete
    case missing([String])   // titles of the required items still missing
    case optional            // nothing added and nothing required: the step may be skipped
  }

  /// What the list of steps shows next to a step.
  public enum Mark: Equatable, Sendable {
    case current     // the step on screen
    case done
    case attention   // required items missing in a step already passed
    case upcoming    // required items missing in a step still ahead
    case optional
  }

  /// The step where the items of a readiness section are edited.
  public static func step(for section: Readiness.Section) -> FlowStep {
    switch section {
    case .video: return .picture
    case .audio: return .sound
    case .subtitles: return .subtitles
    case .general: return .details
    case .markers: return .markers
    }
  }

  /// Progress of an input step. Build and verify have no inputs of their
  /// own: they report `.complete`.
  public static func progress(of step: FlowStep, project: Project, readiness: Readiness) -> Progress {
    let missing = readiness.items.filter { Flow.step(for: $0.section) == step && $0.required && !$0.ok }.map(\.title)
    if !missing.isEmpty { return .missing(missing) }
    switch step {
    case .subtitles where project.subtitles.isEmpty: return .optional
    case .markers where project.markers.isEmpty: return .optional
    default: return .complete
    }
  }

  /// "繼續" is offered unless the step still lacks something required.
  public static func canContinue(_ progress: Progress) -> Bool {
    if case .missing = progress { return false }
    return true
  }

  /// Where a project opens: the first step that still lacks something,
  /// else the build step, or the result when it was built before.
  public static func landing(project: Project, readiness: Readiness, hasOutput: Bool) -> FlowStep {
    for step in FlowStep.inputs {
      if case .missing = progress(of: step, project: project, readiness: readiness) { return step }
    }
    return hasOutput ? .verify : .build
  }

  public static func mark(step: FlowStep, current: FlowStep, progress: Progress) -> Mark {
    if step == current { return .current }
    switch progress {
    case .complete: return .done
    case .optional: return .optional
    case .missing: return step.number < current.number ? .attention : .upcoming
    }
  }
}

/// Frame numbers and times of a source, for the preview. Frame N of the
/// source is frame N of the DCP: dcpmaker keeps every frame and only
/// relabels the rate (plan_frame_rate), so markers set on a source frame
/// land on the same picture.
public struct PreviewClock: Equatable, Sendable {
  public let rateNumerator: Int
  public let rateDenominator: Int
  public let frameCount: Int?

  /// `rate` is the probe's [numerator, denominator]; anything unusable counts as 24 fps.
  public init(rate: [Int], frameCount: Int?) {
    if rate.count == 2, rate[0] > 0, rate[1] > 0 {
      rateNumerator = rate[0]
      rateDenominator = rate[1]
    } else {
      rateNumerator = 24
      rateDenominator = 1
    }
    self.frameCount = frameCount.flatMap { $0 > 0 ? $0 : nil }
  }

  public var fps: Double { Double(rateNumerator) / Double(rateDenominator) }
  public var lastFrame: Int? { frameCount.map { $0 - 1 } }

  public func clamp(_ frame: Int) -> Int {
    let f = max(0, frame)
    return lastFrame.map { min(f, $0) } ?? f
  }

  /// Start of frame N as an exact rational time (for CMTime): N * den / num.
  public func time(ofFrame n: Int) -> (value: Int64, timescale: Int32) {
    (Int64(n) * Int64(rateDenominator), Int32(clamping: rateNumerator))
  }

  public func seconds(ofFrame n: Int) -> Double { Double(n) * Double(rateDenominator) / Double(rateNumerator) }

  /// The frame on screen at a time. The small bias keeps a time that is
  /// exactly a frame boundary, less a rounding error, on the right frame.
  public func frame(atSeconds t: Double) -> Int {
    guard t.isFinite, t > 0 else { return 0 }
    return clamp(Int((t * fps + 1e-3).rounded(.down)))
  }
}

/// The files of an image sequence named by a printf-style pattern
/// ("frames/f_%06d.tif"), as FFmpeg's image2 demuxer reads them.
public enum SequenceFiles {
  /// Path of file `n`; nil when the pattern has no %d / %0Nd.
  public static func path(_ pattern: String, _ n: Int) -> String? {
    var out = ""
    var found = false
    var rest = Substring(pattern)
    while let percent = rest.firstIndex(of: "%") {
      out += rest[..<percent]
      rest = rest[rest.index(after: percent)...]
      if rest.first == "%" {
        out += "%"
        rest = rest.dropFirst()
        continue
      }
      let digits = rest.prefix { $0.isNumber }
      let after = rest.dropFirst(digits.count)
      guard after.first == "d", !found else { return nil }
      let width = digits.first == "0" ? Int(digits.dropFirst()) ?? 0 : 0
      let number = String(n)
      out += String(repeating: "0", count: max(0, width - number.count)) + number
      found = true
      rest = after.dropFirst()
    }
    out += rest
    return found ? out : nil
  }

  /// How many files follow one another from `start`: like FFmpeg, the
  /// sequence ends at the first missing number.
  public static func count(pattern: String, start: Int) -> Int {
    let url = URL(fileURLWithPath: pattern)
    let name = url.lastPathComponent
    // The numbers present, from one directory listing (a long sequence has
    // far too many files to ask about one by one).
    guard path(name, 0) != nil, let low = path(name, 1), let high = path(name, 2),
          let names = try? FileManager.default.contentsOfDirectory(atPath: url.deletingLastPathComponent().path)
    else { return 0 }
    let prefix = String(zip(low, high).prefix { $0 == $1 }.map(\.0)).replacingOccurrences(
      of: #"0*$"#, with: "", options: .regularExpression)
    let suffix = String(zip(low.reversed(), high.reversed()).prefix { $0 == $1 }.map(\.0).reversed())
    var present = Set<Int>()
    for file in names where file.hasPrefix(prefix) && file.hasSuffix(suffix) && file.count > prefix.count + suffix.count {
      let digits = file.dropFirst(prefix.count).dropLast(suffix.count)
      if let n = Int(digits), digits.allSatisfy(\.isNumber), path(name, n) == file { present.insert(n) }
    }
    var count = 0
    while present.contains(start + count) { count += 1 }
    return count
  }
}
