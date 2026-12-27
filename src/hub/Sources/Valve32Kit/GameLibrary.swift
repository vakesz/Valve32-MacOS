import Foundation

public enum GameState: Equatable, Sendable {
    case notInstalled
    /// Steam is downloading it. The part done, if Steam says.
    case downloading(Double?)
    case paused(Double?)
    /// Installed, but `Game.setup` is still to do.
    case needsSetup
    case ready
}

/// Finds out what is there of each game.
public struct GameLibrary: Sendable {
    public let steam: Steam
    public init(steam: Steam) { self.steam = steam }

    /// The folder the game runs in, if it is there.
    public func folder(of game: Game) -> URL? {
        for library in steam.libraries() {
            let folder = library.appending(path: "common").appending(path: game.folder)
            if FileManager.default.fileExists(atPath: folder.appending(path: game.mod).path) { return folder }
        }
        return nil
    }

    public func state(of game: Game) -> GameState {
        // It does not need Steam's own copy of the game once it is made.
        if game.setup == .css2017, folder(of: game) != nil { return .ready }
        guard let manifest = steam.manifest(of: game.appID) else { return .notInstalled }
        guard manifest.isInstalled else {
            return manifest.isPaused ? .paused(manifest.progress()) : .downloading(manifest.progress())
        }
        switch game.setup {
        case .css2017: return .needsSetup
        case .olderShaders:
            guard let folder = folder(of: game) else { return .notInstalled }
            return OlderFiles.hasShaders(folder.appending(path: game.mod)) ? .ready : .needsSetup
        case nil: return folder(of: game) == nil ? .notInstalled : .ready
        }
    }
}
