import Foundation

/// The checks the app shows before "製作 DCP". They repeat the CLI's own
/// refusals (encode_project, cmd_package, check_cpl) so people can fix the
/// project before a long encode; dcpmaker stays the authority.
public struct Readiness: Sendable {
  public enum Section: String, Sendable, CaseIterable {
    case general, video, audio, subtitles, markers
  }

  public struct Item: Identifiable, Equatable, Sendable {
    public var id: String
    public var title: String
    public var ok: Bool
    public var required: Bool   // false = advice only
    public var detail: String
    public var section: Section
  }

  public var items: [Item]
  public var canBuild: Bool { items.allSatisfy { $0.ok || !$0.required } }
  public var problems: [Item] { items.filter { !$0.ok } }

  /// RFC 5646 shape (language, then 2-8 character subtags); the CLI's
  /// is_wellformed_language_tag is stricter.
  public static func looksLikeLanguageTag(_ s: String) -> Bool {
    s.range(of: #"^[A-Za-z]{2,3}(-[A-Za-z0-9]{1,8})*$"#, options: .regularExpression) != nil
  }

  public static func check(_ p: Project, subtitleFontMissing: Int? = nil) -> Readiness {
    var items: [Item] = []
    items.append(Item(id: "title", title: "片名", ok: !p.title.trimmingCharacters(in: .whitespaces).isEmpty,
                      required: true, detail: "CPL 的完整片名（FullContentTitleText）", section: .general))
    items.append(Item(id: "video", title: "影像", ok: p.video != nil, required: true,
                      detail: p.video == nil ? "加入影片檔或圖片序列" : "已加入", section: .video))
    items.append(Item(id: "audio", title: "聲音", ok: !p.audio.isEmpty, required: true,
                      detail: p.audio.isEmpty ? "加入含聲音的檔案（5.1 或 7.1）" : "已加入", section: .audio))
    items.append(Item(id: "sound_language", title: "對白語言", ok: looksLikeLanguageTag(p.soundLanguage), required: true,
                      detail: p.soundLanguage.isEmpty ? "例如 zh、cmn、en（RFC 5646）" : p.soundLanguage, section: .audio))
    if p.kind == "feature" {
      let has = p.markers["FFEC"] != nil && p.markers["FFMC"] != nil
      items.append(Item(id: "markers", title: "片尾標記", ok: has, required: true,
                        detail: has ? "FFEC、FFMC 已設定" : "劇情長片需要 FFEC 與 FFMC（RDD 52 8.5）", section: .markers))
    }
    if let s = p.subtitles.first {
      items.append(Item(id: "subtitle_language", title: "字幕語言", ok: looksLikeLanguageTag(s.language), required: true,
                        detail: s.language.isEmpty ? "例如 zh" : s.language, section: .subtitles))
      items.append(Item(id: "subtitle_font", title: "字幕字型", ok: !s.font.isEmpty && (subtitleFontMissing ?? 0) == 0,
                        required: true,
                        detail: s.font.isEmpty ? "選擇含所有字元的 TrueType 字型"
                          : (subtitleFontMissing ?? 0) > 0 ? "字型缺 \(subtitleFontMissing!) 個字" : "字型涵蓋所有字元",
                        section: .subtitles))
      if s.language.contains("-") {
        items.append(Item(id: "clairmeta_language", title: "ClairMeta 相容性", ok: false, required: false,
                          detail: "ClairMeta 1.6.3 無法辨識帶子標籤的語言（\(s.language)），若交付端用它檢查，請改用 zh",
                          section: .subtitles))
      }
    }
    return Readiness(items: items)
  }
}
