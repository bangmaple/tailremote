import Foundation

enum AIMode: String {
    case off, ask, on
}

/// AI control state (contract section 1). Read on the input queue and changed by routes, so one lock guards all of it.
final class AIControl: @unchecked Sendable {
    private static let yieldSeconds = 3.0
    private static let stepSeconds = 5.0
    private static let askSeconds = 120.0

    private struct Session {
        let id: String
        let clientID: String
        let name: String
        let address: String
        let started: TimeInterval
        var allowed: Bool
        var text = ""
        var x: Double?
        var y: Double?
        var stepAt: TimeInterval?
        var stepUntil: TimeInterval = 0
        var release: (@Sendable () -> Void)?
    }

    private struct Ask {
        let id: String
        let text: String
        let at: TimeInterval
        var answer: String?
    }

    private let lock = NSLock()
    private let settingsURL: URL
    private let clock: @Sendable () -> TimeInterval
    private let log: AILog
    private var _mode: AIMode
    private var session: Session?
    private var question: Ask?
    /// Outlives the session, or an AI could shake off a pause by connecting again.
    private var paused = false
    private var personAt = -Double.infinity

    init(settingsURL: URL = SettingsStore.defaultURL,
         clock: @escaping @Sendable () -> TimeInterval = { ProcessInfo.processInfo.systemUptime }) {
        self.settingsURL = settingsURL
        self.clock = clock
        log = AILog(url: settingsURL.deletingLastPathComponent().appendingPathComponent("ai-log.jsonl"))
        _mode = (SettingsStore.readDictionary(from: settingsURL)["aiControl"] as? String).flatMap(AIMode.init) ?? .off
    }

    var mode: AIMode { lock.withLock { _mode } }
    var sessionID: String? { lock.withLock { session?.id } }

    /// Turning AI control off always takes effect, saved or not. Returns the session that has to be closed.
    func setMode(_ mode: AIMode) throws -> String? {
        let ended = lock.withLock { () -> String? in
            guard mode == .off else { return nil }
            _mode = .off
            paused = false
            return session?.id
        }
        do { try SettingsStore.update(at: settingsURL) { $0["aiControl"] = mode.rawValue } }
        catch { if mode != .off { throw error } }
        let release = lock.withLock { () -> (@Sendable () -> Void)? in
            defer { _mode = mode }
            guard _mode != mode else { return nil }
            paused = false
            // Nobody has allowed a session that started while the mode was On.
            guard mode == .ask, session != nil else { return nil }
            session!.allowed = false
            session!.stepUntil = 0
            return session!.release
        }
        release?()
        return ended
    }

    /// Reserves the one AI place. Returns the same client's earlier session, which the caller closes.
    func begin(id: String, clientID: String, name: String, address: String) throws -> String? {
        let (replaced, old) = try lock.withLock { () -> (String?, Session?) in
            guard _mode != .off else { throw PlatformError("AI control is turned off on this computer.", status: 403) }
            if let session, session.clientID != clientID {
                throw PlatformError("Another AI is using this computer.", status: 409)
            }
            let old = session
            session = Session(id: id, clientID: clientID, name: name, address: address,
                              started: clock(), allowed: _mode == .on)
            question = nil
            return (old?.id, old)
        }
        if let old { record("end", old) }
        log.append(event: "start", name: name, address: address, text: "")
        return replaced
    }

    func end(id: String) {
        let ended = lock.withLock { () -> Session? in
            guard let current = session, current.id == id else { return nil }
            session = nil
            question = nil
            return current
        }
        if let ended { record("end", ended) }
    }

    /// `release` lets go of every key and button the session holds. It is never called with the lock held.
    func setRelease(id: String, _ release: @escaping @Sendable () -> Void) {
        lock.withLock { if session?.id == id { session?.release = release } }
    }

    func isAllowed(id: String) -> Bool {
        lock.withLock { session?.id == id && session?.allowed == true }
    }

    func acceptsInput(id: String) -> Bool {
        lock.withLock { session?.id == id && stepOpenLocked() }
    }

    /// Input of a person's session. Returns false when it has to be dropped.
    func admitPersonInput(_ frame: BinaryInputFrame?) -> Bool {
        let plainMove: Bool
        switch frame {
        case .mouseMove: plainMove = true
        case .pen(let pen): plainMove = pen.phase == .hover
        case nil: return true
        default: plainMove = false
        }
        let release = lock.withLock { () -> (@Sendable () -> Void)? in
            if plainMove { return nil }
            personAt = clock()
            guard session != nil, session!.stepUntil > 0 else { return nil }
            session!.stepUntil = 0
            return session!.release
        }
        if plainMove { return !lock.withLock { stepOpenLocked() } }
        release?()
        return true
    }

    func step(id: String, text: String, x: Double?, y: Double?) throws -> String {
        let (state, accepted, renewed) = try lock.withLock { () -> (String, Session?, Bool) in
            guard let before = session, before.id == id else { throw Self.notFound }
            let state = stateLocked()
            guard state == "active" else { return (state, nil, false) }
            // No input while a person is asked: the AI could press Allow itself in a viewer on this screen.
            if let question, answerLocked(question) == "pending" { return ("waiting", nil, false) }
            let now = clock()
            // Long typing renews its step often: one line in the log is enough.
            let renewed = x == nil && y == nil && now < before.stepUntil && before.text == text
            session!.text = text
            session!.x = x
            session!.y = y
            session!.stepAt = now
            session!.stepUntil = now + Self.stepSeconds
            return (state, session, renewed)
        }
        if let accepted {
            if !renewed { record("step", accepted, text) }
            DispatchQueue.global(qos: .userInteractive).asyncAfter(deadline: .now() + Self.stepSeconds + 0.05) { [weak self] in
                self?.expireStep()
            }
        }
        return state
    }

    /// Lets go of held keys once the step window has passed without a new step.
    func expireStep() {
        let release = lock.withLock { () -> (@Sendable () -> Void)? in
            guard let current = session, current.stepUntil > 0, clock() >= current.stepUntil else { return nil }
            session!.stepUntil = 0
            return current.release
        }
        release?()
    }

    func ask(id: String, text: String) throws -> String {
        let (askID, asking) = try lock.withLock { () -> (String, Session) in
            guard let current = session, current.id == id else { throw Self.notFound }
            guard current.allowed else {
                throw PlatformError("A person has not allowed this session yet.", status: 403)
            }
            if let question, answerLocked(question) == "pending" {
                throw PlatformError("A question is already open.", status: 409)
            }
            let askID = UUID().uuidString
            question = Ask(id: askID, text: text, at: clock())
            session!.stepUntil = 0
            return (askID, current)
        }
        asking.release?()
        record("ask", asking, text)
        return askID
    }

    func answer(askID: String, sessionOwner: (String) -> Bool) throws -> String {
        let (sessionID, answer) = try lock.withLock { () -> (String, String) in
            guard let current = session, let question, question.id == askID else { throw Self.notFound }
            return (current.id, answerLocked(question))
        }
        guard sessionOwner(sessionID) else { throw Self.notFound }
        return answer
    }

    /// A person's Allow or Deny. `allowed` is a session that may now be seen, `ended` one that has to be closed.
    func decide(id: String, allow: Bool) throws -> (allowed: String?, ended: String?) {
        let (current, waiting) = try lock.withLock { () -> (Session, Bool) in
            guard let current = session else { throw Self.notFound }
            if current.id == id, !current.allowed {
                if allow {
                    session!.allowed = true
                    paused = false
                }
                return (current, true)
            }
            guard let pending = question, pending.id == id, answerLocked(pending) == "pending" else { throw Self.notFound }
            question!.answer = allow ? "allow" : "deny"
            return (current, false)
        }
        record(allow ? "allow" : "deny", current)
        guard waiting else { return (nil, nil) }
        return allow ? (current.id, nil) : (nil, current.id)
    }

    func setPaused(_ paused: Bool) {
        let (current, release) = lock.withLock { () -> (Session?, (@Sendable () -> Void)?) in
            guard let current = session, self.paused != paused else { return (nil, nil) }
            self.paused = paused
            if paused { session!.stepUntil = 0 }
            return (current, paused ? current.release : nil)
        }
        release?()
        if let current { record(paused ? "pause" : "resume", current) }
    }

    /// Stop: ends the session and sets the mode to off, so the AI cannot come back by itself.
    func stop() throws -> String? {
        if let current = lock.withLock({ session }) { record("stop", current) }
        return try setMode(.off)
    }

    func payload(withLog: Bool) -> [String: Any] {
        var result = lock.withLock { () -> [String: Any] in
            let now = clock()
            var sessionValue: Any = NSNull()
            if let session {
                sessionValue = [
                    "id": session.id, "name": session.name, "address": session.address,
                    "seconds": Int(now - session.started), "state": stateLocked(), "text": session.text,
                    "x": session.x as Any? ?? NSNull(), "y": session.y as Any? ?? NSNull(),
                    "stepSeconds": session.stepAt.map { Int(now - $0) } ?? 0,
                ] as [String: Any]
            }
            var askValue: Any = NSNull()
            if let question, answerLocked(question) == "pending" {
                askValue = ["id": question.id, "text": question.text, "seconds": Int(now - question.at)] as [String: Any]
            }
            return ["mode": _mode.rawValue, "session": sessionValue, "ask": askValue]
        }
        if withLog { result["log"] = log.newest(200) }
        return result
    }

    private static var notFound: PlatformError { PlatformError("Unknown AI session.", status: 404) }

    private func stateLocked() -> String {
        guard let session else { return "" }
        if !session.allowed { return "waiting" }
        if paused { return "paused" }
        return clock() - personAt < Self.yieldSeconds ? "yielding" : "active"
    }

    private func stepOpenLocked() -> Bool {
        guard let session else { return false }
        return clock() < session.stepUntil && stateLocked() == "active"
    }

    private func answerLocked(_ question: Ask) -> String {
        question.answer ?? (clock() - question.at >= Self.askSeconds ? "deny" : "pending")
    }

    private func record(_ event: String, _ session: Session, _ text: String = "") {
        log.append(event: event, name: session.name, address: session.address, text: text)
    }

    /// Network text: control and direction-override characters are removed.
    static func clean(_ text: String) -> String {
        String(String.UnicodeScalarView(text.unicodeScalars.filter(isPrintable)))
    }

    static func isPrintable(_ scalar: Unicode.Scalar) -> Bool {
        switch scalar.properties.generalCategory {
        case .control, .lineSeparator, .paragraphSeparator, .unassigned, .surrogate, .privateUse: return false
        case .format: return scalar.value == 0x200C || scalar.value == 0x200D
        default: return true
        }
    }
}

/// JSON lines readable by the owner only, renamed to `.1` at 1 MiB.
private final class AILog: @unchecked Sendable {
    private static let maxBytes = 1024 * 1024
    private let url: URL
    private let older: URL
    private let queue = DispatchQueue(label: "com.reddawn.tailremote.ai-log")

    init(url: URL) {
        self.url = url
        older = url.appendingPathExtension("1")
    }

    func append(event: String, name: String, address: String, text: String) {
        let entry: [String: Any] = [
            "time": Int(Date().timeIntervalSince1970), "name": name, "address": address, "event": event, "text": text,
        ]
        guard var line = try? JSONSerialization.data(withJSONObject: entry, options: [.sortedKeys]) else { return }
        line.append(0x0A)
        queue.async { [url, older] in
            try? FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true,
                                                     attributes: [.posixPermissions: 0o700])
            var info = stat()
            if lstat(url.path, &info) == 0, Int(info.st_size) + line.count > Self.maxBytes {
                _ = rename(url.path, older.path)
            }
            let fd = open(url.path, O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW, 0o600)
            guard fd >= 0 else { return }
            _ = fchmod(fd, 0o600)
            _ = line.withUnsafeBytes { write(fd, $0.baseAddress, $0.count) }
            _ = close(fd)
        }
    }

    func newest(_ count: Int) -> [[String: Any]] {
        queue.sync {
            var lines: [Data.SubSequence] = []
            for file in [older, url] {
                guard let data = try? Data(contentsOf: file) else { continue }
                lines += data.split(separator: 0x0A).suffix(count)
            }
            return lines.suffix(count).compactMap {
                (try? JSONSerialization.jsonObject(with: Data($0))) as? [String: Any]
            }
        }
    }
}
