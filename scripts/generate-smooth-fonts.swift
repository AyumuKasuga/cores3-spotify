import CoreGraphics
import CoreText
import Foundation

let fontURL = URL(fileURLWithPath: CommandLine.arguments[1])
let destination = URL(fileURLWithPath: CommandLine.arguments[2])
guard let provider = CGDataProvider(url: fontURL as CFURL), let face = CGFont(provider) else {
    fatalError("Could not load the font")
}

func makeFont(_ pointSize: CGFloat, _ characters: String) -> [UInt8] {
    let font = CTFontCreateWithGraphicsFont(face, pointSize, nil, nil)
    var metrics: [Int] = []
    var bitmap: [UInt8] = []
    let letters = Set(characters.utf16).sorted()
    var ascent = 0
    var descent = 0
    for character in letters {
        var char = character
        var glyph: CGGlyph = 0
        guard CTFontGetGlyphsForCharacters(font, &char, &glyph, 1) else {
            continue
        }
        let bounds = CTFontGetBoundingRectsForGlyphs(font, .horizontal, &glyph, nil, 1).integral
        let width = Int(bounds.width), height = Int(bounds.height)
        let advance = CTFontGetAdvancesForGlyphs(font, .horizontal, &glyph, nil, 1)
        let y = Int(bounds.maxY)
        ascent = max(ascent, y)
        descent = max(descent, height - y)
        metrics += [Int(character), height, width, Int(advance.rounded()), y, Int(bounds.minX), 0]
        if width == 0 || height == 0 { continue }
        var pixels = [UInt8](repeating: 0, count: width * height)
        pixels.withUnsafeMutableBytes { raw in
            let context = CGContext(data: raw.baseAddress, width: width, height: height,
                                    bitsPerComponent: 8, bytesPerRow: width,
                                    space: CGColorSpaceCreateDeviceGray(), bitmapInfo: 0)!
            context.setShouldAntialias(true)
            context.setShouldSmoothFonts(false)
            context.setFillColor(gray: 1, alpha: 1)
            var position = CGPoint(x: -bounds.minX, y: -bounds.minY)
            CTFontDrawGlyphs(font, &glyph, &position, 1, context)
        }
        bitmap += pixels
    }
    let header = [metrics.count / 7, 11, Int(pointSize), 0, ascent, descent]
    var data = (header + metrics).flatMap { withUnsafeBytes(of: Int32($0).bigEndian) { Array($0) } }
    data += bitmap
    return data
}

var source = """
// Antialiased glyph masks from Atkinson Hyperlegible Bold, SIL Open Font License 1.1.
// See fonts/OFL.txt. The data uses the M5GFX VLW format.
#pragma once
#include <stdint.h>

"""
let latin = String((32...255).compactMap(UnicodeScalar.init).map(Character.init))
    .filter { !$0.isWhitespace && !$0.isNewline } + " ·–—’…"
let fonts: [(String, CGFloat, String)] = [
    ("DeckTitle", 31, latin),
    ("DeckCompactTitle", 25, latin),
    ("DeckLabel", 17, latin),
]
for (name, size, characters) in fonts {
    source += "\ninline constexpr uint8_t \(name)[] = {\n"
    let bytes = makeFont(size, characters)
    for offset in stride(from: 0, to: bytes.count, by: 20) {
        source += "  " + bytes[offset..<min(offset + 20, bytes.count)].map(String.init).joined(separator: ", ") + ",\n"
    }
    source += "};\n"
}
try source.write(to: destination, atomically: true, encoding: .utf8)
