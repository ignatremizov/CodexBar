import Foundation

public actor NativeWarmupCodexDriver: NativeWarmupDriver {
    public typealias QuotaReader = @Sendable (CodexNamedAccount) async throws -> CodexNamedQuota
    private let account: CodexNamedAccount
    private let binding: NativeWarmupBinding
    private let scratchRoot: URL
    private let runner: NativeWarmupCommandRunner
    private let quotaReader: QuotaReader
    private let now: @Sendable () -> Date
    private var workspace: NativeWarmupWorkspace?

    public init(
        account: CodexNamedAccount,
        binding: NativeWarmupBinding,
        scratchRoot: URL,
        runner: @escaping NativeWarmupCommandRunner = NativeWarmupSubprocess.run,
        quotaReader: @escaping QuotaReader = { try await CodexNamedQuota.fetch(account: $0) },
        now: @escaping @Sendable () -> Date = { Date() })
    {
        self.account = account
        self.binding = binding
        self.scratchRoot = scratchRoot
        self.runner = runner
        self.quotaReader = quotaReader
        self.now = now
    }

    public static func makeBinding(
        account: CodexNamedAccount,
        model: String,
        executableURL: URL) throws -> NativeWarmupBinding
    {
        guard let identity = account.identityKey, account.fileURL.path.hasPrefix("/") else {
            throw NativeWarmupError.credentialsUnavailable
        }
        let binding = try NativeWarmupBinding(
            provider: .codex,
            pool: .codex,
            identity: identity,
            model: model,
            executablePath: executableURL.path,
            executableFingerprint: NativeWarmupIsolation.executableFingerprint(at: executableURL))
        guard binding.isValid else { throw NativeWarmupError.invalidBinding }
        return binding
    }

    public func currentBinding() throws -> NativeWarmupBinding {
        guard CodexNamedAccountDiscovery.stillMatches(self.account) else {
            throw NativeWarmupError.credentialsUnavailable
        }
        return try Self.makeBinding(
            account: self.account,
            model: self.binding.model,
            executableURL: URL(fileURLWithPath: self.binding.executablePath))
    }

    public func prepare() async throws {
        guard self.workspace == nil, self.binding.provider == .codex,
              try self.currentBinding() == self.binding
        else { throw NativeWarmupError.invalidBinding }
        let credentials = try CodexNamedAccountDiscovery.credentials(for: self.account)
        guard !credentials.isAPIKey, let accountID = credentials.accountId, !accountID.isEmpty,
              let idToken = credentials.idToken, !idToken.isEmpty,
              let expiry = credentials.expiresAt, expiry > self.now().addingTimeInterval(240)
        else { throw NativeWarmupError.credentialsUnavailable }
        let workspace = try NativeWarmupWorkspace(parent: self.scratchRoot)
        self.workspace = workspace
        // Copy only the selected credential into a disposable, private home. The source file is never
        // handed to the subprocess, refreshed, overwritten, switched, or accompanied by shared settings.
        let snapshot: [String: Any] = [
            "auth_mode": "chatgpt",
            "tokens": [
                "account_id": accountID,
                "access_token": credentials.accessToken,
                "id_token": idToken,
                "refresh_token": "",
            ],
        ]
        try workspace.write(
            JSONSerialization.data(withJSONObject: snapshot),
            relativePath: "codex/auth.json")
        try workspace.write(Self.catalogue(model: self.binding.model), relativePath: "models.json")
        let version = try await self.run(["--version"], timeout: 10)
        // Version spelling plus actual capability discovery: no guessed fork release number.
        guard NativeWarmupSubprocess.supportsVersion(version.stdout, prefix: "codex-cli ", minimum: [0, 1, 0]) else {
            throw NativeWarmupError.unsupportedCLI
        }
        let help = try await self.run(["exec", "--help"], timeout: 10)
        for flag in ["--ephemeral", "--ignore-user-config", "--sandbox", "--model", "--json"] {
            guard NativeWarmupSubprocess.advertises(flag, in: help) else {
                throw NativeWarmupError.unsupportedCLI
            }
        }
    }

    public func readQuota() async throws -> NativeWarmupQuota {
        let quota = try await self.quotaReader(self.account)
        guard try self.currentBinding() == self.binding else { throw NativeWarmupError.invalidBinding }
        return NativeWarmupQuota(binding: self.binding, quota: quota)
    }

    public func sendPing() async throws -> Bool {
        guard let workspace = self.workspace, try self.currentBinding() == self.binding else {
            throw NativeWarmupError.invalidBinding
        }
        let arguments = try Self.pingArguments(
            model: self.binding.model,
            catalogue: workspace.root.appendingPathComponent("models.json"))
        let output = try await self.run(arguments, timeout: 90)
        var completed = false
        for line in output.stdout.split(separator: "\n") {
            guard let event = try? JSONSerialization.jsonObject(with: Data(line.utf8)) as? [String: Any],
                  let type = event["type"] as? String else { return false }
            if type == "error" || type == "turn.failed" { return false }
            if type == "turn.completed" {
                guard !completed else { return false }
                completed = true
            }
            if let item = event["item"] as? [String: Any], let kind = item["type"] as? String,
               !["agent_message", "reasoning"].contains(kind) { return false }
        }
        return completed
    }

    public func cleanup() throws {
        try self.workspace?.remove()
        self.workspace = nil
    }

    public static func pingArguments(model: String, catalogue: URL) throws -> [String] {
        guard model.range(of: #"^[a-zA-Z0-9_.-]{1,100}$"#, options: .regularExpression) != nil,
              catalogue.isFileURL else { throw NativeWarmupError.invalidBinding }
        let encoder = JSONEncoder()
        // These JSON string escapes also form a TOML basic string, except for JSON's optional `\/`.
        encoder.outputFormatting = [.withoutEscapingSlashes]
        guard let quoted = try String(bytes: encoder.encode(catalogue.path), encoding: .utf8) else {
            throw NativeWarmupError.invalidBinding
        }
        var arguments = [
            "exec",
            "--ephemeral",
            "--ignore-user-config",
            "--skip-git-repo-check",
            "--sandbox",
            "read-only",
            "--color",
            "never",
            "--json",
            "--model",
            model,
            "-c",
            "model_catalog_json=\(quoted)",
        ]
        for setting in [
            "approval_policy=\"never\"",
            "forced_login_method=\"chatgpt\"",
            "model_provider=\"openai\"",
            "cli_auth_credentials_store=\"file\"",
            "analytics.enabled=false",
            "feedback.enabled=false",
            "project_doc_max_bytes=0",
            "model_reasoning_effort=\"low\"",
            "model_verbosity=\"low\"",
            "history.persistence=\"none\"",
            "web_search=\"disabled\"",
            "features.shell_tool=false",
            "features.unified_exec=false",
            "features.plugins=false",
            "features.hooks=false",
            "features.apps=false",
            "features.memories=false",
            "features.multi_agent=false",
            "features.multi_agent_v2=false",
            "agents.enabled=false",
            "features.browser_use=false",
            "features.computer_use=false",
            "features.js_repl=false",
            "features.code_mode=false",
            "features.code_mode_host=false",
            "features.code_mode_only=false",
            "features.view_image=false",
            "features.sleep_tool=false",
            "features.image_generation=false",
            "features.skip_host_skill_discovery=true",
            "skills.bundled.enabled=false",
            "skills.include_instructions=false",
            "tools.update_plan.enabled=false",
            "tools.experimental_request_user_input.enabled=false",
            "instructions=\"\"",
            "developer_instructions=\"\"",
            "include_permissions_instructions=false",
            "include_apps_instructions=false",
            "include_collaboration_mode_instructions=false",
            "include_environment_context=false",
        ] {
            arguments += ["-c", setting]
        }
        return arguments + ["ping"]
    }

    private func run(_ arguments: [String], timeout: TimeInterval) async throws -> NativeWarmupCommandOutput {
        guard let workspace = self.workspace else { throw NativeWarmupError.unavailable }
        var environment = workspace.environment
        environment["CODEX_AUTH_FILE"] = workspace.root.appendingPathComponent("codex/auth.json").path
        environment["CODEX_INTERNAL_APP_SERVER_REMOTE_CONTROL_DISABLED"] = "1"
        return try await NativeWarmupSubprocess.bounded(self.runner(NativeWarmupCommand(
            executable: self.binding.executablePath,
            arguments: arguments,
            environment: environment,
            directory: workspace.work,
            timeout: timeout)))
    }

    private static func catalogue(model: String) throws -> Data {
        // Build a single explicit model entry from the recovered catalogue schema. Do not import the
        // Linux bundled catalogue or expose its model list/default. No tools or model-specific prose.
        let entry: [String: Any] = [
            "slug": model,
            "display_name": model,
            "description": "Explicit warm-up model",
            "base_instructions": "",
            "model_messages": NSNull(),
            "prefer_websockets": false,
            "support_verbosity": true,
            "default_verbosity": "low",
            "apply_patch_tool_type": NSNull(),
            "web_search_tool_type": "text_and_image",
            "input_modalities": ["text"],
            "supports_image_detail_original": false,
            "truncation_policy": ["mode": "tokens", "limit": 4096],
            "supports_parallel_tool_calls": false,
            "tool_mode": "direct",
            "multi_agent_version": "disabled",
            "use_responses_lite": false,
            "include_skills_usage_instructions": false,
            "include_apps_usage_instructions": false,
            "include_plugin_usage_instructions": false,
            "node_repl_auto_review_required": false,
            "node_repl_disabled": true,
            "auto_review_model_override": NSNull(),
            "model_specialty": NSNull(),
            "context_window": 4096,
            "max_context_window": 4096,
            "auto_compact_token_limit": NSNull(),
            "default_reasoning_summary": "none",
            "default_reasoning_level": "low",
            "supported_reasoning_levels": [["effort": "low", "description": "Minimal warm-up"]],
            "shell_type": "unified_exec",
            "visibility": "list",
            "supported_in_api": true,
            "availability_nux": NSNull(),
            "upgrade": NSNull(),
            "priority": 0,
            "experimental_supported_tools": [],
            "supports_search_tool": false,
            "default_service_tier": NSNull(),
            "service_tiers": [],
            "additional_speed_tiers": [],
            "supports_reasoning_summary_parameter": false,
            "supports_reasoning_summaries": false,
        ]
        return try JSONSerialization.data(withJSONObject: ["models": [entry]])
    }
}
