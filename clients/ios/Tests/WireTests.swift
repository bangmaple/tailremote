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
        print("OK")
    }
}
