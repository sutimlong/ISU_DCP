import AppKit
import DCPMakerKit
import SwiftUI
import UniformTypeIdentifiers

/// A dashed drop target: "drag a file here, or choose one".
struct DropZone: View {
  let title: String
  let message: String
  let symbol: String
  let types: [UTType]
  let onFile: (URL) -> Void
  @State private var targeted = false

  var body: some View {
    VStack(spacing: 10) {
      Image(systemName: symbol)
        .font(.system(size: 34, weight: .light))
        .foregroundStyle(targeted ? Color.accentColor : .secondary)
        .symbolRenderingMode(.hierarchical)
      Text(title).font(.headline)
      Text(message).font(.callout).foregroundStyle(.secondary).multilineTextAlignment(.center)
      Button("選擇檔案…") {
        if let url = ProjectFiles.chooseFile(title: title, types: types) { onFile(url) }
      }
      .controlSize(.regular)
      .padding(.top, 2)
    }
    .frame(maxWidth: .infinity, minHeight: 170)
    .padding()
    .background(
      RoundedRectangle(cornerRadius: 12, style: .continuous)
        .fill(targeted ? Color.accentColor.opacity(0.08) : Color.primary.opacity(0.025))
    )
    .overlay(
      RoundedRectangle(cornerRadius: 12, style: .continuous)
        .strokeBorder(targeted ? Color.accentColor : Color.secondary.opacity(0.35),
                      style: StrokeStyle(lineWidth: 1.5, dash: [6, 4]))
    )
    .dropDestination(for: URL.self) { urls, _ in
      guard let url = urls.first else { return false }
      onFile(url)
      return true
    } isTargeted: { targeted = $0 }
    .animation(.easeOut(duration: 0.15), value: targeted)
  }
}

/// A file in the project: icon, name, folder, and actions.
struct FileCard<Info: View>: View {
  let url: URL
  let symbol: String
  let tint: Color
  var onReplace: (() -> Void)?
  var onRemove: (() -> Void)?
  @ViewBuilder var info: () -> Info

  var exists: Bool { FileManager.default.fileExists(atPath: url.path) }

  var body: some View {
    VStack(alignment: .leading, spacing: 12) {
      HStack(alignment: .center, spacing: 12) {
        ZStack {
          RoundedRectangle(cornerRadius: 9, style: .continuous).fill(tint.gradient)
          Image(systemName: symbol).font(.system(size: 20, weight: .medium)).foregroundStyle(.white)
        }
        .frame(width: 42, height: 42)
        VStack(alignment: .leading, spacing: 2) {
          Text(url.lastPathComponent).font(.headline).lineLimit(1).truncationMode(.middle)
          Text(url.deletingLastPathComponent().path(percentEncoded: false))
            .font(.caption).foregroundStyle(.secondary).lineLimit(1).truncationMode(.head)
        }
        Spacer()
        if !exists {
          Label("找不到檔案", systemImage: "exclamationmark.triangle.fill")
            .font(.caption).foregroundStyle(.orange)
        }
        Button { ProjectFiles.reveal(url) } label: { Image(systemName: "magnifyingglass") }
          .buttonStyle(.borderless).help("在 Finder 中顯示")
        if let r = onReplace {
          Button("更換…", action: r).controlSize(.small)
        }
        if let r = onRemove {
          Button(role: .destructive, action: r) { Image(systemName: "trash") }
            .buttonStyle(.borderless).help("從專案移除")
        }
      }
      info()
    }
  }
}

/// Small key/value grid used inside cards.
struct InfoGrid: View {
  let rows: [(String, String)]
  var body: some View {
    Grid(alignment: .leading, horizontalSpacing: 14, verticalSpacing: 6) {
      ForEach(Array(rows.enumerated()), id: \.offset) { _, row in
        GridRow {
          Text(row.0).foregroundStyle(.secondary).gridColumnAlignment(.trailing)
          Text(row.1).textSelection(.enabled)
        }
      }
    }
    .font(.callout)
  }
}

/// A rounded capsule with a count, e.g. "2 個錯誤".
struct CountBadge: View {
  let count: Int
  let label: String
  let color: Color
  let symbol: String
  var body: some View {
    Label("\(count) \(label)", systemImage: symbol)
      .font(.callout.weight(.medium))
      .padding(.horizontal, 10)
      .padding(.vertical, 5)
      .foregroundStyle(count > 0 ? color : .secondary)
      .background(Capsule().fill((count > 0 ? color : Color.secondary).opacity(0.12)))
  }
}

struct StatusDot: View {
  let ok: Bool
  var required = true
  var body: some View {
    Image(systemName: ok ? "checkmark.circle.fill" : required ? "exclamationmark.circle.fill" : "info.circle.fill")
      .foregroundStyle(ok ? .green : required ? .orange : .blue)
      .symbolRenderingMode(.hierarchical)
  }
}

/// Picture position in the container, drawn to scale.
struct FramingPreview: View {
  let container: String
  let source: (width: Int, height: Int)?
  let sar: Double
  let fit: String

  var body: some View {
    let (cw, ch) = Vocabulary.containerSize(container)
    let p = source.map { Framing.place(sourceWidth: $0.width, sourceHeight: $0.height, sar: sar, container: container, fit: fit) }
    VStack(alignment: .leading, spacing: 8) {
      GeometryReader { geo in
        let scale = min(geo.size.width / CGFloat(cw), geo.size.height / CGFloat(ch))
        let w = CGFloat(cw) * scale, h = CGFloat(ch) * scale
        ZStack {
          RoundedRectangle(cornerRadius: 4).fill(Color.black)
          if let p {
            RoundedRectangle(cornerRadius: 2)
              .fill(LinearGradient(colors: [Color(red: 0.36, green: 0.45, blue: 0.95), Color(red: 0.85, green: 0.42, blue: 0.62)],
                                   startPoint: .topLeading, endPoint: .bottomTrailing))
              .frame(width: CGFloat(p.width) * scale, height: CGFloat(p.height) * scale)
              .overlay(Image(systemName: "photo").foregroundStyle(.white.opacity(0.8)))
          } else {
            Text("加入影像後顯示畫面配置").font(.caption).foregroundStyle(.white.opacity(0.6))
          }
        }
        .frame(width: w, height: h)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
      }
      .frame(height: 120)
      if let p, let s = source {
        Text(describe(p, source: s, cw: cw, ch: ch)).font(.caption).foregroundStyle(.secondary)
      }
    }
  }

  private func describe(_ p: Framing.Placement, source: (width: Int, height: Int), cw: Int, ch: Int) -> String {
    if p.cropped { return "來源 \(source.width) × \(source.height) 會裁切以填滿 \(cw) × \(ch)" }
    if p.width == cw && p.height == ch { return "來源 \(source.width) × \(source.height) 完整填滿 \(cw) × \(ch)" }
    if p.width < cw { return "畫面 \(p.width) × \(p.height)，左右各留 \((cw - p.width) / 2) 像素黑邊" }
    return "畫面 \(p.width) × \(p.height)，上下各留 \((ch - p.height) / 2) 像素黑邊"
  }
}

/// RFC 5646 tag field with a menu of common languages.
struct LanguageField: View {
  let title: String
  @Binding var tag: String
  var prompt = "例如 zh"

  var body: some View {
    LabeledContent(title) {
      HStack(spacing: 6) {
        TextField(title, text: $tag, prompt: Text(prompt))
          .labelsHidden()
          .frame(maxWidth: 140)
          .multilineTextAlignment(.trailing)
        Menu {
          ForEach(Vocabulary.languages) { l in
            Button { tag = l.id } label: { Text("\(l.title)　\(l.detail)") }
          }
        } label: {
          Image(systemName: "globe")
        }
        .menuStyle(.borderlessButton)
        .fixedSize()
        if !tag.isEmpty && !Readiness.looksLikeLanguageTag(tag) {
          Image(systemName: "exclamationmark.triangle.fill").foregroundStyle(.orange).help("不是 RFC 5646 語言標籤")
        }
      }
    }
  }
}

/// Footnote under a grouped Form section, leading-aligned like System Settings.
struct FormNote: View {
  let text: String
  init(_ text: String) { self.text = text }
  var body: some View {
    Text(text)
      .font(.callout)
      .foregroundStyle(.secondary)
      .multilineTextAlignment(.leading)
      .frame(maxWidth: .infinity, alignment: .leading)
      .fixedSize(horizontal: false, vertical: true)
  }
}

/// A section heading for pages that are not a single Form.
struct PageHeader: View {
  let title: String
  let subtitle: String
  let symbol: String
  let tint: Color
  var body: some View {
    HStack(spacing: 14) {
      ZStack {
        RoundedRectangle(cornerRadius: 11, style: .continuous).fill(tint.gradient)
        Image(systemName: symbol).font(.system(size: 22, weight: .semibold)).foregroundStyle(.white)
      }
      .frame(width: 48, height: 48)
      VStack(alignment: .leading, spacing: 3) {
        Text(title).font(.title2.weight(.semibold))
        Text(subtitle).font(.callout).foregroundStyle(.secondary)
      }
      Spacer()
    }
  }
}

extension View {
  /// The card look used outside Forms.
  func card(padding: CGFloat = 16) -> some View {
    self.padding(padding)
      .frame(maxWidth: .infinity, alignment: .leading)
      .background(RoundedRectangle(cornerRadius: 12, style: .continuous).fill(.background.secondary))
      .overlay(RoundedRectangle(cornerRadius: 12, style: .continuous).strokeBorder(.separator.opacity(0.6), lineWidth: 0.5))
  }
}

extension UTType {
  static let srt = UTType(filenameExtension: "srt") ?? .plainText
  static let fontFiles: [UTType] = [.font, UTType(filenameExtension: "ttf") ?? .font, UTType(filenameExtension: "otf") ?? .font]
  static let mediaFiles: [UTType] = [.movie, .audiovisualContent, .video, .mpeg4Movie, .quickTimeMovie,
                                     UTType(filenameExtension: "mkv") ?? .movie, UTType(filenameExtension: "mxf") ?? .movie]
  static let audioFiles: [UTType] = [.audio, .wav, .aiff] + mediaFiles
}

func formatBytes(_ n: Int) -> String {
  ByteCountFormatter.string(fromByteCount: Int64(n), countStyle: .file)
}
