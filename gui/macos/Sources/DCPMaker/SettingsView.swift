import AppKit
import DCPMakerKit
import SwiftUI

/// ISU DCP › 設定… (⌘,)
struct SettingsView: View {
  enum Tab: Hashable { case general, signing, verify }
  @State private var tab: Tab = .general

  var body: some View {
    TabView(selection: $tab) {
      GeneralSettings()
        .tabItem { Label("一般", systemImage: "gearshape") }
        .tag(Tab.general)
      SigningSettings()
        .tabItem { Label("簽章", systemImage: "signature") }
        .tag(Tab.signing)
      VerifySettings()
        .tabItem { Label("驗證", systemImage: "checkmark.seal") }
        .tag(Tab.verify)
    }
    .frame(width: 560)
  }
}

// MARK: - 一般

struct GeneralSettings: View {
  @AppStorage(Pref.dcpmakerPath) private var dcpmakerPath = ""
  @AppStorage(Pref.threads) private var threads = 0
  @State private var found: URL?
  @State private var version: String?

  var body: some View {
    Form {
      Section {
        LabeledContent("位置") {
          HStack {
            TextField("位置", text: $dcpmakerPath, prompt: Text("自動尋找"))
              .labelsHidden()
            Button("選擇…") {
              if let u = ProjectFiles.chooseFile(title: "選擇 dcpmaker", types: [.unixExecutable, .executable]) {
                dcpmakerPath = u.path
              }
            }
          }
        }
        LabeledContent("使用中") {
          if let found {
            VStack(alignment: .trailing, spacing: 2) {
              Text((found.path as NSString).abbreviatingWithTildeInPath).lineLimit(1).truncationMode(.middle)
              if let version { Text(version).font(.caption).foregroundStyle(.secondary) }
            }
          } else {
            Label("找不到", systemImage: "exclamationmark.triangle.fill").foregroundStyle(.orange)
          }
        }
      } header: {
        Text("dcpmaker 命令列工具")
      } footer: {
        FormNote("留白時依序尋找：App 內附的副本、DCPMAKER_PATH、PATH、/opt/homebrew/bin、/usr/local/bin。")
      }

      Section("編碼") {
        Picker("JPEG 2000 編碼執行緒", selection: $threads) {
          Text("自動（每個核心一條）").tag(0)
          ForEach([1, 2, 4, 6, 8, 12, 16], id: \.self) { Text("\($0)").tag($0) }
        }
      }
    }
    .formStyle(.grouped)
    .frame(height: 300)
    .task(id: dcpmakerPath) { await detect() }
  }

  private func detect() async {
    found = AppEnvironment.cliURL()
    version = nil
    guard let cli = try? AppEnvironment.cli(), let r = try? await cli.run(["version"]), r.succeeded else { return }
    version = r.stdout.trimmingCharacters(in: .whitespacesAndNewlines).components(separatedBy: "\n").first
  }
}

// MARK: - 簽章

struct SigningSettings: View {
  @AppStorage(Pref.keystorePath) private var keystorePath = ""
  @State private var state: KeystoreState = .missing
  @State private var chain: [CertLine] = []
  @State private var chainProblem: String?
  @State private var remembered = false
  @State private var message: String?

  struct CertLine: Identifiable {
    let id: Int
    let role: String
    let name: String
    let validity: String
  }

  private var keystore: URL { AppEnvironment.keystore() }

  var body: some View {
    Form {
      Section {
        LabeledContent("資料夾") {
          HStack {
            Text((keystore.path as NSString).abbreviatingWithTildeInPath).lineLimit(1).truncationMode(.middle)
              .textSelection(.enabled)
            Button("選擇…") {
              if let u = ProjectFiles.chooseFolder(title: "選擇金鑰庫資料夾", directory: keystore.deletingLastPathComponent()) {
                keystorePath = u.path
              }
            }
            if !keystorePath.isEmpty { Button("預設") { keystorePath = "" } }
          }
        }
        LabeledContent("狀態") {
          switch state {
          case .missing: Label("尚未建立，第一次封裝時建立", systemImage: "circle.dashed").foregroundStyle(.secondary)
          case .plain: Label("私鑰未加密", systemImage: "lock.open").foregroundStyle(.orange)
          case .encrypted: Label("私鑰以密語加密", systemImage: "lock.fill").foregroundStyle(.green)
          }
        }
        if state == .encrypted {
          LabeledContent("鑰匙圈") {
            HStack {
              Text(remembered ? "已記住密語" : "未記住").foregroundStyle(.secondary)
              if remembered {
                Button("忘記密語") {
                  Keychain.remove(for: keystore)
                  refresh()
                }
              }
            }
          }
        }
      } header: {
        Text("金鑰庫")
      } footer: {
        FormNote("CPL 與 PKL 以 XML-DSig 簽章（SMPTE ST 430-2 憑證鏈）。私鑰只存在這個資料夾，請定期備份。")
      }

      if !chain.isEmpty || chainProblem != nil {
        Section("憑證鏈") {
          ForEach(chain) { c in
            LabeledContent {
              Text(c.validity).font(.caption).foregroundStyle(.secondary).monospacedDigit()
            } label: {
              VStack(alignment: .leading, spacing: 1) {
                Text(c.role)
                Text(c.name).font(.caption).foregroundStyle(.secondary).textSelection(.enabled)
              }
            }
          }
          if let p = chainProblem {
            Label(p, systemImage: "exclamationmark.triangle.fill").foregroundStyle(.orange).font(.callout)
          }
        }
      }

      Section {
        HStack {
          Button("備份…", action: backup).disabled(state == .missing)
          Button("從備份還原…", action: restore).disabled(state != .missing)
          Spacer()
          Button { ProjectFiles.reveal(keystore) } label: { Image(systemName: "magnifyingglass") }
            .buttonStyle(.borderless).help("在 Finder 中顯示").disabled(state == .missing)
        }
        if let message {
          Text(message).font(.callout).foregroundStyle(.secondary).textSelection(.enabled)
        }
      } footer: {
        FormNote("還原只能放進空的金鑰庫資料夾。備份與還原都會先用密語開啟私鑰，確認可用後才複製。")
      }
    }
    .formStyle(.grouped)
    .frame(height: 470)
    .task(id: keystorePath) { refresh() }
  }

  private func refresh() {
    state = KeystoreState.of(keystore)
    remembered = Keychain.passphrase(for: keystore) != nil
    chain = []
    chainProblem = nil
    guard state != .missing else { return }
    Task {
      guard let cli = try? AppEnvironment.cli(), let r = try? await cli.run(["cert", "show", "--keystore", keystore.path]) else { return }
      chain = Self.parseChain(r.stdout)
      let problems = r.stderr.split(separator: "\n").map(String.init).filter { !$0.isEmpty }
      chainProblem = problems.isEmpty ? nil : problems.joined(separator: "\n")
    }
  }

  /// `cert show`: a subject line, then "  serial N, valid A to B", leaf first.
  static func parseChain(_ text: String) -> [CertLine] {
    let lines = text.split(separator: "\n").map(String.init).filter { !$0.hasPrefix("keystore ") }
    var out: [CertLine] = []
    var i = 0
    let roles = ["簽章憑證", "中繼憑證", "根憑證"]
    while i + 1 < lines.count {
      let subject = lines[i]
      let cn = subject.components(separatedBy: ",").first { $0.hasPrefix("CN=") }.map { String($0.dropFirst(3)) } ?? subject
      var validity = lines[i + 1].trimmingCharacters(in: .whitespaces)
      if let r = validity.range(of: "valid ") {
        validity = String(validity[r.upperBound...]).replacingOccurrences(of: " to ", with: " – ")
      }
      out.append(CertLine(id: out.count, role: out.count < roles.count ? roles[out.count] : "憑證", name: cn, validity: validity))
      i += 2
    }
    return out
  }

  private func passphraseIfNeeded() -> String?? {
    guard state == .encrypted else { return .some(nil) }
    if let p = Keychain.passphrase(for: keystore) { return .some(p) }
    let alert = NSAlert()
    alert.messageText = "輸入金鑰庫密語"
    alert.informativeText = "需要密語才能確認私鑰可用。"
    let field = NSSecureTextField(frame: NSRect(x: 0, y: 0, width: 260, height: 24))
    alert.accessoryView = field
    alert.addButton(withTitle: "繼續")
    alert.addButton(withTitle: "取消")
    alert.window.initialFirstResponder = field
    guard alert.runModal() == .alertFirstButtonReturn else { return nil }
    return .some(field.stringValue)
  }

  private func backup() {
    guard let folder = ProjectFiles.chooseFolder(title: "選擇備份位置") else { return }
    guard let pass = passphraseIfNeeded() else { return }
    let stamp = Date().formatted(.iso8601.year().month().day())
    let target = folder.appendingPathComponent("\(AppInfo.name) 憑證備份 \(stamp)")
    run(["cert", "backup", target.path, "--keystore", keystore.path], passphrase: pass) {
      ProjectFiles.reveal(target)
      return "已備份到「\(target.lastPathComponent)」。"
    }
  }

  private func restore() {
    guard let folder = ProjectFiles.chooseFolder(title: "選擇備份的金鑰庫資料夾") else { return }
    let alert = NSAlert()
    alert.messageText = "輸入備份的密語"
    alert.informativeText = "備份的私鑰若未加密，請留白。"
    let field = NSSecureTextField(frame: NSRect(x: 0, y: 0, width: 260, height: 24))
    alert.accessoryView = field
    alert.addButton(withTitle: "還原")
    alert.addButton(withTitle: "取消")
    guard alert.runModal() == .alertFirstButtonReturn else { return }
    run(["cert", "restore", folder.path, "--keystore", keystore.path], passphrase: field.stringValue) { "已還原。" }
  }

  private func run(_ args: [String], passphrase: String?, done: @escaping @MainActor () -> String) {
    message = "處理中…"
    Task {
      do {
        let cli = try AppEnvironment.cli(passphrase: passphrase)
        let r = try await cli.run(args)
        message = r.succeeded ? done() : CLI.message(from: r.stderr)
      } catch {
        message = error.localizedDescription
      }
      refresh()
    }
  }
}

// MARK: - 驗證

struct VerifySettings: View {
  @AppStorage(Pref.verifyAfterBuild) private var verifyAfterBuild = true
  @AppStorage(Pref.runClairMeta) private var runClairMeta = false
  @AppStorage(Pref.clairmetaPython) private var python = ""

  var body: some View {
    Form {
      Section {
        Toggle("製作完成後自動驗證", isOn: $verifyAfterBuild)
      } footer: {
        FormNote("內建驗證器檢查 SMPTE Bv2.1：ASSETMAP、PKL 雜湊、CPL 結構與簽章、MXF 標頭、JPEG 2000 碼流與字幕。")
      }
      Section {
        Toggle("同時執行 ClairMeta", isOn: $runClairMeta)
        LabeledContent("Python") {
          HStack {
            TextField("Python", text: $python, prompt: Text("裝有 clairmeta 的 python3"))
              .labelsHidden()
            Button("選擇…") {
              if let u = ProjectFiles.chooseFile(title: "選擇 Python", types: [.unixExecutable, .executable]) {
                python = u.path
              }
            }
          }
        }
        .disabled(!runClairMeta)
      } header: {
        Text("外部驗證器")
      } footer: {
        FormNote("ClairMeta 的結果會併入報告。ClairMeta 1.6 遇到含子標籤的語言（如 zh-Hant）會內部錯誤，字幕語言請用 zh。")
      }
    }
    .formStyle(.grouped)
    .frame(height: 320)
  }
}
