import CoreGraphics
import CoreVideo
import Foundation
import XCTest
@testable import TailRemote

private final class TestClock: @unchecked Sendable {
    private let lock = NSLock()
    private var value: TimeInterval = 1000
    var now: TimeInterval { lock.withLock { value } }
    func advance(_ seconds: TimeInterval) { lock.withLock { value += seconds } }
}

private final class Counter: @unchecked Sendable {
    private let lock = NSLock()
    private var value = 0
    var count: Int { lock.withLock { value } }
    func add() { lock.withLock { value += 1 } }
}

final class AIControlTests: XCTestCase {
    private var folder: URL!
    private var settings: URL { folder.appendingPathComponent("settings.json") }
    private let clock = TestClock()

    override func setUpWithError() throws {
        folder = FileManager.default.temporaryDirectory.appendingPathComponent("ai-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
    }

    override func tearDownWithError() throws {
        try? FileManager.default.removeItem(at: folder)
    }

    private func control(_ mode: AIMode) throws -> AIControl {
        let ai = AIControl(settingsURL: settings, clock: { [clock] in clock.now })
        _ = try ai.setMode(mode)
        return ai
    }

    private func status(_ body: () throws -> Any) -> Int {
        do { _ = try body(); return 200 } catch { return (error as? PlatformError)?.status ?? 0 }
    }

    private let click = BinaryInputFrame.mouseButton(down: true, modifiers: 0, button: 0, x: 0, y: 0, seq: 0)
    private let move = BinaryInputFrame.mouseMove(modifiers: 0, x: 0, y: 0, seq: 0)

    func testModeIsOffUnlessTheSettingIsValid() throws {
        XCTAssertEqual(AIControl(settingsURL: settings).mode, .off)
        try Data(#"{"aiControl":"ON"}"#.utf8).write(to: settings)
        XCTAssertEqual(AIControl(settingsURL: settings).mode, .off)
        _ = try control(.ask)
        XCTAssertEqual(AIControl(settingsURL: settings).mode, .ask)
    }

    func testOnePlaceForOneClient() throws {
        let off = try control(.off)
        XCTAssertEqual(status { try off.begin(id: "a", clientID: "ai-1", name: "A", address: "x") as Any }, 403)
        let ai = try control(.on)
        XCTAssertNil(try ai.begin(id: "a", clientID: "ai-1", name: "A", address: "x"))
        XCTAssertEqual(status { try ai.begin(id: "b", clientID: "ai-2", name: "B", address: "y") as Any }, 409)
        XCTAssertEqual(try ai.begin(id: "c", clientID: "ai-1", name: "A", address: "x"), "a")
        XCTAssertEqual(try ai.setMode(.off), "c")
    }

    func testAskModeWaitsForAPerson() throws {
        let ai = try control(.ask)
        _ = try ai.begin(id: "a", clientID: "ai-1", name: "A", address: "x")
        XCTAssertEqual(try ai.step(id: "a", text: "open", x: nil, y: nil), "waiting")
        XCTAssertFalse(ai.acceptsInput(id: "a"))
        XCTAssertFalse(ai.isAllowed(id: "a"))
        XCTAssertEqual(status { try ai.decide(id: "nope", allow: true) as Any }, 404)
        XCTAssertEqual(try ai.decide(id: "a", allow: true).allowed, "a")
        XCTAssertEqual(try ai.step(id: "a", text: "open", x: 0.5, y: 0.25), "active")
        XCTAssertTrue(ai.acceptsInput(id: "a"))

        _ = try ai.setMode(.off)
        ai.end(id: "a")
        _ = try ai.setMode(.ask)
        _ = try ai.begin(id: "b", clientID: "ai-1", name: "A", address: "x")
        XCTAssertEqual(try ai.decide(id: "b", allow: false).ended, "b")
    }

    func testStepWindowPersonAndPauseBlockInputAndReleaseKeys() throws {
        let ai = try control(.on)
        let released = Counter()
        _ = try ai.begin(id: "a", clientID: "ai-1", name: "A", address: "x")
        ai.setRelease(id: "a") { released.add() }
        XCTAssertFalse(ai.acceptsInput(id: "a"), "no step yet")

        _ = try ai.step(id: "a", text: "t", x: nil, y: nil)
        XCTAssertTrue(ai.acceptsInput(id: "a"))
        XCTAssertFalse(ai.admitPersonInput(move), "a plain move is dropped while a step is open")
        clock.advance(5.1)
        XCTAssertFalse(ai.acceptsInput(id: "a"))
        ai.expireStep()
        XCTAssertEqual(released.count, 1)
        XCTAssertTrue(ai.admitPersonInput(move))

        _ = try ai.step(id: "a", text: "t", x: nil, y: nil)
        XCTAssertTrue(ai.admitPersonInput(click))
        XCTAssertEqual(released.count, 2)
        XCTAssertFalse(ai.acceptsInput(id: "a"))
        XCTAssertEqual(try ai.step(id: "a", text: "t", x: nil, y: nil), "yielding")
        XCTAssertTrue(ai.admitPersonInput(move), "a move does not yield and passes when no step is open")
        clock.advance(3.1)
        XCTAssertFalse(ai.acceptsInput(id: "a"), "the person's input closed the step")
        XCTAssertEqual(try ai.step(id: "a", text: "t", x: nil, y: nil), "active")

        ai.setPaused(true)
        XCTAssertEqual(released.count, 3)
        XCTAssertEqual(try ai.step(id: "a", text: "t", x: nil, y: nil), "paused")
        XCTAssertFalse(ai.acceptsInput(id: "a"))
        ai.setPaused(false)
        XCTAssertEqual(try ai.step(id: "a", text: "t", x: nil, y: nil), "active")
    }

    func testQuestionsAllowOneAtATimeAndTimeOutAsDeny() throws {
        let ai = try control(.on)
        _ = try ai.begin(id: "a", clientID: "ai-1", name: "A", address: "x")
        let first = try ai.ask(id: "a", text: "delete?")
        XCTAssertEqual(status { try ai.ask(id: "a", text: "again?") as Any }, 409)
        XCTAssertEqual(try ai.answer(askID: first) { $0 == "a" }, "pending")
        XCTAssertEqual(status { try ai.answer(askID: first) { _ in false } as Any }, 404)
        _ = try ai.decide(id: first, allow: true)
        XCTAssertEqual(try ai.answer(askID: first) { _ in true }, "allow")
        XCTAssertEqual(status { try ai.decide(id: first, allow: false) as Any }, 404)

        let second = try ai.ask(id: "a", text: "more?")
        clock.advance(120)
        XCTAssertEqual(try ai.answer(askID: second) { _ in true }, "deny")
        XCTAssertEqual(status { try ai.decide(id: second, allow: true) as Any }, 404)
    }

    func testLogIsPrivateOrderedAndRotated() throws {
        let ai = try control(.on)
        _ = try ai.begin(id: "a", clientID: "ai-1", name: "A", address: "x")
        _ = try ai.step(id: "a", text: "look", x: nil, y: nil)
        _ = try ai.stop()
        ai.end(id: "a")
        let entries = try XCTUnwrap(ai.payload(withLog: true)["log"] as? [[String: Any]])
        XCTAssertEqual(entries.map { $0["event"] as? String }, ["start", "step", "stop", "end"])
        XCTAssertEqual(entries[1]["text"] as? String, "look")
        let log = folder.appendingPathComponent("ai-log.jsonl")
        let mode = try FileManager.default.attributesOfItem(atPath: log.path)[.posixPermissions] as? Int
        XCTAssertEqual(mode, 0o600)

        try Data(repeating: 0x20, count: 1024 * 1024).write(to: log)
        _ = try ai.setMode(.on)
        _ = try ai.begin(id: "b", clientID: "ai-1", name: "A", address: "x")
        XCTAssertEqual((ai.payload(withLog: true)["log"] as? [[String: Any]])?.last?["event"] as? String, "start")
        XCTAssertTrue(FileManager.default.fileExists(atPath: log.path + ".1"))
    }

    func testControlCharactersAreStripped() {
        XCTAssertEqual(AIControl.clean("a\u{0}b\nc\u{202E}d é"), "abcd é")
    }

    func testAISessionInputIsGatedAndHeldKeysAreReleased() throws {
        let ai = try control(.on)
        _ = try ai.begin(id: "a", clientID: "ai-1", name: "A", address: "x")
        var events: [CGEvent] = []
        let session = PlatformInputSession(bounds: CGRect(x: 0, y: 0, width: 100, height: 100), postEvent: { events.append($0) })
        session.isSecureEventInputEnabled = { false }
        session.admit = { _ in ai.acceptsInput(id: "a") }
        ai.setRelease(id: "a") { [weak session] in session?.releaseHeld() }
        let shiftDown = Data([0x05, 0, 0, 9]) + Data("ShiftLeft".utf8)

        session.handle(shiftDown)
        XCTAssertEqual(events.count, 0)
        _ = try ai.step(id: "a", text: "t", x: nil, y: nil)
        session.handle(shiftDown)
        XCTAssertEqual(events.count, 1)
        ai.setPaused(true)
        XCTAssertEqual(events.count, 2, "the held key is released")
        session.handle(shiftDown)
        XCTAssertEqual(events.count, 2)
        // Gamepad frames are ignored: this host has no virtual pad.
        session.handle(Data([0x24] + [UInt8](repeating: 0, count: 14)))
        XCTAssertEqual(events.count, 2)
    }
}

final class AIRouteTests: XCTestCase {
    private var folder: URL!

    override func setUpWithError() throws {
        folder = FileManager.default.temporaryDirectory.appendingPathComponent("ai-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
    }

    override func tearDownWithError() throws {
        try? FileManager.default.removeItem(at: folder)
    }

    private let token = "A3K9M7"
    private let ai = "203.0.113.5"
    private let person = "203.0.113.9"

    @MainActor
    private func makeHost() -> HostController {
        let host = HostController(settingsURL: folder.appendingPathComponent("settings.json"))
        host.directConfig = DirectNetworkConfig(enabled: true, port: 7444, token: token)
        return host
    }

    @MainActor
    private func call(_ host: HostController, _ method: String, _ path: String, _ body: [String: Any]? = nil,
                      from: String, direct: Bool = true, native: Bool = true,
                      query: [String: String] = [:]) async throws -> (status: Int, json: [String: Any]) {
        let data = try body.map { try JSONSerialization.data(withJSONObject: $0) } ?? Data()
        let response = await host.handle(HostRequest(
            method: method, path: path, body: data, local: false, direct: direct,
            directToken: direct ? token : nil, clientIP: from, hostHeader: "192.168.1.10:7444",
            query: query, native: native
        ))
        let json = (try? JSONSerialization.jsonObject(with: response.body)) as? [String: Any]
        return (response.status, json ?? [:])
    }

    private func offer(_ clientID: String, agent: String?, display: String) -> [String: Any] {
        let sdp = [
            "v=0", "o=- 1 2 IN IP4 127.0.0.1", "s=-", "t=0 0", "a=group:BUNDLE 0 1",
            "m=video 9 UDP/TLS/RTP/SAVPF 102", "c=IN IP4 0.0.0.0", "a=rtcp:9 IN IP4 0.0.0.0",
            "a=candidate:1 1 udp 2122260223 127.0.0.1 54321 typ host generation 0",
            "a=ice-ufrag:remufrag", "a=ice-pwd:remotepassword1234567890",
            "a=fingerprint:sha-256 11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00",
            "a=setup:actpass", "a=mid:0", "a=recvonly", "a=rtcp-mux", "a=rtpmap:102 H264/90000",
            "a=fmtp:102 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e01f",
            "m=application 9 UDP/DTLS/SCTP webrtc-datachannel", "c=IN IP4 0.0.0.0", "a=mid:1", "a=sctp-port:5000", "",
        ].joined(separator: "\r\n")
        var body: [String: Any] = ["sdp": sdp, "displayID": display, "fps": 60, "audio": false, "clientId": clientID]
        if let agent { body.merge(["agent": agent, "fps": 10, "showCursor": true]) { _, new in new } }
        return body
    }

    @MainActor
    func testRoutesNeedTheNativeHeaderAndDirectCallersMayOnlyTurnOff() async throws {
        let host = makeHost()
        let status = try await call(host, "GET", "/api/status", from: person)
        XCTAssertEqual(status.json["aiControl"] as? String, "off")
        XCTAssertEqual(status.json["gamepad"] as? Bool, false)

        for (method, path) in [("GET", "/api/ai"), ("POST", "/api/ai"), ("POST", "/api/ai/step"),
                               ("POST", "/api/ai/ask"), ("GET", "/api/ai/ask")] {
            let refused = try await call(host, method, path, [:], from: person, native: false)
            XCTAssertEqual(refused.status, 403, path)
            XCTAssertEqual(refused.json["error"] as? String, "Native client only.", path)
        }
        let on = try await call(host, "POST", "/api/ai", ["mode": "on"], from: person)
        XCTAssertEqual(on.status, 403)
        XCTAssertEqual(on.json["error"] as? String, "Tailnet access required.")
        let off = try await call(host, "POST", "/api/ai", ["mode": "off"], from: person)
        XCTAssertEqual(off.status, 200)
        XCTAssertEqual(off.json["mode"] as? String, "off")
        XCTAssertTrue(off.json["session"] is NSNull)
        let tailnet = try await call(host, "POST", "/api/ai", ["mode": "ask"], from: person, direct: false)
        XCTAssertEqual(tailnet.json["mode"] as? String, "ask")
        let bad = try await call(host, "POST", "/api/ai", ["mode": "yes"], from: person, direct: false)
        XCTAssertEqual(bad.status, 400)
    }

    @MainActor
    func testAIOfferIsRefusedWhenOffOrMalformed() async throws {
        let host = makeHost()
        let off = try await call(host, "POST", "/api/offer", offer("ai-1", agent: "Claude", display: "0"), from: ai)
        XCTAssertEqual(off.status, 403)
        XCTAssertEqual(off.json["error"] as? String, "AI control is turned off on this computer.")
        _ = try host.ai.setMode(.on)
        for (client, name) in [("ai-1", ""), ("ai-1", "a\nb"), ("ai-1", String(repeating: "a", count: 65)), ("web-1", "Claude")] {
            let refused = try await call(host, "POST", "/api/offer", offer(client, agent: name, display: "0"), from: ai)
            XCTAssertEqual(refused.status, 400, "\(client) \(name)")
        }
        XCTAssertNil(host.ai.sessionID)
    }

    @MainActor
    func testAISessionKeepsItsPlaceAndAnswersOnlyItsOwner() async throws {
        let host = makeHost()
        defer { host.media.endDirectViewers() }
        guard let display = host.displays.list().first?["id"] as? String else {
            throw XCTSkip("No display available for offer test")
        }
        _ = try host.ai.setMode(.ask)
        let started = try await call(host, "POST", "/api/offer", offer("ai-1", agent: "Claude", display: display), from: ai)
        XCTAssertEqual(started.status, 200)
        let id = try XCTUnwrap(started.json["sessionID"] as? String)

        let other = try await call(host, "POST", "/api/offer", offer("ai-2", agent: "Other", display: display), from: person)
        XCTAssertEqual(other.status, 409)
        XCTAssertEqual(other.json["error"] as? String, "Another AI is using this computer.")
        let viewer = try await call(host, "POST", "/api/offer", offer("web-1", agent: nil, display: display), from: person)
        XCTAssertEqual(viewer.status, 200)
        XCTAssertTrue(host.media.isAISession(id), "a person's session does not close the AI session")

        let stranger = try await call(host, "POST", "/api/ai/step", ["session": id, "text": "x"], from: person)
        XCTAssertEqual(stranger.status, 404)
        let waiting = try await call(host, "POST", "/api/ai/step", ["session": id, "text": "x"], from: ai)
        XCTAssertEqual(waiting.json["state"] as? String, "waiting")
        let allowed = try await call(host, "POST", "/api/ai", ["do": "allow", "id": id], from: person)
        XCTAssertEqual((allowed.json["session"] as? [String: Any])?["state"] as? String, "active")
        let step = try await call(host, "POST", "/api/ai/step", ["session": id, "text": "Click", "x": 0.5, "y": 1], from: ai)
        XCTAssertEqual(step.json["state"] as? String, "active")
        let tooLong = try await call(host, "POST", "/api/ai/step", ["session": id, "text": String(repeating: "a", count: 201)], from: ai)
        XCTAssertEqual(tooLong.status, 400)
        let outside = try await call(host, "POST", "/api/ai/step", ["session": id, "text": "x", "x": 2], from: ai)
        XCTAssertEqual(outside.status, 400)
        let audio = try await call(host, "POST", "/api/sessions/\(id)/audio", ["sdp": "x"], from: ai)
        XCTAssertEqual(audio.status, 403)

        let asked = try await call(host, "POST", "/api/ai/ask", ["session": id, "text": "Delete?"], from: ai)
        let askID = try XCTUnwrap(asked.json["id"] as? String)
        let pending = try await call(host, "GET", "/api/ai/ask", from: ai, query: ["id": askID])
        XCTAssertEqual(pending.json["answer"] as? String, "pending")
        let notOwner = try await call(host, "GET", "/api/ai/ask", from: person, query: ["id": askID])
        XCTAssertEqual(notOwner.status, 404)

        let stopped = try await call(host, "POST", "/api/ai", ["do": "stop"], from: person)
        XCTAssertEqual(stopped.json["mode"] as? String, "off")
        XCTAssertTrue(stopped.json["session"] is NSNull)
        XCTAssertFalse(host.media.isAISession(id))
        let afterStep = try await call(host, "POST", "/api/ai/step", ["session": id, "text": "x"], from: ai)
        XCTAssertEqual(afterStep.status, 404)
        let afterAsk = try await call(host, "POST", "/api/ai/ask", ["session": id, "text": "x"], from: ai)
        XCTAssertEqual(afterAsk.status, 404)

        _ = try host.ai.setMode(.on)
        let again = try await call(host, "POST", "/api/offer", offer("ai-1", agent: "Claude", display: display), from: ai)
        let second = try XCTUnwrap(again.json["sessionID"] as? String)
        let deleted = try await call(host, "DELETE", "/api/sessions/\(second)", from: ai)
        XCTAssertEqual(deleted.status, 200)
        XCTAssertNil(host.ai.sessionID)
    }

    func testSettingsPageIsServed() {
        for path in ["/settings", "/settings/"] {
            XCTAssertEqual(HostHTTPServer.staticResource(for: path)?.file, "settings/index.html")
        }
        XCTAssertEqual(HostHTTPServer.staticResource(for: "/settings/assets/a.js")?.file, "settings/assets/a.js")
        XCTAssertNil(HostHTTPServer.staticResource(for: "/settings/assets/../index.html"))
        XCTAssertNil(HostHTTPServer.staticResource(for: "/settings/other.js"))
    }
}

final class DevicePermissionTests: XCTestCase {
    private var folder: URL!
    private var settings: URL { folder.appendingPathComponent("settings.json") }

    override func setUpWithError() throws {
        folder = FileManager.default.temporaryDirectory.appendingPathComponent("devices-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
    }

    override func tearDownWithError() throws {
        try? FileManager.default.removeItem(at: folder)
    }

    private func rows(_ devices: DevicePermissions) -> [[String: Any]] {
        devices.payload()["devices"] as? [[String: Any]] ?? []
    }

    func testDevicesAreSavedNewestFirstAndCapped() throws {
        let devices = DevicePermissions(settingsURL: settings)
        devices.seen(address: "100.64.0.1", name: "phone", at: 1)
        try devices.set(address: "100.64.0.1", off: ["input", "camera", "input"])
        for index in 2...70 { devices.seen(address: "d\(index)", name: "n", at: index) }
        XCTAssertEqual(rows(devices).count, 64)
        XCTAssertEqual(rows(devices).first?["address"] as? String, "d70")
        let reloaded = DevicePermissions(settingsURL: settings)
        XCTAssertFalse(reloaded.allows("input", address: "100.64.0.1"), "a restricted device is not forgotten")
        XCTAssertTrue(reloaded.allows("sound", address: "100.64.0.1"))
        XCTAssertTrue(reloaded.allows("input", address: nil))
        XCTAssertThrowsError(try devices.set(address: "100.64.0.1", off: ["all"]))
        XCTAssertThrowsError(try devices.set(address: "unknown", off: []))
        XCTAssertEqual(devices.payload()["can"] as? [String], ["sound", "input", "clipboard", "files"])
    }

    @MainActor
    func testRoutesEnforceWhatIsOff() async throws {
        let host = HostController(settingsURL: settings)
        host.devices.seen(address: "100.64.0.1", name: "phone")
        host.devices.seen(address: "direct", name: "Direct Network")
        func call(_ method: String, _ path: String, _ body: String = "", direct: Bool = false,
                  native: Bool = true) async -> HostResponse {
            await host.handle(HostRequest(
                method: method, path: path, body: Data(body.utf8), local: false, direct: direct,
                directToken: nil, clientIP: direct ? "192.168.1.20" : "100.64.0.1", hostHeader: "h", native: native
            ))
        }
        let change = #"{"address":"100.64.0.1","off":["clipboard","files"]}"#
        let noHeader = await call("POST", "/api/devices", change, native: false)
        XCTAssertEqual(noHeader.status, 403)
        let fromDirect = await call("GET", "/api/devices", direct: true)
        XCTAssertEqual(fromDirect.status, 403)
        let wrong = await call("POST", "/api/devices", #"{"address":"100.64.0.1","off":"files"}"#)
        XCTAssertEqual(wrong.status, 400)
        let changed = await call("POST", "/api/devices", change)
        XCTAssertEqual(changed.status, 200)

        let read = await call("GET", "/api/clipboard")
        XCTAssertEqual(read.status, 403)
        let write = await call("POST", "/api/clipboard", #"{"text":"x"}"#)
        XCTAssertEqual(write.status, 403)
        let files = await call("POST", "/api/clipboard", #"{"files":["a"]}"#)
        XCTAssertEqual(files.status, 403)
        let drop = await call("GET", "/api/drop-target")
        XCTAssertEqual(drop.status, 403)
        XCTAssertFalse(host.mayTransferFiles(clientIP: "100.64.0.1", direct: false, local: false))
        XCTAssertTrue(host.mayTransferFiles(clientIP: "100.64.0.1", direct: true, local: false))
        XCTAssertTrue(host.mayTransferFiles(clientIP: nil, direct: false, local: true))
    }
}

final class StillPictureTests: XCTestCase {
    private final class Submissions: @unchecked Sendable {
        private let lock = NSLock()
        private var list: [(stamp: Int64, key: Bool)] = []
        var all: [(stamp: Int64, key: Bool)] { lock.withLock { list } }
        func add(_ stamp: Int64, _ key: Bool) { lock.withLock { list.append((stamp, key)) } }
    }

    @MainActor
    func testAStillPictureIsEncodedFourMoreTimesThenNothing() async throws {
        let transport = try TailRTCBackend(useSystemAudioCapture: false).makeSession()
        let capture = MediaCapture(transport: transport)
        defer {
            capture.stop()
            transport.close()
        }
        let seen = Submissions()
        capture.onSubmit = { seen.add($0, $1) }
        var buffer: CVPixelBuffer?
        CVPixelBufferCreate(nil, 64, 64, kCVPixelFormatType_32BGRA, nil, &buffer)
        let image = try XCTUnwrap(buffer)
        func now() -> Int64 { Int64(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)) }

        // The first frame creates the encoder, which can take seconds: let that pass before measuring.
        capture.pushCapturedFrame(image, timestampNs: now())
        for _ in 0..<600 where seen.all.count < 5 { try await Task.sleep(for: .milliseconds(50)) }
        XCTAssertEqual(seen.all.count, 5)
        let warm = seen.all.count

        // Changes closer than 200 ms apart are never repeated.
        for _ in 0..<3 {
            capture.pushCapturedFrame(image, timestampNs: now())
            try await Task.sleep(for: .milliseconds(50))
        }
        XCTAssertEqual(seen.all.count, warm + 3)
        try await Task.sleep(for: .milliseconds(1200))
        let all = Array(seen.all.dropFirst(warm))
        XCTAssertEqual(all.count, 7)
        guard all.count == 7 else { return }
        XCTAssertGreaterThanOrEqual(all[3].stamp - all[2].stamp, 190_000_000)
        XCTAssertLessThan(all[6].stamp - all[3].stamp, 200_000_000)
        XCTAssertFalse(all.contains { $0.key })

        capture.setHeld(true)
        capture.pushCapturedFrame(image, timestampNs: now())
        try await Task.sleep(for: .milliseconds(600))
        XCTAssertEqual(seen.all.count, warm + 7, "a held session sends no picture")
    }
}
