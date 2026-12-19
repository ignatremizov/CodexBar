#if canImport(Darwin)
import Darwin
#elseif canImport(Glibc)
import Glibc
#elseif canImport(Musl)
import Musl
#endif
import Foundation

/// A read-only selection, never a managed-account import or a system-account switch.
public struct CodexNamedAccount: Identifiable, Equatable, Sendable {
    public let id: String
    public let fileURL: URL
    public let fingerprint: String
    /// Hash of subject + workspace. Local claims bind a cache; they do not authorize a request.
    public let identityKey: String?

    public var fileName: String {
        self.fileURL.lastPathComponent
    }

    public var displayLabel: String {
        Self.displayLabel(forFileName: self.fileName)
    }

    public static func displayLabel(forFileName fileName: String) -> String {
        if fileName == "auth.json" { return "default" }
        var label = fileName
        if label.hasPrefix("auth-") { label.removeFirst(5) }
        if label.hasSuffix(".json") { label.removeLast(5) }
        return label.isEmpty ? fileName : label
    }

    public var environment: [String: String] {
        ["CODEX_HOME": self.fileURL.deletingLastPathComponent().path, "CODEX_AUTH_FILE": self.fileURL.path]
    }

    public init(fileURL: URL, fingerprint: String, identityKey: String?) {
        self.fileURL = fileURL.standardizedFileURL
        self.id = CodexAuthFingerprint.fingerprint(data: Data(self.fileURL.path.utf8))
        self.fingerprint = fingerprint
        self.identityKey = identityKey
    }
}

public enum CodexNamedAccountError: LocalizedError, Sendable {
    case unreadable
    case changed
    case unknownIdentity
    case expired
    case invalidResponse

    public var errorDescription: String? {
        switch self {
        case .unreadable: "The selected regular auth file is unavailable or invalid."
        case .changed: "Account credentials changed; the old result was discarded."
        case .unknownIdentity: "A ChatGPT account with a known subject and workspace is required."
        case .expired: "This account needs native Codex reauthentication. No credentials were refreshed."
        case .invalidResponse: "Codex returned unavailable or mismatched account quota."
        }
    }
}

public enum CodexNamedAccountDiscovery {
    public static let maximumAccounts = 256
    private static let maximumFileBytes = 1_048_576

    public static func discover(home: URL) throws -> [CodexNamedAccount] {
        guard CodexCredentialFileAccess.permits(home) else { throw CodexNamedAccountError.unreadable }
        let attributes = try FileManager.default.attributesOfItem(atPath: home.path)
        guard attributes[.type] as? FileAttributeType == .typeDirectory else {
            throw CodexNamedAccountError.unreadable
        }
        let urls = try FileManager.default.contentsOfDirectory(
            at: home,
            includingPropertiesForKeys: nil,
            options: [.skipsHiddenFiles])
        let candidates = urls.filter {
            $0.lastPathComponent.hasPrefix("auth") && $0.pathExtension == "json"
        }.sorted { $0.lastPathComponent < $1.lastPathComponent }
        guard candidates.count <= self.maximumAccounts else { throw CodexNamedAccountError.unreadable }
        return candidates.compactMap { try? self.read(fileURL: $0) }
    }

    public static func read(fileURL: URL) throws -> CodexNamedAccount {
        guard !fileURL.lastPathComponent.contains("\\"),
              !fileURL.path.unicodeScalars.contains(where: CharacterSet.controlCharacters.contains)
        else {
            throw CodexNamedAccountError.unreadable
        }
        let data = try self.readData(fileURL: fileURL)
        // Malformed files are not accounts. API-key-only files may be listed but cannot be pinged.
        _ = try CodexOAuthCredentialsStore.parse(data: data)
        return CodexNamedAccount(
            fileURL: fileURL,
            fingerprint: CodexAuthFingerprint.fingerprint(data: data),
            identityKey: self.identityKey(data: data))
    }

    public static func stillMatches(_ account: CodexNamedAccount) -> Bool {
        guard let current = try? self.read(fileURL: account.fileURL) else { return false }
        return current.fingerprint == account.fingerprint && current.identityKey == account.identityKey
    }

    public static func credentials(for account: CodexNamedAccount) throws -> CodexOAuthCredentials {
        let data = try self.readData(fileURL: account.fileURL)
        guard CodexAuthFingerprint.fingerprint(data: data) == account.fingerprint else {
            throw CodexNamedAccountError.changed
        }
        return try CodexOAuthCredentialsStore.parse(data: data)
    }

    private static func readData(fileURL: URL) throws -> Data {
        guard CodexCredentialFileAccess.permits(fileURL) else { throw CodexNamedAccountError.unreadable }
        let descriptor = open(fileURL.path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC)
        guard descriptor >= 0 else { throw CodexNamedAccountError.unreadable }
        let handle = FileHandle(fileDescriptor: descriptor, closeOnDealloc: true)
        defer { try? handle.close() }
        var info = stat()
        guard fstat(descriptor, &info) == 0,
              (info.st_mode & mode_t(S_IFMT)) == mode_t(S_IFREG),
              info.st_size >= 0, info.st_size <= self.maximumFileBytes,
              let data = try handle.read(upToCount: self.maximumFileBytes + 1),
              data.count <= self.maximumFileBytes
        else { throw CodexNamedAccountError.unreadable }
        return data
    }

    static func identityKey(data: Data) -> String? {
        guard let root = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              (root["OPENAI_API_KEY"] as? String ?? "").isEmpty,
              root["auth_mode"] == nil || root["auth_mode"] as? String == "chatgpt",
              let tokens = root["tokens"] as? [String: Any],
              let workspace = CodexIdentityResolver.normalizeAccountID(tokens["account_id"] as? String),
              let access = tokens["access_token"] as? String, !access.isEmpty,
              let idToken = tokens["id_token"] as? String
        else { return nil }
        let parts = idToken.split(separator: ".", omittingEmptySubsequences: false)
        guard parts.count == 3 else { return nil }
        var payload = String(parts[1]).replacingOccurrences(of: "-", with: "+").replacingOccurrences(of: "_", with: "/")
        payload += String(repeating: "=", count: (4 - payload.count % 4) % 4)
        guard let decoded = Data(base64Encoded: payload),
              let claims = try? JSONSerialization.jsonObject(with: decoded) as? [String: Any],
              let subject = CodexIdentityResolver.normalizeAccountID(claims["sub"] as? String),
              let binding = try? JSONEncoder().encode([workspace, subject])
        else { return nil }
        return CodexAuthFingerprint.fingerprint(data: binding)
    }
}

/// Account-free quota payload: caches contain neither credentials, paths nor email addresses.
public struct CodexNamedQuota: Codable, Equatable, Sendable {
    public let session: RateWindow?
    public let weekly: RateWindow?
    public let extra: [NamedRateWindow]
    public let fetchedAt: Date
    /// Optional/additive so existing version-1 quota caches decode unchanged.
    public let credits: CodexNamedCredits?
    /// Optional/additive subscription tier name (e.g. "pro", "plus", "free") from the last usage response.
    public let plan: String?

    public init(
        session: RateWindow?,
        weekly: RateWindow?,
        extra: [NamedRateWindow] = [],
        fetchedAt: Date,
        credits: CodexNamedCredits? = nil,
        plan: String? = nil)
    {
        self.session = session
        self.weekly = weekly
        self.extra = extra
        self.fetchedAt = fetchedAt
        self.credits = credits
        self.plan = plan?.trimmingCharacters(in: .whitespacesAndNewlines).nilIfEmpty
    }

    public var hasExhaustedMainQuota: Bool {
        [self.session, self.weekly].compactMap(\.self).contains {
            !$0.isSyntheticPlaceholder && $0.usedPercent.isFinite && $0.usedPercent >= 100
        }
    }

    public static func fetch(account: CodexNamedAccount, now: Date = Date()) async throws -> Self {
        try await self.fetch(account: account, now: now, transport: CodexAuthenticatedHTTPTransport.current)
    }

    public static func fetch(
        account: CodexNamedAccount,
        now: Date,
        transport: any ProviderHTTPTransport) async throws -> Self
    {
        let credentials = try CodexNamedAccountDiscovery.credentials(for: account)
        guard account.identityKey != nil, !credentials.isAPIKey else { throw CodexNamedAccountError.unknownIdentity }
        guard !credentials.needsRefresh else { throw CodexNamedAccountError.expired }
        let environment = ["CODEX_HOME": account.fileURL.deletingLastPathComponent().path]
        let response = try await CodexOAuthUsageFetcher.fetchUsage(
            accessToken: credentials.accessToken,
            accountId: credentials.accountId,
            env: environment,
            session: transport)
        guard CodexNamedAccountDiscovery.stillMatches(account) else { throw CodexNamedAccountError.changed }
        if let responseID = response.accountId, responseID != credentials.accountId {
            throw CodexNamedAccountError.invalidResponse
        }
        guard let reconciled = CodexReconciledState.fromOAuth(
            response: response,
            credentials: credentials,
            updatedAt: now)
        else { throw CodexNamedAccountError.invalidResponse }
        let quota = Self(
            session: reconciled.session,
            weekly: reconciled.weekly,
            extra: reconciled.extraRateWindows,
            fetchedAt: now,
            plan: reconciled.identity?.loginMethod)
        let credits = try await CodexNamedCredits.read(
            response: response,
            credentials: credentials,
            quota: quota,
            account: account,
            transport: transport)
        return Self(
            session: quota.session,
            weekly: quota.weekly,
            extra: quota.extra,
            fetchedAt: now,
            credits: credits,
            plan: quota.plan)
    }
}

extension String {
    fileprivate var nilIfEmpty: String? {
        self.isEmpty ? nil : self
    }
}
