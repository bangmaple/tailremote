import SwiftUI
import UserNotifications

@main
struct TailRemoteApp: App {
    @UIApplicationDelegateAdaptor(Menus.self) private var menus

    var body: some Scene {
        WindowGroup { Root() }
    }
}

/// The iPad menu bar's shortcuts win over the page, so most of them go while a computer is on screen.
final class Menus: UIResponder, UIApplicationDelegate {
    /// Here, because an answer from a notification can start the app without its screen.
    func application(_ application: UIApplication, didFinishLaunchingWithOptions options: [UIApplication.LaunchOptionsKey: Any]?) -> Bool {
        UNUserNotificationCenter.current().delegate = AskWatch.shared
        return true
    }

    static var inSession = false { didSet { UIMenuSystem.main.setNeedsRebuild() } }

    override func buildMenu(with builder: UIMenuBuilder) {
        super.buildMenu(with: builder)
        guard builder.system == .main, Self.inSession else { return }
        for menu: UIMenu.Identifier in [.application, .file, .find, .format, .view, .window, .help] {
            builder.remove(menu: menu)
        }
    }
}

struct Root: View {
    @AppStorage("theme") private var theme = ""
    @AppStorage("lang") private var lang = ""

    var body: some View {
        ContentView()
            .environment(\.locale, lang.isEmpty ? .current : Locale(identifier: lang))
            .preferredColorScheme(theme == "light" ? .light : .dark)
            .tint(.ink)
    }
}

/// The same neutrals as the page the viewer shows.
extension Color {
    static let page = themed(0xFAFAFA, 0x09090B)
    static let card = themed(0xFFFFFF, 0x141417)
    static let line = themed(0xE4E4E7, 0x27272A)
    static let ink = themed(0x18181B, 0xF4F4F5)

    static func themed(_ light: Int, _ dark: Int) -> Color {
        Color(uiColor: UIColor { traits in
            let hex = traits.userInterfaceStyle == .light ? light : dark
            return UIColor(red: CGFloat(hex >> 16 & 255) / 255, green: CGFloat(hex >> 8 & 255) / 255,
                           blue: CGFloat(hex & 255) / 255, alpha: 1)
        })
    }
}

/// iPad layouts apply on a wide window only; a narrow Split View gets the phone's.
@MainActor private let isPad = UIDevice.current.userInterfaceIdiom == .pad

struct ContentView: View {
    /// One of the host's pages, over the tabs.
    @State private var page: URL?
    /// The computer whose agents are on screen, over everything else.
    @State private var agents: Computer?
    @AppStorage("agentScale") private var agentScale = 1.0
    /// The computers that stay connected. At most one of them is on screen.
    @State private var sessions: [Session] = []
    @State private var front: URL?
    @State private var problem: String?
    @State private var leaving = false
    @State private var tab = 0
    @StateObject private var ai = AIWatch()
    @ObservedObject private var asks = AskWatch.shared
    @Environment(\.scenePhase) private var scenePhase

    struct Session: Identifiable {
        let address: URL
        var hasBar = false
        var id: URL { address }
    }

    private var inSession: Bool { front != nil }

    private func open(_ address: URL) {
        if address.path.hasPrefix("/agents") {
            showAgents(address)
            return
        }
        if address.path.hasPrefix("/settings") {
            page = address
            return
        }
        if let known = sessions.first(where: { Address.sameOrigin($0.address, address) }) {
            front = known.address
        } else {
            sessions.append(Session(address: address))
            front = address
        }
    }

    private func showAgents(_ address: URL) {
        agents = SavedComputers.load().first { Address.sameOrigin($0.address, address) } ?? Computer(address: address)
    }

    private func close(_ address: URL) {
        sessions.removeAll { $0.address == address }
        if front == address { front = nil }
    }

    var body: some View {
        screen
            .task(id: scenePhase != .background && !inSession) {
                if scenePhase != .background && !inSession { await ai.watch() }
            }
            .onAppear { asks.start() }
            .onChange(of: scenePhase) {
                if $0 == .background { asks.background(true) }
                if $0 == .active {
                    asks.background(false)
                    asks.start()
                }
            }
            .onChange(of: front == nil && page == nil && agents == nil && tab == 0) {
                ai.onDevices = $0
                asks.onDevices = $0
                // A computer may have been added, renamed or deleted.
                asks.start()
            }
            .onChange(of: page) { if let address = $0 { ai.opened(address) } }
            .onChange(of: agents) { if let address = $0?.address { ai.opened(address) } }
            .onChange(of: front) {
                if let address = $0 {
                    ai.opened(address)
                    asks.opened(address)
                }
                Menus.inSession = $0 != nil
                UIApplication.shared.isIdleTimerDisabled = $0 != nil
            }
            .onChange(of: asks.tapped) { tapped in
                guard tapped != nil else { return }
                asks.tapped = nil
                if !inSession && agents == nil {
                    page = nil
                    tab = 0
                }
            }
            // Closes by itself once the question is answered, here or elsewhere.
            .sheet(item: Binding(get: { asks.waiting }, set: { if $0 == nil { asks.wanted = nil } })) { waiting in
                ScrollView {
                    VStack(alignment: .leading, spacing: 8) {
                        AskView(ask: waiting.ask, order: [waiting.id]) { body in
                            problem = nil
                            Task { problem = await asks.answer(waiting.computer, waiting.id, body) }
                        }
                        if let problem { Text(problem).font(.footnote).foregroundStyle(.red) }
                    }
                    .padding(20)
                }
                .presentationDetents([.medium, .large])
            }
    }

    private func defaults(_ address: URL) -> String {
        SavedComputers.load().first { Address.sameOrigin($0.address, address) }?.defaultsScript ?? ""
    }

    private var screen: some View {
        ZStack {
            under.accessibilityHidden(inSession || agents != nil)
            ForEach(sessions) { session in
                viewer(session)
                    .opacity(session.address == front ? 1 : 0)
                    .allowsHitTesting(session.address == front)
                    .accessibilityHidden(session.address != front || agents != nil)
            }
            if let agents {
                Scaled(scale: agentScale) { AgentsScreen(list: .of(agents)) { withAnimation { self.agents = nil } } }
                    .background(Color.agentPage.ignoresSafeArea()).id(agents.id)
                    .accessibilityAddTraits(.isModal)
                    .transition(.move(edge: .bottom)).zIndex(1)
            }
        }
        .persistentSystemOverlays(inSession && agents == nil ? .hidden : .automatic)
        // The first swipe from an edge stays with the computer on screen.
        .defersSystemGestures(on: isPad && inSession && agents == nil ? .all : [])
        // On iPad a dialog is a popover, and the button that opens it is inside the page: use a centred alert.
        .confirmationDialog("Leave this computer?", isPresented: Binding(get: { leaving && !isPad }, set: { leaving = $0 }),
                            titleVisibility: .visible) { choices }
        .alert("Leave this computer?", isPresented: Binding(get: { leaving && isPad }, set: { leaving = $0 })) {
            choices
            Button("Cancel", role: .cancel) {}
        }
    }

    @ViewBuilder private var choices: some View {
        Button("Minimize") { front = nil }
        Button("Disconnect", role: .destructive) { if let front { close(front) } }
    }

    private func viewer(_ session: Session) -> some View {
        Viewer(address: session.address, defaults: defaults(session.address), minimized: session.address != front || agents != nil) { message in
            problem = message
            close(session.address)
        } said: { message in
            if message == "bar", let index = sessions.firstIndex(where: { $0.id == session.id }) { sessions[index].hasBar = true }
            if message == "disconnect", front == session.address { leaving = true }
            if message == "agents", front == session.address { withAnimation { showAgents(session.address) } }
        }
        .ignoresSafeArea(.container)
        .overlay(alignment: .topLeading) {
            // For pages without a bottom bar: older hosts, or a page that did not load.
            if !session.hasBar {
                Button { leaving = true } label: {
                    // Not .opacity on the button: over the web view its taps then go to the page.
                    Image("x").opacity(0.5).padding(10).background(.thinMaterial, in: Circle())
                }
                .accessibilityLabel("Disconnect")
                .padding(8)
            }
        }
    }

    @ViewBuilder private var under: some View {
        if let page {
            // These pages have their own header, so the way back sits above them, not on top.
            VStack(spacing: 0) {
                HStack {
                    Button("Done") { self.page = nil }.frame(minWidth: 60, minHeight: 44)
                    Spacer()
                }
                .padding(.horizontal, 8)
                Viewer(address: page, defaults: defaults(page)) { message in
                    problem = message
                    self.page = nil
                } said: { _ in }
                    .ignoresSafeArea(.container, edges: .bottom)
            }
            .background(Color.page)
        } else {
            TabView(selection: $tab) {
                Home(ai: ai, problem: $problem, connected: sessions.map(\.address), close: close, open: open)
                    .tabItem { Label("Devices", image: "monitor") }.tag(0)
                SettingsTab(open: open)
                    .tabItem { Label("Settings", image: "settings") }.tag(1)
            }
        }
    }
}

struct SettingsTab: View {
    let open: (URL) -> Void
    @AppStorage("theme") private var theme = ""
    @AppStorage("lang") private var lang = ""
    @AppStorage("agentAlerts") private var agentAlerts = true
    @Environment(\.horizontalSizeClass) private var width
    @State private var computers = SavedComputers.load()
    @State private var global = GlobalPrefs.load()
    /// The iPad sidebar's choice: "all", "app" or a computer's id.
    @State private var item: String? = "all"

    private func info(_ key: String) -> String { Bundle.main.infoDictionary?[key] as? String ?? "" }

    var body: some View {
        if isPad && width == .regular { split } else { stack }
    }

    private var stack: some View {
        NavigationStack {
            List {
                ForEach(computers) { computer in
                    NavigationLink {
                        DeviceSettings(computer: computer, open: open)
                    } label: {
                        label(computer)
                    }
                    .listRowBackground(Color.card)
                }
                if computers.isEmpty { none }
                forAll
                app
            }
            .scrollContentBackground(.hidden)
            .background(Color.page)
            .navigationTitle("Settings")
            .onAppear { computers = SavedComputers.load() }
        }
    }

    private var split: some View {
        NavigationSplitView(columnVisibility: .constant(.all)) {
            List(selection: $item) {
                Section {
                    Label("For all computers", image: "monitor").tag("all")
                    Label("App", image: "settings").tag("app")
                }
                Section("Devices") {
                    ForEach(computers) { label($0).tag($0.id) }
                    if computers.isEmpty { none }
                }
            }
            .navigationTitle("Settings")
            .navigationSplitViewColumnWidth(min: 220, ideal: 280)
        } detail: {
            NavigationStack {
                if let item, let computer = SavedComputers.load().first(where: { $0.id == item }) {
                    DeviceSettings(computer: computer, open: open).readableWidth().id(item)
                } else {
                    List {
                        if item == "app" { app } else { forAll }
                    }
                    .scrollContentBackground(.hidden)
                    .readableWidth()
                    .navigationTitle(item == "app" ? Text("App") : Text("For all computers"))
                }
            }
        }
        .navigationSplitViewStyle(.balanced)
        .onAppear { computers = SavedComputers.load() }
    }

    private func label(_ computer: Computer) -> some View {
        VStack(alignment: .leading) {
            Text(computer.name).fontWeight(.medium)
            Text(computer.place).font(.subheadline).foregroundStyle(.secondary)
        }
    }

    private var none: some View {
        Text("Computers you connect to appear here.").foregroundStyle(.secondary).listRowBackground(Color.card)
    }

    private var forAll: some View {
        PrefsSection(title: "For all computers", prefs: Binding(get: { global }, set: {
            global = $0
            GlobalPrefs.save($0)
        }))
    }

    @ViewBuilder private var app: some View {
        Section("App") {
            Picker("Language", selection: $lang) {
                Text("Default").tag("")
                Text(verbatim: "English").tag("en")
                Text(verbatim: "Tiếng Việt").tag("vi")
            }
            Picker("Theme", selection: $theme) {
                Text("Dark").tag("")
                Text("Light").tag("light")
            }
            Toggle(isOn: $agentAlerts) {
                Text("Agent questions")
                Text("Notifies you when an agent waits for you, also while the app is in the background. Uses some battery.")
            }
            .onChange(of: agentAlerts) { _ in AskWatch.shared.start() }
            ScaleSetting()
        }
        .listRowBackground(Color.card)
        Section("About") {
            LabeledContent("Version", value: info("CFBundleShortVersionString"))
            LabeledContent("Build", value: info("CFBundleVersion"))
            LabeledContent("ID", value: info("CFBundleIdentifier"))
        }
        .listRowBackground(Color.card)
    }
}

extension View {
    /// Settings rows stay close enough to their values to read across.
    func readableWidth() -> some View {
        frame(maxWidth: 680).frame(maxWidth: .infinity).background(Color.page)
    }
}

struct DeviceSettings: View {
    @State var computer: Computer
    let open: (URL) -> Void

    var body: some View {
        List {
            PrefsSection(title: isPad ? "On this iPad" : "On this phone", prefs: Binding(get: { computer.prefs ?? [:] }, set: { prefs in
                computer.prefs = prefs
                var list = SavedComputers.load()
                if let index = list.firstIndex(where: { $0.id == computer.id }) {
                    list[index].prefs = prefs
                    SavedComputers.save(list)
                }
            }))
            Section("On \(computer.name)") {
                Button { open(computer.page("/settings/")) } label: { Label("Host settings", image: "settings") }
                Button { open(computer.page("/agents/")) } label: { Label("AI agents", image: "bot") }
            }
            .listRowBackground(Color.card)
        }
        .scrollContentBackground(.hidden)
        .background(Color.page)
        .navigationTitle(computer.name)
    }
}

struct PrefsSection: View {
    let title: LocalizedStringKey
    @Binding var prefs: [String: String]

    var body: some View {
        Section(title) {
            choice("Control", "touch", [("Mouse", "mouse"), ("Touch", "direct")])
            choice("Stream", "dataSaver", [("Maxxing", "false"), ("Data Saver", "true")])
            choice("Vietnamese typing", "phoneIme", [(isPad ? "This iPad's Telex/VNI" : "This phone's Telex/VNI", "on")])
            choice("Optimize for", "preset", [("Games", "game"), ("Desktop work", "desktop")])
            choice("Bitrate", "bitrate", ["5", "10", "20", "30", "50"].map { (LocalizedStringKey("\($0) Mbps"), $0) })
            choice("Frame rate", "fpsCap", ["30", "60", "90", "120"].map { (LocalizedStringKey($0), $0) })
            choice("Resolution", "maxHeight", ["720", "1080", "1440"].map { (LocalizedStringKey("\($0)p"), $0) })
            choice("Sound", "audio", [("On", "true"), ("Off", "false")])
            choice("Stats HUD", "hud", [("On", "true"), ("Off", "false")])
        }
        .listRowBackground(Color.card)
    }

    private func choice(_ title: LocalizedStringKey, _ key: String, _ options: [(LocalizedStringKey, String)]) -> some View {
        Picker(title, selection: Binding(get: { prefs[key] ?? "" }, set: { prefs[key] = $0.isEmpty ? nil : $0 })) {
            Text("Default").tag("")
            ForEach(options, id: \.1) { Text($0.0).tag($0.1) }
        }
    }
}

struct Home: View {
    @ObservedObject var ai: AIWatch
    @ObservedObject private var asks = AskWatch.shared
    @Binding var problem: String?
    @Environment(\.horizontalSizeClass) private var width
    /// The minimized sessions.
    let connected: [URL]
    let close: (URL) -> Void
    let open: (URL) -> Void

    @State private var text = ""
    @State private var computers = SavedComputers.load()
    @State private var favoritesOnly = false
    @State private var online: Set<String> = []
    @State private var renaming: Computer?
    @State private var newName = ""

    /// A computer with a waiting AI shows also when the filter would hide it.
    private var order: [String] { ai.requests.values.map(\.id).sorted() + asks.asks.values.joined().map(\.id).sorted() }
    private var shown: [Computer] { favoritesOnly ? computers.filter { $0.favorite || ai.requests[$0.id] != nil || !(asks.asks[$0.id] ?? []).isEmpty } : computers }
    private var wide: Bool { isPad && width == .regular }
    private func session(_ computer: Computer) -> URL? { connected.first { Address.sameOrigin($0, computer.address) } }

    var body: some View {
        NavigationStack {
            Group { if wide { grid } else { list } }
            .scrollContentBackground(.hidden)
            .background(Color.page)
            .navigationTitle("TailRemote")
            .toolbar {
                ToolbarItem(placement: .topBarLeading) {
                    Menu {
                        Section("AI agents") {
                            ForEach(computers) { computer in
                                Button { open(computer.page("/agents/")) } label: { Label(computer.name, image: "bot") }
                            }
                            if computers.isEmpty { Text("Connect to a computer first") }
                        }
                    } label: { Image("menu").frame(width: 44, height: 44) }
                    .accessibilityLabel("Menu")
                }
            }
            .refreshable { await check() }
            // The settings tab may have changed a computer.
            .onAppear { computers = SavedComputers.load() }
            .task { await check() }
            .alert("Rename", isPresented: Binding(get: { renaming != nil }, set: { if !$0 { renaming = nil } })) {
                TextField("Name", text: $newName)
                Button("Cancel", role: .cancel) {}
                Button("Save") {
                    let name = newName.trimmingCharacters(in: .whitespaces)
                    if let renaming, !name.isEmpty { change(renaming) { $0.name = name } }
                }
            }
        }
    }

    private var list: some View {
        List {
            Section {
                addressRow
                    .listRowInsets(EdgeInsets(top: 6, leading: 16, bottom: 6, trailing: 6))
                    .listRowBackground(Color.card)
            } footer: {
                if let problem { Text(problem).foregroundStyle(.red) }
            }
            Section {
                ForEach(shown) { computer in entry(computer) }
                    .listRowBackground(Color.card)
                    .listRowSeparatorTint(Color.line)
                if shown.isEmpty { empty.listRowBackground(Color.card) }
            } header: {
                filter
                    .textCase(nil)
                    .padding(.bottom, 8)
            }
        }
    }

    /// iPad: as many columns of computers as fit.
    private var grid: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 16) {
                VStack(alignment: .leading, spacing: 6) {
                    addressRow
                        .padding(EdgeInsets(top: 6, leading: 16, bottom: 6, trailing: 6))
                        .background(Color.card, in: RoundedRectangle(cornerRadius: 12))
                    if let problem { Text(problem).font(.footnote).foregroundStyle(.red).padding(.horizontal, 16) }
                }
                .frame(maxWidth: 560)
                filter.frame(maxWidth: 320)
                if shown.isEmpty { empty }
                LazyVGrid(columns: [GridItem(.adaptive(minimum: 300), spacing: 12, alignment: .top)], alignment: .leading, spacing: 12) {
                    ForEach(shown) { computer in
                        entry(computer)
                            .padding(EdgeInsets(top: 12, leading: 16, bottom: 12, trailing: 8))
                            .background(Color.card, in: RoundedRectangle(cornerRadius: 12))
                            .overlay(RoundedRectangle(cornerRadius: 12).strokeBorder(Color.line))
                    }
                }
            }
            .frame(maxWidth: 1100, alignment: .leading)
            .padding(20)
            .frame(maxWidth: .infinity)
        }
    }

    private var addressRow: some View {
        HStack {
            TextField("Computer address", text: $text)
                .keyboardType(.URL)
                .textInputAutocapitalization(.never)
                .autocorrectionDisabled()
                .submitLabel(.go)
                .onSubmit(connect)
            if !text.isEmpty {
                Button { text = "" } label: { Image("x").foregroundStyle(.secondary).frame(width: 40, height: 44) }
                    .accessibilityLabel("Clear")
            }
            Button(action: connect) {
                Image("arrow-right").foregroundStyle(Color.page).frame(width: 44, height: 44)
                    .background(Color.ink, in: RoundedRectangle(cornerRadius: 10))
            }
                .accessibilityLabel("Connect")
        }
        .buttonStyle(.borderless)
    }

    private var filter: some View {
        Picker("Show", selection: $favoritesOnly) {
            Text("Recent").tag(false)
            Text("Favorites").tag(true)
        }
        .pickerStyle(.segmented)
    }

    private var empty: some View {
        Text(favoritesOnly ? "No favorites yet" : "Computers you connect to appear here.")
            .foregroundStyle(.secondary)
    }

    /// A computer, with what its AI waits for under it.
    private func entry(_ computer: Computer) -> some View {
        VStack(spacing: 8) {
            card(computer)
            if let request = ai.requests[computer.id] {
                AIRequestView(request: request, order: order) { allow in Task { await ai.answer(computer, request, allow: allow) } }
            }
            ForEach(asks.asks[computer.id] ?? []) { ask in
                AskView(ask: ask, order: order) { body in
                    Task {
                        problem = await asks.answer(computer, ask.id, body)
                    }
                }
            }
        }
    }

    private func card(_ computer: Computer) -> some View {
        HStack(spacing: 12) {
            Button { connect(to: computer.address) } label: {
                HStack(spacing: 12) {
                    Image("monitor").foregroundStyle(.secondary)
                    VStack(alignment: .leading) {
                        HStack(spacing: 6) {
                            Text(computer.name).fontWeight(.medium).lineLimit(1)
                            if computer.favorite {
                                Image("star").resizable().frame(width: 14, height: 14).foregroundStyle(.secondary).accessibilityLabel("Favorite")
                            }
                        }
                        Text(computer.place).font(.subheadline).foregroundStyle(.secondary).lineLimit(1)
                    }
                    Spacer(minLength: 0)
                    Text(session(computer) != nil ? "Connected" : online.contains(computer.id) ? "Online" : "Offline")
                        .font(.subheadline)
                        .foregroundStyle(session(computer) != nil || online.contains(computer.id) ? .primary : .secondary)
                }
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            Menu { actions(computer) } label: { Image("ellipsis-vertical").frame(width: 40, height: 44) }
                .accessibilityLabel("More")
        }
        .contextMenu { actions(computer) }
    }

    @ViewBuilder private func actions(_ computer: Computer) -> some View {
        Button { connect(to: computer.address) } label: { Label(session(computer) == nil ? "Connect" : "Open", image: "play") }
        if let address = session(computer) {
            Button { close(address) } label: { Label("Disconnect", image: "x") }
        }
        Button {
            newName = computer.name
            renaming = computer
        } label: { Label("Rename", image: "pencil") }
        Button { change(computer) { $0.favorite.toggle() } } label: {
            Label(computer.favorite ? "Remove from favorites" : "Add to favorites", image: computer.favorite ? "star-off" : "star")
        }
        Button(role: .destructive) {
            if let address = session(computer) { close(address) }
            computers.removeAll { $0.id == computer.id }
            SavedComputers.save(computers)
        } label: { Label("Delete", image: "trash") }
    }

    private func change(_ computer: Computer, _ edit: (inout Computer) -> Void) {
        guard let index = computers.firstIndex(of: computer) else { return }
        edit(&computers[index])
        SavedComputers.save(computers)
    }

    private func connect() {
        guard let url = Address.parse(text) else {
            problem = "Enter an http or https address."
            return
        }
        text = ""
        connect(to: url)
    }

    private func connect(to address: URL) {
        problem = nil
        computers.use(address)
        SavedComputers.save(computers)
        open(address)
    }

    /// Any answer counts as online, also "login needed". The token stays out of the request.
    private func check() async {
        await withTaskGroup(of: (String, Bool).self) { group in
            for computer in computers {
                var parts = URLComponents(url: computer.address, resolvingAgainstBaseURL: false)
                parts?.path = "/"
                parts?.query = nil
                parts?.fragment = nil
                guard let url = parts?.url else { continue }
                let request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 5)
                group.addTask { (computer.id, (try? await URLSession.shared.data(for: request)) != nil) }
            }
            for await (id, up) in group {
                if up { online.insert(id) } else { online.remove(id) }
            }
        }
    }
}
