import LinkPresentation
import QuickLook
import QuickLookThumbnailing
import SwiftUI

/// The files and web pages a message names, shown below it.
struct Previews: View {
    let chat: AgentChat
    let row: ChatRow
    /// Files sent along with an own message. They show even when they cannot be loaded.
    var sent: [String] = []

    @State private var open: URL?

    var body: some View {
        let text = row.message.text ?? ""
        let files = sent + AgentRules.files(text, in: chat.session?.cwd ?? "").filter { !sent.contains($0) }.prefix(8)
        let links = AgentRules.links(text).prefix(3)
        if !files.isEmpty || !links.isEmpty {
            VStack(alignment: row.message.role == "user" ? .trailing : .leading, spacing: 8) {
                if files.count == 1 { card(files[0], 240) } else if !files.isEmpty {
                    ScrollView(.horizontal, showsIndicators: false) {
                        HStack(alignment: .top, spacing: 8) { ForEach(files, id: \.self) { card($0, 160) } }
                    }
                }
                ForEach(links, id: \.self) { LinkCard(address: $0) }
            }
            .quickLookPreview($open)
        }
    }

    private func card(_ path: String, _ height: CGFloat) -> some View {
        FileCard(host: chat.list.host, path: path, key: row.id, stays: sent.contains(path), height: height, open: $open)
    }
}

private struct FileCard: View {
    let host: AgentsHost
    let path: String
    let key: String
    let stays: Bool
    let height: CGFloat
    @Binding var open: URL?

    @State private var file: PreviewFile?
    @State private var near = false

    private var name: String { (path as NSString).lastPathComponent }
    private var isImage: Bool { AgentRules.isImage(path) }

    var body: some View {
        if file != .missing || stays {
            Button(action: tap) { content }
                .buttonStyle(.plain)
                .accessibilityLabel(name)
                .whenNear(within: 600) { if $0 { near = true } }
                .task(id: near) { if near, file == nil { file = await PreviewFiles.shared.load(host, path, key) } }
        }
    }

    @ViewBuilder private var content: some View {
        if isImage, case .ready(_, let picture?) = file {
            Image(uiImage: picture).resizable().scaledToFit().frame(maxHeight: height)
                .clipShape(RoundedRectangle(cornerRadius: 14))
        } else {
            VStack(alignment: .leading, spacing: 0) {
                switch file {
                case nil: ProgressView().frame(maxWidth: .infinity, maxHeight: .infinity)
                case .ready(_, let picture?):
                    Color.clear.overlay(alignment: .top) { Image(uiImage: picture).resizable().scaledToFill() }.clipped()
                default: Image(systemName: isImage ? "photo" : "doc.text").font(.title).foregroundStyle(.secondary).frame(maxWidth: .infinity, maxHeight: .infinity)
                }
                VStack(alignment: .leading, spacing: 2) {
                    Text(name).font(.footnote).lineLimit(1).truncationMode(.middle)
                    if file == .later { Text(words("Tap to load")).font(.caption).foregroundStyle(.secondary) }
                }
                .padding(10).frame(maxWidth: .infinity, alignment: .leading).background(Color.agentRaised)
            }
            .frame(width: height * 0.85, height: height)
            .background(Color.agentSurface)
            .clipShape(RoundedRectangle(cornerRadius: 14))
        }
    }

    private func tap() {
        if case .ready(let url, _) = file { open = url; return }
        guard file == .later else { return }
        file = nil
        Task {
            file = await PreviewFiles.shared.load(host, path, key, any: true)
            if case .ready(let url, _) = file { open = url }
        }
    }
}

enum PreviewFile: Equatable {
    case ready(URL, UIImage?)
    /// Too large to load unasked, or the connection failed.
    case later
    case missing
}

/// Copies of the shown files, for as long as the app runs.
@MainActor
final class PreviewFiles {
    static let shared = PreviewFiles()
    private static let limit: Int64 = 25_000_000

    private let folder = FileManager.default.temporaryDirectory.appendingPathComponent("previews", isDirectory: true)
    private var kept: [(key: String, file: PreviewFile, folder: URL)] = []

    private init() { try? FileManager.default.removeItem(at: folder) }

    /// The key names the message: a later one that names the same file shows it as it is then.
    func load(_ host: AgentsHost, _ path: String, _ key: String, any: Bool = false) async -> PreviewFile {
        let key = "\(host.computer.id) \(key) \(path)"
        if let known = kept.first(where: { $0.key == key }) { return known.file }
        do {
            guard let data = try await host.file(path, limit: any ? .max : Self.limit) else { return .later }
            let place = folder.appendingPathComponent(UUID().uuidString, isDirectory: true)
            let url = place.appendingPathComponent((path as NSString).lastPathComponent)
            try await Task.detached {
                try FileManager.default.createDirectory(at: place, withIntermediateDirectories: true)
                try data.write(to: url)
            }.value
            let file = PreviewFile.ready(url, await Self.picture(url))
            kept.append((key, file, place))
            if kept.count > 60 { try? FileManager.default.removeItem(at: kept.removeFirst().folder) }
            return file
        } catch let problem as HostProblem where problem.status == 404 || problem.status == 403 {
            return .missing
        } catch { return .later }
    }

    private nonisolated static func picture(_ url: URL) async -> UIImage? {
        if AgentRules.isImage(url.path) {
            let options = [kCGImageSourceCreateThumbnailFromImageAlways: true, kCGImageSourceCreateThumbnailWithTransform: true, kCGImageSourceThumbnailMaxPixelSize: 1000] as [CFString: Any]
            guard let source = CGImageSourceCreateWithURL(url as CFURL, nil),
                  let image = CGImageSourceCreateThumbnailAtIndex(source, 0, options as CFDictionary) else { return nil }
            return UIImage(cgImage: image)
        }
        let request = QLThumbnailGenerator.Request(fileAt: url, size: CGSize(width: 240, height: 320), scale: 3, representationTypes: .thumbnail)
        return try? await QLThumbnailGenerator.shared.generateBestRepresentation(for: request).uiImage
    }
}

private struct LinkCard: View {
    let address: URL
    @State private var page: LinkPages.Page?
    @State private var failed = false
    @State private var near = false

    var body: some View {
        if !failed {
            Link(destination: address) {
                HStack(spacing: 12) {
                    Group {
                        if let picture = page?.picture { Image(uiImage: picture).resizable().scaledToFill() }
                        else { Image(systemName: "globe").font(.title3).foregroundStyle(.secondary) }
                    }
                    .frame(width: 64, height: 64).background(Color.agentRaised).clipped()
                    VStack(alignment: .leading, spacing: 2) {
                        Text(page?.title ?? address.absoluteString).font(.subheadline).lineLimit(2).multilineTextAlignment(.leading)
                        Text(address.host ?? "").font(.caption).foregroundStyle(.secondary).lineLimit(1)
                    }
                    .foregroundStyle(Color.ink)
                    Spacer(minLength: 8)
                }
                .background(Color.agentSurface, in: RoundedRectangle(cornerRadius: 14))
                .clipShape(RoundedRectangle(cornerRadius: 14))
            }
            .frame(maxWidth: 420)
            .whenNear(within: 600) { if $0 { near = true } }
            .task(id: near) {
                guard near, page == nil else { return }
                page = await LinkPages.load(address)
                failed = page == nil && !Task.isCancelled
            }
        }
    }
}

@MainActor
private enum LinkPages {
    struct Page { let title: String, picture: UIImage? }
    private static var known: [URL: Page] = [:]

    static func load(_ address: URL) async -> Page? {
        if let page = known[address] { return page }
        let provider = LPMetadataProvider()
        provider.timeout = 10
        guard let found = try? await provider.startFetchingMetadata(for: address), let title = found.title else { return nil }
        let source = found.imageProvider ?? found.iconProvider
        let picture: UIImage? = await withCheckedContinuation { done in
            guard let source, source.canLoadObject(ofClass: UIImage.self) else { return done.resume(returning: nil) }
            source.loadObject(ofClass: UIImage.self) { image, _ in
                let image = image as? UIImage
                done.resume(returning: image.flatMap { $0.preparingThumbnail(of: CGSize(width: 240, height: 240 * $0.size.height / max(1, $0.size.width))) })
            }
        }
        let page = Page(title: title, picture: picture)
        if known.count > 100 { known.removeAll() }
        known[address] = page
        return page
    }
}
