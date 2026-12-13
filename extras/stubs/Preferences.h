#pragma once
#include <stddef.h>
struct Preferences { bool begin(const char*, bool); size_t getBytes(const char*, void*, size_t); size_t putBytes(const char*, const void*, size_t); bool remove(const char*); };
