import AppKit
import DCPMakerKit
import SwiftUI

/// Summary, filters and the findings table of one verification report.
struct VerifyResultsView: View {
  let model: VerifyModel
  let dcp: URL?
  let rerun: () -> Void

  enum Filter: String, CaseIterable, Identifiable {
    case all, error, warning, info
    var id: String { rawValue }
    var title: String {
      switch self {
      case .all: return "全部"
      case .error: return "錯誤"
      case .warning: return "警告"
      case .info: return "資訊"
      }
    }
  }

  @State private var filter: Filter = .all
  @State private var search = ""
  @State private var selection: VerifyReport.Finding.ID?

  var body: some View {
    VStack(spacing: 0) {
      header
        .padding(.horizontal, 24)
        .padding(.top, 20)
        .padding(.bottom, 14)
      Divider()
      content
    }
    .searchable(text: $search, placement: .toolbar, prompt: "搜尋規則或說明")
  }

  // MARK: Header

  private var header: some View {
    VStack(alignment: .leading, spacing: 14) {
      HStack(alignment: .center, spacing: 16) {
        seal
        VStack(alignment: .leading, spacing: 4) {
          Text(headline).font(.title2.weight(.semibold))
          Text(subline).font(.callout).foregroundStyle(.secondary).lineLimit(2).truncationMode(.middle)
        }
        Spacer()
        if model.isRunning {
          Button("停止") { model.cancel() }
        } else {
          if FileManager.default.fileExists(atPath: model.htmlURL.path) {
            Button { NSWorkspace.shared.open(model.htmlURL) } label: { Label("HTML 報告", systemImage: "doc.richtext") }
          }
          Button(action: rerun) { Label("重新驗證", systemImage: "arrow.clockwise") }
            .disabled(dcp == nil)
        }
      }
      if let r = model.report, !model.isRunning {
        HStack(spacing: 8) {
          CountBadge(count: r.summary.errors, label: "錯誤", color: .red, symbol: "xmark.octagon.fill")
          CountBadge(count: r.summary.warnings, label: "警告", color: .orange, symbol: "exclamationmark.triangle.fill")
          CountBadge(count: r.summary.infos, label: "資訊", color: .blue, symbol: "info.circle.fill")
          Spacer()
          Picker("等級", selection: $filter) {
            ForEach(Filter.allCases) { Text($0.title).tag($0) }
          }
          .pickerStyle(.segmented)
          .labelsHidden()
          .frame(width: 260)
        }
        if !r.cpls.isEmpty { cplStrip(r.cpls) }
      }
    }
  }

  private var seal: some View {
    ZStack {
      Circle().fill(sealColor.opacity(0.14))
      if model.isRunning {
        ProgressView().controlSize(.regular)
      } else {
        Image(systemName: sealSymbol).font(.system(size: 26, weight: .semibold)).foregroundStyle(sealColor)
      }
    }
    .frame(width: 54, height: 54)
  }

  private var sealSymbol: String {
    guard let r = model.report else { return model.error == nil ? "checkmark.seal" : "exclamationmark.triangle.fill" }
    return r.summary.errors > 0 ? "xmark.seal.fill" : "checkmark.seal.fill"
  }

  private var sealColor: Color {
    if model.isRunning { return .accentColor }
    guard let r = model.report else { return model.error == nil ? .secondary : .orange }
    return r.summary.errors > 0 ? .red : r.summary.warnings > 0 ? .orange : .green
  }

  private var headline: String {
    if model.isRunning { return "驗證中…" }
    if let e = model.error, model.report == nil { return e == "已停止。" ? "已停止驗證" : "無法完成驗證" }
    guard let r = model.report else { return "尚未驗證" }
    if r.summary.errors > 0 { return "有 \(r.summary.errors) 個錯誤，不符合 Bv2.1" }
    if r.summary.warnings > 0 { return "符合 Bv2.1，另有 \(r.summary.warnings) 個警告" }
    return "符合 SMPTE Bv2.1"
  }

  private var subline: String {
    if model.isRunning { return model.status }
    if let e = model.error, model.report == nil { return e }
    guard let r = model.report else { return dcp?.path(percentEncoded: false) ?? "" }
    var parts = [URL(fileURLWithPath: r.dcp).lastPathComponent, r.tool]
    if let f = model.finished { parts.append(f.formatted(date: .abbreviated, time: .shortened)) }
    return parts.joined(separator: " · ")
  }

  private func cplStrip(_ cpls: [VerifyReport.Cpl]) -> some View {
    VStack(alignment: .leading, spacing: 6) {
      ForEach(cpls, id: \.id) { c in
        HStack(spacing: 14) {
          Label(c.contentTitle, systemImage: "film").font(.callout.weight(.medium)).lineLimit(1).truncationMode(.middle)
            .textSelection(.enabled)
          Spacer()
          Group {
            Text(verbatim: "\(c.width) × \(c.height)")
            Text("\(c.reels) 段")
            Text(c.editRate.replacingOccurrences(of: " 1", with: "") + " fps")
            Label(c.signed ? "已簽章" : "未簽章", systemImage: c.signed ? "signature" : "exclamationmark.triangle")
              .foregroundStyle(c.signed ? Color.secondary : Color.orange)
          }
          .font(.caption).foregroundStyle(.secondary)
        }
      }
    }
    .padding(10)
    .background(RoundedRectangle(cornerRadius: 8, style: .continuous).fill(Color.primary.opacity(0.04)))
  }

  // MARK: Content

  @ViewBuilder
  private var content: some View {
    if model.isRunning {
      VStack(spacing: 12) {
        ProgressView()
        Text(model.status).foregroundStyle(.secondary).lineLimit(1).truncationMode(.middle)
        Text("驗證會重新計算每個檔案的雜湊並解碼影格，長片需要數分鐘。").font(.caption).foregroundStyle(.tertiary)
      }
      .frame(maxWidth: .infinity, maxHeight: .infinity)
    } else if let r = model.report {
      let rows = filtered(r)
      if r.findings.isEmpty {
        ContentUnavailableView("沒有任何發現", systemImage: "checkmark.seal.fill",
                               description: Text("每一條 Bv2.1 規則都通過了。"))
      } else if rows.isEmpty {
        ContentUnavailableView.search(text: search)
      } else {
        table(rows)
      }
    } else {
      ContentUnavailableView {
        Label("尚未驗證", systemImage: "checkmark.seal")
      } description: {
        Text("驗證會依 SMPTE Bv2.1 檢查 ASSETMAP、PKL、CPL、簽章、MXF 與字幕。")
      } actions: {
        Button("立即驗證", action: rerun).disabled(dcp == nil)
      }
    }
  }

  private func filtered(_ r: VerifyReport) -> [VerifyReport.Finding] {
    let q = search.trimmingCharacters(in: .whitespaces).lowercased()
    return r.findings
      .filter { filter == .all || $0.level.rawValue == filter.rawValue }
      .filter { q.isEmpty || $0.rule.lowercased().contains(q) || $0.message.lowercased().contains(q) || $0.location.lowercased().contains(q) }
      .sorted { $0.level < $1.level || ($0.level == $1.level && $0.rule < $1.rule) }
  }

  private func table(_ rows: [VerifyReport.Finding]) -> some View {
    Table(rows, selection: $selection) {
      TableColumn("") { f in levelIcon(f.level) }
        .width(22)
      TableColumn("規則") { f in
        Text(f.rule).font(.system(.callout, design: .monospaced)).textSelection(.enabled)
      }
      .width(min: 120, ideal: 170, max: 260)
      TableColumn("說明") { f in
        Text(f.message).textSelection(.enabled).lineLimit(3).help(f.message)
      }
      .width(min: 220, ideal: 420)
      TableColumn("位置") { f in
        Text(f.location).font(.caption).foregroundStyle(.secondary).lineLimit(2).truncationMode(.middle).help(f.location)
      }
      .width(min: 100, ideal: 200)
    }
    .contextMenu(forSelectionType: VerifyReport.Finding.ID.self) { ids in
      Button("拷貝") {
        let text = rows.filter { ids.contains($0.id) }.map { "\($0.level.rawValue) \($0.rule): \($0.message) [\($0.location)]" }
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(text.joined(separator: "\n"), forType: .string)
      }
    }
  }

  private func levelIcon(_ l: VerifyReport.Level) -> some View {
    switch l {
    case .error: return Image(systemName: "xmark.octagon.fill").foregroundStyle(.red)
    case .warning: return Image(systemName: "exclamationmark.triangle.fill").foregroundStyle(.orange)
    case .info: return Image(systemName: "info.circle.fill").foregroundStyle(.blue)
    }
  }
}

/// "驗證報告" page of a project window.
struct ProjectVerifyPage: View {
  let store: ProjectStore

  var body: some View {
    VerifyResultsView(model: store.verify, dcp: store.outputURL) {
      guard let out = store.outputURL else { return }
      Task { await store.verify.run(dcp: out) }
    }
  }
}

/// A window for any DCP folder (File > 驗證 DCP 資料夾…).
struct VerifyWindow: View {
  let dcp: URL
  @State private var model = VerifyModel(reportBase: nil)
  @State private var started = false

  var body: some View {
    VerifyResultsView(model: model, dcp: dcp) {
      Task { await model.run(dcp: dcp) }
    }
    .frame(minWidth: 760, minHeight: 480)
    .navigationTitle(dcp.lastPathComponent)
    .navigationSubtitle("驗證 DCP")
    .toolbar {
      ToolbarItem(placement: .primaryAction) {
        Button { ProjectFiles.reveal(dcp) } label: { Label("在 Finder 中顯示", systemImage: "folder") }
      }
    }
    .task {
      guard !started else { return }
      started = true
      await model.run(dcp: dcp)
    }
  }
}
