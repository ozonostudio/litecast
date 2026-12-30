import CVideo
import XCTest

final class SpsTests: XCTestCase {
    /// El SPS que emite la consola, y el mismo con max_num_reorder_frames = 0 y max_dec_frame_buffering = 1.
    static let stock: [UInt8] = [0, 0, 0, 1, 0x67, 0x64, 0x0C, 0x20, 0xAC, 0x2B, 0x40, 0x28, 0x02, 0xDD, 0x35, 0x01, 0x0D, 0x01, 0xE0, 0x80]
    static let lowDelay: [UInt8] = stock.dropLast(2) + [0xE1, 0xE1, 0x10, 0x8D, 0x40]

    private func convert(_ sps: [UInt8], trusted: Bool = false, max: Int = 128) -> [UInt8] {
        var out = [UInt8](repeating: 0, count: 128)
        let size = sps_low_delay(sps, sps.count, trusted, &out, max)
        return Array(out.prefix(size))
    }

    func testStockHeader() {
        XCTAssertEqual(convert(Self.stock), Self.lowDelay)
    }

    func testDoingItTwiceChangesNothing() {
        XCTAssertEqual(convert(Self.lowDelay), Self.lowDelay)
    }

    /// La de serie más los datos de ritmo (60 por segundo), como podría traerla un juego con cabecera propia.
    func testHeaderWithTimingInfo() {
        let head = bits(Self.stock.dropFirst(5)).prefix(107)  // Hasta timing_info_present_flag
        let timing = "1" + word(1) + word(120) + "1" + "00" + "0"
        let expected = nal(head + timing + "1" + "111" + "000010001000010001" + "1" + "010" + "1")
        XCTAssertEqual(convert(nal(head + timing + "0" + "1")), expected)
    }

    func testHeaderWithoutVui() {
        let head = bits(Self.stock.dropFirst(5)).prefix(71)
        let expected = nal(head + "1" + "00000000" + "1" + "111" + "000010001000010001" + "1" + "010" + "1")
        XCTAssertEqual(convert(nal(head + "0" + "1")), expected)
    }

    func testReorderingHeaderIsLeftAlone() {
        // Baseline 16x16 con pic_order_cnt_type 0: puede reordenar, salvo que se sepa que no.
        let sps = nal("01000010" + "00000000" + "00011110" + "1" + "1" + "1" + "1" + "010" + "0" + "1" + "1" + "1" + "1" + "0" + "0" + "1")
        XCTAssertEqual(convert(sps), [])
        XCTAssertFalse(convert(sps, trusted: true).isEmpty)
    }

    func testDamagedOrTooBigIsRejected() {
        for size in 0..<Self.stock.count - 1 { _ = convert(Array(Self.stock.prefix(size))) }
        XCTAssertEqual(convert(Array(Self.stock.prefix(12))), [])
        XCTAssertEqual(convert(Self.stock, max: 22), [])
        XCTAssertEqual(convert([0, 0, 0, 1, 0x68] + Self.stock.dropFirst(5)), [])
    }

    private func word(_ n: Int) -> String {
        let s = String(n, radix: 2)
        return String(repeating: "0", count: 32 - s.count) + s
    }

    private func bits(_ bytes: ArraySlice<UInt8>) -> String {
        bytes.map { b in (0..<8).map { b >> (7 - $0) & 1 == 1 ? "1" : "0" }.joined() }.joined()
    }

    private func nal(_ bits: String) -> [UInt8] {
        let all = Array(bits + String(repeating: "0", count: (8 - bits.count % 8) % 8))
        var out: [UInt8] = [0, 0, 0, 1, 0x67], zeros = 0
        for i in stride(from: 0, to: all.count, by: 8) {
            let byte = UInt8(String(all[i..<i + 8]), radix: 2)!
            if zeros >= 2 && byte <= 3 { out.append(3); zeros = 0 }
            out.append(byte)
            zeros = byte == 0 ? zeros + 1 : 0
        }
        return out
    }
}
