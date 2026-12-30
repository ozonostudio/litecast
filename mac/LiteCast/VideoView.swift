import AppKit
import AVFoundation

final class VideoView: NSView {
    private let display = AVSampleBufferDisplayLayer()

    override init(frame: NSRect) {
        super.init(frame: frame)
        wantsLayer = true
        layer?.backgroundColor = .black
        display.videoGravity = .resizeAspect
        layer?.addSublayer(display)
    }

    required init?(coder: NSCoder) { fatalError() }

    override func layout() {
        super.layout()
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        display.frame = bounds
        CATransaction.commit()
    }

    /// Se puede llamar desde el hilo de red.
    func show(_ sample: CMSampleBuffer) {
        let renderer = display.sampleBufferRenderer
        if renderer.status == .failed || renderer.requiresFlushToResumeDecoding { renderer.flush() }
        renderer.enqueue(sample)
    }

    func clear() {
        display.sampleBufferRenderer.flush(removingDisplayedImage: true, completionHandler: nil)
    }
}
