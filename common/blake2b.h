/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ALETHEIA_BLAKE2B_H
#define ALETHEIA_BLAKE2B_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint64_t h[8];
    uint64_t t[2];
    unsigned char buf[128];
    size_t buflen;
    uint8_t outlen;
} blake2b_ctx;

void blake2b_init(blake2b_ctx *c, size_t outlen);
void blake2b_update(blake2b_ctx *c, const void *data, size_t len);
void blake2b_final(blake2b_ctx *c, unsigned char *out);
void blake2b_hex(const void *data, size_t len, char out[65]);

#endif
