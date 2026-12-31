import AVFoundation
import VideoToolbox

/// Decodes the pictures of a session with the video hardware and shows them.
final class Picture: @unchecked Sendable {
    let layer = AVSampleBufferDisplayLayer()
    /// Called on any thread.
    var needsKey: () -> Void = {}, shown: () -> Void = {}, sized: (CGSize) -> Void = { _ in }

    /// Everything below is used on this queue only.
    private let queue = DispatchQueue(label: "picture", qos: .userInteractive)
    private var decoder: VTDecompressionSession?
    private var format: CMVideoFormatDescription?
    private var sets: [UInt8: [UInt8]] = [:]
    private var h265 = false, needKey = true, paused = false, first = true

    init() { layer.videoGravity = .resize }

    func start(h265: Bool) {
        queue.async { [self] in
            drop()
            sets = [:]
            format = nil
            self.h265 = h265
            first = true
        }
    }

    func stop() { queue.async { self.drop() } }

    func pause(_ on: Bool) {
        queue.async { [self] in
            paused = on
            drop()
        }
    }

    func feed(_ data: UnsafeBufferPointer<UInt8>, whole: Bool) {
        let data = [UInt8](data)
        queue.async { self.decode(data, whole) }
    }

    private func drop() {
        if let decoder { VTDecompressionSessionInvalidate(decoder) }
        decoder = nil
        needKey = true
    }

    private func decode(_ data: [UInt8], _ whole: Bool) {
        guard !paused else { return }
        var picture: [UInt8] = [], key = false, new = sets
        picture.reserveCapacity(data.count + 64)
        for unit in AnnexB.units(data) {
            let type = h265 ? unit[unit.startIndex] >> 1 & 63 : unit[unit.startIndex] & 31
            if h265 ? type < 32 : (1...5).contains(type) {
                key = key || (h265 ? (16...21).contains(type) : type == 5)
                withUnsafeBytes(of: UInt32(unit.count).bigEndian) { picture += $0 }
                picture += unit
            } else if h265 ? (32...34).contains(type) : (7...8).contains(type) {
                new[type] = Array(unit)
            }
        }
        if !whole, !key { needKey = true }
        guard !picture.isEmpty else { return }
        if needKey, !key { return needsKey() }
        if new != sets || decoder == nil {
            sets = new
            prepare()
        }
        guard let decoder, let format, let sample = AnnexB.sample(picture, format) else {
            needKey = true
            return needsKey()
        }
        needKey = false
        let result = VTDecompressionSessionDecodeFrame(decoder, sampleBuffer: sample, flags: ._EnableAsynchronousDecompression, infoFlagsOut: nil) { [weak self] status, _, image, _, _ in
            guard let self else { return }
            if status == noErr, let image { self.show(image) } else { self.queue.async { self.failed(decoder) } }
        }
        if result != noErr { failed(decoder) }
    }

    private func failed(_ which: VTDecompressionSession) {
        guard which === decoder else { return }
        drop()
        needsKey()
    }

    private func prepare() {
        drop()
        guard let new = AnnexB.format(sets.sorted { $0.key < $1.key }.map(\.value), h265: h265) else { return }
        format = new
        let attributes = [kCVPixelBufferIOSurfacePropertiesKey: [:] as CFDictionary] as CFDictionary
        guard VTDecompressionSessionCreate(allocator: nil, formatDescription: new, decoderSpecification: nil, imageBufferAttributes: attributes,
                                           outputCallback: nil, decompressionSessionOut: &decoder) == noErr, let decoder else { return }
        VTSessionSetProperty(decoder, key: kVTDecompressionPropertyKey_RealTime, value: kCFBooleanTrue)
        sized(CMVideoFormatDescriptionGetPresentationDimensions(new, usePixelAspectRatio: false, useCleanAperture: true))
    }

    /// On a thread of the decoder.
    private func show(_ image: CVImageBuffer) {
        var format: CMVideoFormatDescription?, sample: CMSampleBuffer?
        CMVideoFormatDescriptionCreateForImageBuffer(allocator: nil, imageBuffer: image, formatDescriptionOut: &format)
        var timing = CMSampleTimingInfo(duration: .invalid, presentationTimeStamp: .zero, decodeTimeStamp: .invalid)
        guard let format, CMSampleBufferCreateReadyWithImageBuffer(allocator: nil, imageBuffer: image, formatDescription: format, sampleTiming: &timing,
                                                                  sampleBufferOut: &sample) == noErr, let sample else { return }
        AnnexB.atOnce(sample)
        if layer.status == .failed { layer.flush() }
        layer.enqueue(sample)
        queue.async { [self] in
            guard first else { return }
            first = false
            shown()
        }
    }
}

/// The sound of the computer.
final class Sound: @unchecked Sendable {
    /// Everything below is used on this queue only.
    private let queue = DispatchQueue(label: "sound", qos: .userInteractive)
    private let engine = AVAudioEngine(), player = AVAudioPlayerNode()
    private let format = AVAudioFormat(standardFormatWithSampleRate: 48000, channels: 2)!
    private var muted = false, waiting = 0, run = 0, failed = Date.distantPast

    init() {
        engine.attach(player)
        engine.connect(player, to: engine.mainMixerNode, format: format)
    }

    func mute(_ on: Bool) {
        queue.async { [self] in
            muted = on
            if on { end() }
        }
    }

    func stop() { queue.async { self.end() } }

    private func end() {
        guard engine.isRunning else { return }
        run += 1
        player.stop()
        engine.stop()
    }

    /// 32-bit floats, 48 kHz, left and right in turn.
    func play(_ data: UnsafeBufferPointer<UInt8>) {
        let frames = data.count / 8
        guard frames > 0, let base = data.baseAddress, let buffer = room(frames), let out = buffer.floatChannelData else { return }
        UnsafeRawPointer(base).withMemoryRebound(to: Float.self, capacity: frames * 2) { samples in
            for i in 0..<frames {
                out[0][i] = samples[2 * i]
                out[1][i] = samples[2 * i + 1]
            }
        }
        queue.async { self.add(buffer) }
    }

    private func room(_ frames: Int) -> AVAudioPCMBuffer? {
        let buffer = AVAudioPCMBuffer(pcmFormat: format, frameCapacity: AVAudioFrameCount(frames))
        buffer?.frameLength = AVAudioFrameCount(frames)
        return buffer
    }

    private func add(_ buffer: AVAudioPCMBuffer) {
        // What does not fit into 100 ms is dropped, so sound never falls behind the picture.
        guard !muted, waiting < 4800 || !engine.isRunning, start() else { return }
        // 40 ms of silence first take up the uneven arrival.
        if waiting == 0, let silence = room(1920), let out = silence.floatChannelData {
            for channel in 0..<2 { out[channel].update(repeating: 0, count: 1920) }
            schedule(silence)
        }
        schedule(buffer)
    }

    private func schedule(_ buffer: AVAudioPCMBuffer) {
        let frames = Int(buffer.frameLength), mine = run
        waiting += frames
        player.scheduleBuffer(buffer) { [weak self] in
            self?.queue.async { if let self, self.run == mine { self.waiting -= frames } }
        }
    }

    /// iOS stops the engine when a headset comes or goes, or for a call.
    private func start() -> Bool {
        if engine.isRunning { return true }
        guard failed.timeIntervalSinceNow < -1 else { return false }
        run += 1
        waiting = 0
        player.stop()
        do {
            let audio = AVAudioSession.sharedInstance()
            if audio.category != .playAndRecord { try audio.setCategory(.playback, options: .mixWithOthers) }
            try audio.setActive(true)
            try engine.start()
            player.play()
            return true
        } catch {
            failed = Date()
            return false
        }
    }
}

/// The phone's microphone, as one channel at 48 kHz.
final class Microphone {
    private let engine = AVAudioEngine()

    /// Throws when there is no microphone to use.
    init(_ send: @escaping (UnsafePointer<Float>, Int) -> Void) throws {
        let audio = AVAudioSession.sharedInstance()
        try audio.setCategory(.playAndRecord, options: [.mixWithOthers, .defaultToSpeaker, .allowBluetoothA2DP])
        try audio.setActive(true)
        let input = engine.inputNode
        // Keeps the computer's own sound from going back to it.
        try? input.setVoiceProcessingEnabled(true)
        let rate = input.outputFormat(forBus: 0).sampleRate
        // installTap ends the app without a usable microphone.
        guard rate > 0, let from = AVAudioFormat(standardFormatWithSampleRate: rate, channels: 1),
              let to = AVAudioFormat(standardFormatWithSampleRate: 48000, channels: 1), let converter = AVAudioConverter(from: from, to: to) else {
            throw AVError(.deviceNotConnected)
        }
        input.installTap(onBus: 0, bufferSize: AVAudioFrameCount(rate / 50), format: from) { buffer, _ in
            guard let out = AVAudioPCMBuffer(pcmFormat: to, frameCapacity: AVAudioFrameCount(Double(buffer.frameLength) * 48000 / rate) + 32) else { return }
            var given = false
            converter.convert(to: out, error: nil) { _, status in
                status.pointee = given ? .noDataNow : .haveData
                defer { given = true }
                return given ? nil : buffer
            }
            if out.frameLength > 0, let samples = out.floatChannelData { send(samples[0], Int(out.frameLength)) }
        }
        try engine.start()
    }

    func stop() {
        engine.inputNode.removeTap(onBus: 0)
        engine.stop()
        try? AVAudioSession.sharedInstance().setCategory(.playback, options: .mixWithOthers)
    }
}
