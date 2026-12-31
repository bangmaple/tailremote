import SwiftUI

/// Model, effort, MCP servers, plugins, skills, settings and profile of the running agent.
struct AgentSettings: View {
    @ObservedObject var chat: AgentChat
    @Environment(\.dismiss) private var dismiss
    @State private var offer: AgentOffer?
    @State private var problem: String?
    @State private var working = false
    @State private var setting: String?
    @State private var value = ""
    @State private var profile: AgentProfile?

    private var model: String? { chat.model ?? chat.session?.model }
    private var effort: String? { chat.effort ?? chat.session?.effort }
    private var profiles: [AgentProfile] { chat.list.profiles }

    var body: some View {
        NavigationStack {
            List {
                if let used = chat.context ?? chat.session?.context, let most = chat.window ?? chat.session?.window, let percent = chat.percent {
                    LabeledContent(words("Context"), value: words("%@ of %@ (%d%%)", AgentRules.tokens(used), AgentRules.tokens(most), percent))
                }
                if let problem { Text(problem).font(.footnote).foregroundStyle(.red) }
                if let offer { rows(offer) } else if problem == nil { ProgressView().frame(maxWidth: .infinity) }
                Section { ScaleSetting() }
            }
            .disabled(working)
            .overlay { if working { ProgressView().controlSize(.large) } }
            .navigationTitle(words("Agent settings"))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button(words("Close")) { dismiss() } } }
            .alert(setting ?? "", isPresented: Binding(get: { setting != nil }, set: { if !$0 { setting = nil } }), presenting: setting) { name in
                TextField(words("Value"), text: $value).autocorrectionDisabled().textInputAutocapitalization(.never)
                Button(words("Save")) { send("/config \(name)=\(value)") }
                Button(words("Cancel"), role: .cancel) {}
            }
            .alert(words("Go on with the profile %@?", profile?.name ?? ""), isPresented: Binding(get: { profile != nil }, set: { if !$0 { profile = nil } }), presenting: profile) { profile in
                Button(words("Switch")) { act { try await chat.switchProfile(profile.dir) } }
                Button(words("Cancel"), role: .cancel) {}
            } message: { _ in Text(words("Claude Code ends and starts again with this conversation. Options it was started with are not kept.")) }
        }
        .presentationDetents([.medium, .large])
        .task { do { offer = try await chat.offers() } catch { problem = error.localizedDescription } }
    }

    /// The change shows in the conversation, so the sheet makes room for it.
    private func act(_ run: @escaping () async throws -> Void) {
        working = true
        problem = nil
        Task {
            defer { working = false }
            do { try await run(); chat.forgetOffers(); dismiss() } catch { problem = error.localizedDescription }
        }
    }
    private func send(_ command: String) { act { try await chat.deliver(command) } }

    private func choice(_ label: String, note: String? = nil, chosen: Bool = false, _ run: @escaping () -> Void) -> some View {
        Button(action: run) {
            HStack {
                VStack(alignment: .leading, spacing: 2) {
                    Text(label).foregroundStyle(Color.ink)
                    if let note, !note.isEmpty { Text(note).font(.footnote).foregroundStyle(.secondary).lineLimit(3) }
                }
                Spacer()
                if chosen { Image(systemName: "checkmark") }
            }
        }
    }
    private func on(_ list: [Bool]) -> String { words("%d of %d on", list.filter { $0 }.count, list.count) }

    private func page(_ title: String, _ icon: String, _ value: String?, @ViewBuilder _ content: @escaping () -> some View) -> some View {
        NavigationLink {
            List { if let problem { Text(problem).font(.footnote).foregroundStyle(.red) }; content() }
                .disabled(working).navigationTitle(words(title)).navigationBarTitleDisplayMode(.inline)
        } label: { LabeledContent { Text(value ?? "").lineLimit(1) } label: { Label(words(title), systemImage: icon) } }
    }

    @ViewBuilder private func rows(_ offer: AgentOffer) -> some View {
        let known = offer.models.first { $0.name == model || (model?.lowercased().hasPrefix($0.value) ?? false) }
            ?? offer.models.first { $0.efforts?.isEmpty == false }
        Section {
            page("Model", "sparkle", model) {
                Section {
                    ForEach(offer.models, id: \.value) { item in
                        choice(item.name, note: item.text, chosen: item.name == model) { send("/model \(item.value)") }
                    }
                } footer: { Text(words("New conversations start with it too.")) }
            }
            page("Effort", "gauge.with.dots.needle.50percent", effort) {
                Section {
                    ForEach((known?.efforts ?? []) + ["auto"], id: \.self) { item in choice(item, chosen: item == effort) { send("/effort \(item)") } }
                } footer: { Text(words("New conversations start with it too.")) }
            }
        }
        Section {
            page("MCP servers", "server.rack", on(offer.mcp.map(\.on))) {
                ForEach(offer.mcp, id: \.name) { server in
                    Menu {
                        Button(words(server.on ? "Turn off" : "Turn on")) { send("/mcp \(server.on ? "disable" : "enable") \(server.name)") }
                        if server.on { Button(words("Connect again")) { send("/mcp reconnect \(server.name)") } }
                    } label: { LabeledContent(server.name, value: words(server.on ? "On" : "Off")).foregroundStyle(Color.ink) }
                }
            }
            page("Plugins", "powerplug", on(offer.plugins.map(\.on))) {
                ForEach(offer.plugins, id: \.key) { plugin in
                    Toggle(isOn: Binding(get: { plugin.on }, set: { _ in change(plugin) })) {
                        Text(plugin.id)
                        Text(plugin.scope).font(.footnote).foregroundStyle(.secondary)
                    }
                }
            }
            page("Skills", "book.closed", nil) {
                choice(words("Turn skills on or off"), note: words("Opens the list in the terminal")) {
                    act { try await chat.deliver("/skills"); chat.showsTerminal = true }
                }
                ForEach(offer.commands.filter { $0.builtin != true }, id: \.name) { skill in
                    choice("/\(skill.name)", note: skill.text) { chat.draft = "/\(skill.name) "; dismiss() }
                }
            }
        }
        Section {
            page("Settings", "gearshape", "/config") {
                ForEach(offer.config, id: \.key) { item in
                    if item.values.isEmpty { choice(item.key) { value = ""; setting = item.key } } else {
                        Menu {
                            ForEach(item.values, id: \.self) { value in Button(value) { send("/config \(item.key)=\(value)") } }
                        } label: {
                            VStack(alignment: .leading, spacing: 2) {
                                Text(item.key).foregroundStyle(Color.ink)
                                Text(item.values.joined(separator: ", ")).font(.footnote).foregroundStyle(.secondary).lineLimit(1)
                            }
                        }
                    }
                }
            }
            page("Profile", "person", profiles.first { $0.dir == offer.profile }?.name ?? offer.profile) {
                ForEach(profiles, id: \.dir) { item in
                    choice(item.name, chosen: item.dir == offer.profile) { if item.dir != offer.profile { profile = item } }
                }
            }
        }
    }

    private func change(_ plugin: AgentOffer.Plugin) {
        problem = nil
        working = true
        Task {
            defer { working = false }
            do {
                try await chat.setPlugin(plugin)
                if let i = offer?.plugins.firstIndex(where: { $0.key == plugin.key }) { offer?.plugins[i].on = !plugin.on }
            } catch { problem = error.localizedDescription }
        }
    }
}

private extension AgentOffer.Plugin { var key: String { "\(id) \(scope)" } }

/// The person's own messages, newest first.
struct EarlierMessages: View {
    @ObservedObject var chat: AgentChat
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            List {
                ForEach(chat.own.reversed()) { row in
                    NavigationLink {
                        List {
                            Section { Text(row.message.text ?? "").lineLimit(12) }
                            OwnMessageActions(chat: chat, row: row, after: { dismiss() })
                            if row.message.command != true {
                                NavigationLink { RewindChoices(chat: chat, row: row) { dismiss() } } label: {
                                    Label(words("Rewind to before this message"), systemImage: "arrow.uturn.backward")
                                }
                            }
                        }
                        .navigationTitle(words("Message")).navigationBarTitleDisplayMode(.inline)
                    } label: {
                        VStack(alignment: .leading, spacing: 2) {
                            Text(row.message.text ?? "").lineLimit(2)
                            if let date = row.message.date {
                                Text(date.formatted(.relative(presentation: .named))).font(.footnote).foregroundStyle(.secondary)
                            }
                        }
                    }
                }
                if chat.older {
                    Button(words(chat.loading ? "Loading" : "Load older")) { Task { await chat.loadOlder() } }.disabled(chat.loading)
                }
            }
            .overlay { if chat.own.isEmpty && !chat.older { Text(words("No messages yet")).foregroundStyle(.secondary) } }
            .navigationTitle(words("Earlier messages")).navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button(words("Close")) { dismiss() } } }
        }
        .presentationDetents([.medium, .large])
    }
}

/// The ways the agent itself offers for going back.
struct RewindChoices: View {
    @ObservedObject var chat: AgentChat
    let row: ChatRow
    let done: () -> Void
    @State private var ways: [String]?
    @State private var problem: String?
    @State private var working = false

    var body: some View {
        List {
            Section { Text(row.message.text ?? "").lineLimit(6).foregroundStyle(.secondary) }
            if let problem { Text(problem).font(.footnote).foregroundStyle(.red) }
            if let ways {
                ForEach(ways, id: \.self) { way in
                    Button(way) {
                        working = true
                        problem = nil
                        Task {
                            defer { working = false }
                            do { try await chat.rewind(row, way); done() } catch { problem = error.localizedDescription }
                        }
                    }
                }
            } else if problem == nil { ProgressView().frame(maxWidth: .infinity) }
        }
        .disabled(working)
        .navigationTitle(words("Rewind")).navigationBarTitleDisplayMode(.inline)
        .toolbar { ToolbarItem(placement: .confirmationAction) { Button(words("Close"), action: done) } }
        .task { do { ways = try await chat.rewindWays(row) } catch { problem = error.localizedDescription } }
    }
}

struct Subagents: View {
    @ObservedObject var chat: AgentChat
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            List(chat.agents) { agent in
                NavigationLink { SubagentChat(chat: AgentChat(chat.list, chat.id, subagent: agent)) } label: {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(agent.title.isEmpty ? agent.id : agent.title).lineLimit(2)
                        Text([words(agent.finished == true ? "Done" : "Working"), agent.model, agent.effort].compactMap { $0 }.filter { !$0.isEmpty }.joined(separator: ", "))
                            .font(.footnote).foregroundStyle(agent.finished == true ? Color.secondary : .agentBusy)
                    }
                }
            }
            .overlay { if chat.agents.isEmpty { Text(words("No subagents")).foregroundStyle(.secondary) } }
            .navigationTitle(words("Subagents")).navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button(words("Close")) { dismiss() } } }
        }
    }
}

private struct SubagentChat: View {
    @StateObject var chat: AgentChat
    @Environment(\.scenePhase) private var scenePhase
    init(chat: @autoclosure @escaping () -> AgentChat) { _chat = StateObject(wrappedValue: chat()) }
    var body: some View {
        Transcript(chat: chat, sheet: .constant(nil))
            .background(Color.agentPage)
            .navigationTitle(chat.subagent?.title ?? "").navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .navigationBarTrailing) { if let percent = chat.percent { ContextRing(percent: percent) } } }
            .task(id: scenePhase == .background) { if scenePhase != .background { await chat.run() } }
    }
}
