import AppKit
import Valve32Kit

/// A small app on the desktop that starts one game through this copy of Valve32. Only made when the player asks.
@MainActor
enum Shortcut {
    private static let prefix = "com.vakesz.valve32.shortcut."

    static func make(for game: Game, picture: NSImage?, in desktop: URL = .desktopDirectory) throws -> URL {
        guard let hub = Bundle.main.executableURL else { throw Valve32Error("Valve32 cannot find itself.") }
        let files = FileManager.default
        let name = game.name.replacingOccurrences(of: ":", with: "")
        let app = desktop.appending(path: "\(name).app")
        let isThere = files.fileExists(atPath: app.path)
        // Only what Valve32 made is replaced.
        if isThere, Bundle(url: app)?.bundleIdentifier?.hasPrefix(prefix) != true {
            throw Valve32Error("There already is something called \(name) on the desktop. Rename or remove it first.")
        }
        // Made and signed elsewhere: Finder marks what appears on the desktop, which codesign refuses.
        let work = files.temporaryDirectory.appending(path: UUID().uuidString)
        defer { try? files.removeItem(at: work) }
        let made = work.appending(path: app.lastPathComponent), contents = made.appending(path: "Contents")
        for folder in ["MacOS", "Resources"] {
            try files.createDirectory(at: contents.appending(path: folder), withIntermediateDirectories: true)
        }
        let quoted = hub.path.replacingOccurrences(of: "'", with: "'\\''")
        let start = contents.appending(path: "MacOS/start")
        try Data("#!/bin/sh\nexec '\(quoted)' \(DirectStart.option) \(game.id)\n".utf8).write(to: start)
        try files.setAttributes([.posixPermissions: 0o755], ofItemAtPath: start.path)
        try icon(picture).write(to: contents.appending(path: "Resources/Icon.icns"))
        let info: [String: Any] = ["CFBundleIdentifier": prefix + game.id, "CFBundleName": game.name, "CFBundleExecutable": "start",
                                   "CFBundleIconFile": "Icon", "CFBundlePackageType": "APPL", "CFBundleShortVersionString": "1.0"]
        try PropertyListSerialization.data(fromPropertyList: info, format: .xml, options: 0).write(to: contents.appending(path: "Info.plist"))

        let sign = Process()
        sign.executableURL = URL(filePath: "/usr/bin/codesign")
        sign.arguments = ["--force", "--sign", "-", made.path]
        sign.standardError = FileHandle.nullDevice
        try sign.run()
        sign.waitUntilExit()
        if isThere { try files.removeItem(at: app) }
        try files.moveItem(at: made, to: app)
        return app
    }

    /// The game's picture in the shape of a Mac icon, or the icon of Valve32.
    private static func icon(_ picture: NSImage?) throws -> Data {
        guard let picture else {
            guard let own = Bundle.main.url(forResource: "AppIcon", withExtension: "icns") else { throw Valve32Error("The icon is missing.") }
            return try Data(contentsOf: own)
        }
        let data = NSMutableData()
        guard let target = CGImageDestinationCreateWithData(data, "com.apple.icns" as CFString, 3, nil) else { throw Valve32Error("The icon could not be made.") }
        for size in [512, 256, 128] {
            guard let context = CGContext(data: nil, width: size, height: size, bitsPerComponent: 8, bytesPerRow: 0,
                                          space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { continue }
            let edge = CGFloat(size), box = CGRect(x: 0, y: 0, width: edge, height: edge).insetBy(dx: edge * 0.098, dy: edge * 0.098)
            context.addPath(CGPath(roundedRect: box, cornerWidth: edge * 0.18, cornerHeight: edge * 0.18, transform: nil))
            context.clip()
            context.interpolationQuality = .high
            let height = box.width * picture.size.height / picture.size.width       // wide enough, and cut at top and bottom
            let place = CGRect(x: box.minX, y: box.midY - height / 2, width: box.width, height: height)
            if let image = picture.cgImage(forProposedRect: nil, context: nil, hints: nil) { context.draw(image, in: place) }
            if let image = context.makeImage() { CGImageDestinationAddImage(target, image, nil) }
        }
        guard CGImageDestinationFinalize(target) else { throw Valve32Error("The icon could not be made.") }
        return data as Data
    }
}
