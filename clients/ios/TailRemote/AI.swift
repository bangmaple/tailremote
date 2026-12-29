import SwiftUI
import UserNotifications
import WebKit

/// Something an AI on a saved computer waits for a person to allow: its session, or one question.
struct AIRequest: Equatable {
    let id: String
    let name: String
    /// Nil when the session itself waits.
    let question: String?
}

/// Reads GET /api/ai of each saved computer while the app is open, with the web view's cookies.
@MainActor
final class AIWatch: NSObject, ObservableObject, UNUserNotificationCenterDelegate {
    @Published private(set) var requests: [String: AIRequest] = [:]
    /// Set when the person taps the notification.
    @Published var tapped = false
    /// The Devices screen is on display, so a new request needs no notification.
    var onDevices = true

    private var seen: Set<String> = []
    /// The cookie (or "" for none) each computer refused. A host counts a wrong one as a failed login and then locks
    /// this device out, so the computer is left alone until its cookie changes or it is opened again.
    private var refused: [String: String] = [:]

    static func refuses(_ status: Int) -> Bool { status == 401 || status == 429 }

    func opened(_ address: URL) { refused[address.absoluteString] = nil }

    private static let session: URLSession = {
        let config = URLSessionConfiguration.ephemeral
        config.httpCookieStorage = nil
        config.httpShouldSetCookies = false
        config.urlCache = nil
        config.timeoutIntervalForRequest = 3
        config.timeoutIntervalForResource = 4
        return URLSession(configuration: config, delegate: NoRedirect(), delegateQueue: nil)
    }()

    override init() {
        super.init()
        UNUserNotificationCenter.current().delegate = self
    }

    /// Runs until the task is cancelled: in the background and during a session.
    func watch() async {
        defer { requests = [:] }
        // Until a web view or this call has started WebKit, the cookie store can answer with nothing after a launch.
        _ = await WKWebsiteDataStore.default().dataRecords(ofTypes: [WKWebsiteDataTypeCookies])
        while !Task.isCancelled {
            await poll(SavedComputers.load())
            try? await Task.sleep(nanoseconds: 5_000_000_000)
        }
    }

    private func poll(_ computers: [Computer]) async {
        let kept = requests.filter { id, _ in computers.contains { $0.id == id } }
        if kept != requests { requests = kept }
        await withTaskGroup(of: Void.self) { group in
            var waiting = computers.makeIterator()
            for _ in 0..<4 {
                if let computer = waiting.next() { group.addTask { await self.send(computer, nil) } }
            }
            while await group.next() != nil {
                if let computer = waiting.next() { group.addTask { await self.send(computer, nil) } }
            }
        }
    }

    func answer(_ computer: Computer, _ request: AIRequest, allow: Bool) async {
        requests[computer.id] = nil
        await send(computer, ["do": allow ? "allow" : "deny", "id": request.id])
    }

    /// One GET, or one POST when there is a body. Both answer with the same object.
    private func send(_ computer: Computer, _ body: [String: String]?) async {
        let url = computer.page("/api/ai")
        guard Address.sameOrigin(computer.address, url) else { return }
        var request = URLRequest(url: url)
        request.setValue("1", forHTTPHeaderField: "X-TailRemote")
        let cookies = await WKWebsiteDataStore.default().httpCookieStore.allCookies()
        let cookie = Self.cookieHeader(cookies, for: url)
        if refused[computer.id] == cookie ?? "" { return show(nil, for: computer) }
        if let cookie { request.setValue(cookie, forHTTPHeaderField: "Cookie") }
        if let body {
            request.httpMethod = "POST"
            request.setValue("application/json", forHTTPHeaderField: "Content-Type")
            request.setValue(Self.origin(url), forHTTPHeaderField: "Origin")
            request.httpBody = try? JSONSerialization.data(withJSONObject: body)
        }
        let answer = try? await Self.read(request)
        if Task.isCancelled { return }
        if let answer, Self.refuses(answer.status) { refused[computer.id] = cookie ?? "" }
        show(answer?.status == 200 ? Self.parse(answer?.data ?? Data()) : nil, for: computer)
    }

    private func show(_ request: AIRequest?, for computer: Computer) {
        if requests[computer.id] != request { requests[computer.id] = request }
        guard let request, seen.insert("\(computer.id) \(request.id)").inserted, !onDevices else { return }
        let content = UNMutableNotificationContent()
        content.title = String(computer.name.prefix(64))
        content.body = request.question.map { "\(request.name): \($0)" }
            ?? String(format: Self.localized("%@ wants to control this computer."), request.name)
        content.sound = .default
        Task {
            let center = UNUserNotificationCenter.current()
            guard (try? await center.requestAuthorization(options: [.alert, .sound])) == true else { return }
            try? await center.add(UNNotificationRequest(identifier: computer.id, content: content, trigger: nil))
        }
    }

    nonisolated func userNotificationCenter(_ center: UNUserNotificationCenter,
                                            willPresent notification: UNNotification) async -> UNNotificationPresentationOptions {
        [.banner, .sound]
    }

    nonisolated func userNotificationCenter(_ center: UNUserNotificationCenter,
                                            didReceive response: UNNotificationResponse) async {
        await MainActor.run { tapped = true }
    }

    /// The app's own language choice, which `String(localized:)` does not follow.
    private static func localized(_ key: String) -> String {
        let lang = UserDefaults.standard.string(forKey: "lang") ?? ""
        let bundle = Bundle.main.path(forResource: lang, ofType: "lproj").flatMap(Bundle.init(path:)) ?? .main
        return bundle.localizedString(forKey: key, value: nil, table: nil)
    }

    private nonisolated static func read(_ request: URLRequest) async throws -> (status: Int, data: Data) {
        let (bytes, response) = try await session.bytes(for: request)
        var data = Data()
        for try await byte in bytes {
            data.append(byte)
            if data.count > 65536 { throw URLError(.dataLengthExceedsMaximum) }
        }
        return ((response as? HTTPURLResponse)?.statusCode ?? 0, data)
    }

    /// The cookies the web view would send there. Cookies ignore ports, as in the web view.
    private static func cookieHeader(_ cookies: [HTTPCookie], for url: URL) -> String? {
        let host = url.host?.lowercased() ?? ""
        let matching = cookies.filter { cookie in
            let domain = cookie.domain.lowercased()
            let hostMatches = domain == host || domain == "[\(host)]" || (domain.hasPrefix(".") && ("." + host).hasSuffix(domain))
            return hostMatches && (!cookie.isSecure || url.scheme?.lowercased() == "https")
                && url.path.hasPrefix(cookie.path) && (cookie.expiresDate.map { $0 > Date() } ?? true)
        }
        return HTTPCookie.requestHeaderFields(with: matching)["Cookie"]
    }

    /// As a browser writes it: hosts compare it with their own address.
    private static func origin(_ url: URL) -> String {
        var parts = URLComponents(url: url, resolvingAgainstBaseURL: false)
        parts?.scheme = url.scheme?.lowercased()
        parts?.path = ""
        if url.port == (parts?.scheme == "https" ? 443 : 80) { parts?.port = nil }
        return parts?.string?.lowercased() ?? ""
    }

    static func parse(_ data: Data) -> AIRequest? {
        guard let root = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else { return nil }
        let session = root["session"] as? [String: Any]
        let name = plain(session?["name"], 64) ?? "AI"
        if session?["state"] as? String == "waiting", let id = session?["id"] as? String, !id.isEmpty, id.count <= 128 {
            return AIRequest(id: id, name: name, question: nil)
        }
        if let ask = root["ask"] as? [String: Any], let id = ask["id"] as? String, !id.isEmpty, id.count <= 128,
           let text = plain(ask["text"], 300) {
            return AIRequest(id: id, name: name, question: text)
        }
        return nil
    }

    /// One line of plain text: no control or direction characters, and not too long.
    private static func plain(_ value: Any?, _ limit: Int) -> String? {
        guard let value = value as? String else { return nil }
        let scalars = value.unicodeScalars.prefix(limit * 4).compactMap { scalar -> Unicode.Scalar? in
            if scalar.properties.isWhitespace { return " " }
            switch scalar.properties.generalCategory {
            case .control, .privateUse, .unassigned: return nil
            // The joiner builds emoji and scripts; the other format characters can reorder what the person reads.
            case .format: return scalar == "\u{200D}" ? scalar : nil
            default: return scalar
            }
        }
        let text = String(String.UnicodeScalarView(scalars)).trimmingCharacters(in: .whitespaces)
        if text.isEmpty { return nil }
        return text.count > limit ? text.prefix(limit) + "…" : text
    }
}

/// A redirect could lead to another address, with the cookie.
private final class NoRedirect: NSObject, URLSessionTaskDelegate {
    func urlSession(_ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse,
                    newRequest request: URLRequest) async -> URLRequest? { nil }
}

struct AIRequestView: View {
    let request: AIRequest
    let answer: (Bool) -> Void
    /// The request the buttons answer. It lags half a second, so a tap meant for what was there before cannot approve.
    @State private var armed: String?

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack(alignment: .top, spacing: 10) {
                Image("bot").foregroundStyle(.secondary)
                VStack(alignment: .leading, spacing: 2) {
                    if let question = request.question {
                        Text("\(request.name) asks:").font(.subheadline).foregroundStyle(.secondary)
                        Text(verbatim: question).font(.subheadline)
                    } else {
                        Text("\(request.name) wants to control this computer.").font(.subheadline)
                    }
                }
                .fixedSize(horizontal: false, vertical: true)
                Spacer(minLength: 0)
            }
            HStack {
                Button { answer(false) } label: { Text("Deny").frame(maxWidth: .infinity, minHeight: 28) }
                    .accessibilityIdentifier("ai-deny")
                Button { answer(true) } label: { Text("Allow").frame(maxWidth: .infinity, minHeight: 28) }
                    .accessibilityIdentifier("ai-allow")
            }
            .buttonStyle(.bordered)
            .disabled(armed != request.id)
        }
        .padding(.vertical, 4)
        .task(id: request.id) {
            try? await Task.sleep(nanoseconds: 500_000_000)
            if !Task.isCancelled { armed = request.id }
        }
    }
}
