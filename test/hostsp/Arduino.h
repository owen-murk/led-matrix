// Shims so src/spotify.cpp runs on a laptop with a fake clock and fake server.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
struct String : std::string {
  using std::string::string;
  String(const std::string &s = "") : std::string(s) {}
  explicit String(long n) : std::string(std::to_string(n)) {}
  int toInt() const { return atoi(c_str()); }
};
inline String operator+(const String &a, const char *b) { return String((const std::string &)a + b); }
inline String operator+(const String &a, const String &b) { return String((const std::string &)a + (const std::string &)b); }
typedef int SemaphoreHandle_t;
#define portMAX_DELAY 0
inline void xSemaphoreTake(int, int) {}
inline void xSemaphoreGive(int) {}
