/* SPDX-License-Identifier: MIT
 * ivx330.h: speaks with the engine of Infovox 330, through winload.c. */
#ifndef IVX330_H
#define IVX330_H
#include <stdint.h>

#define IVX_RATE 16000                   /* samples a second, always */

typedef struct { int min, max, own; } IvxRange;

typedef struct {
    /* n samples; nonzero: stop speaking */
    int (*sound)(void *user, const short *pcm, int n);
    /* the mark \mrk=number\ belongs before this sample of the text; told
     * before that sample comes */
    void (*mark)(void *user, uint32_t number, long at);
    void *user;
    volatile int *stop;                  /* set by another thread: stop speaking */
} IvxSink;

/* The folder holds infovox_host.dll and the folders Ivx330 and Voices Ivx330. */
int ivx_open(const char *folder, char *err, int size);
/* A voice by its mode GUID, 16 bytes; it stays loaded. -1: no such voice. */
int ivx_voice(const uint8_t *guid);
void ivx_ranges(int voice, IvxRange *speed, IvxRange *pitch);
/* UTF-16 with the engine's own tags, and a NUL that n does not count. Values
 * below 0 are left alone. 0, or -1 when the engine failed. */
int ivx_speak(int voice, const uint16_t *text, int n, int speed, int pitch, int volume, int realtime, const IvxSink *sink);
const char *ivx_error(void);
#endif
