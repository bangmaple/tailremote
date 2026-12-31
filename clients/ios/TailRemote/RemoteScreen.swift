import AVFoundation
import Combine
import PhotosUI
import QuickLook
import SwiftUI

/// A session and what the user chose for it.
@MainActor
final class RemoteModel: ObservableObject {
    let remote: Remote
    let view: RemoteView
    @Published private(set) var typing = false
    @Published private(set) var recording = false
    @Published private(set) var filming = false
    /// Files from the computer's clipboard, to look at and to share.
    @Published var opened: URL?
    private(set) var copied: [URL] = []
    @Published private(set) var notice: String?
    @Published var direct: Bool { didSet { view.direct = direct } }
    @Published var dataSaver: Bool { didSet { tellStream() } }
    private var microphone: Microphone?
    private var camera: FilmCamera?
    private let pads = Gamepads()
    /// Out of sight the connection stays, but quiet and small.
    private var quiet = false
    /// Counts the taps on camera and microphone: an old answer to a permission question must not switch them on.
    private var asked = 0
    private var watches: [AnyCancellable] = []

    init(_ address: URL, _ prefs: [String: String]) {
        var options = Remote.Options()
        options.fps = prefs["fpsCap"].flatMap(Int.init) ?? 60
        options.bitrate = prefs["bitrate"].flatMap(Int.init) ?? 0
        options.maxHeight = prefs["maxHeight"].flatMap(Int.init) ?? 0
        options.sound = prefs["audio"] != "false"
        remote = Remote(address, options)
        view = RemoteView(remote)
        direct = prefs["touch"] == "direct"
        dataSaver = prefs["dataSaver"] == "true"
        view.direct = direct
        view.typingChanged = { [weak self] in self?.typing = $0 }
        view.heldChanged = { [weak self] in self?.objectWillChange.send() }
        watches = [
            remote.objectWillChange.sink { [weak self] in self?.objectWillChange.send() },
            remote.$state.removeDuplicates().sink { [weak self] in if $0 == .live { self?.live() } else { self?.silence() } },
        ]
    }

    private func live() {
        view.linux = remote.platform == "linux"
        view.takesPen = remote.status["stylus"] as? Bool == true
        // They belong to the connection before.
        silence()
        if quiet { return tellStream() }
        listen()
        if dataSaver { tellStream() }
        view.becomeFirstResponder()
    }

    /// Nothing more from this phone's microphone, camera and game controllers.
    private func silence() {
        record(false)
        film(false)
        pads.stop()
    }

    private func listen() {
        guard remote.status["gamepad"] as? Bool == true else { return }
        pads.start { [remote] in remote.send(Core.input, $0) }
    }

    func hide(_ on: Bool) {
        guard quiet != on else { return }
        quiet = on
        if on {
            view.letGo()
            view.endEditing(true)
            view.resignFirstResponder()
            silence()
        } else if remote.state == .live {
            listen()
            view.becomeFirstResponder()
        }
        remote.mute(on || !remote.options.sound)
        remote.rest(on)
        tellStream()
    }

    func close() {
        view.letGo()
        silence()
        tasks.forEach { $0.cancel() }
        remote.removeFiles()
        remote.stop()
    }

    private func tellStream() {
        var change: [String: Any] = ["fps": quiet ? 30 : remote.options.fps, "updateBitrate": true]
        let most = quiet ? 1 : dataSaver ? 3 : remote.options.bitrate
        if most > 0 { change["maxBitrateMbps"] = most }
        remote.stream(change)
    }

    func choose(_ change: (inout Remote.Options) -> Void) {
        let old = remote.options
        change(&remote.options)
        objectWillChange.send()
        if old.fps != remote.options.fps { tellStream() }
        if old.sound != remote.options.sound { remote.mute(!remote.options.sound) }
        if old.display != remote.options.display || old.maxHeight != remote.options.maxHeight || remote.options.sound && !remote.askedForSound { remote.again() }
    }

    func record(_ on: Bool) {
        microphone?.stop()
        microphone = nil
        recording = false
        asked += 1
        guard on else { return }
        let mine = asked
        AVCaptureDevice.requestAccess(for: .audio) { allowed in
            DispatchQueue.main.async { [weak self] in
                guard let self, mine == asked, !quiet, microphone == nil else { return }
                guard allowed else { return say(words("The microphone is not allowed.")) }
                microphone = try? Microphone(remote.microphone())
                recording = microphone != nil
                if !recording { say(words("That did not work.")) }
            }
        }
    }

    func film(_ on: Bool) {
        camera?.stop()
        camera = nil
        filming = false
        asked += 1
        guard on else { return }
        let mine = asked
        AVCaptureDevice.requestAccess(for: .video) { allowed in
            DispatchQueue.main.async { [weak self] in
                guard let self, mine == asked, !quiet, remote.state == .live, camera == nil else { return }
                guard allowed else { return say(words("The camera is not allowed.")) }
                let to = remote.camera()
                camera = try? FilmCamera(send: to.send, waiting: to.waiting) { [weak self] in
                    self?.film(false)
                    self?.say(words("The camera stopped."))
                }
                filming = camera != nil
                if !filming { say(words("That did not work.")) }
            }
        }
    }

    func paste() {
        let board = UIPasteboard.general
        if board.hasImages, let picture = board.image { return start { await $0.paste(picture) } }
        guard let text = board.string, !text.isEmpty else { return say(words("There is nothing to paste.")) }
        start { model in model.pasted(await model.remote.request("POST", "/api/clipboard", ["text": text])) }
    }

    /// As a picture where the computer takes one and it is small enough (4 MiB), otherwise as a file.
    private func paste(_ picture: UIImage) async {
        say(words("Sending the picture"))
        let linux = remote.platform == "linux"
        let (png, jpeg) = await Task.detached { () -> (Data?, Data?) in
            let format = UIGraphicsImageRendererFormat()
            format.scale = picture.scale
            // A photo knows which way is up; a PNG does not.
            let png = linux ? UIGraphicsImageRenderer(size: picture.size, format: format).pngData { _ in picture.draw(at: .zero) } : nil
            return png.map { $0.count <= 4 << 20 } == true ? (png, nil) : (nil, picture.jpegData(compressionQuality: 0.9))
        }.value
        if Task.isCancelled { return }
        if let png { return pasted(await remote.request("POST", "/api/clipboard/image", data: png, "image/png", wait: 30)) }
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString), file = folder.appendingPathComponent("picture.jpg")
        defer { try? FileManager.default.removeItem(at: folder) }
        guard let jpeg, (try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)) != nil, (try? jpeg.write(to: file)) != nil else {
            return say(words("That did not work."))
        }
        pasted(await remote.uploadToClipboard(file))
    }

    private func pasted(_ reply: Remote.Reply) {
        if Task.isCancelled { return }
        guard reply.status == 200 else { return say(reply.error.isEmpty ? words("That did not work.") : reply.error) }
        // What the computer had copied before is no longer on its clipboard.
        remote.offered = []
        notice = nil
        if quiet { return }
        view.held = remote.platform == "macos" ? Wire.meta : Wire.control
        view.stroke("KeyV")
        view.forgetText()
    }

    /// Only when the user asks for it: a computer does not write to the phone's clipboard by itself.
    func copy() {
        start { model in
            let remote = model.remote, reply = await remote.request("GET", "/api/clipboard")
            if Task.isCancelled { return }
            guard reply.status == 200 else { return model.say(reply.error.isEmpty ? words("That did not work.") : reply.error) }
            let paths = (reply.json["files"] as? [String] ?? []).map { ("/api/files/get?path=" + Remote.escaped($0), $0) }
            let files = paths.isEmpty ? remote.offered.map { ("/api/files/download?token=" + Remote.escaped($0.token), $0.name) } : paths
            if !files.isEmpty {
                var got: [URL] = []
                for (path, name) in files.prefix(100) {
                    model.say(words("Loading %@", (name as NSString).lastPathComponent))
                    if let file = await remote.download(path, name).0 { got.append(file) }
                    if Task.isCancelled { return }
                }
                if got.count < files.count { model.say(words("Files that did not load: %d", files.count - got.count)) } else { model.notice = nil }
                model.copied = got
                model.opened = got.first
            } else if let text = reply.json["text"] as? String, !text.isEmpty {
                UIPasteboard.general.string = text
                model.say(words("Copied"))
            } else if reply.json["image"] as? Bool == true {
                let picture = await remote.request("GET", "/api/clipboard/image", wait: 30)
                if Task.isCancelled { return }
                guard picture.status == 200, UIImage(data: picture.data) != nil else { return model.say(words("That did not work.")) }
                UIPasteboard.general.setData(picture.data, forPasteboardType: "public.png")
                model.say(words("Copied"))
            } else {
                model.say(words("The clipboard of the computer is empty."))
            }
        }
    }

    func secureKeys() {
        if remote.platform == "windows" { return remote.send(Core.input, Array("sas".utf8)) }
        view.held = Wire.control | Wire.alt
        view.stroke("Delete")
    }

    private var tasks: [Task<Void, Never>] = []

    /// Ends with the session.
    private func start(_ step: @escaping @MainActor (RemoteModel) async -> Void) { tasks.append(Task { await step(self) }) }

    func send(files: [URL]) { start { await $0.upload(files) } }

    private func upload(_ files: [URL]) async {
        var sent = 0
        for file in files {
            if Task.isCancelled { return }
            say(words("Sending %@", file.lastPathComponent))
            let open = file.startAccessingSecurityScopedResource()
            let ok = await remote.upload(file)
            if open { file.stopAccessingSecurityScopedResource() }
            if ok { sent += 1 } else { say(words("%@ was not sent.", file.lastPathComponent)); try? await Task.sleep(nanoseconds: 2_000_000_000) }
        }
        if sent > 0 { say(words("Files sent: %d", sent)) }
    }

    func send(photos: [PhotosPickerItem]) {
        start { model in
            let folder = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
            try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
            defer { try? FileManager.default.removeItem(at: folder) }
            var files: [URL] = []
            for (index, photo) in photos.enumerated() {
                if Task.isCancelled { return }
                let file = folder.appendingPathComponent("photo-\(Int(Date().timeIntervalSince1970))-\(index + 1).\(photo.supportedContentTypes.first?.preferredFilenameExtension ?? "jpg")")
                guard let data = try? await photo.loadTransferable(type: Data.self), (try? data.write(to: file)) != nil else { continue }
                files.append(file)
            }
            if files.isEmpty { model.say(words("That did not work.")) } else { await model.upload(files) }
        }
    }

    private func say(_ text: String) {
        notice = text
        Task {
            try? await Task.sleep(nanoseconds: 2_500_000_000)
            if notice == text { notice = nil }
        }
    }
}

/// One computer on screen: its picture, one small bar, and one menu for everything else.
struct RemoteScreen: View {
    enum Action { case minimize, disconnect, agents, touch(Bool) }

    let minimized: Bool
    let act: (Action) -> Void
    @StateObject private var model: RemoteModel
    @State private var menu = false
    @State private var files = false
    @State private var photos = false
    @State private var browsing = false
    @State private var chosen: [PhotosPickerItem] = []
    /// Runs once the menu is gone, because iOS shows one sheet at a time.
    @State private var after: (() -> Void)?
    @Environment(\.scenePhase) private var scenePhase

    init(address: URL, prefs: [String: String], minimized: Bool, act: @escaping (Action) -> Void) {
        self.minimized = minimized
        self.act = act
        _model = StateObject(wrappedValue: RemoteModel(address, prefs))
    }

    private var hidden: Bool { minimized || scenePhase == .background }

    var body: some View {
        ZStack(alignment: .topTrailing) {
            Color.black.ignoresSafeArea()
            VStack(spacing: 0) {
                RemotePicture(view: model.view).ignoresSafeArea(.container, edges: model.typing ? [.top, .horizontal] : .all)
                if model.typing { KeyRow(model: model) }
            }
            if model.remote.state != .live { Cover(model: model) }
            bar.padding(8)
        }
        .overlay(alignment: .bottom) {
            if let notice = model.notice {
                Text(notice).font(.subheadline).foregroundStyle(.white).padding(.horizontal, 16).padding(.vertical, 10)
                    .background(Color(white: 0.17), in: Capsule()).padding(.bottom, 60).allowsHitTesting(false)
            }
        }
        .environment(\.colorScheme, .dark)
        .onAppear { model.hide(hidden) }
        .onChange(of: hidden) { on in
            if on { menu = false; browsing = false }
            model.hide(on)
        }
        .onDisappear { model.close() }
        .sheet(isPresented: $menu, onDismiss: { after?(); after = nil }) {
            RemoteMenu(model: model) { next in
                after = next
                menu = false
            } files: { files = true } photos: { photos = true } browse: { browsing = true } act: { act($0) }
        }
        .sheet(isPresented: $browsing) { RemoteFiles(remote: model.remote) }
        .quickLookPreview($model.opened, in: model.copied)
        .fileImporter(isPresented: $files, allowedContentTypes: [.item], allowsMultipleSelection: true) {
            if case .success(let urls) = $0, !urls.isEmpty { model.send(files: urls) }
        }
        .photosPicker(isPresented: $photos, selection: $chosen, maxSelectionCount: 20)
        .onChange(of: chosen) {
            if !$0.isEmpty { model.send(photos: $0); chosen = [] }
        }
    }

    private var bar: some View {
        HStack(spacing: 0) {
            button("chevron.down", "Minimize") { act(.minimize) }
            button(model.typing ? "keyboard.chevron.compact.down" : "keyboard", "Keyboard") { model.view.keyboard(!model.typing) }
            button(model.direct ? "hand.point.up.left" : "cursorarrow", model.direct ? "Switch to trackpad" : "Switch to touch") {
                model.direct.toggle()
                act(.touch(model.direct))
            }
            button("ellipsis", "More") { menu = true }
        }
        .background(Color(white: 0.17).opacity(0.9), in: Capsule())
    }

    private func button(_ icon: String, _ name: LocalizedStringKey, _ tapped: @escaping () -> Void) -> some View {
        Button(action: tapped) { Image(systemName: icon).font(.system(size: 17, weight: .medium)).frame(width: 46, height: 44).contentShape(Rectangle()) }
            .foregroundStyle(.white).accessibilityLabel(Text(name))
    }
}

/// The keys a phone does not have, above its keyboard.
private struct KeyRow: View {
    @ObservedObject var model: RemoteModel

    private static let modifiers: [(String, UInt8)] = [("Ctrl", Wire.control), ("Alt", Wire.alt), ("Shift", Wire.shift), ("Super", Wire.meta)]
    private static let keys = [("←", "ArrowLeft"), ("↑", "ArrowUp"), ("↓", "ArrowDown"), ("→", "ArrowRight"), ("Del", "Delete"), ("Home", "Home"), ("End", "End"),
                               ("PgUp", "PageUp"), ("PgDn", "PageDown"), ("F1", "F1"), ("F2", "F2"), ("F5", "F5"), ("F11", "F11"), ("F12", "F12")]

    var body: some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 6) {
                key("Esc", "Escape")
                key("Tab", "Tab")
                ForEach(Self.modifiers, id: \.1) { name, bit in
                    let on = model.view.held & bit != 0
                    cap(model.remote.platform == "macos" ? ["Alt": "Option", "Super": "Cmd"][name] ?? name : name, on) { model.view.held ^= bit }
                        .accessibilityAddTraits(on ? .isSelected : [])
                }
                ForEach(Self.keys, id: \.1) { key($0.0, $0.1) }
            }
            .padding(6)
        }
        .background(Color(white: 0.1))
    }

    private func key(_ name: String, _ code: String) -> some View {
        cap(name, false) {
            model.view.stroke(code)
            model.view.forgetText()
        }
    }

    private func cap(_ name: String, _ on: Bool, _ tapped: @escaping () -> Void) -> some View {
        Button(action: tapped) {
            Text(verbatim: name).font(.subheadline).padding(.horizontal, 10).frame(minWidth: 44, minHeight: 40)
                .background(on ? Color.blue : Color(white: 0.2), in: RoundedRectangle(cornerRadius: 10))
        }
        .foregroundStyle(.white)
    }
}

/// Over the picture while there is none, or while the computer wants something.
private struct Cover: View {
    @ObservedObject var model: RemoteModel
    @State private var text = ""

    private var remote: Remote { model.remote }

    var body: some View {
        VStack(spacing: 12) {
            switch remote.state {
            case .connecting, .live:
                ProgressView().controlSize(.large)
                title(remote.wasLive ? "Reconnecting…" : "Connecting…")
            case .code:
                title("Enter the access code")
                TextField("Access code", text: $text).textInputAutocapitalization(.characters).autocorrectionDisabled().submitLabel(.go).modifier(Field()).onSubmit(send)
                button("Connect", send)
            case .locked:
                title("The computer is locked")
                SecureField("Password", text: $text).submitLabel(.go).modifier(Field()).onSubmit(send)
                button("Unlock", send)
            case .reversed:
                title("That computer is controlling this one or another. Take over?")
                button("Take over") { remote.again(switchDirection: true) }
            case .stopped:
                title(remote.detail.isEmpty ? "The computer did not accept the connection." : "Not connected")
                button("Connect again") { remote.again() }
            }
        }
        .padding(24)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(remote.state == .connecting && remote.wasLive ? Color.black.opacity(0.6) : Color(white: 0.1), ignoresSafeAreaEdges: .all)
        .onChange(of: remote.state) { _ in text = "" }
    }

    private func title(_ key: LocalizedStringKey) -> some View {
        VStack(spacing: 6) {
            Text(key).font(.headline)
            if !remote.detail.isEmpty { Text(remote.detail).font(.subheadline).foregroundStyle(.secondary) }
        }
        .multilineTextAlignment(.center)
    }

    private func button(_ key: LocalizedStringKey, _ tapped: @escaping () -> Void) -> some View {
        Button(action: tapped) { Text(key).fontWeight(.medium).frame(width: 280, height: 48).background(Color.blue, in: RoundedRectangle(cornerRadius: 14)) }
            .foregroundStyle(.white)
    }

    private func send() {
        guard !text.isEmpty else { return }
        if remote.state == .code { remote.signIn(text) } else { remote.unlock(text) }
    }

    private struct Field: ViewModifier {
        func body(content: Content) -> some View {
            content.padding(.horizontal, 16).frame(width: 280, height: 48).background(Color(white: 0.17), in: RoundedRectangle(cornerRadius: 14))
        }
    }
}

private struct RemoteMenu: View {
    @ObservedObject var model: RemoteModel
    /// Closes the menu, then does this.
    let leave: (@escaping () -> Void) -> Void
    let files: () -> Void
    let photos: () -> Void
    let browse: () -> Void
    let act: (RemoteScreen.Action) -> Void

    private var remote: Remote { model.remote }
    private func option<T>(_ path: WritableKeyPath<Remote.Options, T>) -> Binding<T> {
        Binding(get: { remote.options[keyPath: path] }, set: { value in model.choose { $0[keyPath: path] = value } })
    }

    var body: some View {
        NavigationStack {
            List {
                Section {
                    if remote.displays.count > 1 {
                        Picker(selection: Binding(get: { remote.display?["id"] as? String ?? "" }, set: { id in model.choose { $0.display = id } })) {
                            ForEach(remote.displays.indices, id: \.self) { Text(Self.name(remote.displays[$0])).tag(remote.displays[$0]["id"] as? String ?? "") }
                        } label: { Label("Display", systemImage: "display") }
                    }
                    Picker(selection: option(\.maxHeight)) {
                        Text("Default").tag(0)
                        ForEach([2160, 1440, 1080, 720], id: \.self) { Text(verbatim: "\($0)p").tag($0) }
                    } label: { Label("Resolution", systemImage: "aspectratio") }
                    Picker(selection: option(\.fps)) {
                        ForEach([30, 60, 90, 120], id: \.self) { Text(verbatim: "\($0)").tag($0) }
                    } label: { Label("Frame rate", systemImage: "speedometer") }
                    Toggle(isOn: $model.dataSaver) { Label("Data Saver", systemImage: "leaf") }
                    row("Show the whole picture", "arrow.up.left.and.arrow.down.right") { model.view.wholePicture() }
                }
                Section {
                    Toggle(isOn: option(\.sound)) { Label("Sound", systemImage: "speaker.wave.2") }
                    Toggle(isOn: Binding(get: { model.recording }, set: { model.record($0) })) { Label("Microphone", systemImage: "mic") }
                    if remote.platform == "linux" {
                        Toggle(isOn: Binding(get: { model.filming }, set: { model.film($0) })) { Label("Camera", systemImage: "video") }
                    }
                }
                Section {
                    row("Paste from this phone", "doc.on.clipboard") { model.paste() }
                    row("Copy from this computer", "arrow.down.doc") { model.copy() }
                    row("Files on this computer", "folder", browse)
                    row("Send files", "square.and.arrow.up", files)
                    row("Send photos", "photo", photos)
                    row("Ctrl+Alt+Del", "command") { model.secureKeys() }
                }
                Section {
                    row("AI agents", "sparkles") { act(.agents) }
                    row("Disconnect", "xmark.circle") { act(.disconnect) }.foregroundStyle(.red)
                }
            }
            .foregroundStyle(.primary)
            .navigationTitle(Text(verbatim: remote.status["name"] as? String ?? ""))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .confirmationAction) { Button("Done") { leave {} } } }
        }
        .presentationDetents([.medium, .large])
    }

    private func row(_ name: LocalizedStringKey, _ icon: String, _ tapped: @escaping () -> Void) -> some View {
        Button { leave(tapped) } label: { Label(name, systemImage: icon) }
    }

    private static func name(_ display: [String: Any]) -> String {
        let name = display["name"] as? String ?? "", size = [display["width"], display["height"]].compactMap { $0 as? Int }.map(String.init).joined(separator: " × ")
        return (name.isEmpty ? display["id"] as? String ?? "" : name) + (size.isEmpty ? "" : ", " + size)
    }
}
