import Foundation

/// A depot (one set of files of an app, in one version) that Steam downloads for us. Steam itself
/// checks that the player owns it. It reports the end only in its console log.
struct DepotDownload: Sendable {
    let steam: Steam
    let app: Int
    let depot: GameCatalog.Depot
    var isSteamRunning: @Sendable () -> Bool = { true }
    /// How long nothing may happen before we give up.
    var patience = Duration.seconds(600)
    var pause = Duration.seconds(1)

    enum Outcome: Equatable { case complete, failed(String) }

    /// Steam goes on when this is cancelled, and a new request takes up what is there.
    /// - Returns: the folder with the files.
    func run(progress: @Sendable (Double) -> Void) async throws -> URL {
        let folder = steam.depotFolder(app: app, depot: depot.depot)
        var seen = Self.size(of: steam.consoleLog)
        try steam.downloadDepot(app: app, depot)

        let clock = ContinuousClock()
        var size: Int64 = -1, lastChange = clock.now, text = ""
        while true {
            try await Task.sleep(for: pause)
            let end = Self.size(of: steam.consoleLog)
            if end < seen { (seen, text) = (0, "") }        // Steam began a new log
            if end > seen {
                text += Self.read(steam.consoleLog, from: seen)
                seen = end
                switch Self.outcome(in: text, depot: depot) {
                case .complete?: return folder
                case .failed(let reason)?:
                    let hint = app == 240 ? " Does this Steam account own Counter-Strike: Source?" : ""
                    throw Valve32Error("Steam could not download the files: \(reason).\(hint)")
                case nil: break
                }
            }
            let now = diskUse(of: folder)
            if now != size { (size, lastChange) = (now, clock.now) }
            progress(min(Double(now) / Double(depot.bytes), 0.99))
            guard isSteamRunning() else { throw Valve32Error("Steam was closed during the download. Start it and try again: what is already there is kept.") }
            guard clock.now - lastChange < patience else { throw Valve32Error("Steam has stopped downloading. Look at its Downloads page, then try again.") }
        }
    }

    // Depot download complete : "<folder>" (manifest 123)
    // Depot download failed : <what> (<why>)
    static func outcome(in log: String, depot: GameCatalog.Depot) -> Outcome? {
        for line in log.split(whereSeparator: \.isNewline) {
            if line.contains("Depot download complete"),
               line.contains("depot_\(depot.depot)") || (!depot.manifest.isEmpty && line.contains(depot.manifest)) {
                return .complete
            }
            if let found = line.range(of: "Depot download failed") {
                return .failed(line[found.upperBound...].trimmingCharacters(in: CharacterSet(charactersIn: " :.")))
            }
        }
        return nil
    }

    private static func size(of file: URL) -> UInt64 {
        ((try? FileManager.default.attributesOfItem(atPath: file.path))?[.size] as? NSNumber)?.uint64Value ?? 0
    }

    private static func read(_ file: URL, from start: UInt64) -> String {
        guard let handle = try? FileHandle(forReadingFrom: file) else { return "" }
        defer { try? handle.close() }
        guard (try? handle.seek(toOffset: start)) != nil, let data = try? handle.readToEnd() else { return "" }
        return String(bytes: data, encoding: .utf8) ?? String(bytes: data, encoding: .isoLatin1) ?? ""
    }
}
