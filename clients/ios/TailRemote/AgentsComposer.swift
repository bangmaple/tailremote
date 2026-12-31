import PhotosUI
import SwiftUI
import UniformTypeIdentifiers

/// The message box with what belongs to it: suggestions, files and dictation.
struct Composer: View {
    @ObservedObject var chat: AgentChat
    @Binding var sheet: ChatScreen.Sheet?
    @StateObject private var voice = Voice()
    @FocusState private var typing: Bool
    @State private var commands: [AgentOffer.Command] = []
    @State private var hint: String?
    @State private var pictures: [PhotosPickerItem] = []
    @State private var choosesPictures = false
    @State private var choosesFiles = false
    @State private var takesPicture = false
    @ScaledMetric private var rowHeight: CGFloat = 50

    /// Chosen pictures that are still on their way, maybe from iCloud.
    @State private var loading = 0

    private var isEmpty: Bool { chat.files.isEmpty && chat.draft.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty }
    private var startsCommand: Bool { chat.draft.range(of: #"^/\S*$"#, options: .regularExpression) != nil }

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            if startsCommand { suggestions }
            if let note = chat.note { Text(note).font(.footnote).foregroundStyle(.secondary).padding(.horizontal, 4) }
            if !chat.files.isEmpty { files }
            if voice.on || voice.problem != nil { VoiceBar(voice: voice) }
            box
        }
        .padding(.horizontal, 12).padding(.top, 6).padding(.bottom, 8)
        .frame(maxWidth: 784).frame(maxWidth: .infinity)
        .background(Color.agentPage)
        .task(id: chat.draft) { await suggest() }
        .onChange(of: chat.draft) { voice.typed($0) }
        .onDisappear { voice.stop() }
        .photosPicker(isPresented: $choosesPictures, selection: $pictures, maxSelectionCount: 10, matching: .images)
        .onChange(of: pictures) { items in
            guard !items.isEmpty else { return }
            pictures = []
            loading += 1
            Task {
                defer { loading -= 1 }
                for item in items {
                    do {
                        guard let data = try await item.loadTransferable(type: Data.self) else { throw CocoaError(.fileReadCorruptFile) }
                        chat.attach { try Attachment(picture: data) }
                    } catch { chat.note = error.localizedDescription }
                }
            }
        }
        .fileImporter(isPresented: $choosesFiles, allowedContentTypes: [.item], allowsMultipleSelection: true) { result in
            do { for file in try result.get() { chat.attach { try Attachment(copying: file) } } } catch { chat.note = error.localizedDescription }
        }
        .fullScreenCover(isPresented: $takesPicture) {
            Camera { data in if let data { chat.attach { try Attachment(picture: data) } }; takesPicture = false }.ignoresSafeArea()
        }
    }

    private var box: some View {
        HStack(alignment: .bottom, spacing: 0) {
            Menu {
                Section {
                    if UIImagePickerController.isSourceTypeAvailable(.camera) {
                        Button { takesPicture = true } label: { Label(words("Camera"), systemImage: "camera") }
                    }
                    Button { choosesPictures = true } label: { Label(words("Photos"), systemImage: "photo") }
                    Button { choosesFiles = true } label: { Label(words("Files"), systemImage: "doc") }
                    Button { chat.paste() } label: { Label(words("Paste"), systemImage: "doc.on.clipboard") }
                }
                Section {
                    Button { sheet = .history } label: { Label(words("Earlier messages"), systemImage: "clock.arrow.circlepath") }
                    Button { sheet = .settings } label: { Label(words("Agent settings"), systemImage: "slider.horizontal.3") }
                }
            } label: { icon("plus") }
            .menuOrder(.fixed)
            .accessibilityLabel(words("Add, history and settings"))
            TextField(words("Type / for commands"), text: $chat.draft, axis: .vertical)
                .lineLimit(1...6).focused($typing).padding(.vertical, 11)
                .accessibilityIdentifier("message")
                .onChange(of: sheet == nil) { if !$0 { typing = false } }
            Button { voice.on ? voice.stop() : voice.start(chat) } label: { icon(voice.on ? "mic.fill" : "mic") }
                .foregroundStyle(voice.on ? Color.agentBusy : .ink)
                .accessibilityLabel(words(voice.on ? "Stop dictation" : "Dictate"))
            Button {
                voice.stop()
                Task { await chat.send() }
            } label: {
                Group { if chat.sending || loading > 0 { ProgressView().tint(.white) } else { Image(systemName: "arrow.up").font(.system(size: 16, weight: .semibold)) } }
                    .frame(width: 34, height: 34)
                    .foregroundStyle(isEmpty ? Color.secondary : .white)
                    .background(isEmpty ? Color.agentRaised : Color(red: 0.15, green: 0.39, blue: 0.92), in: Circle())
                    .frame(width: 44, height: 44)
            }
            .disabled(isEmpty || chat.sending || loading > 0)
            .keyboardShortcut(.return, modifiers: .command)
            .accessibilityLabel(words("Send"))
        }
        .background(Color.agentSurface, in: RoundedRectangle(cornerRadius: 22))
    }

    private func icon(_ name: String) -> some View {
        Image(systemName: name).font(.system(size: 18)).frame(width: 44, height: 44).contentShape(Rectangle())
    }

    private var files: some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 8) {
                ForEach(chat.files) { file in
                    HStack(spacing: 6) {
                        if let picture = file.picture {
                            Image(uiImage: picture).resizable().scaledToFill().frame(width: 32, height: 32).clipShape(RoundedRectangle(cornerRadius: 6))
                        } else { Image(systemName: "doc") }
                        Text(file.name).font(.footnote).lineLimit(1).truncationMode(.middle).frame(maxWidth: 160)
                        Button { chat.remove(file) } label: { Image(systemName: "xmark").font(.system(size: 12, weight: .semibold)).frame(width: 32, height: 40) }
                            .accessibilityLabel(words("Remove %@", file.name)).disabled(chat.sending)
                    }
                    .padding(.leading, 8).background(Color.agentSurface, in: RoundedRectangle(cornerRadius: 12))
                }
            }
        }
    }

    // MARK: Commands

    private var suggestions: some View {
        Group {
            if commands.isEmpty { Text(hint ?? words("No such command")).font(.footnote).foregroundStyle(.secondary).padding(12) } else {
                ScrollView {
                    LazyVStack(alignment: .leading, spacing: 0) {
                        ForEach(commands, id: \.name) { command in
                            Button { chat.draft = "/\(command.name) "; typing = true } label: {
                                VStack(alignment: .leading, spacing: 1) {
                                    Text("/\(command.name)").foregroundColor(.ink) + Text(command.hint.map { $0.isEmpty ? "" : " \($0)" } ?? "").foregroundColor(.secondary)
                                    Text(command.text ?? "").font(.caption).foregroundStyle(.secondary)
                                }
                                .lineLimit(1).padding(.horizontal, 14)
                                .frame(maxWidth: .infinity, minHeight: rowHeight, maxHeight: rowHeight, alignment: .leading).contentShape(Rectangle())
                            }
                            .buttonStyle(.plain)
                        }
                    }
                }
                .frame(height: min(CGFloat(commands.count), 4.5) * rowHeight)
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(Color.agentSurface, in: RoundedRectangle(cornerRadius: 16))
    }

    private func suggest() async {
        guard startsCommand else { commands = []; return }
        if commands.isEmpty { hint = words("Loading commands") }
        do {
            let all = try await chat.offers().commands
            guard !Task.isCancelled else { return }
            commands = AgentRules.matching(all, chat.draft)
            hint = nil
        } catch { if !AgentChat.cancelled(error) { hint = error.localizedDescription } }
    }
}

/// Dictation into the message box.
@MainActor
final class Voice: ObservableObject {
    @Published private(set) var on = false
    @Published private(set) var problem: String?
    @Published private(set) var heard = false
    @Published var language = UserDefaults.standard.string(forKey: "voiceLanguage") ?? Voice.usual {
        didSet {
            UserDefaults.standard.set(language, forKey: "voiceLanguage")
            if on, let chat { start(chat) }
        }
    }
    static let languages = [("vi-VN", "Tiếng Việt"), ("en-US", "English")]
    private static var usual: String {
        let app = UserDefaults.standard.string(forKey: "lang") ?? ""
        return (app.isEmpty ? Locale.preferredLanguages.first ?? "" : app).hasPrefix("vi") ? "vi-VN" : "en-US"
    }

    private weak var chat: AgentChat?
    private var before = ""
    private var written = ""
    private var turn = 0
    private lazy var dictation = Dictation { [weak self] id, text, error in self?.hears(id, text, error) }

    func start(_ chat: AgentChat) {
        self.chat = chat
        problem = nil
        heard = false
        on = true
        before = chat.draft.isEmpty || chat.draft.last?.isWhitespace == true ? chat.draft : chat.draft + " "
        written = chat.draft
        turn += 1
        dictation.start(turn, language)
    }

    func stop() {
        guard on else { return }
        on = false
        dictation.stop()
    }

    /// What the person types wins: the next words would replace it.
    func typed(_ draft: String) { if on && draft != written { stop() } }

    private func hears(_ id: Int, _ text: String, _ error: String) {
        guard on, id == turn else { return }
        if !error.isEmpty {
            on = false
            problem = error == "not-allowed"
                ? words("The microphone or speech recognition is not allowed. Turn both on in the settings of this device.")
                : words("Speech recognition failed (%@). The keyboard's dictation key still works.", error)
            return
        }
        heard = true
        written = before + text
        chat?.draft = written
    }
}

private struct VoiceBar: View {
    @ObservedObject var voice: Voice
    var body: some View {
        HStack {
            Text(voice.problem ?? words(voice.heard ? "Writing what you say" : "Listening")).font(.footnote)
                .foregroundStyle(voice.problem == nil ? Color.secondary : .red)
            Spacer()
            Picker(words("Voice language"), selection: $voice.language) {
                ForEach(Voice.languages, id: \.0) { Text($0.1).tag($0.0) }
            }
            .pickerStyle(.menu).font(.footnote)
        }
        .padding(.leading, 4)
    }
}

private struct Camera: UIViewControllerRepresentable {
    let done: (Data?) -> Void
    func makeCoordinator() -> Coordinator { Coordinator(done: done) }
    func makeUIViewController(context: Context) -> UIImagePickerController {
        let camera = UIImagePickerController()
        camera.sourceType = .camera
        camera.delegate = context.coordinator
        return camera
    }
    func updateUIViewController(_ camera: UIImagePickerController, context: Context) {}

    final class Coordinator: NSObject, UIImagePickerControllerDelegate, UINavigationControllerDelegate {
        let done: (Data?) -> Void
        init(done: @escaping (Data?) -> Void) { self.done = done }
        func imagePickerControllerDidCancel(_ picker: UIImagePickerController) { done(nil) }
        func imagePickerController(_ picker: UIImagePickerController, didFinishPickingMediaWithInfo info: [UIImagePickerController.InfoKey: Any]) {
            done((info[.originalImage] as? UIImage)?.jpegData(compressionQuality: 0.9))
        }
    }
}
