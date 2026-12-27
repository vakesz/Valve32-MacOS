import SwiftUI
import Valve32Kit

/// The end of a game's log, which grows while the game runs.
struct LogView: View {
    @Environment(HubModel.self) private var model
    let gameID: String?
    @State private var text = ""

    private var file: URL? {
        guard let game = model.games.first(where: { $0.id == gameID }) else { return nil }
        return model.paths?.log(of: game)
    }

    var body: some View {
        ScrollView([.vertical, .horizontal]) {
            Text(text.isEmpty ? "Nothing yet. The log begins when the game starts." : text)
                .font(.caption.monospaced())
                .textSelection(.enabled)
                .fixedSize()
                .padding(12)
        }
        .defaultScrollAnchor(.bottomLeading)
        .navigationTitle("Log of \(model.games.first { $0.id == gameID }?.name ?? "the game")")
        .toolbar {
            Button("Show in Finder", systemImage: "folder") { file.map { NSWorkspace.shared.activateFileViewerSelecting([$0]) } }
                .disabled(text.isEmpty)
        }
        .task {
            while !Task.isCancelled {
                if let file {
                    let end = await Task.detached { Steam.tail(of: file, bytes: 60_000) }.value ?? ""
                    if end != text { text = end }
                }
                try? await Task.sleep(for: .seconds(1))
            }
        }
    }
}
