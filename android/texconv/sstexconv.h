/* The Split/Second texture converter (sstexconv.cpp, libsstexconv.so): every DXT4 and DXT5 level in the installed
 * game's .ark archives converted once into ASTC with the slow, exact search and filed by a hash of its original
 * bytes in <output>/port_textures/textures.sstc (sstc.h), which the GLES renderer reads. The game's own files are
 * only read. Stopping keeps what is done, and the next run goes on from there. Built for the launcher
 * (sstexconv_jni.cpp) and as a program for the PC and adb shell (sstexconv_cli.cpp). */
#ifndef SSTEXCONV_H
#define SSTEXCONV_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SSTEXCONV_IDLE = 0,
    SSTEXCONV_SCANNING,
    SSTEXCONV_CONVERTING,
    SSTEXCONV_FINISHING,
    SSTEXCONV_DONE,
    SSTEXCONV_FAILED,
    SSTEXCONV_CANCELLED,
};

typedef struct {
    int state;
    int64_t bytes_done, bytes_total;    /* of the archives' entries */
    int64_t levels;                     /* looked at in this run */
    int64_t needed;                     /* failed for lack of storage: the bytes it needs; else 0 */
    char message[512];                  /* why it failed, English */
} sstexconv_progress;

typedef struct {
    int64_t archives, bytes;            /* the game's .ark files */
    int64_t needed;                     /* storage a conversion still needs, about */
    int64_t converted_levels, converted_bytes;    /* an existing conversion: its levels, its file's size */
    int complete;                       /* 1: every archive is converted; 0: none, or stopped half way */
    int stale;                          /* the conversion is of other archives than these */
} sstexconv_status;

/* `index` and `fd` are the launcher's index of a stored ZIP and the ZIP's descriptor when the game is played from
   it, NULL and -1 for a plain folder; `output` is the folder that gets port_textures. */
int sstexconv_scan(const char *game, const char *output, const char *index, int fd, sstexconv_status *out);
/* 0 done, 1 stopped by sstexconv_cancel, -1 failed (the reason is in the progress message). */
int sstexconv_convert(const char *game, const char *output, const char *index, int fd, int threads);
int sstexconv_remove(const char *output);
void sstexconv_cancel(void);
void sstexconv_get_progress(sstexconv_progress *out);

#ifdef __cplusplus
}
#endif

#endif
