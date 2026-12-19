import AppKit
import CodexBarCore
import Observation

extension StatusItemController {
    func observeNamedQuotaAvailability() {
        withObservationTracking {
            _ = self.store.namedCodexAccounts?.document.discoveryEnabled
        } onChange: { [weak self] in
            Task { @MainActor [weak self] in
                guard let self, !self.hasPreparedForAppShutdown else { return }
                self.observeNamedQuotaAvailability()
                self.updateNamedQuotaRouting()
            }
        }
    }

    @discardableResult
    func configureNamedQuotaRoute(_ item: NSStatusItem, provider: UsageProvider?) -> Bool {
        let enabled = NamedQuotaPopupRouting.usesPanel(
            namedAccountsEnabled: self.store.namedCodexAccounts?.document.discoveryEnabled == true,
            codexEnabled: self.store.isEnabled(.codex),
            provider: provider)
        if enabled {
            item.menu = nil
            item.button?.target = self
            item.button?.action = #selector(self.toggleNamedQuotaPopup(_:))
            item.button?.sendAction(on: [.leftMouseUp, .rightMouseUp])
        } else if item.button?.action == #selector(self.toggleNamedQuotaPopup(_:)) {
            item.button?.target = nil
            item.button?.action = nil
            self.namedQuotaPopup?.hide()
        }
        return enabled
    }

    @objc func toggleNamedQuotaPopup(_ sender: NSStatusBarButton) {
        guard !self.hasPreparedForAppShutdown,
              let model = self.store.namedCodexAccounts,
              model.document.discoveryEnabled,
              let window = sender.window,
              let screen = window.screen
        else { return }
        self.namedQuotaAnchorButton = sender
        if NSApp.currentEvent?.type == .rightMouseUp {
            self.showNamedQuotaDetails()
            return
        }
        if self.namedQuotaPopup == nil {
            self.namedQuotaPopup = NamedQuotaPopupController(content: NamedQuotaPopupModelView(
                model: model,
                usageStore: self.store,
                settingsStore: self.settings,
                refreshAntigravity: { [weak self] in await self?.refreshNamedQuotaAntigravity() },
                refreshProviders: { [weak self] in await self?.refreshNamedQuotaProviders() },
                details: { [weak self] in self?.showNamedQuotaDetails() },
                settings: { [weak self] in self?.showNamedQuotaSettings() },
                close: { [weak self] in self?.namedQuotaPopup?.hide() },
                quit: { [weak self] in self?.quit() }))
        }
        let antigravity: NamedQuotaPopupAntigravityInput? = self.store.isEnabled(.antigravity) ?
            NamedQuotaPopupAntigravityInput(
                snapshot: self.store.snapshot(for: .antigravity),
                error: self.store.error(for: .antigravity),
                refreshing: self.store.refreshingProviders.contains(.antigravity)) : nil
        let projection = NamedQuotaPopupPresentation(
            model: model,
            antigravity: antigravity,
            hidePersonalInfo: self.settings.hidePersonalInfo,
            showUsed: self.settings.usageBarsShowUsed,
            showPace: self.settings.paceVisible,
            workDays: self.settings.weeklyProgressWorkDays,
            now: Date())
        self.namedQuotaPopup?.toggle(
            anchor: window.convertToScreen(sender.convert(sender.bounds, to: nil)),
            screen: screen,
            desired: projection.desiredSize(availableWidth: screen.visibleFrame.width))
    }

    private func refreshNamedQuotaAntigravity() async {
        guard !Task.isCancelled, !self.hasPreparedForAppShutdown, self.store.isEnabled(.antigravity) else { return }
        await self.performStoreRefresh(
            for: .antigravity,
            refreshOpenMenusWhenComplete: false,
            interaction: .userInitiated)
    }

    @objc func showNamedQuotaSettings() {
        self.namedQuotaPopup?.hide()
        self.settingsOpenHandler?(.provider(UsageProvider.codex.instanceID))
    }

    /// Explicit footer refresh: selected named quota plus other configured providers.
    /// Never borrow the ambient Codex account's credits/plan for the named selection.
    private func refreshNamedQuotaProviders() async {
        guard let model = self.store.namedCodexAccounts else { return }
        if let id = model.selectedID { await model.refreshQuota(id: id) }
        for instance in self.store.enabledProviders() where instance != UsageProvider.codex.instanceID {
            guard !Task.isCancelled, !self.hasPreparedForAppShutdown else { return }
            if let provider = instance.firstPartyProvider {
                await self.performStoreRefresh(
                    for: provider,
                    refreshOpenMenusWhenComplete: false,
                    interaction: .userInitiated)
            } else {
                await self.store.refreshUserPlugin(instance)
            }
        }
    }

    private func showNamedQuotaDetails() {
        self.namedQuotaPopup?.hide()
        guard let button = self.namedQuotaAnchorButton,
              let menu = NamedQuotaDetailsMenu.resolve(
                  merged: self.mergedMenu,
                  codex: self.providerMenus[UsageProvider.codex.instanceID],
                  mergeIcons: self.shouldMergeIcons)
        else { return }
        // Keep the rich menu a ROOT. Its existing tracking, refresh, account switching
        // and nested chart reconciliation depend on both root identity and item ordering.
        // Scope is labeled in the primary popup; do not insert rows into this existing menu.
        self.namedQuotaDetailsMenu = menu
        defer { self.namedQuotaDetailsMenu = nil }
        menu.popUp(positioning: nil, at: NSPoint(x: 0, y: button.bounds.minY - 6), in: button)
    }
}

@MainActor
enum NamedQuotaDetailsMenu {
    static func resolve(merged: NSMenu?, codex: NSMenu?, mergeIcons: Bool) -> NSMenu? {
        guard let menu = mergeIcons ? merged : codex, menu.supermenu == nil else { return nil }
        return menu
    }
}
