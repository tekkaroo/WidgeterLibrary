// Widgeter - portable crypto primitives (WDGR2): SHA-256, HMAC-SHA256, an HMAC-based stream
// cipher with per-message counters, CRC32, constant-time compare and hex helpers.
// No platform dependencies: the same code runs on ESP32 and in the desktop test harness.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace wdgr {

static const size_t SHA256_LEN = 32;

struct Sha256 {
  uint32_t state[8];
  uint64_t bitLen;
  uint8_t buf[64];
  size_t bufLen;
  void init();
  void update(const uint8_t* data, size_t len);
  void final(uint8_t out[SHA256_LEN]);
};

struct HmacSha256 {
  Sha256 inner;
  Sha256 outer;
  void init(const uint8_t* key, size_t keyLen);
  void update(const uint8_t* data, size_t len);
  void update(const char* str);
  void final(uint8_t out[SHA256_LEN]);
};

// out = HMAC(key, label || a || b)
void hmacLabel(const uint8_t* key, size_t keyLen, const char* label, const uint8_t* a, size_t aLen,
               const uint8_t* b, size_t bLen, uint8_t out[SHA256_LEN]);

// XOR data in place with the keystream of one message.
//   block_i = HMAC(key, "WDGR2/ks" || dir || u32be(counter) || u32be(i))
// dir is 0 for app -> device and 1 for device -> app. Encrypt and decrypt are the same operation.
void messageXor(const uint8_t key[SHA256_LEN], uint8_t dir, uint32_t counter, uint8_t* data, size_t len);

// Tag over one encrypted message: HMAC(key, "WDGR2/msg" || dir || u32be(counter) || ct)
void messageTag(const uint8_t key[SHA256_LEN], uint8_t dir, uint32_t counter, const uint8_t* ct,
                size_t len, uint8_t out[SHA256_LEN]);

bool ctEqual(const uint8_t* a, const uint8_t* b, size_t len);
uint32_t crc32(const uint8_t* data, size_t len);  // zlib / IEEE

void toHex(const uint8_t* data, size_t len, char* out);  // writes 2*len chars + NUL
int fromHex(const char* hex, uint8_t* out, size_t outMax);  // bytes written, or -1

}  // namespace wdgr
