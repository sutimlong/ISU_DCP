import Foundation

/// What the app is called, wherever it names itself. The bundle carries the
/// same name (NAME in build_app.sh; a test keeps the two together). The
/// command line tool, the project file extension and the identifiers stay
/// "dcpmaker".
public enum AppInfo {
  public static let name = "ISU DCP"
}

/// The values the project file accepts, with their names in the app.
/// Each list mirrors a C++ parser (see the comments) and the project schema.
public enum Vocabulary {
  public struct Choice: Identifiable, Hashable, Sendable {
    public let id: String
    public let title: String
    public let detail: String
    public init(_ id: String, _ title: String, _ detail: String = "") {
      self.id = id
      self.title = title
      self.detail = detail
    }
  }

  /// ST 429-7 / ST 429-16 ContentKind (encode.cpp parse_kind).
  public static let kinds: [Choice] = [
    Choice("feature", "劇情長片", "FTR"),
    Choice("short", "短片", "SHR"),
    Choice("trailer", "預告片", "TLR"),
    Choice("teaser", "前導預告", "TSR"),
    Choice("advertisement", "廣告", "ADV"),
    Choice("psa", "公益廣告", "PSA"),
    Choice("rating", "分級卡", "需自訂 ISDCF 類型"),
    Choice("policy", "影廳須知", "POL"),
    Choice("transitional", "過場", "XSN"),
    Choice("test", "測試", "TST"),
    Choice("clip", "片段", "需自訂 ISDCF 類型"),
    Choice("promo", "宣傳", "PRO"),
    Choice("stereocard", "立體卡", "需自訂 ISDCF 類型"),
  ]

  /// image::parse_container; sizes from the Bv2.1 (RDD 52 Table 1) containers.
  public static let containers: [Choice] = [
    Choice("2k-flat", "2K Flat", "1998 × 1080 · 1.85"),
    Choice("2k-scope", "2K Scope", "2048 × 858 · 2.39"),
    Choice("4k-flat", "4K Flat", "3996 × 2160 · 1.85"),
    Choice("4k-scope", "4K Scope", "4096 × 1716 · 2.39"),
  ]

  public static func containerSize(_ id: String) -> (width: Int, height: Int) {
    switch id {
    case "2k-scope": return (2048, 858)
    case "4k-flat": return (3996, 2160)
    case "4k-scope": return (4096, 1716)
    default: return (1998, 1080)
    }
  }

  /// encode.cpp parse_color.
  public static let colors: [Choice] = [
    Choice("rec709", "Rec. 709", "一般影片、網路影片"),
    Choice("p3-d65", "P3-D65", "以 D65 白點調色的 P3"),
    Choice("p3-dci", "P3-DCI", "以 DCI 白點調色的 P3"),
    Choice("xyz", "XYZ", "已是 DCDM X′Y′Z′"),
  ]

  public static let fits: [Choice] = [
    Choice("fit", "完整顯示", "加黑邊，不裁切"),
    Choice("fill", "填滿畫面", "裁切多餘部分"),
  ]

  /// Frame rates SPEC stage 1 supports for 2D.
  public static let frameRates: [Int] = [24, 25, 30, 48, 50, 60]

  /// audio mapping targets (project.hpp AudioInput::map).
  public static let channelTargets: [Choice] = [
    Choice("L", "左 L"), Choice("R", "右 R"), Choice("C", "中 C"), Choice("LFE", "重低音 LFE"),
    Choice("Ls", "左環繞 Ls"), Choice("Rs", "右環繞 Rs"),
    Choice("Lss", "左側環繞 Lss"), Choice("Rss", "右側環繞 Rss"),
    Choice("Lrs", "左後環繞 Lrs"), Choice("Rrs", "右後環繞 Rrs"),
    Choice("HI", "聽障 HI"), Choice("VIN", "視障 VI-N"), Choice("-", "不使用"),
  ]

  /// ST 429-7:2006 8.3.1 Table 4.
  public static let markerLabels: [Choice] = [
    Choice("FFOC", "FFOC", "內容第一格（封裝時自動加入）"),
    Choice("LFOC", "LFOC", "內容最後一格（封裝時自動加入）"),
    Choice("FFTC", "FFTC", "片頭字幕第一格"),
    Choice("LFTC", "LFTC", "片頭字幕最後一格"),
    Choice("FFOI", "FFOI", "中場休息第一格"),
    Choice("LFOI", "LFOI", "中場休息最後一格"),
    Choice("FFEC", "FFEC", "片尾字幕第一格（劇情片必填）"),
    Choice("LFEC", "LFEC", "片尾字幕最後一格"),
    Choice("FFMC", "FFMC", "滾動字幕第一格（劇情片必填）"),
    Choice("LFMC", "LFMC", "滾動字幕最後一格"),
    Choice("FFOB", "FFOB", "結尾畫面第一格"),
    Choice("LFOB", "LFOB", "結尾畫面最後一格"),
  ]

  /// Common RFC 5646 tags. ClairMeta 1.6.3 cannot look up tags with subtags.
  public static let languages: [Choice] = [
    Choice("zh", "中文", "zh"),
    Choice("zh-Hant", "中文（繁體）", "zh-Hant · ClairMeta 1.6.3 無法辨識"),
    Choice("zh-Hans", "中文（簡體）", "zh-Hans · ClairMeta 1.6.3 無法辨識"),
    Choice("cmn", "華語", "cmn"),
    Choice("yue", "粵語", "yue"),
    Choice("nan", "台語", "nan"),
    Choice("en", "英語", "en"),
    Choice("ja", "日語", "ja"),
    Choice("ko", "韓語", "ko"),
    Choice("fr", "法語", "fr"),
    Choice("de", "德語", "de"),
    Choice("es", "西班牙語", "es"),
  ]

  public static func title(_ id: String, in list: [Choice]) -> String {
    list.first { $0.id == id }?.title ?? id
  }
}

/// Where the picture sits in the container: a port of dcp::image::place
/// (src/image/placement.cpp), so the preview matches what encode does.
public enum Framing {
  public struct Placement: Equatable, Sendable {
    public var width: Int   // active area inside the container
    public var height: Int
    public var cropped: Bool
  }

  /// nearest_with_even_remainder: the size closest to `exact` with the same
  /// parity as `total`, so the bars on both sides are equal.
  public static func nearestWithEvenRemainder(_ exact: Double, _ total: Int) -> Int {
    if exact >= Double(total) { return total }
    let parity = total & 1
    var lo = Int(exact.rounded(.down))
    if (lo & 1) != parity { lo -= 1 }
    let hi = lo + 2
    var n = (exact - Double(lo) <= Double(hi) - exact) ? lo : hi
    if n > total { n = total }
    if n < 1 { n = parity == 1 ? 1 : 2 }
    return n
  }

  public static func place(sourceWidth: Int, sourceHeight: Int, sar: Double = 1, container: String, fit: String)
    -> Placement
  {
    let (cw, ch) = Vocabulary.containerSize(container)
    guard sourceWidth > 0, sourceHeight > 0, sar > 0 else { return Placement(width: cw, height: ch, cropped: false) }
    let sourceAspect = Double(sourceWidth) * sar / Double(sourceHeight)
    let containerAspect = Double(cw) / Double(ch)
    if abs(sourceAspect - containerAspect) * Double(ch) < 0.5 { return Placement(width: cw, height: ch, cropped: false) }
    if fit == "fill" { return Placement(width: cw, height: ch, cropped: true) }
    if sourceAspect > containerAspect {
      return Placement(width: cw, height: nearestWithEvenRemainder(Double(cw) / sourceAspect, ch), cropped: false)
    }
    return Placement(width: nearestWithEvenRemainder(Double(ch) * sourceAspect, cw), height: ch, cropped: false)
  }
}

extension Framing {
  /// One line on where the picture lands, e.g. "畫面 1920 × 1080，左右各留 39 像素黑邊".
  public static func describe(sourceWidth: Int, sourceHeight: Int, sar: Double = 1, container: String, fit: String)
    -> String
  {
    let (cw, ch) = Vocabulary.containerSize(container)
    let p = place(sourceWidth: sourceWidth, sourceHeight: sourceHeight, sar: sar, container: container, fit: fit)
    if p.cropped { return "來源 \(sourceWidth) × \(sourceHeight) 會裁切以填滿 \(cw) × \(ch)" }
    if p.width == cw && p.height == ch { return "來源 \(sourceWidth) × \(sourceHeight) 完整填滿 \(cw) × \(ch)" }
    if p.width < cw { return "畫面 \(p.width) × \(p.height)，左右各留 \((cw - p.width) / 2) 像素黑邊" }
    return "畫面 \(p.width) × \(p.height)，上下各留 \((ch - p.height) / 2) 像素黑邊"
  }
}

/// HH:MM:SS:FF at an integer frame rate.
public enum Timecode {
  public static func string(frames: Int, fps: Int) -> String {
    guard fps > 0 else { return "--:--:--:--" }
    let f = max(frames, 0)
    let s = f / fps
    return String(format: "%02d:%02d:%02d:%02d", s / 3600, s / 60 % 60, s % 60, f % fps)
  }

  /// Accepts HH:MM:SS:FF, MM:SS:FF, or a plain frame count.
  public static func frames(_ text: String, fps: Int) -> Int? {
    let t = text.trimmingCharacters(in: .whitespaces)
    if let n = Int(t), n >= 0 { return n }
    let parts = t.split(separator: ":").map { Int($0) }
    guard fps > 0, (2...4).contains(parts.count), parts.allSatisfy({ $0 != nil && $0! >= 0 }) else { return nil }
    let v = parts.map { $0! }
    let ff = v[v.count - 1]
    guard ff < fps else { return nil }
    var seconds = 0
    for x in v.dropLast() { seconds = seconds * 60 + x }
    return seconds * fps + ff
  }

  public static func duration(seconds: Double) -> String {
    let s = Int(seconds.rounded())
    return s >= 3600 ? String(format: "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60)
                     : String(format: "%d:%02d", s / 60, s % 60)
  }
}
