/* SPDX-License-Identifier: MIT
 * sd_engine.c: a Speech Dispatcher output module for small speech engines.
 *
 * Speech Dispatcher starts the module and talks to it over stdin and stdout.
 * The sound goes to the server ("server" audio), which plays it, so the module
 * needs no sound library. One thread reads the server's commands, one speaks,
 * so a stop is taken at once. Each message ends with exactly one of the events
 * END, STOP and PAUSE.
 *
 *   sd_NAME [config file]             what Speech Dispatcher runs
 *   sd_NAME --wav FILE [-v VOICE] [-r RATE] [-p PITCH] [-i RANGE] [-l VOLUME]
 *           [-o SETTING=VALUE] TEXT
 *   sd_NAME --voices
 *   sd_NAME --settings [--system] [SETTING [VALUE]]
 *   sd_NAME --options                 the settings, one a line, for programs
 *
 * The engine's own settings are read from three files, a later one before an
 * earlier one: the module's configuration file, /etc/speech-voices/NAME.conf
 * and ~/.config/speech-voices/NAME.conf. They are looked at before every
 * message, so a change needs no new start.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "sd_engine.h"

#ifndef SDM_DATADIR
#define SDM_DATADIR ""
#endif

static pthread_mutex_t out_mx = PTHREAD_MUTEX_INITIALIZER;   /* stdout */
static pthread_mutex_t st_mx = PTHREAD_MUTEX_INITIALIZER;    /* what follows */
static pthread_cond_t st_cv = PTHREAD_COND_INITIALIZER;
static int busy, closing;
static volatile int stopping;            /* 1 stop, 2 pause */

enum { M_TEXT, M_CHAR, M_KEY, M_ICON };
enum { P_NONE, P_SOME, P_MOST, P_ALL };  /* punctuation */
enum { C_NONE, C_SPELL, C_ICON };        /* capital letters */
static struct { char *data; int type; SdmParams p; int spell, caps, punct; } job;

static struct {
    int rate, pitch, volume, range;      /* -100..100, as the server gives them */
    char synth_voice[128], lang[32], type[32];
    int spell, caps, punct;
} set = { 0, 0, 100, 0, "", "", "", 0, 0, 0 };

/* the message being spoken */
static char **marks;                     /* names; a mark's id is its index */
static int nmarks, capmarks;
static FILE *wav;                        /* --wav: samples go here instead */

static void *need(void *p)
{
    if (!p) { fprintf(stderr, "sd_%s: out of memory\n", sdm_name); exit(1); }
    return p;
}

static void say(const char *s)
{
    pthread_mutex_lock(&out_mx);
    fputs(s, stdout);
    putchar('\n');
    fflush(stdout);
    pthread_mutex_unlock(&out_mx);
}

/* --------------------------------------------------------------- settings */

const char *const sdm_yes_no[] = { "no", "yes" };

enum { O_ENDPAUSE, O_RANGE, O_CAPITAL };
static SdmOption common[] = {            /* those that every engine has */
    SDM_NUMBER("EndPause", "the silence after each message, in milliseconds; -1 leaves it to the engine", -1, 5000, 40),
    SDM_NUMBER("PitchRange", "how lively the pitch is, for screen readers with no setting for it; it is added to theirs", -100, 100, 0),
    SDM_NUMBER("CapitalPitch", "how much higher a capital letter is, when a program asks for a sign and not for the word capital", 0, 50, 20),
    SDM_END };

static SdmOption *option(int i)          /* the engine's own first; NULL after the last */
{
    int n = 0;
    while (sdm_options[n].name) n++;
    if (i < n) return &sdm_options[i];
    i -= n;
    for (n = 0; common[n].name; n++) {
        if ((n == O_RANGE && !sdm_has_range) || (n == O_CAPITAL && !sdm_has_pitch)) continue;
        if (!i--) return &common[n];
    }
    return NULL;
}

static SdmOption *find_option(const char *name)
{
    int i;
    SdmOption *o;
    for (i = 0; (o = option(i)); i++) if (!strcasecmp(o->name, name)) return o;
    return NULL;
}

const char *sdm_folder(int everybody)
{
    static char own[SDM_FILE];
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (everybody) return "/etc/speech-voices";
    if (x && *x == '/') snprintf(own, sizeof own, "%s/speech-voices", x);
    else snprintf(own, sizeof own, "%s/.config/speech-voices", h ? h : "");
    return own;
}

char *sdm_read_file(const char *path, long *size)
{
    FILE *f = fopen(path, "rb");
    char *b = NULL;
    long n = 0, cap = 0;
    size_t got;
    if (!f) return NULL;
    do {
        if (n + 65536 > cap) b = need(realloc(b, (size_t)(cap = cap * 2 + 65537)));
        got = fread(b + n, 1, 65536, f);
        n += (long)got;
    } while (got);
    fclose(f);
    b[n] = 0;
    if (size) *size = n;
    return b;
}

/* "VALUE" for the option; what is wrong with it goes to err. 0, or -1. */
static int parse_value(const SdmOption *o, const char *text, int *value, char *err, size_t size)
{
    char *end;
    long v;
    int i;
    if (!strcasecmp(text, "default") || (o->def == SDM_OWN && !strcasecmp(text, "own"))) { *value = o->def; return 0; }
    if (o->words) {
        for (i = 0; i <= o->max - o->min; i++) if (!strcasecmp(text, o->words[i])) { *value = o->min + i; return 0; }
        if (o->words == sdm_yes_no) {
            if (!strcasecmp(text, "on") || !strcasecmp(text, "true")) { *value = 1; return 0; }
            if (!strcasecmp(text, "off") || !strcasecmp(text, "false")) { *value = 0; return 0; }
        }
    }
    v = strtol(text, &end, 10);
    if (*text && !*end && v >= o->min && v <= o->max) { *value = (int)v; return 0; }
    if (o->words) {
        size_t n = (size_t)snprintf(err, size, "%s can be", o->name);
        for (i = 0; i <= o->max - o->min && n < size; i++)
            n += (size_t)snprintf(err + n, size - n, "%s %s", i ? (i == o->max - o->min ? " or" : ",") : "", o->words[i]);
    } else
        snprintf(err, size, "%s can be a number from %d to %d", o->name, o->min, o->max);
    return -1;
}

static int split_line(char *l, char **name, char **value)       /* "Name value" or "Name = value" */
{
    char *e;
    while (isspace((unsigned char)*l)) l++;
    if (!*l || *l == '#') return 0;
    *name = l;
    while (*l && !isspace((unsigned char)*l) && *l != '=') l++;
    e = l;
    while (isspace((unsigned char)*l) || *l == '=') l++;
    *e = 0;
    *value = l;
    e = l + strlen(l);
    while (e > l && isspace((unsigned char)e[-1])) *--e = 0;
    if (e - l >= 2 && *l == '"' && e[-1] == '"') { e[-1] = 0; ++*value; }
    return 1;
}

static void set_file(SdmOption *o, const char *v)
{
    const char *h = getenv("HOME");
    if (!strcasecmp(v, "none") || !strcasecmp(v, "default")) v = "";
    if (!strncmp(v, "~/", 2) && h) snprintf(o->file, SDM_FILE, "%s/%s", h, v + 2);
    else snprintf(o->file, SDM_FILE, "%s", v);
}

static const char *module_conf;          /* argv[1] */

static const char *conf_path(int which)
{
    static char path[2][SDM_FILE + 64];
    if (which == 0) return module_conf;
    snprintf(path[which - 1], sizeof path[0], "%s/%s.conf", sdm_folder(which == 1), sdm_name);
    return path[which - 1];
}

static void add_range(SdmParams *p)
{
    p->range += common[O_RANGE].value / 2;
    p->range = p->range < 0 ? 0 : p->range > 100 ? 100 : p->range;
}

/* Reads the settings when a file has changed; 1 when it did. */
static int read_settings(void)
{
    static struct { long long sec, nsec, size, ino; } seen[3];
    static int before;
    int i, changed = !before;
    SdmOption *o;
    before = 1;
    for (i = 0; i < 3; i++) {
        const char *path = conf_path(i);
        struct stat st;
        long long sec = 0, nsec = 0, size = -1, ino = 0;
        if (path && !stat(path, &st)) {
            sec = st.st_mtim.tv_sec; nsec = st.st_mtim.tv_nsec; size = st.st_size; ino = (long long)st.st_ino;
        }
        if (sec != seen[i].sec || nsec != seen[i].nsec || size != seen[i].size || ino != seen[i].ino) changed = 1;
        seen[i].sec = sec; seen[i].nsec = nsec; seen[i].size = size; seen[i].ino = ino;
    }
    if (!changed) return 0;
    for (i = 0; (o = option(i)); i++) { o->value = o->def; if (o->file) *o->file = 0; }
    for (i = 0; i < 3; i++) {
        const char *path = conf_path(i);
        char *b = path ? sdm_read_file(path, NULL) : NULL, *l, *save = NULL, *name, *value, err[512];
        for (l = b ? strtok_r(b, "\n", &save) : NULL; l; l = strtok_r(NULL, "\n", &save)) {
            if (!split_line(l, &name, &value)) continue;
            o = find_option(name);
            if (!o) fprintf(stderr, "sd_%s: %s: there is no setting called %s\n", sdm_name, path, name);
            else if (o->file) set_file(o, value);
            else if (parse_value(o, value, &o->value, err, sizeof err)) fprintf(stderr, "sd_%s: %s: %s\n", sdm_name, path, err);
        }
        free(b);
    }
    return 1;
}

/* ------------------------------------------------------------------ sound */

static void send_audio(const short *pcm, int count)
{
    const unsigned char *b = (const unsigned char *)pcm;
    size_t i, n = (size_t)count * 2;
    const int one = 1;
    pthread_mutex_lock(&out_mx);
    printf("705-bits=16\n705-num_channels=1\n705-sample_rate=%d\n705-num_samples=%d\n"
           "705-big_endian=%d\n705-AUDIO%c", sdm_rate(), count, *(const char *)&one ? 0 : 1, 0);
    for (i = 0; i < n; i++) {
        if (b[i] == '\n' || b[i] == 0x7d) { putchar_unlocked(0x7d); putchar_unlocked(b[i] ^ 0x20); }
        else putchar_unlocked(b[i]);
    }
    fputs("\n705 AUDIO\n", stdout);
    fflush(stdout);
    pthread_mutex_unlock(&out_mx);
}

/* The first blocks of a message are small, so that it is heard at once. */
#define BLOCK 2048
#define FIRST_BLOCK 256
static short block[BLOCK];
static int nblock, limit;

static void flush_block(void)
{
    if (nblock && !stopping) {
        if (wav) fwrite(block, 2, (size_t)nblock, wav);
        else send_audio(block, nblock);
    }
    nblock = 0;
}

static void push(const short *pcm, long n)
{
    while (n > 0 && !stopping) {
        int k = limit - nblock < n ? limit - nblock : (int)n;
        memcpy(block + nblock, pcm, (size_t)k * 2);
        nblock += k; pcm += k; n -= k;
        if (nblock == limit) { flush_block(); if (limit < BLOCK) limit *= 2; }
    }
}

/* Silence before the first sound of a message is not sent: a listener would
 * only wait for it. Silence after a sound is held back until the next sound,
 * so that at the end of the message it can be cut to EndPause. Marks in it
 * keep their places. */
static int heard;                        /* a sound has come */
static int quiet;                        /* louder than this is speech for certain */
static int soft;                         /* and this is the loudest silence; between them is an f, an h, a dying s */
static int whole;                        /* SDM_WHOLE is set: nothing is cut, for the tests */
static struct { short *pcm; long n, cap; } lead;         /* what came before the first loud sound */
static struct { short *pcm; long n, cap; struct { long at; int id; } *marks; int nmarks, capmarks; } held;

static void hold(const short *pcm, long n)       /* pcm NULL: n samples of nothing */
{
    if (held.n + n > held.cap)
        held.pcm = need(realloc(held.pcm, (size_t)(held.cap = (held.n + n) * 2) * 2));
    if (pcm) memcpy(held.pcm + held.n, pcm, (size_t)n * 2);
    else memset(held.pcm + held.n, 0, (size_t)n * 2);
    held.n += n;
}

static void report(int id)
{
    flush_block();
    if (!marks[id]) return;
    if (!wav && !stopping) {
        pthread_mutex_lock(&out_mx);
        printf("700-%s\n700 INDEX MARK\n", marks[id]);
        fflush(stdout);
        pthread_mutex_unlock(&out_mx);
    }
    free(marks[id]);                     /* each is reported once */
    marks[id] = NULL;
}

static void let_go(long keep)            /* the held silence, at most keep samples of it; -1: all */
{
    long at = 0, n = keep >= 0 && keep < held.n ? keep : held.n;
    int i;
    for (i = 0; i < held.nmarks; i++) {
        long to = held.marks[i].at < n ? held.marks[i].at : n;
        if (to > at) { push(held.pcm + at, to - at); at = to; }
        report(held.marks[i].id);
    }
    if (n > at) push(held.pcm + at, n - at);
    held.n = 0;
    held.nmarks = 0;
}

static int loud(short x) { return x > quiet || x < -quiet; }

/* Whether the samples move at all. The level they rest at says nothing: with
 * Prose 2000 it can be 240, as on the board. */
static int still(const short *p, long n)
{
    int low = 32767, high = -32768;
    for (; n > 0; n--, p++) { if (*p < low) low = *p; if (*p > high) high = *p; }
    return high - low <= 2 * soft;
}

/* How many of the n samples at p belong to the soft edge of a sound: the way
 * into it (dir -1, the sound follows p[n - 1]) or out of it (dir 1, it was
 * before p[0]). It ends where nothing is heard for gap milliseconds. */
static long soft_edge(const short *p, long n, int dir, int gap)
{
    long w = sdm_rate() / 200, most = sdm_rate() * 2L / 5, i = 0, k, found = 0;
    if (n > most) { if (dir < 0) p += n - most; n = most; }
    while (i < n && i - found <= (long)gap * sdm_rate() / 1000) {
        long end = i + w < n ? i + w : n;
        if (!still(dir < 0 ? p + n - end : p + i, end - i)) {
            int rest = dir < 0 ? p[n - end] : p[end - 1];        /* the sample farthest from the sound */
            for (k = i; k < end; k++) {
                int x = (dir < 0 ? p[n - 1 - k] : p[k]) - rest;
                if (x > soft || x < -soft) found = k + 1;
            }
        }
        i = end;
    }
    return found;
}

static void keep_lead(const short *pcm, long n)
{
    long most = sdm_rate();              /* no more than the last second */
    if (n > most) { pcm += n - most; n = most; }
    if (lead.n + n > most) {
        long drop = lead.n + n - most;
        memmove(lead.pcm, lead.pcm + drop, (size_t)(lead.n - drop) * 2);
        lead.n -= drop;
    }
    if (lead.n + n > lead.cap) lead.pcm = need(realloc(lead.pcm, (size_t)(lead.cap = (lead.n + n) * 2) * 2));
    memcpy(lead.pcm + lead.n, pcm, (size_t)n * 2);
    lead.n += n;
}

int sdm_out(void *user, const short *pcm, int count, int mark)
{
    (void)user;
    if (stopping) return 1;
    if (count > 0) {
        int a = 0, b = count;
        if (whole) { heard = 1; push(pcm, count); return stopping != 0; }
        if (!heard) {
            long in, least = sdm_rate() / 250;                    /* 4 ms of the way in */
            while (a < count && !loud(pcm[a])) a++;
            if (a) keep_lead(pcm, a);
            if (a == count) return 0;
            in = soft_edge(lead.pcm, lead.n, -1, 15);
            if (in < least) in = least < lead.n ? least : lead.n;
            if (in) push(lead.pcm + lead.n - in, in);
            heard = 1;
        }
        while (b > a && !loud(pcm[b - 1])) b--;
        if (b > a) { let_go(-1); push(pcm + a, b - a); }
        if (count > b) hold(pcm + b, count - b);
    } else if (mark >= 0 && mark < nmarks && marks[mark]) {
        if (marks[mark][0] == '\1') {    /* <break time="..."/> */
            long ms = atol(marks[mark] + 1);
            free(marks[mark]);
            marks[mark] = NULL;
            if (heard) hold(NULL, ms * sdm_rate() / 1000);
        } else if (held.n) {
            if (held.nmarks == held.capmarks)
                held.marks = need(realloc(held.marks, (size_t)(held.capmarks = held.capmarks * 2 + 16) * sizeof *held.marks));
            held.marks[held.nmarks].at = held.n;
            held.marks[held.nmarks++].id = mark;
        } else
            report(mark);
    }
    return stopping != 0;
}

int sdm_out_spread(const short *pcm, long count, int textlen,
                   const int *offs, const int *ids, int n)
{
    long done = 0;
    int i;
    for (i = 0; i < n; i++) {
        long at = textlen > 0 ? (long)((double)count * offs[i] / textlen) : 0;
        if (at > count) at = count;
        if (at > done && sdm_out(NULL, pcm + done, (int)(at - done), -1)) return 1;
        if (at > done) done = at;
        if (sdm_out(NULL, NULL, 0, ids[i])) return 1;
    }
    return count > done ? sdm_out(NULL, pcm + done, (int)(count - done), -1) : stopping != 0;
}

/* ------------------------------------------------------------------- text */

typedef struct { char *s; int len, cap; int *offs, *ids; int n, capn, punct, caps, text; } Text;

/* whether a text may hold the engine's own commands: the setting EmbeddedCommands or EmbeddedTags */
static int own_commands(void)
{
    int i;
    for (i = 0; sdm_options[i].name; i++)
        if (!strncmp(sdm_options[i].name, "Embedded", 8)) return sdm_options[i].value;
    return 0;
}

static void put(Text *t, const char *s, int n)
{
    if (t->len + n + 1 > t->cap) {
        t->cap = (t->len + n + 1) * 2 + 64;
        t->s = need(realloc(t->s, (size_t)t->cap));
    }
    memcpy(t->s + t->len, s, (size_t)n);
    t->len += n;
    t->s[t->len] = 0;
}

static void put_mark(Text *t, const char *name, int n)
{
    if (nmarks == capmarks) {
        capmarks = capmarks * 2 + 16;
        marks = need(realloc(marks, (size_t)capmarks * sizeof *marks));
    }
    marks[nmarks] = need(strndup(name, (size_t)n));
    if (t->n == t->capn) {
        t->capn = t->capn * 2 + 16;
        t->offs = need(realloc(t->offs, (size_t)t->capn * sizeof(int)));
        t->ids = need(realloc(t->ids, (size_t)t->capn * sizeof(int)));
    }
    t->offs[t->n] = t->len;
    t->ids[t->n++] = nmarks++;
}

/* U+00C0..U+00FF without their accents */
static const char *const plain[64] = {
    "A","A","A","A","A","A","AE","C","E","E","E","E","I","I","I","I",
    "D","N","O","O","O","O","O"," times ","O","U","U","U","U","Y","Th","ss",
    "a","a","a","a","a","a","ae","c","e","e","e","e","i","i","i","i",
    "d","n","o","o","o","o","o"," divided by ","o","u","u","u","u","y","th","y" };
/* U+0100..U+017F */
static const char latin_a[129] =
    "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOo"
    "RrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";

static void put_char(Text *t, unsigned c, const char *raw, int rawlen)
{
    char b;
    if (c < 0x20 || c == 0x7f || (c >= 0x80 && c < 0xa0) || c == 0xa0 || c == 0xfeff
        || (c >= 0x2000 && c <= 0x200f) || c == 0x2028 || c == 0x2029 || c == 0x202f) {
        if (c != 0xfeff && !(c >= 0x200b && c <= 0x200f)) put(t, " ", 1);
        return;
    }
    if (c < 0x80) { b = (char)c; put(t, &b, 1); return; }
    switch (c) {                         /* what every engine reads better plain */
    case 0x2018: case 0x2019: case 0x201b: case 0x2032: put(t, "'", 1); return;
    case 0x201c: case 0x201d: case 0x201e: case 0x2033: put(t, "\"", 1); return;
    case 0x2010: case 0x2011: case 0x2212: put(t, "-", 1); return;
    case 0x2012: case 0x2013: case 0x2014: case 0x2015: put(t, " - ", 3); return;
    case 0x2026: put(t, "...", 3); return;
    }
    if (sdm_charset == SDM_UTF8) { put(t, raw, rawlen); return; }
    if (c == 0x20ac) { put(t, " euros ", 7); return; }
    if (sdm_charset == SDM_CP1252 && c < 0x100) { b = (char)c; put(t, &b, 1); return; }
    switch (c) {
    case 0xa3: put(t, " pounds ", 8); return;
    case 0xa9: put(t, " copyright ", 11); return;
    case 0xae: put(t, " registered ", 12); return;
    case 0xb0: put(t, " degrees ", 9); return;
    case 0xb1: put(t, " plus or minus ", 15); return;
    case 0x152: put(t, "OE", 2); return;
    case 0x153: put(t, "oe", 2); return;
    }
    if (c >= 0xc0 && c < 0x100) { put(t, plain[c - 0xc0], (int)strlen(plain[c - 0xc0])); return; }
    if (c >= 0x100 && c - 0x100 < strlen(latin_a)) { put(t, &latin_a[c - 0x100], 1); return; }
    put(t, " ", 1);
}

/* One UTF-8 character; a bad byte counts as one Latin-1 character. */
static int utf8(const char *s, unsigned *c)
{
    const unsigned char *u = (const unsigned char *)s;
    int n = u[0] < 0x80 ? 1 : (u[0] & 0xe0) == 0xc0 ? 2 : (u[0] & 0xf0) == 0xe0 ? 3
          : (u[0] & 0xf8) == 0xf0 ? 4 : 0, i;
    if (n == 1) { *c = u[0]; return 1; }
    if (!n) { *c = u[0]; return 1; }
    *c = u[0] & (0xffu >> (n + 1));
    for (i = 1; i < n; i++) {
        if ((u[i] & 0xc0) != 0x80) { *c = u[0]; return 1; }
        *c = *c << 6 | (u[i] & 0x3f);
    }
    return n;
}

/* names of single characters an engine would pass over in silence */
static const char *char_name(const char *s)
{
    static const char *const names[] = {
        " ", "space", "\t", "tab", "\n", "new line", "!", "exclamation mark", "\"", "quote",
        "#", "number sign", "$", "dollar", "%", "percent", "&", "and", "'", "apostrophe",
        "(", "left paren", ")", "right paren", "*", "star", "+", "plus", ",", "comma",
        "-", "dash", ".", "dot", "/", "slash", ":", "colon", ";", "semicolon", "<", "less than",
        "=", "equals", ">", "greater than", "?", "question mark", "@", "at", "[", "left bracket",
        "\\", "backslash", "]", "right bracket", "^", "caret", "_", "underscore", "`", "grave",
        "{", "left brace", "|", "vertical bar", "}", "right brace", "~", "tilde", NULL };
    int i;
    for (i = 0; names[i]; i += 2) if (!strcmp(names[i], s)) return names[i + 1];
    return NULL;
}

static int is_named(int c, int level)    /* is this sign read out at this punctuation level? */
{
    if (level >= P_SOME && strchr("#$%&*+/<=>@\\^_|~{}[]", c)) return 1;
    if (level >= P_MOST && strchr("()\"-:;`", c)) return 1;
    return level >= P_ALL && strchr(".,!?'", c);
}

static void put_utf8(Text *t, const char *s, int len, int spell)
{
    int i = 0;
    while (i < len) {
        unsigned c;
        int n = utf8(s + i, &c);
        char one[2];
        if (n == 1 && c < 0x80 && ispunct((int)c) && is_named((int)c, t->punct)) {
            const char *name;
            one[0] = (char)c; one[1] = 0;
            name = char_name(one);
            put(t, " ", 1);
            put(t, name, (int)strlen(name));
            /* a sign that ends a phrase still ends it */
            if (strchr(".,;:!?", (int)c) && (i + 1 >= len || isspace((unsigned char)s[i + 1]))) put(t, one, 1);
            put(t, " ", 1);
        } else if (n == 1 && c < 0x80 && ispunct((int)c) && t->text && strchr(sdm_names, (int)c) && !own_commands()) {
            put(t, " ", 1);              /* the engine would name it, and nobody asked */
        } else if (n == 1 && (unsigned char)s[i] >= 0x80) {   /* not UTF-8 */
            one[0] = (char)(0xc0 | (c >> 6)); one[1] = (char)(0x80 | (c & 0x3f));
            put_char(t, c, one, 2);
        } else {
            if (t->caps == C_SPELL && c < 0x80 && isupper((int)c) && (spell || !i || !isalpha((unsigned char)s[i - 1])))
                put(t, " capital ", 9);
            put_char(t, c, s + i, n);
        }
        if (spell) put(t, " ", 1);
        i += n;
    }
}

static int entity(const char *s, unsigned *c)
{
    static const struct { const char *n; unsigned c; } e[] = {
        { "&lt;", '<' }, { "&gt;", '>' }, { "&amp;", '&' }, { "&quot;", '"' }, { "&apos;", '\'' } };
    size_t i;
    for (i = 0; i < sizeof e / sizeof *e; i++)
        if (!strncmp(s, e[i].n, strlen(e[i].n))) { *c = e[i].c; return (int)strlen(e[i].n); }
    if (s[1] == '#') {
        char *end;
        unsigned long v = s[2] == 'x' || s[2] == 'X' ? strtoul(s + 3, &end, 16) : strtoul(s + 2, &end, 10);
        if (*end == ';' && v > 0 && v < 0x110000) { *c = (unsigned)v; return (int)(end - s) + 1; }
    }
    return 0;
}

static void put_code(Text *t, unsigned c, int spell)
{
    char b[4];
    int n;
    if (c < 0x80) { b[0] = (char)c; n = 1; }
    else if (c < 0x800) { b[0] = (char)(0xc0 | c >> 6); b[1] = (char)(0x80 | (c & 63)); n = 2; }
    else if (c < 0x10000) { b[0] = (char)(0xe0 | c >> 12); b[1] = (char)(0x80 | (c >> 6 & 63));
                            b[2] = (char)(0x80 | (c & 63)); n = 3; }
    else { b[0] = (char)(0xf0 | c >> 18); b[1] = (char)(0x80 | (c >> 12 & 63));
           b[2] = (char)(0x80 | (c >> 6 & 63)); b[3] = (char)(0x80 | (c & 63)); n = 4; }
    put_utf8(t, b, n, spell);
}

static void put_ssml(Text *t, const char *s, int spell)
{
    while (*s) {
        if (*s == '<') {
            const char *end;
            if (!strncmp(s, "<!--", 4)) { end = strstr(s, "-->"); s = end ? end + 3 : s + strlen(s); continue; }
            end = strchr(s, '>');
            if (!end) return;
            if (!strncmp(s, "<mark", 5)) {
                const char *a = strstr(s, "name=");
                if (a && a < end && (a[5] == '"' || a[5] == '\'')) {
                    const char *q = strchr(a + 6, a[5]);
                    if (q && q < end) put_mark(t, a + 6, (int)(q - a - 6));
                }
            } else if (!strncmp(s, "<break", 6) && strstr(s, "time=") && strstr(s, "time=") < end) {
                const char *a = strstr(s, "time=") + 6;
                char *unit, ms[24];
                double v = strtod(a, &unit);
                if (*unit == 's') v *= 1000;
                snprintf(ms, sizeof ms, "\1%d", v < 0 ? 0 : v > 60000 ? 60000 : (int)v);
                put(t, " ", 1);
                put_mark(t, ms, (int)strlen(ms));
            } else if (!strncmp(s, "<p", 2) || !strncmp(s, "</p", 3) || !strncmp(s, "<break", 6)
                       || !strncmp(s, "</s>", 4))
                put(t, " ", 1);
            s = end + 1;
        } else if (*s == '&') {
            unsigned c;
            int n = entity(s, &c);
            if (n) { put_code(t, c, spell); s += n; }
            else { put(t, "&", 1); s++; }
        } else {
            int n = (int)strcspn(s, "<&");
            put_utf8(t, s, n, spell);
            s += n;
        }
    }
}

static void put_one(Text *t, const char *s, int caps)     /* one character */
{
    const char *n = char_name(s);
    if (n) { put(t, n, (int)strlen(n)); return; }
    if (s[0] && !s[1] && isalpha((unsigned char)s[0])) {
        char u = (char)toupper((unsigned char)s[0]);
        if (caps == C_SPELL && isupper((unsigned char)s[0])) put(t, "capital ", 8);
        put(t, &u, 1);                   /* "a" alone would be the word */
        return;
    }
    put_utf8(t, s, (int)strlen(s), 0);
}

static void make_text(Text *t, char *data, int type, int spell, int caps)
{
    const char *s = data;
    unsigned c;
    char *u;
    if (type == M_CHAR) { put_one(t, !strcmp(data, "space") ? " " : data, caps); return; }
    if (type == M_KEY || type == M_ICON) {
        if (data[0] && !data[utf8(data, &c)]) { put_one(t, data, caps); return; }
        for (u = data; *u; u++) if (*u == '_' || (type == M_ICON && *u == '-')) *u = ' ';
        put_utf8(t, data, (int)strlen(data), 0);
        return;
    }
    while (isspace((unsigned char)*s)) s++;
    if (!strncmp(s, "<speak", 6) || !strncmp(s, "<?xml", 5)) {
        put_ssml(t, s, spell);
        for (u = t->s; u && isspace((unsigned char)*u); u++) ;
        if (u && *u && !u[utf8(u, &c)] && !isalnum((unsigned char)*u) && t->n == 0) {
            const char *n = char_name(u);          /* a lone sign, as a screen reader sends it */
            if (n) { t->len = 0; put(t, n, (int)strlen(n)); }
        }
    } else
        put_utf8(t, data, (int)strlen(data), spell);
}

/* The end of the piece of text that starts at a. */
static int piece(const char *s, int a, int len, int max)
{
    int i, comma = 0, blank = 0;
    if (!max) return len;
    for (i = a; i < len; i++) {
        if (strchr(".!?", s[i]) && (i + 1 == len || s[i + 1] == ' ' || s[i + 1] == '"' || s[i + 1] == ')')) {
            int j = i + 1;
            /* "Dr. Smith", "J. Smith": a full stop, but no end */
            int short_word = s[i] == '.' && ((i - a >= 1 && isupper((unsigned char)s[i - 1])
                             && (i - a == 1 || s[i - 2] == ' ' || s[i - 2] == '.'))
                             || (i - a >= 2 && (!strncasecmp(s + i - 2, "dr", 2) || !strncasecmp(s + i - 2, "mr", 2)
                                 || !strncasecmp(s + i - 2, "ms", 2) || !strncasecmp(s + i - 2, "st", 2))
                                 && (i - a == 2 || s[i - 3] == ' ')
                                 && isupper((unsigned char)s[i - 2])));
            while (j < len && (s[j] == '"' || s[j] == ')' || s[j] == ' ' || s[j] == '.' || s[j] == '!' || s[j] == '?')) j++;
            if (!short_word) return j;
        }
        if (s[i] == ',' || s[i] == ';' || s[i] == ':') comma = i + 1;
        if (s[i] == ' ') blank = i + 1;
        if (i - a + 1 >= max) return comma > a + max / 3 ? comma : blank > a ? blank : i + 1;
    }
    return len;
}

static int words_in(const char *s, int a, int b)   /* is there anything to say in it? */
{
    for (; a < b; a++) if (isalnum((unsigned char)s[a]) || (unsigned char)s[a] >= 0x80) return 1;
    return 0;
}

static void speak(char *data, int type, const SdmParams *p, int spell, int caps, int punct)
{
    Text t = { 0 };
    int a = 0, m = 0, i;
    nmarks = 0;
    nblock = 0;
    limit = FIRST_BLOCK;
    heard = 0;
    lead.n = 0;
    held.n = 0;
    held.nmarks = 0;
    quiet = 300 * p->volume / 100;
    if (quiet < 8) quiet = 8;
    soft = 24 * p->volume / 100;
    if (soft < 2) soft = 2;
    whole = getenv("SDM_WHOLE") != NULL;
    if (type == M_TEXT) { t.text = 1; t.punct = spell ? P_ALL : punct; t.caps = caps; }
    put(&t, "", 0);
    make_text(&t, data, type, spell, caps);
    while (a < t.len && !stopping) {
        int b = piece(t.s, a, t.len, sdm_max_chunk), first = m, last;
        char keep;
        for (i = m; sdm_cut_at_marks && i < t.n && t.offs[i] < b; i++) {
            int e = t.offs[i];
            if (marks[t.ids[i]] && marks[t.ids[i]][0] == '\1' && e > a) { b = e; break; }     /* a break */
            while (e > a && strchr(" \"')", t.s[e - 1])) e--;
            if (e > a && strchr(".!?:;", t.s[e - 1])) { b = t.offs[i]; break; }
        }
        keep = t.s[b];
        while (m < t.n && (t.offs[m] < b || b == t.len)) t.offs[m++] -= a;
        t.s[b] = 0;
        if (words_in(t.s, a, b)) {
            if (heard && sdm_gap_ms > 0) hold(NULL, (long)sdm_gap_ms * sdm_rate() / 1000);
            /* Marks before the first word need no engine to place them. Nor do those
             * after the last one, and without them an engine that would have to make
             * the whole piece first, to know where they are, can start at once. */
            for (; first < m && !words_in(t.s, a, a + t.offs[first]); first++) sdm_out(NULL, NULL, 0, t.ids[first]);
            for (last = m; sdm_cut_at_marks && last > first && !words_in(t.s, a + t.offs[last - 1], b); ) last--;
            sdm_speak(t.s + a, p, t.offs + first, t.ids + first, last - first);
        }
        /* marks the engine did not reach (nothing after them, or it failed) */
        for (i = first; i < m && !stopping; i++) sdm_out(NULL, NULL, 0, t.ids[i]);
        t.s[b] = keep;
        a = b;
    }
    for (i = 0; i < t.n && !stopping; i++) sdm_out(NULL, NULL, 0, t.ids[i]);
    if (!stopping && !heard) {           /* a message with nothing loud in it, but perhaps something soft */
        int w = sdm_rate() / 200;
        for (i = 0; i + w <= lead.n && still(lead.pcm + i, w); i += w) ;
        if (i + w <= lead.n) { heard = 1; push(lead.pcm + i, lead.n - i); }
    }
    if (whole) let_go(-1);
    else if (!stopping && heard && common[O_ENDPAUSE].value >= 0) {
        /* a last t comes after a moment of silence */
        long end = soft_edge(held.pcm, held.n, 1, 150) + (long)common[O_ENDPAUSE].value * sdm_rate() / 1000;
        if (held.n < end) hold(NULL, end - held.n);
        let_go(end);
    } else if (!stopping) let_go(-1);
    flush_block();
    for (i = 0; i < nmarks; i++) { free(marks[i]); marks[i] = NULL; }
    free(t.s); free(t.offs); free(t.ids);
}

/* ------------------------------------------------------------------ voices */

static int same_language(const char *want, const char *have, int exact)
{
    size_t n = strcspn(want, "-_"), h = strcspn(have, "-_");
    if (exact) return !strcasecmp(want, have);
    return n == h && !strncasecmp(want, have, n);
}

static int pick_voice(void)
{
    int n, i, exact, want = 1, seen;
    const SdmVoice *v = sdm_voices(&n);
    char kind = 'm';
    if (set.synth_voice[0])
        for (i = 0; i < n; i++) if (!strcasecmp(v[i].name, set.synth_voice)) return i;
    if (!strncasecmp(set.type, "female", 6)) kind = 'f';
    if (!strncasecmp(set.type, "child", 5)) kind = 'c';
    if (set.type[0] && isdigit((unsigned char)set.type[strlen(set.type) - 1]))
        want = set.type[strlen(set.type) - 1] - '0';
    for (exact = 1; exact >= 0; exact--) {
        int first = -1, of_kind = -1;
        for (seen = 0, i = 0; i < n; i++) {
            if (set.lang[0] && !same_language(set.lang, v[i].lang, exact)) continue;
            if (first < 0) first = i;
            if (v[i].kind != kind) continue;
            if (of_kind < 0) of_kind = i;
            if (++seen == want) return i;
        }
        if (of_kind >= 0) return of_kind;
        if (first >= 0) return first;
    }
    return 0;
}

static void list_voices(char *args)
{
    int n, i, one = 0;
    const SdmVoice *v = sdm_voices(&n);
    char *save = NULL, *lang = strtok_r(args, " \n", &save), *variant = strtok_r(NULL, " \n", &save);
    pthread_mutex_lock(&out_mx);
    for (i = 0; i < n; i++) {
        if (lang && !same_language(lang, v[i].lang, strchr(lang, '-') != NULL)) continue;
        if (variant && strcasecmp(variant, v[i].variant)) continue;
        printf("200-%s\t%s\t%s\n", v[i].name, v[i].lang, v[i].variant);
        one = 1;
    }
    puts(one ? "200 OK VOICE LIST SENT" : "304 CANT LIST VOICES");
    fflush(stdout);
    pthread_mutex_unlock(&out_mx);
}

/* ---------------------------------------------------------------- protocol */

static char *line;
static size_t linecap;

static int read_line(void)
{
    ssize_t n = getline(&line, &linecap, stdin);
    if (n < 0) return 0;
    if (n && line[n - 1] == '\n') line[n - 1] = 0;
    return 1;
}

static void *speaker(void *unused)
{
    (void)unused;
    pthread_mutex_lock(&st_mx);
    for (;;) {
        while (!busy && !closing) pthread_cond_wait(&st_cv, &st_mx);
        if (closing) break;
        pthread_mutex_unlock(&st_mx);
        say("701 BEGIN");
        if (read_settings()) sdm_configure();
        add_range(&job.p);
        if (job.caps == C_ICON && !sdm_has_pitch && job.type != M_TEXT) job.caps = C_SPELL;
        if (job.type != M_TEXT && job.caps == C_ICON && isupper((unsigned char)job.data[0]) && !job.data[1]) {
            job.p.pitch += common[O_CAPITAL].value;
            if (job.p.pitch > 100) job.p.pitch = 100;
        }
        speak(job.data, job.type, &job.p, job.spell, job.caps, job.punct);
        free(job.data);
        job.data = NULL;
        pthread_mutex_lock(&st_mx);
        say(stopping == 2 ? "704 PAUSE" : stopping ? "703 STOP" : "702 END");
        busy = 0;
        pthread_cond_broadcast(&st_cv);
    }
    pthread_mutex_unlock(&st_mx);
    return NULL;
}

static int percent(int v) { v = (v + 100) / 2; return v < 0 ? 0 : v > 100 ? 100 : v; }

static int cmd_speak(int type)
{
    char *text = need(calloc(1, 1));
    size_t len = 0;
    say("202 OK RECEIVING MESSAGE");
    for (;;) {
        const char *l;
        size_t n;
        if (!read_line()) { free(text); return 0; }
        if (!strcmp(line, ".")) break;
        l = line[0] == '.' ? line + 1 : line;
        n = strlen(l);
        text = need(realloc(text, len + n + 2));
        if (len) text[len++] = '\n';
        memcpy(text + len, l, n + 1);
        len += n;
    }
    if (!len) { free(text); say("301 ERROR CANT SPEAK"); return 1; }
    pthread_mutex_lock(&st_mx);
    while (busy) pthread_cond_wait(&st_cv, &st_mx);
    job.data = text;
    job.type = type;
    job.p.voice = pick_voice();
    job.p.rate = percent(set.rate);
    job.p.pitch = percent(set.pitch);
    job.p.volume = percent(set.volume);
    job.p.range = percent(set.range);
    job.spell = set.spell;
    job.caps = set.caps;
    job.punct = set.punct;
    stopping = 0;
    say("200 OK SPEAKING");
    busy = 1;
    pthread_cond_broadcast(&st_cv);
    pthread_mutex_unlock(&st_mx);
    return 1;
}

static void cmd_stop(int how)
{
    pthread_mutex_lock(&st_mx);
    if (busy && !stopping) { stopping = how; sdm_abort(); }
    pthread_mutex_unlock(&st_mx);
}

static int set_var(const char *var, const char *val)
{
    int none = !strcmp(val, "NULL") || !strcmp(val, "none");
    if (!strcmp(var, "rate")) set.rate = atoi(val);
    else if (!strcmp(var, "pitch")) set.pitch = atoi(val);
    else if (!strcmp(var, "volume")) set.volume = atoi(val);
    else if (!strcmp(var, "voice")) snprintf(set.type, sizeof set.type, "%s", none ? "" : val);
    else if (!strcmp(var, "language")) snprintf(set.lang, sizeof set.lang, "%s", none ? "" : val);
    else if (!strcmp(var, "synthesis_voice")) snprintf(set.synth_voice, sizeof set.synth_voice, "%s", none ? "" : val);
    else if (!strcmp(var, "spelling_mode")) set.spell = !strcmp(val, "on");
    else if (!strcmp(var, "cap_let_recogn")) set.caps = !strcmp(val, "spell") ? C_SPELL : !strcmp(val, "icon") ? C_ICON : C_NONE;
    else if (!strcmp(var, "pitch_range")) set.range = atoi(val);
    else if (!strcmp(var, "punctuation_mode"))
        set.punct = !strcmp(val, "some") ? P_SOME : !strcmp(val, "most") ? P_MOST : !strcmp(val, "all") ? P_ALL : P_NONE;
    else return -1;
    return 0;
}

static int set_audio(const char *var, const char *val)
{
    return strcmp(var, "audio_output_method") || strcmp(val, "server") ? -1 : 0;
}

static int set_nothing(const char *var, const char *val) { (void)var; (void)val; return 0; }

static int cmd_params(const char *hello, const char *ok, int (*f)(const char *, const char *))
{
    const char *err = NULL;
    say(hello);
    for (;;) {
        char *eq;
        if (!read_line()) return 0;
        if (!strcmp(line, ".")) break;
        eq = strchr(line, '=');
        if (!eq) { err = "302 ERROR BAD SYNTAX"; continue; }
        *eq = 0;
        if (f(line, eq + 1)) err = "303 ERROR INVALID PARAMETER OR VALUE";
    }
    say(err ? err : ok);
    return 1;
}

static int serve(void)
{
    pthread_t th;
    char err[256] = "the engine did not start";
    if (!read_line() || strcmp(line, "INIT")) { fputs("The server did not start with INIT\n", stderr); return 1; }
    if (sdm_open(getenv("SDM_DATADIR") ? getenv("SDM_DATADIR") : SDM_DATADIR, err, sizeof err)) {
        printf("399-%s\n399 ERR CANT INIT MODULE\n", err);
        fflush(stdout);
        return 1;
    }
    read_settings();
    sdm_configure();
    printf("299-%s is ready.\n299 OK LOADED SUCCESSFULLY\n", sdm_name);
    fflush(stdout);
    if (pthread_create(&th, NULL, speaker, NULL)) return 1;
    while (read_line()) {
        int ok = 1;
        if (!strcmp(line, "SPEAK")) ok = cmd_speak(M_TEXT);
        else if (!strcmp(line, "CHAR")) ok = cmd_speak(M_CHAR);
        else if (!strcmp(line, "KEY")) ok = cmd_speak(M_KEY);
        else if (!strcmp(line, "SOUND_ICON")) ok = cmd_speak(M_ICON);
        else if (!strcmp(line, "STOP")) cmd_stop(1);
        else if (!strcmp(line, "PAUSE")) cmd_stop(2);
        else if (!strncmp(line, "LIST VOICES", 11)) list_voices(line + 11);
        else if (!strcmp(line, "SET")) ok = cmd_params("203 OK RECEIVING SETTINGS", "203 OK SETTINGS RECEIVED", set_var);
        else if (!strcmp(line, "AUDIO")) ok = cmd_params("207 OK RECEIVING AUDIO SETTINGS", "203 OK AUDIO INITIALIZED", set_audio);
        else if (!strcmp(line, "LOGLEVEL")) ok = cmd_params("207 OK RECEIVING LOGLEVEL SETTINGS", "203 OK LOGLEVEL SET", set_nothing);
        else if (!strncmp(line, "DEBUG", 5)) say(strstr(line, "OFF") ? "200 OK DEBUGGING OFF" : "200 OK DEBUGGING ON");
        else if (!strcmp(line, "QUIT")) {
            cmd_stop(1);
            pthread_mutex_lock(&st_mx);
            while (busy) pthread_cond_wait(&st_cv, &st_mx);
            closing = 1;
            pthread_cond_broadcast(&st_cv);
            pthread_mutex_unlock(&st_mx);
            pthread_join(th, NULL);
            say("210 OK QUIT");
            return 0;
        } else say("300 ERR UNKNOWN COMMAND");
        if (!ok) break;
    }
    return 0;                            /* the server is gone */
}

/* ------------------------------------------------------------ command line */

static void le(FILE *f, unsigned long v, int n) { while (n--) { fputc((int)(v & 255), f); v >>= 8; } }

static int to_wav(int argc, char **argv)
{
    char err[256] = "the engine did not start";
    SdmParams p = { 0, 50, 50, 100, 50 };
    long bytes;
    int i = 3, k;
    size_t len;
    char *text;
    read_settings();
    for (; i + 1 < argc && argv[i][0] == '-' && argv[i][1] && !argv[i][2]; i += 2) {
        if (argv[i][1] == 'v') {
            snprintf(set.synth_voice, sizeof set.synth_voice, "%s", argv[i + 1]);
            p.voice = pick_voice();
        } else if (argv[i][1] == 'r') p.rate = percent(atoi(argv[i + 1]));
        else if (argv[i][1] == 'p') p.pitch = percent(atoi(argv[i + 1]));
        else if (argv[i][1] == 'i') p.range = percent(atoi(argv[i + 1]));
        else if (argv[i][1] == 'l') p.volume = percent(atoi(argv[i + 1]));
        else if (argv[i][1] == 'o') {    /* a setting for this text alone */
            char *l = need(strdup(argv[i + 1])), *name, *value, e[512];
            SdmOption *o = split_line(l, &name, &value) ? find_option(name) : NULL;
            if (!o) { fprintf(stderr, "sd_%s: there is no setting called %s\n", sdm_name, argv[i + 1]); return 2; }
            if (o->file) set_file(o, value);
            else if (parse_value(o, value, &o->value, e, sizeof e)) { fprintf(stderr, "sd_%s: %s\n", sdm_name, e); return 2; }
            free(l);
        }
        else break;
    }
    if (i >= argc) { fprintf(stderr, "usage: sd_%s --wav FILE [-v VOICE] [-r RATE] [-p PITCH] [-i RANGE] [-l VOLUME] [-o SETTING=VALUE] TEXT\n", sdm_name); return 2; }
    if (sdm_open(getenv("SDM_DATADIR") ? getenv("SDM_DATADIR") : SDM_DATADIR, err, sizeof err)) {
        fprintf(stderr, "sd_%s: %s\n", sdm_name, err);
        return 1;
    }
    sdm_configure();
    wav = fopen(argv[2], "wb");
    if (!wav) { perror(argv[2]); return 1; }
    fwrite("RIFF\0\0\0\0WAVEfmt ", 1, 16, wav);
    le(wav, 16, 4); le(wav, 1, 2); le(wav, 1, 2); le(wav, (unsigned long)sdm_rate(), 4);
    le(wav, (unsigned long)sdm_rate() * 2, 4); le(wav, 2, 2); le(wav, 16, 2);
    fwrite("data\0\0\0\0", 1, 8, wav);
    /* every word, so that the text needs no quotes */
    for (k = i, len = 1; k < argc; k++) len += strlen(argv[k]) + 1;
    text = need(malloc(len));
    *text = 0;
    for (k = i; k < argc; k++) {
        strcat(text, argv[k]);
        if (k + 1 < argc) strcat(text, " ");
    }
    add_range(&p);
    speak(text, M_TEXT, &p, 0, 0, P_NONE);
    free(text);
    bytes = ftell(wav) - 44;
    fseek(wav, 4, SEEK_SET); le(wav, (unsigned long)bytes + 36, 4);
    fseek(wav, 40, SEEK_SET); le(wav, (unsigned long)bytes, 4);
    if (fclose(wav)) { perror(argv[2]); return 1; }
    return bytes > 0 ? 0 : 1;
}

static void tell(const SdmOption *o)     /* one line about one setting */
{
    int i;
    printf("%s is ", o->name);
    if (o->file) { printf("%s. It is %s.\n", *o->file ? o->file : "not set", o->about); return; }
    if (o->value == SDM_OWN) printf("each voice's own");
    else if (o->words) printf("%s", o->words[o->value - o->min]);
    else printf("%d", o->value);
    printf(". It is %s: ", o->about);
    if (o->words) for (i = 0; i <= o->max - o->min; i++) printf("%s%s", i ? (i == o->max - o->min ? " or " : ", ") : "", o->words[i]);
    else printf("%d to %d", o->min, o->max);
    if (o->def == SDM_OWN) puts(", or default for each voice's own.");
    else if (o->words) printf("; %s at first.\n", o->words[o->def - o->min]);
    else printf("; %d at first.\n", o->def);
}

/* Changes one line of a settings file, or takes it out (value NULL; name NULL: all). */
static int change_file(const char *path, const char *name, const char *value)
{
    char *b = sdm_read_file(path, NULL), *l, *save = NULL, tmp[SDM_FILE + 80], dir[SDM_FILE + 80], *n, *v;
    FILE *f;
    snprintf(dir, sizeof dir, "%s", path);
    for (l = dir + 1; (l = strchr(l, '/')); l++) { *l = 0; mkdir(dir, 0755); *l = '/'; }
    snprintf(tmp, sizeof tmp, "%s.new", path);
    f = fopen(tmp, "w");
    if (!f) { fprintf(stderr, "%s could not be written: %s\n", path, strerror(errno)); free(b); return 1; }
    if (!b) fprintf(f, "# Settings of the %s voice. %s-settings lists them all.\n", sdm_name, sdm_name);
    for (l = b ? strtok_r(b, "\n", &save) : NULL; l; l = strtok_r(NULL, "\n", &save)) {
        char *copy = need(strdup(l));
        if (!split_line(copy, &n, &v) || (name && strcasecmp(n, name))) fprintf(f, "%s\n", l);
        free(copy);
    }
    if (name && value) fprintf(f, "%s %s\n", name, value);
    free(b);
    if (fclose(f) || rename(tmp, path)) { fprintf(stderr, "%s could not be written: %s\n", path, strerror(errno)); return 1; }
    return 0;
}

static int list_options(void)            /* for programs: name, kind, least, most, default, words */
{
    int i, k;
    SdmOption *o;
    for (i = 0; (o = option(i)); i++) {
        printf("%s\t%s\t%d\t%d\t", o->name, o->file ? "file" : o->words ? "words" : "number", o->min, o->max);
        if (o->def == SDM_OWN) printf("own"); else printf("%d", o->def);
        putchar('\t');
        for (k = 0; o->words && k <= o->max - o->min; k++) printf("%s%s", k ? "," : "", o->words[k]);
        putchar('\n');
    }
    return 0;
}

static int settings(int argc, char **argv)
{
    int i = 2, everybody = 0, k, v;
    char value[SDM_FILE] = "", err[512];
    SdmOption *o;
    if (i < argc && !strcmp(argv[i], "--system")) { everybody = 1; i++; }
    if (i < argc && (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h"))) {
        printf("%s-settings                    lists the settings and what they are now\n"
               "%s-settings SETTING            tells about one\n"
               "%s-settings SETTING VALUE      changes it; it is heard from the next message on\n"
               "%s-settings SETTING default    puts it back\n"
               "%s-settings --reset            puts all of them back\n"
               "With --system as the first word, for everybody on this computer (it needs sudo).\n",
               sdm_name, sdm_name, sdm_name, sdm_name, sdm_name);
        return 0;
    }
    if (i < argc && !strcmp(argv[i], "--reset")) {
        if (change_file(conf_path(everybody ? 1 : 2), NULL, NULL)) return 1;
        puts("Every setting is back to what it was at first.");
        return 0;
    }
    read_settings();
    if (i == argc) { for (k = 0; (o = option(k)); k++) tell(o); return 0; }
    o = find_option(argv[i]);
    if (!o) { fprintf(stderr, "There is no setting called %s. %s-settings lists them.\n", argv[i], sdm_name); return 2; }
    if (i + 1 == argc) { tell(o); return 0; }
    for (k = i + 1; k < argc; k++) {
        size_t n = strlen(value);
        snprintf(value + n, sizeof value - n, "%s%s", k > i + 1 ? " " : "", argv[k]);
    }
    if (o->file) {
        char full[4096];
        if (strcasecmp(value, "none") && strcasecmp(value, "default")) {
            if (!realpath(value, full)) { fprintf(stderr, "%s: %s\n", value, strerror(errno)); return 2; }
            if (strlen(full) >= sizeof value) { fprintf(stderr, "%s: the name is too long\n", full); return 2; }
            memcpy(value, full, strlen(full) + 1);
        }
    } else if (parse_value(o, value, &v, err, sizeof err)) { fprintf(stderr, "%s.\n", err); return 2; }
    if (change_file(conf_path(everybody ? 1 : 2), o->name, strcasecmp(value, "default") ? value : NULL)) return 1;
    read_settings();
    tell(o);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--settings")) return settings(argc, argv);
    if (argc > 1 && !strcmp(argv[1], "--options")) return list_options();
    if (argc > 2 && !strcmp(argv[1], "--wav")) return to_wav(argc, argv);
    if (argc > 1 && !strcmp(argv[1], "--voices")) {
        int n, i;
        const SdmVoice *v = sdm_voices(&n);
        for (i = 0; i < n; i++) printf("%s, %s\n", v[i].name, v[i].lang);
        return 0;
    }
    if (argc > 1) module_conf = argv[1];
    return serve();
}
