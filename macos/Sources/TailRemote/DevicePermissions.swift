import Foundation

/// What each connected device may not do (contract section 2), kept in the settings file.
final class DevicePermissions: @unchecked Sendable {
    /// What this host can enforce. It has no microphone or camera uplink.
    static let enforceable = ["sound", "input", "clipboard", "files"]
    private static let known: Set<String> = ["sound", "input", "microphone", "camera", "clipboard", "files"]
    private static let limit = 64
    /// All Direct Network viewers are one device.
    static let directAddress = "direct"

    private struct Device {
        let address: String
        var name: String
        var seen: Int
        var off: [String]
    }

    private let lock = NSLock()
    private let settingsURL: URL
    private var devices: [Device]

    init(settingsURL: URL = SettingsStore.defaultURL) {
        self.settingsURL = settingsURL
        let saved = SettingsStore.readDictionary(from: settingsURL)["devices"] as? [[String: Any]] ?? []
        devices = saved.compactMap { row in
            guard let address = row["address"] as? String, !address.isEmpty else { return nil }
            return Device(address: address, name: row["name"] as? String ?? address,
                          seen: JSONObject.int(row, "seen") ?? 0,
                          off: (row["off"] as? [String] ?? []).filter(Self.known.contains))
        }
    }

    /// A nil address is this computer itself, which is not restricted.
    func allows(_ name: String, address: String?) -> Bool {
        guard let address else { return true }
        return lock.withLock { devices.first { $0.address == address }?.off.contains(name) != true }
    }

    func isLimited(address: String?) -> Bool {
        guard let address else { return false }
        return lock.withLock { devices.first { $0.address == address }?.off.isEmpty == false }
    }

    func seen(address: String, name: String, at time: Int = Int(Date().timeIntervalSince1970)) {
        lock.withLock {
            let off = devices.first { $0.address == address }?.off ?? []
            devices.removeAll { $0.address == address }
            devices.insert(Device(address: address, name: name, seen: time, off: off), at: 0)
            // A restricted device is forgotten last: forgetting it would lift its restriction.
            while devices.count > Self.limit {
                devices.remove(at: devices.lastIndex { $0.off.isEmpty && $0.address != address } ?? devices.count - 1)
            }
            try? saveLocked(devices)
        }
    }

    func set(address: String, off: [String]) throws {
        guard off.allSatisfy(Self.known.contains) else { throw PlatformError("Unknown permission.", status: 400) }
        try lock.withLock {
            var next = devices
            guard let index = next.firstIndex(where: { $0.address == address }) else {
                throw PlatformError("Unknown device.", status: 404)
            }
            next[index].off = Array(Set(off)).sorted()
            try saveLocked(next)
            devices = next
        }
    }

    func payload() -> [String: Any] {
        lock.withLock {
            ["devices": devices.sorted { $0.seen > $1.seen }.map(Self.row), "can": Self.enforceable]
        }
    }

    private static func row(_ device: Device) -> [String: Any] {
        ["address": device.address, "name": device.name, "seen": device.seen, "off": device.off]
    }

    private func saveLocked(_ list: [Device]) throws {
        try SettingsStore.update(at: settingsURL) { $0["devices"] = list.map(Self.row) }
    }
}
