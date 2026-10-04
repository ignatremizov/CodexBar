import AppKit

/// The popup's app mark, rendered as a monochrome menu-bar template.
@MainActor
enum CodexBarStatusIcon {
    static let symbolName = "chart.bar.xaxis"
    static let image: NSImage? = {
        guard let symbol = NSImage(
            systemSymbolName: CodexBarStatusIcon.symbolName,
            accessibilityDescription: "CodexBar"),
            let image = symbol.withSymbolConfiguration(.init(pointSize: 16, weight: .medium))
        else { return nil }
        image.size = NSSize(width: 18, height: 18)
        image.isTemplate = true
        return image
    }()
}
