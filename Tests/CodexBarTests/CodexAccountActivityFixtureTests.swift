#if os(macOS)
import Darwin
import Foundation
import Testing
@testable import CodexBarCore

/// All files are synthetic, under this checkout, and never a user's actual Codex home.
struct CodexAccountActivityFixture: Sendable {
    enum Behavior: String, CaseIterable, Sendable {
        case success, partial, wrongHome, wrongProfile, unsupported, remoteError, malformed, invalidValues
        case interactive, lateInteractive, flood, stderrFlood, exitEarly, closedInput, hang, stubborn
    }

    let root: URL
    let temporaryRoot: URL
    let authFile: URL
    let executable: URL

    init(_ behavior: Behavior = .success) throws {
        let repository = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        self.root = repository.appendingPathComponent(".local/macos-intel-activity-fixtures/\(UUID().uuidString)")
        self.temporaryRoot = self.root.appendingPathComponent("private")
        self.authFile = self.root.appendingPathComponent("auth-fixture.json")
        self.executable = self.root.appendingPathComponent("fake-codex")
        try FileManager.default.createDirectory(
            at: self.temporaryRoot,
            withIntermediateDirectories: true,
            attributes: [.posixPermissions: 0o700])
        // The transport must not read this file; eligibility belongs to the caller's identity callback.
        try Data("synthetic-auth-selector-only".utf8).write(to: self.authFile)
        let profile = try CodexAccountActivityProfile.opaqueID(authFile: self.authFile)
        let script = Self.script(behavior: behavior, profile: profile)
        try script.write(to: self.executable, atomically: false, encoding: .utf8)
        try FileManager.default.setAttributes([.posixPermissions: 0o700], ofItemAtPath: self.executable.path)
    }

    static var fastLimits: CodexAccountActivityClient.Limits {
        .init(queryTimeout: 5, closeTimeout: 0.1, terminateGrace: 0.1, outputBytes: 32768)
    }

    func fetch(
        limits: CodexAccountActivityClient.Limits = Self.fastLimits,
        identityStillMatches: @escaping @Sendable () -> Bool = { true }) async throws -> CodexAccountActivity
    {
        try await CodexCredentialFileAccess.withFixtureScope(.init(roots: [self.root])) {
            try await CodexAccountActivityClient(limits: limits).fetch(
                executable: self.executable.path,
                authFile: self.authFile,
                temporaryRoot: self.temporaryRoot,
                environment: [
                    "PATH": "/usr/bin:/bin",
                    "LANG": "C",
                    "OPENAI_API_KEY": "fixture-secret-never-forward",
                    "CODEX_AUTH_FILE": "/fixture/wrong-auth",
                    "CODEX_HOME": "/fixture/wrong-home",
                    "HOME": "/fixture/wrong-home",
                    "DYLD_INSERT_LIBRARIES": "/fixture/no-library",
                    "CODEX_INTERNAL_APP_SERVER_REMOTE_CONTROL_DISABLED": "0",
                ],
                identityStillMatches: identityStillMatches)
        }
    }

    func file(_ name: String) -> URL { self.root.appendingPathComponent(name) }

    func text(_ name: String) -> String {
        (try? String(contentsOf: self.file(name), encoding: .utf8)) ?? ""
    }

    func methods() throws -> [String] {
        try self.text("requests").split(separator: "\n").map {
            let message = try #require(JSONSerialization.jsonObject(with: Data($0.utf8)) as? [String: Any])
            return try #require(message["method"] as? String)
        }
    }

    func assertCleanedUp() throws {
        #expect(try FileManager.default.contentsOfDirectory(atPath: self.temporaryRoot.path).isEmpty)
        let pid = try #require(Int32(self.text("pid").trimmingCharacters(in: .whitespacesAndNewlines)))
        #expect(kill(pid, 0) == -1)
        #expect(errno == ESRCH)
        let cwd = self.text("cwd").trimmingCharacters(in: .whitespacesAndNewlines)
        #expect(!cwd.isEmpty)
        #expect(!FileManager.default.fileExists(atPath: cwd))
    }

    func waitForUsage() async throws {
        let deadline = ContinuousClock.now.advanced(by: .seconds(5))
        while (try? self.methods().contains("account/usage/read")) != true || self.text("child-pid").isEmpty,
              ContinuousClock.now < deadline
        {
            try await Task.sleep(for: .milliseconds(10))
        }
        try #require(try self.methods().contains("account/usage/read"))
        try #require(!self.text("child-pid").isEmpty)
    }

    func remove() { try? FileManager.default.removeItem(at: self.root) }

    private static func script(behavior: Behavior, profile: String) -> String {
        """
        #!/bin/sh
        root=${0%/*}
        behavior='\(behavior.rawValue)'
        printf '%s\\n' "$$" > "$root/pid"
        printf '%s\\n' "$PWD" > "$root/cwd"
        printf '%s\\n' "$@" > "$root/args"
        /usr/bin/env > "$root/env"
        /usr/bin/stat -f '%Lp' "$PWD" "$HOME" "$CODEX_HOME" > "$root/modes"
        request() { IFS= read -r line || exit 8; printf '%s\\n' "$line" >> "$root/requests"; }
        request
        if [ "$behavior" = closedInput ]; then exec 0<&-; fi
        printf '%s\\n' '{"method":"fixture/notification","params":{}}' '{"id":867,"result":{}}'
        if [ "$behavior" = wrongHome ]; then
          printf '%s\\n' '{"id":1,"result":{"codexHome":"/fixture/wrong"}}'
        else
          printf '{"id":1,"result":{"codexHome":"%s"}}\\n' "$CODEX_HOME"
        fi
        request
        request
        if [ "$behavior" = wrongProfile ]; then
          printf '%s\\n' '{"id":2,"result":{"authProfile":{"profileOpaqueId":"wrong"}}}'
        else
          printf '%s\\n' '{"id":2,"result":{"authProfile":{"profileOpaqueId":"\(profile)"}}}'
        fi
        request
        case "$behavior" in
          hang)
            /bin/sleep 60 &
            printf '%s\\n' "$!" > "$root/child-pid"
            wait
            ;;
          unsupported)
            printf '%s\\n' '{"id":3,"error":{"code":-32601,"message":"fixture-secret-rpc"}}'
            printf '%s\\n' 'fixture-secret-stderr' >&2
            ;;
          remoteError)
            printf '%s\\n' '{"id":3,"error":{"code":-1,"message":"fixture-secret-rpc"}}'
            ;;
          malformed) printf '%s\\n' '{fixture-secret-malformed' ;;
          invalidValues) printf '%s\\n' '{"id":3,"result":{"summary":{"lifetimeTokens":-1}}}' ;;
          interactive)
            printf '%s\\n' '{"id":98,"method":"item/commandExecution/requestApproval","params":{}}'
            ;;
          flood|stderrFlood)
            if [ "$behavior" = flood ]; then printf '%40000s' x; else printf '%40000s' x >&2; fi
            ;;
          exitEarly) exit 7 ;;
          *)
            if [ "$behavior" = partial ]; then
              printf '%s' '{"id":3,"result":{"summary":'
              /bin/sleep 0.03
              printf '%s\\n' '{"lifetimeTokens":42},"dailyUsageBuckets":[{"startDate":"2030-01-01","tokens":2}]}}'
            else
              printf '%s\\n' '{"id":3,"result":{"summary":{"lifetimeTokens":42},"dailyUsageBuckets":null}}'
            fi
            if [ "$behavior" = lateInteractive ]; then
              printf '%s\\n' '{"id":99,"method":"fixture/approval","params":{}}'
            fi
            ;;
        esac
        while IFS= read -r line; do printf '%s\\n' "$line" >> "$root/requests"; done
        printf '%s\\n' 'eof' > "$root/eof"
        if [ "$behavior" = stubborn ]; then
          trap '' TERM
          /bin/sleep 60 &
          printf '%s\\n' "$!" > "$root/child-pid"
          wait
        fi
        exit 0
        """
    }
}
#endif
