import AppKit
import CodexBarCore
import SwiftUI

/// One non-modal panel for its entire lifetime. Observation updates only the hosted view:
/// no quota response orders, resizes, repositions, or activates a window.
@MainActor
final class NamedQuotaPopupController {
    let panel: NSPanel
    private var anchor = CGRect.zero
    private var localMonitor: Any?
    private var globalMonitor: Any?
    private var screenObserver: NSObjectProtocol?

    init(content: some View) {
        let panel = QuotaPanel(
            contentRect: .zero,
            styleMask: [.borderless, .nonactivatingPanel],
            backing: .buffered,
            defer: false)
        self.panel = panel
        panel.title = "CodexBar Quotas"
        panel.isReleasedWhenClosed = false
        panel.isOpaque = false
        panel.backgroundColor = .clear
        panel.hasShadow = true
        panel.hidesOnDeactivate = false
        panel.level = .floating
        panel.collectionBehavior = [.transient, .moveToActiveSpace, .fullScreenAuxiliary]
        panel.appearance = NSAppearance(named: .aqua)
        let hosting = NSHostingView(rootView: content)
        hosting.sizingOptions = []
        panel.contentView = hosting
    }

    var isVisible: Bool {
        self.panel.isVisible
    }

    func toggle(anchor: CGRect, screen: NSScreen, desired: CGSize) {
        if self.isVisible {
            self.hide()
            return
        }
        self.anchor = anchor
        self.panel.setFrame(
            NamedQuotaPopupRouting.frame(visible: screen.visibleFrame, anchor: anchor, desired: desired),
            display: false)
        self.installMonitors()
        self.panel.makeKeyAndOrderFront(nil)
    }

    func hide() {
        self.panel.orderOut(nil)
        if let localMonitor { NSEvent.removeMonitor(localMonitor) }
        if let globalMonitor { NSEvent.removeMonitor(globalMonitor) }
        if let screenObserver { NotificationCenter.default.removeObserver(screenObserver) }
        self.localMonitor = nil
        self.globalMonitor = nil
        self.screenObserver = nil
    }

    private func installMonitors() {
        guard self.localMonitor == nil else { return }
        self.localMonitor = NSEvent.addLocalMonitorForEvents(
            matching: [.leftMouseDown, .rightMouseDown, .otherMouseDown, .keyDown])
        { [weak self] event in
            guard let self else { return event }
            if event.type == .keyDown {
                let flags = event.modifierFlags
                if event.window === self.panel,
                   NamedQuotaPopupRouting.dismissesKey(
                       keyCode: event.keyCode,
                       command: flags.contains(.command),
                       shift: flags.contains(.shift),
                       option: flags.contains(.option),
                       control: flags.contains(.control))
                {
                    self.hide()
                    return nil
                }
                return event // Never grab screenshot shortcuts or another window's keyboard.
            }
            self.dismissOutsideClick()
            return event
        }
        self.globalMonitor = NSEvent.addGlobalMonitorForEvents(
            matching: [.leftMouseDown, .rightMouseDown, .otherMouseDown])
        { [weak self] _ in
            Task { @MainActor [weak self] in self?.dismissOutsideClick() }
        }
        // A display disappearing is different from an ordinary quota update.
        self.screenObserver = NotificationCenter.default.addObserver(
            forName: NSApplication.didChangeScreenParametersNotification,
            object: nil,
            queue: .main)
        { [weak self] _ in
            Task { @MainActor [weak self] in self?.hide() }
        }
    }

    private func dismissOutsideClick() {
        guard NSApp.modalWindow == nil else { return }
        if NamedQuotaPopupRouting.dismissesClick(
            point: NSEvent.mouseLocation,
            panel: self.panel.frame,
            anchor: self.anchor)
        {
            self.hide()
        }
    }
}

private final class QuotaPanel: NSPanel {
    override var canBecomeKey: Bool {
        true
    }

    override var canBecomeMain: Bool {
        false
    }
}

/// Only this thin adapter knows the existing account model. The view used by fixture renders
/// and the production panel is otherwise identical.
struct NamedQuotaPopupModelView: View {
    @Bindable var model: CodexNamedAccountsModel
    @Bindable var usageStore: UsageStore
    @Bindable var settingsStore: SettingsStore
    let refreshAntigravity: @MainActor () async -> Void
    let refreshProviders: @MainActor () async -> Void
    let details: () -> Void
    let settings: () -> Void
    let close: () -> Void
    let quit: () -> Void
    @State private var refreshing = false

    private var antigravityInput: NamedQuotaPopupAntigravityInput? {
        guard self.usageStore.isEnabled(.antigravity) else { return nil }
        return NamedQuotaPopupAntigravityInput(
            snapshot: self.usageStore.snapshot(for: .antigravity),
            error: self.usageStore.error(for: .antigravity),
            refreshing: self.usageStore.refreshingProviders.contains(.antigravity))
    }

    var body: some View {
        TimelineView(.periodic(from: .now, by: 30)) { context in
            NamedQuotaPopupView(
                presentation: NamedQuotaPopupPresentation(
                    model: self.model,
                    antigravity: self.antigravityInput,
                    hidePersonalInfo: self.settingsStore.hidePersonalInfo,
                    showUsed: self.settingsStore.usageBarsShowUsed,
                    showPace: self.settingsStore.paceVisible,
                    workDays: self.settingsStore.weeklyProgressWorkDays,
                    now: context.date),
                select: { self.model.select($0) },
                check: { id in Task { await self.model.refreshQuota(id: id) } },
                checkAll: { Task { await self.model.checkAll(activity: false) } },
                refreshAntigravity: { Task { await self.refreshAntigravity() } },
                pingWarmup: { control, title in self.handlePing(control: control, title: title) },
                toggleWarmup: { control, title, enabled in
                    self.handleToggle(control: control, title: title, enabled: enabled)
                },
                toggleFollowup: { control, title, enabled in
                    self.handleFollowup(control: control, title: title, enabled: enabled)
                },
                refresh: {
                    guard !self.refreshing else { return }
                    self.refreshing = true
                    Task {
                        await self.refreshProviders()
                        self.refreshing = false
                    }
                },
                details: self.details,
                settings: self.settings,
                close: self.close,
                quit: self.quit,
                refreshing: self.refreshing)
        }
    }

    private func handlePing(control: NamedQuotaPopupWarmupControl, title: String) {
        guard control.pool == .codex else {
            let modelName = self.configuredModel(for: control.pool)
            self.confirmAndPingAntigravity(pool: control.pool, modelName: modelName)
            return
        }
        let message = """
        Send one ephemeral ping to \(title)?

        This uses quota and may start its next usage window. No rollout is saved. \
        The active account is not switched.
        """
        guard Self.confirm(title: "Send a quota-consuming ping?", message: message, confirmLabel: "Send ping") else {
            return
        }
        self.model.ping(pool: .codex, accountID: control.accountID)
    }

    private func confirmAndPingAntigravity(pool: NativeWarmupPool, modelName: String) {
        let message = """
        Send one ping using the agy CLI credential file and \(modelName)?

        This uses Antigravity quota. The model runs in a temporary profile with paid AI credits disabled.
        """
        guard Self.confirm(title: "Send a quota-consuming ping?", message: message, confirmLabel: "Send ping") else {
            return
        }
        self.model.ping(pool: pool, accountID: nil)
    }

    private func handleToggle(control: NamedQuotaPopupWarmupControl, title: String, enabled: Bool) {
        var next = self.model.warmupRecord(pool: control.pool, accountID: control.accountID)?.preferences
            ?? NativeWarmupPreferences()
        if control.isMorning {
            next.dailyEnabled = enabled
            if !enabled { next.followupEnabled = false }
        } else {
            next.weeklyEnabled = enabled
        }
        if !enabled {
            if !next.weeklyEnabled, !next.dailyEnabled, !next.followupEnabled {
                self.model.disableWarmups(pool: control.pool, accountID: control.accountID)
            } else {
                Task {
                    await self.model.confirmWarmup(
                        pool: control.pool, accountID: control.accountID, preferences: next)
                }
            }
            return
        }
        let alertTitle = control.isMorning ? "Enable daily five-hour warm-up?" : "Enable automatic post-reset ping?"
        let message = Self.enableMessage(control: control, title: title, dailyTime: next.dailyTime)
        guard Self.confirm(title: alertTitle, message: message, confirmLabel: "Enable") else { return }
        Task {
            await self.model.confirmWarmup(pool: control.pool, accountID: control.accountID, preferences: next)
        }
    }

    private static func enableMessage(
        control: NamedQuotaPopupWarmupControl,
        title: String,
        dailyTime: String) -> String
    {
        if control.pool == .codex {
            return """
            Automatically send one ephemeral ping to \(title) shortly after each known weekly reset?

            This consumes quota and starts the next usage window. No rollout is saved, \
            and an uncertain or failed attempt is not automatically retried.
            """
        }
        if control.isMorning {
            return """
            Send one daily ping to the \(control.pool.displayName) pool at \(dailyTime) local time, \
            using the native agy credential file?

            Targets a reset about five hours later. Skips an already-running five-hour window, \
            unknown or exhausted quota, and sends at most once per day. No catch-up more than ten minutes late. \
            Uses quota, with paid AI credits disabled. Weekly Auto is separate.
            """
        }
        return """
        Automatically ping the \(control.pool.displayName) pool after its weekly reset, \
        using the native agy credential file?

        Checks quota hourly and sends one ping when a fresh weekly window is observed. \
        Uses quota, not paid AI credits. An uncertain sent attempt is not retried.
        """
    }

    private func handleFollowup(control: NamedQuotaPopupWarmupControl, title _: String, enabled: Bool) {
        var next = self.model.warmupRecord(pool: control.pool, accountID: nil)?.preferences ?? NativeWarmupPreferences()
        next.followupEnabled = enabled
        if enabled {
            let message = "Send one additional agy ping after the morning warm-up's confirmed five-hour reset?\n\n" +
                "Normally about 11:31 after a 06:30 start. Uses the actual reset plus one minute. " +
                "Skips a missing morning ping, active or exhausted quota, and checks more than ten minutes late. " +
                "Uses quota, with paid AI credits disabled. Does not repeat every five hours."
            guard Self.confirm(
                title: "Enable one morning-reset follow-up?",
                message: message,
                confirmLabel: "Enable")
            else { return }
        }
        Task {
            await self.model.confirmWarmup(pool: control.pool, accountID: nil, preferences: next)
        }
    }

    private func configuredModel(for pool: NativeWarmupPool) -> String {
        switch pool {
        case .gemini: self.model.document.agyGeminiModel
        case .geminiArgon: self.model.document.agyArgonModel
        case .thirdParty: self.model.document.agyThirdPartyModel
        case .codex: self.model.document.codexModel
        }
    }

    private static func confirm(title: String, message: String, confirmLabel: String) -> Bool {
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = message
        alert.alertStyle = .warning
        alert.addButton(withTitle: "Cancel")
        alert.addButton(withTitle: confirmLabel)
        return alert.runModal() == .alertSecondButtonReturn
    }
}
