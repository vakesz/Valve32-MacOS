import SwiftUI

struct SettingsView: View {
    @Environment(HubModel.self) private var model
    @AppStorage(Defaults.checksForUpdates) private var checksForUpdates = true

    var body: some View {
        Form {
            Section {
                Toggle(isOn: $checksForUpdates) {
                    Text("Look for new versions")
                    Text("Asks GitHub when Valve32 opens.")
                }
                .onChange(of: checksForUpdates) { model.checkForUpdate() }
            }
            Section("Support") {
                Text("Valve32 is free and open source. If you find it useful, you can support ongoing development and maintenance.")
                    .font(.callout).foregroundStyle(.secondary)
                Link("Sponsor on GitHub", destination: Links.githubSponsors)
                Link("Support on Ko-fi", destination: Links.kofi)
            }
            Section("About") {
                LabeledContent("Version", value: HubModel.version)
                LabeledContent("License", value: "GNU GPL, version 3 or later")
                Link("Valve32 on GitHub", destination: Links.project)
                Text("Built on mac32 by Boris Khesin. Not made or endorsed by Valve or Apple. Valve32 includes no games: they come from Steam, which checks that you own them.")
                    .font(.callout).foregroundStyle(.secondary)
            }
        }
        .formStyle(.grouped)
        .frame(width: 460)
        .fixedSize(horizontal: false, vertical: true)
    }
}
