import AppKit
import Observation
import SwiftUI
import Testing
@testable import CodexBar

/// Opt-in offscreen rendering only: never order a window or create an NSStatusItem.
@MainActor
struct NamedQuotaPopupRenderTests {
    @Test(.enabled(if: ProcessInfo.processInfo.environment["CODEXBAR_QUOTA_POPUP_RENDER_DIR"] != nil))
    func `Details retains native root tracking and existing rich actions`() {
        let menu = NSMenu(title: "Fixture details")
        let switcher = NSMenuItem(title: "Fixture provider switcher", action: nil, keyEquivalent: "")
        switcher.view = NSView()
        menu.addItem(switcher)
        menu.addItem(.separator())
        let original = NSMenuItem(title: "Fixture rich usage", action: nil, keyEquivalent: "")
        let chart = NSMenu(title: "Fixture chart")
        original.submenu = chart
        menu.addItem(original)
        let codex = NSMenu(title: "Fixture Codex details")
        for _ in 0..<2 {
            #expect(NamedQuotaDetailsMenu.resolve(merged: menu, codex: codex, mergeIcons: true) === menu)
            #expect(NamedQuotaDetailsMenu.resolve(merged: menu, codex: codex, mergeIcons: false) === codex)
            #expect(menu.supermenu == nil)
            #expect(menu.items.count == 3)
            #expect(menu.items.first === switcher)
            #expect(menu.items.last === original)
            #expect(original.submenu === chart)
        }
        #expect(NamedQuotaDetailsMenu.resolve(merged: nil, codex: codex, mergeIcons: true) == nil)
        #expect(NamedQuotaDetailsMenu.resolve(merged: menu, codex: chart, mergeIcons: false) == nil)
    }

    @Test(.enabled(if: ProcessInfo.processInfo.environment["CODEXBAR_QUOTA_POPUP_RENDER_DIR"] != nil))
    func `quota updates keep the same offscreen panel hosting scroll position and responder`() throws {
        let state = QuotaPopupRenderState()
        let controller = NamedQuotaPopupController(content: QuotaPopupUpdatingFixture(state: state))
        defer { controller.hide() }
        controller.panel.setFrame(CGRect(x: 20, y: 30, width: 324, height: 484), display: false)
        let host = try #require(controller.panel.contentView)
        host.layoutSubtreeIfNeeded()
        RunLoop.current.run(until: Date().addingTimeInterval(0.1))
        let scroll = try #require(Self.scrollView(in: host))
        scroll.contentView.scroll(to: CGPoint(x: 0, y: 80))
        scroll.reflectScrolledClipView(scroll.contentView)
        let offset = scroll.contentView.bounds.origin
        #expect(offset.y > 0)
        let frame = controller.panel.frame
        let responder = controller.panel.firstResponder
        var rows = QuotaPopupFixture.rows()
        rows[0].quota = QuotaPopupFixture.quota(remaining: 3)
        rows[3].checkingQuota = true
        state.presentation = QuotaPopupFixture.presentation(rows: rows)
        host.layoutSubtreeIfNeeded()
        RunLoop.current.run(until: Date().addingTimeInterval(0.1))
        #expect(controller.panel.contentView === host)
        #expect(Self.scrollView(in: host) === scroll)
        #expect(scroll.contentView.bounds.origin == offset)
        #expect(controller.panel.frame == frame)
        #expect(controller.panel.firstResponder === responder)
        #expect(!controller.panel.isVisible)
        state.presentation = QuotaPopupFixture.presentation(rows: rows, showPace: false)
        host.layoutSubtreeIfNeeded()
        RunLoop.current.run(until: Date().addingTimeInterval(0.1))
        #expect(controller.panel.frame == frame)
        #expect(controller.panel.contentView === host)
        #expect(Self.scrollView(in: host) === scroll)
        #expect(controller.panel.firstResponder === responder)
        #expect(!controller.panel.isVisible)
    }

    @Test(.enabled(if: ProcessInfo.processInfo.environment["CODEXBAR_QUOTA_POPUP_RENDER_DIR"] != nil))
    func `actual popup renders seven fixture accounts and a clamped scrolling viewport`() throws {
        let repository = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        let directory = try URL(fileURLWithPath: #require(
            ProcessInfo.processInfo.environment["CODEXBAR_QUOTA_POPUP_RENDER_DIR"])).standardizedFileURL
        try #require(directory.path.hasPrefix(repository.appendingPathComponent(".local/").path + "/"))
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let presentation = QuotaPopupFixture.pacePresentation()
        #expect(presentation.cards[0].paceLines.isEmpty)
        #expect(presentation.cards[4].paceLines.isEmpty)
        #expect(!presentation.cards[4].creditLines.isEmpty)
        #expect(presentation.cards[1].paceLines.first?.text.contains("runs out in 2d 8h") == true)
        let combined = QuotaPopupFixture.combinedPresentation()
        for (name, targetPresentation, size) in [
            ("quota-popup-seven-accounts", presentation, presentation.desiredSize),
            ("quota-popup-small-screen", presentation, CGSize(width: 324, height: 484)),
            ("quota-popup-codex-antigravity", combined, combined.desiredSize(availableWidth: 1440)),
            ("quota-popup-codex-antigravity-narrow", combined, CGSize(width: 340, height: 540)),
        ] {
            let view = NamedQuotaPopupView(
                presentation: targetPresentation,
                fixtureLabel: "FIXTURE ONLY · Quota remaining · synthetic accounts",
                select: { _ in },
                check: { _ in },
                checkAll: {},
                refresh: {},
                details: {},
                settings: {},
                close: {},
                quit: {})
            let controller = NamedQuotaPopupController(content: view)
            controller.panel.setFrame(CGRect(origin: .zero, size: size), display: false)
            let host = try #require(controller.panel.contentView)
            controller.panel.layoutIfNeeded()
            host.layoutSubtreeIfNeeded()
            RunLoop.current.run(until: Date().addingTimeInterval(0.1))
            let bitmap = try #require(host.bitmapImageRepForCachingDisplay(in: host.bounds))
            host.cacheDisplay(in: host.bounds, to: bitmap)
            let data = try #require(bitmap.representation(using: .png, properties: [:]))
            try data.write(to: directory.appendingPathComponent("\(name).png"))
            #expect(!controller.panel.isVisible)
            #expect(!controller.panel.hidesOnDeactivate)
            #expect(controller.panel.styleMask.contains(.nonactivatingPanel))
            #expect(controller.panel.frame.size == size)
            #expect(controller.panel.contentView === host)
            print("Fixture-only native render: \(name).png, \(size)")
            controller.hide()
        }
    }

    private static func scrollView(in view: NSView) -> NSScrollView? {
        if let scroll = view as? NSScrollView { return scroll }
        return view.subviews.lazy.compactMap { Self.scrollView(in: $0) }.first
    }
}

@MainActor
@Observable
private final class QuotaPopupRenderState {
    var presentation = QuotaPopupFixture.presentation()
}

private struct QuotaPopupUpdatingFixture: View {
    @Bindable var state: QuotaPopupRenderState

    var body: some View {
        NamedQuotaPopupView(
            presentation: self.state.presentation,
            fixtureLabel: "FIXTURE ONLY",
            select: { _ in },
            check: { _ in },
            checkAll: {},
            refresh: {},
            details: {},
            settings: {},
            close: {},
            quit: {})
    }
}
