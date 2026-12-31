// Se conecta a una consola (real o simulada), decodifica el vídeo y resume lo que llega, sin ventana.
// Uso: litecast-probe IP [SEGUNDOS] [PUERTO] [captura.png]
import CoreImage
import Foundation
import LiteCastCore
import VideoToolbox

setvbuf(stdout, nil, _IOLBF, 0)
let args = CommandLine.arguments
guard args.count > 1 else {
    print("Uso: litecast-probe IP [SEGUNDOS] [PUERTO] [captura.png]")
    exit(2)
}
let seconds = args.count > 2 ? Double(args[2]) ?? 5 : 5
let port = args.count > 3 ? UInt16(args[3]) ?? 8080 : 8080
let snapshot = args.count > 4 ? args[4] : nil

let assembler = H264Assembler()
var decoder: VTDecompressionSession?
var decoderFormat: CMVideoFormatDescription?
var videoBytes = 0, videoPackets = 0, audioBytes = 0, pings = 0, decodeErrors = 0, connections = 0
var screens = 0, screenBytes = 0, badScreens = 0, afterScreen = 0  // afterScreen: vídeos tras una captura que no empiezan en clave
var lastWasScreen = false
var lastImage: CVImageBuffer?
var size = CGSize.zero
var delays: [Double] = []
var steadyDelays: [Double] = []  // Sin el primer segundo, en el que se vacía lo que la consola tenía en cola.
let began = DispatchTime.now()
let results = NSLock()

func decode(_ sample: CMSampleBuffer, timestamp: UInt64) {
    guard let format = sample.formatDescription else { return }
    if decoder == nil || !CMFormatDescriptionEqual(format, otherFormatDescription: decoderFormat) {
        decoder.map(VTDecompressionSessionInvalidate)
        decoder = nil
        VTDecompressionSessionCreate(allocator: nil, formatDescription: format, decoderSpecification: nil,
                                     imageBufferAttributes: nil, outputCallback: nil, decompressionSessionOut: &decoder)
        decoderFormat = format
    }
    guard let decoder else { return }
    VTDecompressionSessionDecodeFrame(decoder, sampleBuffer: sample, flags: [], infoFlagsOut: nil) { status, _, image, _, _ in
        results.lock()
        defer { results.unlock() }
        guard status == noErr, let image else { decodeErrors += 1; return }
        lastImage = image
        size = CVImageBufferGetDisplaySize(image)
        let now = DispatchTime.now().uptimeNanoseconds
        let delay = (Double(now / 1000) - Double(timestamp)) / 1000
        delays.append(delay)
        if now - began.uptimeNanoseconds > 1_000_000_000 { steadyDelays.append(delay) }
    }
}

let client = StreamClient(host: args[1], port: port) { event in
    switch event {
    case .connecting: break
    case .connected: connections += 1; assembler.reset(); print("conectado")
    case .disconnected(let why): print("desconectado: \(why)")
    case .packet(.config(let data)): _ = assembler.push(data, timestampMicros: 0)
    case .packet(.video(let data, let ts)):
        if lastWasScreen, data.count > 4, data[data.startIndex + 4] & 0x1F != 5 { afterScreen += 1 }
        lastWasScreen = false
        videoPackets += 1
        videoBytes += data.count
        if let sample = assembler.push(data, timestampMicros: ts) { decode(sample, timestamp: ts) }
    case .packet(.screen(let data)):
        screens += 1
        screenBytes += data.count
        lastWasScreen = true
        if CIImage(data: data)?.extent.size != CGSize(width: 1280, height: 720) { badScreens += 1 }
    case .packet(.audio(let data, _)): audioBytes += data.count
    case .packet(.ping): pings += 1
    case .packet(.full): break
    case .full: print("consola llena")
    case .packet(.failure(let stream, let code)): print(String(format: "error de captura %u: 0x%x", stream, code))
    }
}
client.start()
Thread.sleep(forTimeInterval: seconds)
client.stop()
client.queue.sync {}
decoder.map { _ = VTDecompressionSessionWaitForAsynchronousFrames($0) }

results.lock()
let sorted = steadyDelays.sorted()
print("conexiones: \(connections)  paquetes de vídeo: \(videoPackets)  decodificados: \(delays.count)  errores: \(decodeErrors)")
print(String(format: "resolución: %.0fx%.0f  %.1f fps  %.1f Mbps", size.width, size.height,
             Double(delays.count) / seconds, Double(videoBytes) * 8 / seconds / 1e6))
print(String(format: "audio: %.2f s recibidos  pings: %d", Double(audioBytes) / 4 / 48000, pings))
print("capturas de pantalla: \(screens)  malas: \(badScreens)  saltos sin clave: \(afterScreen)  KB cada una: \(screenBytes / 1024 / max(screens, 1))")
if !sorted.isEmpty, args[1] == "127.0.0.1" {
    // Solo tiene sentido con el simulador: comparte reloj con este proceso.
    print(String(format: "retraso captura→decodificado: mediana %.1f ms, p95 %.1f ms",
                 sorted[sorted.count / 2], sorted[sorted.count * 95 / 100]))
}
if let snapshot, let lastImage {
    try CIContext().writePNGRepresentation(of: CIImage(cvImageBuffer: lastImage), to: URL(fileURLWithPath: snapshot),
                                           format: .RGBA8, colorSpace: CGColorSpace(name: CGColorSpace.sRGB)!)
}
exit(delays.isEmpty && screens == 0 ? 1 : 0)
