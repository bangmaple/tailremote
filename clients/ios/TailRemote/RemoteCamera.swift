import AVFoundation
import Combine
import GameController
import UIKit
import VideoToolbox

/// The front camera for the computer: H.264, always 1280 x 720. What an upright phone leaves free stays black.
final class FilmCamera: NSObject, AVCaptureVideoDataOutputSampleBufferDelegate {
    private let session = AVCaptureSession()
    private let queue = DispatchQueue(label: "camera")
    private let send: ([UInt8]) -> Void
    private let waiting: () -> Int
    private let encoder: VTCompressionSession
    private let fit: VTPixelTransferSession
    private var pictures = 0
    private var number: UInt16 = 0
    private var stopped = false
    private var watches: [AnyCancellable] = []
    #if targetEnvironment(simulator)
    private var timer: DispatchSourceTimer?
    #endif

    /// Throws when there is no camera to use. `lost`: something took the camera away, on the main thread.
    init(send: @escaping ([UInt8]) -> Void, waiting: @escaping () -> Int, lost: @escaping () -> Void) throws {
        self.send = send
        self.waiting = waiting
        var encoder: VTCompressionSession?, fit: VTPixelTransferSession?
        VTCompressionSessionCreate(allocator: nil, width: 1280, height: 720, codecType: kCMVideoCodecType_H264, encoderSpecification: nil,
                                   imageBufferAttributes: [kCVPixelBufferPixelFormatTypeKey: kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
                                                           kCVPixelBufferIOSurfacePropertiesKey: [:] as CFDictionary] as CFDictionary,
                                   compressedDataAllocator: nil, outputCallback: nil, refcon: nil, compressionSessionOut: &encoder)
        VTPixelTransferSessionCreate(allocator: nil, pixelTransferSessionOut: &fit)
        guard let encoder, let fit else { throw AVError(.encoderNotFound) }
        self.encoder = encoder
        self.fit = fit
        super.init()
        VTSessionSetProperties(encoder, propertyDictionary: [
            kVTCompressionPropertyKey_RealTime: true, kVTCompressionPropertyKey_AllowFrameReordering: false,
            kVTCompressionPropertyKey_ProfileLevel: kVTProfileLevel_H264_Baseline_3_1, kVTCompressionPropertyKey_AverageBitRate: 1_500_000,
            kVTCompressionPropertyKey_ExpectedFrameRate: 30,
        ] as CFDictionary)
        VTSessionSetProperty(fit, key: kVTPixelTransferPropertyKey_ScalingMode, value: kVTScalingMode_Letterbox)
        #if targetEnvironment(simulator)
        testPicture()
        #else
        guard let device = AVCaptureDevice.default(.builtInWideAngleCamera, for: .video, position: .front) else { throw AVError(.deviceNotConnected) }
        let input = try AVCaptureDeviceInput(device: device), output = AVCaptureVideoDataOutput()
        // The sound of the session is not the camera's business.
        session.automaticallyConfiguresApplicationAudioSession = false
        session.sessionPreset = .hd1280x720
        guard session.canAddInput(input), session.canAddOutput(output) else { throw AVError(.deviceNotConnected) }
        session.addInput(input)
        session.addOutput(output)
        output.videoSettings = [kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange]
        output.setSampleBufferDelegate(self, queue: queue)
        turn()
        // The app turns a moment after the phone.
        watches = [NotificationCenter.default.publisher(for: UIDevice.orientationDidChangeNotification).delay(for: .seconds(0.5), scheduler: DispatchQueue.main)
            .sink { [weak self] _ in self?.turn() }]
        watches += [Notification.Name.AVCaptureSessionWasInterrupted, .AVCaptureSessionRuntimeError].map {
            NotificationCenter.default.publisher(for: $0, object: session).receive(on: DispatchQueue.main).sink { _ in lost() }
        }
        queue.async { [session] in session.startRunning() }
        #endif
    }

    private func turn() {
        let scene = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }.first
        guard let way = scene.flatMap({ AVCaptureVideoOrientation(rawValue: $0.interfaceOrientation.rawValue) }) else { return }
        queue.async { [session] in session.outputs.first?.connection(with: .video)?.videoOrientation = way }
    }

    func stop() {
        watches = []
        queue.async { [self] in
            stopped = true
            #if targetEnvironment(simulator)
            timer?.cancel()
            #endif
            session.stopRunning()
            VTCompressionSessionCompleteFrames(encoder, untilPresentationTimeStamp: .invalid)
            VTCompressionSessionInvalidate(encoder)
            VTPixelTransferSessionInvalidate(fit)
            send(Wire.filmEnd)
        }
    }

    func captureOutput(_ output: AVCaptureOutput, didOutput sample: CMSampleBuffer, from connection: AVCaptureConnection) {
        if let picture = CMSampleBufferGetImageBuffer(sample) { film(picture, CMSampleBufferGetPresentationTimeStamp(sample)) }
    }

    /// On the queue. A picture is left out before it is encoded, because the next ones build on it.
    private func film(_ picture: CVPixelBuffer, _ time: CMTime) {
        guard !stopped, waiting() < 40_000, let pool = VTCompressionSessionGetPixelBufferPool(encoder) else { return }
        var whole: CVPixelBuffer?
        CVPixelBufferPoolCreatePixelBuffer(nil, pool, &whole)
        guard let whole, VTPixelTransferSessionTransferImage(fit, from: picture, to: whole) == noErr else { return }
        let key = pictures % 60 == 0
        pictures += 1
        VTCompressionSessionEncodeFrame(encoder, imageBuffer: whole, presentationTimeStamp: time, duration: .invalid,
                                        frameProperties: [kVTEncodeFrameOptionKey_ForceKeyFrame: key] as CFDictionary, infoFlagsOut: nil) { [weak self] status, _, sample in
            guard let self, status == noErr, let sample, let data = AnnexB.bytes(sample) else { return }
            number &+= 1
            Wire.film(number, 1280, 720, data).forEach(send)
        }
    }

    #if targetEnvironment(simulator)
    /// The simulator has no camera: an upright grey picture with a bar that moves down.
    private func testPicture() {
        let timer = DispatchSource.makeTimerSource(queue: queue)
        timer.schedule(deadline: .now(), repeating: 1.0 / 30)
        timer.setEventHandler { [weak self] in
            var buffer: CVPixelBuffer?
            CVPixelBufferCreate(nil, 720, 1280, kCVPixelFormatType_32BGRA, [kCVPixelBufferIOSurfacePropertiesKey: [:] as CFDictionary] as CFDictionary, &buffer)
            guard let self, let buffer else { return }
            CVPixelBufferLockBaseAddress(buffer, [])
            let row = CVPixelBufferGetBytesPerRow(buffer), base = CVPixelBufferGetBaseAddress(buffer)!
            memset(base, 0x80, row * 1280)
            memset(base + row * (pictures * 8 % 1200), 0xff, row * 80)
            CVPixelBufferUnlockBaseAddress(buffer, [])
            film(buffer, CMClockGetTime(CMClockGetHostTimeClock()))
        }
        timer.resume()
        self.timer = timer
    }
    #endif
}

/// Game controllers of the phone, for the computer.
@MainActor
final class Gamepads {
    private var send: (([UInt8]) -> Void)?
    /// A controller keeps its place while others come and go.
    private var pads: [GCController?] = [nil, nil, nil, nil]
    private var sent: [Int: [UInt8]] = [:]
    private var timer: Timer?
    private var watches: [AnyCancellable] = []
    #if targetEnvironment(simulator)
    private var screenPad: GCVirtualController?
    #endif

    init() {
        watches = [Notification.Name.GCControllerDidConnect, .GCControllerDidDisconnect].map {
            NotificationCenter.default.publisher(for: $0).receive(on: DispatchQueue.main).sink { [weak self] _ in self?.look() }
        }
    }

    func start(_ send: @escaping ([UInt8]) -> Void) {
        self.send = send
        sent = [:]
        #if targetEnvironment(simulator)
        // A simulator has no controller to test with.
        if ProcessInfo.processInfo.environment["PAD"] != nil, screenPad == nil {
            let setup = GCVirtualController.Configuration()
            setup.elements = [GCInputButtonA, GCInputLeftThumbstick]
            screenPad = GCVirtualController(configuration: setup)
            screenPad?.connect()
        }
        #endif
        look()
        // Says again what is held, in case the computer let go of it.
        timer?.invalidate()
        timer = Timer.scheduledTimer(withTimeInterval: 1, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.sent = [:]; self?.pads.indices.forEach { self?.tell($0) } }
        }
    }

    func stop() {
        timer?.invalidate()
        timer = nil
        for place in pads.indices where pads[place] != nil { send?(Wire.pad(place, nil)) }
        send = nil
    }

    private func look() {
        guard send != nil else { return }
        let now = GCController.controllers().filter { $0.extendedGamepad != nil }
        for place in pads.indices {
            guard let pad = pads[place], !now.contains(where: { $0 === pad }) else { continue }
            pads[place] = nil
            send?(Wire.pad(place, nil))
        }
        for pad in now where !pads.contains(where: { $0 === pad }) {
            guard let place = pads.firstIndex(where: { $0 == nil }) else { break }
            pads[place] = pad
        }
        for place in pads.indices {
            // A controller has one handler only, and another session may have taken it.
            pads[place]?.extendedGamepad?.valueChangedHandler = { [weak self] _, _ in MainActor.assumeIsolated { self?.tell(place) } }
            tell(place)
        }
    }

    private func tell(_ place: Int) {
        guard let send, let pad = pads[place]?.extendedGamepad else { return }
        let buttons: [(GCControllerButtonInput?, UInt16)] = [
            (pad.dpad.up, 1), (pad.dpad.down, 2), (pad.dpad.left, 4), (pad.dpad.right, 8), (pad.buttonMenu, 0x10), (pad.buttonOptions, 0x20),
            (pad.leftThumbstickButton, 0x40), (pad.rightThumbstickButton, 0x80), (pad.leftShoulder, 0x100), (pad.rightShoulder, 0x200), (pad.buttonHome, 0x400),
            (pad.buttonA, 0x1000), (pad.buttonB, 0x2000), (pad.buttonX, 0x4000), (pad.buttonY, 0x8000),
        ]
        let state = Wire.pad(place, Wire.Pad(
            buttons: buttons.reduce(0) { $1.0?.isPressed == true ? $0 | $1.1 : $0 }, triggers: [pad.leftTrigger.value, pad.rightTrigger.value],
            sticks: [pad.leftThumbstick.xAxis.value, pad.leftThumbstick.yAxis.value, pad.rightThumbstick.xAxis.value, pad.rightThumbstick.yAxis.value]))
        guard sent[place] != state else { return }
        sent[place] = state
        send(state)
    }
}
