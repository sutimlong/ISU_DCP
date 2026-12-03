import Foundation

/// The dcpmaker project file (docs/project.schema.json). Field names and
/// defaults follow the C++ loader in src/cli/project.cpp; paths are stored
/// relative to the project folder when the file lies inside it.
public struct Project: Codable, Equatable, Sendable {
  public static let format = "dcpmaker-project"
  public static let version = 1

  public var format: String = Project.format
  public var version: Int = Project.version
  public var title: String
  public var contentTitle: String?
  public var kind: String = "feature"
  public var container: String = "2k-flat"
  public var fit: String = "fit"
  public var frameRate: Int?
  public var color: String = "rec709"
  public var targetMbps: Int = 150
  public var issuer: String = "dcpmaker"
  public var soundLanguage: String = ""
  public var releaseTerritory: String?
  public var isdcf: Isdcf = Isdcf()
  public var video: Video?
  public var audio: [Audio] = []
  public var subtitles: [Subtitle] = []
  public var reelSeconds: Double = 0
  public var maxFrames: Int?
  public var markers: [String: Int] = [:]
  public var output: String = ""

  public struct Isdcf: Codable, Equatable, Sendable {
    public var title: String = ""
    public var contentType: String = ""
    public var version: Int = 1
    public var audioLanguage: String = ""
    public var subtitleLanguage: String = ""
    public var territory: String = "INT"
    public var rating: String = ""
    public var studio: String = ""
    public var facility: String = ""
    public init() {}

    enum CodingKeys: String, CodingKey {
      case title, version, territory, rating, studio, facility
      case contentType = "content_type"
      case audioLanguage = "audio_language"
      case subtitleLanguage = "subtitle_language"
    }

    public init(from d: Decoder) throws {
      let c = try d.container(keyedBy: CodingKeys.self)
      title = try c.decodeIfPresent(String.self, forKey: .title) ?? ""
      contentType = try c.decodeIfPresent(String.self, forKey: .contentType) ?? ""
      version = try c.decodeIfPresent(Int.self, forKey: .version) ?? 1
      audioLanguage = try c.decodeIfPresent(String.self, forKey: .audioLanguage) ?? ""
      subtitleLanguage = try c.decodeIfPresent(String.self, forKey: .subtitleLanguage) ?? ""
      territory = try c.decodeIfPresent(String.self, forKey: .territory) ?? "INT"
      rating = try c.decodeIfPresent(String.self, forKey: .rating) ?? ""
      studio = try c.decodeIfPresent(String.self, forKey: .studio) ?? ""
      facility = try c.decodeIfPresent(String.self, forKey: .facility) ?? ""
    }
  }

  /// A movie file (`path`) or an image sequence (`sequence` + `frameRate`).
  public struct Video: Codable, Equatable, Sendable {
    public var path: String?
    public var sequence: String?
    public var frameRate: [Int]?
    public var startNumber: Int?

    public init(path: String) { self.path = path }
    public init(sequence: String, frameRate: Int, startNumber: Int = 0) {
      self.sequence = sequence
      self.frameRate = [frameRate, 1]
      self.startNumber = startNumber
    }
    public var isSequence: Bool { sequence != nil }

    enum CodingKeys: String, CodingKey {
      case path, sequence
      case frameRate = "frame_rate"
      case startNumber = "start_number"
    }
  }

  public struct Audio: Codable, Equatable, Sendable {
    public var path: String
    public var stream: Int?
    /// One target per source channel ("L", "R", ..., "-" unused); nil = automatic.
    public var map: [String]?
    public init(path: String) { self.path = path }
  }

  public struct Subtitle: Codable, Equatable, Sendable {
    public var path: String
    public var language: String
    public var font: String
    public var offsetFrames: Int = 0
    public var size: Int = 42
    public var vposition: Double = 8.0

    public init(path: String, language: String, font: String) {
      self.path = path
      self.language = language
      self.font = font
    }

    enum CodingKeys: String, CodingKey {
      case path, language, font, size, vposition
      case offsetFrames = "offset_frames"
    }

    public init(from d: Decoder) throws {
      let c = try d.container(keyedBy: CodingKeys.self)
      path = try c.decode(String.self, forKey: .path)
      language = try c.decodeIfPresent(String.self, forKey: .language) ?? ""
      font = try c.decodeIfPresent(String.self, forKey: .font) ?? ""
      offsetFrames = try c.decodeIfPresent(Int.self, forKey: .offsetFrames) ?? 0
      size = try c.decodeIfPresent(Int.self, forKey: .size) ?? 42
      vposition = try c.decodeIfPresent(Double.self, forKey: .vposition) ?? 8.0
    }
  }

  public init(title: String) { self.title = title }

  enum CodingKeys: String, CodingKey {
    case format, version, title, kind, container, fit, color, issuer, isdcf, video, audio, subtitles, markers, output
    case contentTitle = "content_title"
    case frameRate = "frame_rate"
    case targetMbps = "target_mbps"
    case soundLanguage = "sound_language"
    case releaseTerritory = "release_territory"
    case reelSeconds = "reel_seconds"
    case maxFrames = "max_frames"
  }

  public init(from d: Decoder) throws {
    let c = try d.container(keyedBy: CodingKeys.self)
    format = try c.decodeIfPresent(String.self, forKey: .format) ?? ""
    guard format == Project.format else { throw ProjectError.notAProject }
    version = try c.decodeIfPresent(Int.self, forKey: .version) ?? 0
    guard version == Project.version else { throw ProjectError.unsupportedVersion(version) }
    title = try c.decodeIfPresent(String.self, forKey: .title) ?? ""
    contentTitle = try c.decodeIfPresent(String.self, forKey: .contentTitle)
    kind = try c.decodeIfPresent(String.self, forKey: .kind) ?? "feature"
    container = try c.decodeIfPresent(String.self, forKey: .container) ?? "2k-flat"
    fit = try c.decodeIfPresent(String.self, forKey: .fit) ?? "fit"
    frameRate = try c.decodeIfPresent(Int.self, forKey: .frameRate)
    color = try c.decodeIfPresent(String.self, forKey: .color) ?? "rec709"
    targetMbps = try c.decodeIfPresent(Int.self, forKey: .targetMbps) ?? 150
    issuer = try c.decodeIfPresent(String.self, forKey: .issuer) ?? "dcpmaker"
    soundLanguage = try c.decodeIfPresent(String.self, forKey: .soundLanguage) ?? ""
    releaseTerritory = try c.decodeIfPresent(String.self, forKey: .releaseTerritory)
    isdcf = try c.decodeIfPresent(Isdcf.self, forKey: .isdcf) ?? Isdcf()
    video = try c.decodeIfPresent(Video.self, forKey: .video)
    audio = try c.decodeIfPresent([Audio].self, forKey: .audio) ?? []
    subtitles = try c.decodeIfPresent([Subtitle].self, forKey: .subtitles) ?? []
    reelSeconds = try c.decodeIfPresent(Double.self, forKey: .reelSeconds) ?? 0
    maxFrames = try c.decodeIfPresent(Int.self, forKey: .maxFrames)
    markers = try c.decodeIfPresent([String: Int].self, forKey: .markers) ?? [:]
    output = try c.decodeIfPresent(String.self, forKey: .output) ?? ""
  }

  public func encode(to e: Encoder) throws {
    var c = e.container(keyedBy: CodingKeys.self)
    try c.encode(format, forKey: .format)
    try c.encode(version, forKey: .version)
    try c.encode(title, forKey: .title)
    if let t = contentTitle, !t.isEmpty { try c.encode(t, forKey: .contentTitle) }
    try c.encode(kind, forKey: .kind)
    try c.encode(container, forKey: .container)
    try c.encode(fit, forKey: .fit)
    if let r = frameRate { try c.encode(r, forKey: .frameRate) } else { try c.encodeNil(forKey: .frameRate) }
    try c.encode(color, forKey: .color)
    try c.encode(targetMbps, forKey: .targetMbps)
    try c.encode(issuer, forKey: .issuer)
    try c.encode(soundLanguage, forKey: .soundLanguage)
    if let t = releaseTerritory { try c.encode(t, forKey: .releaseTerritory) } else { try c.encodeNil(forKey: .releaseTerritory) }
    try c.encode(isdcf, forKey: .isdcf)
    if let v = video { try c.encode(v, forKey: .video) } else { try c.encodeNil(forKey: .video) }
    try c.encode(audio, forKey: .audio)
    try c.encode(subtitles, forKey: .subtitles)
    try c.encode(reelSeconds, forKey: .reelSeconds)
    if let m = maxFrames { try c.encode(m, forKey: .maxFrames) }
    try c.encode(markers, forKey: .markers)
    try c.encode(output, forKey: .output)
  }
}

public enum ProjectError: LocalizedError, Equatable {
  case notAProject
  case unsupportedVersion(Int)

  public var errorDescription: String? {
    switch self {
    case .notAProject: return "這不是 dcpmaker 專案檔（缺少 \"format\": \"dcpmaker-project\"）。"
    case .unsupportedVersion(let v): return "不支援的專案檔版本 \(v)。"
    }
  }
}

extension Project {
  public static func load(from url: URL) throws -> Project {
    try JSONDecoder().decode(Project.self, from: Data(contentsOf: url))
  }

  public func jsonData() throws -> Data {
    let e = JSONEncoder()
    e.outputFormatting = [.prettyPrinted, .sortedKeys, .withoutEscapingSlashes]
    return try e.encode(self)
  }

  /// Atomic write, like the C++ save_project (temporary file + rename).
  public func save(to url: URL) throws {
    try jsonData().write(to: url, options: .atomic)
  }

  /// `<project stem>.tracks.json`, written by `encode`, read by `package`.
  public static func tracksURL(for projectURL: URL) -> URL {
    projectURL.deletingPathExtension().appendingPathExtension("tracks.json")
  }
}

/// Paths inside the project: relative to the project folder when the file is
/// inside it (same rule as `dcpmaker add`), absolute otherwise.
public enum ProjectPath {
  public static func stored(_ file: URL, projectFolder: URL?) -> String {
    let abs = file.standardizedFileURL.path
    guard let folder = projectFolder?.standardizedFileURL.path else { return abs }
    let prefix = folder.hasSuffix("/") ? folder : folder + "/"
    return abs.hasPrefix(prefix) ? String(abs.dropFirst(prefix.count)) : abs
  }

  public static func resolve(_ stored: String, projectFolder: URL?) -> URL {
    if stored.hasPrefix("/") || projectFolder == nil { return URL(fileURLWithPath: stored) }
    return projectFolder!.appendingPathComponent(stored).standardizedFileURL
  }
}

/// The hand-over file `encode` writes (only the parts the app shows).
public struct EncodedTracks: Decodable, Sendable {
  public var contentTitle: String
  public var output: String
  public var reels: [Reel]

  public struct Reel: Decodable, Sendable {
    public var picture: Track
    public var sound: Track
    public var subtitle: Track?
  }

  public struct Track: Decodable, Sendable {
    public var path: String
    public var duration: Int
  }

  enum CodingKeys: String, CodingKey {
    case output, reels
    case contentTitle = "content_title"
  }

  public static func load(projectURL: URL) -> EncodedTracks? {
    guard let data = try? Data(contentsOf: Project.tracksURL(for: projectURL)) else { return nil }
    return try? JSONDecoder().decode(EncodedTracks.self, from: data)
  }

  public var totalFrames: Int { reels.reduce(0) { $0 + $1.picture.duration } }
}
