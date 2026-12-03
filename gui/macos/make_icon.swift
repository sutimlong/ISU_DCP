// Draws the DCPMaker app icon with Core Graphics (no SF Symbols: Apple's
// licence does not allow them in app icons) and writes an .iconset folder.
// Usage: swift make_icon.swift <out.iconset>
import AppKit
import CoreGraphics
import ImageIO
import UniformTypeIdentifiers

let out = URL(fileURLWithPath: CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : "AppIcon.iconset")
try? FileManager.default.createDirectory(at: out, withIntermediateDirectories: true)

func color(_ hex: UInt32, _ a: CGFloat = 1) -> CGColor {
  CGColor(srgbRed: CGFloat((hex >> 16) & 0xff) / 255, green: CGFloat((hex >> 8) & 0xff) / 255,
          blue: CGFloat(hex & 0xff) / 255, alpha: a)
}

func roundedRect(_ r: CGRect, _ radius: CGFloat) -> CGPath {
  CGPath(roundedRect: r, cornerWidth: radius, cornerHeight: radius, transform: nil)
}

/// The 1024-point master, drawn on the macOS icon grid (824-point body).
func master() -> CGImage {
  let size = 1024
  let cs = CGColorSpace(name: CGColorSpace.sRGB)!
  let ctx = CGContext(data: nil, width: size, height: size, bitsPerComponent: 8, bytesPerRow: 0, space: cs,
                      bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
  let body = CGRect(x: 100, y: 100, width: 824, height: 824)
  let shape = roundedRect(body, 185)

  // Drop shadow under the body.
  ctx.saveGState()
  ctx.setShadow(offset: CGSize(width: 0, height: -10), blur: 28, color: color(0x000000, 0.32))
  ctx.addPath(shape)
  ctx.setFillColor(color(0x2a2c7a))
  ctx.fillPath()
  ctx.restoreGState()

  // Body: indigo to magenta, lit from the top.
  ctx.saveGState()
  ctx.addPath(shape)
  ctx.clip()
  let bg = CGGradient(colorsSpace: cs, colors: [color(0x5b5ff0), color(0x6a3fc8), color(0xc0418f)] as CFArray,
                      locations: [0, 0.5, 1])!
  ctx.drawLinearGradient(bg, start: CGPoint(x: 220, y: 924), end: CGPoint(x: 820, y: 100), options: [])
  let gloss = CGGradient(colorsSpace: cs, colors: [color(0xffffff, 0.22), color(0xffffff, 0)] as CFArray, locations: [0, 1])!
  ctx.drawLinearGradient(gloss, start: CGPoint(x: 512, y: 924), end: CGPoint(x: 512, y: 560), options: [])
  ctx.restoreGState()

  // Film frame: a white strip with sprocket holes and a 1.85 picture window.
  let strip = CGRect(x: 212, y: 302, width: 600, height: 420)
  let picture = CGRect(x: strip.minX + 52, y: strip.minY + 92, width: strip.width - 104, height: strip.height - 184)
  let film = CGMutablePath()
  film.addPath(roundedRect(strip, 46))
  film.addPath(roundedRect(picture, 22))
  let holes = 7
  let holeW: CGFloat = 38, holeH: CGFloat = 30
  let step = (strip.width - 100) / CGFloat(holes - 1)
  for i in 0..<holes {
    let x = strip.minX + 50 + CGFloat(i) * step - holeW / 2
    film.addPath(roundedRect(CGRect(x: x, y: strip.minY + 31, width: holeW, height: holeH), 8))
    film.addPath(roundedRect(CGRect(x: x, y: strip.maxY - 31 - holeH, width: holeW, height: holeH), 8))
  }
  ctx.saveGState()
  ctx.setShadow(offset: CGSize(width: 0, height: -8), blur: 22, color: color(0x1b0f4a, 0.35))
  ctx.addPath(film)
  ctx.setFillColor(color(0xffffff, 0.96))
  ctx.fillPath(using: .evenOdd)
  ctx.restoreGState()

  // The picture: a soft glow and a play mark.
  ctx.saveGState()
  ctx.addPath(roundedRect(picture, 22))
  ctx.clip()
  let glow = CGGradient(colorsSpace: cs, colors: [color(0xffffff, 0.30), color(0xffffff, 0.06)] as CFArray, locations: [0, 1])!
  ctx.drawRadialGradient(glow, startCenter: CGPoint(x: picture.midX, y: picture.midY), startRadius: 0,
                         endCenter: CGPoint(x: picture.midX, y: picture.midY), endRadius: picture.width * 0.6, options: [])
  ctx.restoreGState()
  let play = CGMutablePath()
  let c = CGPoint(x: picture.midX + 8, y: picture.midY)
  play.move(to: CGPoint(x: c.x - 38, y: c.y + 52))
  play.addLine(to: CGPoint(x: c.x + 54, y: c.y))
  play.addLine(to: CGPoint(x: c.x - 38, y: c.y - 52))
  play.closeSubpath()
  ctx.addPath(play)
  ctx.setLineJoin(.round)
  ctx.setLineWidth(18)
  ctx.setStrokeColor(color(0xffffff))
  ctx.setFillColor(color(0xffffff))
  ctx.drawPath(using: .fillStroke)

  return ctx.makeImage()!
}

func write(_ image: CGImage, pixels: Int, name: String) {
  let cs = CGColorSpace(name: CGColorSpace.sRGB)!
  let ctx = CGContext(data: nil, width: pixels, height: pixels, bitsPerComponent: 8, bytesPerRow: 0, space: cs,
                      bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
  ctx.interpolationQuality = .high
  ctx.draw(image, in: CGRect(x: 0, y: 0, width: pixels, height: pixels))
  let url = out.appendingPathComponent(name) as CFURL
  let dest = CGImageDestinationCreateWithURL(url, UTType.png.identifier as CFString, 1, nil)!
  CGImageDestinationAddImage(dest, ctx.makeImage()!, nil)
  CGImageDestinationFinalize(dest)
}

let image = master()
for points in [16, 32, 128, 256, 512] {
  write(image, pixels: points, name: "icon_\(points)x\(points).png")
  write(image, pixels: points * 2, name: "icon_\(points)x\(points)@2x.png")
}
print("wrote \(out.path)")
