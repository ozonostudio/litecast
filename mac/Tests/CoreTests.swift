import CoreMedia
import XCTest
@testable import LiteCastCore

final class H264Tests: XCTestCase {
    // Los mismos bytes que g_low_delay_sps y g_stock_pps en console/source/platform_nx.c.
    let consoleConfig = Data([
        0x00, 0x00, 0x00, 0x01, 0x67, 0x64, 0x0C, 0x20, 0xAC, 0x2B, 0x40, 0x28, 0x02, 0xDD,
        0x35, 0x01, 0x0D, 0x01, 0xE1, 0xE1, 0x10, 0x8D, 0x40,
        0x00, 0x00, 0x00, 0x01, 0x68, 0xEE, 0x3C, 0xB0,
    ])

    func testConsoleParametersDescribe720p() throws {
        let assembler = H264Assembler()
        XCTAssertNil(assembler.push(consoleConfig, timestampMicros: 0))
        let sample = assembler.push(Data([0, 0, 0, 1, 0x65, 1, 2, 3]), timestampMicros: 5)
        let format = try XCTUnwrap(sample?.formatDescription)
        XCTAssertEqual(format.dimensions.width, 1280)
        XCTAssertEqual(format.dimensions.height, 720)
    }

    func testNoFrameBeforeParameters() {
        XCTAssertNil(H264Assembler().push(Data([0, 0, 0, 1, 0x65, 1, 2, 3]), timestampMicros: 0))
    }

    func testSplitsMixedStartCodes() {
        let data = Data([0, 0, 0, 1, 0x67, 9, 0, 0, 1, 0x68, 8, 0, 0, 0, 1, 0x65, 0, 0, 3, 1])
        XCTAssertEqual(H264Assembler.splitAnnexB(data), [Data([0x67, 9]), Data([0x68, 8]), Data([0x65, 0, 0, 3, 1])])
    }
}

final class PacketTests: XCTestCase {
    private func message(_ type: UInt8, _ payload: [UInt8]) -> Data {
        Data([type, 0, 0, 0, 0, 0, 0, 0, 7, 1, 0, 0, 0, 0, 0, 0] + payload)
    }

    func testParsesMessages() {
        XCTAssertEqual(Packet(message: message(1, [9, 8])), .video(Data([9, 8]), timestamp: 263))
        XCTAssertEqual(Packet(message: message(4, [])), .ping)
        XCTAssertEqual(Packet(message: message(8, [0xFF, 0xD8])), .screen(Data([0xFF, 0xD8])))
        XCTAssertEqual(Packet(message: message(5, [1, 0, 0, 0, 0xD4, 0x0C, 0, 0])), .failure(stream: 1, code: 0xCD4))
    }

    func testIgnoresUnknownAndTruncated() {
        XCTAssertNil(Packet(message: message(99, [])))
        XCTAssertNil(Packet(message: message(5, [1])))
        XCTAssertNil(Packet(message: Data([1, 0, 0])))
    }
}

final class AudioRingTests: XCTestCase {
    private func pcm(_ frames: Int, _ value: Int16 = 16384) -> Data {
        var d = Data()
        for _ in 0..<frames { withUnsafeBytes(of: (value.littleEndian, (-value).littleEndian)) { d.append(contentsOf: $0) } }
        return d
    }

    private func read(_ ring: AudioRing, _ frames: Int) -> (got: Int, l: [Float], r: [Float]) {
        var l = [Float](repeating: 9, count: frames), r = l
        let got = l.withUnsafeMutableBufferPointer { lp in
            r.withUnsafeMutableBufferPointer { rp in ring.read(left: lp.baseAddress!, right: rp.baseAddress!, frames: frames) }
        }
        return (got, l, r)
    }

    func testWaitsForCushionThenPlays() {
        let ring = AudioRing(target: 100, limit: 300)
        ring.write(pcm(60))
        XCTAssertEqual(read(ring, 10).got, 0)
        ring.write(pcm(60))
        let out = read(ring, 10)
        XCTAssertEqual(out.got, 10)
        XCTAssertEqual(out.l, [Float](repeating: 0.5, count: 10))
        XCTAssertEqual(out.r, [Float](repeating: -0.5, count: 10))
    }

    func testBacklogIsTrimmedToTarget() {
        let ring = AudioRing(target: 100, limit: 300)
        for _ in 0..<50 { ring.write(pcm(64)); XCTAssertLessThanOrEqual(ring.queuedFrames, 300) }
    }

    func testUnderrunIsSilentAndRecovers() {
        let ring = AudioRing(target: 100, limit: 300)
        ring.write(pcm(100))
        let out = read(ring, 150)
        XCTAssertEqual(out.got, 100)
        XCTAssertEqual(out.l.last, 0)
        ring.write(pcm(50))
        XCTAssertEqual(read(ring, 10).got, 0)
        ring.write(pcm(60))
        XCTAssertEqual(read(ring, 10).got, 10)
    }

    func testOversizedWriteStaysInBounds() {
        let ring = AudioRing(target: 100, limit: 300)
        ring.write(pcm(5000))
        XCTAssertLessThanOrEqual(ring.queuedFrames, 300)
    }
}
