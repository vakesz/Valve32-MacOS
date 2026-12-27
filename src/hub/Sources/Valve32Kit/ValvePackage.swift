import Foundation

/// Reads files out of one of Valve's packages (`name_dir.vpk` with `name_000.vpk` and so on).
struct ValvePackage {
    struct Entry: Equatable {
        let path: String
        let checksum: UInt32
        /// The start of the file, kept in the directory itself.
        let preload: Range<Int>
        /// Which package holds the rest, or 0x7fff for the directory itself.
        let archive: UInt16
        let offset: Int, length: Int
    }

    let entries: [Entry]
    private let directory: URL
    private let data: Data
    private let bodyStart: Int

    init(directory: URL) throws {
        self.directory = directory
        data = try Data(contentsOf: directory, options: .mappedIfSafe)
        var reader = Reader(data: data)
        guard try reader.number(UInt32.self) == 0x55aa_1234 else { throw Self.damaged(directory) }
        let version = try reader.number(UInt32.self)
        let treeSize = Int(try reader.number(UInt32.self))
        guard version == 1 || version == 2 else { throw Self.damaged(directory) }
        if version == 2 { reader.at += 16 }
        bodyStart = reader.at + treeSize

        var found: [Entry] = []
        while case let type = try reader.text(), !type.isEmpty {
            while case let folder = try reader.text(), !folder.isEmpty {
                while case let name = try reader.text(), !name.isEmpty {
                    let checksum = try reader.number(UInt32.self)
                    let preload = Int(try reader.number(UInt16.self))
                    let archive = try reader.number(UInt16.self)
                    let offset = Int(try reader.number(UInt32.self)), length = Int(try reader.number(UInt32.self))
                    guard try reader.number(UInt16.self) == 0xffff, reader.at + preload <= data.count else { throw Self.damaged(directory) }
                    // A single space stands for "none".
                    let file = type == " " ? name : "\(name).\(type)"
                    found.append(Entry(path: folder == " " ? file : "\(folder)/\(file)", checksum: checksum,
                                       preload: reader.at ..< reader.at + preload, archive: archive, offset: offset, length: length))
                    reader.at += preload
                }
            }
        }
        entries = found
    }

    /// Writes the files below `folder` of the package to the same paths below `target`.
    func extract(folder: String, to target: URL) throws -> Int {
        let wanted = entries.filter { $0.path.hasPrefix(folder + "/") }
        var archives: [UInt16: Data] = [:]
        for entry in wanted {
            // The path comes from a file: it must not lead out of the target.
            guard !entry.path.split(separator: "/", omittingEmptySubsequences: false).contains(where: { $0 == ".." || $0.isEmpty }) else {
                throw Self.damaged(directory)
            }
            var content = data.subdata(in: entry.preload)
            if entry.length > 0 {
                let isInside = entry.archive == 0x7fff
                if archives[entry.archive] == nil {
                    archives[entry.archive] = isInside ? data : try Data(contentsOf: archive(entry.archive), options: .mappedIfSafe)
                }
                let start = entry.offset + (isInside ? bodyStart : 0)
                guard let body = archives[entry.archive], start + entry.length <= body.count else { throw Self.damaged(directory) }
                content += body.subdata(in: start ..< start + entry.length)
            }
            guard Self.checksum(content) == entry.checksum else { throw Self.damaged(directory) }
            let file = target.appending(path: entry.path)
            try FileManager.default.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
            try content.write(to: file)
        }
        return wanted.count
    }

    private func archive(_ number: UInt16) -> URL {
        let stem = directory.lastPathComponent.replacingOccurrences(of: "_dir.vpk", with: "")
        return directory.deletingLastPathComponent().appending(path: "\(stem)_\(String(format: "%03d", number)).vpk")
    }

    private static func damaged(_ file: URL) -> Valve32Error { Valve32Error("\(file.lastPathComponent) is damaged or incomplete.") }

    private static let table: [UInt32] = (0..<256).map { byte in
        (0..<8).reduce(UInt32(byte)) { value, _ in value & 1 == 1 ? value >> 1 ^ 0xedb8_8320 : value >> 1 }
    }
    /// CRC-32, as in zip files.
    static func checksum(_ data: Data) -> UInt32 {
        ~data.reduce(~UInt32(0)) { $0 >> 8 ^ table[Int(($0 ^ UInt32($1)) & 0xff)] }
    }

    private struct Reader {
        let data: Data
        var at = 0

        mutating func number<T: FixedWidthInteger>(_: T.Type) throws -> T {
            let size = MemoryLayout<T>.size
            guard at + size <= data.count else { throw Valve32Error("A package of the game ends too early.") }
            defer { at += size }
            return (0..<size).reduce(T(0)) { $0 | T(truncatingIfNeeded: Int(data[at + $1])) << T($1 * 8) }
        }

        mutating func text() throws -> String {
            guard at < data.count, let end = data[at...].firstIndex(of: 0) else { throw Valve32Error("A package of the game ends too early.") }
            defer { at = end + 1 }
            return String(bytes: data[at..<end], encoding: .utf8) ?? ""
        }
    }
}
