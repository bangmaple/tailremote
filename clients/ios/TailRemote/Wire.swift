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
