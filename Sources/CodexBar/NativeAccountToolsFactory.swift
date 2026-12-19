import CodexBarCore
import Foundation

@MainActor
enum NativeAccountToolsFactory {
    static func namedAccounts(
        environment: [String: String],
        stateURL: URL? = nil,
        temporaryRoot: URL? = nil) throws -> CodexNamedAccountsModel
    {
        if CodexCredentialFileAccess.isTestContext {
            guard stateURL != nil, temporaryRoot != nil, environment["CODEX_HOME"]?.hasPrefix("/") == true else {
                throw CodexAccountActivityError.invalidRequest
            }
        }
        let home = CodexHomeScope.ambientHomeURL(env: environment)
        let resolvedStateURL = stateURL ?? CodexBarConfigStore.defaultURL(environment: environment)
            .deletingLastPathComponent().appendingPathComponent("native-account-tools.json")
        let resolvedTemporaryRoot = temporaryRoot ?? FileManager.default.temporaryDirectory
        return CodexNamedAccountsModel(
            home: home,
            temporaryRoot: resolvedTemporaryRoot,
            persistence: FileNativeAccountToolsStore(fileURL: resolvedStateURL),
            dependencies: .init(activity: { selector, account, root in
                let executable = try Self.resolveExecutable(selector, environment: environment)
                return try await CodexAccountActivityClient().fetch(
                    executable: executable,
                    authFile: account.fileURL,
                    temporaryRoot: root,
                    environment: environment,
                    identityStillMatches: { CodexNamedAccountDiscovery.stillMatches(account) })
            }, activitySource: { selector in
                let executable = try Self.resolveExecutable(selector, environment: environment)
                let resolved = URL(fileURLWithPath: executable).resolvingSymlinksInPath()
                guard CodexCredentialFileAccess.permits(resolved)
                else { throw CodexAccountActivityError.invalidRequest }
                let attributes = try FileManager.default.attributesOfItem(atPath: resolved.path)
                guard let modified = attributes[.modificationDate] as? Date,
                      let size = attributes[.size] as? NSNumber,
                      let inode = attributes[.systemFileNumber] as? NSNumber
                else {
                    throw CodexAccountActivityError.invalidRequest
                }
                let source = [
                    resolved.path,
                    size.stringValue,
                    inode.stringValue,
                    String(modified.timeIntervalSince1970),
                ]
                return try CodexAuthFingerprint.fingerprint(data: JSONEncoder().encode(source))
            }, warmupDriver: { selection in
                let executable = try Self.resolveExecutable(selection.executable, environment: environment)
                let executableURL = URL(fileURLWithPath: executable)
                if let account = selection.account, selection.pool == .codex {
                    let binding = try NativeWarmupCodexDriver.makeBinding(
                        account: account,
                        model: selection.model,
                        executableURL: executableURL)
                    return NativeWarmupCodexDriver(
                        account: account,
                        binding: binding,
                        scratchRoot: selection.temporaryRoot)
                }
                let binding = try NativeWarmupAntigravityDriver.makeBinding(
                    credentialFile: selection.credentialFile,
                    model: selection.model,
                    pool: selection.pool,
                    executableURL: executableURL,
                    now: Date())
                return NativeWarmupAntigravityDriver(
                    credentialFile: selection.credentialFile,
                    binding: binding,
                    scratchRoot: selection.temporaryRoot)
            }))
    }

    /// Resolve without launching shells, probing a CLI, or reading its configuration.
    nonisolated static func resolveExecutable(_ selector: String, environment: [String: String]) throws -> String {
        let value = selector.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !value.isEmpty, !value.unicodeScalars.contains(where: CharacterSet.controlCharacters.contains) else {
            throw CodexAccountActivityError.invalidRequest
        }
        if value.hasPrefix("/"), CodexCredentialFileAccess.permits(URL(fileURLWithPath: value)),
           FileManager.default.isExecutableFile(atPath: value) { return value }
        guard !value.contains("/") else { throw CodexAccountActivityError.launchFailed }
        let homeLocalBin = environment["HOME"].flatMap { $0.hasPrefix("/") ? "\($0)/.local/bin" : nil }
        let searchPath = [
            environment["PATH"] ?? "/usr/bin:/bin",
            homeLocalBin,
            "/usr/local/bin",
            "/opt/homebrew/bin",
        ].compactMap(\.self).joined(separator: ":")
        for directory in searchPath.split(separator: ":") where directory.hasPrefix("/") {
            let url = URL(fileURLWithPath: String(directory), isDirectory: true).appendingPathComponent(value)
            if CodexCredentialFileAccess.permits(url), FileManager.default.isExecutableFile(atPath: url.path) {
                return url.path
            }
        }
        throw CodexAccountActivityError.launchFailed
    }
}
