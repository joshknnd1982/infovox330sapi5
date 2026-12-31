/* SPDX-License-Identifier: MIT
 * sd_engine.h: what an engine's adapter gives the shared Speech Dispatcher
 * module in sd_engine.c. One module program is sd_engine.c, one adapter.c and
 * the engine's own library. */
#ifndef SD_ENGINE_H
#define SD_ENGINE_H

typedef struct {
    const char *name;      /* without tabs or line ends */
    const char *lang;      /* "en-US" */
    const char *variant;   /* or "none" */
    char kind;             /* 'm' man, 'f' woman, 'c' child */
} SdmVoice;

typedef struct {
    int voice;             /* index in sdm_voices() */
    int rate, pitch;       /* 0..100, 50 is the engine's own default */
    int volume;            /* 0..100 */
    int range;             /* pitch range (inflection), 0..100, 50 as above */
} SdmParams;

/* One of the engine's own settings, which Speech Dispatcher has no name for.
 * People set them with "NAME-settings"; a change is heard in the next message. */
#define SDM_OWN (-1000000)               /* "each voice has its own" */
typedef struct {
    const char *name;                    /* "HeadSize" */
    const char *about;                   /* a few words for people */
    int min, max, def;                   /* def may be SDM_OWN */
    const char *const *words;            /* words for min, min + 1 ...; or NULL */
    char *file;                          /* not a number but a file's name: char[SDM_FILE] */
    int value;                           /* filled in by sd_engine.c */
} SdmOption;
#define SDM_FILE 1024
extern const char *const sdm_yes_no[];   /* "no", "yes" */
#define SDM_YES_NO(name, about, def) { name, about, 0, 1, def, sdm_yes_no, 0, def }
#define SDM_NUMBER(name, about, min, max, def) { name, about, min, max, def, 0, 0, def }
#define SDM_WORDS(name, about, words, max, def) { name, about, 0, max, def, words, 0, def }
#define SDM_NAMED_FILE(name, about, buffer) { name, about, 0, 0, 0, 0, buffer, 0 }
#define SDM_END { 0, 0, 0, 0, 0, 0, 0, 0 }

enum { SDM_ASCII, SDM_CP1252, SDM_UTF8 };

/* ---- given by adapter.c ---- */
extern const char *const sdm_name;       /* "winspeech" */
extern const int sdm_charset;            /* what sdm_speak's text is in */
extern const int sdm_max_chunk;          /* longest text for one sdm_speak call; longer
                                            text is cut at sentences. 0: never cut */
extern const int sdm_gap_ms;             /* silence between two such pieces */
extern const int sdm_cut_at_marks;       /* 1: the engine can't say where in a text it is, so text is
                                            also cut at the marks between sentences */
extern const char *const sdm_names;      /* signs that the engine reads aloud unasked, "*" for example; they
                                            are left out when the punctuation level does not ask for them,
                                            unless a text may hold the engine's own commands */
extern const int sdm_has_range;          /* 0: the engine has no pitch range to set */
extern const int sdm_has_pitch;          /* 0: the engine has one pitch, so a capital letter is never
                                            marked by a higher one, and the word capital is said */
extern SdmOption sdm_options[];          /* ends with SDM_END */
const SdmVoice *sdm_voices(int *count);
int sdm_open(const char *datadir, char *err, int errsize);   /* 0, or -1 with err */
void sdm_configure(void);                /* after sdm_open, and whenever an option changed;
                                            never while sdm_speak runs */
int sdm_rate(void);                      /* samples a second */
/* Speak text (no control characters). The mark ids[i] belongs before byte
 * offs[i]; offsets ascend. Sound and marks go to sdm_out. Returns 0, or
 * negative when the engine failed on this text. */
int sdm_speak(const char *text, const SdmParams *p, const int *offs, const int *ids, int n);
void sdm_abort(void);                    /* from another thread; may do nothing */

/* ---- given by sd_engine.c ---- */
/* Samples (count > 0) or a mark (count = 0). Nonzero: stop speaking. The same
 * shape as the callbacks of the engines' own wrappers. */
int sdm_out(void *user, const short *pcm, int count, int mark);
/* For an engine that can't place marks itself: a whole piece of speech, with
 * each mark at the share of the sound that its place in the text has. */
int sdm_out_spread(const short *pcm, long count, int textlen,
                   const int *offs, const int *ids, int n);
/* The folder of the person's own files for these voices, for example
 * /home/me/.config/speech-voices; and the same for everybody, in /etc. */
const char *sdm_folder(int everybody);
/* A whole file, with a NUL after it (free it); or NULL. */
char *sdm_read_file(const char *path, long *size);
#endif
