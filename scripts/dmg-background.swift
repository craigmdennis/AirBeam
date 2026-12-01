// Draws the disk image window background at 1x and 2x.
//
// Usage: swift scripts/dmg-background.swift <output directory>
// Writes background.png (640x400) and background@2x.png (1280x800).
//
// The layout matches scripts/dmg-settings.py: a 640x400 point window with
// the app icon centred at (170, 180) and the Applications link centred at
// (470, 180), both 128 points, measured from the top-left corner.

import AppKit

let width: CGFloat = 640
let height: CGFloat = 400
let appCentre = CGPoint(x: 170, y: 180)
let applicationsCentre = CGPoint(x: 470, y: 180)

// AppKit draws from the bottom-left corner. Layout values above are from the
// top-left corner, as Finder measures them.
func flip(_ p: CGPoint) -> CGPoint { CGPoint(x: p.x, y: height - p.y) }

func draw() {
  // Mid-tone gradient, so Finder's black (light mode) and white (dark mode)
  // icon labels both stay readable.
  let gradient = NSGradient(colors: [
    NSColor(srgbRed: 0.27, green: 0.29, blue: 0.86, alpha: 1),
    NSColor(srgbRed: 0.47, green: 0.27, blue: 0.88, alpha: 1),
  ])!
  gradient.draw(in: NSRect(x: 0, y: 0, width: width, height: height), angle: -35)

  // Soft light behind the app icon.
  let glow = NSGradient(colors: [
    NSColor(white: 1, alpha: 0.16), NSColor(white: 1, alpha: 0),
  ])!
  glow.draw(fromCenter: flip(appCentre), radius: 0, toCenter: flip(appCentre), radius: 170,
            options: [])

  // Sound rings spreading from the app icon, fading with distance.
  for (index, radius) in stride(from: 96.0, through: 336.0, by: 40.0).enumerated() {
    let ring = NSBezierPath()
    ring.appendArc(withCenter: flip(appCentre), radius: radius, startAngle: 0, endAngle: 360)
    ring.lineWidth = 1.5
    NSColor(white: 1, alpha: 0.13 - CGFloat(index) * 0.018).setStroke()
    ring.stroke()
  }

  // Connector: a sound wave that settles into a straight line and ends in an
  // arrowhead, from the app icon to the Applications link.
  let start = appCentre.x + 84
  let end = applicationsCentre.x - 88
  let settle = start + (end - start) * 0.62
  let wave = NSBezierPath()
  wave.move(to: flip(CGPoint(x: start, y: appCentre.y)))
  var x = start
  while x <= settle {
    let progress = (x - start) / (settle - start)
    let amplitude = 13 * (1 - progress) * (1 - progress)
    let y = appCentre.y - amplitude * sin((x - start) / 3.6)
    wave.line(to: flip(CGPoint(x: x, y: y)))
    x += 0.5
  }
  wave.line(to: flip(CGPoint(x: end, y: appCentre.y)))
  wave.lineWidth = 3.5
  wave.lineCapStyle = .round
  wave.lineJoinStyle = .round
  NSColor.white.setStroke()
  wave.stroke()

  let head = NSBezierPath()
  head.move(to: flip(CGPoint(x: end - 13, y: appCentre.y - 11)))
  head.line(to: flip(CGPoint(x: end, y: appCentre.y)))
  head.line(to: flip(CGPoint(x: end - 13, y: appCentre.y + 11)))
  head.lineWidth = 3.5
  head.lineCapStyle = .round
  head.lineJoinStyle = .round
  head.stroke()

  // Caption and subtitle, centred below the icon labels.
  let centred = NSMutableParagraphStyle()
  centred.alignment = .center
  let caption = NSAttributedString(
    string: "Drag AirBeam to Applications",
    attributes: [
      .font: NSFont.systemFont(ofSize: 24, weight: .bold),
      .foregroundColor: NSColor.white,
      .paragraphStyle: centred,
    ])
  caption.draw(in: NSRect(x: 0, y: height - 330, width: width, height: 32))
  let subtitle = NSAttributedString(
    string: "Low-latency HomePod audio for your Mac",
    attributes: [
      .font: NSFont.systemFont(ofSize: 13, weight: .medium),
      .foregroundColor: NSColor(white: 1, alpha: 0.72),
      .paragraphStyle: centred,
    ])
  subtitle.draw(in: NSRect(x: 0, y: height - 356, width: width, height: 20))
}

func render(scale: CGFloat, to url: URL) {
  let rep = NSBitmapImageRep(
    bitmapDataPlanes: nil, pixelsWide: Int(width * scale), pixelsHigh: Int(height * scale),
    bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
    colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
  rep.size = NSSize(width: width, height: height)
  NSGraphicsContext.saveGraphicsState()
  NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)
  draw()
  NSGraphicsContext.restoreGraphicsState()
  try! rep.representation(using: .png, properties: [:])!.write(to: url)
}

let output = URL(fileURLWithPath: CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : ".")
try! FileManager.default.createDirectory(at: output, withIntermediateDirectories: true)
render(scale: 1, to: output.appendingPathComponent("background.png"))
render(scale: 2, to: output.appendingPathComponent("background@2x.png"))
