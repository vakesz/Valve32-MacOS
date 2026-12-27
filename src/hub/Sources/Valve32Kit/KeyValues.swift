import Foundation

/// Valve's text format for settings (`.vdf`, `.acf`): quoted names with a quoted value or a block.
public struct KeyValues: Equatable, Sendable {
    public private(set) var value: String?
    public private(set) var children: [(key: String, node: KeyValues)] = []

    public static func == (a: KeyValues, b: KeyValues) -> Bool {
        a.value == b.value && a.children.map(\.key) == b.children.map(\.key) && a.children.map(\.node) == b.children.map(\.node)
    }

    /// The first child of that name. Steam does not care about upper and lower case, and mixes them.
    public subscript(key: String) -> KeyValues? {
        children.first { $0.key.caseInsensitiveCompare(key) == .orderedSame }?.node
    }

    public func string(_ key: String) -> String? { self[key]?.value }
    public func int(_ key: String) -> Int64? { string(key).flatMap(Int64.init) }

    /// Reads as far as the text makes sense: Steam may be writing the file at this moment.
    public init(parsing text: String) {
        var scanner = Scanner(bytes: Array(text.utf8))
        self = scanner.block()
    }

    public init?(contentsOf url: URL) {
        guard let data = try? Data(contentsOf: url) else { return nil }
        self.init(parsing: String(bytes: data, encoding: .utf8) ?? "")
    }

    private init() {}
    private init(value: String) { self.value = value }

    private struct Scanner {
        enum Token { case word(String), open, close }
        let bytes: [UInt8]
        var at = 0
        var depth = 0

        mutating func next() -> Token? {
            while at < bytes.count {
                switch bytes[at] {
                case UInt8(ascii: " "), 9, 10, 13: at += 1
                case UInt8(ascii: "/") where at + 1 < bytes.count && bytes[at + 1] == UInt8(ascii: "/"):
                    while at < bytes.count, bytes[at] != 10 { at += 1 }
                case UInt8(ascii: "{"): at += 1; return .open
                case UInt8(ascii: "}"): at += 1; return .close
                case UInt8(ascii: "\""): return quoted()
                default: return bare()
                }
            }
            return nil
        }

        private mutating func quoted() -> Token? {
            at += 1
            var word: [UInt8] = []
            while at < bytes.count, bytes[at] != UInt8(ascii: "\"") {
                if bytes[at] == UInt8(ascii: "\\"), at + 1 < bytes.count { at += 1 }
                word.append(bytes[at])
                at += 1
            }
            guard at < bytes.count else { return nil }
            at += 1
            return .word(String(bytes: word, encoding: .utf8) ?? "")
        }

        private mutating func bare() -> Token {
            let ends = Set(" \t\r\n{}\"".utf8)
            let start = at
            while at < bytes.count, !ends.contains(bytes[at]) { at += 1 }
            return .word(String(bytes: bytes[start..<at], encoding: .utf8) ?? "")
        }

        mutating func block() -> KeyValues {
            var result = KeyValues()
            depth += 1
            defer { depth -= 1 }
            while case .word(let key)? = next() {
                switch next() {
                case .word(let value): result.children.append((key, KeyValues(value: value)))
                case .open where depth < 64: result.children.append((key, block()))
                default: return result
                }
            }
            return result
        }
    }
}
