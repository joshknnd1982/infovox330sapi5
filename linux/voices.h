/* SPDX-License-Identifier: MIT
 * voices.h: which voices there are: those of the engine, and the person's own. */
#ifndef VOICES_H
#define VOICES_H
#include <stdint.h>

typedef struct { char *from, *to; } VoxWord;     /* a pronunciation, in UTF-8 */

typedef struct {
    char name[200];                      /* what screen readers list */
    char token[128];                     /* "Larry", or the person's own name for the voice */
    char speaker[64];                    /* the engine's voice underneath */
    char language[64];                   /* "American English" */
    char code[24];                       /* "en-US" */
    char kind;                           /* 'm', 'f' or 'c' */
    int own;                             /* 1: the person made it */
    int langid;                          /* the engine's number for the language it speaks */
    uint8_t guid[16];
    int rate, pitch;                     /* words a minute, hertz; -1: the engine's own */
    int volume;                          /* percent, 0 to 200 */
    double rate_reach, pitch_reach;      /* how many times the slider's end is; 0: as far as the engine goes */
    char prefix[256];                    /* engine tags before every text, in UTF-8 */
    VoxWord *words;
    int nwords;
} Vox;

/* The folder with the engine and its voices, or NULL when it is not on this
 * computer. */
const char *vox_folder(void);
extern const char vox_missing[];         /* then this is what to tell the person */

/* The voices to offer. The list is read again when a file changed; an old one
 * stays where it is. *built_in gets the engine's own voices, hidden or not. */
const Vox *vox_list(int *count, const Vox **built_in, int *built_in_count);

/* The files of the person's own voices: 0 their own, 1 everybody's. */
const char *vox_file(int everybody);
char *vox_read(const char *path);        /* a whole file (free it), or NULL */
const char *vox_code(const char *text);  /* "409" or "en-US" as "en-US"; NULL: neither */
#endif
