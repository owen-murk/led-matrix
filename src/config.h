// Settings in NVS, namespace "cfg". Every value is stored as a string so that
// tools/provision.py can write the same keys.
#pragma once
#include <Arduino.h>

struct Live { volatile float bright = 0.7f; volatile int idleS = 300, pollS = 3; };
extern Live live;                       // cached copies the render task reads each frame

void cfgBegin();
String cfg(const char *key);            // stored value, or the default
bool cfgSet(const char *key, const String &value);   // false: unknown key or bad value
bool cfgIsSecret(const char *key);
const char *cfgKey(int i);              // nullptr past the end
String deviceId();                      // "led-a1b2c3"

void logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));  // never pass secrets
String logText();
