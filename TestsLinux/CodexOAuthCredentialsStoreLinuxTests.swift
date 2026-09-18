import Foundation
import Testing
@testable import CodexBarCore

@Suite
struct CodexOAuthCredentialsStoreLinuxTests {
    @Test
    func saveKeepsAuthJSONPrivate() throws {
        #if os(macOS) || os(Linux)
        let codexHome = FileManager.default.temporaryDirectory
            .appendingPathComponent("codex-oauth-permissions-\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: codexHome) }

        let credentials = CodexOAuthCredentials(
            accessToken: "access-token",
            refreshToken: "refresh-token",
            idToken: "id-token",
            accountId: "account-123",
            lastRefresh: Date())

        try CodexCredentialFileAccess.withFixtureScope(.init(roots: [codexHome])) {
            try CodexOAuthCredentialsStore.save(credentials, env: ["CODEX_HOME": codexHome.path])
        }

        let authURL = codexHome.appendingPathComponent("auth.json")
        let attributes = try FileManager.default.attributesOfItem(atPath: authURL.path)
        let permissions = try #require(attributes[.posixPermissions] as? NSNumber)
        #expect(permissions.intValue & 0o777 == 0o600)
        #else
        #expect(Bool(true))
        #endif
    }

    @Test
    func selectedRelativeAuthFileIsLoadedAndUpdated() throws {
        let codexHome = FileManager.default.temporaryDirectory
            .appendingPathComponent("codex-selected-auth-\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: codexHome) }
        try FileManager.default.createDirectory(at: codexHome, withIntermediateDirectories: true)
        let env = ["CODEX_HOME": codexHome.path, "CODEX_AUTH_FILE": "auth-office.json"]
        let selected = codexHome.appendingPathComponent("auth-office.json")
        let defaultAuth = codexHome.appendingPathComponent("auth.json")
        let defaultData = #"{"OPENAI_API_KEY":"default-key"}"#.data(using: .utf8)!
        try defaultData.write(to: defaultAuth)

        let credentials = CodexOAuthCredentials(
            accessToken: "selected-access",
            refreshToken: "selected-refresh",
            idToken: nil,
            accountId: "selected-account",
            lastRefresh: Date(timeIntervalSince1970: 1_700_000_000))
        try CodexCredentialFileAccess.withFixtureScope(.init(roots: [codexHome])) {
            try CodexOAuthCredentialsStore.save(credentials, env: env)
            let loaded = try CodexOAuthCredentialsStore.load(env: env)
            #expect(loaded.accessToken == "selected-access")
            #expect(loaded.accountId == "selected-account")
        }
        #expect(FileManager.default.fileExists(atPath: selected.path))
        #expect(try Data(contentsOf: defaultAuth) == defaultData)
    }

    @Test
    func selectedAbsoluteAuthFileIsLoaded() throws {
        let root = FileManager.default.temporaryDirectory
            .appendingPathComponent("codex-absolute-auth-\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: root) }
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        let selected = root.appendingPathComponent("session.json")
        try #"{"OPENAI_API_KEY":"absolute-key"}"#.data(using: .utf8)!.write(to: selected)
        let env = ["CODEX_HOME": root.path, "CODEX_AUTH_FILE": selected.path]

        let loaded = try CodexCredentialFileAccess.withFixtureScope(.init(roots: [root])) {
            try CodexOAuthCredentialsStore.load(env: env)
        }
        #expect(loaded.accessToken == "absolute-key")
    }

    @Test
    func selectedAuthFileRejectsNestedRelativePathAndSymlink() throws {
        let root = FileManager.default.temporaryDirectory
            .appendingPathComponent("codex-invalid-auth-\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: root) }
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)

        #expect(throws: CodexOAuthCredentialsError.self) {
            try CodexOAuthCredentialsStore.load(env: [
                "CODEX_HOME": root.path,
                "CODEX_AUTH_FILE": "nested/auth.json",
            ])
        }

        #if os(macOS) || os(Linux)
        let target = root.appendingPathComponent("auth-target.json")
        try #"{"OPENAI_API_KEY":"target-key"}"#.data(using: .utf8)!.write(to: target)
        let link = root.appendingPathComponent("auth-link.json")
        try FileManager.default.createSymbolicLink(at: link, withDestinationURL: target)
        #expect(throws: CodexOAuthCredentialsError.self) {
            try CodexOAuthCredentialsStore.load(env: [
                "CODEX_HOME": root.path,
                "CODEX_AUTH_FILE": link.lastPathComponent,
            ])
        }
        #endif
    }
}
