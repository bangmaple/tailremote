import Foundation

/// The input messages of a session, and the names keys have in them (those of the browser's KeyboardEvent.code).
enum Wire {
    static let shift: UInt8 = 1, control: UInt8 = 2, alt: UInt8 = 4, meta: UInt8 = 8
    static let left: UInt8 = 0, middle: UInt8 = 1, right: UInt8 = 2

    private static func bytes<T: FixedWidthInteger>(_ value: T) -> [UInt8] { withUnsafeBytes(of: value.littleEndian) { Array($0) } }

    /// Places are 0 to 1 across the display.
    private static func place(_ x: Double, _ y: Double) -> [UInt8] {
        [x, y].flatMap { bytes(UInt16((min(max($0, 0), 1) * 65535).rounded())) }
    }

    static func move(_ mods: UInt8, _ x: Double, _ y: Double, _ number: UInt32) -> [UInt8] {
        [1, mods] + place(x, y) + bytes(number)
    }

    static func button(_ down: Bool, _ mods: UInt8, _ button: UInt8, _ x: Double, _ y: Double, _ number: UInt32) -> [UInt8] {
        [down ? 2 : 3, mods, button] + place(x, y) + bytes(number)
    }

    /// In pixels, at a place.
    static func wheel(_ mods: UInt8, _ x: Double, _ y: Double, _ dx: Double, _ dy: Double) -> [UInt8] {
        [4, mods, 3] + place(x, y) + bytes(Float(dx).bitPattern) + bytes(Float(dy).bitPattern)
    }

    static func key(_ down: Bool, _ mods: UInt8, repeated: Bool = false, _ code: String) -> [UInt8] {
        [down ? 5 : 6, mods, repeated ? 1 : 0, UInt8(code.utf8.count)] + code.utf8
    }

    /// Down and up in one message, so a stall of the network makes no repeats. Linux hosts only.
    static func stroke(_ mods: UInt8, _ code: String) -> [UInt8] {
        [12, mods, 0, UInt8(code.utf8.count)] + code.utf8
    }

    static func text(_ text: String) -> [UInt8] {
        let part = text.utf8.prefix(Int(UInt16.max))
        return [7] + bytes(UInt16(part.count)) + part
    }

    /// Triggers are 0 to 1, sticks -1 to 1 with up and right positive: left x, left y, right x, right y.
    struct Pad {
        var buttons: UInt16 = 0
        var triggers: [Float] = [0, 0]
        var sticks: [Float] = [0, 0, 0, 0]
    }

    /// A game controller. Without a state it is gone.
    static func pad(_ place: Int, _ pad: Pad?) -> [UInt8] {
        let now = pad ?? Pad()
        return [0x24, UInt8(place), pad == nil ? 0 : 1] + bytes(now.buttons) + now.triggers.map { UInt8((min(max($0, 0), 1) * 255).rounded()) }
            + now.sticks.flatMap { bytes(Int16((min(max($0, -1), 1) * 32767).rounded())) }
    }

    enum Pen: UInt8 { case away = 0, down = 1, move = 2, up = 3 }

    /// `height` is the angle to the glass and `turn` the one on it, both in radians.
    static func pen(_ phase: Pen, _ x: Double, _ y: Double, pressure: Double, height: Double, turn: Double, _ number: UInt32) -> [UInt8] {
        let tilt = [cos(turn), sin(turn)].flatMap { bytes(Int16((atan2($0, tan(height)) * 180 / .pi).rounded())) }
        return [9, phase.rawValue] + place(x, y) + bytes(UInt16((min(max(pressure, 0), 1) * 65535).rounded())) + tilt + [0, 0, 0, 0] + bytes(number)
    }

    /// A picture of the camera in parts. None when it is too large to send.
    static func film(_ number: UInt16, _ width: UInt16, _ height: UInt16, _ picture: [UInt8]) -> [[UInt8]] {
        let size = 16000, parts = (picture.count + size - 1) / size
        guard parts <= 64 else { return [] }
        return (0..<parts).map { part in
            let head: [UInt8] = [0x22] + bytes(number) + [UInt8(part), UInt8(parts)]
            return head + bytes(width) + bytes(height) + picture[(part * size)..<min(picture.count, (part + 1) * size)]
        }
    }

    static let filmEnd: [UInt8] = [0x22, 0, 0, 0, 0]

    /// Files the computer has just copied: their names, and what to ask for them with.
    static func files(_ data: [UInt8]) -> [(name: String, token: String)] {
        var at = 1, found: [(name: String, token: String)] = []
        func take(_ count: Int) -> ArraySlice<UInt8>? {
            guard count <= data.count - at else { return nil }
            defer { at += count }
            return data[at..<at + count]
        }
        func text() -> String? {
            guard let size = take(2) else { return nil }
            return take(Int(size.first!) | Int(size.last!) << 8).map { String(decoding: $0, as: UTF8.self) }
        }
        guard data.first == 0x13, let count = take(2) else { return [] }
        for _ in 0..<(Int(count.first!) | Int(count.last!) << 8) {
            guard take(8) != nil, let token = text(), let name = text() else { return [] }
            found.append((name, token))
        }
        return found
    }

    /// From the raw value of UIKeyModifierFlags.
    static func mods(_ flags: Int) -> UInt8 {
        (flags & 1 << 17 != 0 ? shift : 0) | (flags & 1 << 18 != 0 ? control : 0) | (flags & 1 << 19 != 0 ? alt : 0) | (flags & 1 << 20 != 0 ? meta : 0)
    }

    /// The key that types a character without Shift on a US keyboard.
    static func code(_ typed: Unicode.Scalar) -> String? {
        switch typed {
        case "a"..."z": return "Key" + String(typed).uppercased()
        case "0"..."9": return "Digit" + String(typed)
        case " ": return "Space"
        case "\n": return "Enter"
        case "\t": return "Tab"
        case "-": return "Minus"
        case "=": return "Equal"
        case "[": return "BracketLeft"
        case "]": return "BracketRight"
        case "\\": return "Backslash"
        case ";": return "Semicolon"
        case "'": return "Quote"
        case "`": return "Backquote"
        case ",": return "Comma"
        case ".": return "Period"
        case "/": return "Slash"
        default: return nil
        }
    }

    /// The name of a hardware key, from the raw value of UIKeyboardHIDUsage.
    static func code(key: Int) -> String? {
        switch key {
        case 4...29: return "Key" + String(UnicodeScalar(UInt8(65 + key - 4)))
        case 30...38: return "Digit\(key - 29)"
        case 39: return "Digit0"
        case 58...69: return "F\(key - 57)"
        case 89...97: return "Numpad\(key - 88)"
        case 98: return "Numpad0"
        case 104...115: return "F\(key - 91)"
        default: return names[key]
        }
    }

    private static let names = [
        40: "Enter", 41: "Escape", 42: "Backspace", 43: "Tab", 44: "Space", 45: "Minus", 46: "Equal", 47: "BracketLeft", 48: "BracketRight",
        49: "Backslash", 50: "Backslash", 51: "Semicolon", 52: "Quote", 53: "Backquote", 54: "Comma", 55: "Period", 56: "Slash", 57: "CapsLock",
        70: "PrintScreen", 71: "ScrollLock", 72: "Pause", 73: "Insert", 74: "Home", 75: "PageUp", 76: "Delete", 77: "End", 78: "PageDown",
        79: "ArrowRight", 80: "ArrowLeft", 81: "ArrowDown", 82: "ArrowUp", 83: "NumLock", 84: "NumpadDivide", 85: "NumpadMultiply",
        86: "NumpadSubtract", 87: "NumpadAdd", 88: "NumpadEnter", 99: "NumpadDecimal", 100: "IntlBackslash", 101: "ContextMenu",
        224: "ControlLeft", 225: "ShiftLeft", 226: "AltLeft", 227: "MetaLeft", 228: "ControlRight", 229: "ShiftRight", 230: "AltRight", 231: "MetaRight",
    ]

    /// What to erase and type so that the text before the cursor becomes the new one. Input methods rewrite words (Telex).
    struct Change: Equatable {
        let erase: Int
        let type: String

        init(_ old: String, _ new: String) {
            let before = Array(old.unicodeScalars), after = Array(new.unicodeScalars)
            let same = zip(before, after).prefix { $0 == $1 }.count
            erase = before.count - same
            var rest = String.UnicodeScalarView()
            rest.append(contentsOf: after[same...])
            type = String(rest)
        }
    }
}
