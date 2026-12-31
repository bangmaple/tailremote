import SwiftUI

/// What the settings routes of a computer answer. Older computers leave some of it out.
struct HostState: Decodable {
    struct Session: Decodable, Identifiable { let id: String, address: String, seconds: Int }
    let maxViewers: Int
    let kickAfter, maxFps, maxBitrateMbps: Int?
    let input, sound, clipboard, files, microphone, camera, agents: Bool?
    let agentsOrigins: String?
    let sessions: [Session]?
}

struct HostAI: Decodable {
    struct Session: Decodable { let name: String?, address: String?, state: String?, text: String?, seconds: Int? }
    struct Entry: Decodable { let time: Double, name: String?, address: String?, event: String?, text: String? }
    let mode: String
    let session: Session?
    let log: [Entry]?
}

struct HostDevices: Decodable {
    struct Device: Decodable, Identifiable {
        let address: String, name: String?, seen: Double?, off: [String]?
        var id: String { address }
        var title: String { address == "direct" ? words("Direct Network devices") : name.flatMap { $0.isEmpty ? nil : $0 } ?? address }
    }
    let devices: [Device]
    let can: [String]
}

@MainActor
final class HostModel: ObservableObject {
    /// Nil while unknown, or when this computer does not have them.
    @Published private(set) var state: HostState?
    @Published private(set) var ai: HostAI?
    @Published private(set) var devices: HostDevices?
    @Published private(set) var loaded = false
    @Published private(set) var saving = false
    @Published var trouble: String?
    @Published var failed: String?
    private let host: AgentsHost
    /// A read that started before a change must not bring the old state back.
    private var version = 0

    init(_ computer: Computer) { host = AgentsHost(computer) }

    func watch() async {
        while !Task.isCancelled {
            await read()
            try? await Task.sleep(nanoseconds: 5_000_000_000)
        }
    }

    private func part<T: Decodable>(_ path: String, _ query: [String: String] = [:]) async throws -> T? {
        do { return try await host.get(path, query) } catch let problem as HostProblem where problem.status == 404 || problem.status == 405 {
            return nil
        }
    }

    private func read() async {
        let now = version
        do {
            async let state: HostState? = part("/api/settings")
            async let ai: HostAI? = part("/api/ai", ["log": "1"])
            async let devices: HostDevices? = part("/api/devices")
            let all = try await (state, ai, devices)
            guard now == version else { return }
            (self.state, self.ai, self.devices) = all
            trouble = nil
            loaded = true
        } catch {
            if now == version, !loaded, !Task.isCancelled { trouble = error.localizedDescription }
        }
    }

    func save(_ path: String, _ body: [String: Any]) {
        guard !saving else { return }
        saving = true
        version += 1
        Task {
            do { try await host.post(path, body) } catch { failed = error.localizedDescription }
            version += 1
            // The answer to a change does not hold everything, so read the whole state again.
            await read()
            saving = false
        }
    }
}

/// The settings of a computer: what connected devices and an AI may do there.
struct HostSettings: View {
    let computer: Computer
    let close: () -> Void
    @StateObject private var model: HostModel
    @Environment(\.scenePhase) private var scenePhase
    @State private var asking = false
    @State private var origins = ""

    init(computer: Computer, close: @escaping () -> Void) {
        self.computer = computer
        self.close = close
        _model = StateObject(wrappedValue: HostModel(computer))
    }

    private static let switches: [(key: String, value: KeyPath<HostState, Bool?>, name: String, note: String)] = [
        ("input", \.input, "Keyboard and mouse", "Off means connected devices can only watch."),
        ("sound", \.sound, "Sound", "Connected devices hear the sound of this computer."),
        ("clipboard", \.clipboard, "Clipboard", "Copy and paste between this computer and connected devices."),
        ("files", \.files, "Files", "Send, browse and download files."),
        ("microphone", \.microphone, "Microphone", "A connected device's microphone can be used on this computer."),
        ("camera", \.camera, "Camera", "A connected device's camera can be used on this computer."),
        ("agents", \.agents, "AI agents", "Connected devices can read the AI agent conversations on this computer."),
    ]

    var body: some View {
        NavigationStack {
            List {
                if let trouble = model.trouble { Text(trouble).foregroundStyle(.red) } else if !model.loaded {
                    ProgressView().frame(maxWidth: .infinity).listRowBackground(Color.clear)
                } else if model.state == nil && model.ai == nil && model.devices == nil {
                    Text(words("The settings of this computer can only be changed there.")).foregroundStyle(.secondary).listRowBackground(Color.clear)
                }
                Group {
                    if let state = model.state { connected(state); uses(state) }
                    if let devices = model.devices { permissions(devices) }
                    if let ai = model.ai { control(ai) }
                    if let state = model.state { limits(state) }
                }
                .listRowBackground(Color.card)
            }
            .disabled(model.saving)
            .scrollContentBackground(.hidden)
            .readableWidth()
            .navigationTitle(computer.name)
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .confirmationAction) { Button("Done", action: close) } }
            .alert(words("Allowed page addresses"), isPresented: $asking) {
                TextField(words("Allowed page addresses"), text: $origins, prompt: Text(verbatim: "https://laptop.example.ts.net:7443"))
                    .keyboardType(.URL).autocorrectionDisabled().textInputAutocapitalization(.never)
                Button(words("Save")) { set("agentsOrigins", Self.origins(origins)) }
                Button(words("Cancel"), role: .cancel) {}
            }
            .alert(model.failed ?? "", isPresented: Binding(get: { model.failed != nil }, set: { if !$0 { model.failed = nil } })) {
                Button(words("Close"), role: .cancel) {}
            }
        }
        .task(id: scenePhase != .background) { if scenePhase != .background { await model.watch() } }
    }

    private func set(_ key: String, _ value: Any) { model.save("/api/settings", [key: value]) }

    /// Addresses as the computer compares them.
    static func origins(_ text: String) -> String {
        text.lowercased().split(whereSeparator: \.isWhitespace).map { $0.hasSuffix("/") ? String($0.dropLast()) : String($0) }.joined(separator: " ")
    }

    private static func lasting(_ seconds: Int) -> String { words("%d min %d s", seconds / 60, seconds % 60) }
    fileprivate static func time(_ seconds: Double) -> String { Date(timeIntervalSince1970: seconds).formatted(date: .abbreviated, time: .shortened) }

    private func pick<Value: Hashable>(_ name: String, _ now: Value, _ values: [(String, Value)], _ done: @escaping (Value) -> Void) -> some View {
        Picker(words(name), selection: Binding(get: { now }, set: { if $0 != now { done($0) } })) {
            ForEach(values, id: \.1) { Text($0.0).tag($0.1) }
        }
        .pickerStyle(.menu)
    }

    private func row(_ title: String, _ note: String, _ action: String, _ run: @escaping () -> Void) -> some View {
        HStack {
            VStack(alignment: .leading, spacing: 2) {
                Text(title)
                Text(note).font(.footnote).foregroundStyle(.secondary)
            }
            Spacer()
            Button(words(action), role: .destructive, action: run).buttonStyle(.borderless)
        }
    }

    private func connected(_ state: HostState) -> some View {
        Section {
            ForEach(state.sessions ?? []) { one in row(one.address, Self.lasting(one.seconds), "Disconnect") { set("kick", one.id) } }
            if (state.sessions ?? []).isEmpty { Text(words("No device is connected.")).foregroundStyle(.secondary) }
            pick("Devices at once", state.maxViewers, Self.with(state.maxViewers, Array(1...8)).map { ("\($0)", $0) }) { set("maxViewers", $0) }
            if let after = state.kickAfter {
                pick("Disconnect a silent device after", after, Self.with(after, [10, 20, 30]).map { ("\($0) s", $0) }) { set("kickAfter", $0) }
            }
        } header: { Text(words("Connected devices")) } footer: { Text(words("A new device past the limit disconnects the oldest one.")) }
    }

    /// The value in use shows also when it is none of the usual ones.
    private static func with(_ now: Int, _ usual: [Int]) -> [Int] { Set(usual + [now]).sorted() }

    private func uses(_ state: HostState) -> some View {
        Section(words("Connected devices may use")) {
            ForEach(Self.switches, id: \.key) { one in
                if let on = state[keyPath: one.value] {
                    Toggle(isOn: Binding(get: { on }, set: { set(one.key, $0) })) {
                        Text(words(one.name))
                        Text(words(one.note))
                    }
                }
            }
        }
    }

    private func permissions(_ devices: HostDevices) -> some View {
        Section {
            ForEach(devices.devices) { device in
                NavigationLink { DevicePermissions(model: model, address: device.address) } label: {
                    LabeledContent(device.title) { if let off = device.off, !off.isEmpty { Text(words("%d off", off.count)) } }
                }
            }
            if devices.devices.isEmpty { Text(words("No device has connected yet.")).foregroundStyle(.secondary) }
        } header: { Text(words("Permissions per device")) } footer: { Text(words("What each device that has connected may use. Changes apply at once.")) }
    }

    /// Nil for a permission this app has no name for.
    fileprivate static func name(_ permission: String) -> String? {
        permission == "agents" ? nil : switches.first { $0.key == permission }.map { words($0.name) }
    }

    private static let states = ["waiting": "Waiting to be allowed", "yielding": "Paused while a person uses the computer", "paused": "Paused"]

    private func control(_ ai: HostAI) -> some View {
        Section {
            pick("AI control", ai.mode, [(words("Off"), "off"), (words("Ask"), "ask"), (words("On"), "on")]) { model.save("/api/ai", ["mode": $0]) }
            if let session = ai.session {
                let note = words(Self.states[session.state ?? ""] ?? "Active") + ", " + Self.lasting(session.seconds ?? 0)
                row("\(session.name ?? "") (\(session.address ?? ""))", session.text.flatMap { $0.isEmpty ? nil : note + "\n" + $0 } ?? note, "Stop") {
                    model.save("/api/ai", ["do": "stop"])
                }
            } else {
                Text(words("No AI is using this computer.")).foregroundStyle(.secondary)
            }
            NavigationLink(words("Activity")) { AILog(model: model) }
        } header: { Text(words("AI control")) } footer: { Text(words("Lets an AI see and use this computer.")) }
    }

    @ViewBuilder private func limits(_ state: HostState) -> some View {
        Section {
            limit("Frame rate", "maxFps", state.maxFps, "fps", [30, 60, 90, 120])
            limit("Bandwidth", "maxBitrateMbps", state.maxBitrateMbps, "Mbps", [5, 10, 20, 30, 40, 50])
        } header: { Text(words("Picture limits")) } footer: {
            Text(words("The most a device can ask for. Applies the next time a device connects or changes its quality."))
        }
        if let now = state.agentsOrigins {
            Section {
                Button {
                    origins = now
                    asking = true
                } label: { LabeledContent(words("Allowed page addresses")) { Text(now.isEmpty ? words("Nobody") : now).lineLimit(2) } }
            } header: { Text(words("AI agents on other computers")) } footer: {
                Text(words("Addresses of TailRemote pages that may read, start and type into agents here, separated by spaces."))
            }
        }
    }

    @ViewBuilder private func limit(_ name: String, _ key: String, _ now: Int?, _ unit: String, _ values: [Int]) -> some View {
        if let now { pick(name, now, Self.with(now, [0] + values).map { ($0 == 0 ? words("No limit") : "\($0) \(unit)", $0) }) { set(key, $0) } }
    }
}

private struct DevicePermissions: View {
    @ObservedObject var model: HostModel
    let address: String

    var body: some View {
        List {
            if let all = model.devices, let device = all.devices.first(where: { $0.address == address }) {
                let off = device.off ?? []
                Section {
                    ForEach(all.can.filter { HostSettings.name($0) != nil }, id: \.self) { permission in
                        Toggle(HostSettings.name(permission) ?? "", isOn: Binding(get: { !off.contains(permission) }, set: { on in
                            model.save("/api/devices", ["address": address, "off": on ? off.filter { $0 != permission } : off + [permission]])
                        }))
                    }
                } footer: { Text(address + "\n" + words("Last seen %@", HostSettings.time(device.seen ?? 0))) }
                .listRowBackground(Color.card)
            }
        }
        .disabled(model.saving)
        .scrollContentBackground(.hidden)
        .readableWidth()
        .navigationTitle(model.devices?.devices.first { $0.address == address }?.title ?? address)
        .navigationBarTitleDisplayMode(.inline)
    }
}

private struct AILog: View {
    @ObservedObject var model: HostModel

    var body: some View {
        let log = Array((model.ai?.log ?? []).reversed().enumerated())
        List {
            ForEach(log, id: \.offset) { _, one in
                VStack(alignment: .leading, spacing: 2) {
                    Text(one.text.flatMap { $0.isEmpty ? nil : $0 } ?? one.event ?? "")
                    Text("\(HostSettings.time(one.time)), \(one.name ?? "") (\(one.address ?? "")), \(one.event ?? "")").font(.footnote).foregroundStyle(.secondary)
                }
            }
            .listRowBackground(Color.card)
            if log.isEmpty { Text(words("Nothing yet.")).foregroundStyle(.secondary).listRowBackground(Color.clear) }
        }
        .scrollContentBackground(.hidden)
        .readableWidth()
        .navigationTitle(words("Activity"))
        .navigationBarTitleDisplayMode(.inline)
    }
}
