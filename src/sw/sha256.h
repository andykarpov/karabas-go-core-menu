// SHA-256 (FIPS 180-4) of a stream: the check of a downloaded core against the index of the mirror.
#pragma once
#include <stdint.h>
#include <stddef.h>

typedef struct {
  uint32_t h[8];
  uint64_t len;        // bytes so far
  uint8_t buf[64];
  uint32_t used;
} sha256_t;

void sha256_init(sha256_t *s);
void sha256_update(sha256_t *s, const void *data, size_t n);
void sha256_final(sha256_t *s, uint8_t out[32]);
void sha256_hex(const uint8_t d[32], char out[65]);
