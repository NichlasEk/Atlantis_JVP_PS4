#include "dxt.h"
#include <string.h>

static unsigned read16(const uint8_t *p) {
    return p[0] | (unsigned)p[1] << 8;
}

static void unpack565(unsigned word, uint8_t rgb[3]) {
    unsigned r = word >> 11, g = (word >> 5) & 63, b = word & 31;
    rgb[0] = (r << 3) | (r >> 2);
    rgb[1] = (g << 2) | (g >> 4);
    rgb[2] = (b << 3) | (b >> 2);
}

void dxt_decode_block(uint32_t fourcc, const uint8_t *block, uint8_t rgba[16][4]) {
    const uint8_t *colors = fourcc == DXT1 ? block : block + 8;
    unsigned first = read16(colors), second = read16(colors + 2);
    int transparent = fourcc == DXT1 && first <= second;
    uint8_t palette[4][3];
    unpack565(first, palette[0]);
    unpack565(second, palette[1]);
    for (int c = 0; c < 3; ++c) {
        int a = palette[0][c], b = palette[1][c];
        palette[2][c] = transparent ? (a + b)/2 : (2*a + b)/3;
        palette[3][c] = transparent ? 0 : (a + 2*b)/3;
    }

    uint8_t alpha[8] = {0};
    uint64_t selectors = 0;
    if (fourcc == DXT5) {
        alpha[0] = block[0];
        alpha[1] = block[1];
        int steps = alpha[0] > alpha[1] ? 7 : 5;
        for (int i = 1; i < steps; ++i)
            alpha[i+1] = ((steps-i)*alpha[0] + i*alpha[1]) / steps;
        if (steps == 5) { alpha[6] = 0; alpha[7] = 255; }
        for (int i = 0; i < 6; ++i) selectors |= (uint64_t)block[i+2] << (8*i);
    }
    for (int i = 0; i < 16; ++i) {
        unsigned index = (colors[4+i/4] >> (2*(i%4))) & 3;
        memcpy(rgba[i], palette[index], 3);
        if (fourcc == DXT5) rgba[i][3] = alpha[(selectors >> (3*i)) & 7];
        else if (fourcc == DXT3) rgba[i][3] = 17*((block[i/2] >> (4*(i%2))) & 15);
        else rgba[i][3] = transparent && index == 3 ? 0 : 255;
    }
}

void dxt_decode_image(uint32_t fourcc, const uint8_t *blocks, unsigned pitch,
                      unsigned width, unsigned height, uint8_t *rgba) {
    unsigned size = dxt_block_size(fourcc);
    for (unsigned y = 0; y < height; y += 4) {
        for (unsigned x = 0; x < width; x += 4) {
            uint8_t pixels[16][4];
            dxt_decode_block(fourcc, blocks + (y/4)*pitch + (x/4)*size, pixels);
            unsigned count = width-x < 4 ? width-x : 4;
            for (unsigned row = 0; row < 4 && y+row < height; ++row)
                memcpy(rgba + 4*((y+row)*width+x), pixels[row*4], 4*count);
        }
    }
}
