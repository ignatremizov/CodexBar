#if canImport(Darwin)
import Darwin
#elseif canImport(Glibc)
import Glibc
#elseif canImport(Musl)
import Musl
#endif
import Crypto
import Foundation

public enum NativeWarmupIsolation {
    /// Explicit paths only. No PATH search, symlink executable, shell shim resolution, or installation.
    public static func executableFingerprint(at url: URL) throws -> String {
        guard url.isFileURL, url.path.hasPrefix("/"), CodexCredentialFileAccess.permits(url),
              FileManager.default.isExecutableFile(atPath: url.path)
        else { throw NativeWarmupError.unsupportedCLI }
        let descriptor = open(url.path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW)
        guard descriptor >= 0 else { throw NativeWarmupError.unsupportedCLI }
        let handle = FileHandle(fileDescriptor: descriptor, closeOnDealloc: true)
        defer { try? handle.close() }
        var info = stat()
        guard fstat(descriptor, &info) == 0, (info.st_mode & mode_t(S_IFMT)) == mode_t(S_IFREG),
              info.st_size > 0, info.st_size <= 512 * 1024 * 1024
        else { throw NativeWarmupError.unsupportedCLI }
        var hasher = SHA256()
        var count = 0
        while let chunk = try handle.read(upToCount: 65536), !chunk.isEmpty {
            count += chunk.count
            guard count <= 512 * 1024 * 1024 else { throw NativeWarmupError.unsupportedCLI }
            hasher.update(data: chunk)
        }
        guard count == info.st_size else { throw NativeWarmupError.unsupportedCLI }
        return hasher.finalize().map { String(format: "%02x", $0) }.joined()
    }

    static func readCredential(at url: URL) throws -> Data {
        guard url.isFileURL, url.path.hasPrefix("/"), CodexCredentialFileAccess.permits(url) else {
            throw NativeWarmupError.credentialsUnavailable
        }
        let descriptor = open(url.path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW)
        guard descriptor >= 0 else { throw NativeWarmupError.credentialsUnavailable }
        let handle = FileHandle(fileDescriptor: descriptor, closeOnDealloc: true)
        defer { try? handle.close() }
        var info = stat()
        guard fstat(descriptor, &info) == 0, (info.st_mode & mode_t(S_IFMT)) == mode_t(S_IFREG),
              info.st_size >= 0, info.st_size <= 1_048_576,
              let data = try handle.read(upToCount: 1_048_577), data.count <= 1_048_576
        else { throw NativeWarmupError.credentialsUnavailable }
        return data
    }
}

/// Owns only its newly-created UUID child under an explicitly supplied existing scratch root.
struct NativeWarmupWorkspace: Sendable {
    let root: URL
    let home: URL
    let work: URL

    init(parent: URL) throws {
        guard parent.isFileURL, CodexCredentialFileAccess.permits(parent),
              try FileManager.default
                  .attributesOfItem(atPath: parent.path)[.type] as? FileAttributeType == .typeDirectory
        else { throw NativeWarmupError.unavailable }
        let root = parent.appendingPathComponent("native-warmup-\(UUID().uuidString)", isDirectory: true)
        guard mkdir(root.path, mode_t(0o700)) == 0 else { throw NativeWarmupError.unavailable }
        self.root = root
        self.home = root.appendingPathComponent("home", isDirectory: true)
        self.work = root.appendingPathComponent("work", isDirectory: true)
        do {
            for name in ["home", "work", "codex", "config", "data", "state", "cache", "runtime", "tmp"] {
                try FileManager.default.createDirectory(
                    at: root.appendingPathComponent(name),
                    withIntermediateDirectories: false,
                    attributes: [.posixPermissions: 0o700])
            }
        } catch {
            try self.remove()
            throw NativeWarmupError.unavailable
        }
    }

    var environment: [String: String] {
        // Deliberately no inherited environment, proxy/backend override, API key, or Keychain/DBus discovery.
        [
            "PATH": "/usr/bin:/bin:/usr/sbin:/sbin",
            "LANG": "en_US.UTF-8",
            "HOME": self.home.path,
            "CODEX_HOME": self.root.appendingPathComponent("codex").path,
            "XDG_CONFIG_HOME": self.root.appendingPathComponent("config").path,
            "XDG_DATA_HOME": self.root.appendingPathComponent("data").path,
            "XDG_STATE_HOME": self.root.appendingPathComponent("state").path,
            "XDG_CACHE_HOME": self.root.appendingPathComponent("cache").path,
            "XDG_RUNTIME_DIR": self.root.appendingPathComponent("runtime").path,
            "TMPDIR": self.root.appendingPathComponent("tmp").path,
        ]
    }

    func write(_ data: Data, relativePath: String) throws {
        let target = self.root.appendingPathComponent(relativePath).standardizedFileURL
        guard target.pathComponents.starts(with: self.root.pathComponents),
              target != self.root
        else { throw NativeWarmupError.unavailable }
        try CredentialFileWriter.writePrivate(data, to: target)
    }

    func remove() throws {
        // No caller-supplied target, glob, shared-home cleanup, or live configuration mutation.
        do {
            try FileManager.default.removeItem(at: self.root)
        } catch {
            throw NativeWarmupError.cleanupFailed
        }
    }
}

/// The recovered agy native-file schema. This value never exposes or retains a refresh token.
/// The hash binds the native credential selection, not a inferred billing/account identity.
public struct NativeWarmupAntigravityCredential: Sendable {
    public let identity: String
    public let expiresAt: Date
    let privateSnapshot: Data

    public static func read(fileURL: URL?, now: Date) throws -> Self {
        guard let fileURL else { throw NativeWarmupError.unsupportedKeychainCredentials }
        return try self.parse(NativeWarmupIsolation.readCredential(at: fileURL), now: now)
    }

    public static func parse(_ data: Data, now: Date) throws -> Self {
        guard data.count <= 1_048_576,
              let root = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let method = root["auth_method"] as? String, !method.isEmpty,
              let token = root["token"] as? [String: Any],
              let access = token["access_token"] as? String, !access.isEmpty,
              let refresh = token["refresh_token"] as? String, !refresh.isEmpty,
              let expiry = token["expiry"] as? String,
              let expires = NativeWarmupAntigravityQuotaParser.date(expiry),
              expires > now.addingTimeInterval(240)
        else { throw NativeWarmupError.credentialsUnavailable }
        let bindingData = try JSONEncoder().encode(["native-agy-warmup-v1", method, refresh])
        var privateToken: [String: Any] = ["access_token": access, "expiry": expiry]
        if let tokenType = token["token_type"] as? String { privateToken["token_type"] = tokenType }
        return try Self(
            identity: CodexAuthFingerprint.fingerprint(data: bindingData),
            expiresAt: expires,
            privateSnapshot: JSONSerialization.data(withJSONObject: [
                "auth_method": method,
                "token": privateToken,
            ]))
    }
}
