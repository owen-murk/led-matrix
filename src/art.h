#pragma once
#include "draw.h"
// Decode a JPEG of any size to 32x32 RGB. A 64x64 cover decodes at 1/2 scale.
bool decodeArt(uint8_t *jpg, int len, uint8_t *out);
