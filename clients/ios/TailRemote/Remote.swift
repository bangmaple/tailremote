import Foundation
import VideoToolbox
import WebKit

/// One connection of the shared library (clients/core). Its events come on its own thread.
final class Core: @unchecked Sendable {
    typealias Handler = (_ event: Int32, _ data: UnsafeBufferPointer<UInt8>, _ whole: Bool) -> Void
    /// Events
    static let open: Int32 = 0, closed: Int32 = 1, video: Int32 = 2, sound: Int32 = 3, text: Int32 = 4, binary: Int32 = 5
    /// Channels
    static let input: Int32 = 0, mouse: Int32 = 1

    private final class Box {
        let handler: Handler
        init(_ handler: @escaping Handler) { self.handler = handler }
    }

    private let lock = NSLock()
    private var core: OpaquePointer?
    private let box: Unmanaged<Box>

    /// Looks up the name of the host, so not on the main thread.
    init?(_ host: String, _ codec: String, _ handler: @escaping Handler) {
        box = .passRetained(Box(handler))
        core = tr_core_open(host, codec, { user, event, data, length, flag in
            guard let user else { return }
            Unmanaged<Box>.fromOpaque(user).takeUnretainedValue().handler(event, UnsafeBufferPointer(start: data, count: data == nil ? 0 : length), flag != 0)
        }, box.toOpaque())
        if core == nil { box.release(); return nil }
    }

    private func with<T>(_ act: (OpaquePointer) -> T) -> T? {
        lock.lock()
        defer { lock.unlock() }
        return core.map(act)
    }

    var offer: String? { with { tr_core_offer($0).map { String(cString: $0) } } ?? nil }
    func answer(_ sdp: String) -> Bool { with { tr_core_answer($0, sdp) } ?? false }
    func send(_ channel: Int32, _ data: [UInt8]) { _ = with { tr_core_send($0, channel, data, data.count) } }
    func voice(_ samples: UnsafePointer<Float>, _ count: Int) { _ = with { tr_core_voice($0, samples, count) } }

    /// Waits for the thread of the events, so never from an event and not on the main thread.
    func close() {
        lock.lock()
        let old = core
        core = nil
        lock.unlock()
        guard let old else { return }
        tr_core_close(old)
        box.release()
    }
}

/// A session with one computer: requests, picture and sound.
@MainActor
final class Remote: ObservableObject {
    enum State { case connecting, live, code, locked, reversed, stopped }

    /// What the user chose. 0 or nil leaves it to the computer.
    struct Options {
        var fps = 60
        var bitrate = 0
        var maxHeight = 0
        var sound = true
        var display: String?
    }

    struct Reply {
        /// 0 without an answer.
        var status = 0
        var json: [String: Any] = [:]
        var error: String { json["error"] as? String ?? "" }
        var code: String { json["code"] as? String ?? "" }
        var asksForCode: Bool { status == 401 || json["authRequired"] as? Bool == true }
    }

    @Published private(set) var state = State.connecting
    /// Says more about the state.
    @Published private(set) var detail = ""
    /// There was a picture before.
    private(set) var wasLive = false
    private(set) var status: [String: Any] = [:]
    var options: Options
    /// The computer sends sound only when it was asked for at the start.
    private(set) var askedForSound = false

    /// For the view, which draws the pointer itself.
    var sized: (CGSize) -> Void = { _ in }
    var pointed: (Double, Double, Bool) -> Void = { _, _, _ in }
    var shaped: (String) -> Void = { _ in }

    let picture = Picture()
    private let sound = Sound()
    private let address: URL
    private let clientId = UUID().uuidString
    private var core: Core?
    private var session: String?
    private var job: Task<Void, Never>?
    private var stopped = false
    private var visited = false
    private var shown = false
    private var failures = 0
    private var askedForKey = Date.distantPast

    var platform: String { status["platform"] as? String ?? "" }
    var displays: [[String: Any]] { status["displays"] as? [[String: Any]] ?? [] }
    var display: [String: Any]? {
        displays.first { $0["id"] as? String == options.display } ?? displays.first { $0["primary"] as? Bool == true } ?? displays.first
    }

    init(_ address: URL, _ options: Options) {
        self.address = address
        self.options = options
        picture.needsKey = { [weak self] in DispatchQueue.main.async { self?.askForKey() } }
        picture.sized = { [weak self] size in DispatchQueue.main.async { self?.sized(size) } }
        picture.shown = { [weak self] in DispatchQueue.main.async { self?.live() } }
        again()
    }

    // From the screen.

    func send(_ channel: Int32, _ data: [UInt8]) { core?.send(channel, data) }

    func mute(_ on: Bool) { sound.mute(on) }

    /// Out of sight nothing is decoded; iOS allows no decoding in the background at all.
    private var resting = false
    func rest(_ on: Bool) {
        resting = on
        picture.pause(on)
        if !on { askForKey(now: true) }
    }

    /// The samples go straight from the audio thread to the connection.
    func microphone() -> (UnsafePointer<Float>, Int) -> Void {
        let core = core
        return { core?.voice($0, $1) }
    }

    func again(switchDirection: Bool = false) {
        then { await $0.connect(switchDirection) }
    }

    func signIn(_ code: String) {
        then { remote in
            let reply = await remote.request("POST", "/api/auth", ["token": code], wait: 8)
            if reply.status == 200 { await remote.connect() } else { remote.say(.code, words("That code was not accepted.")) }
        }
    }

    func unlock(_ password: String) {
        then { remote in
            let reply = await remote.request("POST", "/api/unlock", ["password": password], wait: 20)
            if reply.status == 200 { await remote.connect() } else { remote.say(.locked, words("The computer could not be unlocked.")) }
        }
    }

    /// Frame rate and data use change without a new connection.
    func stream(_ change: [String: Any]) {
        guard let session else { return }
        Task { _ = await request("POST", "/api/sessions/\(session)/stream", change, wait: 5) }
    }

    func stop() {
        then { await $0.hangUp() }
        stopped = true
    }

    /// One step after the other. A new one ends the waiting of the last one, but lets its request finish,
    /// so that no session stays open over there.
    private func then(_ step: @escaping @MainActor (Remote) async -> Void) {
        guard !stopped else { return }
        let old = job
        old?.cancel()
        job = Task {
            await old?.value
            if !Task.isCancelled || stopped { await step(self) }
        }
    }

    // The connection.

    /// Tries until it works or needs the user, with longer pauses the longer it does not work.
    private func connect(_ switchDirection: Bool = false) async {
        while !Task.isCancelled, let problem = await attempt(switchDirection), !Task.isCancelled {
            await wait(problem)
        }
    }

    private func wait(_ problem: Reply) async {
        say(.connecting, problem.error)
        try? await Task.sleep(nanoseconds: UInt64(min(8, 0.5 * pow(2, Double(min(failures, 4)))) * 1e9))
        failures += 1
    }

    /// nil when there is nothing to try again.
    private func attempt(_ switchDirection: Bool) async -> Reply? {
        await hangUp()
        say(.connecting)
        // A link with a token signs in by itself.
        if !visited, let parts = URLComponents(url: address, resolvingAgainstBaseURL: false) {
            let link = parts.percentEncodedPath + (parts.percentEncodedQuery.map { "?" + $0 } ?? "")
            if link.count > 1 { _ = await request("GET", link.hasPrefix("/") ? link : "/" + link, wait: 8) }
        }
        visited = true
        var reply = await request("GET", "/api/status", wait: 8)
        if Task.isCancelled { return nil }
        if reply.asksForCode { say(.code); return nil }
        guard reply.status == 200 else { return reply }
        status = reply.json
        guard let id = display?["id"] as? String else { say(.stopped, reply.json["lastSessionError"] as? String ?? ""); return nil }

        let h265 = (status["codecs"] as? [String] ?? []).contains("H265") && VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC)
        let codec = h265 ? "H265" : "H264"
        let name = address.host ?? "", port = address.port ?? (address.scheme?.lowercased() == "https" ? 443 : 80)
        let place = (name.contains(":") && !name.hasPrefix("[") ? "[\(name)]" : name) + ":\(port)"
        picture.start(h265: h265)
        let handler = handler()
        guard let made = await Task.detached(operation: { Core(place, codec, handler) }).value else { return Reply() }
        core = made
        if Task.isCancelled { return nil }
        guard let offer = made.offer else { return Reply() }
        askedForSound = options.sound
        var body: [String: Any] = ["sdp": offer, "displayID": id, "fps": resting ? 30 : options.fps, "audio": options.sound, "showCursor": false,
                                   "clientId": clientId, "codec": codec]
        if resting || options.bitrate > 0 { body["maxBitrateMbps"] = resting ? 1 : options.bitrate }
        if options.maxHeight > 0 { body["maxWidth"] = 16384; body["maxHeight"] = options.maxHeight }
        if switchDirection { body["switchDirection"] = true }
        reply = await request("POST", "/api/offer", body, wait: 15)
        if reply.status == 200 {
            session = reply.json["sessionID"] as? String
            if Task.isCancelled { return nil }
            guard made.answer(reply.json["sdp"] as? String ?? "") else { return Reply() }
            untilShown(made)
            return nil
        }
        await hangUp()
        if Task.isCancelled { return nil }
        if reply.asksForCode { say(.code) }
        else if reply.code == "session-locked" { say(canUnlock ? .locked : .stopped, canUnlock ? "" : reply.error) }
        else if reply.code == "reverse-control" { say(.reversed) }
        else if (400..<500).contains(reply.status), reply.status != 429 { say(.stopped, reply.error) }
        else { return reply }
        return nil
    }

    private var canUnlock: Bool { status["canUnlock"] as? Bool == true }

    private func hangUp(tell: Bool = true) async {
        let old = core, id = session
        core = nil
        session = nil
        shown = false
        picture.stop()
        sound.stop()
        if let old { await Task.detached { old.close() }.value }
        if tell, let id { _ = await request("DELETE", "/api/sessions/\(id)", wait: 3) }
    }

    private func lost(_ why: String) {
        then { remote in
            await remote.hangUp(tell: false)
            if why == "session-replaced" { return remote.say(.stopped, words("The session was opened on another device.")) }
            if why == "session-locked", remote.canUnlock { return remote.say(.locked) }
            await remote.wait(Reply())
            await remote.connect()
        }
    }

    private func say(_ next: State, _ text: String = "") {
        guard !stopped, !Task.isCancelled else { return }
        state = next
        detail = text
    }

    /// The first picture is on screen.
    private func live() {
        guard let core, !shown, !stopped else { return }
        shown = true
        wasLive = true
        failures = 0
        core.send(Core.input, Array("video-ready".utf8))
        state = .live
        detail = ""
    }

    /// A screen that stands still sends few pictures, and the first ones may get lost.
    private func untilShown(_ which: Core) {
        Task {
            while true {
                try? await Task.sleep(nanoseconds: 500_000_000)
                guard which === core, !shown, !stopped else { return }
                if !resting { askForKey(now: true) }
            }
        }
    }

    private func askForKey(now: Bool = false) {
        guard now || askedForKey.timeIntervalSinceNow < -0.5 else { return }
        askedForKey = Date()
        send(Core.input, Array("request-keyframe".utf8))
    }

    /// Runs on the thread of the connection.
    private func handler() -> Core.Handler {
        let picture = picture, sound = sound, mine = Ticket()
        ticket = mine
        return { [weak self] event, data, whole in
            func main(_ act: @escaping @MainActor (Remote) -> Void) {
                DispatchQueue.main.async { MainActor.assumeIsolated { if let self, self.ticket === mine, self.core != nil { act(self) } } }
            }
            switch event {
            case Core.open: main { $0.send(Core.input, [0x0B, 1]) }
            case Core.video: picture.feed(data, whole: whole)
            case Core.sound: sound.play(data)
            case Core.closed:
                let why = String(decoding: data, as: UTF8.self)
                main { $0.lost(why) }
            case Core.text:
                let text = String(decoding: data, as: UTF8.self)
                if text == "session-replaced" || text == "session-locked" { main { $0.lost(text) } }
            case Core.binary:
                if data.count >= 6, data[0] == 0x23 {
                    let x = Double(UInt16(data[1]) | UInt16(data[2]) << 8) / 65535, y = Double(UInt16(data[3]) | UInt16(data[4]) << 8) / 65535, visible = data[5] != 0
                    main { $0.pointed(x, y, visible) }
                } else if data.count >= 2, data[0] == 0x11, data.count >= 2 + Int(data[1]) {
                    let shape = String(decoding: data[2..<2 + Int(data[1])], as: UTF8.self)
                    main { $0.shaped(shape) }
                }
            default: break
            }
        }
    }

    private final class Ticket {}
    private var ticket: Ticket?

    // Requests.

    /// WebKit's store only keeps the cookies: the sign-ins from before stay valid, and the agents screen shares them.
    private static var cookies: WKHTTPCookieStore { WKWebsiteDataStore.default().httpCookieStore }

    private func prepare(_ method: String, _ path: String, wait: Double) async -> URLRequest? {
        guard let url = URL(string: AIWatch.origin(address) + path), Address.sameOrigin(address, url) else { return nil }
        var request = URLRequest(url: url, timeoutInterval: wait)
        request.httpMethod = method
        request.setValue("1", forHTTPHeaderField: "X-TailRemote")
        if method != "GET" { request.setValue(AIWatch.origin(url), forHTTPHeaderField: "Origin") }
        // Until this call has started WebKit, the cookie store can answer with nothing after a launch.
        _ = await WKWebsiteDataStore.default().dataRecords(ofTypes: [WKWebsiteDataTypeCookies])
        request.setValue(AIWatch.cookieHeader(await Self.cookies.allCookies(), for: url), forHTTPHeaderField: "Cookie")
        return request
    }

    /// In a task of its own, so it finishes also when the step around it was cancelled.
    func request(_ method: String, _ path: String, _ body: [String: Any]? = nil, wait: Double = 15) async -> Reply {
        await Task {
            guard var request = await prepare(method, path, wait: wait) else { return Reply() }
            if let body {
                request.httpBody = try? JSONSerialization.data(withJSONObject: body)
                request.setValue("application/json", forHTTPHeaderField: "Content-Type")
            }
            guard let (data, response) = try? await AgentsHost.session.data(for: request), let response = response as? HTTPURLResponse, let url = request.url else { return Reply() }
            // One computer must not set the sign-in of another.
            for cookie in HTTPCookie.cookies(withResponseHeaderFields: response.allHeaderFields as? [String: String] ?? [:], for: url)
            where cookie.domain.lowercased().trimmingCharacters(in: ["[", "]"]) == url.host?.lowercased().trimmingCharacters(in: ["[", "]"]) {
                await Self.cookies.setCookie(cookie)
            }
            return Reply(status: response.statusCode, json: (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] ?? [:])
        }.value
    }

    /// Into the downloads of the computer.
    func upload(_ file: URL) async -> Bool {
        guard var request = await prepare("POST", "/api/files/upload", wait: 60) else { return false }
        request.setValue("application/octet-stream", forHTTPHeaderField: "Content-Type")
        request.setValue(file.lastPathComponent.addingPercentEncoding(withAllowedCharacters: .alphanumerics), forHTTPHeaderField: "X-Filename")
        request.setValue("downloads", forHTTPHeaderField: "X-Destination")
        guard let (_, response) = try? await AgentsHost.session.upload(for: request, fromFile: file) else { return false }
        return (200..<300).contains((response as? HTTPURLResponse)?.statusCode ?? 0)
    }
}
