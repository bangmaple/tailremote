import Foundation
import Security

struct Computer: Codable, Identifiable, Equatable {
    var address: URL
    var name: String
    var favorite = false

    var id: String { address.absoluteString }
    /// Host and port only, because the address may hold a token.
    var place: String { (address.host ?? "") + (address.port.map { ":\($0)" } ?? "") }

    init(address: URL) {
        self.address = address
        let host = address.host ?? ""
        let isNumber = host.contains(":") || host.allSatisfy { $0.isNumber || $0 == "." }
        name = isNumber ? host : String(host.prefix { $0 != "." })
    }
}

extension [Computer] {
    /// Puts the computer first. A known one keeps its name and star, but takes the new token.
    mutating func use(_ address: URL) {
        var computer = Computer(address: address)
        if let known = firstIndex(where: { Address.sameOrigin($0.address, address) }) {
            computer = remove(at: known)
            computer.address = address
        }
        insert(computer, at: 0)
    }
}

/// Addresses may hold tokens, so the list lives in the keychain and stays out of backups.
enum SavedComputers {
    private static let item: [String: Any] = [
        kSecClass as String: kSecClassGenericPassword,
        kSecAttrService as String: "address",
    ]

    static func load() -> [Computer] {
        var query = item
        query[kSecReturnData as String] = true
        var found: CFTypeRef?
        guard SecItemCopyMatching(query as CFDictionary, &found) == errSecSuccess, let data = found as? Data else { return [] }
        if let list = try? JSONDecoder().decode([Computer].self, from: data) { return list }
        // The first version saved a single address as plain text.
        return Address.parse(String(decoding: data, as: UTF8.self)).map { [Computer(address: $0)] } ?? []
    }

    static func save(_ list: [Computer]) {
        guard let data = try? JSONEncoder().encode(list) else { return }
        SecItemDelete(item as CFDictionary)
        var new = item
        new[kSecValueData as String] = data
        new[kSecAttrAccessible as String] = kSecAttrAccessibleWhenUnlockedThisDeviceOnly
        SecItemAdd(new as CFDictionary, nil)
    }
}
