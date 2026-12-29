import Foundation

/// One game of `config/games.json`.
public struct Game: Codable, Identifiable, Hashable, Sendable {
    public enum Engine: String, Codable, Sendable { case goldsrc, source }

    /// Files a game needs beyond what Steam installs.
    public enum Setup: String, Codable, Sendable {
        /// Counter-Strike: Source: programs of 2017 with matching data, in a folder of their own.
        case css2017 = "css-2017"
        /// Shader files of 2018, which fit the Mac programs. They go into the game's `custom` folder.
        case olderShaders = "older-shaders"
    }

    public let id: String
    public let name: String
    public let appID: Int
    public let engine: Engine
    /// The folder in `steamapps/common` it runs in. Several games can share one.
    public let folder: String
    /// The folder inside that names the game to the engine.
    public let mod: String
    public let summary: String
    public let online: Bool
    /// The name of a list in `GameCatalog.network`.
    public let network: String?
    public let setup: Setup?
    public let arguments: [String]?
    public let note: String?
}

/// `config/games.json`: every game Valve32 knows.
public struct GameCatalog: Codable, Sendable {
    public struct Depot: Codable, Equatable, Sendable {
        public let depot: Int
        public let manifest: String
        /// Its size on the disk, about.
        public let bytes: Int64
    }
    public struct OlderFiles: Codable, Sendable {
        public let appID: Int
        public let programs: Depot
        public let data: Depot
    }
    /// Unmodified Windows/Linux GoldSrc files that community anti-cheat plugins check for.
    public struct GoldSrcDepot: Codable, Equatable, Sendable {
        public let depot: Int
        public let manifest: String
        public let bytes: Int64
        public let files: [String]
        var asDepot: Depot { Depot(depot: depot, manifest: manifest, bytes: bytes) }
    }
    public struct GoldSrcFiles: Codable, Sendable {
        public let appID: Int
        public let depots: [GoldSrcDepot]
    }

    public let olderFiles: OlderFiles
    public let goldsrcFiles: GoldSrcFiles
    /// Console settings, such as `rate 100000`, for games that are played online.
    public let network: [String: [String]]
    public let games: [Game]

    public init(contentsOf url: URL) throws {
        self = try JSONDecoder().decode(GameCatalog.self, from: Data(contentsOf: url))
    }

    public func game(_ id: String) -> Game? { games.first { $0.id == id } }
}
