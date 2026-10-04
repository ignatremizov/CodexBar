import Foundation

public protocol NativeWarmupDriver: Sendable {
    func currentBinding() async throws -> NativeWarmupBinding
    func prepare() async throws
    func readQuota() async throws -> NativeWarmupQuota
    /// True only for a definite, successful single turn. Never return raw backend output.
    func sendPing() async throws -> Bool
    func cleanup() async throws
}

public struct NativeWarmupOutcome: Sendable {
    public let status: NativeWarmupStatus
    public let mustPause: Bool
    public let verifiedQuota: NativeWarmupQuota?

    init(_ status: NativeWarmupStatus, pause: Bool = false, quota: NativeWarmupQuota? = nil) {
        self.status = status
        self.mustPause = pause
        self.verifiedQuota = quota
    }
}

public enum NativeWarmupExecutor {
    /// The permit is consumed before any await. Reuse (including in another executor) cannot send twice.
    /// Parent must also serialize operations for each identity/pool and honor the persisted in-flight record.
    public static func execute(
        permit: NativeWarmupPermit,
        driver: any NativeWarmupDriver,
        calendar: @escaping @Sendable () -> Calendar = { .current },
        now: @escaping @Sendable () -> Date = { Date() }) async -> NativeWarmupOutcome
    {
        guard permit.consume() else { return NativeWarmupOutcome(.interrupted, pause: true) }
        let outcome = await self.perform(permit: permit, driver: driver, calendar: calendar, now: now)
        do {
            try await driver.cleanup()
        } catch {
            return NativeWarmupOutcome(.cleanupFailed, pause: true)
        }
        return outcome
    }

    private static func perform(
        permit: NativeWarmupPermit,
        driver: any NativeWarmupDriver,
        calendar: @Sendable () -> Calendar,
        now: @Sendable () -> Date) async -> NativeWarmupOutcome
    {
        var sent = false
        do {
            try Task.checkCancellation()
            guard try await driver.currentBinding() == permit.binding else {
                return NativeWarmupOutcome(.bindingChanged, pause: true)
            }
            try await driver.prepare()
            let quota = try await driver.readQuota()
            if let skipped = quota.preflight(permit: permit, now: now()) {
                return NativeWarmupOutcome(skipped, pause: skipped == .quotaUnknown)
            }
            guard try await driver.currentBinding() == permit.binding else {
                return NativeWarmupOutcome(.bindingChanged, pause: true)
            }
            let sentAt = now()
            guard sentAt >= permit.claimedAt,
                  permit.occurrence.expiresAt.map({ sentAt < $0 }) ?? true
            else { return NativeWarmupOutcome(.missedWindow) }
            if let timeZone = permit.occurrence.timeZoneIdentifier,
               timeZone != calendar().timeZone.identifier { return NativeWarmupOutcome(.missedWindow) }
            // Slow preflight and capability checks cannot outlive quota freshness.
            guard quota.isFresh(at: sentAt) else { return NativeWarmupOutcome(.quotaUnknown, pause: true) }
            try Task.checkCancellation()
            sent = true // From this point a throw/cancellation is ambiguous, never a retry.
            guard try await driver.sendPing() else { return NativeWarmupOutcome(.ambiguous, pause: true) }
            let verified = try await driver.readQuota()
            guard try await driver.currentBinding() == permit.binding,
                  verified.verifies(permit: permit, sentAt: sentAt, now: now())
            else { return NativeWarmupOutcome(.verificationFailed, pause: true) }
            return NativeWarmupOutcome(.verified, quota: verified)
        } catch {
            if sent { return NativeWarmupOutcome(.ambiguous, pause: true) }
            switch error {
            case NativeWarmupError.unsupportedCLI:
                return NativeWarmupOutcome(.unsupportedCLI, pause: true)
            case NativeWarmupError.credentialsUnavailable, NativeWarmupError.unsupportedKeychainCredentials:
                return NativeWarmupOutcome(.credentialsUnavailable, pause: true)
            case NativeWarmupError.cleanupFailed:
                return NativeWarmupOutcome(.cleanupFailed, pause: true)
            default:
                return NativeWarmupOutcome(.preflightFailed, pause: true)
            }
        }
    }
}

public struct NativeWarmupCommand: Sendable {
    public let executable: String
    public let arguments: [String]
    public let environment: [String: String]
    public let directory: URL
    public let timeout: TimeInterval
}

public struct NativeWarmupCommandOutput: Sendable {
    public let stdout: String
    public let stderr: String

    public init(stdout: String, stderr: String = "") {
        self.stdout = stdout
        self.stderr = stderr
    }
}

public typealias NativeWarmupCommandRunner =
    @Sendable (NativeWarmupCommand) async throws -> NativeWarmupCommandOutput

public enum NativeWarmupSubprocess {
    public static func run(_ command: NativeWarmupCommand) async throws -> NativeWarmupCommandOutput {
        let invocation = try self.isolatedInvocation(command)
        do {
            let result = try await SubprocessRunner.run(
                binary: invocation.executable,
                arguments: invocation.arguments,
                environment: command.environment,
                timeout: command.timeout,
                maxOutputBytes: 1_048_576,
                standardInput: FileHandle.nullDevice,
                currentDirectoryURL: command.directory,
                label: "native warm-up")
            return NativeWarmupCommandOutput(stdout: result.stdout, stderr: result.stderr)
        } catch {
            // SubprocessRunner errors can include stderr. Never propagate them into UI or durable state.
            throw NativeWarmupError.processFailed
        }
    }

    /// HOME/XDG isolation alone does not isolate the macOS login Keychain. Restrict the child,
    /// not system security settings: it can use only its private snapshot, not ambient credentials.
    static func isolatedInvocation(_ command: NativeWarmupCommand) throws
        -> (executable: String, arguments: [String])
    {
        #if os(macOS)
        let root = command.directory.deletingLastPathComponent().standardizedFileURL
        guard command.directory.lastPathComponent == "work",
              root.lastPathComponent.hasPrefix("native-warmup-"),
              command.environment["HOME"] == root.appendingPathComponent("home").path,
              command.environment["TMPDIR"] == root.appendingPathComponent("tmp").path,
              FileManager.default.isExecutableFile(atPath: "/usr/bin/sandbox-exec")
        else { throw NativeWarmupError.unsupportedCLI }
        let privateRoot = try self.profileLiteral(root.path)
        let executable = try self.profileLiteral(command.executable)
        let profile = """
        (version 1)
        (allow default)
        (deny file-write*
            (require-all (require-not (subpath \(privateRoot))) (require-not (subpath "/dev"))))
        (deny file-read*
            (require-all (subpath "/Users")
                (require-not (subpath \(privateRoot))) (require-not (literal \(executable)))))
        (deny mach-lookup
            (global-name "com.apple.securityd")
            (global-name "com.apple.securityd.xpc")
            (global-name "com.apple.secd"))
        """
        return ("/usr/bin/sandbox-exec", ["-p", profile, command.executable] + command.arguments)
        #else
        return (command.executable, command.arguments)
        #endif
    }

    private static func profileLiteral(_ value: String) throws -> String {
        guard value.hasPrefix("/"),
              !value.unicodeScalars.contains(where: CharacterSet.controlCharacters.contains)
        else { throw NativeWarmupError.invalidBinding }
        return "\"" + value.replacingOccurrences(of: "\\", with: "\\\\")
            .replacingOccurrences(of: "\"", with: "\\\"") + "\""
    }

    static func bounded(_ output: NativeWarmupCommandOutput) throws -> NativeWarmupCommandOutput {
        guard output.stdout.utf8.count + output.stderr.utf8.count <= 1_048_576 else {
            throw NativeWarmupError.processFailed
        }
        return output
    }

    static func supportsVersion(_ text: String, prefix: String = "", minimum: [Int]) -> Bool {
        var version = text.trimmingCharacters(in: .whitespacesAndNewlines)
        if !prefix.isEmpty {
            guard version.hasPrefix(prefix) else { return false }
            version.removeFirst(prefix.count)
        }
        guard version.range(of: #"^[0-9]+\.[0-9]+\.[0-9]+$"#, options: .regularExpression) != nil else {
            return false
        }
        let parts = version.split(separator: ".").compactMap { Int($0) }
        guard parts.count == 3 else { return false }
        return parts == minimum || minimum.lexicographicallyPrecedes(parts)
    }

    static func advertises(_ flag: String, in output: NativeWarmupCommandOutput) -> Bool {
        let pattern = #"(?m)(?:^|\s)"# + NSRegularExpression.escapedPattern(for: flag) + #"(?:[\s=,]|$)"#
        return (output.stdout + "\n" + output.stderr).range(of: pattern, options: .regularExpression) != nil
    }
}
