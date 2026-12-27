import AppKit
import Valve32Kit

/// Pictures of the games: those Steam has on this Mac, or else from Valve's image server. None come with Valve32.
@MainActor
final class Artwork {
    enum Kind: String {
        case hero = "library_hero.jpg", logo = "logo.png", capsule = "library_600x900.jpg"
    }

    static let shared = Artwork()
    private var loaded: [String: Task<NSImage?, Never>] = [:]
    private let session: URLSession = {
        let configuration = URLSessionConfiguration.ephemeral
        configuration.urlCache = URLCache(memoryCapacity: 0, diskCapacity: 100_000_000,
                                          directory: .cachesDirectory.appending(path: "Valve32/Artwork"))
        configuration.requestCachePolicy = .returnCacheDataElseLoad
        configuration.timeoutIntervalForRequest = 15
        return URLSession(configuration: configuration)
    }()

    func image(_ kind: Kind, of appID: Int) async -> NSImage? {
        let key = "\(appID)/\(kind.rawValue)"
        if let task = loaded[key] { return await task.value }
        let session = session
        let task = Task<NSImage?, Never> {
            if let file = Self.steamsCopy(of: kind, appID), let image = NSImage(contentsOf: file) { return image }
            guard let address = URL(string: "https://cdn.cloudflare.steamstatic.com/steam/apps/\(key)"),
                  let (data, response) = try? await session.data(from: address),
                  (response as? HTTPURLResponse)?.statusCode == 200 else { return nil }
            return NSImage(data: data)
        }
        loaded[key] = task
        let image = await task.value
        if image == nil { loaded[key] = nil }       // offline perhaps: ask again next time
        return image
    }

    private static func steamsCopy(of kind: Kind, _ appID: Int) -> URL? {
        let folder = Steam().root.appending(path: "appcache/librarycache/\(appID)")
        let files = FileManager.default.enumerator(at: folder, includingPropertiesForKeys: nil)
        while let file = files?.nextObject() as? URL {
            if file.lastPathComponent == kind.rawValue { return file }
        }
        return nil
    }
}
