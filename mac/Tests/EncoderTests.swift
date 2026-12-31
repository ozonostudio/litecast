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
        test_nv12(&image, 3)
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
                    image[min(bl_offset(UInt32(x), UInt32(y), 1280, 4), image.count - 1)]
            }
        }
        XCTAssertLessThan(enc_match(reference, 3), 2500)
    }

    private func setup(idr: Bool, index: UInt32) -> [UInt32] {
        var out = [UInt32](repeating: 0xFFFF_FFFF, count: Int(ENC_SETUP_SIZE) / 4)
        var frame = EncFrame(idr: idr, index: index, idr_id: 1, qp: 26, bitstream_size: 0x100000)
        enc_setup(&out, &frame)
        return out
    }

    /// Las posiciones y los valores son los que se leyeron de la grabadora en la consola real, con la prueba 0.2.
    func testSetupLayout() {
        let p = setup(idr: false, index: 6)
        XCTAssertEqual(p[0], 0xD0B7_0006)
        XCTAssertEqual(p[1], 719 << 16 | 1279)
        XCTAssertEqual(p[0x64 / 4], 0x1449_2064, "SPS")
        XCTAssertEqual(p[0x170 / 4], 3600, "Un solo trozo por fotograma")
        XCTAssertEqual(p[0x17C / 4], 12 << 16 | 6, "Número y orden del fotograma")
        XCTAssertEqual(Array(p[(0x18C / 4)..<(0x1A0 / 4)]), [0x300, 0x600, 0x400, 0x500, 706_560])
        XCTAssertEqual(p[0x1A8 / 4], 0x90, "Fotograma P de referencia")
        XCTAssertEqual(p[0x300 / 4], 3600 | 26 << 19)
        XCTAssertEqual(p[0x604 / 4], 0x0800_4001, "Límite de movimiento, izquierda y arriba")
        XCTAssertEqual(setup(idr: true, index: 0)[0x1A8 / 4], 0x9C, "IDR de referencia")
    }

    /// En la consola real, 2 acompaña a fotogramas perfectos.
    func testFrameStatus() {
        var status = EncStatus(error: 2, ucode_error: 0, bits: 104_888, cycles: 0, intra: 3600, inter: 0, qp: 26)
        XCTAssertTrue(enc_ok(&status))
        status.error = 1
        XCTAssertFalse(enc_ok(&status))
        status = EncStatus(error: 2, ucode_error: 7, bits: 104_888, cycles: 0, intra: 3600, inter: 0, qp: 26)
        XCTAssertFalse(enc_ok(&status))
        status = EncStatus()
        XCTAssertFalse(enc_ok(&status), "Sin datos")
    }

    /// Lo que hace el chip con la conversión, deducido de la prueba 0.2: con sus números da justo lo que midió la consola.
    private func convert(_ config: [UInt8], _ linear: Bool, _ rgb: [Int]) -> [Int] {
        // La conversión es lo único que no está a cero en su sitio: 128 bits de la primera capa.
        let at = try! XCTUnwrap(matrixOffset(config, linear))
        func bits(_ from: Int, _ count: Int) -> Int {
            (0..<count).reduce(0) { $0 | Int(config[at + (from + $1) / 8] >> UInt8((from + $1) % 8) & 1) << $1 }
        }
        func signed(_ from: Int) -> Int { let v = bits(from, 20); return v >= 1 << 19 ? v - (1 << 20) : v }
        let shift = bits(60, 4), starts = [0, 64, 128, 192]
        let rows = (0..<3).map { row in starts.map { signed($0 + row * 20) } }
        let input = rgb.map { $0 * 4 + $0 / 64 }
        let out = rows.map { r in min(1023, max(0, ((zip(r, input).map(*).reduce(0, +) >> shift) + r[3]) >> 8)) >> 2 }
        return [out[0], out[2], out[1]]
    }

    private func matrixOffset(_ config: [UInt8], _ linear: Bool) -> Int? {
        var plain = [UInt8](repeating: 0, count: Int(VIC_CONFIG_SIZE))
        var source = VicSource(width: 1280, height: 720, pitch: 5120, rows: 768, linear: linear, block_gobs_log2: 4,
                               cache_width: 2, format: 31, to_yuv: false)
        vic_setup(&plain, &source)
        return zip(config, plain).enumerated().first { $0.element.0 != $0.element.1 }.map { $0.offset & ~15 }
    }

    func testConverterSetup() {
        var config = [UInt8](repeating: 0xFF, count: Int(VIC_CONFIG_SIZE))
        for linear in [false, true] {
            var source = VicSource(width: 1280, height: 720, pitch: 5120, rows: 768, linear: linear, block_gobs_log2: 4,
                                   cache_width: 2, format: 31, to_yuv: true)
            XCTAssertEqual(vic_setup(&config, &source), 1552)
            XCTAssertTrue(config[1552...].allSatisfy { $0 == 0 })
            for x in stride(from: UInt32(80), to: 1280, by: 160) {
                var rgba = [UInt8](repeating: 0, count: 4), yuv = [UInt8](repeating: 0, count: 3)
                test_rgba(x, 90, 0, &rgba)
                test_yuv(x, 90, 0, &yuv)
                for (got, want) in zip(convert(config, linear, rgba.prefix(3).map(Int.init)), yuv) {
                    XCTAssertEqual(got, Int(want), accuracy: 2, "En filas: \(linear), barra \(x / 160)")
                }
            }
        }
    }

    // MARK: Calidad según la red

    /// Codifica `frames` imágenes igual de complejas (`cost`: bits con QP 0) y devuelve los bits por segundo.
    private func stream(_ rate: inout EncRate, cost: Float, frames: Int, highest: inout Float) -> Float {
        var total: Float = 0
        for _ in 0..<frames {
            let qp = enc_rate_qp(&rate, false)
            let bits = cost / exp2(Float(qp) / 6)
            enc_rate_done(&rate, false, qp, UInt32(bits))
            total += bits
            highest = max(highest, bits)
        }
        return total / Float(frames) * Float(ENC_RATE_FPS)
    }

    func testRateReachesTheTarget() {
        var rate = EncRate(), highest: Float = 0
        enc_rate_init(&rate, 12_000_000)
        XCTAssertEqual(rate.bitrate, 6e6, accuracy: 1e5)  // Empieza a media calidad, para no atascar el wifi
        _ = stream(&rate, cost: 8e6, frames: 60 * 40, highest: &highest)
        let speed = stream(&rate, cost: 8e6, frames: 300, highest: &highest)
        XCTAssertEqual(speed, 12e6, accuracy: 2e6)
    }

    func testRateRecoversFromASuddenChange() {
        var rate = EncRate(), highest: Float = 0
        enc_rate_init(&rate, 12_000_000)
        _ = stream(&rate, cost: 2e5, frames: 300, highest: &highest)
        XCTAssertEqual(rate.qp, ENC_QP_MIN)  // Imagen quieta: la mejor calidad
        highest = 0
        let speed = stream(&rate, cost: 1.5e7, frames: 60, highest: &highest)
        XCTAssertLessThan(speed, 12e6 * 1.4)
        XCTAssertLessThan(highest, 2.5e6)    // El primero cabe en un paquete
        XCTAssertGreaterThan(rate.qp, 30)
    }

    func testRateLowersForSlowReceivers() {
        var rate = EncRate(), highest: Float = 0
        enc_rate_init(&rate, 12_000_000)
        _ = stream(&rate, cost: 8e6, frames: 60 * 40, highest: &highest)
        enc_rate_slow(&rate)
        enc_rate_slow(&rate)  // Seguidas cuentan como una
        XCTAssertEqual(rate.bitrate, 12e6 * 0.7, accuracy: 1e5)
        for _ in 0..<40 {
            _ = stream(&rate, cost: 8e6, frames: 30, highest: &highest)
            enc_rate_slow(&rate)
        }
        XCTAssertGreaterThanOrEqual(rate.bitrate, 3e6)
        XCTAssertLessThan(rate.bitrate, 3.5e6)
        // Con lo que ya se atascó no se vuelve a probar enseguida, pero al final se recupera del todo.
        _ = stream(&rate, cost: 8e6, frames: 60 * 30, highest: &highest)
        XCTAssertLessThan(rate.bitrate, 7e6)
        _ = stream(&rate, cost: 8e6, frames: 60 * 120, highest: &highest)
        XCTAssertEqual(rate.bitrate, 12e6, accuracy: 1e5)
    }

    func testOneStallDoesNotComeBackToTheRateThatStalled() {
        var rate = EncRate(), highest: Float = 0
        enc_rate_init(&rate, 12_000_000)
        _ = stream(&rate, cost: 8e6, frames: 60 * 40, highest: &highest)
        enc_rate_slow(&rate)
        _ = stream(&rate, cost: 8e6, frames: 60 * 15, highest: &highest)
        XCTAssertGreaterThan(rate.bitrate, 10e6)
        XCTAssertLessThan(rate.bitrate, 11.8e6)
    }

    func testKeyFramesFitTheirBudget() {
        var rate = EncRate(), highest: Float = 0
        enc_rate_init(&rate, 12_000_000)
        let keyCost: Float = 6e7
        enc_rate_done(&rate, true, 30, UInt32(keyCost / exp2(5)))
        _ = stream(&rate, cost: 8e6, frames: 240, highest: &highest)
        let qp = enc_rate_qp(&rate, true)
        XCTAssertLessThanOrEqual(keyCost / exp2(Float(qp) / 6), 12e6 / 60 * 4)
        XCTAssertLessThanOrEqual(qp, ENC_QP_MAX)
    }

    func testLimitChangesQualityWithoutStartingOver() {
        var rate = EncRate()
        enc_rate_init(&rate, 12_000_000)
        for _ in 0..<120 { enc_rate_done(&rate, false, enc_rate_qp(&rate, false), 200_000) }
        let cost = rate.cost
        enc_rate_limit(&rate, 6_000_000)
        XCTAssertEqual(rate.max_bitrate, 6_000_000)
        XCTAssertEqual(rate.bitrate, 6_000_000)
        XCTAssertEqual(rate.cost, cost)
        enc_rate_limit(&rate, 100)  // Nunca por debajo del mínimo
        XCTAssertEqual(rate.max_bitrate, 3_000_000)
    }
}
