import CProtocol
import Foundation

public enum StreamEvent {
    case connecting
    case connected
    /// El cliente reconecta solo.
    case disconnected(String)
    /// La consola ya atiende a su máximo de receptores; el cliente deja de reintentar.
    case full
    case packet(Packet)
}

public enum Packet: Equatable {
    case video(Data, timestamp: UInt64)
    case audio(Data, timestamp: UInt64)
    case config(Data)
    /// La pantalla en JPEG, mientras no hay vídeo.
    case screen(Data)
    case ping
    case full
    case failure(stream: UInt32, code: UInt32)

    /// Interpreta un mensaje. Devuelve nil si es de un tipo desconocido, para poder ampliar el protocolo.
    public init?(message: Data) {
        guard message.count >= MemoryLayout<LcHeader>.size else { return nil }
        let header = message.withUnsafeBytes { $0.loadUnaligned(as: LcHeader.self) }
        let timestamp = UInt64(littleEndian: header.timestamp_us)
        let payload = message.subdata(in: message.startIndex + MemoryLayout<LcHeader>.size ..< message.endIndex)
        switch Int(UInt32(littleEndian: header.type)) {
        case LC_PKT_VIDEO: self = .video(payload, timestamp: timestamp)
        case LC_PKT_AUDIO: self = .audio(payload, timestamp: timestamp)
        case LC_PKT_CONFIG: self = .config(payload)
        case LC_PKT_SCREEN: self = .screen(payload)
        case LC_PKT_PING: self = .ping
        case LC_PKT_FULL: self = .full
        case LC_PKT_ERROR where payload.count >= MemoryLayout<LcError>.size:
            let e = payload.withUnsafeBytes { $0.loadUnaligned(as: LcError.self) }
            self = .failure(stream: UInt32(littleEndian: e.stream), code: UInt32(littleEndian: e.code))
        default: return nil
        }
    }
}
