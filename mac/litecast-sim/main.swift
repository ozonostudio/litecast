// Consola simulada: genera imagen y sonido de prueba y los sirve con el mismo server.c de la Switch.
// Uso: litecast-sim [--port N] [--web-port N] [--fps N] [--no-game SEGUNDOS] [--game-for SEGUNDOS]
//                   [--screen-error | --screen-glitch] [--code NNNNNNNN] [--choose-pads SEGUNDOS] [--one-player]
import CConsole
import CProtocol
import CoreGraphics
import CoreMedia
import CoreText
import CSimPlatform
import CVideo
import Foundation
import ImageIO
import VideoToolbox

setvbuf(stdout, nil, _IOLBF, 0)
signal(SIGPIPE, SIG_IGN)

func argument(_ name: String) -> Int? {
    guard let i = CommandLine.arguments.firstIndex(of: name), i + 1 < CommandLine.arguments.count else { return nil }
    return Int(CommandLine.arguments[i + 1])
}

let fps = argument("--fps") ?? 30
let asleepFrom = argument("--asleep-from")  // Duerme cuatro segundos
let takenFor = argument("--taken-for") ?? 0  // Los primeros segundos, otro programa ocupa la captura
let launched = nowMicros()
var taken: Bool { nowMicros() - launched < UInt64(takenFor) * 1_000_000 }

func nowMicros() -> UInt64 { DispatchTime.now().uptimeNanoseconds / 1000 }

/// Cola con espera, como la de grc:d: si nadie lee, se pierden los datos más antiguos.
final class BlockingQueue {
    private var items: [(Data, UInt64)] = []
    private let condition = NSCondition()
    private let limit: Int
    init(limit: Int) { self.limit = limit }

    func push(_ data: Data, _ ts: UInt64) {
        condition.lock()
        if items.count >= limit { items.removeFirst() }
        items.append((data, ts))
        condition.signal()
        condition.unlock()
    }

    func pop() -> (Data, UInt64) {
        condition.lock()
        defer { condition.unlock() }
        while items.isEmpty { condition.wait() }
        return items.removeFirst()
    }
}

let videoQueue = BlockingQueue(limit: fps)
let audioQueue = BlockingQueue(limit: 8)
let configLock = NSLock()
var videoConfig = Data()

@_cdecl("plat_capture_read")
public func simCaptureRead(_ stream: LcStream, _ buf: UnsafeMutableRawPointer, _ max: Int,
                           _ size: UnsafeMutablePointer<Int>, _ ts: UnsafeMutablePointer<UInt64>) -> UInt32 {
    let (data, stamp) = (stream == LcStreamVideo ? videoQueue : audioQueue).pop()
    if stream == LcStreamVideo, taken { return LC_TAKEN }
    if data.isEmpty { return LC_ASLEEP }
    guard data.count <= max else { return 0xCD4 }  // El mismo error que da la consola.
    data.copyBytes(to: buf.assumingMemoryBound(to: UInt8.self), count: data.count)
    size.pointee = data.count
    ts.pointee = stamp
    return 0
}

@_cdecl("plat_video_config")
public func simVideoConfig(_ buf: UnsafeMutableRawPointer, _ max: Int) -> Int {
    configLock.lock()
    defer { configLock.unlock() }
    guard videoConfig.count <= max else { return 0 }
    videoConfig.copyBytes(to: buf.assumingMemoryBound(to: UInt8.self), count: videoConfig.count)
    return videoConfig.count
}

/// Como la captura directa de la consola: la pantalla de HOME en JPEG, y tarda lo suyo.
@_cdecl("plat_screen_close") public func simScreenClose() {}

@_cdecl("plat_screen_read")
public func simScreenRead(_ buf: UnsafeMutableRawPointer, _ max: Int, _ size: UnsafeMutablePointer<Int>) -> UInt32 {
    if taken { return LC_TAKEN }
    if CommandLine.arguments.contains("--screen-error") { return 0x2A2 }
    let began = nowMicros()
    screenCount += 1
    if screenCount % 10 == 5, CommandLine.arguments.contains("--screen-glitch") { return 0xE0CE }
    guard let buffer = PatternEncoder.draw("HOME", screenCount) else { return 1 }
    CVPixelBufferLockBaseAddress(buffer, .readOnly)
    defer { CVPixelBufferUnlockBaseAddress(buffer, .readOnly) }
    let jpeg = NSMutableData()
    guard let ctx = CGContext(data: CVPixelBufferGetBaseAddress(buffer), width: PatternEncoder.width,
                              height: PatternEncoder.height, bitsPerComponent: 8,
                              bytesPerRow: CVPixelBufferGetBytesPerRow(buffer), space: CGColorSpaceCreateDeviceRGB(),
                              bitmapInfo: CGImageAlphaInfo.noneSkipFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue),
          let image = ctx.makeImage(),
          let out = CGImageDestinationCreateWithData(jpeg, "public.jpeg" as CFString, 1, nil) else { return 1 }
    CGImageDestinationAddImage(out, image, [kCGImageDestinationLossyCompressionQuality: 0.8] as CFDictionary)
    guard CGImageDestinationFinalize(out), jpeg.length <= max else { return 1 }
    memcpy(buf, jpeg.bytes, jpeg.length)
    size.pointee = jpeg.length
    let spent = nowMicros() - began
    if spent < 47_000 { usleep(UInt32(47_000 - spent)) }
    return 0
}

var screenCount = 0

final class PatternEncoder {
    static let width = 1280, height = 720
    private var session: VTCompressionSession!
    private var frame = 0, sinceKey = 0
    private let startCode = Data([0, 0, 0, 1])

    init() {
        VTCompressionSessionCreate(allocator: nil, width: Int32(Self.width), height: Int32(Self.height),
                                   codecType: kCMVideoCodecType_H264, encoderSpecification: nil,
                                   imageBufferAttributes: nil, compressedDataAllocator: nil,
                                   outputCallback: nil, refcon: nil, compressionSessionOut: &session)
        let properties: [CFString: Any] = [
            kVTCompressionPropertyKey_RealTime: true,
            kVTCompressionPropertyKey_ProfileLevel: kVTProfileLevel_H264_High_AutoLevel,
            kVTCompressionPropertyKey_AllowFrameReordering: false,
            kVTCompressionPropertyKey_MaxKeyFrameInterval: 4 * fps,  // Como la consola: el resto, cuando se piden
            kVTCompressionPropertyKey_AverageBitRate: 8_000_000,
            kVTCompressionPropertyKey_ExpectedFrameRate: fps,
        ]
        VTSessionSetProperties(session, propertyDictionary: properties as CFDictionary)
    }

    func encodeNext() {
        let ts = nowMicros()
        if let from = asleepFrom, (from..<from + 4).contains(Int((ts - launched) / 1_000_000)) {
            videoQueue.push(Data(), ts)
            return
        }
        guard let image = Self.draw("PRUEBA", frame) else { return }
        frame += 1
        sinceKey += 1
        let key = sinceKey >= 20 && sim_take_key_request()
        if key { sinceKey = 0 }
        VTCompressionSessionEncodeFrame(
            session, imageBuffer: image, presentationTimeStamp: CMTime(value: CMTimeValue(ts), timescale: 1_000_000),
            duration: .invalid, frameProperties: key ? [kVTEncodeFrameOptionKey_ForceKeyFrame: true] as CFDictionary : nil, infoFlagsOut: nil) { [startCode] status, _, sample in
            guard status == noErr, let sample, let block = sample.dataBuffer, let format = sample.formatDescription
            else { return }
            var config = Data()
            for i in 0..<2 {
                var ptr: UnsafePointer<UInt8>?
                var len = 0
                CMVideoFormatDescriptionGetH264ParameterSetAtIndex(
                    format, parameterSetIndex: i, parameterSetPointerOut: &ptr, parameterSetSizeOut: &len,
                    parameterSetCountOut: nil, nalUnitHeaderLengthOut: nil)
                if let ptr {
                    let set = Data(bytes: ptr, count: len)
                    config += i == 0 ? Self.lowDelay(startCode + set) : startCode + set
                }
            }
            configLock.lock()
            videoConfig = config
            configLock.unlock()

            guard let bytes = try? block.dataBytes() else { return }
            var i = 0
            while i + 4 <= bytes.count {
                let len = bytes[i..<i + 4].reduce(0) { $0 << 8 | Int($1) }
                let nal = bytes.subdata(in: i + 4 ..< i + 4 + len)
                // Como grc:d: un NAL por lectura, solo imagen.
                if [1, 5].contains(nal[0] & 0x1F) { videoQueue.push(startCode + nal, ts) }
                i += 4 + len
            }
        }
    }

    /// Lo mismo que hace la consola. Sin ello, Chrome retiene 5 fotogramas antes de mostrar el primero.
    private static func lowDelay(_ sps: Data) -> Data {
        var out = [UInt8](repeating: 0, count: 128)
        let size = sps.withUnsafeBytes {
            sps_low_delay($0.bindMemory(to: UInt8.self).baseAddress, sps.count, true, &out, out.count)
        }
        precondition(size > 0, "SPS inesperado")
        return Data(out.prefix(size))
    }

    static func draw(_ title: String, _ frame: Int) -> CVPixelBuffer? {
        var buffer: CVPixelBuffer?
        CVPixelBufferCreate(nil, Self.width, Self.height, kCVPixelFormatType_32BGRA,
                            [kCVPixelBufferCGBitmapContextCompatibilityKey: true,
                             kCVPixelBufferIOSurfacePropertiesKey: [:]] as CFDictionary, &buffer)
        guard let buffer else { return nil }
        CVPixelBufferLockBaseAddress(buffer, [])
        defer { CVPixelBufferUnlockBaseAddress(buffer, []) }
        guard let ctx = CGContext(data: CVPixelBufferGetBaseAddress(buffer), width: Self.width, height: Self.height,
                                  bitsPerComponent: 8, bytesPerRow: CVPixelBufferGetBytesPerRow(buffer),
                                  space: CGColorSpaceCreateDeviceRGB(),
                                  bitmapInfo: CGImageAlphaInfo.premultipliedFirst.rawValue
                                      | CGBitmapInfo.byteOrder32Little.rawValue) else { return nil }
        let bars: [(CGFloat, CGFloat, CGFloat)] = [(0.8, 0.8, 0.8), (0.8, 0.8, 0), (0, 0.8, 0.8), (0, 0.8, 0),
                                                   (0.8, 0, 0.8), (0.8, 0, 0), (0, 0, 0.8), (0.1, 0.1, 0.1)]
        for (i, c) in bars.enumerated() {
            ctx.setFillColor(red: c.0, green: c.1, blue: c.2, alpha: 1)
            ctx.fill(CGRect(x: i * 160, y: 0, width: 160, height: 720))
        }
        // Franja de ruido: sin ella el vídeo ocuparía mucho menos que el de un juego real.
        let base = CVPixelBufferGetBaseAddress(buffer)!
        let stride = CVPixelBufferGetBytesPerRow(buffer)
        for y in 600..<720 { arc4random_buf(base + y * stride, Self.width * 4) }
        ctx.setFillColor(red: 0, green: 0, blue: 0, alpha: 0.75)
        ctx.fill(CGRect(x: 0, y: 270, width: 1280, height: 180))
        ctx.setFillColor(red: 1, green: 1, blue: 1, alpha: 1)
        ctx.fill(CGRect(x: frame * 8 % 1280, y: 0, width: 24, height: 720))

        let text = (title + String(format: "  %05d", frame)) as CFString
        let attributed = CFAttributedStringCreate(nil, text, [
            kCTFontAttributeName: CTFontCreateWithName("Menlo-Bold" as CFString, 96, nil),
            kCTForegroundColorAttributeName: CGColor(red: 1, green: 1, blue: 1, alpha: 1),
        ] as CFDictionary)!
        ctx.textPosition = CGPoint(x: 270, y: 325)
        CTLineDraw(CTLineCreateWithAttributedString(attributed), ctx)
        return buffer
    }
}

func repeating(every seconds: Double, _ body: @escaping () -> Void) -> DispatchSourceTimer {
    let start = DispatchTime.now() + Double(argument("--no-game") ?? 0)
    let end = argument("--game-for").map { start + Double($0) }
    let timer = DispatchSource.makeTimerSource(flags: .strict, queue: DispatchQueue(label: "sim.\(seconds)", qos: .userInteractive))
    timer.schedule(deadline: start, repeating: seconds, leeway: .nanoseconds(0))
    timer.setEventHandler {
        // Al acabar el tiempo se vuelve a HOME: la grabadora deja de dar imagen.
        if let end, DispatchTime.now() > end { timer.cancel() } else { body() }
    }
    timer.resume()
    return timer
}

let encoder = PatternEncoder()
let videoTimer = repeating(every: 1.0 / Double(fps)) { encoder.encodeNext() }

var phase = 0.0
let audioTimer = repeating(every: 1024.0 / 48000) {
    var pcm = Data(capacity: 4096)
    for _ in 0..<1024 {
        let v = Int16(sin(phase) * 1600)  // La4 a volumen bajo.
        phase += 2 * .pi * 440 / 48000
        withUnsafeBytes(of: (v.littleEndian, v.littleEndian)) { pcm.append(contentsOf: $0) }
    }
    audioQueue.push(pcm, nowMicros())
}

if let code = argument("--code") { sim_code = UInt32(code) }
sim_one_player = CommandLine.arguments.contains("--one-player")
sim_choose_pads_ms = Int32((argument("--choose-pads") ?? 0) * 1000)
exit(server_run(UInt16(argument("--port") ?? Int(LC_PORT)), UInt16(argument("--web-port") ?? 0)))
