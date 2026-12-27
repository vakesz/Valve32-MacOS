import AppKit
import Valve32Kit

/// Pictures of the games: those Steam has on this Mac, or else from Valve's image server. None come with Valve32.
@MainActor
final class Artwork {
    enum Kind: String, Sendable {
        case hero = "library_hero.jpg", logo = "logo.png", capsule = "library_600x900.jpg"
    }

    static let shared = Artwork()
    private var images: [String: NSImage] = [:]
    private var loading: [String: Task<Data?, Never>] = [:]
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
        if let image = images[key] { return image }
        let session = session
        let task = loading[key] ?? Task.detached {
            if let file = Self.steamsCopy(of: kind, appID), let data = try? Data(contentsOf: file) { return data }
            guard let address = URL(string: "https://cdn.cloudflare.steamstatic.com/steam/apps/\(key)"),
                  let (data, response) = try? await session.data(from: address),
                  (response as? HTTPURLResponse)?.statusCode == 200 else { return nil }
            return data
        }
        loading[key] = task
        let data = await task.value
        loading[key] = nil
        if images[key] == nil { images[key] = data.flatMap(NSImage.init(data:)) }
        return images[key]      // none: offline perhaps, so the next call asks again
    }

    private nonisolated static func steamsCopy(of kind: Kind, _ appID: Int) -> URL? {
        let folder = Steam().root.appending(path: "appcache/librarycache/\(appID)")
        let files = FileManager.default.enumerator(at: folder, includingPropertiesForKeys: nil)
        while let file = files?.nextObject() as? URL {
            if file.lastPathComponent == kind.rawValue { return file }
        }
        return nil
    }
}
