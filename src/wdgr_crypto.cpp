#include "wdgr_crypto.h"

#include <string.h>

namespace wdgr {

namespace {

const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
    0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
    0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
    0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
    0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

inline uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }

void transform(uint32_t state[8], const uint8_t block[64]) {
  uint32_t w[64];
  for (int i = 0; i < 16; i++) {
    w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
           ((uint32_t)block[i * 4 + 2] << 8) | (uint32_t)block[i * 4 + 3];
  }
  for (int i = 16; i < 64; i++) {
    uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
    uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
  uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
  for (int i = 0; i < 64; i++) {
    uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
    uint32_t ch = (e & f) ^ (~e & g);
    uint32_t t1 = h + S1 + ch + K[i] + w[i];
    uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
    uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    uint32_t t2 = S0 + maj;
    h = g; g = f; f = e; e = d + t1;
    d = c; c = b; b = a; a = t1 + t2;
  }
  state[0] += a; state[1] += b; state[2] += c; state[3] += d;
  state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

}  // namespace

void Sha256::init() {
  static const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  memcpy(state, iv, sizeof(iv));
  bitLen = 0;
  bufLen = 0;
}

void Sha256::update(const uint8_t* data, size_t len) {
  for (size_t i = 0; i < len; i++) {
    buf[bufLen++] = data[i];
    if (bufLen == 64) {
      transform(state, buf);
      bitLen += 512;
      bufLen = 0;
    }
  }
}

void Sha256::final(uint8_t out[SHA256_LEN]) {
  uint64_t totalBits = bitLen + (uint64_t)bufLen * 8;
  buf[bufLen++] = 0x80;
  if (bufLen > 56) {
    while (bufLen < 64) buf[bufLen++] = 0;
    transform(state, buf);
    bufLen = 0;
  }
  while (bufLen < 56) buf[bufLen++] = 0;
  for (int i = 7; i >= 0; i--) buf[bufLen++] = (uint8_t)(totalBits >> (i * 8));
  transform(state, buf);
  for (int i = 0; i < 8; i++) {
    out[i * 4] = (uint8_t)(state[i] >> 24);
    out[i * 4 + 1] = (uint8_t)(state[i] >> 16);
    out[i * 4 + 2] = (uint8_t)(state[i] >> 8);
    out[i * 4 + 3] = (uint8_t)(state[i]);
  }
}

void HmacSha256::init(const uint8_t* key, size_t keyLen) {
  uint8_t k[64];
  memset(k, 0, sizeof(k));
  if (keyLen > 64) {
    Sha256 h;
    h.init();
    h.update(key, keyLen);
    h.final(k);
  } else {
    memcpy(k, key, keyLen);
  }
  uint8_t pad[64];
  for (int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x36;
  inner.init();
  inner.update(pad, 64);
  for (int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x5c;
  outer.init();
  outer.update(pad, 64);
  memset(k, 0, sizeof(k));
  memset(pad, 0, sizeof(pad));
}

void HmacSha256::update(const uint8_t* data, size_t len) { inner.update(data, len); }

void HmacSha256::update(const char* str) {
  inner.update((const uint8_t*)str, strlen(str));
}

void HmacSha256::final(uint8_t out[SHA256_LEN]) {
  uint8_t ih[SHA256_LEN];
  inner.final(ih);
  outer.update(ih, SHA256_LEN);
  outer.final(out);
}

void hmacLabel(const uint8_t* key, size_t keyLen, const char* label,
               const uint8_t* a, size_t aLen, const uint8_t* b, size_t bLen,
               uint8_t out[SHA256_LEN]) {
  HmacSha256 h;
  h.init(key, keyLen);
  h.update(label);
  if (a && aLen) h.update(a, aLen);
  if (b && bLen) h.update(b, bLen);
  h.final(out);
}

void messageXor(const uint8_t key[SHA256_LEN], uint8_t dir, uint32_t counter, uint8_t* data, size_t len) {
  uint8_t block[SHA256_LEN];
  uint32_t i = 0;
  for (size_t off = 0; off < len; off += SHA256_LEN, i++) {
    uint8_t a[9] = {dir, (uint8_t)(counter >> 24), (uint8_t)(counter >> 16), (uint8_t)(counter >> 8),
                    (uint8_t)counter, (uint8_t)(i >> 24), (uint8_t)(i >> 16), (uint8_t)(i >> 8), (uint8_t)i};
    hmacLabel(key, SHA256_LEN, "WDGR2/ks", a, sizeof(a), nullptr, 0, block);
    size_t n = len - off < SHA256_LEN ? len - off : SHA256_LEN;
    for (size_t j = 0; j < n; j++) data[off + j] ^= block[j];
  }
  memset(block, 0, sizeof(block));
}

void messageTag(const uint8_t key[SHA256_LEN], uint8_t dir, uint32_t counter, const uint8_t* ct,
                size_t len, uint8_t out[SHA256_LEN]) {
  uint8_t a[5] = {dir, (uint8_t)(counter >> 24), (uint8_t)(counter >> 16), (uint8_t)(counter >> 8),
                  (uint8_t)counter};
  hmacLabel(key, SHA256_LEN, "WDGR2/msg", a, sizeof(a), ct, len, out);
}

uint32_t crc32(const uint8_t* data, size_t len) {
  uint32_t crc = 0xffffffff;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xedb88320 & (0 - (crc & 1)));
  }
  return ~crc;
}

bool ctEqual(const uint8_t* a, const uint8_t* b, size_t len) {
  uint8_t diff = 0;
  for (size_t i = 0; i < len; i++) diff |= a[i] ^ b[i];
  return diff == 0;
}

void toHex(const uint8_t* data, size_t len, char* out) {
  static const char digits[] = "0123456789abcdef";
  for (size_t i = 0; i < len; i++) {
    out[i * 2] = digits[data[i] >> 4];
    out[i * 2 + 1] = digits[data[i] & 0x0f];
  }
  out[len * 2] = '\0';
}

static int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

int fromHex(const char* hex, uint8_t* out, size_t outMax) {
  if (!hex) return -1;
  size_t n = strlen(hex);
  if (n % 2 != 0 || n / 2 > outMax) return -1;
  for (size_t i = 0; i < n / 2; i++) {
    int hi = hexVal(hex[i * 2]);
    int lo = hexVal(hex[i * 2 + 1]);
    if (hi < 0 || lo < 0) return -1;
    out[i] = (uint8_t)((hi << 4) | lo);
  }
  return (int)(n / 2);
}

}  // namespace wdgr
