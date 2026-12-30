import CoreImage
import CQr
import XCTest

final class QrTests: XCTestCase {
    /// Lo que lee el detector de códigos del sistema, el mismo tipo de lector que lleva un móvil.
    private func read(_ text: String) throws -> String? {
        let size = Int(QR_SIZE), margin = 4, scale = 8
        var modules = [UInt8](repeating: 0, count: size * size)
        let encoded = modules.withUnsafeMutableBytes {
            qr_encode(text, $0.baseAddress!.assumingMemoryBound(to: (
                UInt8, UInt8, UInt8, UInt8, UInt8, UInt8, UInt8, UInt8, UInt8, UInt8, UInt8, UInt8, UInt8,
                UInt8, UInt8, UInt8, UInt8, UInt8, UInt8, UInt8, UInt8, UInt8, UInt8, UInt8, UInt8, UInt8, UInt8, UInt8,
                UInt8).self))
        }
        guard encoded else { return nil }
        let side = (size + margin * 2) * scale
        var pixels = [UInt8](repeating: 255, count: side * side)
        for y in 0..<size * scale {
            for x in 0..<size * scale where modules[y / scale * size + x / scale] == 1 {
                pixels[(y + margin * scale) * side + x + margin * scale] = 0
            }
        }
        let image = CIImage(bitmapData: Data(pixels), bytesPerRow: side, size: CGSize(width: side, height: side),
                            format: .L8, colorSpace: CGColorSpace(name: CGColorSpace.linearGray))
        let detector = try XCTUnwrap(CIDetector(ofType: CIDetectorTypeQRCode, context: nil))
        return (detector.features(in: image).first as? CIQRCodeFeature)?.messageString
    }

    func testReadsConsoleAddresses() throws {
        var addresses = ["10.0.0.2", "192.168.1.50", "192.168.100.200", "255.255.255.255", "1.1.1.1"]
        addresses += (0..<60).map { "192.168.\($0 % 4).\(2 + $0 * 4)" }
        for (index, address) in addresses.enumerated() {
            let url = "http://\(address):8080/#" + String(format: "%04d", index * 151 % 10000)
            XCTAssertEqual(try read(url), url)
        }
    }

    func testRejectsTextThatDoesNotFit() throws {
        let longest = String(repeating: "a", count: Int(QR_MAX_TEXT))
        XCTAssertEqual(try read(longest), longest)
        XCTAssertNil(try read(longest + "a"))
    }
}
