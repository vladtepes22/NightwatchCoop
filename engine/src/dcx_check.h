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
/* What is wrong with a .dcx of `size` bytes whose first `n` bytes (up to DCX_HEADER) are `h`. DCX_ZEROS: space a copy
 * reserved and never filled. A file that is not a DCX at all (a mod's plain one) is never judged. */
enum { DCX_FINE, DCX_EMPTY, DCX_ZEROS, DCX_SHORT };
static inline int dcx_state(const uint8_t *h,size_t n,int64_t size) {
    size_t zeros=0;
    if (size<=0) return DCX_EMPTY;
    while (zeros<n && !h[zeros]) ++zeros;
    if (n && zeros==n) return DCX_ZEROS;
    if (n<DCX_HEADER) return (int64_t)n==size && n>=4 && !memcmp(h,"DCX",4) ? DCX_SHORT : DCX_FINE;
    return dcx_length(h,n)>size ? DCX_SHORT : DCX_FINE;
}
/* Whether the game takes these bytes for a packed file (0x20DE580): "DCX", a version up to 0x11000, "DCS" at +0x18. One it does
 * not take gets a result it has no answer for, and stays "loading". A converted copy (tools/zstdpack) always has such a
 * header and is exactly as long as it says; one that is not was damaged after it was written. */
static inline int dcx_converted_whole(const uint8_t *h,size_t n,int64_t size) {
    return n>=DCX_HEADER && !memcmp(h,"DCX",4) && !memcmp(h+0x18,"DCS",4) &&
           (((uint32_t)h[4]<<24)|((uint32_t)h[5]<<16)|((uint32_t)h[6]<<8)|h[7])<=0x11000 && dcx_length(h,n)==size;
}
static inline int dcx_ends(const char *name,size_t n,const char *ext) {
    const size_t e=strlen(ext);
    if (n<=e) return 0;
    for (size_t i=0;i<e;++i) if ((name[n-e+i]|32)!=(ext[i]|32)) return 0;
    return 1;
}
static inline int dcx_name(const char *path) { return dcx_ends(path,strlen(path),".dcx"); }
/* Whether the game may go on without a damaged file: only files that are nothing but picture, so the worst is a piece
 * of scenery, a texture, an outfit's model, an effect or a light missing on this PC. Everything else (collision, characters,
 * objects, map layouts, events, scripts, parameters, texts, navigation, cutscenes, any kind not listed) stops the
 * load instead: a hole in the ground or a missing event could end up in the save, and in co-op the worlds would
 * differ. `name`: a path of the game's, with or without .dcx. */
static inline int dcx_picture_only(const char *name) {
    static const char *const kinds[]={".flver",".tpf",".partsbnd",".ffxbnd",".gparam",".gparambnd",".btl",".btab",".btpb"};
    size_t n=strlen(name);
    if (dcx_name(name)) n-=4;
    for (size_t i=0;i<sizeof(kinds)/sizeof(kinds[0]);++i) if (dcx_ends(name,n,kinds[i])) return 1;
    return 0;
}
#endif
