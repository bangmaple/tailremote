import AVFoundation
import SwiftUI
import UserNotifications
import WebKit

/// What an agent session on a computer waits for: a permission, a plan, or questions with choices.
struct Ask: Identifiable, Equatable {
    struct Question: Equatable {
        let text: String
        let options: [String]
        let details: [String]
        let many: Bool

        func numbered(_ index: Int) -> String { "\(index + 1). \(AIWatch.plain(options[index], 200) ?? "?")" }
    }

    let id: String
    let name: String
    let tool: String
    let text: String
    /// The host left out the end, so nobody should allow it from here.
    let cut: Bool
    let questions: [Question]

    /// The choices that fit on the notification. None when the person has to read or choose more.
    var quick: [String] {
        guard questions.count == 1, !questions[0].many, questions[0].options.count <= 4, Ask.fits(questions[0].text),
              questions[0].options.allSatisfy({ $0.count <= 60 }) else { return [] }
        return questions[0].options
    }
    var allowsQuickly: Bool { questions.isEmpty && !cut && Ask.fits(summary) }

    /// iOS leaves out what follows 256 characters, without a sign, so longer text offers no answers there.
    private static func fits(_ text: String) -> Bool { text.utf8.count <= 240 && text.filter { $0 == "\n" }.count < 8 }

    /// Without empty lines, which could push the end out of sight.
    var summary: String {
        if questions.isEmpty {
            return "\(tool): " + text.split(separator: "\n").filter { !$0.allSatisfy(\.isWhitespace) }.joined(separator: "\n")
        }
        return questions.map { question in
            ([AIWatch.plain(question.text, 2000, lines: true) ?? ""] + question.options.indices.map(question.numbered)).joined(separator: "\n")
        }.joined(separator: "\n")
    }

    static func parse(_ data: Data) -> (key: String, asks: [Ask])? {
        guard let root = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let key = root["key"] as? String, key.range(of: "^[0-9a-f]{1,32}$", options: .regularExpression) != nil, let list = root["asks"] as? [[String: Any]] else { return nil }
        return (key, list.compactMap(Ask.init))
    }

    private init?(_ value: [String: Any]) {
        guard let id = value["id"] as? String, id.range(of: "^[0-9a-f]{32}$", options: .regularExpression) != nil,
              let tool = AIWatch.plain(value["tool"], 64) else { return nil }
        self.id = id
        self.tool = tool
        name = AIWatch.plain(value["name"], 64) ?? "Claude"
        text = AIWatch.plain(value["text"], 20000, lines: true) ?? ""
        cut = value["cut"] as? Bool ?? false
        questions = (value["questions"] as? [[String: Any]] ?? []).map { question in
            let options = question["options"] as? [[String: Any]] ?? []
            return Question(text: question["question"] as? String ?? "", options: options.map { $0["label"] as? String ?? "" },
                            details: options.map { $0["description"] as? String ?? "" }, many: question["multiSelect"] as? Bool ?? false)
        }
        if tool == "AskUserQuestion" && questions.isEmpty { return nil }
    }
}

/// Follows GET /api/agents/asks of each saved computer, also in the background, and shows what waits as notifications.
@MainActor
final class AskWatch: NSObject, ObservableObject, UNUserNotificationCenterDelegate {
    static let shared = AskWatch()

    enum Tap { case ai, ask }

    struct Waiting: Identifiable {
        let computer: Computer
        let ask: Ask
        var id: String { ask.id }
    }

    @Published private(set) var asks: [String: [Ask]] = [:]
    /// The kind of notification the person tapped.
    @Published var tapped: Tap?
    /// The question whose notification was tapped. It may arrive only after the app has started.
    @Published var wanted: String?
    var waiting: Waiting? {
        guard let wanted else { return nil }
        for (id, list) in asks {
            if let ask = list.first(where: { $0.id == wanted }), let computer = SavedComputers.load().first(where: { $0.id == id }) {
                return Waiting(computer: computer, ask: ask)
            }
        }
        return nil
    }
    /// The Devices screen is on display, so a new question needs no notification.
    var onDevices = true

    private var tasks: [String: Task<Void, Never>] = [:]
    /// Those between two attempts, which may start again at once.
    private var resting: Set<String> = []
    /// Computers that have agents, so only they are worth staying awake for.
    private var served: Set<String> = []
    private var told: Set<String> = []
    private var refused: [String: String] = [:]
    private var cookies: [String: String] = [:]
    private var inBackground = false
    private var player: AVAudioPlayer?

    private var enabled: Bool { UserDefaults.standard.object(forKey: "agentAlerts") as? Bool ?? true }

    private static let session: URLSession = {
        let config = URLSessionConfiguration.ephemeral
        config.httpCookieStorage = nil
        config.httpShouldSetCookies = false
        config.urlCache = nil
        config.timeoutIntervalForRequest = 70
        config.timeoutIntervalForResource = 80
        return URLSession(configuration: config, delegate: NoRedirect(), delegateQueue: nil)
    }()

    private override init() {
        super.init()
        NotificationCenter.default.addObserver(forName: AVAudioSession.interruptionNotification, object: nil, queue: .main) { [weak self] note in
            let ended = note.userInfo?[AVAudioSessionInterruptionTypeKey] as? UInt == AVAudioSession.InterruptionType.ended.rawValue
            if ended { Task { @MainActor in self?.stayAwake() } }
        }
    }

    func opened(_ address: URL) { refused[address.absoluteString] = nil }

    /// Follows exactly the computers saved now. Only while the phone is unlocked, or the list cannot be read.
    func start() {
        let computers = enabled || !inBackground ? SavedComputers.load() : []
        let known = Set(computers.map(\.id))
        asks = asks.filter { known.contains($0.key) }
        served.formIntersection(known)
        for (id, task) in tasks where !known.contains(id) || resting.contains(id) {
            task.cancel()
            tasks[id] = nil
        }
        resting = []
        for computer in computers where tasks[computer.id] == nil { tasks[computer.id] = Task { await follow(computer) } }
    }

    /// iOS suspends an app in the background unless it plays something, and push needs a paid developer account.
    func background(_ now: Bool) {
        inBackground = now
        // Without alerts the questions show only in the app.
        if !enabled { start() }
        guard now else {
            player?.stop()
            player = nil
            return
        }
        for (id, list) in asks { tell(list, computer: id) }
        stayAwake()
    }

    private func stayAwake() {
        guard inBackground, enabled, !served.isEmpty else { return }
        let audio = AVAudioSession.sharedInstance()
        try? audio.setCategory(.playback, options: .mixWithOthers)
        try? audio.setActive(true)
        if player == nil { player = try? AVAudioPlayer(data: Self.silence) }
        player?.numberOfLoops = -1
        player?.play()
    }

    /// Ten seconds of a WAV file with 8-bit samples at 8 kHz.
    private static let silence: Data = {
        func bytes(_ value: Int, _ count: Int) -> [UInt8] { (0..<count).map { UInt8(value >> (8 * $0) & 255) } }
        let samples = 80000
        var data = Data("RIFF".utf8) + bytes(36 + samples, 4) + Data("WAVEfmt ".utf8)
        data += bytes(16, 4) + bytes(1, 2) + bytes(1, 2) + bytes(8000, 4) + bytes(8000, 4) + bytes(1, 2) + bytes(8, 2)
        return data + Data("data".utf8) + bytes(samples, 4) + Data(repeating: 128, count: samples)
    }()

    private func follow(_ computer: Computer) async {
        var key = ""
        var pause: UInt64 = 5
        while !Task.isCancelled {
            let reply = await call(computer, computer.page("/api/agents/asks"), query: "wait=55&seen=\(key)", body: nil)
            if Task.isCancelled { return }
            if reply?.status == 200, let answer = Ask.parse(reply?.data ?? Data()) {
                key = answer.key
                pause = 5
                if served.insert(computer.id).inserted, enabled {
                    _ = try? await UNUserNotificationCenter.current().requestAuthorization(options: [.alert, .sound])
                    stayAwake()
                }
                show(answer.asks, computer.id)
                continue
            }
            key = ""
            // 502 comes from Tailscale while the host starts again.
            if let status = reply?.status, status < 500 {
                // An answer without agents: turned off, another system or an older host.
                show([], computer.id)
                served.remove(computer.id)
                if served.isEmpty { player?.stop() }
                if AIWatch.refuses(status) {
                    tasks[computer.id] = nil
                    return
                }
                pause = 60
            }
            resting.insert(computer.id)
            try? await Task.sleep(nanoseconds: pause * 1_000_000_000)
            if Task.isCancelled { return }
            resting.remove(computer.id)
            // No reply: the computer may be asleep for hours.
            pause = min(pause * 2, 120)
        }
    }

    private func show(_ list: [Ask], _ computer: String) {
        let gone = (asks[computer] ?? []).filter { old in !list.contains { $0.id == old.id } }.map(\.id)
        if asks[computer] ?? [] != list { asks[computer] = list }
        if !gone.isEmpty { UNUserNotificationCenter.current().removeDeliveredNotifications(withIdentifiers: gone) }
        if inBackground || !onDevices { tell(list, computer: computer) }
    }

    private func tell(_ list: [Ask], computer: String) {
        guard enabled else { return }
        for ask in list where told.insert(ask.id).inserted {
            let content = UNMutableNotificationContent()
            content.title = ask.name
            content.subtitle = SavedComputers.name(computer) ?? ""
            content.body = String(ask.summary.prefix(600))
            content.sound = .default
            content.threadIdentifier = computer
            content.userInfo = ["computer": computer, "ask": ask.id, "question": ask.questions.first?.text ?? "", "options": ask.quick]
            var actions: [UNNotificationAction] = ask.quick.enumerated().map { index, label in
                UNNotificationAction(identifier: "option\(index)", title: "\(index + 1). \(AIWatch.plain(label, 60) ?? "?")", options: .authenticationRequired)
            }
            if !ask.quick.isEmpty {
                actions.append(UNTextInputNotificationAction(identifier: "other", title: AIWatch.localized("Other answer"), options: .authenticationRequired,
                                                             textInputButtonTitle: AIWatch.localized("Send"), textInputPlaceholder: ""))
            }
            if ask.allowsQuickly {
                actions = [UNNotificationAction(identifier: "allow", title: AIWatch.localized("Yes"), options: .authenticationRequired),
                           UNNotificationAction(identifier: "deny", title: AIWatch.localized("No"), options: [.authenticationRequired, .destructive])]
            }
            content.categoryIdentifier = ask.id
            categories = categories.suffix(31) + [UNNotificationCategory(identifier: ask.id, actions: actions, intentIdentifiers: [])]
            let center = UNUserNotificationCenter.current()
            center.setNotificationCategories(Set(categories))
            center.add(UNNotificationRequest(identifier: ask.id, content: content, trigger: nil))
        }
    }

    private var categories: [UNNotificationCategory] = []

    /// What went wrong, or nil.
    func answer(_ computer: Computer, _ ask: String, _ body: [String: Any]) async -> String? {
        let status = await call(computer, computer.page("/api/agents/asks/" + ask), query: nil, body: body)?.status
        guard status == 200 || status == 404 || status == 409 else { return AIWatch.localized("The answer did not arrive. Try again.") }
        show((asks[computer.id] ?? []).filter { $0.id != ask }, computer.id)
        return status == 200 ? nil : AIWatch.localized("This was answered already. Your answer was not used.")
    }

    private func call(_ computer: Computer, _ page: URL, query: String?, body: [String: Any]?) async -> (status: Int, data: Data)? {
        var parts = URLComponents(url: page, resolvingAgainstBaseURL: false)
        parts?.percentEncodedQuery = query
        guard let url = parts?.url, Address.sameOrigin(computer.address, url) else { return nil }
        var request = URLRequest(url: url)
        request.setValue("1", forHTTPHeaderField: "X-TailRemote")
        // In the background the web view's store may not answer any more.
        if !inBackground || cookies[computer.id] == nil {
            _ = await WKWebsiteDataStore.default().dataRecords(ofTypes: [WKWebsiteDataTypeCookies])
            cookies[computer.id] = AIWatch.cookieHeader(await WKWebsiteDataStore.default().httpCookieStore.allCookies(), for: url) ?? ""
        }
        let cookie = cookies[computer.id] ?? ""
        if refused[computer.id] == cookie { return (401, Data()) }
        if !cookie.isEmpty { request.setValue(cookie, forHTTPHeaderField: "Cookie") }
        if let body {
            request.httpMethod = "POST"
            request.timeoutInterval = 10
            request.setValue("application/json", forHTTPHeaderField: "Content-Type")
            request.setValue(AIWatch.origin(url), forHTTPHeaderField: "Origin")
            request.httpBody = try? JSONSerialization.data(withJSONObject: body)
        }
        let reply = try? await AIWatch.read(request, with: Self.session, limit: 1 << 20)
        if let reply, AIWatch.refuses(reply.status), !Task.isCancelled { refused[computer.id] = cookie }
        return reply
    }

    nonisolated func userNotificationCenter(_ center: UNUserNotificationCenter,
                                            willPresent notification: UNNotification) async -> UNNotificationPresentationOptions {
        [.banner, .sound]
    }

    /// Not the async form: that one reports back off the main thread, and UIKit then ends the app.
    nonisolated func userNotificationCenter(_ center: UNUserNotificationCenter, didReceive response: UNNotificationResponse,
                                            withCompletionHandler done: @escaping () -> Void) {
        Task { @MainActor in
            await received(response)
            done()
        }
    }

    private func received(_ response: UNNotificationResponse) async {
        let info = response.notification.request.content.userInfo
        guard let ask = info["ask"] as? String, let id = info["computer"] as? String else {
            tapped = .ai
            return
        }
        var body: [String: Any]?
        let options = info["options"] as? [String] ?? []
        switch response.actionIdentifier {
        case "allow": body = ["allow": true]
        case "deny": body = ["allow": false]
        case let action where action.hasPrefix("option"):
            guard let index = Int(action.dropFirst(6)), options.indices.contains(index) else { return }
            body = ["allow": true, "answers": [info["question"] as? String ?? "": options[index]]]
        case "other":
            let typed = (response as? UNTextInputNotificationResponse)?.userText.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
            guard !typed.isEmpty else { return }
            body = ["allow": true, "answers": [info["question"] as? String ?? "": typed]]
        default:
            wanted = ask
            tapped = .ask
        }
        guard let body else { return }
        await deliver(id, ask, body, name: response.notification.request.content.title)
    }

    private func deliver(_ id: String, _ ask: String, _ body: [String: Any], name: String) async {
        var problem: String? = AIWatch.localized("The answer did not arrive. Try again.")
        if let computer = SavedComputers.load().first(where: { $0.id == id }) { problem = await answer(computer, ask, body) }
        guard let problem else { return }
        let content = UNMutableNotificationContent()
        content.title = name
        content.body = problem
        content.sound = .default
        try? await UNUserNotificationCenter.current().add(UNNotificationRequest(identifier: ask, content: content, trigger: nil))
    }
}

struct AskView: View {
    let ask: Ask
    /// Every question on the screen. When it changes, this one may have moved under a finger.
    let order: [String]
    let answer: ([String: Any]) -> Void
    /// The buttons lag half a second, so a tap meant for what was there before cannot answer.
    @State private var armed = false
    @State private var picked: [Int: Set<Int>] = [:]
    @State private var typed: [Int: String] = [:]

    private var single: Bool { ask.questions.count == 1 && !ask.questions[0].many }

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack(alignment: .top, spacing: 10) {
                Image("bot").foregroundStyle(.secondary)
                VStack(alignment: .leading, spacing: 4) {
                    Text("\(ask.name) asks:").font(.subheadline).foregroundStyle(.secondary)
                    if ask.questions.isEmpty {
                        Text(verbatim: ask.tool).font(.subheadline.weight(.medium))
                        // In full: Allow comes after the last line.
                        Text(verbatim: ask.text).font(.footnote.monospaced()).fixedSize(horizontal: false, vertical: true)
                        if ask.cut { Text("Too long to allow from here. Open the terminal.").font(.footnote).foregroundStyle(.secondary) }
                    }
                }
                Spacer(minLength: 0)
            }
            ForEach(ask.questions.indices, id: \.self) { number in choices(number) }
            HStack {
                Button { answer(["allow": false]) } label: { Text(ask.questions.isEmpty ? "No" : "Deny").frame(maxWidth: .infinity, minHeight: 28) }
                    .accessibilityIdentifier("ask-deny")
                if ask.questions.isEmpty {
                    Button { answer(["allow": true]) } label: { Text("Yes").frame(maxWidth: .infinity, minHeight: 28) }
                        .disabled(ask.cut)
                        .accessibilityIdentifier("ask-allow")
                } else if !single || !other(0).isEmpty {
                    Button(action: send) { Text("Send").frame(maxWidth: .infinity, minHeight: 28) }
                        .disabled(ask.questions.indices.contains { (picked[$0]?.isEmpty ?? true) && other($0).isEmpty })
                }
            }
            .buttonStyle(.bordered)
        }
        // Not .disabled: that would close the keyboard whenever another question arrives.
        .allowsHitTesting(armed)
        .padding(.vertical, 4)
        .task(id: order) {
            armed = false
            try? await Task.sleep(nanoseconds: 500_000_000)
            armed = !Task.isCancelled
        }
    }

    private func choices(_ number: Int) -> some View {
        let question = ask.questions[number]
        return VStack(alignment: .leading, spacing: 6) {
            Text(verbatim: AIWatch.plain(question.text, 2000, lines: true) ?? "").font(.subheadline)
            ForEach(question.options.indices, id: \.self) { index in
                let chosen = picked[number]?.contains(index) ?? false
                Button { pick(number, index) } label: {
                    HStack {
                        VStack(alignment: .leading, spacing: 2) {
                            Text(verbatim: question.numbered(index)).font(.subheadline.weight(.medium))
                            if let detail = AIWatch.plain(question.details[index], 500) {
                                Text(verbatim: detail).font(.footnote).foregroundStyle(.secondary)
                            }
                        }
                        .multilineTextAlignment(.leading)
                        Spacer(minLength: 0)
                        if chosen { Image(systemName: "checkmark") }
                    }
                    .frame(maxWidth: .infinity, minHeight: 28)
                }
                .buttonStyle(.bordered)
                .accessibilityAddTraits(chosen ? .isSelected : [])
            }
            TextField("Other answer", text: Binding(get: { typed[number] ?? "" }, set: {
                typed[number] = $0
                if !question.many && !$0.isEmpty { picked[number] = [] }
            }), axis: .vertical)
            .textFieldStyle(.roundedBorder)
        }
    }

    private func other(_ number: Int) -> String { (typed[number] ?? "").trimmingCharacters(in: .whitespacesAndNewlines) }

    private func pick(_ number: Int, _ index: Int) {
        if ask.questions[number].many {
            picked[number, default: []].formSymmetricDifference([index])
        } else {
            picked[number] = [index]
            typed[number] = nil
            if single { send() }
        }
    }

    private func send() {
        var answers: [String: Any] = [:]
        for (number, question) in ask.questions.enumerated() {
            let labels = (picked[number] ?? []).sorted().map { question.options[$0] } + (other(number).isEmpty ? [] : [other(number)])
            answers[question.text] = question.many ? labels : labels.first ?? ""
        }
        answer(["allow": true, "answers": answers])
    }
}
