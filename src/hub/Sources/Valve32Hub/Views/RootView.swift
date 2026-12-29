import SwiftUI
import Valve32Kit

struct RootView: View {
    @Environment(HubModel.self) private var model

    var body: some View {
        @Bindable var model = model
        NavigationSplitView {
            Sidebar().navigationSplitViewColumnWidth(min: 240, ideal: 280, max: 360)
        } detail: {
            if let game = model.selected {
                GameView(game: game).id(game.id)
            } else {
                ContentUnavailableView("Choose a game", systemImage: "gamecontroller")
            }
        }
        .navigationTitle("Valve32")
        .toolbar(removing: .title)
        .task { await model.watch() }
        .alert("Valve32", isPresented: Binding { model.message != nil } set: { if !$0 { model.message = nil } }) {
            Button("OK") {}
        } message: { Text(model.message ?? "") }
        .alert(VACNotice.title, isPresented: Binding { model.noticeGame != nil } set: { if !$0 { model.noticeGame = nil } }, presenting: model.noticeGame) { _ in
            Button("Play") { model.acceptNotice() }
            Button("Cancel", role: .cancel) {}
        } message: { _ in Text(VACNotice.text) }
        .alert("Uninstall \(model.gameToUninstall?.name ?? "")?", isPresented: Binding { model.gameToUninstall != nil } set: { if !$0 { model.gameToUninstall = nil } }, presenting: model.gameToUninstall) { game in
            Button("Uninstall", role: .destructive) { model.uninstall(game) }
            Button("Cancel", role: .cancel) {}
        } message: { _ in Text("Steam removes its files at once. Files it did not make, such as your settings and downloaded maps, can stay in the folder.") }
    }
}

enum VACNotice {
    static let title = "Play on VAC servers at your own risk"
    static let text = """
        Valve32 changes the running game in memory to make it work and to make it faster. It does not hide this from \
        anti-cheat. Valve Anti-Cheat may still treat it as tampering, and a VAC ban is permanent. \
        Nobody has shown that it is safe.
        """
}

private struct Sidebar: View {
    @Environment(HubModel.self) private var model
    @State private var search = ""

    private enum Section: String, CaseIterable {
        case installed = "Installed", available = "Available"
    }

    private func games(in section: Section) -> [Game] {
        model.games.filter { game in
            let isAvailable = (model.states[game.id] ?? .notInstalled) == .notInstalled
            return isAvailable == (section == .available) && (search.isEmpty || game.name.localizedStandardContains(search))
        }
    }

    var body: some View {
        @Bindable var model = model
        List(selection: $model.selection) {
            ForEach(Section.allCases, id: \.self) { section in
                let games = games(in: section)
                if !games.isEmpty {
                    SwiftUI.Section(section.rawValue) { ForEach(games) { GameRow(game: $0).tag($0.id) } }
                }
            }
        }
        .searchable(text: $search, placement: .sidebar, prompt: "Find a game")
        .safeAreaInset(edge: .bottom, spacing: 0) {
            VStack(spacing: 0) {
                Divider()
                if let update = model.update {
                    HStack {
                        Label("Valve32 \(update.version.description) is out", systemImage: "arrow.down.circle.fill")
                        Spacer()
                        Link("Get It", destination: update.page)
                    }
                    .padding(.horizontal, 14).padding(.vertical, 9)
                    Divider()
                }
                SteamRow()
            }
            .font(.callout)
            .background(.bar)
        }
    }
}

private struct GameRow: View {
    @Environment(HubModel.self) private var model
    let game: Game

    var body: some View {
        HStack(spacing: 10) {
            Picture(kind: .capsule, appID: game.appID) { Color.secondary.opacity(0.25) }
                .frame(width: 34, height: 34)
                .clipShape(.rect(cornerRadius: 7))
                .accessibilityHidden(true)
            VStack(alignment: .leading, spacing: 1) {
                Text(game.name).lineLimit(1)
                Text(model.statusText(of: game)).font(.caption).foregroundStyle(.secondary).lineLimit(1)
            }
        }
        .padding(.vertical, 2)
        .help(game.name)
        .accessibilityElement(children: .combine)
    }
}

private struct SteamRow: View {
    @Environment(HubModel.self) private var model

    var body: some View {
        HStack(spacing: 8) {
            Circle().fill(color).frame(width: 9, height: 9).accessibilityHidden(true)
            Text(text)
            Spacer()
            switch model.steamStatus {
            case .notInstalled: Button("Get Steam") { model.openSteamWebsite() }
            case .notRunning: Button("Start") { model.startSteam() }.accessibilityLabel("Start Steam")
            case .signingIn, .ready: EmptyView()
            }
        }
        .controlSize(.small)
        .padding(.horizontal, 14)
        .frame(height: 38)
    }

    private var color: Color {
        switch model.steamStatus {
        case .ready: .green
        case .signingIn: .orange
        case .notRunning, .notInstalled: .red
        }
    }
    private var text: String {
        switch model.steamStatus {
        case .ready: "Steam is running"
        case .signingIn: "Steam: not signed in"
        case .notRunning: "Steam is not running"
        case .notInstalled: "Steam is not installed"
        }
    }
}

/// A picture that fills its frame, with something else until it is there.
struct Picture<Placeholder: View>: View {
    let kind: Artwork.Kind
    let appID: Int
    var fits = false
    @ViewBuilder let placeholder: Placeholder
    @State private var image: NSImage?

    var body: some View {
        Group {
            if let image {
                if fits {
                    Image(nsImage: image).resizable().scaledToFit()
                } else {
                    Color.clear.overlay { Image(nsImage: image).resizable().scaledToFill() }.clipped()
                }
            } else {
                placeholder
            }
        }
        .task(id: appID) { image = await Artwork.shared.image(kind, of: appID) }
    }
}

extension HubModel {
    func statusText(of game: Game) -> String {
        switch activities[game.id] {
        case .running: return "Playing"
        case .waitingForSteam: return "Waiting for Steam…"
        case .askingSteam: return "Asking Steam for the game…"
        case .settingUp(.downloading(let number, let count, let part)):
            let label = game.engine == .goldsrc ? "Downloading server check files" : "Downloading older files"
            return "\(label)\(count > 1 ? " (\(number) of \(count))" : ""), \(part.formatted(.percent.precision(.fractionLength(0))))"
        case .settingUp(.installing): return "Putting the files in place…"
        case .settingUp(nil): return game.engine == .goldsrc ? "Asking Steam for the server check files…" : "Asking Steam for the older files…"
        case nil: break
        }
        func percent(_ part: Double?) -> String { part.map { ", \($0.formatted(.percent.precision(.fractionLength(0))))" } ?? "" }
        return switch states[game.id] ?? .notInstalled {
        case .notInstalled: "Not installed"
        case .downloading(let part): "Steam is downloading it\(percent(part))"
        case .paused(let part): "Download paused in Steam\(percent(part))"
        case .needsSetup: "Needs older files"
        case .ready: "Ready to play"
        }
    }

    /// The part done of a download, or nil when there is none or its size is unknown.
    func progress(of game: Game) -> Double? {
        if case .settingUp(.downloading(_, _, let part)) = activities[game.id] { return part }
        switch states[game.id] {
        case .downloading(let part), .paused(let part): return part
        default: return nil
        }
    }

    func isBusy(_ game: Game) -> Bool {
        switch activities[game.id] {
        case .settingUp, .waitingForSteam, .askingSteam: return true
        case .running: return false
        case nil: break
        }
        if case .downloading = states[game.id] { return true }
        return false
    }
}
