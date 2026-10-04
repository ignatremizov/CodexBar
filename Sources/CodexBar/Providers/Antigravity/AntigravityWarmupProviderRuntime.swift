import CodexBarCore

@MainActor
final class AntigravityWarmupProviderRuntime: ProviderRuntime {
    let id: UsageProvider = .antigravity

    func start(context: ProviderRuntimeContext) {
        context.store.namedCodexAccounts?.start(provider: .antigravity)
    }

    func stop(context: ProviderRuntimeContext) {
        context.store.namedCodexAccounts?.stop(provider: .antigravity)
    }
}
