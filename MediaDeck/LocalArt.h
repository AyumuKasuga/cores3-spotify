#pragma once
#include "Deck.h"

void startArtwork();
std::shared_ptr<const Artwork> artworkFor(const String& url);
// True once after a download finishes, so that the display can redraw.
bool takeNewArtwork();
