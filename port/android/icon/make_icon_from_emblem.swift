import AppKit
// usage: emblem <logo.png> <out.png> <size> <mode: fg|full|launcher>
// fg: transparent layer with the emblem in the adaptive-icon safe zone; full: square legacy icon with
// background; launcher: what a round launcher shows (middle 2/3 of fg over the background, circle-masked).
let a = CommandLine.arguments
let logo = NSImage(contentsOfFile: a[1])!
var rect = NSRect.zero
let cg = logo.cgImage(forProposedRect: &rect, context: nil, hints: nil)!
let out = a[2], S = CGFloat(Double(a[3])!), mode = a[4]
let cs = CGColorSpaceCreateDeviceRGB()
let ctx = CGContext(data: nil, width: Int(S), height: Int(S), bitsPerComponent: 8, bytesPerRow: 0, space: cs,
                    bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
func rgb(_ r: CGFloat, _ g: CGFloat, _ b: CGFloat) -> CGColor { CGColor(colorSpace: cs, components: [r, g, b, 1])! }
if mode == "launcher" { ctx.addEllipse(in: CGRect(x: 0, y: 0, width: S, height: S)); ctx.clip() }
if mode != "fg" {
    let bg = CGGradient(colorsSpace: cs, colors: [rgb(0.20, 0.06, 0.08), rgb(0.06, 0.06, 0.07)] as CFArray, locations: [0, 1])!
    ctx.drawRadialGradient(bg, startCenter: CGPoint(x: S * 0.5, y: S * 0.55), startRadius: 0,
                           endCenter: CGPoint(x: S * 0.5, y: S * 0.5), endRadius: S * 0.75, options: [.drawsAfterEndLocation])
}
// emblem width as a share of the canvas
let wfrac: CGFloat = mode == "fg" ? 0.67 : mode == "launcher" ? 1.005 : 0.96
let w = S * wfrac, h = w * CGFloat(cg.height) / CGFloat(cg.width)
ctx.interpolationQuality = .high
ctx.draw(cg, in: CGRect(x: (S - w) / 2, y: (S - h) / 2, width: w, height: h))
let rep = NSBitmapImageRep(cgImage: ctx.makeImage()!)
try! rep.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: out))
