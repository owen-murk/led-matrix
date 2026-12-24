#pragma once
#include <stdint.h>
constexpr int PATTERNS = 10;  // 0-5 wiring tests, 6 playing, 7 paused, 8 idle (fixed frames), 9 spinning record
void renderTask(void *);
void copyFrame(uint8_t *out);
