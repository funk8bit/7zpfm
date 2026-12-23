import AppKit

/// Owner-selected artwork, embedded in the executable with its original alpha.
/// Source rectangles use PNG coordinates (origin at the top left).
@MainActor enum NativeToolbarIcons {
    private static let sources: [NSImage] = {
        guard let sheet = NSBitmapImageRep(data: ToolbarResources.data)?.cgImage else {
            preconditionFailure("Invalid embedded toolbar artwork")
        }
        let rectangles: [CGRect] = [
            CGRect(x: 100, y: 135, width: 340, height: 315),  // Add
            CGRect(x: 480, y: 90, width: 375, height: 360),  // Extract
            CGRect(x: 920, y: 140, width: 345, height: 310),  // Test
            CGRect(x: 1360, y: 120, width: 315, height: 335),  // Copy
            CGRect(x: 120, y: 520, width: 285, height: 330),  // Move
            CGRect(x: 510, y: 505, width: 315, height: 360),  // Delete
            CGRect(x: 915, y: 520, width: 340, height: 330)  // Info
        ]
        return rectangles.map { rectangle in
            guard let pixels = sheet.cropping(to: rectangle) else {
                preconditionFailure("Invalid toolbar source rectangle")
            }
            return NSImage(cgImage: pixels, size: rectangle.size)
        }
    }()

    static func image(_ index: Int, size: CGFloat = 24) -> NSImage {
        let source = sources[index]
        let factor = (size - 2) / max(source.size.width, source.size.height)
        let extent = NSSize(width: source.size.width * factor, height: source.size.height * factor)
        let destination = NSRect(
            x: (size - extent.width) / 2, y: (size - extent.height) / 2,
            width: extent.width, height: extent.height)
        // Drawing at the destination's scale preserves Retina detail. Do not use
        // template rendering: AppKit must retain the colors and dim disabled buttons.
        let image = NSImage(size: NSSize(width: size, height: size), flipped: false) { _ in
            NSGraphicsContext.current?.imageInterpolation = .high
            source.draw(in: destination, from: .zero, operation: .sourceOver, fraction: 1)
            return true
        }
        image.isTemplate = false
        return image
    }
}
