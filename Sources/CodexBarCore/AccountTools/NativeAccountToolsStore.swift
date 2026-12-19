#if canImport(Darwin)
import Darwin
#elseif canImport(Glibc)
import Glibc
#elseif canImport(Musl)
import Musl
#endif
import Foundation

public struct CodexNamedCachedState: Codable, Equatable, Sendable {
    public var quota: CodexNamedQuota?
    public var activity: CodexAccountActivity?
    public var activityFetchedAt: Date?
    public var activitySource: String?

    public init(
        quota: CodexNamedQuota? = nil,
        activity: CodexAccountActivity? = nil,
        activityFetchedAt: Date? = nil,
        activitySource: String? = nil)
    {
        self.quota = quota
        self.activity = activity
        self.activityFetchedAt = activityFetchedAt
        self.activitySource = activitySource
    }
}

public struct NativeAccountToolsDocument: Codable, Sendable {
    public var version = 1
    public var discoveryEnabled = false
    public var selectedFileName: String?
    public var showFileNames = false
    public var accountOrder: [String] = []
    public var codexExecutable = "codex"
    public var codexModel = ""
    public var accounts: [String: CodexNamedCachedState] = [:]
    public var warmups: [String: NativeWarmupRecord] = [:]
    public var agyExecutable = "agy"
    public var agyCredentialFile = ""
    public var agyGeminiModel = ""
    public var agyThirdPartyModel = ""
    public var agyArgonModel = ""
    public var agyRecordKeys: [String: String] = [:]

    public init() {}

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        self.version = try container.decode(Int.self, forKey: .version)
        self.discoveryEnabled = try container.decode(Bool.self, forKey: .discoveryEnabled)
        self.selectedFileName = try container.decodeIfPresent(String.self, forKey: .selectedFileName)
        self.showFileNames = try container.decode(Bool.self, forKey: .showFileNames)
        self.accountOrder = try container.decodeIfPresent([String].self, forKey: .accountOrder) ?? []
        self.codexExecutable = try container.decode(String.self, forKey: .codexExecutable)
        self.codexModel = try container.decode(String.self, forKey: .codexModel)
        self.accounts = try container.decode([String: CodexNamedCachedState].self, forKey: .accounts)
        self.warmups = try container.decode([String: NativeWarmupRecord].self, forKey: .warmups)
        self.agyExecutable = try container.decode(String.self, forKey: .agyExecutable)
        self.agyCredentialFile = try container.decode(String.self, forKey: .agyCredentialFile)
        self.agyGeminiModel = try container.decode(String.self, forKey: .agyGeminiModel)
        self.agyThirdPartyModel = try container.decode(String.self, forKey: .agyThirdPartyModel)
        self.agyArgonModel = try container.decodeIfPresent(String.self, forKey: .agyArgonModel) ?? ""
        self.agyRecordKeys = try container.decode([String: String].self, forKey: .agyRecordKeys)
    }

    public mutating func prune(now: Date) {
        let oldest = now.addingTimeInterval(-30 * 86400)
        self.accounts = self.accounts.compactMapValues { record in
            var record = record
            if let date = record.quota?.fetchedAt, date < oldest || date > now.addingTimeInterval(60) {
                record.quota = nil
            }
            if let date = record.activityFetchedAt, date < oldest || date > now.addingTimeInterval(60) {
                record.activity = nil
                record.activityFetchedAt = nil
                record.activitySource = nil
            }
            if record.activityFetchedAt == nil { record.activity = nil }
            return record.quota == nil && record.activity == nil ? nil : record
        }
        if self.accounts.count > CodexNamedAccountDiscovery.maximumAccounts {
            let recent = self.accounts.sorted {
                max($0.value.quota?.fetchedAt ?? .distantPast, $0.value.activityFetchedAt ?? .distantPast) >
                    max($1.value.quota?.fetchedAt ?? .distantPast, $1.value.activityFetchedAt ?? .distantPast)
            }.prefix(CodexNamedAccountDiscovery.maximumAccounts)
            self.accounts = Dictionary(uniqueKeysWithValues: recent.map { ($0.key, $0.value) })
        }
    }
}

public protocol NativeAccountToolsStoring: Sendable {
    func load() throws -> NativeAccountToolsDocument
    func save(_ document: NativeAccountToolsDocument) throws
}

public enum NativeAccountToolsStorageError: LocalizedError {
    case invalid
    public var errorDescription: String? {
        "Account tools state is unavailable. No schedules will run; repair the state file before retrying."
    }
}

public struct FileNativeAccountToolsStore: NativeAccountToolsStoring {
    public let fileURL: URL

    public init(fileURL: URL) {
        self.fileURL = fileURL
    }

    public func load() throws -> NativeAccountToolsDocument {
        let manager = FileManager.default
        let attributes: [FileAttributeKey: Any]
        do {
            attributes = try manager.attributesOfItem(atPath: self.fileURL.path)
        } catch {
            if (error as NSError).code == NSFileReadNoSuchFileError { return NativeAccountToolsDocument() }
            throw NativeAccountToolsStorageError.invalid
        }
        guard attributes[.type] as? FileAttributeType == .typeRegular,
              let size = attributes[.size] as? NSNumber, size.intValue <= 8 * 1024 * 1024
        else { throw NativeAccountToolsStorageError.invalid }
        let document = try JSONDecoder().decode(
            NativeAccountToolsDocument.self,
            from: Data(contentsOf: self.fileURL))
        guard document.version == 1, document.accounts.count <= CodexNamedAccountDiscovery.maximumAccounts,
              document.warmups.count <= CodexNamedAccountDiscovery.maximumAccounts,
              document.warmups.keys.allSatisfy(Self.isIdentityKey),
              document.accounts.keys.allSatisfy(Self.isIdentityKey),
              Self.isValidAccountOrder(document.accountOrder),
              document.selectedFileName.map({ $0.isEmpty || Self.isFileName($0) }) ?? true
        else { throw NativeAccountToolsStorageError.invalid }
        return document
    }

    public func save(_ document: NativeAccountToolsDocument) throws {
        guard document.version == 1, document.accounts.count <= CodexNamedAccountDiscovery.maximumAccounts,
              document.warmups.count <= CodexNamedAccountDiscovery.maximumAccounts,
              document.accounts.keys.allSatisfy(Self.isIdentityKey),
              document.warmups.keys.allSatisfy(Self.isIdentityKey),
              Self.isValidAccountOrder(document.accountOrder),
              document.selectedFileName.map({ $0.isEmpty || Self.isFileName($0) }) ?? true
        else {
            throw NativeAccountToolsStorageError.invalid
        }
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.sortedKeys]
        let data = try encoder.encode(document)
        guard data.count <= 8 * 1024 * 1024 else { throw NativeAccountToolsStorageError.invalid }
        var directories = [self.fileURL.deletingLastPathComponent()]
        while let last = directories.last, !FileManager.default.fileExists(atPath: last.path) {
            let parent = last.deletingLastPathComponent()
            guard parent != last, directories.count < 64 else { throw NativeAccountToolsStorageError.invalid }
            directories.append(parent)
        }
        try CredentialFileWriter.writePrivate(data, to: self.fileURL)
        // A successful claim must survive more than a process crash: flush the published file and
        // directory entries (including newly created parents) before allowing any quota-consuming send.
        let descriptor = open(self.fileURL.path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW)
        guard descriptor >= 0 else { throw NativeAccountToolsStorageError.invalid }
        defer { close(descriptor) }
        #if os(macOS)
        guard fcntl(descriptor, F_FULLFSYNC) == 0 else { throw NativeAccountToolsStorageError.invalid }
        #else
        guard fsync(descriptor) == 0 else { throw NativeAccountToolsStorageError.invalid }
        #endif
        for directory in directories {
            let directoryFD = open(directory.path, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW)
            guard directoryFD >= 0 else { throw NativeAccountToolsStorageError.invalid }
            let result = fsync(directoryFD)
            close(directoryFD)
            guard result == 0 else { throw NativeAccountToolsStorageError.invalid }
        }
    }

    private static func isIdentityKey(_ key: String) -> Bool {
        key.count == 64 && key.allSatisfy { "0123456789abcdef".contains($0) }
    }

    private static func isFileName(_ name: String) -> Bool {
        name.hasPrefix("auth") && name.hasSuffix(".json") &&
            !name.contains("/") && !name.contains("\\") &&
            !name.unicodeScalars.contains(where: CharacterSet.controlCharacters.contains)
    }

    private static func isValidAccountOrder(_ order: [String]) -> Bool {
        guard order.count <= CodexNamedAccountDiscovery.maximumAccounts else { return false }
        var seen = Set<String>()
        return order.allSatisfy { Self.isFileName($0) && seen.insert($0).inserted }
    }
}
