import SwiftUI

/// One open conversation with its menus, or the terminal of its agent.
struct ChatScreen: View {
    enum Sheet: Identifiable {
        case settings, history, subagents, rewind(ChatRow)
        var id: String {
            switch self {
            case .settings: return "settings"
            case .history: return "history"
            case .subagents: return "subagents"
            case .rewind(let row): return "rewind \(row.id)"
            }
        }
    }

    @ObservedObject var list: AgentsList
    @ObservedObject var chat: AgentChat
    @State private var sheet: Sheet?
    @State private var asked: AskedChange?
    @State private var problem: String?
    @Environment(\.scenePhase) private var scenePhase

    private var session: AgentSession? { chat.session }
    private var isTerminal: Bool { (session?.agent ?? "claude") != "claude" || (chat.showsTerminal && session?.running == true) }

    var body: some View {
        Group {
            if isTerminal { TerminalScreen(chat: chat) } else {
                Transcript(chat: chat, sheet: $sheet)
                    .safeAreaInset(edge: .bottom, spacing: 0) {
                        if session?.running == true { Composer(chat: chat, sheet: $sheet) } else { resume }
                    }
                    .task(id: scenePhase == .background) { if scenePhase != .background { await chat.run() } }
            }
        }
        .background(Color.agentPage)
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            ToolbarItem(placement: .principal) {
                HStack(spacing: 6) {
                    StatusDot(status: chat.status)
                    Text(session?.title ?? "").font(.headline).lineLimit(1)
                }
            }
            ToolbarItemGroup(placement: .navigationBarTrailing) {
                if isTerminal, session?.agent == "claude" {
                    Button { chat.showsTerminal = false } label: { Image(systemName: "text.bubble") }.accessibilityLabel(words("Chat"))
                } else if let percent = chat.percent {
                    Button { sheet = .settings } label: { ContextRing(percent: percent) }
                        .accessibilityLabel(words("%d%% of the context is used", percent))
                }
                if let session {
                    Menu {
                        if session.running, !isTerminal {
                            Button { chat.showsTerminal = true } label: { Label(words("Terminal"), systemImage: "terminal") }
                        }
                        if !chat.agents.isEmpty {
                            Button { sheet = .subagents } label: { Label(words("Subagents (%d)", chat.agents.count), systemImage: "person.2") }
                        }
                        SessionActions(list: list, session: session, asked: $asked, problem: $problem)
                    } label: { Image(systemName: "ellipsis") }
                    .accessibilityLabel(words("More"))
                }
            }
        }
        .sheet(item: $sheet) { sheet in
            switch sheet {
            case .settings: AgentSettings(chat: chat)
            case .history: EarlierMessages(chat: chat)
            case .subagents: Subagents(chat: chat)
            case .rewind(let row): NavigationStack { RewindChoices(chat: chat, row: row) { self.sheet = nil } }.presentationDetents([.medium, .large])
            }
        }
        .changes($asked, list)
        .alert(words("That did not work"), isPresented: Binding(get: { problem != nil }, set: { if !$0 { problem = nil } })) {
            Button("OK") {}
        } message: { Text(problem ?? "") }
    }

    @State private var resuming = false

    private var resume: some View {
        Button {
            guard let session else { return }
            resuming = true
            Task {
                defer { resuming = false }
                do { try await list.resume(session) } catch { problem = error.localizedDescription }
            }
        } label: { Text(words("Resume")).fontWeight(.medium).frame(maxWidth: .infinity).padding(.vertical, 6) }
        .buttonStyle(.bordered).buttonBorderShape(.capsule).disabled(resuming)
        .padding(.horizontal, 16).padding(.vertical, 8)
        .background(Color.agentPage)
    }
}

struct ContextRing: View {
    let percent: Int
    var body: some View {
        ZStack {
            Circle().stroke(Color.agentRaised, lineWidth: 2.5)
            Circle().trim(from: 0, to: CGFloat(percent) / 100).stroke(percent < 80 ? Color.agentBusy : .orange, style: StrokeStyle(lineWidth: 2.5, lineCap: .round))
                .rotationEffect(.degrees(-90))
            Text("\(percent)").font(.system(size: 10, weight: .semibold)).foregroundStyle(Color.ink)
        }
        .frame(width: 26, height: 26)
    }
}

/// The messages, which stay at the newest one unless the person looks at older ones.
struct Transcript: View {
    @ObservedObject var chat: AgentChat
    @Binding var sheet: ChatScreen.Sheet?
    @State private var atEnd = true

    var body: some View {
        ScrollViewReader { reader in
            ScrollView {
                // Not lazy: previews change their height once loaded, and a lazy stack then placed its rows again without end.
                VStack(alignment: .leading, spacing: 14) {
                    if chat.older {
                        Button(words(chat.loading ? "Loading" : "Load older")) {
                            let top = chat.rows.first?.id
                            Task { await chat.loadOlder(); if let top { reader.scrollTo(top, anchor: .top) } }
                        }
                        .font(.footnote).disabled(chat.loading).frame(maxWidth: .infinity, minHeight: 44)
                    }
                    if chat.rows.isEmpty {
                        Group { if let state = chat.state { Text(state).foregroundStyle(.secondary) } else { ProgressView() } }
                            .frame(maxWidth: .infinity).padding(.top, 48)
                    }
                    ForEach(chat.rows) { row in RowView(row: row, chat: chat, sheet: $sheet).id(row.id) }
                    ForEach(chat.devices) { DeviceCard(host: chat.host, device: $0) }
                    WorkView(chat: chat, sheet: $sheet)
                    Color.clear.frame(height: 1).id("end").whenNear(within: 40) { atEnd = $0 }
                }
                .padding(.horizontal, 16).padding(.top, 12)
                .frame(maxWidth: 760).frame(maxWidth: .infinity)
            }
            .modifier(NearSpace())
            .scrollDismissesKeyboard(.interactively)
            .modifier(StartsAtEnd())
            .onChange(of: chat.rows) { _ in if atEnd { reader.scrollTo("end", anchor: .bottom) } }
            .onChange(of: chat.work) { _ in if atEnd { reader.scrollTo("end", anchor: .bottom) } }
            .onChange(of: chat.waiting) { [old = chat.waiting] new in if atEnd || new.count > old.count { reader.scrollTo("end", anchor: .bottom) } }
            .onReceive(NotificationCenter.default.publisher(for: UIResponder.keyboardWillShowNotification)) { _ in
                guard atEnd else { return }
                Task { try? await Task.sleep(nanoseconds: 300_000_000); withAnimation { reader.scrollTo("end", anchor: .bottom) } }
            }
            .overlay(alignment: .bottom) {
                if !atEnd && !chat.rows.isEmpty {
                    Button { withAnimation { reader.scrollTo("end", anchor: .bottom) } } label: {
                        Image(systemName: "arrow.down").font(.system(size: 15, weight: .semibold)).frame(width: 36, height: 36)
                            .background(Color.agentRaised, in: Circle()).frame(width: 44, height: 44)
                    }
                    .accessibilityLabel(words("Newest message"))
                }
            }
        }
    }
}

private struct NearSpace: ViewModifier {
    static let name = "transcript"
    func body(content: Content) -> some View {
        GeometryReader { place in content.coordinateSpace(name: Self.name).environment(\.transcriptHeight, place.size.height) }
    }
}

private struct TranscriptHeight: EnvironmentKey { static let defaultValue: CGFloat = 0 }
extension EnvironmentValues {
    var transcriptHeight: CGFloat { get { self[TranscriptHeight.self] } set { self[TranscriptHeight.self] = newValue } }
}

private struct WhenNear: ViewModifier {
    let margin: CGFloat
    let tell: (Bool) -> Void
    @Environment(\.transcriptHeight) private var height

    func body(content: Content) -> some View {
        content.background(GeometryReader { place in
            let frame = place.frame(in: .named(NearSpace.name))
            let near = frame.maxY > -margin && frame.minY < height + margin
            Color.clear.onAppear { tell(near) }.onChange(of: near) { tell($0) }
        })
    }
}

extension View {
    /// Tells when the view comes near the visible part of the transcript, and when it leaves.
    func whenNear(within margin: CGFloat, _ tell: @escaping (Bool) -> Void) -> some View { modifier(WhenNear(margin: margin, tell: tell)) }
}

private struct StartsAtEnd: ViewModifier {
    func body(content: Content) -> some View {
        if #available(iOS 17, *) { content.defaultScrollAnchor(.bottom) } else { content }
    }
}

private struct RowView: View {
    let row: ChatRow
    let chat: AgentChat
    @Binding var sheet: ChatScreen.Sheet?

    var body: some View {
        let message = row.message
        switch message.role {
        case "user":
            let (text, sent) = AgentRules.withoutFiles(message.text ?? "")
            VStack(alignment: .trailing, spacing: 8) {
                if !text.isEmpty {
                    Text(text)
                        .padding(.horizontal, 14).padding(.vertical, 9)
                        .background(Color.agentRaised, in: RoundedRectangle(cornerRadius: 18))
                        .contentShape(.contextMenuPreview, RoundedRectangle(cornerRadius: 18))
                        .contextMenu { if chat.subagent == nil { actions(message) } else { copy(message) } }
                }
                Previews(chat: chat, row: row, sent: sent)
            }
            .padding(.leading, 40).frame(maxWidth: .infinity, alignment: .trailing)
        case "done":
            Text(done(message)).font(.footnote).foregroundStyle(.secondary)
        case "output":
            Text(message.text ?? "").font(.footnote).foregroundStyle(.secondary).textSelection(.enabled)
                .padding(.leading, 12)
                .overlay(alignment: .leading) { Rectangle().fill(Color.agentRaised).frame(width: 2) }
        default:
            VStack(alignment: .leading, spacing: 10) {
                if let text = message.text, !text.isEmpty {
                    if message.error == true { Text(text).foregroundStyle(.red).textSelection(.enabled) } else { RichText(text: text).equatable() }
                }
                Previews(chat: chat, row: row)
                if !row.tools.isEmpty { ToolsView(row: row, chat: chat) }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        }
    }

    private func copy(_ message: AgentMessage) -> some View {
        Button { UIPasteboard.general.string = message.text } label: { Label(words("Copy"), systemImage: "doc.on.doc") }
    }

    @ViewBuilder private func actions(_ message: AgentMessage) -> some View {
        copy(message)
        if chat.session?.running == true { OwnMessageActions(chat: chat, row: row, rewind: { sheet = .rewind(row) }) }
    }

    private func done(_ message: AgentMessage) -> String {
        let time = AgentRules.duration((message.ms ?? 0) / 1000)
        guard let date = message.date else { return "\u{273B} " + words("Worked for %@", time) }
        return "\u{273B} " + words("Worked for %@, done %@", time, date.formatted(date: .omitted, time: .shortened))
    }
}

/// Send again, change, or go back to before an own message.
struct OwnMessageActions: View {
    let chat: AgentChat
    let row: ChatRow
    var after: () -> Void = {}
    var rewind: (() -> Void)?

    var body: some View {
        Button {
            chat.note = nil
            Task { do { try await chat.deliver(row.message.text ?? "") } catch { chat.note = error.localizedDescription } }
            after()
        } label: { Label(words("Send again"), systemImage: "arrow.clockwise") }
        Button { chat.draft = row.message.text ?? ""; after() } label: { Label(words("Put in the message box"), systemImage: "square.and.pencil") }
        if let rewind, row.message.command != true {
            Button(action: rewind) { Label(words("Rewind to before this message"), systemImage: "arrow.uturn.backward") }
        }
    }
}

/// "Used Bash 3 times", which opens to what the tools did. Loaded on tap, because it can be long.
private struct ToolsView: View {
    let row: ChatRow
    let chat: AgentChat
    @State private var open = false
    @State private var found: [(name: String, text: String, cut: Bool)] = []
    @State private var problem: String?

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            Button { open.toggle() } label: {
                HStack(spacing: 6) {
                    Image(systemName: "chevron.right").font(.system(size: 10, weight: .semibold)).rotationEffect(.degrees(open ? 90 : 0))
                    Text(words("Used %@", AgentRules.toolText(row.tools))).multilineTextAlignment(.leading)
                }
                .font(.footnote).foregroundStyle(.secondary).padding(.vertical, 6).contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .disabled(row.at.isEmpty)
            if open {
                if let problem { Text(problem).font(.footnote).foregroundStyle(.red) }
                else if found.isEmpty { ProgressView() }
                ForEach(Array(found.enumerated()), id: \.offset) { _, tool in
                    VStack(alignment: .leading, spacing: 4) {
                        Text(tool.name).font(.caption.weight(.semibold)).foregroundStyle(.secondary)
                        Text(tool.text + (tool.cut ? "\n\u{2026}" : "")).font(.system(size: 12, design: .monospaced)).textSelection(.enabled)
                    }
                    .padding(10).frame(maxWidth: .infinity, alignment: .leading)
                    .background(Color.agentSurface, in: RoundedRectangle(cornerRadius: 12))
                }
            }
        }
        .task(id: open ? row.at : []) {
            guard open else { return }
            do { found = try await chat.tools(row.at); problem = nil } catch { if !AgentChat.cancelled(error) { problem = error.localizedDescription } }
        }
    }
}

/// What the agent does now, what waits for it, and what it asks.
private struct WorkView: View {
    @ObservedObject var chat: AgentChat
    @Binding var sheet: ChatScreen.Sheet?

    private var failing: Bool { chat.work?.line?.contains("retrying") == true }
    private var problem: String? {
        if failing { return chat.work?.line }
        return chat.retry.map { words("API Error: %@. Trying again, attempt %d of %d", $0.text ?? "", $0.attempt ?? 1, $0.attempts ?? 1) }
    }
    private var line: String {
        let line = chat.work?.line ?? ""
        return line.contains("\u{2026}") ? line.components(separatedBy: "\u{2026}")[0] + "\u{2026}" : words("Working") + "\u{2026}"
    }

    var body: some View {
        if chat.busy {
            HStack(alignment: .firstTextBaseline, spacing: 8) {
                Pulse()
                Text(problem ?? line).foregroundStyle(problem == nil ? Color.agentBusy : .red)
                if let since = chat.since, !failing {
                    TimelineView(.periodic(from: since, by: 1)) { time in
                        Text(AgentRules.duration(time.date.timeIntervalSince(since))).foregroundStyle(.secondary).monospacedDigit()
                    }
                }
            }
            .font(.subheadline)
        }
        let running = chat.agents.filter { $0.finished != true }.count
        if running > 0 {
            Button(words(running == 1 ? "%d subagent is running" : "%d subagents are running", running)) { sheet = .subagents }
                .font(.footnote).foregroundStyle(.secondary).frame(minHeight: 32)
        }
        if !chat.waiting.isEmpty {
            VStack(alignment: .trailing, spacing: 6) {
                ForEach(Array(chat.waiting.enumerated()), id: \.offset) { _, text in
                    Text(text).padding(.horizontal, 14).padding(.vertical, 9)
                        .overlay(RoundedRectangle(cornerRadius: 18).strokeBorder(Color.secondary, style: StrokeStyle(lineWidth: 1, dash: [4, 3])))
                        .contentShape(RoundedRectangle(cornerRadius: 18))
                        .onTapGesture(count: 2) { if chat.busy { Task { await chat.sendNow() } } }
                        .accessibilityAddTraits(.isButton)
                        .accessibilityAction { if chat.busy { Task { await chat.sendNow() } } }
                }
                if chat.busy { Text(words("Waiting. Double tap to send now.")).font(.caption).foregroundStyle(.secondary) }
            }
            .padding(.leading, 40).frame(maxWidth: .infinity, alignment: .trailing)
        }
        if chat.status == "waiting" {
            VStack(alignment: .leading, spacing: 8) {
                if let choices = chat.work?.choices, !choices.isEmpty {
                    if let question = chat.work?.question, !question.isEmpty { Text(question) }
                    ForEach(choices, id: \.key) { choice in
                        Button { Task { await chat.answer(choice) } } label: {
                            Text(choice.label).multilineTextAlignment(.leading).frame(maxWidth: .infinity, alignment: .leading)
                                .padding(.horizontal, 14).padding(.vertical, 11)
                                .background(Color.agentRaised, in: RoundedRectangle(cornerRadius: 16))
                        }
                        .buttonStyle(.plain).disabled(chat.answering)
                    }
                } else {
                    Button(words("The agent is asking a question. Open the terminal to answer it.")) { chat.showsTerminal = true }
                        .multilineTextAlignment(.leading).foregroundStyle(Color.agentBusy)
                }
            }
        }
    }
}

private struct Pulse: View {
    @State private var on = false
    @Environment(\.accessibilityReduceMotion) private var still
    var body: some View {
        Text("\u{273B}").foregroundStyle(Color.agentBusy).opacity(on ? 0.35 : 1).accessibilityHidden(true)
            .onAppear { if !still { withAnimation(.easeInOut(duration: 0.8).repeatForever()) { on = true } } }
    }
}

/// Markdown as the agents write it.
struct RichText: View, Equatable {
    let text: String

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            ForEach(Array(AgentRules.blocks(text).enumerated()), id: \.offset) { _, block in view(block) }
        }
        .textSelection(.enabled)
        .tint(.agentBusy)
    }

    @ViewBuilder private func view(_ block: AgentRules.Block) -> some View {
        switch block {
        case .paragraph(let text): Text(Self.styled(text)).lineSpacing(3)
        case .heading(let text): Text(Self.styled(text)).fontWeight(.semibold).padding(.top, 4).accessibilityAddTraits(.isHeader)
        case .quote(let text):
            Text(Self.styled(text)).foregroundStyle(.secondary).padding(.leading, 12)
                .overlay(alignment: .leading) { Rectangle().fill(Color.agentRaised).frame(width: 3) }
        case .code(let text):
            ScrollView(.horizontal, showsIndicators: false) {
                Text(text).font(.system(size: 13, design: .monospaced)).fixedSize().padding(12)
            }
            .background(Color.agentSurface, in: RoundedRectangle(cornerRadius: 12))
        case .line: Divider()
        case .item(let mark, let depth, let text):
            HStack(alignment: .firstTextBaseline, spacing: 8) {
                Text(mark).foregroundStyle(.secondary).monospacedDigit()
                Text(Self.styled(text)).lineSpacing(3)
            }
            .padding(.leading, CGFloat(min(depth, 5)) * 16)
        case .table(let rows):
            ScrollView(.horizontal, showsIndicators: false) {
                Grid(alignment: .topLeading, horizontalSpacing: 16, verticalSpacing: 8) {
                    ForEach(Array(rows.enumerated()), id: \.offset) { i, cells in
                        GridRow {
                            ForEach(Array(cells.enumerated()), id: \.offset) { _, cell in
                                Text(Self.styled(cell)).fontWeight(i == 0 ? .semibold : .regular).frame(maxWidth: 240, alignment: .leading)
                            }
                        }
                        if i == 0 { Divider() }
                    }
                }
                .font(.subheadline).padding(12)
            }
            .background(Color.agentSurface, in: RoundedRectangle(cornerRadius: 12))
        }
    }

    static func styled(_ text: String, bold: Bool = false) -> AttributedString {
        AgentRules.spans(text).reduce(into: AttributedString()) { all, span in
            var part: AttributedString
            switch span {
            case .text(let text): part = AttributedString(text)
            case .bold(let text): all += styled(text, bold: true); return
            case .code(let text):
                part = AttributedString(text)
                part.font = .system(size: 14, weight: bold ? .semibold : .regular, design: .monospaced)
                part.backgroundColor = .agentSurface
                all += part
                return
            case .link(let text, let address):
                part = AttributedString(text)
                part.link = address
            }
            if bold { part.inlinePresentationIntent = .stronglyEmphasized }
            all += part
        }
    }
}
