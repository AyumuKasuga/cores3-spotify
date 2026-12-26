#pragma once

// Plays chimes on the built-in speaker. Call everything from the display loop.
#include "ChimeTones.h"

// Percent of the speaker's volume range; 0 turns chimes off.
extern int chimeVolume;

// Starts a chime unless another one is playing or the microphone is in use.
void playChime(Chime chime);
// Switches the amplifier off once a chime ends.
void updateChimes();
// Frees the audio hardware, which the speaker shares with the microphone.
void stopChimes();
