import CCode
import JavaScriptCore
import XCTest

/// El código lo calcula la consola en C y lo deshace la página en JavaScript: tienen que entenderse.
final class CodeTests: XCTestCase {
    private func page() throws -> JSContext {
        let root = URL(fileURLWithPath: #filePath).deletingLastPathComponent().appendingPathComponent("../../docs/index.html")
        let html = try String(contentsOf: root, encoding: .utf8)
        let start = try XCTUnwrap(html.range(of: "<script>")).upperBound
        let end = try XCTUnwrap(html.range(of: "</script>")).lowerBound
        let context = try XCTUnwrap(JSContext())
        context.evaluateScript(String(html[start..<end]))
        XCTAssertNil(context.exception)
        return context
    }

    private func ip(_ a: UInt32, _ b: UInt32, _ c: UInt32, _ d: UInt32) -> UInt32 { a << 24 | b << 16 | c << 8 | d }

    private func text(_ ip: UInt32) -> String {
        [24, 16, 8, 0].map { String(ip >> $0 & 255) }.joined(separator: ".")
    }

    func testPageRecoversTheAddress() throws {
        let decode = try XCTUnwrap(page().objectForKeyedSubscript("addressOf"))
        var addresses = [ip(192, 168, 0, 0), ip(192, 168, 1, 50), ip(192, 168, 255, 255), ip(172, 16, 0, 1),
                         ip(172, 31, 255, 254), ip(10, 0, 0, 0), ip(10, 0, 255, 255), ip(10, 1, 0, 0), ip(10, 16, 255, 255)]
        addresses += (UInt32(0)..<3000).map { ip(192, 168, $0 % 256, $0 * 7 % 256) }
        addresses += (UInt32(0)..<3000).map { ip(10, 0, 0, 0) + $0 * 371 }
        for (key, address) in addresses.enumerated() {
            let code = String(format: "%08u", connect_code(address, UInt32(key) &* 2654435761))
            XCTAssertEqual(code.count, 8)
            XCTAssertEqual(decode.call(withArguments: [code])?.toString(), text(address))
        }
    }

    func testEveryAddressAndKeyHasItsOwnCode() {
        let codes = Set((UInt32(0)..<2000).flatMap { host in (UInt32(0)..<100).map { connect_code(ip(192, 168, 0, 0) + host * 32, $0) } })
        XCTAssertEqual(codes.count, 200_000)
        XCTAssertEqual(Set((UInt32(0)..<1000).map { connect_code(ip(10, 0, 0, 5), $0) }).count, 20)
    }

    func testWithoutAHomeAddressTheCodeOnlyServesToPlay() throws {
        let decode = try XCTUnwrap(page().objectForKeyedSubscript("addressOf"))
        for address in [ip(8, 8, 8, 8), ip(0, 0, 0, 0), ip(127, 0, 0, 1), ip(172, 32, 0, 1), ip(192, 169, 0, 1), ip(10, 17, 0, 1)] {
            let code = connect_code(address, 123_456)
            XCTAssertLessThan(code, 100_000_000)
            XCTAssertNotEqual(code, connect_code(address, 123_457))
            XCTAssertTrue(decode.call(withArguments: [String(format: "%08u", code)])?.isNull ?? false)
        }
    }

    func testTyposAreAlwaysNoticed() throws {
        let decode = try XCTUnwrap(page().objectForKeyedSubscript("addressOf"))
        let homes = (UInt32(0)..<30).flatMap { [ip(192, 168, $0 % 3, 2 + $0 * 8), ip(10, $0 / 2, 0, 1 + $0), ip(172, 16 + $0 % 16, $0, 9)] }
        for home in homes {
            let right = Array(String(format: "%08u", connect_code(home, home)))
            var wrong: [[Character]] = []
            for place in 0..<8 {
                for digit in "0123456789" where digit != right[place] {
                    var code = right
                    code[place] = digit
                    wrong.append(code)
                }
                if place < 7, right[place] != right[place + 1] {
                    var code = right
                    code.swapAt(place, place + 1)
                    wrong.append(code)
                }
            }
            for code in wrong {
                let result = decode.call(withArguments: [String(code)])
                XCTAssertTrue(result?.isNull ?? false, String(code))
            }
        }
    }

    func testPageRejectsAnythingElse() throws {
        let decode = try XCTUnwrap(page().objectForKeyedSubscript("addressOf"))
        for text in ["", "1234", "123456789", "abcdefgh", "1234 5678"] {
            XCTAssertTrue(decode.call(withArguments: [text])?.isNull ?? false, text)
        }
    }

    func testReadableText() {
        var out = [CChar](repeating: 0, count: 10)
        connect_code_text(1234567, &out)
        XCTAssertEqual(String(cString: out), "0123 4567")
    }
}

final class SleepTests: XCTestCase {
    /// Una pregunta cada 250 ms; devuelve lo que se contestó a cada una.
    private func ask(_ watch: inout SleepWatch, _ state: UInt32, sound: Bool, ms: UInt32, now: inout UInt32) -> [Bool] {
        (0..<ms / 250).map { _ in
            now &+= 250
            return sleep_watch(&watch, state, sound, now)
        }
    }

    func testNothingIsAssumedUntilSoundIsHeard() {
        var watch = SleepWatch(), now: UInt32 = 0
        for state: UInt32 in [3, 0, 4, 3] {
            XCTAssertFalse(ask(&watch, state, sound: false, ms: 5000, now: &now).contains(true))
        }
    }

    func testSleepsAndWakesAtOnce() {
        var watch = SleepWatch(), now = UInt32.max - 3000  // El reloj da la vuelta por el medio.
        XCTAssertFalse(ask(&watch, 3, sound: true, ms: 5000, now: &now).contains(true))
        for state: UInt32 in [2, 0, 4] {
            XCTAssertFalse(ask(&watch, state, sound: false, ms: 60000, now: &now).contains(false))
            XCTAssertFalse(ask(&watch, 3, sound: false, ms: 5000, now: &now).contains(true))
        }
    }

    func testLastSoundDoesNotKeepItAwake() {
        var watch = SleepWatch(), now: UInt32 = 0
        _ = ask(&watch, 3, sound: true, ms: 5000, now: &now)
        _ = ask(&watch, 4, sound: true, ms: 750, now: &now)
        XCTAssertFalse(ask(&watch, 4, sound: false, ms: 5000, now: &now).contains(false))
    }

    func testSoundCorrectsAMistake() {
        var watch = SleepWatch(), now: UInt32 = 0
        _ = ask(&watch, 3, sound: true, ms: 5000, now: &now)
        XCTAssertEqual(ask(&watch, 1, sound: true, ms: 2000, now: &now).filter { $0 }.count, 4)
        XCTAssertFalse(ask(&watch, 1, sound: false, ms: 5000, now: &now).contains(true))
    }

    func testStrangeStateIsNotSleep() {
        var watch = SleepWatch(), now: UInt32 = 0
        _ = ask(&watch, 3, sound: true, ms: 5000, now: &now)
        XCTAssertFalse(ask(&watch, 0xFFFF_FFFF, sound: false, ms: 5000, now: &now).contains(true))
    }
}
