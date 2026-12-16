#pragma once
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

// Both ends run on little-endian machines, but binary fields are network order.
enum { MAX_DIMENSION = 4096, MAX_CURSOR = 128, MAX_PACKET = 32000000 };

enum { AUDIO_RATE = 48000, AUDIO_FRAMES = 960, MAX_OPUS = 1275 };

enum { SHIFT = 1, CONTROL = 2, OPTION = 4, COMMAND = 8 };
