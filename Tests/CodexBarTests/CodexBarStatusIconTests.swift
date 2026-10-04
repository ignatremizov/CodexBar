import AppKit
import Testing
@testable import CodexBar

@MainActor
struct CodexBarStatusIconTests {
    @Test
    func `app mark is a cached menu sized monochrome template matching the popup`() throws {
        let image = try #require(CodexBarStatusIcon.image)
        #expect(image.isTemplate)
        #expect(image.size == NSSize(width: 18, height: 18))
        #expect(CodexBarStatusIcon.image === image)
        #expect(CodexBarStatusIcon.symbolName == "chart.bar.xaxis")
        #expect(StatusItemController.buttonTitle(nil, hasImage: true, isDebugApp: false).isEmpty)
        // Visual simplification does not disguise or rename this debug bundle.
        #expect(StatusItemController.statusItemAccessibilityTitle(isDebugApp: true) == "CodexBar Debug")
    }

    @Test
    func `app mark selection is explicit and legacy style resolution stays unchanged`() {
        for brand in [false, true] {
            for hidden in [false, true] {
                #expect(MenuBarIconStyle.resolve(appMark: true, brandPercent: brand, hideCritters: hidden) == .appMark)
            }
        }
        #expect(MenuBarIconStyle.resolve(appMark: false, brandPercent: false, hideCritters: false) == .critters)
        #expect(MenuBarIconStyle.resolve(appMark: false, brandPercent: false, hideCritters: true) == .bars)
        #expect(MenuBarIconStyle.resolve(appMark: false, brandPercent: true, hideCritters: false) == .iconAndPercent)
        #expect(MenuBarIconStyle.resolve(appMark: false, brandPercent: true, hideCritters: true) == .iconAndPercent)
        #expect(MenuBarSettingsMenuOptions.iconStyles.contains(.appMark))
    }

    @Test(.enabled(if: ProcessInfo.processInfo.environment["CODEXBAR_STATUS_ICON_RENDER_DIR"] != nil))
    func `actual template renders in light and dark appearances without a live menu bar`() throws {
        let repository = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        let directory = try URL(fileURLWithPath: #require(
            ProcessInfo.processInfo.environment["CODEXBAR_STATUS_ICON_RENDER_DIR"])).standardizedFileURL
        try #require(directory.path.hasPrefix(repository.appendingPathComponent(".local/").path + "/"))
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let image = try #require(CodexBarStatusIcon.image)
        for (name, appearanceName) in [("light", NSAppearance.Name.aqua), ("dark", .darkAqua)] {
            let appearance = try #require(NSAppearance(named: appearanceName))
            let view = NSImageView(frame: NSRect(x: 0, y: 0, width: 28, height: 24))
            view.appearance = appearance
            view.image = image
            view.imageScaling = .scaleNone
            view.contentTintColor = .labelColor
            view.wantsLayer = true
            appearance.performAsCurrentDrawingAppearance {
                view.layer?.backgroundColor = NSColor.windowBackgroundColor.cgColor
            }
            view.layoutSubtreeIfNeeded()
            let bitmap = try #require(view.bitmapImageRepForCachingDisplay(in: view.bounds))
            view.cacheDisplay(in: view.bounds, to: bitmap)
            let png = try #require(bitmap.representation(using: .png, properties: [:]))
            try png.write(to: directory.appendingPathComponent("codexbar-mark-\(name).png"))
            #expect(view.window == nil)
            #expect(image.isTemplate)
        }
    }
}
