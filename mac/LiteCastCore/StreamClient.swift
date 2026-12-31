import CProtocol
import Foundation
import Network

/// Conexión con la consola. Reconecta sola hasta que se llama a `stop()`.
/// Los eventos llegan en `queue`.
public final class StreamClient {
    public let queue = DispatchQueue(label: "litecast.client", qos: .userInteractive)
    private let host: String
    private let port: UInt16
    private let handler: (StreamEvent) -> Void
    private var connection: NWConnection?
    private var watchdog: DispatchSourceTimer?
    private var lastActivity = DispatchTime.now()
    private var stopped = false

    /// La consola manda un ping por segundo: este silencio significa que se apagó o perdió el wifi.
    private static let silenceLimit = 5.0
    private static let retryDelay = 1.5

    public init(host: String, port: UInt16 = UInt16(LC_PORT), handler: @escaping (StreamEvent) -> Void) {
        self.host = host
        self.port = port
        self.handler = handler
    }

    public func start() {
        queue.async { self.connect() }
    }

    public func stop() {
        queue.async {
            self.stopped = true
            self.teardown()
        }
    }

    private func connect() {
        guard !stopped else { return }
        handler(.connecting)

        guard let url = URL(string: "ws://\(host):\(port)/ws") else {
            stopped = true
            handler(.disconnected("Dirección no válida"))
            return
        }
        let tcp = NWProtocolTCP.Options()
        tcp.noDelay = true
        let params = NWParameters(tls: nil, tcp: tcp)
        let ws = NWProtocolWebSocket.Options()
        ws.maximumMessageSize = Int(LC_SCREEN_MAX) + 1024
        params.defaultProtocolStack.applicationProtocols.insert(ws, at: 0)
        let conn = NWConnection(to: .url(url), using: params)
        connection = conn
        lastActivity = .now()
        conn.stateUpdateHandler = { [weak self, weak conn] state in
            guard let self, let conn, conn === self.connection else { return }
            switch state {
            case .ready:
                self.lastActivity = .now()
                self.handler(.connected)
                self.receive(conn)
            case .failed(let error):
                self.drop("\(error.localizedDescription)")
            default:
                break
            }
        }
        conn.start(queue: queue)

        let timer = DispatchSource.makeTimerSource(queue: queue)
        timer.schedule(deadline: .now() + 1, repeating: 1)
        timer.setEventHandler { [weak self] in
            guard let self else { return }
            let silence = Double(DispatchTime.now().uptimeNanoseconds - self.lastActivity.uptimeNanoseconds) / 1e9
            if silence > Self.silenceLimit { self.drop("La consola no responde") }
        }
        timer.resume()
        watchdog = timer
    }

    private func receive(_ conn: NWConnection) {
        conn.receiveMessage { [weak self] data, context, _, error in
            guard let self, conn === self.connection else { return }
            guard let data, error == nil, context?.isFinal != true else {
                self.drop(error?.localizedDescription ?? "La consola cerró la conexión")
                return
            }
            self.lastActivity = .now()
            switch Packet(message: data) {
            case .full:
                self.stopped = true
                self.teardown()
                self.handler(.full)
                return
            case let packet?:
                self.handler(.packet(packet))
            case nil:
                break
            }
            self.receive(conn)
        }
    }

    private func drop(_ reason: String) {
        guard connection != nil else { return }
        teardown()
        guard !stopped else { return }
        handler(.disconnected(reason))
        queue.asyncAfter(deadline: .now() + Self.retryDelay) { [weak self] in self?.connect() }
    }

    private func teardown() {
        watchdog?.cancel()
        watchdog = nil
        connection?.cancel()
        connection = nil
    }
}
