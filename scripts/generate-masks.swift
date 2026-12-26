import CoreGraphics
import CoreText
import Foundation

// Usage: generate-masks.swift fonts INTER_VARIABLE_TTF MediaDeck/Fonts.h
//        generate-masks.swift icons MediaDeck/Icons.h
// Draws the interface's type and icons as antialiased masks of 4 bits per pixel, high nibble first.
// Each mask starts on a whole byte. Inter 4 comes from https://github.com/rsms/inter/releases.
let arguments = CommandLine.arguments
let destination = URL(fileURLWithPath: arguments.last!)

struct Mask {
    let width: Int, height: Int
    let bytes: [UInt8]
}

// `draw` gets a context whose origin is the mask's bottom left corner.
func makeMask(_ width: Int, _ height: Int, _ draw: (CGContext) -> Void) -> Mask {
    var pixels = [UInt8](repeating: 0, count: width * height)
    if !pixels.isEmpty { pixels.withUnsafeMutableBytes { raw in
        let context = CGContext(data: raw.baseAddress, width: width, height: height, bitsPerComponent: 8,
                                bytesPerRow: width, space: CGColorSpaceCreateDeviceGray(), bitmapInfo: 0)!
        context.setShouldAntialias(true)
        context.setShouldSmoothFonts(false)
        context.setAllowsFontSubpixelPositioning(true)
        context.setShouldSubpixelPositionFonts(true)
        context.setAllowsFontSubpixelQuantization(false)
        context.setShouldSubpixelQuantizeFonts(false)
        context.setFillColor(gray: 1, alpha: 1)
        context.setStrokeColor(gray: 1, alpha: 1)
        draw(context)
    } }
    let levels = pixels.map { UInt8((Int($0) * 15 + 127) / 255) }
    let bytes = stride(from: 0, to: levels.count, by: 2).map {
        levels[$0] << 4 | ($0 + 1 < levels.count ? levels[$0 + 1] : 0)
    }
    return Mask(width: width, height: height, bytes: bytes)
}

func array(_ name: String, _ bytes: [UInt8]) -> String {
    var text = "inline constexpr uint8_t \(name)[] = {\n"
    for offset in stride(from: 0, to: bytes.count, by: 24) {
        text += "  " + bytes[offset..<min(offset + 24, bytes.count)].map(String.init).joined(separator: ",") + ",\n"
    }
    return text + "};\n"
}

// MARK: Fonts

func characters(_ ranges: [ClosedRange<Int>]) -> [UniChar] { ranges.joined().map(UniChar.init) }
let latin = characters([0x20...0x7E, 0xA1...0xAC, 0xAE...0xFF])
let beyond = characters([
    0x100...0x17F, 0x192...0x192, 0x218...0x21B,  // Latin
    0x384...0x3CE,  // Greek
    0x400...0x45F, 0x490...0x493, 0x49A...0x49B, 0x4A2...0x4A3, 0x4AE...0x4B1, 0x4BA...0x4BB,  // Cyrillic
    0x4D8...0x4D9, 0x4E8...0x4E9,
    0x2010...0x2015, 0x2018...0x201E, 0x2020...0x2022, 0x2026...0x2026, 0x2030...0x2030,  // Punctuation
    0x2039...0x203A, 0x20AC...0x20AC, 0x2116...0x2116, 0x2122...0x2122,
    0x2190...0x2193, 0x221E...0x221E, 0x25A0...0x25A1, 0x25B2...0x25B3, 0x25B6...0x25B7, 0x25BC...0x25BD,  // Symbols
    0x25C6...0x25C7, 0x25CB...0x25CB, 0x25CF...0x25CF, 0x2605...0x2606, 0x2661...0x2661, 0x2665...0x2665,
    0x2713...0x2713, 0x2717...0x2717,
])

struct Face {
    let name: String, size: Double, weight: Double, optical: Double, tracking: Double
    let phases: Int, tabular: Bool
}

func tag(_ name: String) -> Int { name.utf8.reduce(0) { $0 << 8 | Int($1) } }

func makeFonts() -> String {
    let provider = CGDataProvider(url: URL(fileURLWithPath: arguments[2]) as CFURL)!
    let base = CTFontCreateWithGraphicsFont(CGFont(provider)!, 16, nil, nil)
    func font(_ size: Double, _ weight: Double, _ optical: Double, tabular: Bool = false) -> CTFont {
        // Contextual alternates would change glyphs depending on their neighbors.
        let features = [["CTFeatureOpenTypeTag": "calt", "CTFeatureOpenTypeValue": 0],
                        ["CTFeatureOpenTypeTag": "tnum", "CTFeatureOpenTypeValue": tabular ? 1 : 0]]
        let descriptor = CTFontDescriptorCreateWithAttributes([
            kCTFontVariationAttribute: [tag("wght"): weight, tag("opsz"): optical],
            kCTFontFeatureSettingsAttribute: features,
        ] as CFDictionary)
        return CTFontCreateCopyWithAttributes(base, size, nil, descriptor)
    }
    // Shapes text so that features such as tabular digits apply.
    func shape(_ text: String, _ font: CTFont) -> (glyph: CGGlyph, width: Double) {
        let string = NSAttributedString(string: text, attributes: [
            NSAttributedString.Key(kCTFontAttributeName as String): font,
            NSAttributedString.Key(kCTLigatureAttributeName as String): 0,
        ])
        let line = CTLineCreateWithAttributedString(string)
        let run = (CTLineGetGlyphRuns(line) as! [CTRun])[0]
        var glyph: CGGlyph = 0
        CTRunGetGlyphs(run, CFRange(location: 0, length: 1), &glyph)
        return (glyph, CTLineGetTypographicBounds(line, nil, nil, nil))
    }

    // Inter's capitals are 8/11 and its lowercase letters 6/11 of the size, so multiples of 5.5 px put
    // both on whole pixels. The caption size lines up its lowercase letters.
    let faces = [
        Face(name: "Title", size: 27.5, weight: 640, optical: 28, tracking: 0, phases: 1, tabular: false),
        Face(name: "Heading", size: 22, weight: 640, optical: 22, tracking: 0, phases: 1, tabular: false),
        Face(name: "Body", size: 16.5, weight: 580, optical: 14, tracking: 0, phases: 2, tabular: false),
        Face(name: "Caption", size: 12.83, weight: 520, optical: 14, tracking: 0.1, phases: 2, tabular: true),
    ]
    var source = """
    // Antialiased glyph masks of Inter, SIL Open Font License 1.1. See fonts/INTER.txt.
    // Generated by scripts/generate-masks.swift.
    #pragma once
    #include "Type.h"


    """
    for face in faces {
        let font = font(face.size, face.weight, face.optical, tabular: face.tabular)
        var entries = "", mask: [UInt8] = [], count = 0
        for code in (latin + beyond).sorted() {
            var char = code, glyph: CGGlyph = 0
            guard CTFontGetGlyphsForCharacters(font, &char, &glyph, 1) else { continue }
            if face.tabular && (48...57).contains(code) { glyph = shape(String(UnicodeScalar(code)!), font).glyph }
            var box = CTFontGetBoundingRectsForGlyphs(font, .horizontal, &glyph, nil, 1)
            // Room for the glyph at every fraction of a pixel.
            box.size.width += Double(face.phases - 1) / Double(face.phases)
            let bounds = code == 0x20 ? .zero : box.integral
            let width = Int(bounds.width), height = Int(bounds.height)
            let advance = CTFontGetAdvancesForGlyphs(font, .horizontal, &glyph, nil, 1) + face.tracking
            entries += "  {\(mask.count), \(code), \(Int((advance * 16).rounded())), \(width), \(height), " +
                "\(Int(bounds.minX)), \(Int(bounds.maxY))},\n"
            for phase in 0..<face.phases {
                mask += makeMask(width, height) { context in
                    var position = CGPoint(x: -bounds.minX + Double(phase) / Double(face.phases), y: -bounds.minY)
                    CTFontDrawGlyphs(font, &glyph, &position, 1, context)
                }.bytes
            }
            count += 1
        }
        source += "inline constexpr Glyph \(face.name)Glyphs[] = {\n\(entries)};\n" + array("\(face.name)Mask", mask)
        source += "inline constexpr int \(face.name)Phases = \(face.phases);\n\n"
        print(face.name, count, "glyphs,", count * 12 + mask.count, "bytes")
    }

    // Kerning in 1/256 of the font size. Smaller adjustments than 1/64 don't show at these sizes.
    let probe = font(256, 600, 14)
    var keys: [String] = [], values: [String] = []
    let sets = [characters([0x20...0x7E, 0x2019...0x2019]), characters([0x20...0x2E, 0x410...0x44F])]
    var pairs = Set<UInt32>()
    let single = Dictionary(uniqueKeysWithValues: Set(sets.joined()).map { ($0, shape(String(UnicodeScalar($0)!), probe).width) })
    for set in sets { for first in set { for second in set { pairs.insert(UInt32(first) << 16 | UInt32(second)) } } }
    for pair in pairs.sorted() {
        let first = UniChar(pair >> 16), second = UniChar(pair & 0xFFFF)
        let text = String(UnicodeScalar(first)!) + String(UnicodeScalar(second)!)
        let kern = Int((shape(text, probe).width - single[first]! - single[second]!).rounded())
        guard abs(kern) >= 4 else { continue }
        keys.append("0x" + String(pair, radix: 16))
        values.append(String(max(-128, kern)))
    }
    print(keys.count, "kerning pairs,", keys.count * 5, "bytes")
    func wrapped(_ items: [String]) -> String {
        stride(from: 0, to: items.count, by: 16).map { "  " + items[$0..<min($0 + 16, items.count)].joined(separator: ",") + ",\n" }.joined()
    }
    source += "inline constexpr uint32_t KernPairs[] = {\n\(wrapped(keys))};\n"
    source += "inline constexpr int8_t KernValues[] = {\n\(wrapped(values))};\n"
    return source
}

// MARK: Icons

// Icons are drawn on a 24 x 24 grid with y pointing down and 2-unit strokes with round ends.
final class Pen {
    let context: CGContext
    init(_ context: CGContext) { self.context = context }

    func weight(_ width: Double) { context.setLineWidth(width) }
    func erase(_ draw: () -> Void) {
        context.saveGState()
        context.setBlendMode(.clear)
        draw()
        context.restoreGState()
    }
    func line(_ points: [(Double, Double)], closed: Bool = false, filled: Bool = false) {
        let path = CGMutablePath()
        path.addLines(between: points.map { CGPoint(x: $0.0, y: $0.1) })
        if closed { path.closeSubpath() }
        context.addPath(path)
        context.drawPath(using: filled ? .fillStroke : .stroke)
    }
    func circle(_ x: Double, _ y: Double, _ radius: Double, filled: Bool = false) {
        let box = CGRect(x: x - radius, y: y - radius, width: radius * 2, height: radius * 2)
        if filled { context.fillEllipse(in: box) } else { context.strokeEllipse(in: box) }
    }
    func box(_ x: Double, _ y: Double, _ width: Double, _ height: Double, _ radius: Double, filled: Bool = false) {
        let path = CGPath(roundedRect: CGRect(x: x, y: y, width: width, height: height),
                          cornerWidth: radius, cornerHeight: radius, transform: nil)
        context.addPath(path)
        context.drawPath(using: filled ? .fill : .stroke)
    }
    // Angles in degrees, clockwise from the right.
    func arc(_ x: Double, _ y: Double, _ radius: Double, _ from: Double, _ to: Double) {
        let path = CGMutablePath()
        path.addArc(center: CGPoint(x: x, y: y), radius: radius, startAngle: from * .pi / 180, endAngle: to * .pi / 180,
                    clockwise: false)
        context.addPath(path)
        context.strokePath()
    }
    func path(filled: Bool = false, _ build: (CGMutablePath) -> Void) {
        let path = CGMutablePath()
        build(path)
        context.addPath(path)
        context.drawPath(using: filled ? .fillStroke : .stroke)
    }
}

func heart(_ path: CGMutablePath) {
    path.move(to: CGPoint(x: 12, y: 20.2))
    path.addCurve(to: CGPoint(x: 3, y: 9.2), control1: CGPoint(x: 6.6, y: 16.2), control2: CGPoint(x: 3, y: 13))
    path.addCurve(to: CGPoint(x: 7.8, y: 4.3), control1: CGPoint(x: 3, y: 6.4), control2: CGPoint(x: 5.1, y: 4.3))
    path.addCurve(to: CGPoint(x: 12, y: 6.7), control1: CGPoint(x: 9.5, y: 4.3), control2: CGPoint(x: 11.1, y: 5.2))
    path.addCurve(to: CGPoint(x: 16.2, y: 4.3), control1: CGPoint(x: 12.9, y: 5.2), control2: CGPoint(x: 14.5, y: 4.3))
    path.addCurve(to: CGPoint(x: 21, y: 9.2), control1: CGPoint(x: 18.9, y: 4.3), control2: CGPoint(x: 21, y: 6.4))
    path.addCurve(to: CGPoint(x: 12, y: 20.2), control1: CGPoint(x: 21, y: 13), control2: CGPoint(x: 17.4, y: 16.2))
    path.closeSubpath()
}

func speaker(_ pen: Pen) {
    pen.weight(1.6)
    pen.line([(3.3, 9.6), (6.6, 9.6), (11, 5.8), (11, 18.2), (6.6, 14.4), (3.3, 14.4)], closed: true, filled: true)
}

func skip(_ pen: Pen) {
    pen.weight(2)
    pen.line([(5, 6), (14.6, 12), (5, 18)], closed: true, filled: true)
    pen.weight(2.4)
    pen.line([(19, 5.8), (19, 18.2)])
}

func play(_ pen: Pen) {
    pen.weight(2.4)
    pen.line([(7.6, 5.4), (18.6, 12), (7.6, 18.6)], closed: true, filled: true)
}

func shiftArrow(_ pen: Pen, filled: Bool) {
    pen.line([(12, 4), (20, 12), (15.5, 12), (15.5, 19.5), (8.5, 19.5), (8.5, 12), (4, 12)], closed: true, filled: filled)
}

func sun(_ pen: Pen) {
    pen.circle(12, 12, 4.2, filled: true)
    for step in 0..<8 {
        let angle = Double(step) * .pi / 4
        pen.line([(12 + cos(angle) * 7.8, 12 + sin(angle) * 7.8), (12 + cos(angle) * 9.8, 12 + sin(angle) * 9.8)])
    }
}

let icons: [(name: String, size: Int, draw: (Pen) -> Void)] = [
    ("Play", 34, play),
    ("Pause", 34, { $0.box(6.3, 5, 4, 14, 1.4, filled: true); $0.box(13.7, 5, 4, 14, 1.4, filled: true) }),
    ("PlaySmall", 16, play),
    ("Next", 28, skip),
    ("Previous", 28, { pen in
        pen.context.translateBy(x: 24, y: 0)
        pen.context.scaleBy(x: -1, y: 1)
        skip(pen)
    }),
    ("Speaker", 24, { pen in
        speaker(pen)
        pen.weight(1.9)
        pen.arc(11.4, 12, 4.4, -42, 42)
        pen.arc(11.4, 12, 8.4, -45, 45)
    }),
    ("SpeakerOff", 24, { pen in
        speaker(pen)
        pen.weight(1.9)
        pen.line([(15.4, 9.4), (20.6, 14.6)])
        pen.line([(20.6, 9.4), (15.4, 14.6)])
    }),
    ("Gear", 24, { pen in
        for step in 0..<8 {
            let angle = Double(step) * .pi / 4
            pen.weight(4)
            pen.context.setLineCap(.butt)
            pen.line([(12 + cos(angle) * 6, 12 + sin(angle) * 6), (12 + cos(angle) * 10, 12 + sin(angle) * 10)])
        }
        pen.circle(12, 12, 7.6, filled: true)
        pen.erase { pen.circle(12, 12, 3.3, filled: true) }
    }),
    ("Search", 24, { pen in
        pen.weight(2.2)
        pen.circle(10.5, 10.5, 6.6)
        pen.line([(15.5, 15.5), (20.4, 20.4)])
    }),
    ("Heart", 26, { $0.path(heart) }),
    ("HeartFilled", 26, { $0.path(filled: true, heart) }),
    ("Back", 24, { $0.weight(2.4); $0.line([(14.8, 5), (7.8, 12), (14.8, 19)]) }),
    ("Forward", 14, { $0.weight(3.2); $0.line([(8.5, 4), (16.5, 12), (8.5, 20)]) }),
    ("Backward", 14, { $0.weight(3.2); $0.line([(15.5, 4), (7.5, 12), (15.5, 20)]) }),
    ("Plus", 22, { $0.weight(2.4); $0.line([(12, 4), (12, 20)]); $0.line([(4, 12), (20, 12)]) }),
    ("Minus", 22, { $0.weight(2.4); $0.line([(4, 12), (20, 12)]) }),
    ("Microphone", 24, { pen in
        pen.box(8.6, 2.4, 6.8, 12.2, 3.4, filled: true)
        pen.weight(1.9)
        pen.arc(12, 11.2, 6.9, 0, 180)
        pen.line([(12, 18.2), (12, 21.4)])
        pen.line([(8.8, 21.4), (15.2, 21.4)])
    }),
    ("MicrophoneLarge", 44, { pen in
        pen.box(8.6, 2.4, 6.8, 12.2, 3.4, filled: true)
        pen.weight(1.7)
        pen.arc(12, 11.2, 6.9, 0, 180)
        pen.line([(12, 18.2), (12, 21.4)])
        pen.line([(8.8, 21.4), (15.2, 21.4)])
    }),
    ("Send", 24, { $0.weight(2.4); $0.line([(12, 19.5), (12, 5)]); $0.line([(5.5, 11.2), (12, 4.6), (18.5, 11.2)]) }),
    ("Note", 24, { pen in
        pen.circle(6.6, 17.6, 3, filled: true)
        pen.circle(16.6, 15.6, 3, filled: true)
        pen.line([(8.6, 17.4), (8.6, 6), (18.6, 4), (18.6, 15.4)])
        pen.weight(3.4)
        pen.line([(9.3, 7), (17.9, 5.3)])
    }),
    ("Check", 20, { $0.weight(2.8); $0.line([(4.5, 12.8), (9.6, 17.9), (19.5, 6.6)]) }),
    ("Lock", 16, { pen in
        pen.box(4.5, 10, 15, 11, 2.6, filled: true)
        pen.weight(2.4)
        pen.path { path in
            path.move(to: CGPoint(x: 8, y: 11))
            path.addLine(to: CGPoint(x: 8, y: 7.4))
            path.addArc(center: CGPoint(x: 12, y: 7.4), radius: 4, startAngle: .pi, endAngle: 0, clockwise: false)
            path.addLine(to: CGPoint(x: 16, y: 11))
        }
    }),
    ("Delete", 24, { pen in
        pen.weight(1.9)
        pen.line([(8.6, 5.5), (21, 5.5), (21, 18.5), (8.6, 18.5), (3, 12)], closed: true)
        pen.line([(11.6, 9.4), (16.8, 14.6)])
        pen.line([(16.8, 9.4), (11.6, 14.6)])
    }),
    ("Shift", 22, { shiftArrow($0, filled: false) }),
    ("ShiftFilled", 22, { shiftArrow($0, filled: true) }),
    ("Code", 18, { pen in
        pen.weight(2.2)
        for (x, y) in [(3.0, 3.0), (14.0, 3.0), (3.0, 14.0)] {
            pen.box(x + 0.5, y + 0.5, 6.5, 6.5, 1)
        }
        for (x, y) in [(13.4, 13.4), (18.2, 13.4), (15.8, 17.0), (13.4, 20.0), (19.2, 19.6)] {
            pen.box(x, y, 2.6, 2.6, 0.4, filled: true)
        }
    }),
    ("Sun", 24, sun),
    ("SunSmall", 18, sun),
    ("Wifi", 24, { pen in
        pen.weight(2.2)
        pen.circle(12, 18.4, 1.7, filled: true)
        pen.arc(12, 18.6, 5.8, -135, -45)
        pen.arc(12, 18.6, 10, -135, -45)
        pen.arc(12, 18.6, 14.2, -135, -45)
    }),
    ("Moon", 24, { pen in
        pen.circle(12, 12, 8.8, filled: true)
        pen.erase { pen.circle(16.2, 8.6, 7.4, filled: true) }
    }),
    ("Bell", 24, { pen in
        pen.path(filled: true) { path in
            path.move(to: CGPoint(x: 4.6, y: 16.8))
            path.addCurve(to: CGPoint(x: 6.6, y: 10), control1: CGPoint(x: 6.4, y: 15), control2: CGPoint(x: 6.6, y: 13))
            path.addCurve(to: CGPoint(x: 12, y: 4.4), control1: CGPoint(x: 6.6, y: 6.8), control2: CGPoint(x: 9, y: 4.4))
            path.addCurve(to: CGPoint(x: 17.4, y: 10), control1: CGPoint(x: 15, y: 4.4), control2: CGPoint(x: 17.4, y: 6.8))
            path.addCurve(to: CGPoint(x: 19.4, y: 16.8), control1: CGPoint(x: 17.4, y: 13), control2: CGPoint(x: 17.6, y: 15))
            path.closeSubpath()
        }
        pen.arc(12, 19, 2, 20, 160)
        pen.line([(12, 2.6), (12, 4)])
    }),
    ("Person", 24, { pen in
        pen.circle(12, 7.8, 4.3, filled: true)
        pen.path(filled: true) { path in
            path.move(to: CGPoint(x: 4.6, y: 20))
            path.addCurve(to: CGPoint(x: 12, y: 15), control1: CGPoint(x: 5, y: 16.8), control2: CGPoint(x: 8, y: 15))
            path.addCurve(to: CGPoint(x: 19.4, y: 20), control1: CGPoint(x: 16, y: 15), control2: CGPoint(x: 19, y: 16.8))
            path.closeSubpath()
        }
    }),
    ("Download", 24, { pen in
        pen.weight(2.2)
        pen.line([(12, 3.6), (12, 14.6)])
        pen.line([(7.2, 10), (12, 14.8), (16.8, 10)])
        pen.line([(4, 15.6), (4, 19.8), (20, 19.8), (20, 15.6)])
    }),
    ("SpeakerBox", 24, { pen in
        pen.box(5.6, 2.6, 12.8, 18.8, 3)
        pen.circle(12, 7, 1.4, filled: true)
        pen.weight(1.9)
        pen.circle(12, 14.6, 3.2)
    }),
    ("Computer", 24, { pen in
        pen.box(4.4, 5, 15.2, 10.6, 1.8)
        pen.line([(2.4, 19), (21.6, 19)])
    }),
    ("Phone", 24, { $0.box(6.8, 2.6, 10.4, 18.8, 2.6); $0.weight(1.8); $0.line([(10.8, 18.2), (13.2, 18.2)]) }),
    ("Television", 24, { $0.box(2.6, 4.6, 18.8, 12.6, 2.2); $0.line([(8, 20.6), (16, 20.6)]) }),
    ("Spotify", 26, { pen in
        pen.circle(12, 12, 11.8, filled: true)
        pen.erase {
            for (radius, y, span, width) in [(14.0, 21.4, 31.5, 2.3), (12.6, 24.2, 28.5, 2.0), (11.4, 26.8, 25.5, 1.7)] {
                pen.weight(width)
                pen.arc(11.6, y, radius, -90 - span, -90 + span)
            }
        }
    }),
]

func makeIcons() -> String {
    var names = "", entries = "", bytes: [UInt8] = []
    for (name, size, draw) in icons {
        let mask = makeMask(size, size) { context in
            context.translateBy(x: 0, y: Double(size))
            context.scaleBy(x: Double(size) / 24, y: -Double(size) / 24)
            context.setLineCap(.round)
            context.setLineJoin(.round)
            context.setLineWidth(2)
            draw(Pen(context))
        }
        names += "  \(name),\n"
        entries += "  {\(bytes.count), \(size)},\n"
        bytes += mask.bytes
    }
    print(icons.count, "icons,", bytes.count, "bytes")
    return """
    // Antialiased icon masks. Generated by scripts/generate-masks.swift.
    #pragma once
    #include <stdint.h>

    namespace ui {
    enum class Icon : uint8_t {
    \(names)};
    struct IconMask {
      uint16_t offset;
      uint8_t size;
    };
    inline constexpr IconMask IconMasks[] = {
    \(entries)};
    \(array("IconBits", bytes))}  // namespace ui

    """
}

try (arguments[1] == "icons" ? makeIcons() : makeFonts()).write(to: destination, atomically: true, encoding: .utf8)
