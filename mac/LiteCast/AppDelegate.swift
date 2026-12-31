import AppKit
import CProtocol
import LiteCastCore

final class AppDelegate: NSObject, NSApplicationDelegate, NSWindowDelegate, NSMenuItemValidation {
    private static let hostKey = "host"
    private static let statsKey = "stats"

    private var window: NSWindow!
    private let video = VideoView()
    private let form = NSStackView()
    private let hostField = NSTextField()
    private let status = NSTextField(labelWithString: "")
    private let statusPill = NSVisualEffectView()

    private let audio = AudioPlayer()
    private let assembler = H264Assembler()  // Solo se usa en la cola del cliente.
    private var client: StreamClient?
    private var showingScreen = false  // Solo se usa en la cola del cliente.
    private var awake: NSObjectProtocol?
    private var ticker: Timer?
    private var showStats = UserDefaults.standard.bool(forKey: statsKey)

    // Contadores que escribe el hilo de red y lee la interfaz una vez por segundo.
    private let countersLock = NSLock()
    private var frames = 0
    private var bytes = 0
    private var connected = false
    private var problem: String?

    // MARK: Ciclo de vida

    func applicationDidFinishLaunching(_ notification: Notification) {
        buildMenu()
        buildWindow()
        if let i = CommandLine.arguments.firstIndex(of: "--host"), i + 1 < CommandLine.arguments.count {
            hostField.stringValue = CommandLine.arguments[i + 1]
            connect(nil)
        }
        NSApp.activate(ignoringOtherApps: true)
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }

    // MARK: Conexión

    @objc private func connect(_ sender: Any?) {
        let host = hostField.stringValue.trimmingCharacters(in: .whitespaces)
        guard !host.isEmpty else { return NSSound.beep() }
        UserDefaults.standard.set(host, forKey: Self.hostKey)
        disconnect(nil)

        form.isHidden = true
        window.makeFirstResponder(video)
        audio.start()
        awake = ProcessInfo.processInfo.beginActivity(
            options: [.userInitiated, .idleDisplaySleepDisabled, .latencyCritical], reason: "Mostrando la consola")
        setProblem("Conectando con \(host)…")

        let client = StreamClient(host: host) { [weak self] in self?.handle($0) }
        self.client = client
        client.start()
        ticker = Timer.scheduledTimer(withTimeInterval: 1, repeats: true) { [weak self] _ in self?.tick() }
        tick()
    }

    @objc private func disconnect(_ sender: Any?) {
        client?.stop()
        client = nil
        ticker?.invalidate()
        ticker = nil
        audio.stop()
        video.clear()
        if let awake { ProcessInfo.processInfo.endActivity(awake) }
        awake = nil
        form.isHidden = false
        statusPill.isHidden = true
        window.title = "LiteCast"
    }

    /// Llega en la cola del cliente.
    private func handle(_ event: StreamEvent) {
        switch event {
        case .connecting:
            break
        case .connected:
            assembler.reset()
            audio.ring.reset()
            countersLock.withLock { connected = true; problem = nil }
        case .disconnected(let why):
            countersLock.withLock { connected = false; problem = "\(why). Reintentando…" }
        case .full:
            countersLock.withLock { connected = false; problem = "Ya hay demasiados dispositivos viendo esta consola" }
        case .packet(.config(let data)):
            _ = assembler.push(data, timestampMicros: 0)
        case .packet(.video(let data, let ts)):
            if let sample = assembler.push(data, timestampMicros: ts) { video.show(sample) }
            if showingScreen { video.show(screen: nil) }
            showingScreen = false
            countersLock.withLock { frames += 1; bytes += data.count; problem = nil }
        case .packet(.screen(let data)):
            video.show(screen: data)
            showingScreen = true
            countersLock.withLock { frames += 1; bytes += data.count; problem = nil }
        case .packet(.audio(let data, _)):
            audio.ring.write(data)
        case .packet(.ping), .packet(.full):
            break
        case .packet(.failure(_, let code)):
            setProblem(code == LC_TAKEN ? "Otra app captura la pantalla de la consola. Si usas Remote Play, apágalo."
                       : String(format: "La consola no pudo capturar (error 0x%X)", code))
        }
    }

    private func setProblem(_ text: String?) {
        countersLock.withLock { problem = text }
    }

    private func tick() {
        let (frames, bytes, connected, problem) = countersLock.withLock {
            defer { self.frames = 0; self.bytes = 0 }
            return (self.frames, self.bytes, self.connected, self.problem)
        }
        var text = problem
        if text == nil, connected, frames == 0 {
            text = "Conectado. Esperando la imagen de la consola…"
        }
        if text == nil, showStats {
            text = String(format: "%d fps · %.1f Mbps · audio en cola %d ms",
                          frames, Double(bytes) * 8 / 1e6, audio.ring.queuedFrames / 48)
        }
        status.stringValue = text ?? ""
        statusPill.isHidden = text == nil
    }

    // MARK: Ventana

    private func buildWindow() {
        window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 960, height: 540),
                          styleMask: [.titled, .closable, .miniaturizable, .resizable],
                          backing: .buffered, defer: false)
        window.title = "LiteCast"
        window.isReleasedWhenClosed = false
        window.delegate = self
        window.contentAspectRatio = NSSize(width: 16, height: 9)
        window.contentMinSize = NSSize(width: 640, height: 360)
        window.collectionBehavior = [.fullScreenPrimary]
        window.appearance = NSAppearance(named: .darkAqua)
        window.contentView = video

        let title = NSTextField(labelWithString: "Dirección IP de la consola")
        title.font = .systemFont(ofSize: 17, weight: .semibold)
        let hint = NSTextField(labelWithString: "La ves en la consola: Ajustes › Internet › Estado de la conexión")
        hint.textColor = .secondaryLabelColor
        hostField.placeholderString = "192.168.1.50"
        hostField.stringValue = UserDefaults.standard.string(forKey: Self.hostKey) ?? ""
        hostField.controlSize = .large
        hostField.font = .monospacedDigitSystemFont(ofSize: 15, weight: .regular)
        hostField.setAccessibilityLabel("Dirección IP de la consola")
        hostField.target = self
        hostField.action = #selector(connect(_:))
        (hostField.cell as? NSTextFieldCell)?.sendsActionOnEndEditing = false
        let button = NSButton(title: "Conectar", target: self, action: #selector(connect(_:)))
        button.controlSize = .large
        button.bezelStyle = .rounded
        button.bezelColor = .controlAccentColor
        let row = NSStackView(views: [hostField, button])
        hostField.widthAnchor.constraint(equalToConstant: 220).isActive = true

        form.orientation = .vertical
        form.spacing = 12
        [title, row, hint].forEach(form.addArrangedSubview)
        form.translatesAutoresizingMaskIntoConstraints = false
        video.addSubview(form)

        status.font = .monospacedDigitSystemFont(ofSize: 13, weight: .medium)
        status.lineBreakMode = .byTruncatingTail
        status.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        status.translatesAutoresizingMaskIntoConstraints = false
        statusPill.material = .hudWindow
        statusPill.state = .active
        statusPill.wantsLayer = true
        statusPill.layer?.cornerRadius = 8
        statusPill.isHidden = true
        statusPill.translatesAutoresizingMaskIntoConstraints = false
        statusPill.addSubview(status)
        video.addSubview(statusPill)

        NSLayoutConstraint.activate([
            form.centerXAnchor.constraint(equalTo: video.centerXAnchor),
            form.centerYAnchor.constraint(equalTo: video.centerYAnchor),
            statusPill.centerXAnchor.constraint(equalTo: video.centerXAnchor),
            statusPill.bottomAnchor.constraint(equalTo: video.bottomAnchor, constant: -20),
            statusPill.widthAnchor.constraint(lessThanOrEqualTo: video.widthAnchor, constant: -40),
            status.topAnchor.constraint(equalTo: statusPill.topAnchor, constant: 7),
            status.bottomAnchor.constraint(equalTo: statusPill.bottomAnchor, constant: -7),
            status.leadingAnchor.constraint(equalTo: statusPill.leadingAnchor, constant: 12),
            status.trailingAnchor.constraint(equalTo: statusPill.trailingAnchor, constant: -12),
        ])
        window.center()
        window.makeKeyAndOrderFront(nil)
        window.makeFirstResponder(hostField)
    }

    func windowDidEnterFullScreen(_ notification: Notification) {
        NSCursor.setHiddenUntilMouseMoves(true)
    }

    // MARK: Menú

    private func buildMenu() {
        let main = NSMenu()
        func menu(_ title: String, _ items: [NSMenuItem]) {
            let submenu = NSMenu(title: title)
            items.forEach(submenu.addItem)
            let item = NSMenuItem()
            item.submenu = submenu
            main.addItem(item)
        }
        func item(_ title: String, _ action: Selector, _ key: String, _ mods: NSEvent.ModifierFlags = .command,
                  target: AnyObject? = nil) -> NSMenuItem {
            let item = NSMenuItem(title: title, action: action, keyEquivalent: key)
            item.keyEquivalentModifierMask = mods
            item.target = target
            return item
        }
        menu("LiteCast", [
            item("Ocultar LiteCast", #selector(NSApplication.hide(_:)), "h"),
            .separator(),
            item("Salir de LiteCast", #selector(NSApplication.terminate(_:)), "q"),
        ])
        menu("Edición", [
            item("Cortar", #selector(NSText.cut(_:)), "x"),
            item("Copiar", #selector(NSText.copy(_:)), "c"),
            item("Pegar", #selector(NSText.paste(_:)), "v"),
            item("Seleccionar todo", #selector(NSText.selectAll(_:)), "a"),
        ])
        menu("Consola", [
            item("Desconectar", #selector(disconnect(_:)), "d", target: self),
            item("Silenciar", #selector(toggleMute(_:)), "m", [.command, .shift], target: self),
        ])
        menu("Visualización", [
            item("Pantalla completa", #selector(NSWindow.toggleFullScreen(_:)), "f", [.command, .control]),
            item("Pantalla completa en el otro monitor", #selector(moveToOtherScreen(_:)), "o", [.command, .shift], target: self),
            .separator(),
            item("Mostrar estadísticas", #selector(toggleStats(_:)), "i", target: self),
        ])
        NSApp.mainMenu = main
    }

    func validateMenuItem(_ item: NSMenuItem) -> Bool {
        switch item.action {
        case #selector(disconnect(_:)): return client != nil
        case #selector(moveToOtherScreen(_:)): return NSScreen.screens.count > 1 && !window.styleMask.contains(.fullScreen)
        case #selector(toggleStats(_:)): item.state = showStats ? .on : .off
        case #selector(toggleMute(_:)): item.state = audio.volume == 0 ? .on : .off
        default: break
        }
        return true
    }

    @objc private func toggleStats(_ sender: Any?) {
        showStats.toggle()
        UserDefaults.standard.set(showStats, forKey: Self.statsKey)
        if client != nil { tick() }
    }

    @objc private func toggleMute(_ sender: Any?) {
        audio.volume = audio.volume == 0 ? 1 : 0
    }

    @objc private func moveToOtherScreen(_ sender: Any?) {
        guard let other = NSScreen.screens.first(where: { $0 != window.screen }) else { return }
        let size = window.frame.size
        window.setFrameOrigin(NSPoint(x: other.visibleFrame.midX - size.width / 2,
                                      y: other.visibleFrame.midY - size.height / 2))
        window.toggleFullScreen(nil)
    }
}
