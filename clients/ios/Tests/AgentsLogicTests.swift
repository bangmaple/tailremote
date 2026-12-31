// Run on a Mac: xcrun swiftc clients/ios/TailRemote/AgentsLogic.swift clients/ios/Tests/AgentsLogicTests.swift -o /tmp/agents-logic && /tmp/agents-logic
import Foundation

enum AIWatch { static func localized(_ key: String) -> String { key } }

@main enum AgentsLogicTests {
    static var failed = 0
    static func equal<T: Equatable>(_ got: T, _ want: T, _ name: String, line: Int = #line) {
        if got != want { failed += 1; print("FAIL line \(line) \(name): \(got) is not \(want)") }
    }
    static func messages(_ json: String) -> [AgentMessage] { try! JSONDecoder().decode([AgentMessage].self, from: Data(json.utf8)) }

    static func main() {
        rewind(); pictures(); markdown(); previews(); commands(); sessions(); terminal()
        print(failed == 0 ? "OK" : "\(failed) failed"); exit(failed == 0 ? 0 : 1)
    }

    static func pictures() {
        let rows = AgentRules.rows(messages(#"[{"role":"assistant","text":"","tools":["Read"],"at":1,"documents":["/a.pdf"],"pictures":[]},{"role":"assistant","text":"","tools":["Read"],"at":2,"pictures":[{"at":3,"n":0}]},{"role":"assistant","text":"done","at":4}]"#))
        equal(rows.count, 2, "steps without text join")
        equal(rows[0].message.documents ?? [], ["/a.pdf"], "documents of joined steps")
        equal(rows[0].message.pictures ?? [], [AgentPicture(at: 3, n: 0)], "pictures of joined steps")
    }

    static func rewind() {
        let rows = AgentRules.rows(messages(#"[{"role":"user","text":"Reply only: one","at":1},{"role":"assistant","text":"one","at":2},{"role":"user","text":"Reply only: two","at":3},{"role":"assistant","text":"two","at":4},{"role":"user","text":"Reply only: three","at":5},{"role":"assistant","text":"three","at":6}]"#))
        func at(_ shown: String, _ draft: String = "") -> Int? {
            AgentRules.rewound(AgentScreen(line: nil, question: nil, choices: nil, conversation: "\n Claude Code v2.1.358\n\n\(shown)\n", draft: draft), rows)
        }
        equal(at("❯ Reply only: one\n\n● one", " Reply only: two \n"), 3, "draft and screen")
        equal(at("❯ Reply only: two\n\n● two"), 5, "screen only")
        equal(at("", "Reply only: one"), 1, "everything taken back")
        equal(at("❯ Reply only: three\n\n● three", "Reply only: two"), nil, "nothing taken back")
        equal(at("❯ something else"), nil, "unknown screen")
        equal(at(""), nil, "empty screen")
        equal(AgentRules.rewound(AgentScreen(line: nil, question: nil, choices: nil, conversation: "", draft: ""), []), nil, "no rows")
    }

    static func markdown() {
        equal(AgentRules.blocks("# Title\n\nUse `a*b`\nnext\n- one\n```js\n# <b>\n```\n| a | b |\n|---|---|\n| 1 | 2 |\n---\n```\nopen"),
              [.heading("Title"), .paragraph("Use `a*b`\nnext"), .item(mark: "•", depth: 0, text: "one"), .code("# <b>"),
               .table([["a", "b"], ["1", "2"]]), .line, .code("open")], "blocks")
        equal(AgentRules.spans("Use `a*b` and **bold** [x](https://a.b/c) [y](javascript:z)"),
              [.text("Use "), .code("a*b"), .text(" and "), .bold("bold"), .text(" "), .link("x", URL(string: "https://a.b/c")!), .text(" [y](javascript:z)")], "spans")
    }

    static func previews() {
        func files(_ text: String) -> [String] { AgentRules.files(text, in: "/work") }
        equal(files("See `docs/a b.png` and /tmp/x.PDF, then ~/r.docx."), ["/work/docs/a b.png", "/tmp/x.PDF", "~/r.docx"], "paths between words")
        equal(files("- /home/me/Bảng lỗi.xlsx\n- /home/me/Bảng lỗi.xlsx\n[plan](file:///a/b%20c.pdf)"), ["/home/me/Bảng lỗi.xlsx", "/a/b c.pdf"], "lines and links, once")
        equal(files("https://a.b/c.png `https://a.b/d.pdf` index.html `src/index.html` a.pngx /x/page.html"), ["/x/page.html"], "no addresses, no code talk")
        equal(files("@shots/1.png"), ["/work/shots/1.png"], "mention")
        equal(AgentRules.links("Look: https://a.b/c, (https://a.b/c) [x](https://d.e/f?g=1).\n```\ncurl https://code.x/y\n```\nhttps://user:pw@h.i/ https://localhost/ https://j.k/" + String(repeating: "x", count: 200)).map(\.absoluteString), ["https://a.b/c", "https://d.e/f?g=1"], "links")
        for (text, paths) in [("Look", ["/a/b c.png", "/d.pdf"]), ("", ["/a.png"])] {
            let back = AgentRules.withoutFiles(AgentRules.withFiles(text, paths))
            equal(back.text, text, "text without files"); equal(back.files, paths, "files")
        }
        equal(AgentRules.withoutFiles("Attached files: none").text, "Attached files: none", "just words")
    }

    static func commands() {
        let list = AgentRules.tidy(messages(#"[{"role":"user","text":"<command-name>/effort</command-name>\n<command-args>high</command-args>"},{"role":"user","text":"<local-command-stdout>\u001b[1mSet\u001b[22m it</local-command-stdout>"},{"role":"user","text":"<local-command-caveat>x</local-command-caveat>"},{"role":"user","text":"say <command-name>"},{"role":"user","text":"[Request interrupted by user for tool use]"}]"#))
        equal(list.map { $0.role + ":" + ($0.text ?? "") }, ["user:/effort high", "output:Set it", "user:say <command-name>", "output:Interrupted"], "tidy")
        let said = #"{"role":"user","text":"x","time":"2026-01-10T"#
        equal(AgentRules.turnStart(messages("[\(said)09:00:00Z\"},{\"role\":\"done\",\"ms\":1},\(said)10:01:00Z\"},\(said)10:02:00.000Z\"}]")), AgentRules.date("2026-01-10T10:01:00Z"), "turn start")
        equal(AgentRules.turnStart(messages("[\(said)09:00:00Z\"},{\"role\":\"done\",\"ms\":1}]")), nil, "no turn")
        equal([4.4, 91.3, 7500].map(AgentRules.duration), ["4s", "1m 31s", "2h 5m"], "duration")
        equal(AgentRules.withFiles("Look", []), "Look", "no files")
    }

    static func sessions() {
        let now = Date()
        func session(_ id: String, _ status: String, _ days: Double, agent: String = "claude") -> String {
            #"{"id":"\#(id)","agent":"\#(agent)","title":"\#(id.prefix(1))","cwd":"/a","updated":\#(Int(now.timeIntervalSince1970 - days * 86400)),"status":"\#(status)","terminal":false}"#
        }
        let a = "a0000000-0000-4000-8000-000000000000", b = "b0000000-0000-4000-8000-000000000000"
        let json = "[\(session(b, "closed", 40)),\(session(a, "busy", 0)),\(session("../x", "busy", 0)),\(session(a, "busy", 0, agent: "other"))]"
        let list = AgentRules.clean(try! JSONDecoder().decode([AgentSession].self, from: Data(json.utf8)))
        equal(list.map(\.id), [b, a], "ids and agents that must not go into request paths")
        equal(AgentRules.groups(list, now: now).map { "\($0.label) \($0.sessions.count)" }, ["Running 1", "Older 1"], "groups")
        // Claude Code asks whether it may trust a folder before the conversation counts as running.
        let asking = session(a, "closed", 3).replacingOccurrences(of: #""terminal":false"#, with: #""terminal":true"#)
        equal(try! JSONDecoder().decode(AgentSession.self, from: Data(asking.utf8)).running, true, "a terminal of ours runs")
        equal(list.first?.running, false, "closed")
    }

    static func terminal() {
        let lines = TerminalText.parse("\u{1b}[1;31mred\u{1b}[0m 漢x\n\u{1b}[38;2;1;2;3mrgb")
        equal(lines.count, 2, "lines")
        equal(lines[0].first?.look.text, .palette(1), "colour")
        equal(lines[0].first?.look.bold, true, "bold")
        equal(lines[1].first?.look.text, .rgb(0x010203), "rgb")
        equal(lines[0].map(\.width).reduce(0, +), 7, "a wide character takes two columns")
        equal(TerminalText.width("漢"), 2, "wide")
    }
}
