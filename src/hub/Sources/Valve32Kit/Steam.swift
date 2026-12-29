import Foundation

/// Steam's files on this Mac. Reads them, and asks Steam to do things; never changes its own files.
public struct Steam: Sendable {
    public enum Status: Equatable, Sendable {
        case notInstalled, notRunning
        /// It runs, but nobody is signed in yet.
        case signingIn
        case ready
    }

    public let root: URL
    public init(root: URL = FileManager.default.homeDirectoryForCurrentUser.appending(path: "Library/Application Support/Steam")) {
        self.root = root
    }

    public static let bundleIdentifier = "com.valvesoftware.steam"
    private var programs: URL { root.appending(path: "Steam.AppBundle/Steam/Contents/MacOS") }
    private var client: URL { programs.appending(path: "steam_osx") }
    /// Steam's library that draws its overlay into a game.
    var overlay: URL { programs.appending(path: "gameoverlayrenderer.dylib") }
    var consoleLog: URL { root.appending(path: "logs/console_log.txt") }

    // MARK: Status

    /// - Parameter isRunning: whether macOS lists Steam's program.
    public func status(isInstalled: Bool, isRunning: Bool) -> Status {
        guard isInstalled else { return .notInstalled }
        guard isRunning else { return .notRunning }
        // Steam says who is signed in only in its log. If that cannot be read, a game will tell.
        guard let tail = Self.tail(of: root.appending(path: "logs/connection_log.txt"), bytes: 16_384) else { return .ready }
        return Self.isSignedIn(connectionLog: tail) ? .ready : .signingIn
    }

    static func isSignedIn(connectionLog: String) -> Bool {
        // [2026-12-27 15:56:21] [Logged On, 4, 3] [U:1:...] text
        for line in connectionLog.split(whereSeparator: \.isNewline).reversed() {
            guard let state = line.split(separator: "[").dropFirst().first else { continue }
            if state.hasPrefix("Logged On,") { return true }
            if ["Logged Off,", "Connecting,", "Connected,", "Logging On,", "Logging Off,"].contains(where: state.hasPrefix) { return false }
        }
        return true
    }

    public static func tail(of file: URL, bytes: UInt64) -> String? {
        guard let handle = try? FileHandle(forReadingFrom: file) else { return nil }
        defer { try? handle.close() }
        guard let end = try? handle.seekToEnd(), (try? handle.seek(toOffset: end > bytes ? end - bytes : 0)) != nil,
              let data = try? handle.readToEnd() else { return nil }
        return String(bytes: data, encoding: .utf8) ?? String(bytes: data, encoding: .isoLatin1)
    }

    // MARK: Installed games

    /// The `steamapps` folders, one for each disk Steam keeps games on. Steam's own comes first.
    public func libraries() -> [URL] {
        var found = [root.appending(path: "steamapps")]
        let list = KeyValues(contentsOf: root.appending(path: "steamapps/libraryfolders.vdf"))?["libraryfolders"]
        for (_, entry) in list?.children ?? [] {
            guard let path = entry.string("path") else { continue }
            let folder = URL(filePath: path).appending(path: "steamapps")
            if !found.contains(where: { $0.standardizedFileURL.path == folder.standardizedFileURL.path }) { found.append(folder) }
        }
        return found
    }

    public func manifest(of appID: Int) -> AppManifest? {
        for library in libraries() {
            if let file = KeyValues(contentsOf: library.appending(path: "appmanifest_\(appID).acf")),
               let state = file["AppState"] {
                return AppManifest(state, appID: appID, library: library)
            }
        }
        return nil
    }

    /// Where Steam puts a depot that `downloadDepot` asked for.
    func depotFolder(app: Int, depot: Int) -> URL {
        programs.appending(path: "steamapps/content/app_\(app)/depot_\(depot)")
    }

    /// Removes what `downloadDepot` left, and nothing else that may be there.
    func removeDepot(app: Int, depot: Int) {
        let files = FileManager.default
        let folder = depotFolder(app: app, depot: depot), parent = folder.deletingLastPathComponent()
        try? files.removeItem(at: folder)
        try? files.removeItem(at: parent.appending(path: "state_\(app)_\(depot).patch"))
        if (try? files.contentsOfDirectory(atPath: parent.path))?.isEmpty == true { try? files.removeItem(at: parent) }
    }

    // MARK: Requests

    public static func storeLink(_ appID: Int) -> URL { URL(string: "steam://store/\(appID)")! }
    public static let downloadsLink = URL(string: "steam://open/downloads")!
    public static let website = URL(string: "https://store.steampowered.com/about/")!

    /// Steam begins the download at once, on its own disk, without a dialog.
    public func install(_ appID: Int) throws { try command("app_install", "\(appID)") }
    /// Steam removes the game at once, so ask the player before.
    public func uninstall(_ appID: Int) throws { try command("app_uninstall", "\(appID)") }

    func downloadDepot(app: Int, _ depot: GameCatalog.Depot) throws {
        if depot.manifest.isEmpty {
            try command("download_depot", "\(app)", "\(depot.depot)")
        } else {
            try command("download_depot", "\(app)", "\(depot.depot)", depot.manifest)
        }
    }

    /// Hands a command of Steam's console to the Steam that is running. The link at the end does nothing
    /// itself, but without one Steam opens its window and comes to the front.
    private func command(_ name: String, _ words: String...) throws {
        let process = Process()
        process.executableURL = client
        process.arguments = ["-silent", "+" + name] + words + ["steam://nothing"]
        process.standardOutput = FileHandle.nullDevice
        process.standardError = FileHandle.nullDevice
        do { try process.run() } catch { throw Valve32Error("Steam does not take commands: \(error.localizedDescription)") }
    }
}

/// What Steam notes about an installed app, or one it is downloading (`appmanifest_*.acf`).
public struct AppManifest: Equatable, Sendable {
    public let appID: Int
    public let library: URL
    public let folder: URL
    public let flags: Int64
    public let sizeOnDisk: Int64
    let toDownload: Int64, downloaded: Int64, toStage: Int64

    init(_ state: KeyValues, appID: Int, library: URL) {
        self.appID = appID
        self.library = library
        folder = library.appending(path: "common").appending(path: state.string("installdir") ?? "")
        flags = state.int("StateFlags") ?? 0
        sizeOnDisk = state.int("SizeOnDisk") ?? 0
        toDownload = state.int("BytesToDownload") ?? 0
        downloaded = state.int("BytesDownloaded") ?? 0
        toStage = state.int("BytesToStage") ?? 0
    }

    public var isInstalled: Bool { flags & 4 != 0 }
    public var isPaused: Bool { flags & 512 != 0 }

    /// Steam writes its count down only now and then, but the files grow in `downloading`.
    public func progress() -> Double? {
        var parts: [Double] = []
        if toDownload > 0 { parts.append(Double(downloaded) / Double(toDownload)) }
        if toStage > 0 {
            parts.append(Double(diskUse(of: library.appending(path: "downloading/\(appID)"))) / Double(toStage))
        }
        return parts.max().map { min(max($0, 0), 1) }
    }
}

/// The space the files of a folder take on the disk.
func diskUse(of folder: URL) -> Int64 {
    let keys: Set<URLResourceKey> = [.totalFileAllocatedSizeKey, .isRegularFileKey]
    guard let all = FileManager.default.enumerator(at: folder, includingPropertiesForKeys: Array(keys)) else { return 0 }
    var sum: Int64 = 0
    for case let file as URL in all {
        guard let values = try? file.resourceValues(forKeys: keys), values.isRegularFile == true else { continue }
        sum += Int64(values.totalFileAllocatedSize ?? 0)
    }
    return sum
}
