// SPDX-License-Identifier: GPL-3.0-only
// stdout: [uint32 BE length][int64 BE source PTS in us][Annex B access unit].
// No network listener. Window capture is a separate, explicit local invocation.
import Foundation
import VideoToolbox
import ScreenCaptureKit

enum Failure: Error { case arguments, unavailable, malformed, status(OSStatus) }
func checked(_ code: OSStatus) throws {
    if code != noErr { throw Failure.status(code) }
}
func be<T: FixedWidthInteger>(_ x: T) -> Data {
    var v = x.bigEndian
    return withUnsafeBytes(of: &v) { Data($0) }
}

final class Encoder: NSObject, SCStreamOutput, SCStreamDelegate {
    private var vt: VTCompressionSession!
    private let queue = DispatchQueue(label: "org.xdesx.capture")
    private let output = DispatchQueue(label: "org.xdesx.output")
    private var sent = 0
    private var requested = 0
    private var failed = false
    private var last: CMTime = .invalid

    init(rate: Int) throws {
        super.init()
        let spec = [kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder: true] as CFDictionary
        try checked(VTCompressionSessionCreate(allocator: nil, width: 768, height: 784,
            codecType: kCMVideoCodecType_H264, encoderSpecification: spec,
            imageBufferAttributes: [kCVPixelBufferPixelFormatTypeKey: kCVPixelFormatType_32BGRA] as CFDictionary,
            compressedDataAllocator: nil, outputCallback: nil, refcon: nil, compressionSessionOut: &vt))
        for (k,v) in [(kVTCompressionPropertyKey_RealTime, true as NSNumber),
                      (kVTCompressionPropertyKey_AllowFrameReordering, false as NSNumber),
                      (kVTCompressionPropertyKey_AverageBitRate, NSNumber(value: 12_000_000)),
                      (kVTCompressionPropertyKey_MaxKeyFrameInterval, NSNumber(value: rate)),
                      (kVTCompressionPropertyKey_ExpectedFrameRate, NSNumber(value: rate))] {
            try checked(VTSessionSetProperty(vt, key: k, value: v))
        }
        try checked(VTCompressionSessionPrepareToEncodeFrames(vt))
    }
    deinit { if let vt { VTCompressionSessionInvalidate(vt) } }

    private func emit(_ sample: CMSampleBuffer) throws {
        guard let block = sample.dataBuffer, let fmt = sample.formatDescription,
              block.dataLength > 0, block.dataLength <= 2_000_000 else { throw Failure.malformed }
        var packet = Data()
        let start = Data([0,0,0,1] as [UInt8])
        var count = 0, header: Int32 = 0
        try checked(CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, parameterSetIndex: 0,
            parameterSetPointerOut: nil, parameterSetSizeOut: nil, parameterSetCountOut: &count,
            nalUnitHeaderLengthOut: &header))
        guard header == 4 else { throw Failure.malformed }
        let flags = (CMSampleBufferGetSampleAttachmentsArray(sample, createIfNecessary: false)
            as? [[CFString:Any]])?.first
        if flags?[kCMSampleAttachmentKey_NotSync] as? Bool != true {
            for i in 0..<count {
                var p: UnsafePointer<UInt8>?, n = 0
                try checked(CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, parameterSetIndex: i,
                    parameterSetPointerOut: &p, parameterSetSizeOut: &n, parameterSetCountOut: nil,
                    nalUnitHeaderLengthOut: nil))
                guard let p else { throw Failure.malformed }
                packet.append(start); packet.append(p, count: n)
            }
        }
        var bytes = Data(count: block.dataLength)
        try bytes.withUnsafeMutableBytes { raw in
            try checked(CMBlockBufferCopyDataBytes(block, atOffset: 0, dataLength: block.dataLength,
                                                    destination: raw.baseAddress!))
        }
        var i = 0
        while i < bytes.count {
            guard i+4 <= bytes.count else { throw Failure.malformed }
            let n = bytes[i..<(i+4)].reduce(0) { ($0 << 8) | Int($1) }
            i += 4
            guard n > 0, n <= bytes.count-i else { throw Failure.malformed }
            packet.append(start); packet.append(bytes[i..<(i+n)]); i += n
        }
        let us = sample.presentationTimeStamp.convertScale(1_000_000, method: .default).value
        try FileHandle.standardOutput.write(contentsOf: be(UInt32(packet.count)) + be(us) + packet)
        sent += 1
    }

    private func encode(_ image: CVPixelBuffer, _ pts: CMTime) throws {
        guard pts.isNumeric, !last.isValid || pts > last else { return }
        last = pts
        try checked(VTCompressionSessionEncodeFrame(vt, imageBuffer: image, presentationTimeStamp: pts,
            duration: .invalid, frameProperties: nil, infoFlagsOut: nil) { [self] status, _, sample in
            output.sync {
                do {
                    try checked(status)
                    if let sample { try emit(sample) }
                } catch { failed = true }
            }
        })
        requested += 1
    }

    func chart(rate: Int, seconds: Int, compare: Bool) throws {
        guard let pool = VTCompressionSessionGetPixelBufferPool(vt) else { throw Failure.unavailable }
        let start = ProcessInfo.processInfo.systemUptime
        for i in 0..<(seconds*rate) {
            if compare && i < seconds*rate/2 && i%2 == 1 { continue }
            let wait = start + Double(i)/Double(rate) - ProcessInfo.processInfo.systemUptime
            if wait > 0 { Thread.sleep(forTimeInterval: wait) }
            if wait < -1.0/Double(rate) { continue } // never burst missed frames
            try autoreleasepool {
                var frame: CVPixelBuffer?
                try checked(CVPixelBufferPoolCreatePixelBuffer(nil, pool, &frame))
                guard let frame else { throw Failure.unavailable }
                try checked(CVPixelBufferLockBaseAddress(frame, []))
                let stride = CVPixelBufferGetBytesPerRow(frame)
                let base = CVPixelBufferGetBaseAddress(frame)!
                memset(base, 42, stride*784)
                for y in 0..<784 {
                    memset(base.advanced(by: y*stride + ((i*5)%740)*4), 206, 24*4)
                }
                for bit in 0..<16 where i & (1<<bit) != 0 {
                    memset(base.advanced(by: (bit*8+32)*stride), 156, stride*4)
                }
                try checked(CVPixelBufferUnlockBaseAddress(frame, []))
                try encode(frame, CMTime(value: Int64(i), timescale: Int32(rate)))
            }
        }
    }

    func stream(_ stream: SCStream, didOutputSampleBuffer sample: CMSampleBuffer, of type: SCStreamOutputType) {
        guard type == .screen, sample.isValid, let image = sample.imageBuffer,
              let info = (CMSampleBufferGetSampleAttachmentsArray(sample, createIfNecessary: false)
                  as? [[SCStreamFrameInfo:Any]])?.first,
              info[.status] as? Int == SCFrameStatus.complete.rawValue else { return }
        do { try encode(image, sample.presentationTimeStamp) }
        catch { output.sync { failed = true } }
    }
    func stream(_ stream: SCStream, didStopWithError error: Error) { output.sync { failed = true } }

    func capture(windowID: UInt32, rate: Int, seconds: Int) async throws {
        guard CGPreflightScreenCaptureAccess() else { throw Failure.unavailable }
        let list = try await SCShareableContent.excludingDesktopWindows(true, onScreenWindowsOnly: true)
        guard let window = list.windows.first(where: { $0.windowID == windowID }) else { throw Failure.unavailable }
        let cfg = SCStreamConfiguration()
        cfg.width = 768; cfg.height = 784; cfg.queueDepth = 3
        cfg.pixelFormat = kCVPixelFormatType_32BGRA
        cfg.minimumFrameInterval = CMTime(value: 1, timescale: Int32(rate))
        cfg.capturesAudio = false
        let stream = SCStream(filter: SCContentFilter(desktopIndependentWindow: window), configuration: cfg, delegate: self)
        try stream.addStreamOutput(self, type: .screen, sampleHandlerQueue: queue)
        try await stream.startCapture()
        try await Task.sleep(nanoseconds: UInt64(seconds)*1_000_000_000)
        try await stream.stopCapture()
        try stream.removeStreamOutput(self, type: .screen)
        queue.sync {}
    }
    func finish() throws {
        try checked(VTCompressionSessionCompleteFrames(vt, untilPresentationTimeStamp: .invalid))
        _ = output.sync { fputs("submitted=\(requested) encoded=\(sent) failed=\(failed)\n", stderr) }
        guard !failed && sent > 0 else { throw Failure.unavailable }
    }
}

@main struct Sender {
    static func main() async {
        do {
            let args = CommandLine.arguments
            guard args.count == 4, let rate = Int(args[2]), [60,120].contains(rate),
                  let seconds = Int(args[3]), (1...60).contains(seconds), isatty(STDOUT_FILENO)==0
                else { throw Failure.arguments }
            let encoder = try Encoder(rate: rate)
            if args[1] == "chart" || (args[1] == "compare" && rate == 120) {
                try encoder.chart(rate: rate, seconds: seconds, compare: args[1] == "compare")
            }
            else if let id = UInt32(args[1]), id > 0 {
                try await encoder.capture(windowID: id, rate: rate, seconds: seconds)
            } else { throw Failure.arguments }
            try encoder.finish()
        } catch { fputs("Sender failed: \(error)\n", stderr); exit(1) }
    }
}
