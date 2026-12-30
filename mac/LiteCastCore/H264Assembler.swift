import CoreMedia
import Foundation

/// Convierte el H.264 en Annex B que manda la consola en CMSampleBuffer listos para mostrar.
public final class H264Assembler {
    private var sps: Data?
    private var pps: Data?
    public private(set) var format: CMVideoFormatDescription?

    public init() {}

    public func reset() {
        sps = nil
        pps = nil
        format = nil
    }

    /// Devuelve un fotograma, o nil si `data` solo traía parámetros o aún faltan SPS/PPS.
    public func push(_ data: Data, timestampMicros: UInt64) -> CMSampleBuffer? {
        var avcc = Data(capacity: data.count + 16)
        var isKeyframe = false

        for nal in Self.splitAnnexB(data) {
            switch nal[nal.startIndex] & 0x1F {
            case 7: update(&sps, with: nal)
            case 8: update(&pps, with: nal)
            case 9: continue
            case let type:
                if type == 5 { isKeyframe = true }
                withUnsafeBytes(of: UInt32(nal.count).bigEndian) { avcc.append(contentsOf: $0) }
                avcc.append(nal)
            }
        }
        guard !avcc.isEmpty, let format = currentFormat() else { return nil }
        return makeSample(avcc, format: format, timestampMicros: timestampMicros, isKeyframe: isKeyframe)
    }

    private func update(_ slot: inout Data?, with nal: Data) {
        guard slot != nal else { return }
        slot = Data(nal)
        format = nil
    }

    private func currentFormat() -> CMVideoFormatDescription? {
        if let format { return format }
        guard let sps, let pps else { return nil }
        sps.withUnsafeBytes { s in
            pps.withUnsafeBytes { p in
                let pointers = [s.bindMemory(to: UInt8.self).baseAddress!, p.bindMemory(to: UInt8.self).baseAddress!]
                let sizes = [s.count, p.count]
                _ = CMVideoFormatDescriptionCreateFromH264ParameterSets(
                    allocator: nil, parameterSetCount: 2, parameterSetPointers: pointers,
                    parameterSetSizes: sizes, nalUnitHeaderLength: 4, formatDescriptionOut: &format)
            }
        }
        return format
    }

    private func makeSample(_ avcc: Data, format: CMVideoFormatDescription,
                            timestampMicros: UInt64, isKeyframe: Bool) -> CMSampleBuffer? {
        var block: CMBlockBuffer?
        guard CMBlockBufferCreateWithMemoryBlock(
            allocator: nil, memoryBlock: nil, blockLength: avcc.count, blockAllocator: nil,
            customBlockSource: nil, offsetToData: 0, dataLength: avcc.count,
            flags: kCMBlockBufferAssureMemoryNowFlag, blockBufferOut: &block) == noErr, let block else { return nil }
        avcc.withUnsafeBytes {
            _ = CMBlockBufferReplaceDataBytes(with: $0.baseAddress!, blockBuffer: block,
                                              offsetIntoDestination: 0, dataLength: avcc.count)
        }

        var timing = CMSampleTimingInfo(
            duration: .invalid,
            presentationTimeStamp: CMTime(value: CMTimeValue(timestampMicros), timescale: 1_000_000),
            decodeTimeStamp: .invalid)
        var size = avcc.count
        var sample: CMSampleBuffer?
        guard CMSampleBufferCreateReady(
            allocator: nil, dataBuffer: block, formatDescription: format, sampleCount: 1,
            sampleTimingEntryCount: 1, sampleTimingArray: &timing, sampleSizeEntryCount: 1,
            sampleSizeArray: &size, sampleBufferOut: &sample) == noErr, let sample else { return nil }

        if let list = CMSampleBufferGetSampleAttachmentsArray(sample, createIfNecessary: true) as? [NSMutableDictionary],
           let attachments = list.first {
            // Se muestra en cuanto está decodificado: aquí importa el retraso, no la cadencia exacta.
            attachments[kCMSampleAttachmentKey_DisplayImmediately] = true
            attachments[kCMSampleAttachmentKey_NotSync] = !isKeyframe
        }
        return sample
    }

    /// Separa las unidades NAL por sus códigos de inicio (00 00 01 o 00 00 00 01).
    static func splitAnnexB(_ data: Data) -> [Data] {
        var starts: [(code: Int, body: Int)] = []
        data.withUnsafeBytes { (raw: UnsafeRawBufferPointer) in
            let b = raw.bindMemory(to: UInt8.self)
            var i = 0
            while i + 2 < b.count {
                if b[i + 2] > 1 {
                    i += 3
                } else if b[i] == 0 && b[i + 1] == 0 && b[i + 2] == 1 {
                    starts.append((code: i > 0 && b[i - 1] == 0 ? i - 1 : i, body: i + 3))
                    i += 3
                } else {
                    i += 1
                }
            }
        }
        return starts.indices.compactMap { k in
            let end = k + 1 < starts.count ? starts[k + 1].code : data.count
            guard starts[k].body < end else { return nil }
            return data.subdata(in: data.startIndex + starts[k].body ..< data.startIndex + end)
        }
    }
}
