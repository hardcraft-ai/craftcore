// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t h[8];
    uint64_t bits;
    uint8_t block[64];
    size_t fill;
} sha256_t;

void sha256_init(sha256_t *s);
void sha256_update(sha256_t *s, const uint8_t *data, size_t n);
void sha256_final(sha256_t *s, uint8_t out[32]);
uint32_t crc32(const uint8_t *data, size_t n);      // CRC-32 as in zlib
