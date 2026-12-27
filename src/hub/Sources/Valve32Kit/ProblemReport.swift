import Foundation

/// A zip with what helps to find a fault. The player's name, home folder, Steam number and passwords are taken out.
public struct ProblemReport: Sendable {
    let paths: AppPaths
    let steam: Steam
    let catalog: GameCatalog
    let version: String

    public init(paths: AppPaths, steam: Steam, catalog: GameCatalog, version: String) {
        (self.paths, self.steam, self.catalog, self.version) = (paths, steam, catalog, version)
    }

    /// - Returns: the zip, in `folder`.
    public func write(for game: Game, settings: GameSettings, steamStatus: Steam.Status, to folder: URL) throws -> URL {
        let files = FileManager.default
        let name = "Valve32 report \(game.id) \(Date.now.formatted(.verbatim("\(year: .defaultDigits)-\(month: .twoDigits)-\(day: .twoDigits) \(hour: .twoDigits(clock: .twentyFourHour, hourCycle: .zeroBased))\(minute: .twoDigits)\(second: .twoDigits)", timeZone: .current, calendar: .current)))"
        let work = files.temporaryDirectory.appending(path: UUID().uuidString)
        let content = work.appending(path: name)
        try files.createDirectory(at: content, withIntermediateDirectories: true)
        defer { try? files.removeItem(at: work) }

        let library = GameLibrary(steam: steam)
        let summary = """
            Valve32: \(version)
            macOS: \(ProcessInfo.processInfo.operatingSystemVersionString)
            Mac: \(Self.system("hw.model")), \(Self.system("machdep.cpu.brand_string"))
            Rosetta 2: \(Rosetta.isInstalled ? "installed" : "missing")
            Steam: \(steamStatus)
            Game: \(game.name) (\(game.id), app \(game.appID))
            State: \(library.state(of: game))
            Folder: \(library.folder(of: game)?.path ?? "none")
            Steam build: \(steam.manifest(of: game.appID).map { "flags \($0.flags), \($0.sizeOnDisk) bytes" } ?? "none")
            Arguments: \(Self.line((game.arguments ?? []) + settings.arguments))

            """
        try Data(Self.redact(summary).utf8).write(to: content.appending(path: "summary.txt"))
        if let log = Steam.tail(of: paths.log(of: game), bytes: 4_000_000) {
            try Data(Self.redact(log).utf8).write(to: content.appending(path: "game.log"))
        }
        let crashes = files.homeDirectoryForCurrentUser.appending(path: "Library/Logs/DiagnosticReports")
        let newest = ((try? files.contentsOfDirectory(atPath: crashes.path)) ?? [])
            .filter { $0.hasPrefix("valve32-engine") && $0.hasSuffix(".ips") }.sorted().last
        if let newest, let crash = Steam.tail(of: crashes.appending(path: newest), bytes: 8_000_000) {
            try Data(Self.redact(crash).utf8).write(to: content.appending(path: "crash.ips"))
        }

        try files.createDirectory(at: folder, withIntermediateDirectories: true)
        let zip = folder.appending(path: name + ".zip")
        let ditto = Process()
        ditto.executableURL = URL(filePath: "/usr/bin/ditto")
        ditto.arguments = ["-c", "-k", "--norsrc", "--noextattr", "--keepParent", content.path, zip.path]
        try ditto.run()
        ditto.waitUntilExit()
        guard ditto.terminationStatus == 0 else { throw Valve32Error("The report could not be packed.") }
        return zip
    }

    /// Puts quotation marks around words with spaces, so that `redact` sees where they end.
    static func line(_ arguments: [String]) -> String {
        arguments.map { $0.contains(where: \.isWhitespace) ? "\"\($0)\"" : $0 }.joined(separator: " ")
    }

    static func redact(_ text: String, home: String = NSHomeDirectory(), user: String = NSUserName(), fullName: String = NSFullUserName()) -> String {
        var text = text.replacingOccurrences(of: home, with: "~")
        for name in [fullName, user] where name.count > 2 {
            text = text.replacingOccurrences(of: "\\b\(NSRegularExpression.escapedPattern(for: name))\\b", with: "<user>", options: .regularExpression)
        }
        // Passwords and server tokens, in launch arguments and in the log
        text = text.replacing(#/((?i)\w*(?:password|setsteamaccount)"?[ =]+)(?:"[^"\n]*"|[^\s"]+)/#) { "\($0.1)<hidden>" }
        // Steam account numbers, in their three spellings
        return text.replacing(/\b7656119\d{10}\b/, with: "<steam id>")
            .replacing(/\[U:1:\d+\]/, with: "<steam id>")
            .replacing(/STEAM_[0-5]:[01]:\d+/, with: "<steam id>")
    }

    private static func system(_ name: String) -> String {
        var size = 0
        guard sysctlbyname(name, nil, &size, nil, 0) == 0, size > 0 else { return "unknown" }
        var bytes = [UInt8](repeating: 0, count: size)
        guard sysctlbyname(name, &bytes, &size, nil, 0) == 0 else { return "unknown" }
        return String(bytes: bytes.prefix { $0 != 0 }, encoding: .utf8) ?? "unknown"
    }
}

/// Apple's translator for Intel programs, which the engine needs on Apple Silicon.
public enum Rosetta {
    public static var isInstalled: Bool {
        var isARM: Int32 = 0, size = MemoryLayout<Int32>.size
        guard sysctlbyname("hw.optional.arm64", &isARM, &size, nil, 0) == 0, isARM == 1 else { return true }
        return FileManager.default.fileExists(atPath: "/Library/Apple/usr/libexec/oah/libRosettaRuntime")
    }

    /// Only after the player accepted Apple's license. Waits until it is done.
    /// - Returns: the exit status of Apple's installer.
    public static func install() -> Int32 {
        let update = Process()
        update.executableURL = URL(filePath: "/usr/sbin/softwareupdate")
        update.arguments = ["--install-rosetta", "--agree-to-license"]
        guard (try? update.run()) != nil else { return -1 }
        update.waitUntilExit()
        return update.terminationStatus
    }
}
