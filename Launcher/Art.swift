// SPDX-License-Identifier: GPL-3.0-or-later
// The launcher's own artwork, drawn in code. No picture from the game ships with it: the title picture
// comes from the player's own disc once it is chosen.
import AppKit
import SwiftUI

enum Palette {
    static let night = Color(red: 0.03, green: 0.06, blue: 0.15)
    static let blue = Color(red: 0.05, green: 0.24, blue: 0.58)
    static let orange = Color(red: 1.0, green: 0.52, blue: 0.08)
    static let yellow = Color(red: 1.0, green: 0.86, blue: 0.14)
    static let violet = Color(red: 0.36, green: 0.16, blue: 0.62)
    static let green = Color(red: 0.40, green: 0.78, blue: 0.22)
}

/// A night sky over the green rim of a planet.
struct Sky: View {
    var body: some View {
        Canvas { context, size in
            let w = size.width, h = size.height, box = Path(CGRect(origin: .zero, size: size))
            context.fill(box, with: .linearGradient(Gradient(colors: [Palette.night, Palette.blue, Palette.violet]), startPoint: .zero, endPoint: CGPoint(x: w * 0.4, y: h)))
            var seed: UInt64 = 1999
            func random() -> CGFloat { seed = seed &* 6364136223846793005 &+ 1442695040888963407; return CGFloat(seed >> 40) / CGFloat(1 << 24) }
            for _ in 0..<110 {
                let x = random() * w, y = random() * h, r = (0.4 + random() * random() * 1.8) * min(w, h) / 400
                context.fill(Path(ellipseIn: CGRect(x: x - r, y: y - r, width: 2 * r, height: 2 * r)), with: .color(.white.opacity(0.35 + 0.6 * random())))
            }
            let r = max(w, h) * 1.1, planet = Path(ellipseIn: CGRect(x: w * 0.55 - r, y: h * 0.86, width: 2 * r, height: 2 * r))
            context.drawLayer { layer in
                layer.addFilter(.shadow(color: Palette.green.opacity(0.9), radius: min(w, h) * 0.07))
                layer.fill(planet, with: .linearGradient(Gradient(colors: [Palette.green, Color(red: 0.03, green: 0.20, blue: 0.12)]), startPoint: CGPoint(x: 0, y: h * 0.86), endPoint: CGPoint(x: 0, y: h * 1.08)))
            }
        }
    }
}

/// A toy rocket, nose up.
struct Rocket: View {
    var body: some View {
        Canvas { context, size in
            let w = size.width
            func at(_ x: CGFloat, _ y: CGFloat) -> CGPoint { CGPoint(x: x * w, y: y * w) }
            let edge = Color(white: 0.12), line = w * 0.022
            func draw(_ path: Path, _ colors: [Color]) {
                context.fill(path, with: .linearGradient(Gradient(colors: colors), startPoint: at(0.2, 0), endPoint: at(0.8, 0)))
                context.stroke(path, with: .color(edge), style: StrokeStyle(lineWidth: line, lineJoin: .round))
            }
            draw(Path { p in p.move(to: at(0.38, 1.36)); p.addQuadCurve(to: at(0.5, 1.88), control: at(0.33, 1.66)); p.addQuadCurve(to: at(0.62, 1.36), control: at(0.67, 1.66)); p.closeSubpath() }, [Palette.orange, Palette.yellow, Palette.orange])
            for s in [CGFloat(-1), 1] {
                draw(Path { p in p.move(to: at(0.5 + s * 0.20, 0.86)); p.addQuadCurve(to: at(0.5 + s * 0.45, 1.48), control: at(0.5 + s * 0.46, 1.06)); p.addQuadCurve(to: at(0.5 + s * 0.16, 1.28), control: at(0.5 + s * 0.32, 1.30)); p.closeSubpath() },
                     [Palette.violet, Color(red: 0.60, green: 0.36, blue: 0.86)])
            }
            let hull = Path { p in p.move(to: at(0.5, 0.04)); p.addCurve(to: at(0.66, 1.38), control1: at(0.80, 0.34), control2: at(0.82, 0.98)); p.addLine(to: at(0.34, 1.38)); p.addCurve(to: at(0.5, 0.04), control1: at(0.18, 0.98), control2: at(0.20, 0.34)); p.closeSubpath() }
            draw(hull, [.white, Color(white: 0.93), Color(white: 0.66)])
            context.drawLayer { layer in
                layer.clip(to: hull)
                layer.fill(Path(CGRect(x: 0, y: 0, width: w, height: w * 0.36)), with: .linearGradient(Gradient(colors: [Color(red: 0.93, green: 0.20, blue: 0.18), Color(red: 0.62, green: 0.06, blue: 0.08)]), startPoint: at(0.25, 0), endPoint: at(0.75, 0)))
                layer.fill(Path(CGRect(x: 0, y: w * 1.12, width: w, height: w * 0.10)), with: .color(Palette.green))
                layer.stroke(Path { p in p.move(to: at(0, 0.36)); p.addLine(to: at(1, 0.36)) }, with: .color(edge), lineWidth: line)
            }
            context.stroke(hull, with: .color(edge), style: StrokeStyle(lineWidth: line, lineJoin: .round))
            draw(Path(ellipseIn: CGRect(x: 0.37 * w, y: 0.52 * w, width: 0.26 * w, height: 0.26 * w)), [Color(red: 0.56, green: 0.86, blue: 1), Color(red: 0.10, green: 0.42, blue: 0.80)])
        }.aspectRatio(1 / 1.92, contentMode: .fit)
    }
}

/// What stands in the title picture's place until the disc is chosen.
struct Poster: View {
    var body: some View {
        GeometryReader { g in
            let w = g.size.width, h = g.size.height
            ZStack(alignment: .topLeading) {
                Sky()
                Rocket().frame(height: h * 0.82).rotationEffect(.degrees(24)).shadow(color: .black.opacity(0.5), radius: 12, y: 8).offset(x: w * 0.64, y: h * 0.07)
                VStack(alignment: .leading, spacing: -2) {
                    Lettering(text: "TOY STORY 2", size: w * 0.072, colors: [Palette.yellow, Palette.orange])
                    Lettering(text: "BUZZ LIGHTYEAR", size: w * 0.043, colors: [.white, Color(red: 0.72, green: 0.95, blue: 0.62)])
                    Lettering(text: "TO THE RESCUE", size: w * 0.043, colors: [Color(red: 0.72, green: 0.95, blue: 0.62), Palette.green])
                }.padding(w * 0.05)
            }
        }.clipped()
    }
}

struct Lettering: View {
    let text: String, size: CGFloat, colors: [Color]
    var body: some View {
        Text(text).font(.system(size: size, weight: .black)).italic().fontWidth(.expanded).fixedSize()
            .foregroundStyle(LinearGradient(colors: colors, startPoint: .top, endPoint: .bottom))
            .shadow(color: .black.opacity(0.9), radius: 1, x: 2, y: 2).shadow(color: .black.opacity(0.5), radius: 6)
    }
}

struct AppMark: View {
    var body: some View {
        GeometryReader { g in
            let s = g.size.width
            ZStack {
                Sky()
                Rocket().frame(height: s * 0.80).rotationEffect(.degrees(24)).shadow(color: .black.opacity(0.5), radius: s * 0.02, y: s * 0.015)
            }.frame(width: s, height: s).clipShape(RoundedRectangle(cornerRadius: s * 0.225, style: .continuous))
        }
    }
}

/// A square piece of the player's own title picture, for the finished game's icon.
enum Cutout {
    static func hero(_ image: NSImage) -> NSImage? {
        guard let whole = image.cgImage(forProposedRect: nil, context: nil, hints: nil) else { return nil }
        let box = CGRect(x: 121, y: 90, width: 140, height: 140)
        return whole.cropping(to: box).map { NSImage(cgImage: $0, size: box.size) }
    }
}

struct GameIcon: View {
    let picture: NSImage
    var body: some View {
        GeometryReader { g in
            Image(nsImage: picture).resizable().interpolation(.high).clipShape(RoundedRectangle(cornerRadius: g.size.width * 0.225, style: .continuous))
        }
    }
}
