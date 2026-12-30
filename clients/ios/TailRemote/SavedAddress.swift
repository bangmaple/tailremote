import Foundation
import Security

struct Computer: Codable, Identifiable, Equatable {
    var address: URL
    var name: String
    var favorite = false
    /// What this phone asks the page to use for this computer. A missing key means "as last used".
    var prefs: [String: String]?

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

extension Computer {
    /// Another page on the same host. The token stays out: these pages are for the tailnet.
    func page(_ path: String) -> URL {
        var parts = URLComponents(url: address, resolvingAgainstBaseURL: false)
        parts?.path = path
        parts?.query = nil
        parts?.fragment = nil
        return parts?.url ?? address
    }

    /// This computer's choices over the ones for all computers, as the object web/app.js reads.
    var defaultsScript: String {
        var all = GlobalPrefs.load().merging(prefs ?? [:]) { $1 }
        for key in ["lang", "theme"] { all[key] = UserDefaults.standard.string(forKey: key).flatMap { $0.isEmpty ? nil : $0 } }
        let values: [String: Any] = all.mapValues { value in
            value == "true" ? true : value == "false" ? false : Int(value) ?? value as Any
        }
        guard !values.isEmpty, let data = try? JSONSerialization.data(withJSONObject: values) else { return "" }
        return "window.tailremoteDefaults = \(String(decoding: data, as: UTF8.self));"
    }
}

/// Choices for all computers. They hold no secrets, so plain defaults do.
enum GlobalPrefs {
    static func load() -> [String: String] { UserDefaults.standard.dictionary(forKey: "prefs") as? [String: String] ?? [:] }
    static func save(_ prefs: [String: String]) { UserDefaults.standard.set(prefs, forKey: "prefs") }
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
        if let list = try? JSONDecoder().decode([Computer].self, from: data) {
            names = Dictionary(list.map { ($0.id, $0.name) }) { $1 }
            return list
        }
        // The first version saved a single address as plain text.
        return Address.parse(String(decoding: data, as: UTF8.self)).map { [Computer(address: $0)] } ?? []
    }

    /// Names for the background, where a locked phone does not open the keychain.
    private static var names: [String: String] = [:]
    static func name(_ id: String) -> String? { names[id] }

    static func save(_ list: [Computer]) {
        guard let data = try? JSONEncoder().encode(list) else { return }
        SecItemDelete(item as CFDictionary)
        var new = item
        new[kSecValueData as String] = data
        new[kSecAttrAccessible as String] = kSecAttrAccessibleWhenUnlockedThisDeviceOnly
        SecItemAdd(new as CFDictionary, nil)
    }
}
