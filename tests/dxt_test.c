#include "dxt.h"
#include <stdio.h>
#include <string.h>

static int test_dxt1(void) {
    uint8_t block[8] = {0x00,0xf8, 0x1f,0x00, 0xe4};
    uint8_t rgba[16][4];
    const uint8_t expected[4][4] = {
        {255,0,0,255}, {0,0,255,255}, {170,0,85,255}, {85,0,170,255}
    };
    dxt_decode_block(DXT1,block,rgba);
    if (memcmp(rgba,expected,sizeof(expected))) return 0;
    memset(block,0,sizeof(block));
    block[4] = 3;
    dxt_decode_block(DXT1,block,rgba);
    return rgba[0][3] == 0 && rgba[1][3] == 255;
}

static int test_alpha(void) {
    uint8_t block[16] = {0x80,0xff};
    uint8_t rgba[16][4];
    dxt_decode_block(DXT3,block,rgba);
    if (rgba[0][3] != 0 || rgba[1][3] != 136 || rgba[2][3] != 255) return 0;
    /* The selector sequence 0..7 occupies 24 bits, little endian. */
    block[2] = 0x88; block[3] = 0xc6; block[4] = 0xfa;
    const uint8_t short_ramp[] = {0,100,20,40,60,80,0,255};
    const uint8_t long_ramp[] = {70,0,60,50,40,30,20,10};
    block[0] = 0; block[1] = 100;
    dxt_decode_block(DXT5,block,rgba);
    for (int i=0; i<8; ++i) if (rgba[i][3] != short_ramp[i]) return 0;
    block[0] = 70; block[1] = 0;
    dxt_decode_block(DXT5,block,rgba);
    for (int i=0; i<8; ++i) if (rgba[i][3] != long_ramp[i]) return 0;
    return 1;
}

static int test_partial_blocks(void) {
    uint8_t blocks[40] = {0};
    blocks[8] = 0x1f;
    blocks[24+1] = 0xf8;
    uint8_t pixels[5*5+1][4] = {{0}};
    memset(pixels[25],0xcc,4);
    dxt_decode_image(DXT1,blocks,24,5,5,pixels[0]);
    return pixels[4][2] == 255 && pixels[20][0] == 255 && pixels[24][3] == 255
        && pixels[25][0] == 0xcc && pixels[25][3] == 0xcc;
}

int main(void) {
    if (test_dxt1() && test_alpha() && test_partial_blocks()) return 0;
    fputs("Incorrect DXT color, alpha or partial block decoding\n",stderr);
    return 1;
}
