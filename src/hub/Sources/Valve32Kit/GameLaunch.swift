import Foundation

/// Everything needed to start a game: the engine, its arguments, the folder and the environment.
public struct GameLaunch: Equatable, Sendable {
    public let engine: URL
    public let arguments: [String]
    public let folder: URL
    public let environment: [String: String]

    /// - Parameters:
    ///   - engineOptions: options for the engine itself, such as `-v`.
    ///   - extra: more arguments for the game, after all others.
    public init(_ game: Game, in folder: URL, engine: URL, settings: GameSettings = GameSettings(),
                engineOptions: [String] = [], extra: [String] = [], steam: Steam = Steam(),
                environment: [String: String] = ProcessInfo.processInfo.environment) throws {
        let files = FileManager.default
        guard files.isExecutableFile(atPath: engine.path) else {
            throw Valve32Error("The Valve32 engine is missing at \(engine.path). Install Valve32 again.")
        }
        let launchers = ((try? files.contentsOfDirectory(atPath: folder.path)) ?? []).filter { $0.hasSuffix("_osx") }.sorted()
        guard let launcher = launchers.first(where: { Self.isIntel32(folder.appending(path: $0)) }) else {
            throw Valve32Error("The 32-bit Mac program of \(game.name) is missing in \(folder.path). In Steam, open the game's Properties and choose Installed Files > Verify integrity of game files.")
        }
        let libraries = ["bin/osx32", "bin"].first {
            files.fileExists(atPath: folder.appending(path: $0).appending(path: "libtier0.dylib").path)
        } ?? "."
        self.engine = engine
        self.folder = folder
        arguments = engineOptions + ["-L", libraries, "./\(launcher)", "-game", game.mod]
            + (game.arguments ?? []) + settings.arguments + extra
        // What Steam sets when it starts a game. Steam checks with it that the player owns the game.
        // The name macOS gave this app must not reach the game, which is an app of its own.
        var environment = environment.filter { $0.key != "__CFBundleIdentifier" }
            .merging(["SteamAppId": "\(game.appID)", "SteamGameId": "\(game.appID)"]) { $1 }
        // Steam puts its overlay into games in the same way. The engine is a 64-bit program, so today's library fits.
        if settings.showsOverlay, files.fileExists(atPath: steam.overlay.path) {
            environment["DYLD_INSERT_LIBRARIES"] = steam.overlay.path
            environment["SteamOverlayGameId"] = "\(game.appID)"
        }
        self.environment = environment
    }

    /// Whether the file is a program with i386 code: thin, or one part of several.
    static func isIntel32(_ file: URL) -> Bool {
        guard let handle = try? FileHandle(forReadingFrom: file) else { return false }
        defer { try? handle.close() }
        guard let head = try? handle.read(upToCount: 4096), head.count >= 8 else { return false }
        func word(_ at: Int) -> UInt32 { head[head.startIndex + at ..< head.startIndex + at + 4].reduce(0) { $0 << 8 | UInt32($1) } }
        if word(0) == 0xcefa_edfe { return word(4) == 0x0700_0000 }    // little-endian
        guard word(0) == 0xcafe_babe, word(4) < 32 else { return false }
        return (0..<Int(word(4))).contains { 8 + $0 * 20 + 4 <= head.count && word(8 + $0 * 20) == 7 }
    }

    /// Prepares the game's folder for the first start.
    public static func prepare(_ game: Game, in folder: URL, catalog: GameCatalog) throws {
        guard let name = game.network, let settings = catalog.network[name] else { return }
        try NetworkConfig.write(settings, for: game, in: folder)
    }

    /// Starts the game beside this program. What it prints goes into the log.
    public func start(log: URL, onExit: @escaping @Sendable (Int32) -> Void) throws -> Process {
        try FileManager.default.createDirectory(at: log.deletingLastPathComponent(), withIntermediateDirectories: true)
        guard FileManager.default.createFile(atPath: log.path, contents: nil) else { throw Valve32Error("Cannot write the log \(log.path).") }
        let output = try FileHandle(forWritingTo: log)
        let process = Process()
        process.executableURL = engine
        process.arguments = arguments
        process.currentDirectoryURL = folder
        process.environment = environment
        process.standardInput = FileHandle.nullDevice
        process.standardOutput = output
        process.standardError = output
        process.terminationHandler = { onExit($0.terminationReason == .exit ? $0.terminationStatus : 128 + $0.terminationStatus) }
        try process.run()
        try? output.close()
        return process
    }

    /// Turns this program into the game. Returns only by throwing.
    /// - Parameter log: where its output goes; `nil` leaves it where this program's goes.
    public func replaceThisProgram(log: URL?) throws -> Never {
        guard chdir(folder.path) == 0 else { throw Valve32Error("Cannot open the folder \(folder.path).") }
        if let log {
            try FileManager.default.createDirectory(at: log.deletingLastPathComponent(), withIntermediateDirectories: true)
            let file = open(log.path, O_WRONLY | O_CREAT | O_TRUNC, 0o644)
            guard file >= 0 else { throw Valve32Error("Cannot write the log \(log.path).") }
            dup2(file, STDOUT_FILENO)
            dup2(file, STDERR_FILENO)
            close(file)
        }
        let words = ([engine.path] + arguments).map { strdup($0) } + [nil]
        let variables = environment.map { strdup("\($0)=\($1)") } + [nil]
        execve(engine.path, words, variables)
        throw Valve32Error("The engine could not be started: \(String(cString: strerror(errno)))")
    }
}
