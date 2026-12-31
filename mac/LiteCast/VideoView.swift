import AppKit
import AVFoundation

final class VideoView: NSView {
    private let display = AVSampleBufferDisplayLayer()
    private let still = CALayer()  // Capturas de pantalla, por encima del vídeo

    override init(frame: NSRect) {
        super.init(frame: frame)
        wantsLayer = true
        layer?.backgroundColor = .black
        display.videoGravity = .resizeAspect
        layer?.addSublayer(display)
        still.contentsGravity = .resizeAspect
        still.isHidden = true
        layer?.addSublayer(still)
    }

    required init?(coder: NSCoder) { fatalError() }

    override func layout() {
        super.layout()
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        display.frame = bounds
        still.frame = bounds
        CATransaction.commit()
    }

    /// Se puede llamar desde el hilo de red.
    func show(_ sample: CMSampleBuffer) {
        let renderer = display.sampleBufferRenderer
        if renderer.status == .failed || renderer.requiresFlushToResumeDecoding { renderer.flush() }
        renderer.enqueue(sample)
    }

    /// También desde el hilo de red. Sin imagen, vuelve a verse el vídeo.
    func show(screen jpeg: Data?) {
        let image = jpeg.flatMap { CGImageSourceCreateWithData($0 as CFData, nil) }
            .flatMap { CGImageSourceCreateImageAtIndex($0, 0, nil) }
        if jpeg != nil, image == nil { return }
        DispatchQueue.main.async { [still] in
            CATransaction.begin()
            CATransaction.setDisableActions(true)
            still.contents = image
            still.isHidden = image == nil
            CATransaction.commit()
        }
    }

    func clear() {
        show(screen: nil)
        display.sampleBufferRenderer.flush(removingDisplayedImage: true, completionHandler: nil)
    }
}
