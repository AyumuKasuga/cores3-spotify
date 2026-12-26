#pragma once

// Antialiased drawing straight into a 16-bit frame buffer. This is several times faster than the
// M5GFX primitives, which read and write PSRAM sprites through a conversion layer. Coordinates are
// pixel edges, so a circle at (160, 208) with radius 28 covers columns 132 to 187.
#include "Icons.h"

#include <cstdint>

namespace ui {
constexpr int W = 320, H = 240;

// Selects the W x H buffer to draw into, in the byte order that the display uses.
void paintInto(uint16_t* pixels);
uint16_t* paintBuffer();
// Limits drawing to these rows until the next call.
void clipRows(int top = 0, int bottom = H);

constexpr uint16_t to565(uint32_t color) {
  return uint16_t((color >> 8 & 0xF800) | (color >> 5 & 0x07E0) | (color >> 3 & 0x001F));
}

void clear(uint32_t color);
void fill(int x, int y, int width, int height, uint32_t color);
// Blends a row of 0 to 16 coverage levels.
void blendRow(int x, int y, int count, const uint8_t* levels, uint32_t color);
// Blends a mask of 4 bits per pixel, high nibble first.
void mask(const uint8_t* bits, int x, int y, int width, int height, uint32_t color, int alpha = 255);
// A rounded rectangle. Fractional edges are antialiased, so moving parts glide between pixels.
void shape(float x, float y, float width, float height, float radius, uint32_t color, int alpha = 255);
void circle(float x, float y, float radius, uint32_t color, int alpha = 255);
// Part of a ring. Angles are in degrees, clockwise from the top.
void ring(float x, float y, float radius, float thickness, float from, float to, uint32_t color);
void icon(Icon icon, int centerX, int centerY, uint32_t color, int alpha = 255);
// Copies a picture with rounded corners.
void picture(const uint16_t* pixels, int width, int height, int x, int y, int radius = 0, int alpha = 255);
}  // namespace ui
