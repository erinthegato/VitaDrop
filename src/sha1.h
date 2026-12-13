#ifndef VITADROP_SHA1_H
#define VITADROP_SHA1_H

#include <stddef.h>
#include <stdint.h>

/* A small SHA-1, used only to sign the head.bin file that installing needs. */
typedef struct {
    uint32_t state[5];
    uint64_t length;        /* bytes hashed so far */
    uint8_t block[64];
    size_t used;            /* bytes waiting in block */
} Sha1;

void sha1_init(Sha1 *s);
void sha1_update(Sha1 *s, const void *data, size_t len);
void sha1_final(Sha1 *s, uint8_t out[20]);

#endif
