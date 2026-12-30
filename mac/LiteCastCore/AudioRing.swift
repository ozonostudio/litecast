import Foundation
import os

/// Cola de audio estéreo entre la red y la tarjeta de sonido, con retraso acotado:
/// espera a tener un colchón antes de sonar y, si se acumula demasiado, descarta lo más antiguo.
public final class AudioRing {
    private let capacity: Int
    private let target: Int
    private let limit: Int
    private var samples: [Float]
    private var readIndex = 0
    private var filled = 0
    private var primed = false
    private let lock = OSAllocatedUnfairLock()

    /// Tamaños en muestras por canal a 48 kHz.
    public init(target: Int = 48 * 50, limit: Int = 48 * 130) {
        self.target = target
        self.limit = limit
        capacity = limit * 2
        samples = [Float](repeating: 0, count: capacity * 2)
    }

    public var queuedFrames: Int { lock.withLockUnchecked { filled } }

    public func reset() {
        lock.withLockUnchecked { filled = 0; readIndex = 0; primed = false }
    }

    public func write(_ pcm: Data) {
        lock.withLockUnchecked {
            pcm.withUnsafeBytes { raw in
                let count = min(raw.count / 4, limit)
                let discard = filled + count > limit ? filled + count - target : 0
                let dropped = min(discard, filled)
                readIndex = (readIndex + dropped) % capacity
                filled -= dropped

                var w = (readIndex + filled) % capacity
                for i in 0..<count {
                    let l = Int16(littleEndian: raw.loadUnaligned(fromByteOffset: i * 4, as: Int16.self))
                    let r = Int16(littleEndian: raw.loadUnaligned(fromByteOffset: i * 4 + 2, as: Int16.self))
                    samples[w * 2] = Float(l) / 32768
                    samples[w * 2 + 1] = Float(r) / 32768
                    w = w + 1 == capacity ? 0 : w + 1
                }
                filled += count
            }
            if filled >= target { primed = true }
        }
    }

    /// Rellena los dos canales; lo que falte queda en silencio. Devuelve las muestras reales.
    @discardableResult
    public func read(left: UnsafeMutablePointer<Float>, right: UnsafeMutablePointer<Float>, frames: Int) -> Int {
        lock.withLockUnchecked {
            let count = primed ? min(frames, filled) : 0
            for i in 0..<count {
                left[i] = samples[readIndex * 2]
                right[i] = samples[readIndex * 2 + 1]
                readIndex = readIndex + 1 == capacity ? 0 : readIndex + 1
            }
            for i in count..<max(frames, count) {
                left[i] = 0
                right[i] = 0
            }
            filled -= count
            if primed && count < frames { primed = false }
            return count
        }
    }
}
