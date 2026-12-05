#ifndef ATLANTIS_DXT_H
#define ATLANTIS_DXT_H

#include <stdint.h>

enum { DXT1 = 0x31545844, DXT3 = 0x33545844, DXT5 = 0x35545844 };

static inline unsigned dxt_block_size(uint32_t fourcc) {
    if (fourcc == DXT1) return 8;
    if (fourcc == DXT3 || fourcc == DXT5) return 16;
    return 0;
}

/* Return one 4 by 4 block in RGBA byte order. */
void dxt_decode_block(uint32_t fourcc, const uint8_t *block, uint8_t rgba[16][4]);
void dxt_decode_image(uint32_t fourcc, const uint8_t *blocks, unsigned pitch,
                      unsigned width, unsigned height, uint8_t *rgba);
#endif
