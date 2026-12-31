// cc main.c -I ../../dist -L ../../dist -lbpx -o drop && ./drop > drop.pam
#include <stdio.h>
#include "bpx.h"

enum { W = 128 };
static uint8_t px[W * W * 4];

int main(void) {
    bpx_clear(px, sizeof px);
    bpx_line(px, sizeof px, W, 64, 64, 64, 64, 120, 0x6E0A14FF);  // dial: a line of no length is a disc
    bpx_line(px, sizeof px, W, 64, 64, 36, 44, 8, 0xE8DCC8FF);    // hour
    bpx_line(px, sizeof px, W, 64, 64, 104, 40, 5, 0xE8DCC8FF);   // minute
    bpx_straighten(px, sizeof px);
    printf("P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", W, W);
    fwrite(px, 1, sizeof px, stdout);
    return 0;
}
