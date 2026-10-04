import Foundation
import Testing
@testable import CodexBarCore

struct CodexNamedAuthFingerprintTests {
    @Test(arguments: [false, true])
    func `named auth fingerprints follow the selected file and retain the default account`(absolute: Bool) throws {
        let root = FileManager.default.temporaryDirectory
            .appendingPathComponent("codex-fingerprint-\(UUID())", isDirectory: true)
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: root) }

        let defaultURL = root.appendingPathComponent("auth.json")
        let selectedURL = root.appendingPathComponent("auth-fixture.json")
        let defaultData = Data(#"{"OPENAI_API_KEY":"default-fixture"}"#.utf8)
        let selectedData = Data(#"{"OPENAI_API_KEY":"selected-fixture"}"#.utf8)
        let replacementData = Data(#"{"OPENAI_API_KEY":"replacement-fixture"}"#.utf8)
        try defaultData.write(to: defaultURL)
        try selectedData.write(to: selectedURL)
        let environment = [
            "CODEX_HOME": root.path,
            "CODEX_AUTH_FILE": absolute ? selectedURL.path : selectedURL.lastPathComponent,
        ]

        try CodexCredentialFileAccess.withFixtureScope(.init(roots: [root])) {
            #expect(CodexAuthFingerprint.fingerprint(env: environment) == CodexAuthFingerprint
                .fingerprint(data: selectedData))
            try replacementData.write(to: selectedURL)
            #expect(CodexAuthFingerprint.fingerprint(env: environment) == CodexAuthFingerprint
                .fingerprint(data: replacementData))
            #expect(CodexAuthFingerprint.fingerprint(homePath: root.path) == CodexAuthFingerprint
                .fingerprint(data: defaultData))
            #expect(try Data(contentsOf: defaultURL) == defaultData)
        }
    }

    @Test(arguments: ["missing.json", "nested/auth.json"])
    func `invalid or absent selected auth never borrows the default fingerprint`(selector: String) throws {
        let root = FileManager.default.temporaryDirectory
            .appendingPathComponent("codex-fingerprint-missing-\(UUID())", isDirectory: true)
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: root) }
        let defaultData = Data(#"{"OPENAI_API_KEY":"default-fixture"}"#.utf8)
        try defaultData.write(to: root.appendingPathComponent("auth.json"))

        CodexCredentialFileAccess.withFixtureScope(.init(roots: [root])) {
            #expect(CodexAuthFingerprint.fingerprint(homePath: root.path) == CodexAuthFingerprint
                .fingerprint(data: defaultData))
            #expect(CodexAuthFingerprint.fingerprint(env: [
                "CODEX_HOME": root.path,
                "CODEX_AUTH_FILE": selector,
            ]) == nil)
        }
    }
}
