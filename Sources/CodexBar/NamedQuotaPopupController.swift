import AppKit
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
    @Bindable var settingsStore: SettingsStore
    let refreshProviders: @MainActor () async -> Void
    let details: () -> Void
    let settings: () -> Void
    let close: () -> Void
    let quit: () -> Void
    @State private var refreshing = false

    var body: some View {
        TimelineView(.periodic(from: .now, by: 30)) { context in
            NamedQuotaPopupView(
                presentation: NamedQuotaPopupPresentation(
                    model: self.model,
                    hidePersonalInfo: self.settingsStore.hidePersonalInfo,
                    showUsed: self.settingsStore.usageBarsShowUsed,
                    showPace: self.settingsStore.paceVisible,
                    workDays: self.settingsStore.weeklyProgressWorkDays,
                    now: context.date),
                select: { self.model.select($0) },
                check: { id in Task { await self.model.refreshQuota(id: id) } },
                checkAll: { Task { await self.model.checkAll(activity: false) } },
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
}
