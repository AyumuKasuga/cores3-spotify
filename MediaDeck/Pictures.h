#pragma once

// Turns downloaded artwork into finished pictures on a background task, because decoding a cover
// takes long enough to freeze the display.
#include "Deck.h"
#include "Paint.h"

#include <memory>

// Backdrop fills the main screen, Cover is the Spotify page's 96 px square, and Row is the 34 px
// square in search results.
enum class PictureKind : uint8_t { Backdrop, Cover, Row };

// Finished pixels in PSRAM. A sprite per picture would use up internal RAM that TLS needs.
struct Picture {
  uint16_t* pixels = nullptr;
  int width = 0, height = 0;
  Picture() = default;
  Picture(const Picture&) = delete;
  Picture& operator=(const Picture&) = delete;
  ~Picture() { free(pixels); }
  void draw(int x, int y, int radius, int alpha = 255) const {
    ui::picture(pixels, width, height, x, y, radius, alpha);
  }
};

void startPictures();
// The finished picture, or nullptr while it is being prepared or if it can't be decoded. Call it on
// every redraw.
std::shared_ptr<const Picture> pictureFor(const std::shared_ptr<const Artwork>& art, PictureKind kind);
// The same for what a player shows. It uses a new download at once, before the player's next update
// brings it along.
std::shared_ptr<const Picture> pictureFor(const Player& player, PictureKind kind);
// Shown without artwork and while it loads. nullptr if there was no memory for it.
const Picture* plainBackdrop();
// True once after a picture finishes, so the display can redraw.
bool takeNewPicture();
#ifdef MEDIADECK_DIAGNOSTICS
uint32_t pictureMs();  // How long the last picture took.
#endif
