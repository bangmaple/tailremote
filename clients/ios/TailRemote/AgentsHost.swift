import Foundation
import WebKit

struct HostProblem: LocalizedError {
    let status: Int
    let text: String
    var errorDescription: String? { text }
}

/// Calls the agent routes of one computer, with the cookies the viewer has for it.
@MainActor
final class AgentsHost {
    let computer: Computer
    /// The cookie this computer refused. See AIWatch.refused.
    private var refused: String?

    init(_ computer: Computer) { self.computer = computer }

    nonisolated static let session: URLSession = {
        let config = URLSessionConfiguration.ephemeral
        config.httpCookieStorage = nil
        config.httpShouldSetCookies = false
        config.urlCache = nil
        config.timeoutIntervalForResource = 600
        return URLSession(configuration: config, delegate: NoRedirect(), delegateQueue: nil)
    }()

    /// The person opened the screen again, maybe after signing in.
    func again() { refused = nil }

    func get<T: Decodable>(_ path: String, _ query: [String: String] = [:], wait: Double = 15) async throws -> T {
        try decode(await call(path, query, wait: wait))
    }

    @discardableResult
    func post(_ path: String, _ body: [String: Any], wait: Double = 15) async throws -> Data {
        try await call(path, wait: wait, body: JSONSerialization.data(withJSONObject: body), type: "application/json")
    }

    func bytes(_ path: String, _ query: [String: String]) async throws -> Data { try await call(path, query, wait: 60) }

    func decode<T: Decodable>(_ data: Data) throws -> T {
        do { return try JSONDecoder().decode(T.self, from: data) } catch {
            throw HostProblem(status: 200, text: AIWatch.localized("The computer sent an answer this app does not know."))
        }
    }

    /// Saves a file on the computer and returns its path there.
    func upload(_ path: String, name: String, file: URL) async throws -> String {
        struct Reply: Decodable { let path: String }
        var request = try await self.request(path, [:], wait: 600)
        request.httpMethod = "POST"
        request.setValue("application/octet-stream", forHTTPHeaderField: "Content-Type")
        request.setValue(name.addingPercentEncoding(withAllowedCharacters: .alphanumerics), forHTTPHeaderField: "X-Filename")
        let (data, response) = try await Self.session.upload(for: request, fromFile: file)
        let reply: Reply = try decode(check(data, response, request))
        return reply.path
    }

    /// A file of the computer; nil when it is larger than the limit.
    func file(_ path: String, limit: Int64) async throws -> Data? {
        var path = path
        if path.hasPrefix("~/") {
            struct Folder: Decodable { let path: String }
            if home == nil { home = (try await get("/api/files/list") as Folder).path }
            path = (home ?? "") + path.dropFirst()
        }
        let request = try await self.request("/api/files/get", ["path": path], wait: 60)
        guard let (data, response) = try await Self.read(request, limit) else { return nil }
        return try check(data, response, request)
    }

    private var home: String?

    /// Nil when the answer is larger than the limit, also when its length was not told.
    nonisolated static func read(_ request: URLRequest, _ limit: Int64) async throws -> (Data, URLResponse)? {
        let (bytes, response) = try await session.bytes(for: request)
        guard response.expectedContentLength <= limit else { bytes.task.cancel(); return nil }
        var data = Data()
        data.reserveCapacity(Int(max(0, min(response.expectedContentLength, limit))))
        for try await byte in bytes {
            guard data.count < limit else { bytes.task.cancel(); return nil }
            data.append(byte)
        }
        return (data, response)
    }

    private func call(_ path: String, _ query: [String: String] = [:], wait: Double, body: Data? = nil, type: String? = nil) async throws -> Data {
        var request = try await self.request(path, query, wait: wait)
        if let body {
            request.httpMethod = "POST"
            request.httpBody = body
            request.setValue(type, forHTTPHeaderField: "Content-Type")
        }
        let (data, response) = try await Self.session.data(for: request)
        return try check(data, response, request)
    }

    private func request(_ path: String, _ query: [String: String], wait: Double) async throws -> URLRequest {
        var parts = URLComponents(url: computer.page(path), resolvingAgainstBaseURL: false)
        if !query.isEmpty { parts?.queryItems = query.map { URLQueryItem(name: $0.key, value: $0.value) } }
        guard let url = parts?.url, Address.sameOrigin(computer.address, url) else { throw URLError(.badURL) }
        var request = URLRequest(url: url, timeoutInterval: wait)
        request.setValue("1", forHTTPHeaderField: "X-TailRemote")
        request.setValue(AIWatch.origin(url), forHTTPHeaderField: "Origin")
        // Until this call has started WebKit, the cookie store can answer with nothing after a launch.
        _ = await WKWebsiteDataStore.default().dataRecords(ofTypes: [WKWebsiteDataTypeCookies])
        let cookie = AIWatch.cookieHeader(await WKWebsiteDataStore.default().httpCookieStore.allCookies(), for: url)
        if let refused, refused == cookie ?? "" { throw Self.signIn }
        request.setValue(cookie, forHTTPHeaderField: "Cookie")
        return request
    }

    private static var signIn: HostProblem {
        HostProblem(status: 401, text: AIWatch.localized("This computer wants you to sign in. Connect to it once, then come back."))
    }

    private func check(_ data: Data, _ response: URLResponse, _ request: URLRequest) throws -> Data {
        let status = (response as? HTTPURLResponse)?.statusCode ?? 0
        if AIWatch.refuses(status) {
            refused = request.value(forHTTPHeaderField: "Cookie") ?? ""
            throw Self.signIn
        }
        guard status == 200 else {
            let error = (try? JSONSerialization.jsonObject(with: data) as? [String: Any])?["error"] as? String
            throw HostProblem(status: status, text: error ?? String(format: AIWatch.localized("The computer answered %d."), status))
        }
        return data
    }
}
