#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HIGH 1
#define LOW 0
#define OUTPUT 1
#define INPUT_PULLUP 2
#define INPUT_PULLDOWN 3
uint32_t millis(); void delay(uint32_t); void pinMode(int, int); void digitalWrite(int, int); int digitalRead(int);
void esp_fill_random(void*, size_t);
struct EspClass { void restart(); }; extern EspClass ESP;
#include <stdarg.h>
// Minimal stand-in for Arduino's Print so setDebug() compiles on the desktop.
class Print { public: virtual ~Print() {} virtual size_t write(const uint8_t* b, size_t n) = 0;
  size_t printf(const char* f, ...) __attribute__((format(printf, 2, 3))) { char t[256]; va_list a; va_start(a, f); int n = vsnprintf(t, sizeof(t), f, a); va_end(a); if (n < 0) return 0; return write((const uint8_t*)t, (size_t)n < sizeof(t) ? (size_t)n : sizeof(t) - 1); } };
