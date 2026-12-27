// valve32: the developer's command. Players use the app.
import Foundation
import Valve32Kit

let usage = """
    valve32 list                                  every game, its state and its id
    valve32 run [options] <id> [arguments...]     start a game in place of this command
        --log <file>       write what it prints there ("-": to the terminal)
        --overlay          with Steam's overlay (Shift+Tab)
        --trace <names>    print the calls of these functions
        -v                 print more
    valve32 check <id>                            which functions the game imports that are missing
    valve32 logs <id>                             follow the log of a game
    valve32 selftest [gl]                         check the engine; gl: its OpenGL code too

    VALVE32_ENGINE=<path> uses another engine than the one in build/Valve32.app.
    """

func fail(_ message: String) -> Never {
    FileHandle.standardError.write(Data("valve32: \(message)\n".utf8))
    exit(1)
}

/// Runs a program until it ends and returns all it printed.
func output(of program: URL, _ arguments: [String], in folder: URL? = nil) throws -> String {
    let process = Process(), pipe = Pipe()
    process.executableURL = program
    process.arguments = arguments
    if let folder { process.currentDirectoryURL = folder }
    process.standardOutput = pipe
    process.standardError = pipe
    try process.run()
    let data = pipe.fileHandleForReading.readDataToEndOfFile()
    process.waitUntilExit()
    return String(bytes: data, encoding: .utf8) ?? ""
}

func replace(with program: String, _ arguments: [String]) -> Never {
    execv(program, ([program] + arguments).map { strdup($0) } + [nil])
    fail("cannot start \(program): \(String(cString: strerror(errno)))")
}

struct Command {
    let paths: AppPaths
    let catalog: GameCatalog
    let library = GameLibrary(steam: Steam())

    func game(_ id: String?) -> Game {
        guard let id else { fail("which game? See valve32 list") }
        guard let game = catalog.game(id) else { fail("no game \(id). See valve32 list") }
        return game
    }

    func folder(of game: Game) -> URL {
        guard let folder = library.folder(of: game) else { fail("\(game.name) is not installed") }
        return folder
    }

    func list() {
        for game in catalog.games {
            let state = switch library.state(of: game) {
            case .notInstalled: "-"
            case .downloading(let part), .paused(let part): "downloading" + (part.map { " \(Int($0 * 100))%" } ?? "")
            case .needsSetup: "needs setup"
            case .ready: "ready"
            }
            print(game.id.padding(toLength: 11, withPad: " ", startingAt: 0), state.padding(toLength: 17, withPad: " ", startingAt: 0), game.name)
        }
    }

    func run(_ words: [String]) throws -> Never {
        var words = words[...], options: [String] = [], log: String?, settings = GameSettings()
        while let option = words.first, option.hasPrefix("-") {
            words.removeFirst()
            switch option {
            case "-v": options.append("-v")
            case "--overlay": settings.showsOverlay = true
            case "--trace", "--log":
                guard let value = words.popFirst() else { fail("\(option) needs a value") }
                if option == "--log" { log = value } else { options += ["--trace", value] }
            default: fail("run: unknown option \(option)")
            }
        }
        let game = game(words.popFirst()), folder = folder(of: game)
        let launch = try GameLaunch(game, in: folder, engine: paths.engine, settings: settings, engineOptions: options, extra: Array(words))
        try GameLaunch.prepare(game, in: folder, catalog: catalog)
        let file = log == "-" ? nil : log.map { URL(filePath: $0) } ?? paths.log(of: game)
        FileHandle.standardError.write(Data("valve32: running \(game.name) (log: \(file?.path ?? "here"))\n".utf8))
        try launch.replaceThisProgram(log: file)
    }

    func check(_ id: String?) throws {
        let game = game(id), folder = folder(of: game)
        let launch = try GameLaunch(game, in: folder, engine: paths.engine)
        let text = try output(of: paths.engine, ["-v"] + launch.arguments.prefix(2) + ["--deps", launch.arguments[2]], in: folder)
        let missing = Set(text.matches(of: #/unresolved (_\S+) /#).map { String($0.1) }).sorted()
        print("\(game.name): \(missing.count) imported functions are missing (only a problem if they are called)")
        missing.forEach { print("    \($0)") }
    }

    func selftest(_ words: [String]) {
        guard words.isEmpty || words == ["gl"] else { fail("selftest: only gl can follow") }
        let library = paths.engine.deletingLastPathComponent().appending(path: "guest/selftest.dylib").path
        replace(with: paths.engine.path, (words.isEmpty ? [] : ["--selftest-gl"]) + ["--selftest", library])
    }
}

do {
    let paths = try AppPaths.current()
    let command = Command(paths: paths, catalog: try GameCatalog(contentsOf: paths.catalog))
    let words = Array(CommandLine.arguments.dropFirst())
    switch words.first {
    case "list": command.list()
    case "run": try command.run(Array(words.dropFirst()))
    case "check": try command.check(words.dropFirst().first)
    case "logs": replace(with: "/usr/bin/tail", ["-n", "40", "-f", paths.log(of: command.game(words.dropFirst().first)).path])
    case "selftest": command.selftest(Array(words.dropFirst()))
    case nil, "help", "-h", "--help": print(usage)
    default: fail("unknown command \(words[0]). See valve32 help")
    }
} catch {
    fail(error.localizedDescription)
}
