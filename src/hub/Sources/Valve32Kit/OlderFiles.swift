import Foundation

/// Gets the older files that some Source games need from Steam and puts them in place.
/// `docs/games.md` says why they need them.
public struct OlderFiles: Sendable {
    public enum Step: Equatable, Sendable {
        /// Which of how many downloads, and the part done.
        case downloading(Int, of: Int, Double)
        case installing
    }

    let steam: Steam
    let catalog: GameCatalog
    let support: URL
    let isSteamRunning: @Sendable () -> Bool

    public init(steam: Steam, catalog: GameCatalog, paths: AppPaths, isSteamRunning: @escaping @Sendable () -> Bool) {
        (self.steam, self.catalog, support, self.isSteamRunning) = (steam, catalog, paths.support, isSteamRunning)
    }

    public func setUp(_ game: Game, progress: @escaping @Sendable (Step) -> Void) async throws {
        switch game.setup {
        case .css2017: try await makeCounterStrikeSource(game, progress: progress)
        case .olderShaders: try await installShaders(for: game, progress: progress)
        case nil: break
        }
    }

    // MARK: Shaders

    private var savedShaders: URL { support.appending(path: "shaders") }
    private static let shaderPackage = "hl2/hl2_misc_dir.vpk"

    /// Any folder in `custom` will do, whoever made it.
    static func hasShaders(_ mod: URL) -> Bool {
        let custom = mod.appending(path: "custom")
        let folders = (try? FileManager.default.contentsOfDirectory(at: custom, includingPropertiesForKeys: nil)) ?? []
        return folders.contains {
            let files = try? FileManager.default.contentsOfDirectory(atPath: $0.appending(path: "shaders/fxc").path)
            return files?.contains { $0.hasSuffix(".vcs") } == true
        }
    }

    private func installShaders(for game: Game, progress: @escaping @Sendable (Step) -> Void) async throws {
        guard let folder = GameLibrary(steam: steam).folder(of: game) else { throw Valve32Error("\(game.name) is not installed.") }
        if !FileManager.default.fileExists(atPath: savedShaders.path) {
            if let made = catalog.games.first(where: { $0.setup == .css2017 }).flatMap(GameLibrary(steam: steam).folder) {
                try saveShaders(from: made.appending(path: Self.shaderPackage))
            } else {
                let data = try await download([catalog.olderFiles.data], progress: progress)[0]
                try saveShaders(from: data.appending(path: Self.shaderPackage))
                steam.removeDepot(app: catalog.olderFiles.appID, depot: catalog.olderFiles.data.depot)
            }
        }
        progress(.installing)
        try Self.placeShaders(savedShaders, in: folder.appending(path: game.mod))
    }

    /// Keeps the shaders, so that the next game needs no download.
    private func saveShaders(from package: URL) throws {
        let files = FileManager.default
        let partial = support.appending(path: "shaders.partial")
        try? files.removeItem(at: partial)
        guard try ValvePackage(directory: package).extract(folder: "shaders", to: partial) > 0 else {
            throw Valve32Error("The older files hold no shaders.")
        }
        try? files.removeItem(at: savedShaders)
        try files.moveItem(at: partial.appending(path: "shaders"), to: savedShaders)
        try? files.removeItem(at: partial)
    }

    static func placeShaders(_ shaders: URL, in mod: URL) throws {
        let files = FileManager.default
        // The game reads every folder in `custom`, so a half copied one must not be there.
        let partial = mod.appending(path: "valve32-shaders.partial")
        let target = mod.appending(path: "custom/valve32-shaders")
        try? files.removeItem(at: partial)
        try files.createDirectory(at: partial, withIntermediateDirectories: true)
        try files.copyItem(at: shaders, to: partial.appending(path: "shaders"))
        try files.createDirectory(at: target.deletingLastPathComponent(), withIntermediateDirectories: true)
        try? files.removeItem(at: target)
        try files.moveItem(at: partial, to: target)
    }

    // MARK: Counter-Strike: Source

    private func makeCounterStrikeSource(_ game: Game, progress: @escaping @Sendable (Step) -> Void) async throws {
        guard let manifest = steam.manifest(of: game.appID), manifest.isInstalled else {
            throw Valve32Error("Install \(game.name) in Steam first.")
        }
        let older = catalog.olderFiles
        let room = try? manifest.library.resourceValues(forKeys: [.volumeAvailableCapacityForImportantUsageKey]).volumeAvailableCapacityForImportantUsage
        if let room, room < older.data.bytes + older.programs.bytes + 1_000_000_000 {
            throw Valve32Error("There is not enough free space. The older files need about 6 GB.")
        }
        let version = try await Self.currentVersion(of: game.appID)
        let depots = try await download([older.programs, older.data], progress: progress)
        progress(.installing)
        try assemble(game, programs: depots[0], data: depots[1], platform: manifest.folder.appending(path: "platform"),
                     version: version, in: manifest.library.appending(path: "common"))
        for depot in [older.programs, older.data] { steam.removeDepot(app: older.appID, depot: depot.depot) }
        try? saveShaders(from: manifest.library.appending(path: "common/\(game.folder)/\(Self.shaderPackage)"))
    }

    /// Moves both depots into one folder. It gets its real name last, so a half made one never counts.
    func assemble(_ game: Game, programs: URL, data: URL, platform: URL, version: String, in common: URL) throws {
        let files = FileManager.default
        let target = common.appending(path: game.folder)
        let partial = common.appending(path: game.folder + ".partial")
        guard !files.fileExists(atPath: target.path) else { throw Valve32Error("\(target.path) is already there.") }
        try? files.removeItem(at: partial)
        try files.moveItem(at: data, to: partial)
        try Self.merge(programs, into: partial)
        try? files.removeItem(at: partial.appending(path: "platform"))
        try files.copyItem(at: platform, to: partial.appending(path: "platform"))
        try Data("\(game.appID)\n".utf8).write(to: partial.appending(path: "steam_appid.txt"))
        try Self.setVersion(version, in: partial.appending(path: game.mod).appending(path: "steam.inf"))
        try files.moveItem(at: partial, to: target)
        try? files.removeItem(at: programs)
    }

    /// Moves all files of `source` to the same places in `target`, over those already there.
    static func merge(_ source: URL, into target: URL) throws {
        let files = FileManager.default
        for name in try files.contentsOfDirectory(atPath: source.path) {
            let from = source.appending(path: name), to = target.appending(path: name)
            var isFolder: ObjCBool = false, isFolderThere: ObjCBool = false
            _ = files.fileExists(atPath: from.path, isDirectory: &isFolder)
            if files.fileExists(atPath: to.path, isDirectory: &isFolderThere) {
                if isFolder.boolValue, isFolderThere.boolValue {
                    try merge(from, into: to)
                    continue
                }
                try files.removeItem(at: to)
            }
            try files.moveItem(at: from, to: to)
        }
    }

    /// Servers refuse every version but their own.
    static func setVersion(_ version: String, in file: URL) throws {
        var text = try String(contentsOf: file, encoding: .utf8)
        for name in ["PatchVersion", "ClientVersion", "ServerVersion"] {
            text = text.replacing(try Regex("(?m)^\(name)=[0-9.]*"), with: "\(name)=\(version)")
        }
        try Data(text.utf8).write(to: file, options: .atomic)
    }

    /// Brings the version number of an older game up to date, after an update of the servers.
    public func updateVersion(of game: Game) async throws -> String {
        guard let folder = GameLibrary(steam: steam).folder(of: game) else { throw Valve32Error("\(game.name) is not installed.") }
        let version = try await Self.currentVersion(of: game.appID)
        try Self.setVersion(version, in: folder.appending(path: game.mod).appending(path: "steam.inf"))
        return version
    }

    static func currentVersion(of appID: Int) async throws -> String {
        let address = URL(string: "https://api.steampowered.com/ISteamApps/UpToDateCheck/v1/?appid=\(appID)&version=0")!
        guard let (data, _) = try? await URLSession.shared.data(for: URLRequest(url: address, timeoutInterval: 20)),
              let version = version(in: data) else {
            throw Valve32Error("Steam did not say which version its servers have. Check the internet connection and try again.")
        }
        return version
    }

    static func version(in answer: Data) -> String? {
        struct Answer: Decodable {
            struct Response: Decodable { let required_version: Int? }
            let response: Response
        }
        return (try? JSONDecoder().decode(Answer.self, from: answer))?.response.required_version.map(String.init)
    }

    // MARK: GoldSrc server-check files

    /// Which Windows/Linux Half-Life depots still have files missing from `folder`.
    public static func missingGoldSrcFiles(in folder: URL, catalog: GameCatalog) -> [GameCatalog.GoldSrcDepot] {
        let files = FileManager.default
        return catalog.goldsrcFiles.depots.filter { depot in
            depot.files.contains { !files.fileExists(atPath: folder.appending(path: $0).path) }
        }
    }

    public static func hasGoldSrcFiles(in folder: URL, catalog: GameCatalog) -> Bool {
        missingGoldSrcFiles(in: folder, catalog: catalog).isEmpty
    }

    /// Downloads the unmodified Windows/Linux Half-Life files (`hl.exe`, `hl.sh`, `particleman.dll`,
    /// `particleman.so`) that community servers' ReChecker plugins expect, and copies them into `Half-Life`.
    public func installGoldSrcFiles(for game: Game, progress: @escaping @Sendable (Step) -> Void) async throws {
        guard let folder = GameLibrary(steam: steam).folder(of: game) else { throw Valve32Error("\(game.name) is not installed.") }
        let needed = Self.missingGoldSrcFiles(in: folder, catalog: catalog)
        guard !needed.isEmpty else { return }
        guard isSteamRunning() else { throw Valve32Error("Start Steam and sign in first.") }
        let appID = catalog.goldsrcFiles.appID
        for (index, depot) in needed.enumerated() {
            progress(.downloading(index + 1, of: needed.count, 0))
            let download = DepotDownload(steam: steam, app: appID, depot: depot.asDepot, isSteamRunning: isSteamRunning)
            let downloaded = try await download.run { progress(.downloading(index + 1, of: needed.count, $0)) }
            progress(.installing)
            try Self.placeGoldSrcFiles(from: downloaded, files: depot.files, into: folder)
            steam.removeDepot(app: appID, depot: depot.depot)
        }
    }

    static func placeGoldSrcFiles(from depotFolder: URL, files names: [String], into gameFolder: URL) throws {
        let fm = FileManager.default
        for name in names {
            let source = depotFolder.appending(path: name)
            guard fm.fileExists(atPath: source.path) else {
                throw Valve32Error("Steam's depot did not include \(name).")
            }
            let target = gameFolder.appending(path: name)
            try fm.createDirectory(at: target.deletingLastPathComponent(), withIntermediateDirectories: true)
            try? fm.removeItem(at: target)
            try fm.copyItem(at: source, to: target)
        }
    }

    // MARK: Downloads

    private func download(_ depots: [GameCatalog.Depot], progress: @escaping @Sendable (Step) -> Void) async throws -> [URL] {
        guard isSteamRunning() else { throw Valve32Error("Start Steam and sign in first.") }
        var folders: [URL] = []
        for (index, depot) in depots.enumerated() {
            progress(.downloading(index + 1, of: depots.count, 0))
            let download = DepotDownload(steam: steam, app: catalog.olderFiles.appID, depot: depot, isSteamRunning: isSteamRunning)
            folders.append(try await download.run { progress(.downloading(index + 1, of: depots.count, $0)) })
        }
        return folders
    }
}
