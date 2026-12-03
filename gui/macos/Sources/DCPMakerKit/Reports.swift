import Foundation

/// `dcpmaker probe` output (src/cli/probe.cpp).
public struct ProbeResult: Decodable, Equatable, Sendable {
  public var file: String
  public var kind: String
  public var video: VideoInfo?
  public var audio: AudioInfo?
  public var subtitle: SubtitleInfo?
  public var font: FontInfo?

  public struct VideoInfo: Decodable, Equatable, Sendable {
    public var width: Int
    public var height: Int
    public var frameRate: [Int]
    public var sampleAspectRatio: [Int]
    public var frameCount: Int?
    public var durationSeconds: Double?
    public var codec: String
    public var pixelFormat: String
    public var bits: Int

    enum CodingKeys: String, CodingKey {
      case width, height, codec, bits
      case frameRate = "frame_rate"
      case sampleAspectRatio = "sample_aspect_ratio"
      case frameCount = "frame_count"
      case durationSeconds = "duration_seconds"
      case pixelFormat = "pixel_format"
    }

    public var fps: Double { frameRate.count == 2 && frameRate[1] > 0 ? Double(frameRate[0]) / Double(frameRate[1]) : 0 }
    public var sar: Double {
      sampleAspectRatio.count == 2 && sampleAspectRatio[1] > 0 ? Double(sampleAspectRatio[0]) / Double(sampleAspectRatio[1]) : 1
    }
    public var fpsText: String {
      guard frameRate.count == 2, frameRate[1] > 0 else { return "?" }
      if frameRate[1] == 1 { return "\(frameRate[0])" }
      return String(format: "%.3f", fps)
    }
  }

  public struct AudioInfo: Decodable, Equatable, Sendable {
    public var sampleRate: Int
    public var channels: Int
    public var layout: String
    public var channelNames: [String]
    public var codec: String
    public var bits: Int
    public var durationSeconds: Double?

    enum CodingKeys: String, CodingKey {
      case channels, layout, codec, bits
      case sampleRate = "sample_rate"
      case channelNames = "channel_names"
      case durationSeconds = "duration_seconds"
    }
  }

  public struct SubtitleInfo: Decodable, Equatable, Sendable {
    public var cues: Int
    public var firstMs: Int?
    public var lastMs: Int?
    public var characters: Int
    public var findings: [Note]
    public var font: Coverage?

    public struct Note: Decodable, Equatable, Sendable {
      public var rule: String
      public var level: String
      public var message: String
    }

    public struct Coverage: Decodable, Equatable, Sendable {
      public var family: String
      public var missing: String
      public var missingCount: Int
      enum CodingKeys: String, CodingKey {
        case family, missing
        case missingCount = "missing_count"
      }
    }

    enum CodingKeys: String, CodingKey {
      case cues, characters, findings, font
      case firstMs = "first_ms"
      case lastMs = "last_ms"
    }
  }

  public struct FontInfo: Decodable, Equatable, Sendable {
    public var family: String
    public var glyphs: Int
    public var bytes: Int
    public var collection: Bool
  }
}

/// `dcpmaker frame` output (src/cli/frame.cpp): where one source frame was written.
public struct FrameShot: Decodable, Equatable, Sendable {
  public var file: String
  public var index: Int
  public var width: Int
  public var height: Int
  public var out: String

  public init(file: String, index: Int, width: Int, height: Int, out: String) {
    self.file = file
    self.index = index
    self.width = width
    self.height = height
    self.out = out
  }
}

/// `dcpmaker verify --json` (src/verify/report.cpp).
public struct VerifyReport: Decodable, Equatable, Sendable {
  public var dcp: String
  public var tool: String
  public var checkedAt: String
  public var summary: Summary
  public var cpls: [Cpl]
  public var findings: [Finding]

  public struct Summary: Decodable, Equatable, Sendable {
    public var errors: Int
    public var warnings: Int
    public var infos: Int
    public var ok: Bool
  }

  public struct Cpl: Decodable, Equatable, Sendable {
    public var file: String
    public var id: String
    public var contentTitle: String
    public var kind: String
    public var reels: Int
    public var duration: Int
    public var editRate: String
    public var width: Int
    public var height: Int
    public var signed: Bool
    public var encrypted: Bool

    enum CodingKeys: String, CodingKey {
      case file, id, kind, reels, duration, width, height, signed, encrypted
      case contentTitle = "content_title"
      case editRate = "edit_rate"
    }
  }

  public struct Finding: Decodable, Equatable, Identifiable, Sendable {
    public var rule: String
    public var level: Level
    public var message: String
    public var location: String
    public var id: String { "\(level.rawValue)|\(rule)|\(location)|\(message)" }
  }

  public enum Level: String, Decodable, Sendable, CaseIterable, Comparable {
    case error, warning, info
    var rank: Int { self == .error ? 0 : self == .warning ? 1 : 2 }
    public static func < (a: Level, b: Level) -> Bool { a.rank < b.rank }
  }

  enum CodingKeys: String, CodingKey {
    case dcp, tool, summary, cpls, findings
    case checkedAt = "checked_at"
  }

  public static func load(from url: URL) throws -> VerifyReport {
    try JSONDecoder().decode(VerifyReport.self, from: Data(contentsOf: url))
  }
}

/// One `progress <phase> <done> <total>` line from `dcpmaker encode --progress`.
public struct ProgressLine: Equatable, Sendable {
  public var phase: String
  public var done: Int
  public var total: Int?   // nil = unknown

  public init(phase: String, done: Int, total: Int?) {
    self.phase = phase
    self.done = done
    self.total = total
  }

  public static func parse(_ line: String) -> ProgressLine? {
    let p = line.split(separator: " ")
    guard p.count == 4, p[0] == "progress", let done = Int(p[2]), let total = Int(p[3]) else { return nil }
    return ProgressLine(phase: String(p[1]), done: done, total: total < 0 ? nil : total)
  }

  public var fraction: Double? {
    guard let t = total, t > 0 else { return nil }
    return min(1, Double(done) / Double(t))
  }
}
