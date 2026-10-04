#if os(macOS)
import Darwin
import Foundation
import Testing
@testable import CodexBarCore

@Suite(.serialized)
struct CodexAccountActivityClientTests {
    @Test
    func `successful read uses only verified isolated stdio and cleans before publication`() async throws {
        let fixture = try CodexAccountActivityFixture()
        defer { fixture.remove() }
        let activity = try await fixture.fetch()
        #expect(activity.summary.lifetimeTokens == 42)
        #expect(activity.dailyUsageBuckets == nil)
        #expect(try fixture.methods() == ["initialize", "initialized", "server/read", "account/usage/read"])
        #expect(fixture.text("eof") == "eof\n")
        #expect(fixture.text("modes").split(separator: "\n") == ["700", "700", "700"])
        let environment = fixture.text("env")
        #expect(environment.contains("CODEX_AUTH_FILE=\(fixture.authFile.path)\n"))
        #expect(environment.contains("CODEX_INTERNAL_APP_SERVER_REMOTE_CONTROL_DISABLED=1\n"))
        #expect(!environment.contains("fixture-secret"))
        #expect(!environment.contains("/fixture/wrong"))
        #expect(!environment.contains("DYLD_INSERT_LIBRARIES"))
        let cwd = fixture.text("cwd").trimmingCharacters(in: .whitespacesAndNewlines)
        for key in [
            "HOME",
            "CODEX_HOME",
            "XDG_CONFIG_HOME",
            "XDG_DATA_HOME",
            "XDG_STATE_HOME",
            "XDG_CACHE_HOME",
            "XDG_RUNTIME_DIR",
            "TMPDIR",
        ] {
            #expect(environment.contains("\(key)=\(cwd)/\(key.lowercased())\n"))
        }
        let args = fixture.text("args").split(separator: "\n").map(String.init)
        #expect(Array(args.suffix(2)) == ["app-server", "--stdio"])
        #expect(Array(args.prefix(4)) == ["-s", "read-only", "-a", "never"])
        #expect(args.contains("cli_auth_credentials_store=\"file\""))
        #expect(args.contains("features.skip_host_skill_discovery=true"))
        #expect(args.contains("history.persistence=\"none\""))
        try fixture.assertCleanedUp()
    }

    @Test
    func `partial lines and unrelated notifications never satisfy requests`() async throws {
        let fixture = try CodexAccountActivityFixture(.partial)
        defer { fixture.remove() }
        let activity = try await fixture.fetch()
        #expect(activity.summary.lifetimeTokens == 42)
        #expect(activity.dailyUsageBuckets?.first?.tokens == 2)
        #expect(try fixture.methods() == ["initialize", "initialized", "server/read", "account/usage/read"])
        try fixture.assertCleanedUp()
    }

    @Test(arguments: [
        CodexAccountActivityFixture.Behavior.wrongHome,
        .wrongProfile,
        .unsupported,
        .remoteError,
        .malformed,
        .invalidValues,
        .interactive,
        .lateInteractive,
        .flood,
        .stderrFlood,
        .exitEarly,
        .closedInput,
    ])
    func `protocol failures discard data and sanitize diagnostics`(
        behavior: CodexAccountActivityFixture.Behavior) async throws
    {
        let fixture = try CodexAccountActivityFixture(behavior)
        defer { fixture.remove() }
        let error = await #expect(throws: CodexAccountActivityError.self) { try await fixture.fetch() }
        let failure = try #require(error)
        #expect(!failure.localizedDescription.contains("fixture-secret"))
        #expect(!failure.localizedDescription.contains(fixture.root.path))
        switch behavior {
        case .wrongHome:
            #expect(failure == .wrongHome)
            #expect(try fixture.methods() == ["initialize"])
        case .wrongProfile:
            #expect(failure == .wrongProfile)
            #expect(try fixture.methods() == ["initialize", "initialized", "server/read"])
        case .unsupported: #expect(failure == .unsupportedBinary)
        case .remoteError: #expect(failure == .remoteFailure)
        case .malformed: #expect(failure == .malformedResponse)
        case .invalidValues: #expect(failure == .invalidActivity)
        case .interactive, .lateInteractive: #expect(failure == .interactiveRequest)
        case .flood, .stderrFlood: #expect(failure == .outputLimit)
        case .exitEarly, .closedInput: #expect(failure == .connectionClosed)
        default: Issue.record("Unexpected fixture case")
        }
        try fixture.assertCleanedUp()
    }

    @Test
    func `deadline reaps owned tree and leaves unrelated process alive`() async throws {
        let fixture = try CodexAccountActivityFixture(.hang)
        defer { fixture.remove() }
        let sentinel = try Self.startSentinel()
        defer { sentinel.terminate(); sentinel.waitUntilExit() }
        let start = ContinuousClock.now
        let error = await #expect(throws: CodexAccountActivityError.self) {
            try await fixture.fetch(limits: .init(
                queryTimeout: 3,
                closeTimeout: 0.05,
                terminateGrace: 0.1,
                outputBytes: 32768))
        }
        #expect(error == .timedOut)
        #expect(ContinuousClock.now - start < .seconds(8))
        #expect(sentinel.isRunning)
        try fixture.assertCleanedUp()
        try await Self.expectDescendantStopped(fixture)
    }

    @Test
    func `successful stubborn child is terminated and reaped before returning history`() async throws {
        let fixture = try CodexAccountActivityFixture(.stubborn)
        defer { fixture.remove() }
        let activity = try await fixture.fetch()
        #expect(activity.summary.lifetimeTokens == 42)
        #expect(fixture.text("eof") == "eof\n")
        try fixture.assertCleanedUp()
        try await Self.expectDescendantStopped(fixture)
    }

    @Test
    func `cancellation waits for owned cleanup and does not signal unrelated processes`() async throws {
        let fixture = try CodexAccountActivityFixture(.hang)
        defer { fixture.remove() }
        let sentinel = try Self.startSentinel()
        defer { sentinel.terminate(); sentinel.waitUntilExit() }
        let task = Task { try await fixture.fetch() }
        do {
            try await fixture.waitForUsage()
        } catch {
            task.cancel()
            _ = await task.result
            throw error
        }
        task.cancel()
        _ = await #expect(throws: CancellationError.self) { try await task.value }
        #expect(sentinel.isRunning)
        try fixture.assertCleanedUp()
        try await Self.expectDescendantStopped(fixture)
    }

    @Test
    func `identity invalidation during shutdown discards a completed usage response`() async throws {
        let fixture = try CodexAccountActivityFixture()
        defer { fixture.remove() }
        let eof = fixture.file("eof")
        let error = await #expect(throws: CodexAccountActivityError.self) {
            try await fixture.fetch(identityStillMatches: {
                !FileManager.default.fileExists(atPath: eof.path)
            })
        }
        #expect(error == .identityChanged)
        #expect(fixture.text("eof") == "eof\n")
        try fixture.assertCleanedUp()
    }

    @Test
    func `captured named account identity remains scoped on the RPC worker`() async throws {
        let fixture = try CodexAccountActivityFixture()
        defer { fixture.remove() }
        let account = try Self.writeNamedFixture(fixture)
        #expect(account.identityKey != nil)
        let activity = try await fixture.fetch(identityStillMatches: {
            CodexNamedAccountDiscovery.stillMatches(account)
        })
        #expect(activity.summary.lifetimeTokens == 42)
        try fixture.assertCleanedUp()
    }

    @Test
    func `replacing captured named credentials rejects an in flight read`() async throws {
        let fixture = try CodexAccountActivityFixture(.hang)
        defer { fixture.remove() }
        let account = try Self.writeNamedFixture(fixture)
        let task = Task {
            try await fixture.fetch(identityStillMatches: { CodexNamedAccountDiscovery.stillMatches(account) })
        }
        do {
            try await fixture.waitForUsage()
            // Foundation's atomic writer may use a user-level replacement directory.
            // Keep the simulated credential replacement atomic and entirely inside this fixture.
            let replacement = fixture.file("replacement-auth")
            try Data("replaced-synthetic-file".utf8).write(to: replacement)
            try #require(rename(replacement.path, fixture.authFile.path) == 0)
        } catch {
            task.cancel()
            _ = await task.result
            throw error
        }
        let error = await #expect(throws: CodexAccountActivityError.self) { try await task.value }
        #expect(error == .identityChanged)
        try fixture.assertCleanedUp()
        try await Self.expectDescendantStopped(fixture)
    }

    @Test
    func `preexisting identity mismatch and cancellation never spawn`() async throws {
        let fixture = try CodexAccountActivityFixture()
        defer { fixture.remove() }
        let error = await #expect(throws: CodexAccountActivityError.self) {
            try await fixture.fetch(identityStillMatches: { false })
        }
        #expect(error == .identityChanged)
        let task = Task {
            withUnsafeCurrentTask { $0?.cancel() }
            return try await fixture.fetch()
        }
        _ = await #expect(throws: CancellationError.self) { try await task.value }
        #expect(try FileManager.default.contentsOfDirectory(atPath: fixture.temporaryRoot.path).isEmpty)
        #expect(fixture.text("requests").isEmpty)
    }

    @Test
    func `missing executable and invalid limits remove private directories without spawning`() async throws {
        let fixture = try CodexAccountActivityFixture()
        defer { fixture.remove() }
        let error = await #expect(throws: CodexAccountActivityError.self) {
            try await CodexCredentialFileAccess.withFixtureScope(.init(roots: [fixture.root])) {
                try await CodexAccountActivityClient().fetch(
                    executable: fixture.file("nonexistent").path,
                    authFile: fixture.authFile,
                    temporaryRoot: fixture.temporaryRoot,
                    environment: [:],
                    identityStillMatches: { true })
            }
        }
        #expect(error == .launchFailed)
        let limitsError = await #expect(throws: CodexAccountActivityError.self) {
            try await fixture.fetch(limits: .init(queryTimeout: .infinity))
        }
        #expect(limitsError == .invalidRequest)
        #expect(try FileManager.default.contentsOfDirectory(atPath: fixture.temporaryRoot.path).isEmpty)
        #expect(fixture.text("requests").isEmpty)
    }

    @Test
    func `test processes require explicit credential executable and temporary root fixtures`() async throws {
        let fixture = try CodexAccountActivityFixture()
        defer { fixture.remove() }
        let error = await #expect(throws: CodexAccountActivityError.self) {
            try await CodexCredentialFileAccess.withFixtureScope(.init()) {
                try await CodexAccountActivityClient().fetch(
                    executable: fixture.executable.path,
                    authFile: fixture.authFile,
                    temporaryRoot: fixture.temporaryRoot,
                    environment: [:],
                    identityStillMatches: { true })
            }
        }
        #expect(error == .invalidRequest)
        // A fixture grant also follows the identity callback onto the blocking worker.
        let activity = try await fixture.fetch(identityStillMatches: {
            CodexCredentialFileAccess.permits(fixture.authFile)
        })
        #expect(activity.summary.lifetimeTokens == 42)
        try fixture.assertCleanedUp()
    }

    private static func startSentinel() throws -> Process {
        let process = Process()
        process.executableURL = URL(fileURLWithPath: "/bin/sleep")
        process.arguments = ["60"]
        process.environment = [:]
        try process.run()
        return process
    }

    private static func writeNamedFixture(_ fixture: CodexAccountActivityFixture) throws -> CodexNamedAccount {
        let claims = Data(#"{"sub":"synthetic-subject"}"#.utf8).base64EncodedString()
            .replacingOccurrences(of: "+", with: "-").replacingOccurrences(of: "/", with: "_")
            .replacingOccurrences(of: "=", with: "")
        let data = Data("""
        {"auth_mode":"chatgpt","tokens":{"account_id":"synthetic-workspace",
        "access_token":"synthetic-access","refresh_token":"synthetic-refresh","id_token":"e30.\(claims).fixture"}}
        """.utf8)
        try data.write(to: fixture.authFile)
        return try CodexCredentialFileAccess.withFixtureScope(.init(roots: [fixture.root])) {
            try CodexNamedAccountDiscovery.read(fileURL: fixture.authFile)
        }
    }

    private static func expectDescendantStopped(_ fixture: CodexAccountActivityFixture) async throws {
        let pid = try #require(Int32(fixture.text("child-pid").trimmingCharacters(in: .whitespacesAndNewlines)))
        let deadline = ContinuousClock.now.advanced(by: .seconds(2))
        while kill(pid, 0) == 0, ContinuousClock.now < deadline {
            try await Task.sleep(for: .milliseconds(10))
        }
        #expect(kill(pid, 0) == -1)
        #expect(errno == ESRCH)
    }
}
#endif
