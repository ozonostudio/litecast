import CEncoder
import CVideo
import CoreMedia
import XCTest

/// Lo que se puede comprobar del codificador propio sin el chip de la consola.
final class EncoderTests: XCTestCase {
    private var headers: [UInt8] {
        var out = [UInt8](repeating: 0, count: 128)
        let size = enc_headers(&out, out.count)
        return Array(out.prefix(size))
    }

    /// Corta en unidades NAL, sin sus códigos de inicio.
    private func units(_ data: [UInt8]) -> [[UInt8]] {
        let starts = data.indices.filter { $0 + 4 <= data.count && Array(data[$0..<$0 + 4]) == [0, 0, 0, 1] }
        return zip(starts, starts.dropFirst() + [data.count]).map { Array(data[($0 + 4)..<$1]) }
    }

    func testAppleDecoderAcceptsHeaders() throws {
        let nals = units(headers)
        XCTAssertEqual(nals.map { $0[0] & 0x1F }, [7, 8])
        var format: CMVideoFormatDescription?
        let status = nals[0].withUnsafeBufferPointer { sps in
            nals[1].withUnsafeBufferPointer { pps in
                CMVideoFormatDescriptionCreateFromH264ParameterSets(
                    allocator: nil, parameterSetCount: 2, parameterSetPointers: [sps.baseAddress!, pps.baseAddress!],
                    parameterSetSizes: [sps.count, pps.count], nalUnitHeaderLength: 4, formatDescriptionOut: &format)
            }
        }
        XCTAssertEqual(status, noErr)
        let size = CMVideoFormatDescriptionGetDimensions(try XCTUnwrap(format))
        XCTAssertEqual(size.width, ENC_W)
        XCTAssertEqual(size.height, ENC_H)
    }

    func testHeadersAreLowDelay() {
        // Sin `trusted`, solo acepta un SPS que se lee entero y ya descarta el reordenado.
        let sps = [0, 0, 0, 1] + units(headers)[0]
        var out = [UInt8](repeating: 0, count: 128)
        XCTAssertGreaterThan(sps_low_delay(sps, sps.count, false, &out, out.count), 0)
    }

    func testHeadersNeedRoom() {
        var out = [UInt8](repeating: 0, count: 128)
        XCTAssertEqual(enc_headers(&out, 10), 0)
    }

    func testBlockLinearOffsets() {
        let known: [(x: UInt32, y: UInt32, at: Int)] = [
            (0, 0, 0), (15, 0, 15), (0, 1, 16), (16, 0, 32), (0, 2, 64), (32, 0, 256), (0, 8, 512), (63, 7, 511),
            (64, 0, 4 * 512), (0, 32, 20 * 4 * 512),
        ]
        for k in known {
            XCTAssertEqual(bl_offset(k.x, k.y, 1280, 4), k.at, "\(k)")
        }
        var seen = Set<Int>()
        for y in UInt32(0)..<64 { for x in UInt32(0)..<1280 { seen.insert(bl_offset(x, y, 1280, 4)) } }
        XCTAssertEqual(seen.count, 1280 * 64)
        XCTAssertEqual(seen.max(), 1280 * 64 - 1)
    }

    func testImageFitsAndMatches() {
        var image = [UInt8](repeating: 0, count: Int(ENC_W * (ENC_LUMA_ROWS + ENC_CHROMA_ROWS)))
        test_nv12(&image, 3, false)
        // La misma imagen, en el orden en que el chip guarda sus referencias
        var reference = [UInt8](repeating: 0, count: Int(ENC_W * ENC_H))
        for y in 0..<Int(ENC_H) {
            for x in 0..<Int(ENC_W) {
                reference[(y / 16 * 80 + x / 16) * 256 + y % 16 * 16 + x % 16] =
                    image[bl_offset(UInt32(x), UInt32(y), 1280, UInt32(ENC_BLOCK_GOBS))]
            }
        }
        XCTAssertEqual(enc_match(reference, 3), 9999)
        XCTAssertLessThan(enc_match(reference, 4), 2500, "Una imagen movida no puede pasar por buena")
        // Leída con otra altura de bloque sale desordenada: así se descartan las variantes equivocadas.
        for y in 0..<Int(ENC_H) {
            for x in 0..<Int(ENC_W) {
                reference[(y / 16 * 80 + x / 16) * 256 + y % 16 * 16 + x % 16] =
                    image[min(bl_offset(UInt32(x), UInt32(y), 1280, 2), image.count - 1)]
            }
        }
        XCTAssertLessThan(enc_match(reference, 3), 2500)
    }

    func testSetupLayout() {
        var setup = [UInt32](repeating: 0xFFFF_FFFF, count: Int(ENC_SETUP_SIZE) / 4)
        var variant = EncVariant()
        variant.block_height = 2
        variant.mbc_mb_size = 80
        var frame = EncFrame(idr: false, index: 5, idr_id: 1, qp: 26, bitstream_size: 0x100000)
        enc_setup(&setup, &variant, &frame)
        XCTAssertEqual(setup[0], 0xD0B7_0006)
        XCTAssertTrue(enc_is_setup(setup[0]))
        XCTAssertFalse(enc_is_setup(0))
        XCTAssertEqual(setup[0x200 / 4] & 0x7FFFF, 3600, "Bloques de 16x16 en 1280x720")
        XCTAssertEqual(setup[0x200 / 4] >> 19 & 0xFF, 26)
        XCTAssertEqual(setup[1], 719 << 16 | 1279)

        let p = setup
        frame.idr = true
        enc_setup(&setup, &variant, &frame)
        XCTAssertNotEqual(setup, p)
    }

    func testConverterSetup() {
        var config = [UInt8](repeating: 0xFF, count: Int(VIC_CONFIG_SIZE))
        var source = VicSource(width: 1280, height: 720, pitch: 5120, rows: 768, block_gobs_log2: 4, format: 31, matrix: 1)
        XCTAssertEqual(vic_setup(&config, &source), 1552)
        XCTAssertTrue(config[1552...].allSatisfy { $0 == 0 })
    }
}
