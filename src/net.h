#pragma once
#include <Arduino.h>
void netTask(void *);
String statusJson();
void healthTick();      // confirms a new firmware, or rolls it back after 60 s
