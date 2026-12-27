import Foundation

/// A version such as 1.2.3 or v1.2.3. A test version (1.2.3-dev) counts as older than 1.2.3.
public struct SemanticVersion: Comparable, Sendable, CustomStringConvertible {
    let numbers: [Int]
    let suffix: String

    public init?(_ text: String) {
        let parts = (text.hasPrefix("v") ? text.dropFirst() : text[...]).split(separator: "-", maxSplits: 1)
        guard let first = parts.first else { return nil }
        let numbers = first.split(separator: ".", omittingEmptySubsequences: false).map { Int($0) }
        guard numbers.count == 3, !numbers.contains(nil) else { return nil }
        self.numbers = numbers.compactMap { $0 }
        suffix = parts.count > 1 ? String(parts[1]) : ""
    }

    public var description: String { numbers.map(String.init).joined(separator: ".") + (suffix.isEmpty ? "" : "-\(suffix)") }

    public static func < (a: Self, b: Self) -> Bool {
        if a.numbers != b.numbers { return a.numbers.lexicographicallyPrecedes(b.numbers) }
        if a.suffix.isEmpty != b.suffix.isEmpty { return b.suffix.isEmpty }
        return a.suffix < b.suffix
    }
}

/// Asks GitHub for the newest release.
public enum UpdateCheck {
    public struct Release: Equatable, Sendable {
        public let version: SemanticVersion
        public let page: URL
    }
    static let address = URL(string: "https://api.github.com/repos/vakesz/Valve32-MacOS/releases/latest")!

    /// The newest release, if it is newer than `current`.
    public static func newerRelease(than current: SemanticVersion) async throws -> Release? {
        var request = URLRequest(url: address, timeoutInterval: 10)
        request.setValue("Valve32", forHTTPHeaderField: "User-Agent")
        request.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
        let (data, response) = try await URLSession.shared.data(for: request)
        guard (response as? HTTPURLResponse)?.statusCode == 200 else { throw Valve32Error("GitHub did not answer the question for updates.") }
        return release(in: data, newerThan: current)
    }

    static func release(in data: Data, newerThan current: SemanticVersion) -> Release? {
        struct Answer: Decodable { let tag_name: String, html_url: URL }
        guard let answer = try? JSONDecoder().decode(Answer.self, from: data), let version = SemanticVersion(answer.tag_name),
              answer.html_url.scheme == "https", answer.html_url.host() == "github.com", version > current else { return nil }
        return Release(version: version, page: answer.html_url)
    }
}
