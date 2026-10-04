import Foundation
import Testing
@testable import CodexBarCore

struct NativeWarmupIsolationTests {
    #if os(macOS)
    @Test
    func `native child isolation denies ambient user files and Keychain services without changing argv`() throws {
        let root = URL(fileURLWithPath: "/fixture/native-warmup-quoted\"root")
        let command = NativeWarmupCommand(
            executable: "/fixture/native-cli",
            arguments: ["exec", "ping"],
            environment: [
                "HOME": root.appendingPathComponent("home").path,
                "TMPDIR": root.appendingPathComponent("tmp").path,
            ],
            directory: root.appendingPathComponent("work"),
            timeout: 10)
        let invocation = try NativeWarmupSubprocess.isolatedInvocation(command)
        #expect(invocation.executable == "/usr/bin/sandbox-exec")
        #expect(invocation.arguments.first == "-p")
        #expect(Array(invocation.arguments.suffix(3)) == ["/fixture/native-cli", "exec", "ping"])
        let profile = invocation.arguments[1]
        #expect(profile.contains("(deny file-write*"))
        #expect(profile.contains("(subpath \"/Users\")"))
        #expect(profile.contains("com.apple.securityd"))
        #expect(profile.contains("com.apple.secd"))
        #expect(profile.contains("quoted\\\"root"))
    }

    @Test
    func `unscoped working directories cannot weaken native child restrictions`() {
        let command = NativeWarmupCommand(
            executable: "/fixture/native-cli",
            arguments: ["ping"],
            environment: ["HOME": "/", "TMPDIR": "/tmp"],
            directory: URL(fileURLWithPath: "/work"),
            timeout: 10)
        #expect(throws: NativeWarmupError.self) {
            try NativeWarmupSubprocess.isolatedInvocation(command)
        }
    }
    #endif

    private let now = Date(timeIntervalSince1970: 2_000_000_000)

    @Test
    func `codex fixture runner uses only selected auth in an isolated private home`() async throws {
        let fixture = try NativeWarmupDiskFixture()
        defer { fixture.remove() }
        let now = self.now
        let auth = try fixture.write("auth-office.json", data: NativeWarmupWireFixture.codexAuth(now: now))
        let original = try Data(contentsOf: auth)
        try await CodexCredentialFileAccess.withFixtureScope(.init(roots: [fixture.root])) {
            let account = try CodexNamedAccountDiscovery.read(fileURL: auth)
            let binding = try NativeWarmupCodexDriver.makeBinding(
                account: account,
                model: "fixture-model",
                executableURL: fixture.executable)
            let recorder = NativeWarmupRecordingRunner(provider: .codex, now: now)
            let driver = NativeWarmupCodexDriver(
                account: account,
                binding: binding,
                scratchRoot: fixture.root,
                runner: { try await recorder.run($0) },
                quotaReader: { selected in
                    #expect(selected == account)
                    let quota = NativeWarmupFixture.quota(binding, now: now)
                    return CodexNamedQuota(session: quota.session, weekly: quota.weekly, fetchedAt: now)
                },
                now: { now })
            var record = try NativeWarmupFixture.record(binding)
            let permit = try NativeWarmupPolicy.claim(
                &record,
                current: binding,
                now: now,
                calendar: NativeWarmupFixture.calendar(),
                manual: true) { _ in }
            let result = await NativeWarmupExecutor.execute(permit: permit, driver: driver, now: { now })
            #expect(result.status == .verified)
            let commands = await recorder.commands
            #expect(commands.count == 3)
            let ping = try #require(commands.last)
            #expect(ping.arguments.last == "ping")
            #expect(ping.environment["CODEX_AUTH_FILE"] != auth.path)
            #expect(ping.environment["HOME"]?.hasPrefix(fixture.root.path + "/native-warmup-") == true)
            #expect(ping.environment["OPENAI_API_KEY"] == nil)
            #expect(ping.environment["CODEX_API_KEY"] == nil)
            #expect(ping.environment["HTTPS_PROXY"] == nil)
            #expect(await recorder.privateModes.allSatisfy { $0 == 0o600 })
            #expect(await recorder.onlyPrivateAccessTokens)
            #expect(try Data(contentsOf: auth) == original)
            #expect(!FileManager.default.fileExists(atPath: ping.directory.path))
        }
    }

    @Test
    func `antigravity fixture driver isolates native credentials tools and credit spill`() async throws {
        let fixture = try NativeWarmupDiskFixture()
        defer { fixture.remove() }
        let now = self.now
        let auth = try fixture.write("native-agy-token", data: NativeWarmupWireFixture.agyAuth(now: now))
        let original = try Data(contentsOf: auth)
        try await CodexCredentialFileAccess.withFixtureScope(.init(roots: [fixture.root])) {
            let binding = try NativeWarmupAntigravityDriver.makeBinding(
                credentialFile: auth,
                model: "gemini-fixture",
                pool: .gemini,
                executableURL: fixture.executable,
                now: now)
            let recorder = NativeWarmupRecordingRunner(provider: .antigravity, now: now)
            let driver = NativeWarmupAntigravityDriver(
                credentialFile: auth,
                binding: binding,
                scratchRoot: fixture.root,
                runner: { try await recorder.run($0) },
                now: { now })
            var record = try NativeWarmupFixture.record(binding)
            let permit = try NativeWarmupPolicy.claim(
                &record,
                current: binding,
                now: now,
                calendar: NativeWarmupFixture.calendar(),
                manual: true) { _ in }
            let result = await NativeWarmupExecutor.execute(permit: permit, driver: driver, now: { now })
            #expect(result.status == .verified)
            let commands = await recorder.commands
            #expect(commands.count == 5)
            #expect(commands.filter { $0.arguments.contains("/usage") }.count == 2)
            #expect(commands.filter { $0.arguments.contains("ping") }.count == 1)
            for command in commands {
                #expect(command.environment["CODEX_HOME"] == nil)
                #expect(command.environment["GOOGLE_API_KEY"] == nil)
                #expect(command.environment["DBUS_SESSION_BUS_ADDRESS"] == nil)
                if command.arguments.contains("/usage") {
                    #expect(!command.arguments.contains("--disable-slash-commands"))
                }
            }
            #expect(await recorder.onlyPrivateAccessTokens)
            #expect(await recorder.privateModes.allSatisfy { $0 == 0o600 })
            #expect(await recorder.sawDenyToolsAndCredits)
            #expect(try Data(contentsOf: auth) == original)
            let last = try #require(commands.last)
            #expect(!FileManager.default.fileExists(atPath: last.directory.path))
        }
    }

    @Test
    func `unsupported codex capability consumes the claim without sending or exposing diagnostics`() async throws {
        let fixture = try NativeWarmupDiskFixture()
        defer { fixture.remove() }
        let now = self.now
        let auth = try fixture.write("auth.json", data: NativeWarmupWireFixture.codexAuth(now: now))
        try await CodexCredentialFileAccess.withFixtureScope(.init(roots: [fixture.root])) {
            let account = try CodexNamedAccountDiscovery.read(fileURL: auth)
            let binding = try NativeWarmupCodexDriver.makeBinding(
                account: account,
                model: "fixture-model",
                executableURL: fixture.executable)
            let driver = NativeWarmupCodexDriver(
                account: account,
                binding: binding,
                scratchRoot: fixture.root,
                runner: { command in
                    #expect(!command.arguments.contains("ping"))
                    return NativeWarmupCommandOutput(
                        stdout: command.arguments == ["--version"] ? "codex-cli 0.144.0" : "--ephemeral")
                },
                quotaReader: { _ in
                    Issue.record("Unsupported CLI must not reach quota")
                    throw NativeWarmupError.invalidQuota
                },
                now: { now })
            var record = try NativeWarmupFixture.record(binding)
            let permit = try NativeWarmupPolicy.claim(
                &record,
                current: binding,
                now: now,
                calendar: NativeWarmupFixture.calendar(),
                manual: true) { _ in }
            let outcome = await NativeWarmupExecutor.execute(permit: permit, driver: driver, now: { now })
            #expect(outcome.status == .unsupportedCLI)
            #expect(outcome.mustPause)
        }
    }

    @Test
    func `native credential parsing drops refresh tokens and binds credential replacement`() throws {
        let original = try NativeWarmupAntigravityCredential.parse(
            NativeWarmupWireFixture.agyAuth(now: self.now),
            now: self.now)
        let renewed = try NativeWarmupAntigravityCredential.parse(
            NativeWarmupWireFixture.agyAuth(now: self.now, access: "fixture-new-access"),
            now: self.now)
        let changed = try NativeWarmupAntigravityCredential.parse(
            NativeWarmupWireFixture.agyAuth(now: self.now, refresh: "fixture-different-refresh"),
            now: self.now)
        #expect(original.identity == renewed.identity)
        #expect(original.identity != changed.identity)
        let root = try #require(JSONSerialization.jsonObject(with: original.privateSnapshot) as? [String: Any])
        let token = try #require(root["token"] as? [String: Any])
        #expect(Set(token.keys) == ["access_token", "expiry", "token_type"])
        #expect(throws: NativeWarmupError.self) {
            try NativeWarmupAntigravityCredential.parse(
                NativeWarmupWireFixture.agyAuth(now: self.now.addingTimeInterval(-3600)),
                now: self.now)
        }
        #expect(throws: NativeWarmupError.self) {
            try NativeWarmupAntigravityCredential.read(fileURL: nil, now: self.now)
        }
    }

    @Test
    func `explicit credential file reader rejects a symlink without traversing it`() throws {
        let fixture = try NativeWarmupDiskFixture()
        defer { fixture.remove() }
        let auth = try fixture.write("native-token", data: NativeWarmupWireFixture.agyAuth(now: self.now))
        let link = fixture.root.appendingPathComponent("token-link")
        try FileManager.default.createSymbolicLink(at: link, withDestinationURL: auth)
        try CodexCredentialFileAccess.withFixtureScope(.init(roots: [fixture.root])) {
            #expect(throws: NativeWarmupError.self) {
                try NativeWarmupAntigravityCredential.read(fileURL: link, now: self.now)
            }
            let credential = try NativeWarmupAntigravityCredential.read(fileURL: auth, now: self.now)
            #expect(credential.expiresAt == self.now.addingTimeInterval(3600))
        }
    }

    @Test
    func `zero turn usage parser keeps quota pools separate and rejects duplicate or disabled buckets`() throws {
        let binding = NativeWarmupFixture.binding(provider: .antigravity)
        let data = try NativeWarmupWireFixture.agyQuota(now: self.now)
        let quota = try NativeWarmupAntigravityQuotaParser.parse(data, binding: binding, now: self.now)
        #expect(quota.weekly?.usedPercent == 0)
        #expect(quota.session?.windowMinutes == 300)
        let otherBinding = NativeWarmupBinding(
            provider: .antigravity,
            pool: .thirdParty,
            identity: binding.identity,
            model: "claude-fixture",
            executablePath: binding.executablePath,
            executableFingerprint: binding.executableFingerprint)
        let other = try NativeWarmupAntigravityQuotaParser.parse(data, binding: otherBinding, now: self.now)
        #expect(other.weekly?.usedPercent == 50)
        for invalid in ["turn", "duplicate", "disabled", "error", "unknown", "boolean"] {
            #expect(throws: NativeWarmupError.self) {
                try NativeWarmupAntigravityQuotaParser.parse(
                    NativeWarmupWireFixture.agyQuota(now: self.now, invalid: invalid),
                    binding: binding,
                    now: self.now)
            }
        }
    }

    @Test
    func `runner boundary rejects oversized output and old agy versions`() throws {
        #expect(throws: NativeWarmupError.self) {
            try NativeWarmupSubprocess.bounded(
                NativeWarmupCommandOutput(stdout: String(repeating: "x", count: 1_048_577)))
        }
        #expect(NativeWarmupSubprocess.supportsVersion("1.1.11", minimum: [1, 1, 11]))
        #expect(!NativeWarmupSubprocess.supportsVersion("1.1.10", minimum: [1, 1, 11]))
        #expect(!NativeWarmupSubprocess.supportsVersion("1.1.11-unverified", minimum: [1, 1, 11]))
        #expect(NativeWarmupSubprocess.advertises(
            "--ignore-user-config",
            in: NativeWarmupCommandOutput(stdout: "", stderr: "  --ignore-user-config\n")))
        #expect(!NativeWarmupSubprocess.advertises(
            "--ignore-user-config",
            in: NativeWarmupCommandOutput(stdout: "--ignore-user-config-unsupported")))
    }
}

private struct NativeWarmupDiskFixture: Sendable {
    let root: URL
    let executable: URL

    init() throws {
        // Generated files stay under this staged checkout, even when the test runner's cwd is elsewhere.
        let repository = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        self.root = repository.appendingPathComponent(".local/native-warmup-fixtures/\(UUID().uuidString)")
        try FileManager.default.createDirectory(
            at: self.root,
            withIntermediateDirectories: true,
            attributes: [.posixPermissions: 0o700])
        self.executable = self.root.appendingPathComponent("fake-cli")
        try Data("fixture executable bytes; never executed".utf8).write(to: self.executable)
        try FileManager.default.setAttributes([.posixPermissions: 0o700], ofItemAtPath: self.executable.path)
    }

    func write(_ name: String, data: Data) throws -> URL {
        let url = self.root.appendingPathComponent(name)
        try CredentialFileWriter.writePrivate(data, to: url)
        return url
    }

    func remove() {
        do {
            try FileManager.default.removeItem(at: self.root)
        } catch {
            Issue.record("Could not remove the staged warm-up fixture directory")
        }
    }
}

private actor NativeWarmupRecordingRunner {
    let provider: NativeWarmupProvider
    let now: Date
    var commands: [NativeWarmupCommand] = []
    var privateModes: [Int] = []
    var onlyPrivateAccessTokens = true
    var sawDenyToolsAndCredits = false

    init(provider: NativeWarmupProvider, now: Date) {
        self.provider = provider
        self.now = now
    }

    func run(_ command: NativeWarmupCommand) throws -> NativeWarmupCommandOutput {
        self.commands.append(command)
        let home = try #require(command.environment["HOME"])
        let credential: String = if self.provider == .codex {
            try #require(command.environment["CODEX_AUTH_FILE"])
        } else {
            home + "/.gemini/antigravity-cli/antigravity-oauth-token"
        }
        let root = try #require(
            JSONSerialization.jsonObject(with: Data(contentsOf: URL(fileURLWithPath: credential))) as? [String: Any])
        let token = try #require(root[self.provider == .codex ? "tokens" : "token"] as? [String: Any])
        self.onlyPrivateAccessTokens = self.onlyPrivateAccessTokens
            && (token["refresh_token"] as? String ?? "").isEmpty
            && (self.provider == .codex
                ? (token["access_token"] as? String)?.hasSuffix(".fixture") == true
                : token["access_token"] as? String == "fixture-access")
        let mode = try FileManager.default.attributesOfItem(atPath: credential)[.posixPermissions] as? Int
        try self.privateModes.append(#require(mode))
        if self.provider == .antigravity {
            let settingsURL = URL(fileURLWithPath: home).appendingPathComponent(".gemini/antigravity-cli/settings.json")
            let settings = try #require(
                JSONSerialization.jsonObject(with: Data(contentsOf: settingsURL)) as? [String: Any])
            let permissions = try #require(settings["permissions"] as? [String: Any])
            self.sawDenyToolsAndCredits = settings["useG1Credits"] as? Bool == false
                && (permissions["deny"] as? [String])?.contains("command(*)") == true
                && settings["toolPermission"] as? String == "strict"
        }
        if command.arguments.contains("--version") {
            return NativeWarmupCommandOutput(stdout: self.provider == .codex ? "codex-cli 0.144.0" : "1.1.11")
        }
        if command.arguments.contains("--help") {
            return NativeWarmupCommandOutput(stdout: """
            --ephemeral --ignore-user-config --sandbox --model --json
            --output-format --print-timeout --disable-slash-commands
            """)
        }
        if command.arguments.contains("/usage") {
            return try NativeWarmupCommandOutput(stdout: #require(String(
                bytes: NativeWarmupWireFixture.agyQuota(now: self.now),
                encoding: .utf8)))
        }
        return NativeWarmupCommandOutput(stdout: self.provider == .codex
            ? #"{"type":"turn.completed"}"#
            : #"{"status":"SUCCESS","num_turns":1,"response":"fixture"}"#)
    }
}

private enum NativeWarmupWireFixture {
    static func codexAuth(now: Date) throws -> Data {
        let payload = try JSONSerialization.data(withJSONObject: ["exp": Int(now.timeIntervalSince1970 + 3600)])
        let subject = try JSONSerialization.data(withJSONObject: ["sub": "fixture-subject"])
        return try JSONSerialization.data(withJSONObject: [
            "auth_mode": "chatgpt",
            "tokens": [
                "account_id": "fixture-workspace",
                "access_token": "e30.\(payload.base64EncodedString()).fixture",
                "id_token": "e30.\(subject.base64EncodedString()).fixture",
                "refresh_token": "fixture-refresh",
            ],
        ])
    }

    static func agyAuth(
        now: Date,
        access: String = "fixture-access",
        refresh: String = "fixture-refresh") throws -> Data
    {
        try JSONSerialization.data(withJSONObject: [
            "auth_method": "fixture-oauth",
            "token": [
                "access_token": access,
                "refresh_token": refresh,
                "token_type": "Bearer",
                "expiry": ISO8601DateFormatter().string(from: now.addingTimeInterval(3600)),
            ],
        ])
    }

    static func agyQuota(now: Date, invalid: String = "") throws -> Data {
        var buckets: [[String: Any]] = []
        for family in ["gemini", "3p"] {
            for duration in ["weekly", "5h"] {
                var bucket: [String: Any] = [
                    "id": "\(family)-\(duration)",
                    "remaining_fraction": family == "gemini" ? 1.0 : 0.5,
                    "reset_time": ISO8601DateFormatter().string(
                        from: now.addingTimeInterval(duration == "weekly" ? 604_800 : 18000)),
                ]
                if invalid == "disabled", family == "gemini" { bucket["disabled"] = true }
                if invalid == "unknown", family == "gemini" { bucket.removeValue(forKey: "remaining_fraction") }
                if invalid == "boolean", family == "gemini" { bucket["remaining_fraction"] = true }
                buckets.append(bucket)
            }
        }
        if invalid == "duplicate", let first = buckets.first { buckets.append(first) }
        var report: [String: Any] = [
            "status": "SUCCESS",
            "num_turns": invalid == "turn" ? 1 : 0,
            "command": ["name": "usage", "data": ["groups": [["buckets": buckets]]]],
        ]
        if invalid == "error" { report["error"] = "fixture-private-error" }
        return try JSONSerialization.data(withJSONObject: report)
    }
}
