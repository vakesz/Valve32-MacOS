import Foundation
import Testing
@testable import Valve32Kit

private let i386 = Data([0xce, 0xfa, 0xed, 0xfe, 7, 0, 0, 0, 3, 0, 0, 0])

struct CatalogTests {
    @Test func isConsistent() throws {
        let catalog = try realCatalog()
        #expect(Set(catalog.games.map(\.id)).count == catalog.games.count)
        for game in catalog.games {
            if let network = game.network { #expect(catalog.network[network] != nil, "\(game.id)") }
        }
    }
}

struct SettingsTests {
    @Test func splitsArguments() {
        #expect(GameSettings.words("  -nomsaa +map \"de dust\"  \"\" x") == ["-nomsaa", "+map", "de dust", "", "x"])
        #expect(GameSettings.words("") == [])
    }

    @Test func makesArguments() {
        #expect(GameSettings().arguments == [])
        #expect(GameSettings(display: .window(width: 1280, height: 720), skipsIntro: true, extraArguments: "-x").arguments
            == ["-windowed", "-width", "1280", "-height", "720", "-novid", "-x"])
    }

    @Test func savesAndLoads() throws {
        let box = Sandbox()
        let store = SettingsStore(paths: AppPaths(catalog: box.url, engine: box.url, support: box.url, logs: box.url, caches: box.url))
        #expect(store.load() == [:])
        try store.save(["hl": GameSettings(display: .fullScreen)])
        #expect(store.load() == ["hl": GameSettings(display: .fullScreen)])
    }
}

struct LaunchTests {
    let box = Sandbox()

    func launch(_ id: String, launcher: Data = i386, overlay: Bool = false) throws -> GameLaunch {
        let engine = try box.write("", to: "engine")
        try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: engine.path)
        try box.write(launcher, to: "game/hl2_osx")
        let game = try #require(try realCatalog().game(id))
        return try GameLaunch(game, in: box.url.appending(path: "game"), engine: engine, settings: GameSettings(skipsIntro: true, showsOverlay: overlay),
                              extra: ["+map", "x"], steam: Steam(root: box.url), environment: ["A": "b", "SteamAppId": "1"])
    }

    @Test func buildsTheCommand() throws {
        try box.write("", to: "game/bin/libtier0.dylib")
        let tf2 = try launch("tf2")
        #expect(tf2.arguments == ["-L", "bin", "./hl2_osx", "-game", "tf", "+host_thread_mode", "2", "-novid", "+map", "x"])
        #expect(tf2.environment == ["A": "b", "SteamAppId": "440", "SteamGameId": "440"])
        try box.write("", to: "game/bin/osx32/libtier0.dylib")
        #expect(try launch("l4d2").arguments.prefix(6) == ["-L", "bin/osx32", "./hl2_osx", "-game", "left4dead2", "-steam"])
    }

    @Test func bringsSteamsOverlay() throws {
        #expect(try launch("hl", overlay: true).environment["DYLD_INSERT_LIBRARIES"] == nil)     // Steam has none
        let library = try box.write("", to: "Steam.AppBundle/Steam/Contents/MacOS/gameoverlayrenderer.dylib")
        #expect(try launch("hl", overlay: true).environment["DYLD_INSERT_LIBRARIES"] == library.path)
        #expect(try launch("hl").environment["DYLD_INSERT_LIBRARIES"] == nil)
    }

    @Test func refuses64BitPrograms() {
        #expect(throws: Valve32Error.self) { try launch("tf2", launcher: Data([0xcf, 0xfa, 0xed, 0xfe, 7, 0, 0, 1])) }
    }

    @Test func recognizesUniversalPrograms() throws {
        var fat = Data([0xca, 0xfe, 0xba, 0xbe, 0, 0, 0, 2]) + Data([1, 0, 0, 7]) + Data(count: 16)
        #expect(!GameLaunch.isIntel32(try box.write(fat + Data([1, 0, 0, 12]), to: "a")))
        fat += Data([0, 0, 0, 7])
        #expect(GameLaunch.isIntel32(try box.write(fat, to: "b")))
    }
}

struct NetworkConfigTests {
    let box = Sandbox()

    @Test func goldSrcKeepsWhatRanBefore() throws {
        let game = try #require(try realCatalog().game("cs16"))
        try box.write("sensitivity 3\n", to: "valve/autoexec.cfg")
        try box.write("name x\n", to: "cstrike/userconfig.cfg")
        try GameLaunch.prepare(game, in: box.url, catalog: try realCatalog())
        #expect(try box.read("cstrike/autoexec.cfg") == "exec valve32_network.cfg\nsensitivity 3\n")
        #expect(try box.read("cstrike/userconfig.cfg") == "exec valve32_network.cfg\nname x\n")
        #expect(try box.read("cstrike/valve32_network.cfg").contains("ex_interp \"0.03\"\n"))
    }

    @Test func updatesOnlyAnUntouchedFile() throws {
        let game = try #require(try realCatalog().game("cs16")), file = "cstrike/valve32_network.cfg"
        try GameLaunch.prepare(game, in: box.url, catalog: try realCatalog())
        let today = try box.read(file), earlier = today.replacingOccurrences(of: "0.03", with: "0.01")
        try box.write(earlier, to: file)
        try GameLaunch.prepare(game, in: box.url, catalog: try realCatalog())
        #expect(try box.read(file) == today)
        let changed = earlier.replacingOccurrences(of: "rate \"100000\"", with: "rate \"50000\"")
        #expect(changed != earlier)
        try box.write(changed, to: file)
        try GameLaunch.prepare(game, in: box.url, catalog: try realCatalog())
        #expect(try box.read(file) == changed)
    }

    @Test func neverWritesTwice() throws {
        let game = try #require(try realCatalog().game("tf2"))
        try box.write("", to: "tf/cfg/valve32_network.cfg")
        try GameLaunch.prepare(game, in: box.url, catalog: try realCatalog())
        #expect(!box.has("tf/cfg/autoexec.cfg"))
    }

    @Test func singlePlayerGamesGetNothing() throws {
        try GameLaunch.prepare(try #require(try realCatalog().game("portal")), in: box.url, catalog: try realCatalog())
        #expect(!box.has("portal"))
    }
}
