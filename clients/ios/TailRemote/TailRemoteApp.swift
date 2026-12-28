import SwiftUI

@main
struct TailRemoteApp: App {
    var body: some Scene {
        WindowGroup { ContentView() }
    }
}

struct ContentView: View {
    @State private var text = ""
    @State private var target: URL?
    @State private var problem: String?
    @State private var leaving = false

    var body: some View {
        if let target {
            Viewer(address: target) { message in
                problem = message
                self.target = nil
            }
            .ignoresSafeArea(.container)
            .overlay(alignment: .topLeading) {
                Button { leaving = true } label: {
                    Image(systemName: "xmark").padding(10).background(.thinMaterial, in: Circle())
                }
                .accessibilityLabel("Disconnect")
                .opacity(0.5)
                .padding(8)
            }
            .confirmationDialog("Disconnect from this computer?", isPresented: $leaving, titleVisibility: .visible) {
                Button("Disconnect", role: .destructive) { self.target = nil }
            }
            .persistentSystemOverlays(.hidden)
            .onAppear { UIApplication.shared.isIdleTimerDisabled = true }
            .onDisappear { UIApplication.shared.isIdleTimerDisabled = false }
        } else {
            Form {
                Section("Computer address") {
                    TextField("https://my-computer.example.ts.net", text: $text)
                        .keyboardType(.URL)
                        .textInputAutocapitalization(.never)
                        .autocorrectionDisabled()
                        .onSubmit(connect)
                    Button("Connect", action: connect)
                }
                if let problem { Text(problem).foregroundStyle(.red) }
            }
            .onAppear { text = SavedAddress.load() }
        }
    }

    private func connect() {
        guard let url = Address.parse(text) else {
            problem = "Enter an http or https address."
            return
        }
        problem = nil
        SavedAddress.save(url.absoluteString)
        target = url
    }
}
