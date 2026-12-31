import QuickLook
import SwiftUI

/// The folders of the computer. A tap shows a file, and from there it can be shared or saved.
struct RemoteFiles: View {
    let remote: Remote
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            Folder(remote: remote, path: "")
                .navigationDestination(for: String.self) { Folder(remote: remote, path: $0) }
                .toolbar { ToolbarItem(placement: .confirmationAction) { Button("Done") { dismiss() } } }
        }
        .preferredColorScheme(.dark)
    }
}

private struct Folder: View {
    struct Entry: Hashable {
        let name: String, folder: Bool, size: Int64
    }

    let remote: Remote
    /// Empty for the home folder.
    let path: String
    @State private var place = ""
    @State private var entries: [Entry]?
    @State private var problem: String?
    @State private var search = ""
    @State private var loading: (name: String, task: Task<Void, Never>)?
    @State private var open: URL?
    /// A file that did not load. The list stays.
    @State private var failed: String?

    var body: some View {
        List {
            // Only the first screen has no way back up.
            if path.isEmpty, let above = Self.above(place) {
                NavigationLink(value: above) { Label("Folder above", systemImage: "arrow.turn.left.up") }
            }
            ForEach((entries ?? []).filter { search.isEmpty || $0.name.localizedCaseInsensitiveContains(search) }, id: \.self) { entry in
                if entry.folder {
                    NavigationLink(value: full(entry.name)) { Label(entry.name, systemImage: "folder") }
                } else {
                    Button { tap(entry) } label: {
                        HStack {
                            Label(entry.name, systemImage: "doc")
                            Spacer()
                            if loading?.name == entry.name { ProgressView() } else {
                                Text(ByteCountFormatter.string(fromByteCount: entry.size, countStyle: .file)).font(.footnote).foregroundStyle(.secondary)
                            }
                        }
                    }
                    .foregroundStyle(.primary)
                }
            }
        }
        .overlay {
            if let problem { Text(problem).foregroundStyle(.secondary).multilineTextAlignment(.center).padding() }
            else if entries == nil { ProgressView() }
            else if entries?.isEmpty == true { Text("This folder is empty.").foregroundStyle(.secondary) }
        }
        .searchable(text: $search)
        .navigationTitle(Text(verbatim: (place as NSString).lastPathComponent))
        .navigationBarTitleDisplayMode(.inline)
        .quickLookPreview($open)
        .refreshable { await load() }
        .task { if entries == nil { await load() } }
        .onDisappear { loading?.task.cancel(); loading = nil }
        .alert(Text(verbatim: failed ?? ""), isPresented: Binding(get: { failed != nil }, set: { if !$0 { failed = nil } })) { Button("OK") {} }
    }

    private func full(_ name: String) -> String { place.hasSuffix("/") ? place + name : place + "/" + name }

    private static func above(_ place: String) -> String? {
        let above = (place as NSString).deletingLastPathComponent
        return above.isEmpty || above == place ? nil : above.hasSuffix(":") ? above + "/" : above
    }

    private func load() async {
        let reply = await remote.request("GET", "/api/files/list?path=" + Remote.escaped(path))
        guard reply.status == 200 else {
            problem = reply.error.isEmpty ? words("That did not work.") : reply.error
            return
        }
        problem = nil
        place = reply.json["path"] as? String ?? path
        entries = (reply.json["entries"] as? [[String: Any]] ?? []).compactMap {
            guard let name = $0["name"] as? String, !name.hasPrefix(".") else { return nil }
            return Entry(name: name, folder: $0["dir"] as? Bool == true, size: ($0["size"] as? NSNumber)?.int64Value ?? 0)
        }
        .sorted { $0.folder != $1.folder ? $0.folder : $0.name.localizedStandardCompare($1.name) == .orderedAscending }
    }

    /// A second tap ends the loading.
    private func tap(_ entry: Entry) {
        let same = loading?.name == entry.name
        loading?.task.cancel()
        loading = nil
        if same { return }
        loading = (entry.name, Task {
            let (file, error) = await remote.download("/api/files/get?path=" + Remote.escaped(full(entry.name)), entry.name)
            if Task.isCancelled { return }
            loading = nil
            if let file { open = file } else { failed = error }
        })
    }
}
