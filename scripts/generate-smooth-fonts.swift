import CoreGraphics
import CoreText
import Foundation

// Usage: generate-smooth-fonts.swift ATKINSON_BOLD_TTF MediaDeck/DeckFonts.h
//        generate-smooth-fonts.swift extra MediaDeck/ExtraFonts.h
// "extra" covers what Atkinson Hyperlegible lacks: Cyrillic and Central European Latin from PT Sans,
// which macOS includes, and Greek from an installed copy of Fira Code.
let extra = CommandLine.arguments[1] == "extra"
let destination = URL(fileURLWithPath: CommandLine.arguments[2])

func installed(_ name: String, _ size: CGFloat) -> CTFont {
    let font = CTFontCreateWithName(name as CFString, size, nil)
    guard CTFontCopyPostScriptName(font) as String == name else { fatalError("\(name) isn't installed") }
    return font
}

func fileFont(_ size: CGFloat) -> CTFont {
    let url = URL(fileURLWithPath: CommandLine.arguments[1])
    guard let provider = CGDataProvider(url: url as CFURL), let face = CGFont(provider) else {
        fatalError("Could not load the font")
    }
    return CTFontCreateWithGraphicsFont(face, size, nil, nil)
}

struct Glyph {
    let code: Int, width: Int, height: Int, advance: Int, left: Int, top: Int
    let pixels: [UInt8]
}

// Each character comes from the first font that has it.
func makeGlyphs(_ characters: String, _ faces: [CTFont]) -> [Glyph] {
    var glyphs: [Glyph] = []
    let letters = Set(characters.utf16).sorted()
    for character in letters {
        var char = character
        var glyph: CGGlyph = 0
        guard let font = faces.first(where: { CTFontGetGlyphsForCharacters($0, &char, &glyph, 1) }) else {
            continue
        }
        let bounds = CTFontGetBoundingRectsForGlyphs(font, .horizontal, &glyph, nil, 1).integral
        let width = Int(bounds.width), height = Int(bounds.height)
        let advance = CTFontGetAdvancesForGlyphs(font, .horizontal, &glyph, nil, 1)
        var pixels = [UInt8](repeating: 0, count: width * height)
        if !pixels.isEmpty { pixels.withUnsafeMutableBytes { raw in
            let context = CGContext(data: raw.baseAddress, width: width, height: height,
                                    bitsPerComponent: 8, bytesPerRow: width,
                                    space: CGColorSpaceCreateDeviceGray(), bitmapInfo: 0)!
            context.setShouldAntialias(true)
            context.setShouldSmoothFonts(false)
            context.setFillColor(gray: 1, alpha: 1)
            var position = CGPoint(x: -bounds.minX, y: -bounds.minY)
            CTFontDrawGlyphs(font, &glyph, &position, 1, context)
        } }
        glyphs.append(Glyph(code: Int(character), width: width, height: height, advance: Int(advance.rounded()),
                            left: Int(bounds.minX), top: Int(bounds.maxY), pixels: pixels))
    }
    return glyphs
}

// The M5GFX VLW format, with 8 bits per pixel.
func vlw(_ glyphs: [Glyph], _ pointSize: CGFloat) -> [UInt8] {
    let ascent = max(0, glyphs.map(\.top).max()!), descent = max(0, glyphs.map { $0.height - $0.top }.max()!)
    let metrics = glyphs.flatMap { [$0.code, $0.height, $0.width, $0.advance, $0.top, $0.left, 0] }
    let header = [glyphs.count, 11, Int(pointSize), 0, ascent, descent]
    return (header + metrics).flatMap { withUnsafeBytes(of: Int32($0).bigEndian) { Array($0) } } +
        glyphs.flatMap(\.pixels)
}

// SmoothGlyph entries (WideText.h) and a mask of 4 bits per pixel, high nibble first. Each glyph
// starts on a whole byte.
func packed(_ glyphs: [Glyph]) -> (entries: String, mask: [UInt8]) {
    var entries = "", mask: [UInt8] = []
    for glyph in glyphs {
        entries += "  {\(mask.count), \(glyph.code), \(glyph.width), \(glyph.height), \(glyph.advance), \(glyph.left), \(glyph.top)},\n"
        let levels = glyph.pixels.map { UInt8((Int($0) * 15 + 127) / 255) }
        for index in stride(from: 0, to: levels.count, by: 2) {
            mask.append(levels[index] << 4 | (index + 1 < levels.count ? levels[index + 1] : 0))
        }
    }
    return (entries, mask)
}

let latin = String((32...255).compactMap(UnicodeScalar.init).map(Character.init))
    .filter { !$0.isWhitespace && !$0.isNewline } + " ·–—’…"
func characters(_ ranges: [ClosedRange<Int>]) -> String {
    String(String.UnicodeScalarView(ranges.joined().compactMap(UnicodeScalar.init)))
}
let beyond = characters([
    0x100...0x17F, 0x192...0x192, 0x218...0x21B,  // Latin
    0x384...0x3CE,  // Greek
    0x400...0x45F, 0x490...0x493, 0x49A...0x49B, 0x4A2...0x4A3, 0x4AE...0x4B1, 0x4BA...0x4BB,  // Cyrillic
    0x4D8...0x4D9, 0x4E8...0x4E9,
    0x2010...0x2015, 0x2018...0x201E, 0x2020...0x2022, 0x2026...0x2026, 0x2030...0x2030,  // Punctuation
    0x2039...0x203A, 0x20AC...0x20AC, 0x2116...0x2116, 0x2122...0x2122,
])
var source: String
let fonts: [(String, CGFloat, String, [CTFont])]
if extra {
    source = """
    // Antialiased Cyrillic, Latin, and Greek masks derived from PT Sans and Fira Code.
    // See fonts/PARATYPE.txt and fonts/FIRACODE.txt.
    #pragma once
    #include "WideText.h"

    """
    func bold(_ size: CGFloat) -> [CTFont] { [installed("PTSans-Bold", size), installed("FiraCodeRoman-Bold", size * 0.95)] }
    func small(_ size: CGFloat) -> [CTFont] { [installed("PTSans-Caption", size), installed("FiraCodeRoman-Regular", size)] }
    fonts = [
        ("ExtraTitle", 31, beyond, bold(31)),
        ("ExtraCompactTitle", 25, beyond, bold(25)),
        ("ExtraLabel", 17, beyond, bold(17)),
        // Whole alphabets: these replace the ASCII-only DejaVu fonts when a line needs more.
        ("ExtraSmall", 13, latin + beyond, small(13)),
        ("ExtraTiny", 10, latin + beyond, small(10)),
    ]
} else {
    source = """
    // Antialiased glyph masks from Atkinson Hyperlegible Bold, SIL Open Font License 1.1.
    // See fonts/OFL.txt. The data uses the M5GFX VLW format.
    #pragma once
    #include <stdint.h>

    """
    fonts = [
        ("DeckTitle", 31, latin, [fileFont(31)]),
        ("DeckCompactTitle", 25, latin, [fileFont(25)]),
        ("DeckLabel", 17, latin, [fileFont(17)]),
    ]
}
for (name, size, characters, faces) in fonts {
    let glyphs = makeGlyphs(characters, faces)
    let bytes: [UInt8]
    if extra {
        let (entries, mask) = packed(glyphs)
        source += "\ninline constexpr SmoothGlyph \(name)Glyphs[] = {\n\(entries)};\n"
        source += "inline constexpr uint8_t \(name)Mask[] = {\n"
        bytes = mask
    } else {
        source += "\ninline constexpr uint8_t \(name)[] = {\n"
        bytes = vlw(glyphs, size)
    }
    print(name, glyphs.count, "glyphs,", bytes.count, "bytes")
    for offset in stride(from: 0, to: bytes.count, by: 20) {
        source += "  " + bytes[offset..<min(offset + 20, bytes.count)].map(String.init).joined(separator: ", ") + ",\n"
    }
    source += "};\n"
}
try source.write(to: destination, atomically: true, encoding: .utf8)
