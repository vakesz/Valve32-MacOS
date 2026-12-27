import AppKit
import Valve32Kit

/// `Valve32 --play <game>`: starts the game without showing the hub, as the desktop shortcuts do.
@MainActor
enum DirectStart {
    static let option = "--play"

    static func run(_ id: String) {
        NSApplication.shared.setActivationPolicy(.accessory)
        do {
            try start(id)
        } catch {
            _ = ask("The game cannot start", error.localizedDescription, ["OK"])
            exit(1)
        }
    }

    private static func start(_ id: String) throws {
        let paths = try AppPaths.current()
        let catalog = try GameCatalog(contentsOf: paths.catalog)
        let steam = Steam(), library = GameLibrary(steam: steam)
        guard let game = catalog.game(id) else { throw Valve32Error("This version of Valve32 does not know the game \(id).") }
        guard Rosetta.isInstalled else { throw Valve32Error("Open Valve32 to install Rosetta 2 first.") }
        guard library.state(of: game) == .ready, let folder = library.folder(of: game) else {
            throw Valve32Error("\(game.name) is not ready. Open Valve32 to install it.")
        }
        guard !RunningGame.isThere else { throw Valve32Error("Another game is running in Valve32. Quit it first.") }

        if game.online, !UserDefaults.standard.bool(forKey: Defaults.noticeWasRead) {
            guard ask(VACNotice.title, VACNotice.text, ["Play", "Cancel"]) else { exit(0) }
            UserDefaults.standard.set(true, forKey: Defaults.noticeWasRead)
        }
        try waitForSteam(steam)
        let launch = try GameLaunch(game, in: folder, engine: paths.engine, settings: SettingsStore(paths: paths).load()[game.id] ?? GameSettings())
        try GameLaunch.prepare(game, in: folder, catalog: catalog)
        try launch.replaceThisProgram(log: paths.log(of: game))
    }

    private static func waitForSteam(_ steam: Steam) throws {
        switch SteamApp.status(steam) {
        case .ready: return
        case .notInstalled: throw Valve32Error("Steam is not installed. The game asks it whether you own it.")
        case .notRunning: SteamApp.start()
        case .signingIn: break
        }
        let end = Date.now + 120
        while Date.now < end {
            RunLoop.current.run(until: .now + 1)
            if SteamApp.status(steam) == .ready { return }
        }
        throw Valve32Error("Sign in to Steam, then start the game again.")
    }

    private static func ask(_ title: String, _ text: String, _ buttons: [String]) -> Bool {
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = text
        buttons.forEach { alert.addButton(withTitle: $0) }
        NSApp.activate()
        return alert.runModal() == .alertFirstButtonReturn
    }
}
