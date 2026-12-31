// swiftc -parse-as-library TailRemote/Wire.swift Tests/WireTests.swift -o /tmp/wire && /tmp/wire
@main
struct WireTests {
    static func same<T: Equatable>(_ got: T, _ wanted: T, line: Int = #line) {
        if got != wanted { fatalError("line \(line): \(got) is not \(wanted)") }
    }

    static func main() {
        same(Wire.move(1, 0, 1, 258), [1, 1, 0, 0, 255, 255, 2, 1, 0, 0])
        same(Wire.move(0, -3, 7, 0), [1, 0, 0, 0, 255, 255, 0, 0, 0, 0])
        same(Wire.button(true, 0, Wire.right, 1, 0, 1), [2, 0, 2, 255, 255, 0, 0, 1, 0, 0, 0])
        same(Wire.wheel(0, 0, 0, 1, -2), [4, 0, 3, 0, 0, 0, 0, 0, 0, 128, 63, 0, 0, 0, 192])
        same(Wire.key(false, 2, "Tab"), [6, 2, 0, 3, 84, 97, 98])
        same(Wire.stroke(0, "Tab"), [12, 0, 0, 3, 84, 97, 98])
        same(Wire.text("ế"), [7, 3, 0, 0xE1, 0xBA, 0xBF])
        same(Wire.mods(1 << 17 | 1 << 20), Wire.shift | Wire.meta)
        same(Wire.code("a"), "KeyA")
        same(Wire.code("A"), nil)
        same([4, 29, 30, 38, 39, 58, 69, 104, 115, 231].map { Wire.code(key: $0) ?? "" },
             ["KeyA", "KeyZ", "Digit1", "Digit9", "Digit0", "F1", "F12", "F13", "F24", "MetaRight"])
        same(Wire.code(key: 500), nil)
        let telex = Wire.Change("tieng", "tiếng")
        same([telex.erase, telex.type.unicodeScalars.count], [3, 3])
        same(Wire.Change("ab", "abc").type, "c")
        same(Wire.Change("a😀", "a😁").erase, 1)
        same(Wire.Change("abc", "").erase, 3)
        same(Wire.pad(1, Wire.Pad(buttons: 0x1002, triggers: [1, 0.5], sticks: [0, 1, -1, 2])),
             [0x24, 1, 1, 2, 0x10, 255, 128, 0, 0, 255, 127, 1, 128, 255, 127])
        same(Wire.pad(2, nil), [0x24, 2] + [UInt8](repeating: 0, count: 13))
        // Leaning to the right by 45 degrees.
        same(Wire.pen(.down, 0, 1, pressure: 0.5, height: .pi / 4, turn: 0, 7), [9, 1, 0, 0, 255, 255, 0, 128, 45, 0, 0, 0, 0, 0, 0, 0, 7, 0, 0, 0])
        same(Wire.pen(.move, 0, 0, pressure: 2, height: .pi / 2, turn: 1, 1), [9, 2, 0, 0, 0, 0, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0])
        let film = Wire.film(258, 1280, 720, [UInt8](repeating: 5, count: 16001))
        same(film.map(\.count), [16009, 10])
        same(film[1], [0x22, 2, 1, 1, 2, 0, 5, 208, 2, 5])
        same(Wire.film(0, 1, 1, [UInt8](repeating: 0, count: 64 * 16000 + 1)).count, 0)
        let file: [UInt8] = [3, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0x61, 0x62, 1, 0, 0x63]
        same(Wire.files([0x13, 1, 0] + file).map { [$0.name, $0.token] }, [["c", "ab"]])
        same(Wire.files([0x13, 2, 0] + file).count, 0)
        same(Wire.files([0x13, 255]).count, 0)
        print("OK")
    }
}
