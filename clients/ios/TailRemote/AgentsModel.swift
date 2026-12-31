import SwiftUI
import UIKit

/// The conversations on one computer. It stays in memory with its open conversation when the screen closes.
@MainActor
final class AgentsList: ObservableObject {
    private static var kept: [String: AgentsList] = [:]
    static func of(_ computer: Computer) -> AgentsList {
        if let known = kept[computer.id] { return known }
        let new = AgentsList(computer)
        kept[computer.id] = new
        return new
    }

    let host: AgentsHost
    let computer: Computer
    @Published private(set) var sessions: [AgentSession] = []
    @Published private(set) var programs: [AgentProgram] = []
    @Published private(set) var problem: String?
    @Published private(set) var loaded = false
    @Published private(set) var off = false
    @Published var selection: String?
    @Published var filter = ""
    /// A new conversation is not in the list until the agent saves it.
    private var started: AgentSession?
    private var chats: [String: AgentChat] = [:]

    init(_ computer: Computer) {
        self.computer = computer
        host = AgentsHost(computer)
    }

    var profiles: [AgentProfile] { programs.first { $0.id == "claude" }?.profiles ?? [] }
    var installed: [AgentProgram] { programs.filter { $0.installed && AgentRules.names[$0.id] != nil } }
    /// Folders that were used before, newest first.
    var folders: [String] {
        var seen: Set<String> = []
        return sessions.sorted { $0.updated > $1.updated }.map(\.cwd).filter { seen.insert($0).inserted }
    }

    func session(_ id: String) -> AgentSession? {
        sessions.first { $0.id == id } ?? (started?.id == id ? started : nil)
    }
    func isNew(_ id: String) -> Bool { started?.id == id && !sessions.contains { $0.id == id } }

    func chat(_ id: String) -> AgentChat {
        if let known = chats[id] { return known }
        let new = AgentChat(self, id)
        chats[id] = new
        return new
    }

    func run() async {
        host.again()
        while !Task.isCancelled {
            await refresh()
            try? await Task.sleep(nanoseconds: 3_000_000_000)
        }
    }

    func refresh() async {
        struct Programs: Decodable { let agents: [AgentProgram] }
        struct Sessions: Decodable { let sessions: [AgentSession] }
        do {
            async let programs: Programs = host.get("/api/agents")
            async let sessions: Sessions = host.get("/api/agents/sessions")
            let (new, list) = (try await programs.agents, AgentRules.clean(try await sessions.sessions))
            if new != self.programs { self.programs = new }
            if list != self.sessions { self.sessions = list }
            problem = nil
            off = false
        } catch {
            if Task.isCancelled || (error as? URLError)?.code == .cancelled { return }
            problem = error.localizedDescription
            off = (error as? HostProblem)?.status == 403 && problem?.hasPrefix("Turned off") == true
            if off { sessions = [] }
        }
        loaded = true
    }

    func turnOn() async throws {
        try await host.post("/api/settings", ["agents": true])
        await refresh()
    }

    /// Changes what is shown until the next answer of the computer.
    func mark(_ id: String, _ change: (inout AgentSession) -> Void) {
        if let i = sessions.firstIndex(where: { $0.id == id }) {
            var session = sessions[i]
            change(&session)
            if session != sessions[i] { sessions[i] = session }
        } else if var session = started, session.id == id {
            change(&session)
            started = session
        }
    }

    func start(_ agent: String, profile: String, folder: String) async throws {
        struct Reply: Decodable { let id: String }
        let reply: Reply = try host.decode(await host.post("/api/agents/sessions", ["agent": agent, "profile": profile, "cwd": folder]))
        guard UUID(uuidString: reply.id) != nil else { throw HostProblem(status: 200, text: AIWatch.localized("The computer sent a bad session id.")) }
        started = AgentSession(id: reply.id, agent: agent, title: AIWatch.localized("New conversation"), cwd: folder, status: "idle", terminal: true)
        // It may ask something first, such as whether the folder can be trusted.
        chat(reply.id).showsTerminal = agent == "claude"
        selection = reply.id
    }

    /// The folder of a saved conversation belongs to every profile; the first one can resume it.
    func resume(_ session: AgentSession) async throws {
        try await host.post("/api/agents/sessions", ["profile": profiles.first?.dir ?? "", "id": session.id, "cwd": session.cwd])
        // Until the next look at the list, so that a second tap cannot start it again.
        mark(session.id) { $0.terminal = true; $0.status = "idle" }
        chat(session.id).showsTerminal = true
    }

    /// rename, show, stop or delete.
    func change(_ session: AgentSession, _ action: String, _ body: [String: Any] = [:]) async throws {
        try await host.post("/api/agents/sessions/\(session.id)/\(action)", body)
        if action == "stop" || action == "delete" {
            if started?.id == session.id { started = nil }
            if selection == session.id { selection = nil }
            chats[session.id] = nil
        }
        await refresh()
    }
}

/// A file for the next message.
struct Attachment: Identifiable {
    let id = UUID()
    let name: String
    let file: URL
    var picture: UIImage?
    /// Where the computer saved it.
    var path: String?

    /// A copy in a folder of its own, because the source may go away.
    init(name: String, data: Data) throws {
        self.name = name
        file = try Self.place(name)
        try data.write(to: file)
        picture = UIImage(data: data)?.preparingThumbnail(of: CGSize(width: 96, height: 96))
    }

    init(copying source: URL) throws {
        name = source.lastPathComponent
        file = try Self.place(name)
        let open = source.startAccessingSecurityScopedResource()
        defer { if open { source.stopAccessingSecurityScopedResource() } }
        try FileManager.default.copyItem(at: source, to: file)
        picture = UIImage(contentsOfFile: file.path)?.preparingThumbnail(of: CGSize(width: 96, height: 96))
    }

    /// Agents read these picture types; an iPhone's own HEIC is not one of them.
    init(picture data: Data) throws {
        let kinds: [(start: [UInt8], ending: String)] = [([0x89, 0x50], "png"), ([0xFF, 0xD8], "jpg"), ([0x47, 0x49], "gif")]
        let known = kinds.first { data.starts(with: $0.start) }?.ending
        guard let fit = known == nil ? UIImage(data: data)?.jpegData(compressionQuality: 0.9) : data else { throw CocoaError(.fileReadCorruptFile) }
        try self.init(name: "photo-\(Int(Date().timeIntervalSince1970 * 1000)).\(known ?? "jpg")", data: fit)
    }

    private static func place(_ name: String) throws -> URL {
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        return folder.appendingPathComponent(name)
    }

    func remove() { try? FileManager.default.removeItem(at: file.deletingLastPathComponent()) }
}

/// One open conversation, or the one of a subagent of it.
@MainActor
final class AgentChat: ObservableObject {
    struct Sent: Equatable {
        let id = UUID()
        let text: String
        let after: Date
        var at: Date?
        let command: Bool
    }

    let id: String
    let subagent: Subagent?
    unowned let list: AgentsList
    var host: AgentsHost { list.host }
    var session: AgentSession? { list.session(id) }
    private var path: String { "/api/agents/sessions/\(id)" }
    private var who: [String: String] { subagent.map { ["agent": $0.id] } ?? [:] }

    @Published private(set) var rows: [ChatRow] = []
    @Published private(set) var state: String?
    @Published private(set) var older = false
    @Published private(set) var loading = false
    /// Texts that wait in the agent's own list, and own messages until they are in the conversation.
    @Published private(set) var waiting: [String] = []
    @Published private(set) var since: Date?
    @Published private(set) var retry: AgentMessage?
    /// What the agent's screen says.
    @Published private(set) var work: AgentScreen?
    @Published private(set) var agents: [Subagent] = []
    /// The running emulators, while the agent works with one.
    @Published private(set) var devices: [AgentDevice] = []
    private var usesEmulator = false
    @Published private(set) var model: String?
    @Published private(set) var effort: String?
    @Published private(set) var context: Int?
    @Published private(set) var window: Int?
    @Published var showsTerminal = false
    @Published var draft = ""
    @Published var files: [Attachment] = []
    @Published var note: String?
    @Published private(set) var sending = false

    private var messages: [AgentMessage] = []
    private var before = 0
    private var chain = ""
    private var size = 0
    private var queued: [String] = []
    private var sent: [Sent] = []
    private var rested = 0.0
    private var lookedAt = Date.distantPast
    private var grewAt = Date.distantPast
    private var agentsAt = Date.distantPast
    private var offer: Task<AgentOffer, Error>?

    init(_ list: AgentsList, _ id: String, subagent: Subagent? = nil) {
        self.list = list
        self.id = id
        self.subagent = subagent
    }

    var status: String { session?.status ?? "closed" }
    var busy: Bool { status == "busy" && subagent == nil }
    var own: [ChatRow] { rows.filter { $0.message.role == "user" && !($0.message.text ?? "").isEmpty } }
    var percent: Int? {
        guard let context = context ?? subagent?.context ?? session?.context, let most = window ?? subagent?.window ?? session?.window,
              context > 0, most > 0 else { return nil }
        return Int(min(100, 100 * Double(context) / Double(most)).rounded())
    }

    // MARK: Following

    /// Follows the conversation while it is on the screen: twice a second while its agent runs.
    func run() async {
        guard (session?.agent ?? "claude") == "claude" else { return }
        while !Task.isCancelled {
            if size == 0 && messages.isEmpty { await load(first: true) } else { await follow() }
            if subagent == nil {
                if Date().timeIntervalSince(agentsAt) >= 3 { await findAgents(); await findDevices() }
                await look()
            }
            drawWaiting()
            try? await Task.sleep(nanoseconds: size == 0 || status == "closed" ? 3_000_000_000 : 500_000_000)
        }
    }

    /// Loads a file of the computer, or a picture that a tool gave the agent. Nil when it is larger than the limit.
    func file(_ item: PreviewItem, limit: Int64) async throws -> Data? {
        switch item {
        case .file(let path): return try await list.host.file(path, limit: limit)
        case .picture(let picture): return try await list.host.bytes(path + "/picture", who.merging(["at": "\(picture.at)", "n": "\(picture.n)"]) { $1 })
        }
    }

    func loadOlder() async { await load(first: false) }

    private func load(first: Bool) async {
        guard !loading, first || before > 0 else { return }
        loading = true
        defer { loading = false }
        do {
            var first = first
            var found: [AgentMessage] = [], seen = size
            // Long stretches of tool output hold no messages, so look a few pages further.
            for _ in 0..<25 where found.count < 10 && (first || before > 0) {
                var query = who.merging(["before": "\(first ? 0 : before)"]) { $1 }
                if !first && !chain.isEmpty { query["chain"] = chain }
                let page: MessagePage = try await host.get(path + "/messages", query)
                if Task.isCancelled { return }
                if first { seen = page.size ?? 0; learn(page) }
                chain = page.chain ?? ""
                found += page.messages ?? []
                before = page.before ?? 0
                first = false
            }
            add(found)
            size = seen
            older = before > 0
            state = rows.isEmpty ? AIWatch.localized("No messages yet") : nil
        } catch {
            if Self.cancelled(error) { return }
            // The agent saves a new conversation with its first message.
            state = list.isNew(id) ? AIWatch.localized("No messages yet") : error.localizedDescription
        }
    }

    private func follow() async {
        guard let page: MessagePage = try? await host.get(path + "/messages", who.merging(["before": "0", "seen": "\(size)"]) { $1 }),
              !Task.isCancelled else { return }
        if subagent == nil, let status = page.status { list.mark(id) { $0.status = status } }
        if let new = page.messages {
            size = page.size ?? 0
            learn(page)
            // More was written meanwhile than one page holds: start again from it instead of leaving a gap.
            if let last = messages.last?.at, let start = page.before, start > last, !new.isEmpty {
                messages = []
                before = start
                chain = page.chain ?? ""
                older = true
            }
            // Messages that the newest page leaves out were taken back by a rewind.
            if page.chain != nil, let first = new.first?.at {
                let places = Set(new.compactMap(\.at))
                messages.removeAll { ($0.at ?? 0) >= first && !places.contains($0.at ?? 0) }
            }
            add(new)
            if !rows.isEmpty { state = nil }
        }
        await noticeRewind(page.rested ?? 0)
    }

    private func add(_ new: [AgentMessage]) {
        // A step comes again when its tool has given a picture.
        let places = Set(new.compactMap(\.at))
        messages = (messages.filter { !places.contains($0.at ?? -1) } + new).enumerated()
            .sorted { ($0.element.at ?? 0, $0.offset) < ($1.element.at ?? 0, $1.offset) }.map(\.element)
        draw()
    }

    private func draw() {
        let new = AgentRules.rows(AgentRules.tidy(messages))
        if new != rows { rows = new }
    }

    /// Takes over what the newest page says about the running turn.
    private func learn(_ page: MessagePage) {
        let clean = AgentRules.tidy(page.messages ?? [])
        let changed = AgentRules.changed(clean)
        model = changed.model ?? page.model
        effort = changed.effort ?? page.effort
        context = page.context
        window = page.window
        usesEmulator = page.emulator == true
        queued = page.queue ?? []
        since = AgentRules.turnStart(clean)
        retry = page.messages?.last.flatMap { $0.role == "retry" ? $0 : nil }
        grewAt = Date()
        let arrived = clean.filter { $0.role == "user" }
        sent.removeAll { item in
            arrived.contains {
                AgentRules.same(($0.text ?? "").trimmingCharacters(in: .whitespacesAndNewlines), item.text) && ($0.date ?? .distantPast) >= item.after
            }
        }
        drawWaiting()
    }

    private func isQueued(_ text: String) -> Bool {
        queued.contains { AgentRules.same($0.trimmingCharacters(in: .whitespacesAndNewlines), text) }
    }

    private func drawWaiting() {
        // What is neither in the conversation nor waiting was taken by something else, such as a command that leaves no trace.
        let lost = sent.filter { item in item.at.map { Date().timeIntervalSince($0) > 10 } ?? false && !isQueued(item.text) }
        if !lost.isEmpty {
            sent.removeAll { item in lost.contains { $0.id == item.id } }
            if status != "busy", status != "waiting", lost.contains(where: { !$0.command }) {
                note = AIWatch.localized("The agent did not confirm your message. Look at the terminal.")
            }
        }
        let texts = queued + sent.map(\.text).filter { !isQueued($0) }
        if texts != waiting { waiting = texts }
    }

    /// `at`: when the agent last did something without writing it down, such as a rewind in its terminal.
    private func noticeRewind(_ at: Double) async {
        guard at > 0, at != rested else { return }
        rested = at
        guard let screen: AgentScreen = try? await host.get(path + "/working"), !Task.isCancelled,
              let place = AgentRules.rewound(screen, rows) else { return }
        drop(from: place)
    }

    private func drop(from place: Int) {
        messages.removeAll { ($0.at ?? 0) >= place }
        draw()
    }

    private func findAgents() async {
        struct Reply: Decodable { let agents: [Subagent] }
        agentsAt = Date()
        var found: [Subagent] = []
        if status != "closed" {
            guard let reply: Reply = try? await host.get(path + "/agents") else { return }
            found = reply.agents.filter { $0.id.range(of: #"^[\w-]{1,64}$"#, options: .regularExpression) != nil }.sorted { $0.id < $1.id }
        }
        if found != agents { agents = found }
    }

    private func findDevices() async {
        struct Reply: Decodable { let devices: [AgentDevice] }
        var found: [AgentDevice] = []
        if usesEmulator && status != "closed" {
            guard let reply: Reply = try? await host.get("/api/agents/devices") else { return }
            found = reply.devices
        }
        if found != devices { devices = found }
    }

    /// Reads the agent's words, and its question, from its screen.
    private func look() async {
        guard status == "busy" || status == "waiting" else {
            if work != nil { work = nil }
            return
        }
        // Reading the screen of another window costs that agent a little, so not while the conversation shows progress.
        if Date().timeIntervalSince(lookedAt) < 3 { return }
        if status == "busy", session?.elsewhere == true, Date().timeIntervalSince(grewAt) < 5 { return }
        lookedAt = Date()
        guard var screen: AgentScreen = try? await host.get(path + "/working"), !Task.isCancelled else { return }
        if status != "waiting" { screen.choices = [] }
        if screen != work { work = screen }
    }

    // MARK: Acting

    func tools(_ at: [Int]) async throws -> [(name: String, text: String, cut: Bool)] {
        struct Reply: Decodable {
            struct Tool: Decodable { let name: String, text: String, cut: Bool? }
            let tools: [Tool]
        }
        var found: [(String, String, Bool)] = []
        for start in stride(from: 0, to: at.count, by: 50) {
            let part = at[start..<min(start + 50, at.count)].map(String.init).joined(separator: ",")
            let reply: Reply = try await host.get(path + "/tools", who.merging(["at": part]) { $1 })
            found += reply.tools.map { ($0.name, $0.text, $0.cut ?? false) }
        }
        return found
    }

    @Published private(set) var answering = false

    /// Claude Code's own keys for this: it leaves what it does and reads the waiting messages.
    func sendNow() async { await noting { try await self.input("\u{18}\u{13}") } }

    func input(_ text: String) async throws { try await host.post(path + "/terminal", ["input": text]) }

    func answer(_ choice: AgentChoice) async {
        guard !answering else { return }
        answering = true
        defer { answering = false }
        let asked = work
        await noting {
            // The question may have changed since: a digit must not answer another one.
            let now: AgentScreen = try await self.host.get(self.path + "/working")
            if now.question == asked?.question, now.choices == asked?.choices { try await self.input(choice.key) }
            self.lookedAt = .distantPast
        }
    }

    private func noting(_ run: () async throws -> Void) async {
        note = nil
        do { try await run() } catch { if !Self.cancelled(error) { note = error.localizedDescription } }
    }

    /// Sends a message or a command, which waits on the screen until it is in the conversation.
    func deliver(_ text: String) async throws {
        let words = text.trimmingCharacters(in: .whitespacesAndNewlines)
        let command = AgentRules.isCommand(text)
        // The computer's clock differs a little.
        let mine = Sent(text: words, after: Date().addingTimeInterval(-60), command: command)
        sent.append(mine)
        drawWaiting()
        do {
            // The computer types one thing after the other, which can take longer than a usual request.
            try await host.post(path + (command ? "/command" : "/message"), ["text": command ? words : text], wait: 60)
            if let i = sent.firstIndex(where: { $0.id == mine.id }) { sent[i].at = Date() }
        } catch {
            sent.removeAll { $0.id == mine.id }
            drawWaiting()
            throw error
        }
    }

    /// Sends what is in the message box.
    func send() async {
        let typed = draft
        guard !sending, !files.isEmpty || !typed.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else { return }
        sending = true
        note = nil
        defer { sending = false }
        do {
            let ids = files.map(\.id)
            var paths: [String] = []
            for (i, file) in files.enumerated() {
                if file.path == nil { note = ids.count > 1 ? String(format: AIWatch.localized("Sending file %d of %d"), i + 1, ids.count) : AIWatch.localized("Sending the file") }
                var path = file.path
                if path == nil { path = try await host.upload(self.path + "/file", name: file.name, file: file.file) }
                if let place = files.firstIndex(where: { $0.id == file.id }) { files[place].path = path }
                paths.append(path ?? "")
            }
            note = nil
            // It moves to the chat at once and comes back when it could not be sent.
            if draft == typed { draft = "" }
            do { try await deliver(AgentRules.withFiles(typed, paths)) } catch {
                draft = [typed, draft].filter { !$0.isEmpty }.joined(separator: "\n")
                throw error
            }
            for file in files where ids.contains(file.id) { remove(file) }
        } catch {
            note = error.localizedDescription
        }
    }

    func attach(_ make: () throws -> Attachment) {
        do { files.append(try make()) } catch { note = error.localizedDescription }
    }

    func remove(_ file: Attachment) {
        file.remove()
        files.removeAll { $0.id == file.id }
    }

    func paste() {
        let board = UIPasteboard.general
        note = nil
        if let text = board.string, !text.isEmpty { draft += text }
        else if let data = board.image?.pngData() { attach { try Attachment(picture: data) } }
        else { note = AIWatch.localized("The clipboard is empty or cannot be read.") }
    }

    /// What the agent of this conversation offers. Asking takes about a second, so the reply is kept until something changes.
    func offers() async throws -> AgentOffer {
        let task = offer ?? Task { try await host.get(path + "/choices", wait: 60) }
        offer = task
        do { return try await task.value } catch {
            offer = nil
            throw error
        }
    }
    func forgetOffers() { offer = nil }

    func setPlugin(_ plugin: AgentOffer.Plugin) async throws {
        try await host.post(path + "/plugin", ["plugin": plugin.id, "scope": plugin.scope, "on": !plugin.on], wait: 60)
        forgetOffers()
    }

    func switchProfile(_ dir: String) async throws {
        if agents.contains(where: { $0.finished != true }) {
            throw HostProblem(status: 409, text: AIWatch.localized("Subagents are still running. Wait until they are done."))
        }
        try await host.post(path + "/profile", ["profile": dir], wait: 60)
        forgetOffers()
    }

    /// The ways the agent offers to go back to before this message.
    func rewindWays(_ row: ChatRow) async throws -> [String] {
        struct Reply: Decodable { let choices: [String] }
        let reply: Reply = try host.decode(await host.post(path + "/rewind", target(row), wait: 30))
        return reply.choices
    }

    func rewind(_ row: ChatRow, _ way: String) async throws {
        try await host.post(path + "/rewind", target(row).merging(["choice": way]) { $1 }, wait: 30)
        guard way.contains("conversation"), let place = row.message.at else { return }
        drop(from: place)
        draft = row.message.text ?? ""
    }

    /// Claude Code lists messages by how they start, so the computer needs the newer ones to count those that look the same.
    private func target(_ row: ChatRow) -> [String: Any] {
        let newer = own.filter { $0.message.command != true && ($0.message.at ?? 0) > (row.message.at ?? 0) }
        return ["text": row.message.text ?? "", "newer": newer.suffix(1000).map { String(($0.message.text ?? "").prefix(1000)) }]
    }

    static func cancelled(_ error: Error) -> Bool { error is CancellationError || (error as? URLError)?.code == .cancelled }
}
