import Foundation
import Security

/// The last address. It may hold a token, so it lives in the keychain and stays out of backups.
enum SavedAddress {
    private static let item: [String: Any] = [
        kSecClass as String: kSecClassGenericPassword,
        kSecAttrService as String: "address",
    ]

    static func load() -> String {
        var query = item
        query[kSecReturnData as String] = true
        var found: CFTypeRef?
        guard SecItemCopyMatching(query as CFDictionary, &found) == errSecSuccess, let data = found as? Data else { return "" }
        return String(decoding: data, as: UTF8.self)
    }

    static func save(_ address: String) {
        SecItemDelete(item as CFDictionary)
        var new = item
        new[kSecValueData as String] = Data(address.utf8)
        new[kSecAttrAccessible as String] = kSecAttrAccessibleWhenUnlockedThisDeviceOnly
        SecItemAdd(new as CFDictionary, nil)
    }
}
