// swift-tools-version: 6.0

import PackageDescription

let package = Package(
    name: "Valve32",
    platforms: [.macOS(.v15)],
    products: [
        .executable(name: "Valve32Hub", targets: ["Valve32Hub"]),
        .executable(name: "valve32", targets: ["CLI"])
    ],
    targets: [
        // Steam, the game list, setting games up and starting them. No interface.
        .target(name: "Valve32Kit"),
        .executableTarget(name: "Valve32Hub", dependencies: ["Valve32Kit"]),
        .executableTarget(name: "CLI", dependencies: ["Valve32Kit"]),
        .testTarget(name: "Valve32KitTests", dependencies: ["Valve32Kit"])
    ]
)
