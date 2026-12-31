import AVFoundation
import SwiftUI
import UIKit

struct AgentDevice: Decodable, Equatable, Identifiable { let id: String, name: String }

/// The emulator an agent works with, live in its conversation. A tap opens it for touching and typing.
struct DeviceCard: View {
    let host: AgentsHost
    let device: AgentDevice
    @StateObject private var stream: DeviceStream
    @State private var near = false
    @State private var open = false
    @Environment(\.scenePhase) private var scenePhase

    init(host: AgentsHost, device: AgentDevice) {
        self.host = host
        self.device = device
        _stream = StateObject(wrappedValue: DeviceStream(host, device.id))
    }

    var body: some View {
        Button { open = true } label: {
            VStack(alignment: .leading, spacing: 0) {
                DevicePicture(stream: stream).aspectRatio(stream.shape, contentMode: .fit).frame(maxHeight: 260)
                    .overlay { if stream.size == .zero { ProgressView() } }
                HStack(spacing: 6) {
                    Circle().fill(Color.red).frame(width: 6, height: 6)
                    Text(device.name).font(.footnote).lineLimit(1)
                }
                .padding(10)
            }
            .background(Color.agentSurface)
            .clipShape(RoundedRectangle(cornerRadius: 14))
        }
        .buttonStyle(.plain)
        .accessibilityLabel(words("Emulator %@", device.name))
        .whenNear(within: 0) { near = $0 }
        .task(id: near && !open && scenePhase == .active) { if near, !open, scenePhase == .active { await stream.run() } }
        .fullScreenCover(isPresented: $open) { DeviceScreen(host: host, device: device) }
    }
}

private struct DeviceScreen: View {
    let device: AgentDevice
    @StateObject private var stream: DeviceStream
    @State private var typing = false
    @Environment(\.dismiss) private var dismiss
    @Environment(\.scenePhase) private var scenePhase

    init(host: AgentsHost, device: AgentDevice) {
        self.device = device
        _stream = StateObject(wrappedValue: DeviceStream(host, device.id))
    }

    var body: some View {
        VStack(spacing: 0) {
            DevicePicture(stream: stream, typing: $typing).aspectRatio(stream.shape, contentMode: .fit)
                .frame(maxWidth: .infinity, maxHeight: .infinity)
                .overlay { if stream.size == .zero { ProgressView().tint(.white) } }
                .overlay(alignment: .top) {
                    if let problem = stream.problem {
                        Text(problem).font(.footnote).foregroundStyle(.white).padding(10)
                            .background(Color.red.opacity(0.85), in: RoundedRectangle(cornerRadius: 10)).padding(8)
                    }
                }
            HStack {
                key("xmark", "Close") { dismiss() }
                key("chevron.backward", "Back") { stream.press("back") }
                key("circle", "Home") { stream.press("home") }
                key("square", "Recent apps") { stream.press("recents") }
                key(typing ? "keyboard.chevron.compact.down" : "keyboard", "Keyboard") { typing.toggle() }
            }
            .padding(.vertical, 4)
        }
        .background(Color.black.ignoresSafeArea())
        .preferredColorScheme(.dark)
        .task(id: scenePhase == .active) { if scenePhase == .active { await stream.run() } }
        .onDisappear { stream.leave() }
    }

    private func key(_ icon: String, _ name: String, _ act: @escaping () -> Void) -> some View {
        Button(action: act) { Image(systemName: icon).font(.system(size: 18, weight: .medium)).frame(maxWidth: .infinity, minHeight: 44).contentShape(Rectangle()) }
            .foregroundStyle(.white).accessibilityLabel(words(name))
    }
}

/// The video of one emulator, and what the person does to it.
@MainActor
final class DeviceStream: ObservableObject {
    @Published private(set) var size = CGSize.zero
    @Published private(set) var problem: String?
    let layer = AVSampleBufferDisplayLayer()

    private let host: AgentsHost
    private let path: String
    private var format: CMVideoFormatDescription?
    private var points: [[Int]] = []
    private var waiting: [[String: Any]] = []
    private var sending = false
    private var again = false
    /// Where the finger is while it is down.
    private var held: [Int]?

    init(_ host: AgentsHost, _ id: String) {
        self.host = host
        path = "/api/agents/devices/\(id)"
        layer.videoGravity = .resize
    }

    var shape: CGFloat { size == .zero ? 9.0 / 19.5 : size.width / size.height }

    /// Asks for the next pictures as soon as the last ones are here, so a slow connection gets fewer answers and no queue.
    func run() async {
        var place: UInt64 = 0
        while !Task.isCancelled {
            do {
                let data = try await host.bytes(path + "/video", ["from": "\(place)"])
                guard !Task.isCancelled, data.count >= 16 else { return }
                let head = [UInt8](data.prefix(16))
                place = head[0..<8].reversed().reduce(0) { $0 << 8 | UInt64($1) }
                let new = CGSize(width: Int(head[8]) | Int(head[9]) << 8, height: Int(head[10]) | Int(head[11]) << 8)
                if new != size, new.width > 0, new.height > 0 { size = new }
                if problem != nil { problem = nil }
                if layer.status == .failed || layer.requiresFlushToResumeDecoding {
                    layer.flush()
                    if head[12] == 0 { place = 0; continue }
                }
                show([UInt8](data.dropFirst(16)))
            } catch {
                if AgentChat.cancelled(error) { return }
                problem = error.localizedDescription
                place = 0
                try? await Task.sleep(nanoseconds: 1_500_000_000)
            }
        }
    }

    private func show(_ data: [UInt8]) {
        var sets: [[UInt8]] = [], picture: [UInt8] = []
        for unit in AnnexB.units(data) {
            switch unit[0] & 31 {
            case 7: sets = [Array(unit)]
            case 8:
                sets.append(Array(unit))
                if let new = AnnexB.format(sets) { format = new }
            case 1, 5:
                // The first part of a picture starts at its first block, which is a 1 bit.
                if unit.count > 1, unit[unit.startIndex + 1] & 0x80 != 0 { enqueue(picture); picture = [] }
                withUnsafeBytes(of: UInt32(unit.count).bigEndian) { picture += $0 }
                picture += unit
            default: break
            }
        }
        enqueue(picture)
    }

    private func enqueue(_ picture: [UInt8]) {
        guard !picture.isEmpty, let format, let sample = AnnexB.sample(picture, format) else { return }
        layer.enqueue(sample)
    }

    /// kind: 0 down, 1 move, 2 up. The place goes from 0 to 1 across the picture.
    func touch(_ kind: Int, _ x: CGFloat, _ y: CGFloat) {
        let point = [kind, Int(min(max(x, 0), 1) * 10000), Int(min(max(y, 0), 1) * 10000)]
        held = kind == 2 ? nil : point
        points.append(point)
        if points.count > 60, let old = points.firstIndex(where: { $0[0] == 1 }) { points.remove(at: old) }
        send()
    }

    /// What was not sent yet is of no use any more, but a finger must not stay down over there.
    func leave() {
        waiting = []
        points = held.map { [[2, $0[1], $0[2]]] } ?? []
        held = nil
        send()
    }

    func press(_ key: String) { queue(["key": key]) }

    func type(_ text: String) {
        // Android's input command takes only these.
        let plain = text.filter { $0.isASCII && !$0.isNewline }
        if !plain.isEmpty { queue(["text": String(plain.prefix(500))]) }
        if text.contains(where: \.isNewline) { press("enter") }
    }

    private func queue(_ item: [String: Any]) {
        flushPoints()
        waiting.append(item)
        send()
    }

    private func flushPoints() {
        if !points.isEmpty { waiting.append(["touch": points]); points = [] }
    }

    /// One request at a time keeps the order; what comes meanwhile goes out together.
    private func send() {
        guard !sending else { return }
        sending = true
        Task {
            defer { sending = false }
            while true {
                if waiting.isEmpty { flushPoints() }
                guard !waiting.isEmpty else { return }
                let item = waiting.removeFirst()
                do {
                    try await host.post(path + "/input", item)
                    again = false
                } catch {
                    problem = error.localizedDescription
                    guard let up = (item["touch"] as? [[Int]])?.last, up[0] == 2, !again else { again = false; continue }
                    again = true
                    waiting.insert(["touch": [up]], at: 0)
                    try? await Task.sleep(nanoseconds: 500_000_000)
                }
            }
        }
    }
}

/// H.264 and H.265 as they come over the network, for the video hardware.
enum AnnexB {
    /// The units between the start codes, without them.
    static func units(_ data: [UInt8]) -> [ArraySlice<UInt8>] {
        var found: [ArraySlice<UInt8>] = [], start: Int?, i = 0
        while i + 2 < data.count {
            if data[i + 2] > 1 { i += 3; continue }
            if data[i] == 0, data[i + 1] == 0, data[i + 2] == 1 {
                if let start { add(data, start, i, &found) }
                start = i + 3
                i += 3
            } else { i += 1 }
        }
        if let start { add(data, start, data.count, &found) }
        return found.map { ArraySlice(Array($0)) }
    }

    private static func add(_ data: [UInt8], _ start: Int, _ end: Int, _ found: inout [ArraySlice<UInt8>]) {
        var end = end
        while end > start, data[end - 1] == 0 { end -= 1 }
        if end > start { found.append(data[start..<end]) }
    }

    /// The sets in the order of their types.
    static func format(_ sets: [[UInt8]], h265: Bool = false) -> CMVideoFormatDescription? {
        guard sets.count == (h265 ? 3 : 2) else { return nil }
        let sizes = sets.map(\.count)
        var format: CMVideoFormatDescription?
        Array(sets.joined()).withUnsafeBufferPointer { all in
            guard var next = all.baseAddress else { return }
            let places = sizes.map { size in defer { next += size }; return next }
            if h265 {
                CMVideoFormatDescriptionCreateFromHEVCParameterSets(allocator: nil, parameterSetCount: 3, parameterSetPointers: places, parameterSetSizes: sizes,
                                                                    nalUnitHeaderLength: 4, extensions: nil, formatDescriptionOut: &format)
            } else {
                CMVideoFormatDescriptionCreateFromH264ParameterSets(allocator: nil, parameterSetCount: 2, parameterSetPointers: places, parameterSetSizes: sizes,
                                                                    nalUnitHeaderLength: 4, formatDescriptionOut: &format)
            }
        }
        return format
    }

    static func sample(_ picture: [UInt8], _ format: CMVideoFormatDescription) -> CMSampleBuffer? {
        var block: CMBlockBuffer?, sample: CMSampleBuffer?
        var size = picture.count
        guard CMBlockBufferCreateWithMemoryBlock(allocator: nil, memoryBlock: nil, blockLength: size, blockAllocator: nil, customBlockSource: nil,
                                                 offsetToData: 0, dataLength: size, flags: kCMBlockBufferAssureMemoryNowFlag, blockBufferOut: &block) == noErr, let block,
              CMBlockBufferReplaceDataBytes(with: picture, blockBuffer: block, offsetIntoDestination: 0, dataLength: size) == noErr,
              CMSampleBufferCreateReady(allocator: nil, dataBuffer: block, formatDescription: format, sampleCount: 1, sampleTimingEntryCount: 0, sampleTimingArray: nil,
                                        sampleSizeEntryCount: 1, sampleSizeArray: &size, sampleBufferOut: &sample) == noErr, let sample else { return nil }
        atOnce(sample)
        return sample
    }

    /// What an encoder made, with the sets before a key picture.
    static func bytes(_ sample: CMSampleBuffer) -> [UInt8]? {
        guard let block = CMSampleBufferGetDataBuffer(sample), let format = CMSampleBufferGetFormatDescription(sample) else { return nil }
        var data = [UInt8](repeating: 0, count: CMBlockBufferGetDataLength(block)), found: [UInt8] = []
        guard CMBlockBufferCopyDataBytes(block, atOffset: 0, dataLength: data.count, destination: &data) == noErr else { return nil }
        let code: [UInt8] = [0, 0, 0, 1], all = CMSampleBufferGetSampleAttachmentsArray(sample, createIfNecessary: false) as? [[CFString: Any]]
        if all?.first?[kCMSampleAttachmentKey_NotSync] as? Bool != true {
            for index in 0..<2 {
                var set: UnsafePointer<UInt8>?, size = 0
                guard CMVideoFormatDescriptionGetH264ParameterSetAtIndex(format, parameterSetIndex: index, parameterSetPointerOut: &set, parameterSetSizeOut: &size,
                                                                         parameterSetCountOut: nil, nalUnitHeaderLengthOut: nil) == noErr else { return nil }
                found += code + UnsafeBufferPointer(start: set, count: size)
            }
        }
        var at = 0
        while at + 4 <= data.count {
            let size = data[at..<at + 4].reduce(0) { $0 << 8 | Int($1) }
            guard size <= data.count - at - 4 else { return nil }
            found += code + data[at + 4..<at + 4 + size]
            at += 4 + size
        }
        return found
    }

    /// Shown when it arrives, not at a time.
    static func atOnce(_ sample: CMSampleBuffer) {
        let all = CMSampleBufferGetSampleAttachmentsArray(sample, createIfNecessary: true) as? [NSMutableDictionary]
        all?.first?[kCMSampleAttachmentKey_DisplayImmediately as NSString] = true
    }
}

/// The picture. With `typing` it also takes touches and the keyboard.
private struct DevicePicture: UIViewRepresentable {
    let stream: DeviceStream
    var typing: Binding<Bool>?

    func makeUIView(context: Context) -> DeviceView { DeviceView(stream, takesTouches: typing != nil) }

    func updateUIView(_ view: DeviceView, context: Context) {
        view.stopped = { typing?.wrappedValue = false }
        guard let typing, typing.wrappedValue != view.isFirstResponder else { return }
        DispatchQueue.main.async { _ = typing.wrappedValue ? view.becomeFirstResponder() : view.resignFirstResponder() }
    }
}

private final class DeviceView: UIView, UIKeyInput {
    var stopped: () -> Void = {}
    private let stream: DeviceStream
    private var finger: UITouch?

    init(_ stream: DeviceStream, takesTouches: Bool) {
        self.stream = stream
        super.init(frame: .zero)
        isUserInteractionEnabled = takesTouches
        layer.addSublayer(stream.layer)
    }

    required init?(coder: NSCoder) { nil }

    override func layoutSubviews() {
        super.layoutSubviews()
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        stream.layer.frame = bounds
        CATransaction.commit()
    }

    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent?) {
        guard finger == nil else { return }
        finger = touches.first
        tell(0, touches)
    }
    override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent?) { tell(1, touches) }
    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent?) { tell(2, touches) }
    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent?) { tell(2, touches) }

    private func tell(_ kind: Int, _ touches: Set<UITouch>) {
        guard let finger, touches.contains(finger), bounds.width > 0, bounds.height > 0 else { return }
        let place = finger.location(in: self)
        stream.touch(kind, place.x / bounds.width, place.y / bounds.height)
        if kind == 2 { self.finger = nil }
    }

    override var canBecomeFirstResponder: Bool { isUserInteractionEnabled }
    override func resignFirstResponder() -> Bool {
        defer { stopped() }
        return super.resignFirstResponder()
    }
    var hasText: Bool { true }
    var keyboardType: UIKeyboardType = .asciiCapable
    var autocorrectionType: UITextAutocorrectionType = .no
    var autocapitalizationType: UITextAutocapitalizationType = .none
    func insertText(_ text: String) { stream.type(text) }
    func deleteBackward() { stream.press("delete") }
}
