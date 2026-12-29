import SwiftUI
import Valve32Kit

struct GameView: View {
    @Environment(HubModel.self) private var model
    @Environment(\.openWindow) private var openWindow
    let game: Game

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 0) {
                Header(game: game)
                VStack(alignment: .leading, spacing: 22) {
                    ActionBar(game: game)
                    Notices(game: game)
                    Card("Options") { Options(game: game) }
                    Card("About") { About(game: game) }
                }
                .frame(maxWidth: 760, alignment: .leading)
                .padding(.horizontal, 28)
                .padding(.vertical, 22)
            }
        }
    }
}

private struct Header: View {
    @Environment(HubModel.self) private var model
    let game: Game

    var body: some View {
        Picture(kind: .hero, appID: game.appID) {
            Picture(kind: .capsule, appID: game.appID) { LinearGradient(colors: [.gray.opacity(0.5), .black], startPoint: .top, endPoint: .bottom) }
                .blur(radius: 24, opaque: true)
        }
        .frame(height: 230)
        .overlay(LinearGradient(colors: [.clear, .black.opacity(0.65)], startPoint: .center, endPoint: .bottom))
        .overlay(alignment: .bottomLeading) {
            VStack(alignment: .leading, spacing: 4) {
                Picture(kind: .logo, appID: game.appID, fits: true) { Color.clear }
                    .frame(maxWidth: 300, maxHeight: 84, alignment: .bottomLeading)
                    .shadow(radius: 8)
                    .accessibilityHidden(true)
                Text(game.name).font(.title2.bold()).foregroundStyle(.white).shadow(radius: 4)
                    .accessibilityAddTraits(.isHeader)
            }
            .padding(.horizontal, 28)
            .padding(.bottom, 16)
        }
        .clipped()
    }
}

private struct ActionBar: View {
    @Environment(HubModel.self) private var model
    @Environment(\.openWindow) private var openWindow
    @State private var asksToQuit = false
    let game: Game

    var body: some View {
        HStack(spacing: 12) {
            primary.controlSize(.extraLarge)
            Menu {
                GameMenu(game: game, openLog: { openWindow(id: "log", value: $0) })
            } label: { Image(systemName: "ellipsis") }
                .menuIndicator(.hidden)
                .controlSize(.extraLarge)
                .fixedSize()
                .accessibilityLabel("More")
            VStack(alignment: .leading, spacing: 4) {
                Text(model.statusText(of: game)).foregroundStyle(.secondary)
                if let part = model.progress(of: game) {
                    ProgressView(value: part).frame(maxWidth: 260)
                } else if model.isBusy(game) {
                    ProgressView().progressViewStyle(.linear).frame(maxWidth: 260)
                }
            }
            Spacer(minLength: 0)
        }
        .confirmationDialog("Force \(game.name) to quit?", isPresented: $asksToQuit) {
            Button("Force Quit", role: .destructive) { model.forceQuit(game) }
        } message: { Text("What was not saved is lost. Quit from the game's own menu if it still answers.") }
    }

    @ViewBuilder private var primary: some View {
        switch model.activities[game.id] {
        case .running:
            Button("Force Quit…") { asksToQuit = true }
        case .waitingForSteam:
            Button("Cancel") { model.cancel(game) }
        case .askingSteam:
            Button("Install") {}.disabled(true)
        case .settingUp:
            Button("Stop Waiting") { model.cancel(game) }
                .help("Steam goes on with its download. Set the game up again later to use it.")
        case nil:
            switch model.states[game.id] ?? .notInstalled {
            case .notInstalled:
                Button { model.install(game) } label: { Label("Install", systemImage: "arrow.down.to.line") }
                    .buttonStyle(.borderedProminent)
                    .disabled(model.steamStatus == .notInstalled)
            case .downloading, .paused:
                Button("Show in Steam") { model.showDownloads() }
            case .needsSetup:
                Button { model.setUp(game) } label: { Label("Get Older Files", systemImage: "arrow.down.to.line") }
                    .buttonStyle(.borderedProminent)
                    .disabled(model.steamStatus != .ready)
            case .ready:
                Button { model.play(game) } label: { Label("Play", systemImage: "play.fill").padding(.horizontal, 14) }
                    .buttonStyle(.borderedProminent)
                    .disabled(!model.canPlay(game))
            }
        }
    }
}

/// What can be done with a game, for the menu bar and the button with the three dots.
struct GameMenu: View {
    @Environment(HubModel.self) private var model
    let game: Game
    let openLog: (String) -> Void

    var body: some View {
        let isReady = model.states[game.id] == .ready
        Button("Make Desktop Shortcut") { model.makeShortcut(game) }.disabled(!isReady)
        Button("Show in Finder") { model.folder(of: game).map { NSWorkspace.shared.activateFileViewerSelecting([$0]) } }
            .disabled(model.folder(of: game) == nil)
        Button("Show Steam Store Page") { model.showStore(game) }
        Divider()
        Button("Show Log") { openLog(game.id) }
        Button("Report a Problem…") { model.selection = game.id; model.reportProblem() }
        Divider()
        if game.setup == .css2017, isReady {
            Button("Update Version Number") { model.updateVersion(of: game) }
            Button("Move Older Files to Trash") { model.removeOwnFolder(of: game) }.disabled(model.activities[game.id] != nil)
        }
        if game.setup == .olderShaders, isReady {
            Button("Install Older Shaders Again") { model.setUp(game) }.disabled(model.activities[game.id] != nil)
        }
        if model.needsGoldSrcFiles(game) {
            Button("Get Server Check Files") { model.installGoldSrcFiles(game) }
                .disabled(model.activities[game.id] != nil || model.steamStatus != .ready)
        }
        Button("Uninstall…") { model.gameToUninstall = game }.disabled(!model.isInSteam(game) || model.activities[game.id] != nil)
    }
}

private struct Notices: View {
    @Environment(HubModel.self) private var model
    @Environment(\.openWindow) private var openWindow
    let game: Game

    var body: some View {
        if !model.isRosettaInstalled {
            Notice(symbol: "exclamationmark.triangle.fill", color: .orange,
                   text: "The games need Rosetta 2, Apple's translator for Intel programs. By installing it you accept Apple's software license.") {
                Button(model.isInstallingRosetta ? "Installing…" : "Install Rosetta 2") { model.installRosetta() }.disabled(model.isInstallingRosetta)
            }
        }
        if model.isGameRunningElsewhere {
            Notice(symbol: "gamecontroller.fill", color: .blue, text: "A game is already running. Quit it to start another one.") { EmptyView() }
        }
        if model.faults.contains(game.id) {
            Notice(symbol: "xmark.octagon.fill", color: .red, text: "The game stopped with an error.") {
                Button("Show Log") { openWindow(id: "log", value: game.id) }
                Button("Report a Problem…") { model.reportProblem() }
            }
        }
        if model.states[game.id] == .needsSetup {
            Notice(symbol: "info.circle.fill", color: .blue, text: setupText) { EmptyView() }
        }
        if model.needsGoldSrcFiles(game), model.activities[game.id] == nil {
            Notice(symbol: "info.circle.fill", color: .blue,
                   text: "Some community servers check for unmodified Windows and Linux Half-Life files (particleman.dll, hl.exe, hl.sh) that Steam leaves out on Mac. Valve32 can fetch them from Steam (about 58 MB).") {
                Button("Get Files") { model.installGoldSrcFiles(game) }.disabled(model.steamStatus != .ready)
            }
        }
    }

    private var setupText: String {
        game.setup == .css2017
            ? "The version Steam installs does not run on any Mac. Valve32 has Steam download a matching older set (about 4.3 GB) into a folder of its own. After that you may uninstall Steam's copy."
            : "Steam's shader files are newer than the game's Mac programs, so letters would get black boxes. Valve32 takes older ones from Counter-Strike: Source. Unless that is set up here, Steam downloads them (about 4.3 GB, removed afterwards), and your account must own that game."
    }
}

private struct Notice<Actions: View>: View {
    let symbol: String
    let color: Color
    let text: String
    @ViewBuilder let actions: Actions

    var body: some View {
        HStack(alignment: .firstTextBaseline, spacing: 10) {
            Image(systemName: symbol).foregroundStyle(color).accessibilityHidden(true)
            Text(text).fixedSize(horizontal: false, vertical: true)
            Spacer(minLength: 8)
            actions
        }
        .padding(12)
        .background(color.opacity(0.1), in: .rect(cornerRadius: 10))
    }
}

private struct Card<Content: View>: View {
    let title: String
    let content: Content
    init(_ title: String, @ViewBuilder content: () -> Content) { (self.title, self.content) = (title, content()) }

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            Text(title).font(.headline).accessibilityAddTraits(.isHeader)
            content
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(14)
                .background(.quaternary.opacity(0.4), in: .rect(cornerRadius: 10))
        }
    }
}

private struct Options: View {
    @Environment(HubModel.self) private var model
    let game: Game

    private static let displays: [(String, GameSettings.Display)] = [
        ("The game's own setting", .game), ("Full screen", .fullScreen),
        ("Window, 1024 × 768", .window(width: 1024, height: 768)), ("Window, 1280 × 720", .window(width: 1280, height: 720)),
        ("Window, 1600 × 900", .window(width: 1600, height: 900)), ("Window, 1920 × 1080", .window(width: 1920, height: 1080))
    ]

    var body: some View {
        let settings = Binding { model.setting(of: game) } set: { model.settings[game.id] = $0 }
        Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 16, verticalSpacing: 12) {
            GridRow {
                Text("Display").foregroundStyle(.secondary)
                Picker("Display", selection: settings.display) {
                    ForEach(Self.displays, id: \.1) { Text($0.0).tag($0.1) }
                }
                .labelsHidden().fixedSize()
            }
            GridRow {
                Text("Intro").foregroundStyle(.secondary)
                Toggle("Skip the intro video", isOn: settings.skipsIntro)
            }
            GridRow {
                Text("Overlay").foregroundStyle(.secondary)
                Toggle("Steam overlay in the game", isOn: settings.showsOverlay)
            }
            GridRow {
                Text("Arguments").foregroundStyle(.secondary)
                TextField("Arguments", text: settings.extraArguments, prompt: Text("Such as +map de_dust2"))
                    .labelsHidden().textFieldStyle(.roundedBorder).font(.body.monospaced())
            }
        }
        .disabled(model.activities[game.id] == .running)
    }
}

private struct About: View {
    @Environment(HubModel.self) private var model
    let game: Game

    var body: some View {
        Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 16, verticalSpacing: 10) {
            row("Tested", game.summary)
            if let note = game.note { row("Files", note) }
            if game.online { row("Online", VACNotice.title + ". Valve32 changes the running game in memory.") }
            if model.states[game.id] == .ready, let folder = model.folder(of: game) {
                row("Folder", folder.path.replacingOccurrences(of: NSHomeDirectory(), with: "~")).textSelection(.enabled)
            }
        }
    }

    private func row(_ title: String, _ text: String) -> some View {
        GridRow {
            Text(title).foregroundStyle(.secondary)
            Text(text).fixedSize(horizontal: false, vertical: true)
        }
    }
}
