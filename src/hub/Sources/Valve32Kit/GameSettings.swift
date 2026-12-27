import Foundation

/// What the player chose for one game in the hub.
public struct GameSettings: Codable, Equatable, Sendable {
    public enum Display: Codable, Hashable, Sendable {
        /// Whatever the game's own video settings say.
        case game
        case fullScreen
        case window(width: Int, height: Int)
    }

    public var display = Display.game
    public var skipsIntro = false
    /// Steam's friends, chat and guides over the game, opened with the key set in Steam.
    public var showsOverlay = false
    /// Typed by the player, as on a command line.
    public var extraArguments = ""

    public init(display: Display = .game, skipsIntro: Bool = false, showsOverlay: Bool = false, extraArguments: String = "") {
        (self.display, self.skipsIntro) = (display, skipsIntro)
        (self.showsOverlay, self.extraArguments) = (showsOverlay, extraArguments)
    }

    public var arguments: [String] {
        var all: [String] = []
        switch display {
        case .game: break
        case .fullScreen: all.append("-fullscreen")
        case .window(let width, let height): all += ["-windowed", "-width", "\(width)", "-height", "\(height)"]
        }
        if skipsIntro { all.append("-novid") }
        return all + Self.words(extraArguments)
    }

    /// Splits at spaces, except between quotation marks.
    static func words(_ text: String) -> [String] {
        var words: [String] = [], word = "", isQuoted = false, hasWord = false
        for character in text {
            if character == "\"" || character == "“" || character == "”" {
                isQuoted.toggle()
                hasWord = true
            } else if character.isWhitespace, !isQuoted {
                if hasWord { words.append(word) }
                (word, hasWord) = ("", false)
            } else {
                word.append(character)
                hasWord = true
            }
        }
        return hasWord ? words + [word] : words
    }
}

/// The choices for all games, in one file.
public struct SettingsStore: Sendable {
    let file: URL
    public init(paths: AppPaths) { file = paths.support.appending(path: "games.json") }

    public func load() -> [String: GameSettings] {
        guard let data = try? Data(contentsOf: file) else { return [:] }
        return (try? JSONDecoder().decode([String: GameSettings].self, from: data)) ?? [:]
    }

    public func save(_ settings: [String: GameSettings]) throws {
        try FileManager.default.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        try encoder.encode(settings).write(to: file, options: .atomic)
    }
}
