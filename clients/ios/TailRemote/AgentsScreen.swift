import SwiftUI

/// The text in the app's language, with its values.
func words(_ key: String, _ values: CVarArg...) -> String {
    let text = AIWatch.localized(key)
    return values.isEmpty ? text : String(format: text, arguments: values)
}

extension Color {
    static let agentPage = themed(0xFFFFFF, 0x1A1A1A)
    static let agentSurface = themed(0xF2F2F1, 0x262626)
    static let agentRaised = themed(0xE8E8E6, 0x323232)
    static let agentBusy = themed(0x2563EB, 0x8AB4F8)
}

/// The agents of one computer: its conversations, and the open one.
struct AgentsScreen: View {
    @ObservedObject var list: AgentsList
    let close: () -> Void
    @Environment(\.scenePhase) private var scenePhase
    @State private var text = ""
    @State private var creating = false
    @State private var asked: AskedChange?
    @State private var problem: String?

    var body: some View {
        NavigationSplitView {
            sessions
                .navigationTitle(list.computer.name)
                .navigationBarTitleDisplayMode(.inline)
                .toolbar {
                    ToolbarItem(placement: .navigationBarLeading) {
                        Button(action: close) { Image(systemName: "chevron.down") }.accessibilityLabel(words("Close"))
                    }
                    ToolbarItem(placement: .navigationBarTrailing) {
                        Menu {
                            Picker(words("Show"), selection: $list.filter) {
                                Text(words("All")).tag("")
                                Text(words("Running")).tag("live")
                                Text(words("Closed")).tag("closed")
                            }
                        } label: {
                            Image(systemName: list.filter.isEmpty ? "line.3.horizontal.decrease.circle" : "line.3.horizontal.decrease.circle.fill")
                        }
                        .accessibilityLabel(words("Show"))
                    }
                    ToolbarItemGroup(placement: .bottomBar) {
                        Spacer()
                        Button { creating = true } label: { Image(systemName: "square.and.pencil") }
                            .accessibilityLabel(words("New conversation"))
                            .disabled(list.installed.isEmpty)
                    }
                }
        } detail: {
            // One stack for all: on a phone a new stack per conversation never appeared again, so its tasks did not start.
            NavigationStack {
                if let id = list.selection { ChatScreen(list: list, chat: list.chat(id)).id(id) } else {
                    Text(words("Choose a conversation")).foregroundStyle(.secondary)
                        .frame(maxWidth: .infinity, maxHeight: .infinity).background(Color.agentPage)
                }
            }
        }
        .navigationSplitViewStyle(.balanced)
        .background(Color.agentPage)
        .task(id: scenePhase == .background) { if scenePhase != .background { await list.run() } }
        .sheet(isPresented: $creating) { NewConversation(list: list) }
    }

    @ViewBuilder private var sessions: some View {
        let groups = AgentRules.groups(list.sessions, filter: list.filter, text: text)
        List(selection: $list.selection) {
            if let trouble = problem ?? list.problem, !list.off {
                Text(trouble).font(.footnote).foregroundStyle(.red).listRowBackground(Color.clear)
            }
            ForEach(groups, id: \.label) { group in
                Section {
                    ForEach(group.sessions) { session in
                        SessionRow(session: session).tag(session.id)
                            .listRowSeparator(.hidden)
                            .listRowBackground(list.selection == session.id ? Color.agentRaised : Color.agentPage)
                            .contextMenu { SessionActions(list: list, session: session, asked: $asked, problem: $problem) }
                            .swipeActions {
                                if session.running {
                                    if session.terminal { Button(words("Stop"), role: .destructive) { asked = .stop(session) } }
                                } else {
                                    Button(words("Delete"), role: .destructive) { asked = .delete(session) }
                                }
                            }
                    }
                } header: { Text(words(group.label)).font(.footnote).foregroundStyle(.secondary) }
            }
        }
        .listStyle(.plain)
        .scrollContentBackground(.hidden)
        .background(Color.agentPage)
        .searchable(text: $text, prompt: words("Search"))
        .overlay {
            if list.off { TurnedOff(list: list) }
            else if !list.loaded { ProgressView() }
            else if groups.isEmpty && list.problem == nil {
                Text(words(text.isEmpty && list.filter.isEmpty ? "No conversations yet" : "Nothing found")).foregroundStyle(.secondary)
            }
        }
        .refreshable { problem = nil; await list.refresh() }
        .changes($asked, list)
    }
}

private struct TurnedOff: View {
    let list: AgentsList
    @State private var problem: String?
    var body: some View {
        VStack(spacing: 12) {
            Text(words("Agents are turned off on this computer.")).multilineTextAlignment(.center)
            Text(words("Turned on, every device that can connect to this computer can read the agent conversations here, start new ones and type into them."))
                .font(.footnote).foregroundStyle(.secondary).multilineTextAlignment(.center)
            Button(words("Turn on")) {
                Task { do { try await list.turnOn() } catch { problem = error.localizedDescription } }
            }
            .buttonStyle(.borderedProminent)
            if let problem { Text(problem).font(.footnote).foregroundStyle(.red) }
        }
        .padding(32)
    }
}

private struct SessionRow: View {
    let session: AgentSession

    private var note: String {
        [session.agent == "claude" ? nil : AgentRules.names[session.agent], session.folder, session.model]
            .compactMap { $0 }.filter { !$0.isEmpty }.joined(separator: ", ")
    }
    private var state: String {
        switch session.status {
        case "busy": return words("Working")
        case "waiting": return words("Asking")
        case "closed":
            let date = min(Date(timeIntervalSince1970: session.updated), Date())
            return Date().timeIntervalSince(date) < 60 ? words("Now") : date.formatted(.relative(presentation: .numeric, unitsStyle: .narrow))
        default: return words("Waiting")
        }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            HStack(alignment: .firstTextBaseline, spacing: 8) {
                Text(session.title.isEmpty ? session.folder : session.title).lineLimit(1)
                Spacer(minLength: 0)
                Text(state).font(.footnote).foregroundStyle(StatusDot.colour(session.status)).lineLimit(1).fixedSize()
            }
            Text(note).font(.footnote).foregroundStyle(.secondary).lineLimit(1).truncationMode(.middle)
        }
        .padding(.vertical, 2)
        .accessibilityElement(children: .combine)
    }
}

struct StatusDot: View {
    let status: String
    static func colour(_ status: String) -> Color {
        status == "busy" ? .agentBusy : status == "waiting" ? .orange : .secondary
    }
    var body: some View { Circle().fill(Self.colour(status)).frame(width: 7, height: 7).accessibilityHidden(true) }
}

/// A change that asks first.
enum AskedChange {
    case rename(AgentSession), stop(AgentSession), delete(AgentSession)
}

/// What can be done with a conversation, for its row and for its own menu.
struct SessionActions: View {
    let list: AgentsList
    let session: AgentSession
    @Binding var asked: AskedChange?
    @Binding var problem: String?

    var body: some View {
        if session.agent == "claude" {
            Button { asked = .rename(session) } label: { Label(words("Rename"), systemImage: "pencil") }
        }
        if session.running && session.terminal {
            Button {
                Task { do { try await list.change(session, "show") } catch { problem = error.localizedDescription } }
            } label: { Label(words("Show on the computer"), systemImage: "display") }
            Button(role: .destructive) { asked = .stop(session) } label: { Label(words("Stop"), systemImage: "stop.circle") }
        }
        if !session.running {
            Button(role: .destructive) { asked = .delete(session) } label: { Label(words("Delete"), systemImage: "trash") }
        }
    }
}

private struct ChangeDialogs: ViewModifier {
    @Binding var asked: AskedChange?
    let list: AgentsList
    @State private var title = ""
    @State private var problem: String?

    private func shows(_ test: @escaping (AskedChange) -> Bool) -> Binding<Bool> {
        Binding(get: { asked.map(test) ?? false }, set: { if !$0 { asked = nil } })
    }
    private func run(_ session: AgentSession, _ action: String, _ body: [String: Any] = [:]) {
        Task { do { try await list.change(session, action, body) } catch { problem = error.localizedDescription } }
    }

    func body(content: Content) -> some View {
        content
            .alert(words("Rename"), isPresented: shows { if case .rename = $0 { return true } else { return false } }, presenting: asked) { asked in
                if case .rename(let session) = asked {
                    TextField(words("Name"), text: $title)
                    Button(words("Save")) { run(session, "rename", ["title": title.trimmingCharacters(in: .whitespacesAndNewlines)]) }
                    Button(words("Cancel"), role: .cancel) {}
                }
            }
            .alert(words("Stop this agent?"), isPresented: shows { if case .stop = $0 { return true } else { return false } }, presenting: asked) { asked in
                if case .stop(let session) = asked {
                    Button(words("Stop"), role: .destructive) { run(session, "stop") }
                    Button(words("Cancel"), role: .cancel) {}
                }
            } message: { _ in Text(words("What it is doing now ends. The conversation is kept.")) }
            .alert(words("Delete this conversation?"), isPresented: shows { if case .delete = $0 { return true } else { return false } }, presenting: asked) { asked in
                if case .delete(let session) = asked {
                    Button(words("Delete"), role: .destructive) { run(session, "delete") }
                    Button(words("Cancel"), role: .cancel) {}
                }
            } message: { _ in Text(words("It moves to the trash of the computer.")) }
            .alert(words("That did not work"), isPresented: Binding(get: { problem != nil }, set: { if !$0 { problem = nil } })) {
                Button("OK") {}
            } message: { Text(problem ?? "") }
            .onChange(of: isRenaming) { _ in if case .rename(let session) = asked { title = session.title } }
    }
    private var isRenaming: String? { if case .rename(let session) = asked { return session.id } else { return nil } }
}

extension View {
    func changes(_ asked: Binding<AskedChange?>, _ list: AgentsList) -> some View { modifier(ChangeDialogs(asked: asked, list: list)) }
}

private struct NewConversation: View {
    @ObservedObject var list: AgentsList
    @Environment(\.dismiss) private var dismiss
    @AppStorage("agentProgram") private var agent = "claude"
    @AppStorage("agentProfile") private var profile = ""
    @State private var folder = ""
    @State private var problem: String?
    @State private var starting = false

    private var program: String { list.installed.contains { $0.id == agent } ? agent : list.installed.first?.id ?? "" }
    private var dir: String { list.profiles.contains { $0.dir == profile } ? profile : list.profiles.first?.dir ?? "" }

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    Picker(words("Agent"), selection: Binding(get: { program }, set: { agent = $0 })) {
                        ForEach(list.installed, id: \.id) { Text(AgentRules.names[$0.id] ?? $0.id).tag($0.id) }
                    }
                    if program == "claude", list.profiles.count > 1 {
                        Picker(words("Profile"), selection: Binding(get: { dir }, set: { profile = $0 })) {
                            ForEach(list.profiles, id: \.dir) { Text($0.name).tag($0.dir) }
                        }
                    }
                }
                Section(words("Folder")) {
                    TextField(words("Folder"), text: $folder).autocorrectionDisabled().textInputAutocapitalization(.never)
                    ForEach(list.folders.prefix(8), id: \.self) { item in
                        Button { folder = item } label: {
                            HStack {
                                Text(item).lineLimit(1).truncationMode(.head).foregroundStyle(Color.ink)
                                Spacer()
                                if item == folder { Image(systemName: "checkmark") }
                            }
                        }
                    }
                }
                if let problem { Text(problem).font(.footnote).foregroundStyle(.red) }
            }
            .navigationTitle(words("New conversation"))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button(words("Cancel")) { dismiss() } }
                ToolbarItem(placement: .confirmationAction) {
                    if starting { ProgressView() } else {
                        Button(words("Start"), action: start).disabled(program.isEmpty || folder.trimmingCharacters(in: .whitespaces).isEmpty)
                    }
                }
            }
        }
        .onAppear { if folder.isEmpty { folder = list.folders.first ?? "" } }
    }

    private func start() {
        starting = true
        problem = nil
        Task {
            defer { starting = false }
            do {
                try await list.start(program, profile: program == "claude" ? dir : "", folder: folder.trimmingCharacters(in: .whitespaces))
                dismiss()
            } catch { problem = error.localizedDescription }
        }
    }
}
