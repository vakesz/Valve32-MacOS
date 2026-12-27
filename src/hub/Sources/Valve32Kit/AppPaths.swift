import Foundation

/// Where Valve32 finds its own parts and keeps its files.
public struct AppPaths: Sendable {
    public let catalog: URL
    public let engine: URL
    public let support: URL
    public let logs: URL
    public let caches: URL

    public init(catalog: URL, engine: URL, support: URL, logs: URL, caches: URL) {
        (self.catalog, self.engine, self.support, self.logs, self.caches) = (catalog, engine, support, logs, caches)
    }

    private static let engineInApp = "Contents/Helpers/Valve32 Engine.app/Contents/MacOS/valve32-engine"

    /// Inside `Valve32.app`, or in a checkout whose `build` folder holds the program and the app.
    /// `VALVE32_ENGINE` names another engine to run.
    public static func current(executable: URL? = Bundle.main.executableURL,
                               environment: [String: String] = ProcessInfo.processInfo.environment) throws -> AppPaths {
        let files = FileManager.default
        let library = files.homeDirectoryForCurrentUser.appending(path: "Library")
        var catalog: URL?, engine: URL?
        var folder = executable?.resolvingSymlinksInPath().deletingLastPathComponent()
        while let here = folder, here.path != "/", catalog == nil {
            let candidates = here.pathExtension == "app"
                ? [("Contents/Resources/games.json", engineInApp)]
                : [("config/games.json", "build/Valve32.app/" + engineInApp)]
            for (list, program) in candidates where files.fileExists(atPath: here.appending(path: list).path) {
                catalog = here.appending(path: list)
                engine = here.appending(path: program)
            }
            folder = here.deletingLastPathComponent()
        }
        if let other = environment["VALVE32_ENGINE"], !other.isEmpty { engine = URL(filePath: other) }
        guard let catalog, let engine else { throw Valve32Error("Valve32 is incomplete: its game list is missing. Install it again.") }
        return AppPaths(catalog: catalog, engine: engine,
                        support: library.appending(path: "Application Support/Valve32"),
                        logs: library.appending(path: "Logs/Valve32"),
                        caches: library.appending(path: "Caches/Valve32"))
    }

    public func log(of game: Game) -> URL { logs.appending(path: "\(game.id).log") }
}

/// Something the player has to know, in words for them.
public struct Valve32Error: LocalizedError, Equatable {
    public let message: String
    public init(_ message: String) { self.message = message }
    public var errorDescription: String? { message }
}
