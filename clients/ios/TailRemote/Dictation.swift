import AVFoundation
import Speech
import UIKit

/// Turns speech into text. WebKit's own recognizer hears nothing while the page plays the computer's sound.
@MainActor
final class Dictation {
    /// The part of the Web Speech API that web/agents/voice.js uses.
    static let shim = """
    (() => {
      let last = 0, open = null;
      const tell = (body) => webkit.messageHandlers.speech.postMessage(body);
      window.SpeechRecognition = class {
        start() { this.id = ++last; open = this; tell({ id: this.id, lang: this.lang || '' }); }
        abort() { if (open !== this) return; open = null; tell({}); setTimeout(() => this.onend?.()); }
      };
      window.tailremoteHeard = (id, text, error) => {
        const it = open;
        if (it?.id !== id) return;
        if (!error) return it.onresult?.({ resultIndex: 0, results: [Object.assign([{ transcript: text }], { isFinal: false })] });
        open = null;
        it.onerror?.({ error });
        it.onend?.();
      };
    })();
    """

    /// Gets the number given to `start`, all text heard since then, and what went wrong or "".
    private let hears: (Int, String, String) -> Void
    private let engine = AVAudioEngine()
    private var recognizer: SFSpeechRecognizer?
    private var task: SFSpeechRecognitionTask?
    /// The caller's number for what it listens to now. 0 is off.
    private var id = 0
    private var kept = ""
    private var part = ""
    private var stretch = 0
    private var watchers: [NSObjectProtocol] = []

    init(hears: @escaping (Int, String, String) -> Void) {
        self.hears = hears
        let center = NotificationCenter.default
        func on(_ name: Notification.Name, _ object: Any? = nil, _ run: @escaping @MainActor (Dictation, Notification) -> Void) {
            watchers.append(center.addObserver(forName: name, object: object, queue: .main) { [weak self] note in
                MainActor.assumeIsolated { if let self, self.id != 0 { run(self, note) } }
            })
        }
        on(UIApplication.didEnterBackgroundNotification) { me, _ in me.fail("interrupted") }
        on(AVAudioSession.interruptionNotification) { me, note in
            let type = note.userInfo?[AVAudioSessionInterruptionTypeKey] as? UInt
            if type == AVAudioSession.InterruptionType.began.rawValue { me.fail("interrupted") }
        }
        // Another microphone or speaker stops the engine.
        on(.AVAudioEngineConfigurationChange, engine) { me, _ in if me.task != nil { me.next() } }
    }

    deinit { watchers.forEach(NotificationCenter.default.removeObserver) }

    func start(_ id: Int, _ language: String) {
        stop()
        self.id = id
        SFSpeechRecognizer.requestAuthorization { @Sendable [weak self] status in
            AVAudioSession.sharedInstance().requestRecordPermission { @Sendable [weak self] allowed in
                Task { @MainActor in
                    guard let self, self.id == id else { return }
                    guard status == .authorized, allowed else { return self.fail("not-allowed") }
                    self.listen(language)
                }
            }
        }
    }

    func stop() {
        id = 0
        stretch += 1
        kept = ""
        part = ""
        guard let task else { return }
        task.cancel()
        self.task = nil
        engine.inputNode.removeTap(onBus: 0)
        engine.stop()
        // In the background the session keeps the app awake for questions, see AskWatch.
        if UIApplication.shared.applicationState == .active {
            try? AVAudioSession.sharedInstance().setActive(false, options: .notifyOthersOnDeactivation)
        }
    }

    private func listen(_ language: String) {
        recognizer = SFSpeechRecognizer(locale: Locale(identifier: language))
        guard let recognizer else { return fail("language-not-supported") }
        guard recognizer.isAvailable else { return fail("network") }
        do {
            let audio = AVAudioSession.sharedInstance()
            // Mixing lets the computer's sound go on.
            try audio.setCategory(.playAndRecord, options: [.mixWithOthers, .defaultToSpeaker, .allowBluetoothA2DP])
            try audio.setActive(true)
        } catch {
            return fail(error.localizedDescription)
        }
        next()
    }

    /// Starts the next stretch. iOS ends one after a pause or a minute, and the next text begins from nothing.
    private func next() {
        stretch += 1
        let mine = stretch
        if !part.isEmpty { kept += part + " " }
        part = ""
        task?.cancel()
        let request = SFSpeechAudioBufferRecognitionRequest()
        request.shouldReportPartialResults = true
        request.addsPunctuation = true
        let input = engine.inputNode
        let format = input.outputFormat(forBus: 0)
        // installTap ends the app without a usable microphone.
        guard format.sampleRate > 0, format.channelCount > 0 else { return fail("audio-capture") }
        Self.connect(input, format, to: request)
        task = recognizer?.recognitionTask(with: request) { [weak self] result, error in
            let text = result?.bestTranscription.formattedString ?? ""
            let over = result?.isFinal == true || result?.speechRecognitionMetadata != nil
            self?.heard(mine, text, over, error as NSError?)
        }
        guard !engine.isRunning else { return }
        do { try engine.start() } catch { fail(error.localizedDescription) }
    }

    /// Outside the main actor, because the audio thread runs the block.
    private nonisolated static func connect(_ input: AVAudioInputNode, _ format: AVAudioFormat, to request: SFSpeechAudioBufferRecognitionRequest) {
        input.removeTap(onBus: 0)
        input.installTap(onBus: 0, bufferSize: 1024, format: format) { buffer, _ in request.append(buffer) }
    }

    private func heard(_ mine: Int, _ text: String, _ over: Bool, _ error: NSError?) {
        guard id != 0, mine == stretch else { return }
        if !text.isEmpty {
            part = text
            tell(kept + part, "")
        }
        // 1110: nothing was said.
        if let error, part.isEmpty, error.code != 1110 { return fail(error.localizedDescription) }
        if over || error != nil { next() }
    }

    private func fail(_ error: String) {
        tell("", error)
        stop()
    }

    private func tell(_ text: String, _ error: String) { hears(id, text, error) }

    /// The call that hands this to the page.
    static func script(_ id: Int, _ text: String, _ error: String) -> String {
        guard let data = try? JSONEncoder().encode([text, error]), let list = String(data: data, encoding: .utf8) else { return "null" }
        return "window.tailremoteHeard?.(\(id), ...\(list)); null"
    }
}
