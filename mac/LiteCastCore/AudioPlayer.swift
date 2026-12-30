import AVFoundation

public final class AudioPlayer {
    public let ring = AudioRing()
    private let engine = AVAudioEngine()
    private var observer: NSObjectProtocol?

    public init() {
        let format = AVAudioFormat(standardFormatWithSampleRate: 48000, channels: 2)!
        let source = AVAudioSourceNode(format: format) { [ring] silence, _, frames, list in
            let buffers = UnsafeMutableAudioBufferListPointer(list)
            let got = ring.read(left: buffers[0].mData!.assumingMemoryBound(to: Float.self),
                                right: buffers[1].mData!.assumingMemoryBound(to: Float.self),
                                frames: Int(frames))
            silence.pointee = ObjCBool(got == 0)
            return noErr
        }
        engine.attach(source)
        engine.connect(source, to: engine.mainMixerNode, format: format)
        // El motor se detiene solo al cambiar de salida (p. ej. al conectar un monitor con altavoces).
        observer = NotificationCenter.default.addObserver(
            forName: .AVAudioEngineConfigurationChange, object: engine, queue: .main) { [weak self] _ in self?.start() }
    }

    deinit {
        if let observer { NotificationCenter.default.removeObserver(observer) }
    }

    public var volume: Float {
        get { engine.mainMixerNode.outputVolume }
        set { engine.mainMixerNode.outputVolume = newValue }
    }

    public func start() {
        guard !engine.isRunning else { return }
        do { try engine.start() } catch { NSLog("LiteCast: no se pudo iniciar el audio: \(error)") }
    }

    public func stop() {
        engine.stop()
        ring.reset()
    }
}
