#!/usr/bin/env swift
// Generates Resources/AppIcon.icns — dark-mode "filtered light" icon.
// Run: swift scripts/make_icon.swift
import AppKit
import CoreGraphics
import Foundation

func drawIcon(size: CGFloat) -> CGImage {
    let s = size / 1024.0
    let cs = CGColorSpaceCreateDeviceRGB()
    let ctx = CGContext(data: nil, width: Int(size), height: Int(size),
                        bitsPerComponent: 8, bytesPerRow: 0, space: cs,
                        bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    ctx.translateBy(x: 0, y: size)
    ctx.scaleBy(x: s, y: -s) // work in 1024x1024, y-down

    let inset: CGFloat = 96
    let rect = CGRect(x: inset, y: inset, width: 1024 - 2 * inset, height: 1024 - 2 * inset)
    let cornerR: CGFloat = 188
    let shape = CGPath(roundedRect: rect, cornerWidth: cornerR, cornerHeight: cornerR, transform: nil)

    // Background: deep slate rounded square.
    ctx.saveGState()
    ctx.addPath(shape)
    ctx.clip()
    let bgColors = [
        CGColor(red: 0.086, green: 0.106, blue: 0.165, alpha: 1),
        CGColor(red: 0.027, green: 0.035, blue: 0.063, alpha: 1),
        CGColor(red: 0.012, green: 0.016, blue: 0.029, alpha: 1),
    ] as CFArray
    let bgGrad = CGGradient(colorsSpace: cs, colors: bgColors, locations: [0, 0.55, 1])!
    ctx.drawLinearGradient(bgGrad, start: CGPoint(x: 512, y: 96), end: CGPoint(x: 512, y: 928), options: [])

    // Warm glow behind the lens.
    let glowColors = [
        CGColor(red: 1.0, green: 0.56, blue: 0.30, alpha: 0.30),
        CGColor(red: 0.95, green: 0.32, blue: 0.44, alpha: 0.12),
        CGColor(red: 0.0, green: 0.0, blue: 0.0, alpha: 0.0),
    ] as CFArray
    let glow = CGGradient(colorsSpace: cs, colors: glowColors, locations: [0, 0.55, 1])!
    ctx.drawRadialGradient(glow, startCenter: CGPoint(x: 470, y: 600), startRadius: 0,
                           endCenter: CGPoint(x: 470, y: 600), endRadius: 470, options: [])

    // Lens / filter ring in cool blue.
    ctx.setStrokeColor(CGColor(red: 0.55, green: 0.72, blue: 1.0, alpha: 0.55))
    ctx.setLineWidth(14)
    ctx.addEllipse(in: CGRect(x: 512 - 305, y: 512 - 305, width: 610, height: 610))
    ctx.strokePath()

    // Thin outer arc highlight.
    ctx.setStrokeColor(CGColor(red: 0.75, green: 0.86, blue: 1.0, alpha: 0.20))
    ctx.setLineWidth(4)
    ctx.addEllipse(in: CGRect(x: 512 - 338, y: 512 - 338, width: 676, height: 676))
    ctx.strokePath()

    // Warm crescent (filtered light in the dark).
    ctx.saveGState()
    let outer = CGPath(ellipseIn: CGRect(x: 512 - 235, y: 512 - 235, width: 470, height: 470), transform: nil)
    let cut = CGPath(ellipseIn: CGRect(x: 512 + 105 - 235, y: 512 - 65 - 235, width: 470, height: 470), transform: nil)
    let crescent = CGMutablePath()
    crescent.addPath(outer)
    crescent.addPath(cut)
    ctx.addPath(crescent)
    ctx.clip(using: .evenOdd)
    let warmColors = [
        CGColor(red: 1.00, green: 0.91, blue: 0.69, alpha: 1),
        CGColor(red: 1.00, green: 0.64, blue: 0.35, alpha: 1),
        CGColor(red: 0.95, green: 0.36, blue: 0.47, alpha: 1),
    ] as CFArray
    let warm = CGGradient(colorsSpace: cs, colors: warmColors, locations: [0, 0.55, 1])!
    ctx.drawLinearGradient(warm, start: CGPoint(x: 320, y: 330), end: CGPoint(x: 590, y: 760), options: [])
    ctx.restoreGState()

    // Soft highlight inside crescent rim.
    ctx.saveGState()
    ctx.addPath(crescent)
    ctx.clip(using: .evenOdd)
    ctx.setStrokeColor(CGColor(red: 1, green: 0.95, blue: 0.85, alpha: 0.35))
    ctx.setLineWidth(6)
    ctx.addPath(outer)
    ctx.strokePath()
    ctx.restoreGState()

    // A few cool stars in the upper-right dark field.
    let stars: [(CGFloat, CGFloat, CGFloat)] = [(728, 356, 9), (792, 452, 6), (688, 278, 5)]
    ctx.setFillColor(CGColor(red: 0.78, green: 0.86, blue: 1.0, alpha: 0.75))
    for (x, y, r) in stars {
        ctx.fillEllipse(in: CGRect(x: x - r, y: y - r, width: r * 2, height: r * 2))
    }

    // Inner edge highlight.
    ctx.setStrokeColor(CGColor(red: 1, green: 1, blue: 1, alpha: 0.09))
    ctx.setLineWidth(8)
    ctx.addPath(shape)
    ctx.strokePath()

    ctx.restoreGState()

    // Subtle dark rim around the rounded square.
    ctx.addPath(shape)
    ctx.setStrokeColor(CGColor(red: 0.0, green: 0.0, blue: 0.0, alpha: 0.55))
    ctx.setLineWidth(6)
    ctx.strokePath()

    return ctx.makeImage()!
}

func writePNG(_ image: CGImage, to url: URL) throws {
    let rep = NSBitmapImageRep(cgImage: image)
    guard let data = rep.representation(using: .png, properties: [:]) else {
        throw NSError(domain: "icon", code: 1)
    }
    try data.write(to: url)
}

let root = URL(fileURLWithPath: FileManager.default.currentDirectoryPath)
let iconset = root.appendingPathComponent("build/AppIcon.iconset")
try? FileManager.default.removeItem(at: iconset)
try FileManager.default.createDirectory(at: iconset, withIntermediateDirectories: true)

let entries: [(String, Int)] = [
    ("icon_16x16", 16), ("icon_16x16@2x", 32),
    ("icon_32x32", 32), ("icon_32x32@2x", 64),
    ("icon_128x128", 128), ("icon_128x128@2x", 256),
    ("icon_256x256", 256), ("icon_256x256@2x", 512),
    ("icon_512x512", 512), ("icon_512x512@2x", 1024),
]
for (name, px) in entries {
    let img = drawIcon(size: CGFloat(px))
    try writePNG(img, to: iconset.appendingPathComponent("\(name).png"))
}

let out = root.appendingPathComponent("Resources/AppIcon.icns")
let p = Process()
p.executableURL = URL(fileURLWithPath: "/usr/bin/iconutil")
p.arguments = ["-c", "icns", iconset.path, "-o", out.path]
try p.run()
p.waitUntilExit()
guard p.terminationStatus == 0 else { fatalError("iconutil failed") }
print("wrote \(out.path)")
