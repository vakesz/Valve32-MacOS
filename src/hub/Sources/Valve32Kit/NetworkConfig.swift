import Foundation

/// Network settings, written at the first start of a game that is played online.
/// `docs/games.md` has the values and the reasons for them.
enum NetworkConfig {
    static let fileName = "valve32_network.cfg"

    /// What earlier versions wrote in place of a setting of today. A file that still is as they
    /// wrote it was never changed by the player, and gets today's settings.
    private static let earlier = ["ex_interp 0.03": "ex_interp 0.01"]

    private static func text(_ settings: [String]) -> Data {
        var lines = ["// Network settings for this game, written by Valve32 at its first start.",
                     "// Change them here: this file runs at every start and is not written again."]
        for setting in settings {
            let parts = setting.split(separator: " ", maxSplits: 1)
            lines.append("\(parts[0]) \"\(parts.count > 1 ? parts[1] : "")\"")
        }
        return Data((lines.joined(separator: "\n") + "\n").utf8)
    }

    /// Writes the file unless it is there: from then on it belongs to the player.
    static func write(_ settings: [String], for game: Game, in folder: URL) throws {
        let files = FileManager.default
        let mod = folder.appending(path: game.mod)
        let configs = game.engine == .goldsrc ? mod : mod.appending(path: "cfg")
        let file = configs.appending(path: fileName)
        if files.fileExists(atPath: file.path) {
            let old = settings.map { earlier[$0] ?? $0 }
            if old != settings, try Data(contentsOf: file) == text(old) { try text(settings).write(to: file, options: .atomic) }
            return
        }
        try files.createDirectory(at: configs, withIntermediateDirectories: true)

        // GoldSrc runs config.cfg after autoexec.cfg, and userconfig.cfg at the end of that. Before
        // the first config.cfg is saved, only autoexec.cfg runs.
        for name in game.engine == .goldsrc ? ["autoexec.cfg", "userconfig.cfg"] : ["autoexec.cfg"] {
            let hook = configs.appending(path: name)
            var old = hook
            if game.engine == .goldsrc, !files.fileExists(atPath: hook.path) {
                old = folder.appending(path: "valve").appending(path: name)     // what ran until now
            }
            // As bytes, since the player's file can be in any encoding. First, so that their own lines win.
            let text = files.fileExists(atPath: old.path) ? try Data(contentsOf: old) : Data()
            if text.range(of: Data(fileName.utf8)) == nil {
                try (Data("exec \(fileName)\n".utf8) + text).write(to: hook, options: .atomic)
            } else if old != hook {
                try text.write(to: hook, options: .atomic)
            }
        }
        try text(settings).write(to: file, options: .atomic)
    }
}
