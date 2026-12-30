/* A small file replaced as a whole: the new text goes into <path>.tmp and takes the file's name only when every byte of it
 * was written and the file closed without an error. Until then, and after any failure, the file that is there stays as it
 * is (never removed first). Header only: the runtime (C) and the party layer (C++) use it. Not flushed to the disk: some
 * callers are on the game's main thread. */
#ifndef BB_REPLACE_FILE_H
#define BB_REPLACE_FILE_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
/* windows.h's own declaration, without the rest of windows.h. */
#ifdef __cplusplus
extern "C"
#endif
__declspec(dllimport) int __stdcall MoveFileExA(const char *from, const char *to, unsigned long flags);
#endif

/* 0 replaced; -1 not: the old file is untouched. */
static inline int bb_replace_file(const char *path, const void *data, size_t size) {
    const size_t n = strlen(path);
    char *tmp = (char *)malloc(n + 5);
    if (!tmp) return -1;
    memcpy(tmp, path, n);
    memcpy(tmp + n, ".tmp", 5);
    FILE *f = fopen(tmp, "wb");
    int ok = f != NULL;
    if (f) {
        ok = fwrite(data, 1, size, f) == size;
        ok = !fflush(f) && ok;
        ok = !fclose(f) && ok;
#ifdef _WIN32
        ok = ok && MoveFileExA(tmp, path, 1 /* MOVEFILE_REPLACE_EXISTING */);
#else
        ok = ok && !rename(tmp, path);
#endif
        if (!ok) remove(tmp);
    }
    free(tmp);
    return ok ? 0 : -1;
}
#endif
