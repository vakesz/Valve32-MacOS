import Foundation
import Testing
@testable import Valve32Kit

/// Writes a package of version 2 whose files are partly in the directory and partly in archive 0.
private func makePackage(_ files: [(folder: String, name: String, type: String, text: String)], in box: Sandbox) throws -> URL {
    func bytes<T: FixedWidthInteger>(_ value: T) -> Data { withUnsafeBytes(of: value.littleEndian) { Data($0) } }
    var tree = Data(), archive = Data()
    for file in files {
        let content = Data(file.text.utf8), preload = content.prefix(2), rest = content.dropFirst(2)
        tree += Data("\(file.type)\0\(file.folder)\0\(file.name)\0".utf8)
        tree += bytes(ValvePackage.checksum(content)) + bytes(UInt16(preload.count)) + bytes(UInt16(0))
        tree += bytes(UInt32(archive.count)) + bytes(UInt32(rest.count)) + bytes(UInt16(0xffff)) + preload + Data("\0\0".utf8)
        archive += rest
    }
    tree += Data([0])
    try box.write(archive, to: "hl2/hl2_misc_000.vpk")
    return try box.write(bytes(UInt32(0x55aa_1234)) + bytes(UInt32(2)) + bytes(UInt32(tree.count)) + Data(count: 16) + tree, to: "hl2/hl2_misc_dir.vpk")
}

struct ValvePackageTests {
    let box = Sandbox()

    @Test func extractsOneFolder() throws {
        let package = try makePackage([("shaders/fxc", "a", "vcs", "hello world"), ("scripts", "b", "txt", "no")], in: box)
        #expect(try ValvePackage(directory: package).extract(folder: "shaders", to: box.url.appending(path: "out")) == 1)
        #expect(try box.read("out/shaders/fxc/a.vcs") == "hello world")
        #expect(!box.has("out/scripts"))
    }

    @Test func refusesDamagedFiles() throws {
        let package = try makePackage([("shaders/fxc", "a", "vcs", "hello world")], in: box)
        try box.write("xxxxxxxxx", to: "hl2/hl2_misc_000.vpk")
        #expect(throws: Valve32Error.self) { try ValvePackage(directory: package).extract(folder: "shaders", to: box.url.appending(path: "out")) }
        try box.write(try Data(contentsOf: package).prefix(40), to: "short_dir.vpk")
        #expect(throws: Valve32Error.self) { try ValvePackage(directory: box.url.appending(path: "short_dir.vpk")) }
    }

    @Test func refusesPathsThatLeadOut() throws {
        let package = try makePackage([("shaders/../..", "a", "vcs", "hello")], in: box)
        #expect(throws: Valve32Error.self) { try ValvePackage(directory: package).extract(folder: "shaders", to: box.url.appending(path: "out")) }
        #expect(!box.has("a.vcs"))
    }

    @Test func knowsTheChecksum() { #expect(ValvePackage.checksum(Data("123456789".utf8)) == 0xcbf4_3926) }
}

struct OlderFilesTests {
    let box = Sandbox()

    func olderFiles() throws -> OlderFiles {
        let paths = AppPaths(catalog: box.url, engine: box.url, support: box.url.appending(path: "support"), logs: box.url, caches: box.url)
        return OlderFiles(steam: Steam(root: box.url), catalog: try realCatalog(), paths: paths, isSteamRunning: { false })
    }

    @Test func assemblesCounterStrikeSource() throws {
        let game = try #require(try realCatalog().game("css"))
        try box.write("PatchVersion=1\r\nClientVersion=1\r\nServerVersion=1\r\nappID=240\r\n", to: "data/cstrike/steam.inf")
        try box.write("old", to: "data/platform/x")
        try box.write("client", to: "programs/cstrike/bin/client.dylib")
        try box.write("start", to: "programs/hl2_osx")
        try box.write("new", to: "steam/platform/y")
        let common = box.url.appending(path: "common")
        try FileManager.default.createDirectory(at: common, withIntermediateDirectories: true)
        try olderFiles().assemble(game, programs: box.url.appending(path: "programs"), data: box.url.appending(path: "data"),
                                  platform: box.url.appending(path: "steam/platform"), version: "123", in: common)
        let made = "common/Counter-Strike Source Mac/"
        #expect(try box.read(made + "cstrike/steam.inf") == "PatchVersion=123\r\nClientVersion=123\r\nServerVersion=123\r\nappID=240\r\n")
        #expect(try box.read(made + "cstrike/bin/client.dylib") == "client")
        #expect(try box.read(made + "steam_appid.txt") == "240\n")
        #expect(box.has(made + "platform/y") && !box.has(made + "platform/x") && box.has("steam/platform/y"))
        #expect(!box.has("programs") && !box.has("data"))
    }

    @Test func takesShadersFromCounterStrikeSource() async throws {
        let game = try #require(try realCatalog().game("tf2"))
        let package = try makePackage([("shaders/fxc", "a", "vcs", "shader")], in: box).deletingLastPathComponent()
        let source = box.url.appending(path: "steamapps/common/Counter-Strike Source Mac")
        try box.write("", to: "steamapps/common/Counter-Strike Source Mac/cstrike/x")
        try FileManager.default.moveItem(at: package, to: source.appending(path: "hl2"))
        try box.write("", to: "steamapps/common/Team Fortress 2/tf/x")
        try await olderFiles().setUp(game) { _ in }
        let shader = "steamapps/common/Team Fortress 2/tf/custom/valve32-shaders/shaders/fxc/a.vcs"
        #expect(try box.read(shader) == "shader")
        #expect(OlderFiles.hasShaders(box.url.appending(path: "steamapps/common/Team Fortress 2/tf")))
        #expect(!box.has("steamapps/common/Team Fortress 2/tf/valve32-shaders.partial"))
        #expect(box.has("support/shaders/fxc/a.vcs") && !box.has("support/shaders.partial"))
    }

    @Test func needsSteamForADownload() async throws {
        try box.write("", to: "steamapps/common/Team Fortress 2/tf/x")
        let game = try #require(try realCatalog().game("tf2"))
        await #expect(throws: Valve32Error("Start Steam and sign in first.")) { try await olderFiles().setUp(game) { _ in } }
    }

    @Test func readsTheVersionOfTheServers() {
        #expect(OlderFiles.version(in: Data(#"{"response":{"success":true,"required_version":11345315}}"#.utf8)) == "11345315")
        #expect(OlderFiles.version(in: Data(#"{"response":{"success":false}}"#.utf8)) == nil)
    }

    @Test func removesOnlyItsOwnDepot() throws {
        let content = "Steam.AppBundle/Steam/Contents/MacOS/steamapps/content/app_240/"
        for name in ["depot_241/x", "state_240_241.patch", "depot_5/x"] { try box.write("", to: content + name) }
        let steam = Steam(root: box.url)
        steam.removeDepot(app: 240, depot: 241)
        #expect(!box.has(content + "depot_241") && !box.has(content + "state_240_241.patch") && box.has(content + "depot_5/x"))
        steam.removeDepot(app: 240, depot: 5)
        #expect(!box.has(content))
    }

    @Test func placesGoldSrcServerCheckFiles() throws {
        let catalog = try realCatalog()
        let gameFolder = box.url.appending(path: "Half-Life")
        try box.write("mac", to: "Half-Life/valve/cl_dlls/particleman.dylib")
        #expect(!OlderFiles.hasGoldSrcFiles(in: gameFolder, catalog: catalog))
        #expect(OlderFiles.missingGoldSrcFiles(in: gameFolder, catalog: catalog).count == 2)

        try box.write("exe", to: "depot2/hl.exe")
        try box.write("dll", to: "depot2/valve/cl_dlls/particleman.dll")
        try box.write("extra", to: "depot2/unused.dll")
        try OlderFiles.placeGoldSrcFiles(from: box.url.appending(path: "depot2"),
                                         files: catalog.goldsrcFiles.depots[0].files, into: gameFolder)
        #expect(try box.read("Half-Life/hl.exe") == "exe")
        #expect(try box.read("Half-Life/valve/cl_dlls/particleman.dll") == "dll")
        #expect(!box.has("Half-Life/unused.dll"))
        #expect(OlderFiles.missingGoldSrcFiles(in: gameFolder, catalog: catalog).count == 1)

        try box.write("sh", to: "depot8/hl.sh")
        try box.write("so", to: "depot8/valve/cl_dlls/particleman.so")
        try OlderFiles.placeGoldSrcFiles(from: box.url.appending(path: "depot8"),
                                         files: catalog.goldsrcFiles.depots[1].files, into: gameFolder)
        #expect(try box.read("Half-Life/hl.sh") == "sh")
        #expect(try box.read("Half-Life/valve/cl_dlls/particleman.so") == "so")
        #expect(try box.read("Half-Life/valve/cl_dlls/particleman.dylib") == "mac")
        #expect(OlderFiles.hasGoldSrcFiles(in: gameFolder, catalog: catalog))
    }

    @Test func readsHowADepotDownloadEnds() throws {
        let depot = try realCatalog().olderFiles.data
        let done = "[2026-12-27 10:00:00] Depot download complete : \"/x/app_240/depot_241\" (manifest 6310444888016651523) \n"
        #expect(DepotDownload.outcome(in: "Depot download complete : \"/x/depot_232332\" (manifest 1)", depot: depot) == nil)
        #expect(DepotDownload.outcome(in: "a\n" + done, depot: depot) == .complete)
        #expect(DepotDownload.outcome(in: "Depot download failed : Manifest not available (Access Denied) ", depot: depot) == .failed("Manifest not available (Access Denied)"))
        let latest = GameCatalog.Depot(depot: 2, manifest: "", bytes: 50_000_000)
        let latestDone = "[2026-12-29 15:16:07] Depot download complete : \"/x/app_70/depot_2\" (manifest 724247850320422500) \n"
        #expect(DepotDownload.outcome(in: "Depot download complete : \"/x/app_70/depot_8\" (manifest 1)", depot: latest) == nil)
        #expect(DepotDownload.outcome(in: latestDone, depot: latest) == .complete)
    }
}

struct ReportTests {
    @Test func takesOutWhoThePlayerIs() {
        let text = "/Users/jane/x jane Jane Doe [U:1:42] 76561190000000001 STEAM_0:1:21 janet"
        #expect(ProblemReport.redact(text, home: "/Users/jane", user: "jane", fullName: "Jane Doe")
            == "~/x <user> <user> <steam id> <steam id> <steam id> janet")
    }

    @Test func hidesPasswords() {
        #expect(ProblemReport.redact(#"+password abc +map x "rcon_password" "a b" +sv_setsteamaccount 12AB -novid"#)
            == #"+password <hidden> +map x "rcon_password" <hidden> +sv_setsteamaccount <hidden> -novid"#)
        let typed = GameSettings(extraArguments: #"+password "my long secret" -x"#)
        #expect(ProblemReport.redact(ProblemReport.line(typed.arguments)) == "+password <hidden> -x")
    }

    @Test func comparesVersions() throws {
        let versions = try ["0.9.9", "1.0.0-dev", "v1.0.0", "1.0.1", "1.10.0"].map { try #require(SemanticVersion($0)) }
        #expect(versions == versions.shuffled().sorted())
        #expect(SemanticVersion("latest") == nil && SemanticVersion("1.2") == nil)
        let answer = Data(#"{"tag_name":"v1.0.0","html_url":"https://github.com/vakesz/Valve32-MacOS/releases/tag/v1.0.0"}"#.utf8)
        #expect(UpdateCheck.release(in: answer, newerThan: versions[0])?.version == versions[2])
        #expect(UpdateCheck.release(in: answer, newerThan: versions[2]) == nil)
    }
}

/// Needs Steam, signed in to an account that owns Counter-Strike: Source, and downloads 65 MB:
/// `VALVE32_STEAM_TESTS=1 swift test --package-path src/hub --filter RealSteam`
@Suite(.enabled(if: ProcessInfo.processInfo.environment["VALVE32_STEAM_TESTS"] != nil))
struct RealSteamTests {
    @Test func downloadsTheOlderPrograms() async throws {
        let files = try realCatalog().olderFiles
        let folder = try await DepotDownload(steam: Steam(), app: files.appID, depot: files.programs, patience: .seconds(90)).run { _ in }
        defer { Steam().removeDepot(app: files.appID, depot: files.programs.depot) }
        #expect(FileManager.default.fileExists(atPath: folder.appending(path: "cstrike/bin/client.dylib").path))
        #expect(GameLaunch.isIntel32(folder.appending(path: "hl2_osx")))
    }
}
