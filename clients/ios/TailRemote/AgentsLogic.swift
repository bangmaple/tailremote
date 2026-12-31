import Foundation

/// The rules of the agents screen that need no screen. web/agents/agents.js has the same ones for browsers.

struct AgentSession: Decodable, Identifiable, Equatable {
    let id: String
    let agent: String
    var title: String
    let cwd: String
    var updated: Double = 0
    var status = "closed"
    /// Runs in a terminal of TailRemote.
    var terminal = false
    var model: String?
    var effort: String?
    var context: Int?
    var window: Int?

    /// An agent that asks something before it opens the conversation has a terminal, but no status yet.
    var running: Bool { terminal || status != "closed" }
    /// Runs in a window of its own on the computer.
    var elsewhere: Bool { running && !terminal }
    var folder: String { cwd.replacingOccurrences(of: #"^(/var)?/(home|Users)/[^/]+"#, with: "~", options: .regularExpression) }
}

extension AgentSession {
    enum CodingKeys: String, CodingKey { case id, agent, title, cwd, updated, status, terminal, model, effort, context, window }

    /// Fields that a host leaves out keep their defaults.
    init(from decoder: Decoder) throws {
        let box = try decoder.container(keyedBy: CodingKeys.self)
        id = try box.decode(String.self, forKey: .id)
        agent = try box.decode(String.self, forKey: .agent)
        title = try box.decode(String.self, forKey: .title)
        cwd = try box.decode(String.self, forKey: .cwd)
        updated = try box.decodeIfPresent(Double.self, forKey: .updated) ?? 0
        status = try box.decodeIfPresent(String.self, forKey: .status) ?? "closed"
        terminal = try box.decodeIfPresent(Bool.self, forKey: .terminal) ?? false
        model = try box.decodeIfPresent(String.self, forKey: .model)
        effort = try box.decodeIfPresent(String.self, forKey: .effort)
        context = try box.decodeIfPresent(Int.self, forKey: .context)
        window = try box.decodeIfPresent(Int.self, forKey: .window)
    }
}

struct AgentProfile: Decodable, Equatable, Hashable { let name: String, dir: String }
struct AgentProgram: Decodable, Equatable { let id: String, installed: Bool, profiles: [AgentProfile]? }
struct Subagent: Decodable, Identifiable, Equatable {
    let id: String, title: String
    let model: String?, effort: String?
    let context: Int?, window: Int?
    let finished: Bool?
}

/// A picture that a tool gave the agent: the place of its record and its number there.
struct AgentPicture: Decodable, Hashable { let at: Int, n: Int }

struct AgentMessage: Decodable, Equatable {
    /// user, assistant, done, retry, and output, which only `tidy` makes.
    var role: String
    var text: String?
    var tools: [String]?
    /// Documents that its tools opened or wrote.
    var documents: [String]?
    var pictures: [AgentPicture]?
    /// Its place in the conversation's file.
    var at: Int?
    var time: String?
    var ms: Double?
    var error: Bool?
    var attempt: Int?
    var attempts: Int?
    /// Typed as a command. Only `tidy` sets it.
    var command: Bool?

    var date: Date? { time.flatMap(AgentRules.date) }
}

struct MessagePage: Decodable {
    let size: Int?, status: String?, messages: [AgentMessage]?
    let model: String?, effort: String?, context: Int?, window: Int?
    let queue: [String]?, chain: String?, before: Int?, rested: Double?
    /// The newest steps worked with an Android emulator.
    let emulator: Bool?
}

struct AgentChoice: Decodable, Equatable { let key: String, label: String }
struct AgentScreen: Decodable, Equatable {
    var line: String?, question: String?, choices: [AgentChoice]?, conversation: String?, draft: String?
}

struct AgentOffer: Decodable {
    struct Command: Decodable, Equatable { let name: String, text: String?, hint: String?, builtin: Bool? }
    struct Model: Decodable { let value: String, name: String, text: String?, efforts: [String]? }
    struct Setting: Decodable { let key: String, values: [String] }
    struct Plugin: Decodable { let id: String, scope: String; var on: Bool }
    struct Server: Decodable { let name: String, on: Bool }
    let profile: String
    let commands: [Command], models: [Model], config: [Setting]
    var plugins: [Plugin]
    let mcp: [Server]
}

/// What the chat shows as one block.
struct ChatRow: Identifiable, Equatable {
    let id: String
    var message: AgentMessage
    var tools: [String]
    /// The places of the records whose tools are listed.
    var at: [Int]
}

enum AgentRules {
    static let names = ["claude": "Claude", "codex": "Codex", "antigravity": "Antigravity"]

    private static let precise: ISO8601DateFormatter = {
        let format = ISO8601DateFormatter()
        format.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        return format
    }()
    private static let plain = ISO8601DateFormatter()
    static func date(_ text: String) -> Date? { precise.date(from: text) ?? plain.date(from: text) }

    /// Ids end up in request paths, so only known shapes pass.
    static func clean(_ sessions: [AgentSession]) -> [AgentSession] {
        sessions.filter { UUID(uuidString: $0.id) != nil && names[$0.agent] != nil }
    }

    /// Running ones first, then by day.
    static func groups(_ sessions: [AgentSession], filter: String = "", text: String = "", now: Date = Date(),
                       calendar: Calendar = .current) -> [(label: String, sessions: [AgentSession])] {
        let wanted = text.trimmingCharacters(in: .whitespaces)
        let today = calendar.startOfDay(for: now)
        func start(_ days: Int) -> Double { (calendar.date(byAdding: .day, value: -days, to: today) ?? today).timeIntervalSince1970 }
        let labels = ["Running", "Today", "Yesterday", "Last 7 days", "Older"]
        let limits = [start(0), start(1), start(6)]
        var found: [[AgentSession]] = Array(repeating: [], count: labels.count)
        for session in sessions.sorted(by: { $0.updated > $1.updated }) {
            if !filter.isEmpty && (filter == "live") != session.running { continue }
            if !wanted.isEmpty && !session.title.localizedCaseInsensitiveContains(wanted) && !session.cwd.localizedCaseInsensitiveContains(wanted) { continue }
            found[session.running ? 0 : 1 + (limits.firstIndex { session.updated >= $0 } ?? limits.count)].append(session)
        }
        // Working agents write all the time; by date they would keep changing places under the finger.
        found[0].sort { ($0.title, $0.id) < ($1.title, $1.id) }
        return zip(labels, found).filter { !$1.isEmpty }.map { ($0, $1) }
    }

    static func tokens(_ n: Int) -> String {
        if n < 1_000_000 { return "\(Int((Double(n) / 1000).rounded()))k" }
        let value = (Double(n) / 100_000).rounded() / 10
        return value == value.rounded() ? "\(Int(value))M" : "\(value)M"
    }

    /// Agents read files by path, so a message names them.
    static func withFiles(_ text: String, _ paths: [String]) -> String {
        if paths.isEmpty { return text }
        let words = text.trimmingCharacters(in: .whitespacesAndNewlines)
        return (words.isEmpty ? "" : words + "\n\n") + "Attached files:\n" + paths.map { "- \($0)" }.joined(separator: "\n")
    }

    /// "2h 5m", "1m 31s" or "4s".
    /// Undoes `withFiles`.
    static func withoutFiles(_ text: String) -> (text: String, files: [String]) {
        guard let mark = text.range(of: #"(^|\n\n)Attached files:(\n- /[^\n]+)+$"#, options: .regularExpression) else { return (text, []) }
        return (String(text[..<mark.lowerBound]), text[mark].components(separatedBy: "\n- ").dropFirst().map { $0 })
    }

    private static let images = "png|jpe?g|gif|webp|heic|bmp|tiff?"
    static func isImage(_ path: String) -> Bool { path.range(of: #"\.("# + images + ")$", options: [.regularExpression, .caseInsensitive]) != nil }

    /// Paths in a message that a phone can show, each once: in backticks, alone on a line, as a link, or between other words.
    static func files(_ text: String, in folder: String) -> [String] {
        let end = #"\.(?:"# + images + "|pdf|docx?|xlsx?|pptx?|rtf|html?)"
        let pattern = "`([^`\\n]+?\(end))`|^\\s*(?:[-*•]\\s+)?((?:~/|/)[^`|\\n]+?\(end))\\s*$|\\]\\(([^()\\n]+?\(end))\\)"
            + "|(?<![\\w:/.@~-])@?([^\\s`\"'()<>\\[\\]|,;:*@]+\(end))(?![\\w/])"
        guard let regex = try? NSRegularExpression(pattern: pattern, options: [.caseInsensitive, .anchorsMatchLines]) else { return [] }
        var found: [String] = []
        for match in regex.matches(in: text, range: NSRange(text.startIndex..., in: text)) {
            guard let range = (1...4).lazy.compactMap({ Range(match.range(at: $0), in: text) }).first else { continue }
            var path = String(text[range])
            if path.hasPrefix("file://") { path = String(path.dropFirst(7)) }
            if match.range(at: 3).location != NSNotFound { path = path.removingPercentEncoding ?? path }
            if path.contains("://") { continue }
            if !path.hasPrefix("/") && !path.hasPrefix("~/") {
                // Code talk is full of "index.html"; only a full path means the page itself.
                if folder.isEmpty || path.lowercased().hasSuffix("html") || path.lowercased().hasSuffix("htm") { continue }
                path = folder + "/" + (path.hasPrefix("./") ? String(path.dropFirst(2)) : path)
            }
            if !found.contains(path) { found.append(path) }
        }
        return found
    }

    /// Web pages in a message, each once, without those in code. Opened unasked, a long address could carry data out, so those stay text.
    static func links(_ text: String) -> [URL] {
        let words = text.replacingOccurrences(of: #"(?ms)^\s*```.*?(^\s*```|\z)"#, with: "", options: .regularExpression)
        guard let regex = try? NSRegularExpression(pattern: #"https://[^\s<>()"'`\[\]|*]+[^\s<>()"'`\[\]|*.,;:!?]"#) else { return [] }
        var found: [URL] = []
        for match in regex.matches(in: words, range: NSRange(words.startIndex..., in: words)) where match.range.length <= 200 {
            guard let range = Range(match.range, in: words), let url = URL(string: String(words[range])), url.user == nil,
                  let host = url.host, host.contains("."), !found.contains(url) else { continue }
            found.append(url)
        }
        return found
    }

    static func duration(_ seconds: Double) -> String {
        let s = Int(min(max(0, seconds.isFinite ? seconds.rounded() : 0), 1e9))
        if s >= 3600 { return "\(s / 3600)h \(s / 60 % 60)m" }
        return s >= 60 ? "\(s / 60)m \(s % 60)s" : "\(s)s"
    }

    static func isCommand(_ text: String) -> Bool { text.range(of: #"^/[\w:-]+(\s|$)"#, options: .regularExpression) != nil }

    private static func match(_ pattern: String, _ text: String) -> [String]? {
        guard let regex = try? NSRegularExpression(pattern: pattern),
              let found = regex.firstMatch(in: text, range: NSRange(text.startIndex..., in: text)) else { return nil }
        return (0..<found.numberOfRanges).map { Range(found.range(at: $0), in: text).map { String(text[$0]) } ?? "" }
    }

    /// Claude Code saves its commands and their answers as marked text. Shows them as typed, the answer with the role "output".
    static func tidy(_ messages: [AgentMessage]) -> [AgentMessage] {
        messages.compactMap { message in
            var message = message
            let text = message.text ?? ""
            // Most messages have no mark, and patterns over long texts take time.
            let head = text.prefix(200).drop { $0.isWhitespace }
            guard head.hasPrefix("<") || head.hasPrefix("[Request interrupted") else { return message }
            if let found = match(#"^\s*(?:<command-message>[^<]*</command-message>\s*)?<command-name>([^<]*)</command-name>"#, text) {
                let words = match(#"<command-args>([\s\S]*?)</command-args>"#, text)?[1] ?? ""
                message.role = "user"
                message.command = true
                message.text = "\(found[1]) \(words)".trimmingCharacters(in: .whitespacesAndNewlines)
                return message
            }
            if head.hasPrefix("<local-command-caveat>") { return nil }
            if match(#"^\s*\[Request interrupted by user[^\]]*\]\s*$"#, text) != nil {
                message.role = "output"
                message.text = AIWatch.localized("Interrupted")
                return message
            }
            guard let output = match(#"^\s*<local-command-std(?:out|err)>([\s\S]*?)(?:</local-command-std(?:out|err)>|$)"#, text) else { return message }
            message.role = "output"
            message.text = output[1].replacingOccurrences(of: "\u{1B}\\[[0-9;]*m", with: "", options: .regularExpression)
                .trimmingCharacters(in: .whitespacesAndNewlines)
            return message.text == "" ? nil : message
        }
    }

    /// The model and effort chosen since the agent's last answer, which still names the old ones. Takes tidy messages.
    static func changed(_ messages: [AgentMessage]) -> (model: String?, effort: String?) {
        var found: (model: String?, effort: String?) = (nil, nil)
        for message in messages {
            if message.role == "assistant" && message.error != true { found = (nil, nil) }
            guard message.role == "output", let text = message.text else { continue }
            if let model = match(#"(?m)^Set model to (.+?)(?= and saved| \(|$)"#, text) { found.model = model[1] }
            if let effort = match(#"(?m)^Set effort level to (\w+)"#, text) { found.effort = effort[1] }
        }
        return found
    }

    /// When the running turn began: the first own message after the end of the one before. Takes tidy messages.
    static func turnStart(_ messages: [AgentMessage]) -> Date? {
        var start: Date?
        for message in messages {
            if message.role == "done" { start = nil }
            else if message.role == "user", message.command != true, start == nil { start = message.date }
        }
        return start
    }

    /// Joins agent messages that only used tools, which can be dozens in a row. Takes tidy messages.
    static func rows(_ messages: [AgentMessage]) -> [ChatRow] {
        var rows: [ChatRow] = []
        var used: [String: Int] = [:]
        for message in messages where message.role != "retry" {
            let tools = message.tools ?? []
            let at = tools.isEmpty ? [] : [message.at].compactMap { $0 }
            if let last = rows.last, last.message.role == "assistant", message.role == "assistant",
               (last.message.text ?? "").isEmpty, (message.text ?? "").isEmpty {
                rows[rows.count - 1].tools += tools
                rows[rows.count - 1].at += at
                rows[rows.count - 1].message.documents = (last.message.documents ?? []) + (message.documents ?? [])
                rows[rows.count - 1].message.pictures = (last.message.pictures ?? []) + (message.pictures ?? [])
                continue
            }
            // One record can give several messages.
            let name = "\(message.at ?? -1) \(message.role)"
            used[name, default: 0] += 1
            rows.append(ChatRow(id: "\(name) \(used[name]!)", message: message, tools: tools, at: at))
        }
        return rows
    }

    /// "Bash 3 times, Read"
    static func toolText(_ tools: [String]) -> String {
        var order: [String] = [], counts: [String: Int] = [:]
        for tool in tools {
            if counts[tool] == nil { order.append(tool) }
            counts[tool, default: 0] += 1
        }
        return order.map { counts[$0]! > 1 ? String(format: AIWatch.localized("%@ %d times"), $0, counts[$0]!) : $0 }.joined(separator: ", ")
    }

    /// The commands for what is typed after "/": names that start with it first.
    static func matching(_ commands: [AgentOffer.Command], _ text: String) -> [AgentOffer.Command] {
        guard text.hasPrefix("/"), !text.contains(where: \.isWhitespace) else { return [] }
        let wanted = text.dropFirst().lowercased()
        let starts = commands.filter { $0.name.lowercased().hasPrefix(wanted) }
        let holds = commands.filter { !$0.name.lowercased().hasPrefix(wanted) && $0.name.lowercased().contains(wanted) }
        return Array((starts + holds).prefix(50))
    }

    /// A long text can come back cut.
    static func same(_ x: String, _ y: String) -> Bool {
        let n = min(x.count, y.count)
        return x == y || (n > 300 && x.prefix(n) == y.prefix(n))
    }

    private static func letters(_ text: some StringProtocol) -> String {
        String(String.UnicodeScalarView(text.unicodeScalars.filter {
            switch $0.properties.generalCategory {
            case .uppercaseLetter, .lowercaseLetter, .titlecaseLetter, .modifierLetter, .otherLetter, .decimalNumber, .letterNumber, .otherNumber: return true
            default: return false
            }
        })).lowercased()
    }

    /// The place of the first message that a rewind in the terminal took away. Claude Code saves nothing about it,
    /// so this compares what the terminal shows with the messages on the screen, oldest first.
    static func rewound(_ screen: AgentScreen, _ rows: [ChatRow]) -> Int? {
        var turns: [(at: Int, text: String, end: String)] = []
        for row in rows {
            guard let text = row.message.text, !text.isEmpty else { continue }
            if row.message.role == "user" { turns.append((row.message.at ?? 0, letters(text), "")) }
            else if !turns.isEmpty, row.message.role != "done" { turns[turns.count - 1].end = String(letters(plainText(text)).suffix(30)) }
        }
        guard let conversation = screen.conversation, !turns.isEmpty else { return nil }
        let lines = conversation.components(separatedBy: "\n")
        let from = lines.lastIndex { $0.hasPrefix("\u{276F} ") }
        let prompt = from.map { letters(lines[$0]) } ?? ""
        let below = letters(lines[(from.map { $0 + 1 } ?? 0)...].joined())
        let typed = letters(screen.draft ?? "")
        for i in turns.indices.reversed() {
            let (_, text, end) = turns[i]
            // Without the message itself in sight, a short answer such as "Done" proves nothing.
            if prompt.isEmpty ? end.count < 20 : !text.hasPrefix(prompt) { continue }
            let shows = !end.isEmpty && below.contains(end)
            if i == turns.count - 1 {
                if shows || end.isEmpty { return nil }
            } else if shows || (!prompt.isEmpty && !typed.isEmpty && typed == turns[i + 1].text) { return turns[i + 1].at }
        }
        // Back to before the first message: nothing but the greeting is left.
        let greeting = conversation.range(of: #"Claude Code v\d"#, options: .regularExpression) != nil
        return prompt.isEmpty && !typed.isEmpty && typed == turns[0].text && greeting ? turns[0].at : nil
    }

    /// Markdown as the terminal shows it: links by their name only.
    static func plainText(_ text: String) -> String {
        text.replacingOccurrences(of: #"\[([^\[\]\n]+)\]\(https?://[^\s)]+\)"#, with: "$1", options: .regularExpression)
    }

    // MARK: Markdown

    enum Block: Equatable {
        case paragraph(String), heading(String), quote(String), code(String), line
        case item(mark: String, depth: Int, text: String)
        case table([[String]])
    }

    /// The Markdown that agents write: headings, lists, tables, quotes and code. Anything else stays as it is.
    static func blocks(_ text: String) -> [Block] {
        let lines = text.components(separatedBy: "\n")
        var blocks: [Block] = []
        /// The last block is a paragraph, quote or list item that the next line may continue.
        var open = false
        func cells(_ line: String) -> [String] {
            var line = line.trimmingCharacters(in: .whitespaces)
            if line.hasPrefix("|") { line.removeFirst() }
            if line.hasSuffix("|") { line.removeLast() }
            return line.components(separatedBy: "|").map { $0.trimmingCharacters(in: .whitespaces) }
        }
        var i = 0
        while i < lines.count {
            let line = lines[i], trimmed = line.trimmingCharacters(in: .whitespaces)
            defer { i += 1 }
            if trimmed.isEmpty { open = false; continue }
            if trimmed.hasPrefix("```") || trimmed.hasPrefix("~~~") {
                let fence = String(trimmed.prefix { $0 == trimmed.first })
                var code: [String] = []
                i += 1
                while i < lines.count, !lines[i].trimmingCharacters(in: .whitespaces).hasPrefix(fence) { code.append(lines[i]); i += 1 }
                blocks.append(.code(code.joined(separator: "\n")))
                open = false
            } else if let heading = match(#"^#{1,6}\s+(.+)"#, line) {
                blocks.append(.heading(heading[1]))
                open = false
            } else if trimmed.hasPrefix("|"), i + 1 < lines.count, match(#"^(?=.*-)[\s|:-]*$"#, lines[i + 1]) != nil {
                var table = [cells(line)]
                i += 1
                while i + 1 < lines.count, lines[i + 1].trimmingCharacters(in: .whitespaces).hasPrefix("|") { i += 1; table.append(cells(lines[i])) }
                let width = table[0].count
                blocks.append(.table(table.map { Array(($0 + Array(repeating: "", count: width)).prefix(width)) }))
                open = false
            } else if let item = match(#"^(\s*)([-*+]|\d+[.)])\s+(.*)"#, line) {
                blocks.append(.item(mark: item[2].first!.isNumber ? item[2] : "\u{2022}", depth: min(4, item[1].count / 2), text: item[3]))
                open = true
            } else if match(#"^\s*([-*_])(\s*\1){2,}\s*$"#, line) != nil {
                blocks.append(.line)
                open = false
            } else if open, let last = blocks.last {
                switch last {
                case .paragraph(let text): blocks[blocks.count - 1] = .paragraph(text + "\n" + trimmed)
                case .quote(let text): blocks[blocks.count - 1] = .quote(text + "\n" + (trimmed.hasPrefix(">") ? String(trimmed.dropFirst()).trimmingCharacters(in: .whitespaces) : trimmed))
                case .item(let mark, let depth, let text): blocks[blocks.count - 1] = .item(mark: mark, depth: depth, text: text + "\n" + trimmed)
                default: blocks.append(.paragraph(line))
                }
            } else {
                blocks.append(trimmed.hasPrefix(">") ? .quote(String(trimmed.dropFirst()).trimmingCharacters(in: .whitespaces)) : .paragraph(line))
                open = true
            }
        }
        return blocks
    }

    enum Span: Equatable { case text(String), code(String), bold(String), link(String, URL) }

    /// `code`, **bold** and [name](https://...) inside one line.
    static func spans(_ text: String) -> [Span] {
        guard let regex = try? NSRegularExpression(pattern: #"`([^`\n]+)`|\*\*([^*\n]+)\*\*|\[([^\[\]\n]+)\]\((https?://[^\s)]+)\)"#) else { return [.text(text)] }
        var spans: [Span] = []
        var end = text.startIndex
        for found in regex.matches(in: text, range: NSRange(text.startIndex..., in: text)) {
            guard let range = Range(found.range, in: text) else { continue }
            if range.lowerBound > end { spans.append(.text(String(text[end..<range.lowerBound]))) }
            func part(_ i: Int) -> String? { Range(found.range(at: i), in: text).map { String(text[$0]) } }
            if let code = part(1) { spans.append(.code(code)) }
            else if let bold = part(2) { spans.append(.bold(bold)) }
            else if let name = part(3), let url = part(4).flatMap(URL.init(string:)) { spans.append(.link(name, url)) }
            else { spans.append(.text(String(text[range]))) }
            end = range.upperBound
        }
        if end < text.endIndex { spans.append(.text(String(text[end...]))) }
        return spans
    }
}

// MARK: Terminal

/// One stretch of a terminal line with the same look.
struct TerminalRun: Equatable {
    enum Colour: Equatable { case standard, palette(Int), rgb(Int) }
    struct Look: Equatable {
        var text = Colour.standard, back = Colour.standard
        var bold = false, dim = false, italic = false, underline = false, strike = false, inverse = false
    }
    var column: Int
    var width: Int
    var text: String
    var look: Look
}

enum TerminalText {
    /// A snapshot from the host holds text, line ends and colours only. Every line starts plain.
    static func parse(_ screen: String) -> [[TerminalRun]] {
        var text = screen
        if text.hasSuffix("\n") { text.removeLast() }
        return text.components(separatedBy: "\n").map(line)
    }

    private static func line(_ line: String) -> [TerminalRun] {
        var runs: [TerminalRun] = []
        var look = TerminalRun.Look()
        var column = 0
        var rest = Substring(line)
        while let next = rest.first {
            if next == "\u{1B}" {
                rest.removeFirst()
                guard rest.first == "[" else { rest = rest.dropFirst(); continue }
                rest.removeFirst()
                let codes = rest.prefix { $0.isASCII && ($0.isNumber || ";:?<=>".contains($0)) }
                rest = rest.dropFirst(codes.count)
                if rest.first == "m" { change(&look, codes.split(omittingEmptySubsequences: false) { $0 == ";" || $0 == ":" }.map { Int($0) ?? 0 }) }
                rest = rest.dropFirst()
                continue
            }
            rest.removeFirst()
            let cells = width(next)
            if cells == 0 { continue }
            // A character that may not be one cell wide in the font gets a place of its own, so the next ones stay in line.
            if next.isASCII, let last = runs.last, last.look == look, last.text.last?.isASCII == true, last.column + last.width == column {
                runs[runs.count - 1].text.append(next)
                runs[runs.count - 1].width += 1
            } else {
                runs.append(TerminalRun(column: column, width: cells, text: String(next), look: look))
            }
            column += cells
        }
        return runs
    }

    private static func change(_ look: inout TerminalRun.Look, _ codes: [Int]) {
        var i = 0
        func colour() -> TerminalRun.Colour? {
            if i + 2 < codes.count, codes[i + 1] == 5 { defer { i += 2 }; return .palette(codes[i + 2] & 255) }
            if i + 4 < codes.count, codes[i + 1] == 2 { defer { i += 4 }; return .rgb((codes[i + 2] & 255) << 16 | (codes[i + 3] & 255) << 8 | codes[i + 4] & 255) }
            return nil
        }
        while i < codes.count {
            switch codes[i] {
            case 0: look = .init()
            case 1: look.bold = true
            case 2: look.dim = true
            case 3: look.italic = true
            case 4: look.underline = true
            case 7: look.inverse = true
            case 9: look.strike = true
            case 22: look.bold = false; look.dim = false
            case 23: look.italic = false
            case 24: look.underline = false
            case 27: look.inverse = false
            case 29: look.strike = false
            case 30...37: look.text = .palette(codes[i] - 30)
            case 38: look.text = colour() ?? look.text
            case 39: look.text = .standard
            case 40...47: look.back = .palette(codes[i] - 40)
            case 48: look.back = colour() ?? look.back
            case 49: look.back = .standard
            case 90...97: look.text = .palette(codes[i] - 82)
            case 100...107: look.back = .palette(codes[i] - 92)
            default: break
            }
            i += 1
        }
    }

    static func width(_ character: Character) -> Int {
        guard let first = character.unicodeScalars.first else { return 0 }
        if first.isASCII { return first.value < 32 || first.value == 127 ? 0 : 1 }
        switch first.properties.generalCategory {
        case .nonspacingMark, .enclosingMark, .format, .control: return 0
        default: break
        }
        if first.properties.isEmojiPresentation || character.unicodeScalars.contains("\u{FE0F}") { return 2 }
        switch first.value {
        case 0x1100...0x115F, 0x2E80...0x303E, 0x3041...0xA4CF, 0xAC00...0xD7A3, 0xF900...0xFAFF, 0xFE30...0xFE6F,
             0xFF00...0xFF60, 0xFFE0...0xFFE6, 0x20000...0x3FFFD: return 2
        default: return 1
        }
    }

    /// The usual 256 colours.
    static func palette(_ n: Int) -> Int {
        let basic = [0x2E3436, 0xEF5350, 0x66BB6A, 0xE5C07B, 0x5C9DF5, 0xC678DD, 0x4DB6C6, 0xD3D7CF,
                     0x7F848E, 0xFF7B72, 0x8AE234, 0xFCE94F, 0x79B8FF, 0xD8A0F0, 0x56D4DD, 0xFFFFFF]
        if n < 16 { return basic[max(0, n)] }
        if n >= 232 { let grey = 8 + (n - 232) * 10; return grey << 16 | grey << 8 | grey }
        func step(_ v: Int) -> Int { v == 0 ? 0 : 55 + v * 40 }
        let v = n - 16
        return step(v / 36) << 16 | step(v / 6 % 6) << 8 | step(v % 6)
    }
}
