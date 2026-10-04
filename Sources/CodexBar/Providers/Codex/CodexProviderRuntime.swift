import CodexBarCore
import Foundation

@MainActor
final class CodexProviderRuntime: ProviderRuntime {
    let id: UsageProvider = .codex

    func start(context: ProviderRuntimeContext) {
        self.settingsDidChange(context: context)
        context.store.namedCodexAccounts?.start()
    }

    func stop(context: ProviderRuntimeContext) {
        context.store.namedCodexAccounts?.stop()
    }

    func settingsDidChange(context: ProviderRuntimeContext) {
        let frequency = context.settings.refreshFrequency
        context.store.namedCodexAccounts?.pollInterval = frequency == .manual ? .infinity : frequency.seconds ?? 300
    }

    func perform(action: ProviderRuntimeAction, context: ProviderRuntimeContext) async {
        switch action {
        case let .openAIWebAccessToggled(enabled):
            guard enabled == false else { return }
            context.store.resetOpenAIWebState()
        case .forceSessionRefresh:
            break
        }
    }
}
