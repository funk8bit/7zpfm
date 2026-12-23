import AppKit

// Data-only installer artwork, rendered by a build-time tool, never shipped as code.
let width = 640, height = 420
let bitmap = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: width,
    pixelsHigh: height, bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true,
    isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
bitmap.size = NSSize(width: width, height: height)
NSGraphicsContext.saveGraphicsState()
NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: bitmap)
NSColor(calibratedWhite: 0.98, alpha: 1).setFill()
NSRect(x: 0, y: 0, width: width, height: height).fill()
func text(_ value: String, top: CGFloat, size: CGFloat, color: NSColor, bold: Bool = false) {
    let paragraph = NSMutableParagraphStyle()
    paragraph.alignment = .center
    (value as NSString).draw(in: NSRect(x: 20, y: CGFloat(height) - top - 32, width: 600, height: 32),
        withAttributes: [.font: NSFont.systemFont(ofSize: size, weight: bold ? .semibold : .regular),
                         .foregroundColor: color, .paragraphStyle: paragraph])
}
text("7zpfm", top: 24, size: 26, color: .black, bold: true)
text("Drag to Applications to install", top: 65, size: 16, color: .darkGray)
let arrow = NSBezierPath()
arrow.move(to: NSPoint(x: 285, y: 250))
arrow.line(to: NSPoint(x: 355, y: 250))
arrow.move(to: NSPoint(x: 344, y: 260))
arrow.line(to: NSPoint(x: 355, y: 250))
arrow.line(to: NSPoint(x: 344, y: 240))
arrow.lineWidth = 2.5
NSColor.gray.setStroke()
arrow.stroke()
text("After copying, eject this disk.", top: 255, size: 14, color: .darkGray)
NSGraphicsContext.restoreGraphicsState()
let png = bitmap.representation(using: .png, properties: [:])!
try png.write(to: URL(fileURLWithPath: CommandLine.arguments[1]))
