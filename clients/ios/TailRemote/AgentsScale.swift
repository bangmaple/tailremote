import SwiftUI

/// Shows its content larger or smaller as a whole. At another size it stays inside the safe area:
/// UIKit hands insets down unscaled, so bars would otherwise sit too high or too low.
struct Scaled<Content: View>: View {
    let scale: CGFloat
    @ViewBuilder let content: Content
    @Environment(\.displayScale) private var fine

    var body: some View {
        GeometryReader { place in
            content
                .environment(\.displayScale, fine * max(1, scale))
                .frame(width: place.size.width / scale, height: place.size.height / scale)
                .scaleEffect(scale, anchor: .topLeading)
        }
        .ignoresSafeArea(edges: scale == 1 ? .all : [])
    }
}

/// Itself always at normal size, so that every choice can be taken back.
struct ScaleSetting: View {
    static let range = 0.1...3.0
    @AppStorage("agentScale") private var scale = 1.0

    var body: some View {
        VStack(spacing: 4) {
            HStack {
                Text(words("Size of the agents screen"))
                Spacer()
                Button("\(Int((scale * 100).rounded()))%") { scale = 1 }.monospacedDigit().buttonStyle(.bordered).controlSize(.small)
                    .accessibilityHint(words("Back to normal size"))
            }
            HStack(spacing: 12) {
                step(-0.05, "textformat.size.smaller", "Smaller")
                Slider(value: $scale, in: Self.range, step: 0.05).accessibilityLabel(words("Size of the agents screen"))
                step(0.05, "textformat.size.larger", "Larger")
            }
        }
    }

    private func step(_ by: Double, _ icon: String, _ label: String) -> some View {
        Button { scale = min(max(((scale + by) * 20).rounded() / 20, Self.range.lowerBound), Self.range.upperBound) } label: { Image(systemName: icon).frame(width: 32, height: 32) }
            .buttonStyle(.borderless).accessibilityLabel(words(label))
    }
}
