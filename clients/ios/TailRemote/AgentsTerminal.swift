import SwiftUI
import UIKit

/// The agent's own screen, with the keys a phone does not have.
struct TerminalScreen: View {
    @StateObject private var terminal: Terminal
    @Environment(\.scenePhase) private var scenePhase

    init(chat: AgentChat) { _terminal = StateObject(wrappedValue: Terminal(chat)) }

    private let keys: [(label: String, icon: String?, text: String)] = [
        ("Esc", nil, "\u{1B}"), ("Tab", nil, "\t"), ("Shift Tab", nil, "\u{1B}[Z"), ("Ctrl C", nil, "\u{3}"),
        ("Up", "arrow.up", "\u{1B}[A"), ("Down", "arrow.down", "\u{1B}[B"), ("Left", "arrow.left", "\u{1B}[D"), ("Right", "arrow.right", "\u{1B}[C"),
        ("Enter", "return", "\r"),
    ]

    var body: some View {
        TerminalView(terminal: terminal)
            .overlay(alignment: .top) {
                if let problem = terminal.problem {
                    Text(problem).font(.footnote).foregroundStyle(.white).padding(10)
                        .background(Color.red.opacity(0.85), in: RoundedRectangle(cornerRadius: 10)).padding(8)
                }
            }
            .safeAreaInset(edge: .bottom, spacing: 0) {
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 6) {
                        Button { terminal.typing.toggle() } label: { key { Image(systemName: terminal.typing ? "keyboard.chevron.compact.down" : "keyboard") } }
                            .accessibilityLabel(words("Keyboard"))
                        Button { terminal.control.toggle() } label: { key(terminal.control) { Text("Ctrl") } }
                            .accessibilityAddTraits(terminal.control ? .isSelected : [])
                        ForEach(keys, id: \.label) { item in
                            Button { terminal.type(item.text) } label: { key { if let icon = item.icon { Image(systemName: icon) } else { Text(item.label) } } }
                                .accessibilityLabel(item.label)
                        }
                    }
                    .padding(.horizontal, 8).padding(.vertical, 6)
                }
                .background(Color.agentPage)
            }
            .background(Color(uiColor: TerminalGrid.back))
            .task(id: scenePhase == .background) { if scenePhase != .background { await terminal.run() } }
    }

    private func key(_ on: Bool = false, @ViewBuilder _ content: () -> some View) -> some View {
        content().font(.system(size: 14, weight: .medium)).frame(minWidth: 28, minHeight: 24).padding(.horizontal, 8).padding(.vertical, 8)
            .foregroundStyle(on ? Color.white : .ink)
            .background(on ? Color(red: 0.15, green: 0.39, blue: 0.92) : Color.agentRaised, in: RoundedRectangle(cornerRadius: 10))
    }
}

@MainActor
final class Terminal: ObservableObject {
    struct Screen: Decodable, Equatable { let screen: String, x: Int?, y: Int?, cols: Int?, rows: Int? }

    let chat: AgentChat
    @Published private(set) var screen: Screen?
    @Published private(set) var problem: String?
    @Published var typing = false
    /// The next letter goes out with Ctrl.
    @Published var control = false
    private(set) var lines: [[TerminalRun]] = []
    private var queue = ""
    private var sending = false
    private var size: (cols: Int, rows: Int)?
    private var told: (cols: Int, rows: Int)?

    init(_ chat: AgentChat) { self.chat = chat }

    /// A window elsewhere keeps its size; here it is only looked at.
    var isOwn: Bool { chat.session?.terminal == true }
    private var path: String { "/api/agents/sessions/\(chat.id)/terminal" }

    func run() async {
        told = nil
        while !Task.isCancelled {
            await look()
            try? await Task.sleep(nanoseconds: problem == nil ? 200_000_000 : 2_000_000_000)
        }
    }

    private func look() async {
        do {
            if isOwn, let size, told.map({ $0 != size }) ?? true {
                try await chat.host.post(path, ["cols": size.cols, "rows": size.rows])
                told = size
            }
            let new: Screen = try await chat.host.get(path)
            if new != screen {
                lines = TerminalText.parse(new.screen)
                screen = new
            }
            if problem != nil { problem = nil }
        } catch { if !AgentChat.cancelled(error) { problem = error.localizedDescription } }
    }

    func fits(cols: Int, rows: Int) { size = (min(max(cols, 20), 400), min(max(rows, 5), 200)) }

    /// One request at a time, so that letters arrive in the order they were typed.
    func type(_ text: String) {
        var text = text
        if control, let first = text.uppercased().unicodeScalars.first, (0x40...0x5F).contains(first.value) {
            text = String(UnicodeScalar(UInt8(first.value & 0x1F))) + text.dropFirst()
        }
        control = false
        queue += text
        guard !sending else { return }
        sending = true
        Task {
            defer { sending = false }
            while !queue.isEmpty {
                let part = String(queue.prefix(500))
                queue.removeFirst(part.count)
                do { try await chat.input(part) } catch {
                    problem = error.localizedDescription
                    queue = ""
                }
            }
        }
    }
}

private struct TerminalView: UIViewRepresentable {
    @ObservedObject var terminal: Terminal

    func makeUIView(context: Context) -> TerminalScroll { TerminalScroll(terminal) }
    func updateUIView(_ view: TerminalScroll, context: Context) {
        view.show()
        if terminal.typing != view.grid.isFirstResponder {
            // Not during this update: becoming first responder changes the state that it draws.
            Task { @MainActor in _ = terminal.typing ? view.grid.becomeFirstResponder() : view.grid.resignFirstResponder() }
        }
    }
}

private final class TerminalScroll: UIScrollView {
    let terminal: Terminal
    let grid: TerminalGrid
    private var started = false

    init(_ terminal: Terminal) {
        self.terminal = terminal
        grid = TerminalGrid(terminal)
        super.init(frame: .zero)
        backgroundColor = TerminalGrid.back
        contentInsetAdjustmentBehavior = .never
        indicatorStyle = .white
        addSubview(grid)
        addGestureRecognizer(UITapGestureRecognizer(target: self, action: #selector(tap)))
    }
    required init?(coder: NSCoder) { fatalError() }

    @objc private func tap() { terminal.typing = true }

    override func layoutSubviews() {
        super.layoutSubviews()
        let cell = TerminalGrid.cell(12)
        if bounds.width > 0 { terminal.fits(cols: Int((bounds.width - 8) / cell.width), rows: Int(bounds.height / cell.height)) }
        arrange()
    }

    func show() {
        arrange()
        grid.setNeedsDisplay()
    }

    private func arrange() {
        guard bounds.width > 0, let screen = terminal.screen else { return }
        let cols = max(screen.cols ?? 80, 1), rows = max(screen.rows ?? terminal.lines.count, terminal.lines.count, 1)
        let wide = TerminalGrid.cell(100).width / 100
        grid.size = terminal.isOwn ? 12 : min(max((bounds.width - 8) / CGFloat(cols) / wide, 9), 14)
        let cell = TerminalGrid.cell(grid.size)
        let new = CGSize(width: ceil(CGFloat(cols) * cell.width) + 8, height: ceil(CGFloat(rows) * cell.height))
        let low = contentOffset.y >= contentSize.height - bounds.height - 4
        guard new != contentSize || grid.frame.size != new else { return }
        grid.frame = CGRect(origin: .zero, size: new)
        contentSize = new
        // The input of the agent is at the bottom.
        if low || !started { contentOffset.y = max(0, new.height - bounds.height) }
        started = true
    }
}

/// Draws the cells and takes the keys.
final class TerminalGrid: UIView, UIKeyInput {
    static let back = UIColor(red: 0.035, green: 0.035, blue: 0.043, alpha: 1)
    private static let ink = UIColor(red: 0.894, green: 0.894, blue: 0.906, alpha: 1)

    static func cell(_ size: CGFloat) -> CGSize {
        let font = UIFont.monospacedSystemFont(ofSize: size, weight: .regular)
        return CGSize(width: ("M" as NSString).size(withAttributes: [.font: font]).width, height: ceil(font.lineHeight))
    }

    private let terminal: Terminal
    var size: CGFloat = 12

    init(_ terminal: Terminal) {
        self.terminal = terminal
        super.init(frame: .zero)
        backgroundColor = Self.back
        contentMode = .redraw
        isAccessibilityElement = true
        accessibilityLabel = words("Terminal")
        accessibilityTraits = .updatesFrequently
    }
    required init?(coder: NSCoder) { fatalError() }

    override var accessibilityValue: String? {
        get { terminal.lines.map { $0.map(\.text).joined().trimmingCharacters(in: .whitespaces) }.filter { !$0.isEmpty }.joined(separator: "\n") }
        set {}
    }

    private static func colour(_ colour: TerminalRun.Colour, _ standard: UIColor) -> UIColor {
        let hex: Int
        switch colour {
        case .standard: return standard
        case .palette(let n): hex = TerminalText.palette(n)
        case .rgb(let n): hex = n
        }
        return UIColor(red: CGFloat(hex >> 16 & 255) / 255, green: CGFloat(hex >> 8 & 255) / 255, blue: CGFloat(hex & 255) / 255, alpha: 1)
    }

    override func draw(_ rect: CGRect) {
        guard let context = UIGraphicsGetCurrentContext() else { return }
        let cell = Self.cell(size)
        let fonts = [UIFont.Weight.regular, .bold].map { UIFont.monospacedSystemFont(ofSize: size, weight: $0) }
        for (row, line) in terminal.lines.enumerated() {
            let y = CGFloat(row) * cell.height
            guard y < rect.maxY, y + cell.height > rect.minY else { continue }
            for run in line {
                let look = run.look
                var ink = Self.colour(look.text, Self.ink), back = Self.colour(look.back, Self.back)
                if look.inverse { swap(&ink, &back) }
                let place = CGRect(x: 4 + CGFloat(run.column) * cell.width, y: y, width: CGFloat(run.width) * cell.width, height: cell.height)
                if look.inverse || look.back != .standard {
                    back.setFill()
                    context.fill(place)
                }
                if run.text == " " && !look.underline { continue }
                var style: [NSAttributedString.Key: Any] = [.font: fonts[look.bold ? 1 : 0], .foregroundColor: look.dim ? ink.withAlphaComponent(0.6) : ink]
                if look.italic { style[.obliqueness] = 0.15 }
                if look.underline { style[.underlineStyle] = NSUnderlineStyle.single.rawValue }
                if look.strike { style[.strikethroughStyle] = NSUnderlineStyle.single.rawValue }
                (run.text as NSString).draw(at: place.origin, withAttributes: style)
            }
        }
        if let x = terminal.screen?.x, let y = terminal.screen?.y {
            Self.ink.withAlphaComponent(0.55).setFill()
            context.fill(CGRect(x: 4 + CGFloat(x) * cell.width, y: CGFloat(y) * cell.height, width: cell.width, height: cell.height))
        }
    }

    // MARK: Keys

    var hasText: Bool { true }
    var autocorrectionType: UITextAutocorrectionType = .no
    var autocapitalizationType: UITextAutocapitalizationType = .none
    var spellCheckingType: UITextSpellCheckingType = .no
    var smartQuotesType: UITextSmartQuotesType = .no
    var smartDashesType: UITextSmartDashesType = .no
    var keyboardAppearance: UIKeyboardAppearance = .dark
    override var canBecomeFirstResponder: Bool { true }

    override func becomeFirstResponder() -> Bool {
        let done = super.becomeFirstResponder()
        if terminal.typing != done { terminal.typing = done }
        return done
    }
    override func resignFirstResponder() -> Bool {
        let done = super.resignFirstResponder()
        if done, terminal.typing { terminal.typing = false }
        return done
    }

    func insertText(_ text: String) { terminal.type(text.replacingOccurrences(of: "\n", with: "\r")) }
    func deleteBackward() { terminal.type("\u{7F}") }

    override func pressesBegan(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        let special: [UIKeyboardHIDUsage: String] = [
            .keyboardEscape: "\u{1B}", .keyboardTab: "\t", .keyboardUpArrow: "\u{1B}[A", .keyboardDownArrow: "\u{1B}[B",
            .keyboardRightArrow: "\u{1B}[C", .keyboardLeftArrow: "\u{1B}[D", .keyboardHome: "\u{1B}[H", .keyboardEnd: "\u{1B}[F",
            .keyboardPageUp: "\u{1B}[5~", .keyboardPageDown: "\u{1B}[6~", .keyboardDeleteForward: "\u{1B}[3~",
        ]
        var rest = presses
        for press in presses {
            guard let key = press.key else { continue }
            if var text = special[key.keyCode] {
                if key.keyCode == .keyboardTab, key.modifierFlags.contains(.shift) { text = "\u{1B}[Z" }
                terminal.type(text)
                rest.remove(press)
            } else if key.modifierFlags.contains(.control), let letter = key.charactersIgnoringModifiers.first {
                terminal.control = true
                terminal.type(String(letter))
                rest.remove(press)
            }
        }
        if !rest.isEmpty { super.pressesBegan(rest, with: event) }
    }
}
