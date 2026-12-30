import AppKit
import CoreGraphics

// Renders the launcher icon: an infinity loop with a 2, PSP2i colours.
// usage: icon <out.png> <size> <mode: fg|full>
let args = CommandLine.arguments
let out = args[1], S = CGFloat(Double(args[2])!), mode = args[3]
let cs = CGColorSpaceCreateDeviceRGB()
let ctx = CGContext(data: nil, width: Int(S), height: Int(S), bitsPerComponent: 8, bytesPerRow: 0, space: cs,
                    bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
ctx.translateBy(x: 0, y: S); ctx.scaleBy(x: 1, y: -1)   // y down
if mode == "circle" || mode == "launcher" { ctx.addEllipse(in: CGRect(x: 0, y: 0, width: S, height: S)); ctx.clip() }
func rgb(_ r: CGFloat, _ g: CGFloat, _ b: CGFloat, _ a: CGFloat = 1) -> CGColor { CGColor(colorSpace: cs, components: [r, g, b, a])! }

// background: charcoal with a faint red glow (full mode only; fg mode is transparent)
if mode == "full" || mode == "bg" || mode == "circle" || mode == "launcher" {
    let bg = CGGradient(colorsSpace: cs, colors: [rgb(0.20, 0.06, 0.08), rgb(0.06, 0.06, 0.07)] as CFArray, locations: [0, 1])!
    ctx.drawRadialGradient(bg, startCenter: CGPoint(x: S * 0.5, y: S * 0.45), startRadius: 0,
                           endCenter: CGPoint(x: S * 0.5, y: S * 0.5), endRadius: S * 0.75, options: [.drawsAfterEndLocation])
}
if mode == "bg" { save(); exit(0) }

// the art lives in the adaptive icon's safe zone: the middle 66% (fg) or the whole square (full)
let k: CGFloat = mode == "fg" ? 0.56 : mode == "circle" ? 0.60 : mode == "launcher" ? 0.90 : 0.80
let cx = S * 0.5, cy = S * 0.5, half = S * k / 2

// infinity: a lemniscate of Gerono-like shape built from two tilted loops
let inf = CGMutablePath()
let a = half * 0.80, b = half * 0.56
let n = 240
for i in 0...n {
    let t = CGFloat(i) / CGFloat(n) * 2 * .pi
    let d = 1 + sin(t) * sin(t)
    let x = a * cos(t) / d, y = b * 2.1 * sin(t) * cos(t) / d
    let p = CGPoint(x: cx + x - half * 0.16, y: cy - y * 0.9 + half * 0.04)
    if i == 0 { inf.move(to: p) } else { inf.addLine(to: p) }
}
inf.closeSubpath()
let w = half * 0.20
// dark outline, then orange-to-red gradient stroke, then a thin highlight
ctx.setLineCap(.round); ctx.setLineJoin(.round)
ctx.addPath(inf); ctx.setLineWidth(w + half * 0.07); ctx.setStrokeColor(rgb(0.05, 0.02, 0.02)); ctx.strokePath()
ctx.saveGState()
ctx.addPath(inf); ctx.setLineWidth(w); ctx.replacePathWithStrokedPath(); ctx.clip()
let g = CGGradient(colorsSpace: cs, colors: [rgb(1.0, 0.86, 0.45), rgb(1.0, 0.55, 0.12), rgb(0.86, 0.12, 0.10)] as CFArray, locations: [0, 0.45, 1])!
ctx.drawLinearGradient(g, start: CGPoint(x: cx - half, y: cy - half * 0.5), end: CGPoint(x: cx + half * 0.6, y: cy + half * 0.6), options: [])
ctx.restoreGState()
ctx.addPath(inf); ctx.setLineWidth(w * 0.16); ctx.setStrokeColor(rgb(1, 0.95, 0.8, 0.55)); ctx.strokePath()

// the 2: heavy italic numeral over the right loop, red with a white rim
let font = NSFont(name: "Futura-CondensedExtraBold", size: half * 1.12) ?? NSFont.boldSystemFont(ofSize: half * 1.12)
let line = CTLineCreateWithAttributedString(NSAttributedString(string: "2", attributes: [.font: font]))
let bounds = CTLineGetBoundsWithOptions(line, .useGlyphPathBounds)
ctx.saveGState()
ctx.translateBy(x: cx + half * 0.50, y: cy + half * 0.46)
ctx.scaleBy(x: 1, y: -1)
ctx.concatenate(CGAffineTransform(a: 1, b: 0, c: 0.22, d: 1, tx: 0, ty: 0))   // slant
ctx.translateBy(x: -bounds.midX, y: -bounds.minY)
func glyphPath() -> CGPath {
    let runs = CTLineGetGlyphRuns(line) as! [CTRun]
    let p = CGMutablePath()
    for run in runs {
        let cnt = CTRunGetGlyphCount(run)
        var glyphs = [CGGlyph](repeating: 0, count: cnt); var pos = [CGPoint](repeating: .zero, count: cnt)
        CTRunGetGlyphs(run, CFRange(location: 0, length: cnt), &glyphs); CTRunGetPositions(run, CFRange(location: 0, length: cnt), &pos)
        for j in 0..<cnt { if let gp = CTFontCreatePathForGlyph(font, glyphs[j], nil) { p.addPath(gp, transform: CGAffineTransform(translationX: pos[j].x, y: pos[j].y)) } }
    }
    return p
}
let gp = glyphPath()
ctx.addPath(gp); ctx.setLineWidth(half * 0.16); ctx.setStrokeColor(rgb(0.05, 0.02, 0.02)); ctx.strokePath()
ctx.addPath(gp); ctx.setLineWidth(half * 0.08); ctx.setStrokeColor(rgb(0.97, 0.97, 0.98)); ctx.strokePath()
ctx.saveGState(); ctx.addPath(gp); ctx.clip()
let rg = CGGradient(colorsSpace: cs, colors: [rgb(0.95, 0.20, 0.20), rgb(0.62, 0.04, 0.08)] as CFArray, locations: [0, 1])!
ctx.drawLinearGradient(rg, start: CGPoint(x: bounds.minX, y: bounds.maxY), end: CGPoint(x: bounds.maxX, y: bounds.minY), options: [])
ctx.restoreGState()
ctx.restoreGState()
save()

func save() {
    let img = ctx.makeImage()!
    let rep = NSBitmapImageRep(cgImage: img)
    try! rep.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: out))
}
