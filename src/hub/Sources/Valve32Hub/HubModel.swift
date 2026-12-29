import AppKit
import Observation
import Valve32Kit

/// What the hub knows and does. The work itself is in Valve32Kit.
@MainActor @Observable
final class HubModel {
    /// What Valve32 is doing with a game right now.
    enum Activity: Equatable {
        case waitingForSteam
        /// Steam was asked to install it and has not begun yet.
        case askingSteam
        case settingUp(OlderFiles.Step?)
        case running
    }

    private(set) var games: [Game] = []
    private(set) var states: [String: GameState] = [:]
    private(set) var goldSrcFilesMissing: Set<String> = []
    private(set) var steamStatus = Steam.Status.ready
    private(set) var activities: [String: Activity] = [:]
    /// Games that ended with a fault, until they are started again.
    private(set) var faults: Set<String> = []
    private(set) var update: UpdateCheck.Release?
    private(set) var isRosettaInstalled = Rosetta.isInstalled
    private(set) var isInstallingRosetta = false
    private(set) var isGameRunningElsewhere = false

    var settings: [String: GameSettings] = [:] { didSet { if settings != oldValue { saveSettings() } } }
    var selection: String? { didSet { UserDefaults.standard.set(selection, forKey: Defaults.selection) } }
    var message: String?
    /// A game the player wants to remove, until they confirm it.
    var gameToUninstall: Game?
    /// An online game that waits for the player to read the notice about VAC.
    var noticeGame: Game?

    private(set) var paths: AppPaths?
    private var catalog: GameCatalog?
    private let steam = Steam()
    private var tasks: [String: Task<Void, Never>] = [:]
    private var processes: [String: Process] = [:]
    private var stopped: Set<String> = []
    /// What to do once Steam is there.
    private var waiting: [String: @MainActor (Game) -> Void] = [:]

    var selected: Game? { games.first { $0.id == selection } }
    static var version: String { Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "0.0.0-dev" }

    init() {
        do {
            let paths = try AppPaths.current()
            let catalog = try GameCatalog(contentsOf: paths.catalog)
            (self.paths, self.catalog, games) = (paths, catalog, catalog.games)
            settings = SettingsStore(paths: paths).load()
        } catch {
            message = error.localizedDescription
        }
        let library = GameLibrary(steam: steam)
        for game in games { states[game.id] = library.state(of: game) }
        let last = UserDefaults.standard.string(forKey: Defaults.selection)
        selection = games.first { $0.id == last }?.id ?? games.first { states[$0.id] == .ready }?.id ?? games.first?.id
        steamStatus = SteamApp.status(steam)
    }

    /// Keeps everything up to date while the window is open.
    func watch() async {
        checkForUpdate()
        while !Task.isCancelled {
            await reload()
            try? await Task.sleep(for: .seconds(NSApp.isActive ? 2 : 6))
        }
    }

    func refresh() { Task { await reload() } }

    private func reload() async {
        let library = GameLibrary(steam: steam), games = games, catalog = catalog
        let (found, missing) = await Task.detached { () -> ([String: GameState], Set<String>) in
            let states = Dictionary(uniqueKeysWithValues: games.map { ($0.id, library.state(of: $0)) })
            var missing = Set<String>()
            if let catalog {
                for game in games where game.engine == .goldsrc && game.online && states[game.id] == .ready {
                    if let folder = library.folder(of: game), !OlderFiles.hasGoldSrcFiles(in: folder, catalog: catalog) {
                        missing.insert(game.id)
                    }
                }
            }
            return (states, missing)
        }.value
        if found != states { states = found }
        if missing != goldSrcFilesMissing { goldSrcFilesMissing = missing }
        let status = SteamApp.status(steam)
        if status != steamStatus { steamStatus = status }
        let isElsewhere = processes.isEmpty && RunningGame.isThere
        if isElsewhere != isGameRunningElsewhere { isGameRunningElsewhere = isElsewhere }
        if !isRosettaInstalled { isRosettaInstalled = Rosetta.isInstalled }
        guard status == .ready else { return }
        for game in games where activities[game.id] == .waitingForSteam {
            activities[game.id] = nil
            waiting.removeValue(forKey: game.id)?(game)
        }
    }

    // MARK: Steam

    func startSteam() { SteamApp.start() }
    func openSteamWebsite() { NSWorkspace.shared.open(Steam.website) }

    /// Runs `action` at once, or as soon as Steam is there and signed in.
    private func withSteam(_ game: Game, _ action: @escaping @MainActor (Game) -> Void) {
        switch SteamApp.status(steam) {
        case .ready: return action(game)
        case .notInstalled: return message = "Steam is not installed. The games come from Steam, and it checks that you own them."
        case .notRunning: startSteam()
        case .signingIn: break
        }
        waiting[game.id] = action
        activities[game.id] = .waitingForSteam
    }

    /// Has Steam download the game, without a dialog and without icons.
    func install(_ game: Game) {
        guard activities[game.id] == nil else { return }
        withSteam(game) { game in
            self.activities[game.id] = .askingSteam
            self.tasks[game.id] = Task { await self.askSteam(for: game) }
        }
    }

    private func askSteam(for game: Game) async {
        let icons = SteamIcons(), steam = steam, appID = game.appID
        let old = await Task.detached { icons.icons(of: appID) }.value
        do {
            try steam.install(appID)
            var hasBegun = false
            for _ in 0..<30 where !hasBegun {
                try await Task.sleep(for: .seconds(1))
                hasBegun = steam.manifest(of: appID) != nil
            }
            if !hasBegun { message = "Steam did not start the download. Does this account own \(game.name)? Look at its store page in the menu with the three dots." }
        } catch is CancellationError {
        } catch { message = error.localizedDescription }
        activities[game.id] = nil
        tasks[game.id] = nil
        await reload()
        // Steam makes its icons at the end of the download. For GoldSrc games, also fetch the
        // unmodified Windows/Linux server-check files once Steam finishes installing.
        Task.detached { [weak self] in
            while let manifest = steam.manifest(of: appID), !manifest.isInstalled { try? await Task.sleep(for: .seconds(2)) }
            let installed = steam.manifest(of: appID)?.isInstalled == true
            for _ in 0..<5 {
                icons.remove(appID, except: old)
                try? await Task.sleep(for: .seconds(2))
            }
            if installed, game.engine == .goldsrc {
                await self?.installGoldSrcFiles(game)
            }
        }
    }

    func showDownloads() { NSWorkspace.shared.open(Steam.downloadsLink) }
    func showStore(_ game: Game) { NSWorkspace.shared.open(Steam.storeLink(game.appID)) }
    func uninstall(_ game: Game) {
        guard activities[game.id] == nil else { return }
        withSteam(game) { game in
            do { try self.steam.uninstall(game.appID) } catch { self.message = error.localizedDescription }
        }
    }
    func isInSteam(_ game: Game) -> Bool { steam.manifest(of: game.appID) != nil }

    // MARK: Older files

    func setUp(_ game: Game) {
        guard let paths, let catalog, activities[game.id] == nil else { return }
        activities[game.id] = .settingUp(nil)
        let files = OlderFiles(steam: steam, catalog: catalog, paths: paths, isSteamRunning: { SteamApp.isRunning })
        tasks[game.id] = Task {
            do {
                try await files.setUp(game) { step in
                    Task { @MainActor in
                        if case .settingUp = self.activities[game.id] { self.activities[game.id] = .settingUp(step) }
                    }
                }
            } catch is CancellationError {
            } catch {
                message = error.localizedDescription
            }
            activities[game.id] = nil
            tasks[game.id] = nil
            await reload()
        }
    }

    func needsGoldSrcFiles(_ game: Game) -> Bool { goldSrcFilesMissing.contains(game.id) }

    func installGoldSrcFiles(_ game: Game) {
        guard let paths, let catalog, activities[game.id] == nil else { return }
        if let folder = folder(of: game), OlderFiles.hasGoldSrcFiles(in: folder, catalog: catalog) { return }
        activities[game.id] = .settingUp(nil)
        let files = OlderFiles(steam: steam, catalog: catalog, paths: paths, isSteamRunning: { SteamApp.isRunning })
        tasks[game.id] = Task {
            do {
                try await files.installGoldSrcFiles(for: game) { step in
                    Task { @MainActor in
                        if case .settingUp = self.activities[game.id] { self.activities[game.id] = .settingUp(step) }
                    }
                }
            } catch is CancellationError {
            } catch {
                message = error.localizedDescription
            }
            activities[game.id] = nil
            tasks[game.id] = nil
            await reload()
        }
    }

    func cancel(_ game: Game) {
        tasks[game.id]?.cancel()
        if activities[game.id] == .waitingForSteam { (activities[game.id], waiting[game.id]) = (nil, nil) }
    }

    func updateVersion(of game: Game) {
        guard let paths, let catalog else { return }
        Task {
            do {
                let files = OlderFiles(steam: steam, catalog: catalog, paths: paths, isSteamRunning: { SteamApp.isRunning })
                let version = try await files.updateVersion(of: game)
                message = "\(game.name) now has the version number of the servers, \(version)."
            } catch { message = error.localizedDescription }
        }
    }

    /// Steam does not know the folder that Valve32 made, so its own uninstall leaves it.
    func removeOwnFolder(of game: Game) {
        guard game.setup == .css2017, activities[game.id] == nil, let folder = folder(of: game) else { return }
        do { try FileManager.default.trashItem(at: folder, resultingItemURL: nil) } catch { message = error.localizedDescription }
        refresh()
    }

    // MARK: Playing

    func canPlay(_ game: Game) -> Bool {
        states[game.id] == .ready && activities[game.id] == nil && processes.isEmpty && !isGameRunningElsewhere && isRosettaInstalled
    }

    func play(_ game: Game) {
        guard canPlay(game) else { return }
        guard !game.online || UserDefaults.standard.bool(forKey: Defaults.noticeWasRead) else { return noticeGame = game }
        withSteam(game) { self.start($0) }
    }

    func acceptNotice() {
        UserDefaults.standard.set(true, forKey: Defaults.noticeWasRead)
        guard let game = noticeGame else { return }
        noticeGame = nil
        play(game)
    }

    private func start(_ game: Game) {
        guard let paths, let catalog, processes.isEmpty, let folder = folder(of: game) else { return }
        do {
            let launch = try GameLaunch(game, in: folder, engine: paths.engine, settings: settings[game.id] ?? GameSettings())
            try GameLaunch.prepare(game, in: folder, catalog: catalog)
            faults.remove(game.id)
            stopped.remove(game.id)
            processes[game.id] = try launch.start(log: paths.log(of: game)) { status in
                Task { @MainActor in self.ended(game, status: status) }
            }
            activities[game.id] = .running
        } catch {
            message = error.localizedDescription
        }
    }

    private func ended(_ game: Game, status: Int32) {
        processes[game.id] = nil
        activities[game.id] = nil
        if status != 0, !stopped.contains(game.id) { faults.insert(game.id) }
        refresh()
    }

    func forceQuit(_ game: Game) {
        stopped.insert(game.id)
        processes[game.id]?.terminate()
    }

    func folder(of game: Game) -> URL? { GameLibrary(steam: steam).folder(of: game) }

    func setting(of game: Game) -> GameSettings { settings[game.id] ?? GameSettings() }

    private func saveSettings() {
        guard let paths else { return }
        do { try SettingsStore(paths: paths).save(settings) } catch { message = error.localizedDescription }
    }

    // MARK: Extras

    func makeShortcut(_ game: Game) {
        Task {
            do {
                let picture = await Artwork.shared.image(.capsule, of: game.appID)
                NSWorkspace.shared.activateFileViewerSelecting([try Shortcut.make(for: game, picture: picture)])
            } catch { message = error.localizedDescription }
        }
    }

    /// Saves the report, shows it in Finder and opens the form on GitHub, where the player adds it.
    func reportProblem() {
        guard let paths, let catalog, let game = selected else { return }
        let report = ProblemReport(paths: paths, steam: steam, catalog: catalog, version: Self.version)
        let settings = setting(of: game), status = steamStatus
        Task {
            do {
                let zip = try await Task.detached {
                    try report.write(for: game, settings: settings, steamStatus: status, to: paths.logs.appending(path: "Reports"))
                }.value
                NSWorkspace.shared.activateFileViewerSelecting([zip])
                NSWorkspace.shared.open(Links.newIssue.appending(queryItems: [
                    URLQueryItem(name: "template", value: "bug_report.yml"),
                    URLQueryItem(name: "game", value: game.name),
                    URLQueryItem(name: "version", value: Self.version),
                    URLQueryItem(name: "system", value: ProcessInfo.processInfo.operatingSystemVersionString)
                ]))
            } catch { message = error.localizedDescription }
        }
    }

    func checkForUpdate() {
        let isOn = UserDefaults.standard.object(forKey: Defaults.checksForUpdates) as? Bool ?? true
        guard isOn, update == nil, let current = SemanticVersion(Self.version) else { return }
        Task { update = try? await UpdateCheck.newerRelease(than: current) }
    }

    /// The button that calls this says that it accepts Apple's license.
    func installRosetta() {
        guard !isInstallingRosetta else { return }
        isInstallingRosetta = true
        Task {
            let status = await Task.detached { Rosetta.install() }.value
            isInstallingRosetta = false
            isRosettaInstalled = Rosetta.isInstalled
            if status != 0, !isRosettaInstalled {
                message = "Rosetta 2 could not be installed. In Terminal, run: softwareupdate --install-rosetta"
            }
        }
    }
}

enum Defaults {
    static let selection = "selectedGame"
    static let noticeWasRead = "vacNoticeWasRead"
    static let checksForUpdates = "checksForUpdates"
}

/// Steam as macOS sees it.
enum SteamApp {
    static var location: URL? { NSWorkspace.shared.urlForApplication(withBundleIdentifier: Steam.bundleIdentifier) }
    static var isRunning: Bool { !NSRunningApplication.runningApplications(withBundleIdentifier: Steam.bundleIdentifier).isEmpty }
    static func status(_ steam: Steam) -> Steam.Status {
        let isRunning = isRunning
        return steam.status(isInstalled: isRunning || location != nil, isRunning: isRunning)
    }
    static func start() {
        guard let location else { return }
        let configuration = NSWorkspace.OpenConfiguration()
        configuration.activates = false
        configuration.arguments = ["-silent"]       // without its window
        NSWorkspace.shared.openApplication(at: location, configuration: configuration)
    }
}

enum RunningGame {
    static var isThere: Bool { !NSRunningApplication.runningApplications(withBundleIdentifier: "com.vakesz.valve32.engine").isEmpty }
}
