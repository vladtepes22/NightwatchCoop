#ifndef BB_DCX_CHECK_H
#define BB_DCX_CHECK_H
/* The length a packed game file (.dcx) must have by its own header: 0x4c bytes of blocks, then the packed data, whose
 * size is the big-endian word at +0x20 of the "DCS" block. Every .dcx of a complete 1.09 copy (26,913 files) is exactly
 * that long. A copy that stopped half way leaves a shorter one: the game unpacks what is there, waits for the rest for
 * ever and never says so (an endless loading screen, clinic NW-9c4f91d). 0: not such a file (nothing is known). */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#define DCX_HEADER 0x4c
static inline int64_t dcx_length(const uint8_t *h,size_t n) {
    if (n<DCX_HEADER || memcmp(h,"DCX",4) || memcmp(h+0x18,"DCS",4)) return 0;
    return DCX_HEADER+(((int64_t)h[0x20]<<24)|((int64_t)h[0x21]<<16)|((int64_t)h[0x22]<<8)|h[0x23]);
}
static inline int dcx_name(const char *path) {
    const size_t n=strlen(path);
    const char *e=path+n-4;
    return n>4 && e[0]=='.' && (e[1]|32)=='d' && (e[2]|32)=='c' && (e[3]|32)=='x';
}
#endif
