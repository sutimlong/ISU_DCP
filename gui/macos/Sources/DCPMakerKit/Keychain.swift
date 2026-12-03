import Foundation
import Security

/// The keystore passphrase in the login keychain, one item per keystore
/// folder. The app hands it to dcpmaker through DCPMAKER_KEY_PASSPHRASE.
public enum Keychain {
  static let service = "tw.edu.isu.dcpmaker.keystore"

  public static func passphrase(for keystore: URL) -> String? {
    let q: [String: Any] = [
      kSecClass as String: kSecClassGenericPassword,
      kSecAttrService as String: service,
      kSecAttrAccount as String: keystore.standardizedFileURL.path,
      kSecReturnData as String: true,
      kSecMatchLimit as String: kSecMatchLimitOne,
    ]
    var out: CFTypeRef?
    guard SecItemCopyMatching(q as CFDictionary, &out) == errSecSuccess, let d = out as? Data else { return nil }
    return String(data: d, encoding: .utf8)
  }

  @discardableResult
  public static func store(_ passphrase: String, for keystore: URL) -> Bool {
    remove(for: keystore)
    let q: [String: Any] = [
      kSecClass as String: kSecClassGenericPassword,
      kSecAttrService as String: service,
      kSecAttrAccount as String: keystore.standardizedFileURL.path,
      kSecAttrLabel as String: "\(AppInfo.name) 簽章金鑰庫密語",
      kSecValueData as String: Data(passphrase.utf8),
    ]
    return SecItemAdd(q as CFDictionary, nil) == errSecSuccess
  }

  public static func remove(for keystore: URL) {
    let q: [String: Any] = [
      kSecClass as String: kSecClassGenericPassword,
      kSecAttrService as String: service,
      kSecAttrAccount as String: keystore.standardizedFileURL.path,
    ]
    SecItemDelete(q as CFDictionary)
  }
}

/// What the keystore folder holds (files written by save_keystore).
public enum KeystoreState: Equatable, Sendable {
  case missing             // package creates it on first use
  case plain               // keys without a passphrase
  case encrypted           // PKCS#8 encrypted keys: needs the passphrase

  public static func of(_ folder: URL) -> KeystoreState {
    let leaf = folder.appendingPathComponent("leaf.key")
    guard let head = try? String(contentsOf: leaf, encoding: .utf8).prefix(64) else { return .missing }
    return head.contains("ENCRYPTED PRIVATE KEY") ? .encrypted : .plain
  }
}
