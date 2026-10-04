import Foundation

public actor NativeWarmupAntigravityDriver: NativeWarmupDriver {
    private let credentialFile: URL?
    private let binding: NativeWarmupBinding
    private let scratchRoot: URL
    private let runner: NativeWarmupCommandRunner
    private let now: @Sendable () -> Date
    private var workspace: NativeWarmupWorkspace?
    private var snapshotExpiresAt: Date?

    public init(
        credentialFile: URL?,
        binding: NativeWarmupBinding,
        scratchRoot: URL,
        runner: @escaping NativeWarmupCommandRunner = NativeWarmupSubprocess.run,
        now: @escaping @Sendable () -> Date = { Date() })
    {
        self.credentialFile = credentialFile
        self.binding = binding
        self.scratchRoot = scratchRoot
        self.runner = runner
        self.now = now
    }

    public static func makeBinding(
        credentialFile: URL?,
        model: String,
        pool: NativeWarmupPool,
        executableURL: URL,
        now: Date) throws -> NativeWarmupBinding
    {
        let credential = try NativeWarmupAntigravityCredential.read(fileURL: credentialFile, now: now)
        let binding = try NativeWarmupBinding(
            provider: .antigravity,
            pool: pool,
            identity: credential.identity,
            model: model,
            executablePath: executableURL.path,
            executableFingerprint: NativeWarmupIsolation.executableFingerprint(at: executableURL))
        guard binding.isValid else { throw NativeWarmupError.invalidBinding }
        return binding
    }

    public func currentBinding() throws -> NativeWarmupBinding {
        try Self.makeBinding(
            credentialFile: self.credentialFile,
            model: self.binding.model,
            pool: self.binding.pool,
            executableURL: URL(fileURLWithPath: self.binding.executablePath),
            now: self.now())
    }

    public func prepare() async throws {
        guard self.workspace == nil, self.binding.provider == .antigravity,
              try self.currentBinding() == self.binding else { throw NativeWarmupError.invalidBinding }
        let credential = try NativeWarmupAntigravityCredential.read(fileURL: self.credentialFile, now: self.now())
        guard credential.identity == self.binding.identity else { throw NativeWarmupError.credentialsUnavailable }
        let workspace = try NativeWarmupWorkspace(parent: self.scratchRoot)
        self.workspace = workspace
        self.snapshotExpiresAt = credential.expiresAt
        try workspace.write(
            credential.privateSnapshot,
            relativePath: "home/.gemini/antigravity-cli/antigravity-oauth-token")
        let settings = try Self.privateSettings()
        try workspace.write(settings, relativePath: "home/.gemini/antigravity-cli/settings.json")
        try workspace.write(settings, relativePath: "home/.gemini/config/config.json")
        let version = try await self.run(["--version"], timeout: 10)
        guard NativeWarmupSubprocess.supportsVersion(version.stdout, minimum: [1, 1, 11]) else {
            throw NativeWarmupError.unsupportedCLI
        }
        let help = try await self.run(["--help"], timeout: 10)
        for flag in ["--output-format", "--print-timeout", "--sandbox", "--model", "--disable-slash-commands"] {
            guard NativeWarmupSubprocess.advertises(flag, in: help) else {
                throw NativeWarmupError.unsupportedCLI
            }
        }
    }

    public func readQuota() async throws -> NativeWarmupQuota {
        let output = try await self.run(
            ["-p", "/usage", "--output-format", "json", "--print-timeout", "60s", "--model", self.binding.model],
            timeout: 90)
        guard try self.currentBinding() == self.binding else { throw NativeWarmupError.invalidBinding }
        return try NativeWarmupAntigravityQuotaParser.parse(
            Data(output.stdout.utf8),
            binding: self.binding,
            now: self.now())
    }

    public func sendPing() async throws -> Bool {
        guard try self.currentBinding() == self.binding else { throw NativeWarmupError.invalidBinding }
        let output = try await self.run(
            [
                "-p",
                "ping",
                "--model",
                self.binding.model,
                "--sandbox",
                "--disable-slash-commands",
                "--output-format",
                "json",
                "--print-timeout",
                "60s",
            ],
            timeout: 90)
        guard let root = try? JSONSerialization.jsonObject(with: Data(output.stdout.utf8)) as? [String: Any],
              root["error"] == nil, root["command"] == nil,
              let result = try? JSONDecoder().decode(PingResult.self, from: Data(output.stdout.utf8))
        else { return false }
        return result.status == "SUCCESS" && result.num_turns == 1
    }

    public func cleanup() throws {
        try self.workspace?.remove()
        self.workspace = nil
        self.snapshotExpiresAt = nil
    }

    private struct PingResult: Decodable {
        let status: String
        let num_turns: Int
        let response: String
    }

    private func run(_ arguments: [String], timeout: TimeInterval) async throws -> NativeWarmupCommandOutput {
        guard let workspace = self.workspace,
              let expiry = self.snapshotExpiresAt, expiry > self.now().addingTimeInterval(timeout + 30)
        else { throw NativeWarmupError.credentialsUnavailable }
        var arguments = arguments
        if !arguments.contains("--version"), !arguments.contains("--help") {
            arguments += ["--log-file", workspace.root.appendingPathComponent("agy.log").path]
        }
        // No inherited Codex selection or bus address. Private native-file credentials only; never refresh.
        var environment = workspace.environment
        environment.removeValue(forKey: "CODEX_HOME")
        return try await NativeWarmupSubprocess.bounded(self.runner(NativeWarmupCommand(
            executable: self.binding.executablePath,
            arguments: arguments,
            environment: environment,
            directory: workspace.work,
            timeout: timeout)))
    }

    private static func privateSettings() throws -> Data {
        try JSONSerialization.data(withJSONObject: [
            "agentMode": "default",
            "toolPermission": "strict",
            "enableTerminalSandbox": true,
            "allowNonWorkspaceAccess": false,
            "useG1Credits": false,
            "enableTelemetry": false,
            "notifications": false,
            "permissions": [
                "deny": [
                    "read_file(*)",
                    "write_file(*)",
                    "command(*)",
                    "unsandboxed(*)",
                    "mcp(*)",
                    "read_url(*)",
                    "execute_url(*)",
                ],
                "allow": [],
                "ask": [],
            ],
        ])
    }
}
