import SwiftUI
import Valve32Kit

@main
enum Main {
    @MainActor static func main() {
        let words = CommandLine.arguments
        if words.count == 3, words[1] == DirectStart.option {
            DirectStart.run(words[2])
        } else {
            HubApp.main()
        }
    }
}

struct HubApp: App {
    @State private var model = HubModel()

    var body: some Scene {
        Window("Valve32", id: "hub") {
            RootView()
                .environment(model)
                .frame(minWidth: 820, minHeight: 540)
        }
        .defaultSize(width: 1060, height: 720)
        .commands {
            SidebarCommands()
            CommandGroup(replacing: .newItem) {}
            GameCommands(model: model)
            CommandGroup(replacing: .help) {
                Link("Valve32 Help", destination: Links.project)
                Menu("Support Valve32") {
                    Link("GitHub Sponsors", destination: Links.githubSponsors)
                    Link("Ko-fi", destination: Links.kofi)
                }
                Button("Report a Problem…") { model.reportProblem() }.disabled(model.selected == nil)
            }
        }

        WindowGroup("Log", id: "log", for: String.self) { id in
            LogView(gameID: id.wrappedValue).environment(model)
        }
        .defaultSize(width: 820, height: 520)
        .commandsRemoved()

        Settings { SettingsView().environment(model) }
    }
}

enum Links {
    static let project = URL(string: "https://github.com/vakesz/Valve32-MacOS#readme")!
    static let newIssue = URL(string: "https://github.com/vakesz/Valve32-MacOS/issues/new")!
    static let githubSponsors = URL(string: "https://github.com/sponsors/vakesz")!
    static let kofi = URL(string: "https://ko-fi.com/vakesz")!
}

private struct GameCommands: Commands {
    let model: HubModel
    @Environment(\.openWindow) private var openWindow

    var body: some Commands {
        CommandMenu("Game") {
            if let game = model.selected {
                Button("Play \(game.name)") { model.play(game) }
                    .keyboardShortcut(.return)
                    .disabled(!model.canPlay(game))
                Divider()
                GameMenu(game: game, openLog: { openWindow(id: "log", value: $0) }).environment(model)
            }
            Divider()
            Button("Refresh") { model.refresh() }.keyboardShortcut("r")
        }
    }
}
