/* SPDX-License-Identifier: MIT
 * adapter.c: Infovox 330 for the shared Speech Dispatcher module (sd_engine.c).
 *
 * The text goes to the engine the way the Windows version sends it
 * (src/ivx_tts_engine.cpp): marks only between words, the person's
 * pronunciations put in, the engine's own control tags obeyed. */
#define _GNU_SOURCE
#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "ivx330.h"
#include "sd_engine.h"
#include "voices.h"
#include "winload.h"

const char *const sdm_name = "infovox330";
const int sdm_charset = SDM_CP1252;      /* it knows no other letters; the module writes the rest plainly */
const int sdm_max_chunk = 0;             /* it streams, sentence by sentence */
const int sdm_gap_ms = 0;
const int sdm_cut_at_marks = 0;
const char *const sdm_names = "*_~^|`#"; /* it reads these aloud; and "#5" would be read as nothing */
const int sdm_has_pitch = 1;
const int sdm_has_range = 0;

enum { O_TAGS, O_PLAIN, O_ENGINEVOLUME, O_REALTIME };
SdmOption sdm_options[] = {
    SDM_YES_NO("ControlTags", "whether the engine's own control tags in a text are obeyed, \\Pit=30\\ for example, as programs for SAPI 4 write them", 1),
    SDM_YES_NO("PlainLetters", "whether a letter or sign that would make this engine drop a whole sentence, such as \303\244 in American English, is replaced by a plain one; with no it is as on Windows", 1),
    SDM_YES_NO("SetEngineVolume", "whether the volume is told to the engine too; it takes it and changes nothing, so the volume is always applied to the sound", 0),
    SDM_NUMBER("RealTime", "the engine's real time attribute; it takes it and changes nothing; -1 leaves it alone", -1, 2000000000, -1),
    SDM_END };
#define OPT(o) (sdm_options[o].value)

static pthread_mutex_t list_mx = PTHREAD_MUTEX_INITIALIZER;
static volatile int stop;

/* ----------------------------------------------------------------- voices */

static void tell_missing(void)
{
    static int told;
    if (!told) fprintf(stderr, "%s.\n", vox_missing);
    told = 1;
}

static const Vox *shown;                 /* the list that was given out last, */
static int shown_count;                  /* for a message names its voice by its place in it */

const SdmVoice *sdm_voices(int *n)
{
    static SdmVoice *v;
    const Vox *list;
    int i;
    pthread_mutex_lock(&list_mx);
    list = vox_list(&i, NULL, NULL);
    if (!vox_folder()) tell_missing();
    if (list != shown || !v) {
        SdmVoice *new = calloc((size_t)i + 1, sizeof *new);
        if (new) {
            v = new;                     /* an old list may still be in use: it stays */
            shown = list;
            shown_count = i;
            for (i = 0; i < shown_count; i++) {
                v[i].name = list[i].name;
                v[i].lang = list[i].code;
                v[i].variant = "none";
                v[i].kind = list[i].kind;
            }
        }
    }
    *n = shown_count;
    pthread_mutex_unlock(&list_mx);
    return v;
}

int sdm_rate(void) { return IVX_RATE; }
void sdm_configure(void) { }

int sdm_open(const char *dir, char *err, int size)
{
    const char *folder = vox_folder();
    (void)dir;                           /* vox_folder() knows this one too */
    if (!folder) { snprintf(err, (size_t)size, "%s", vox_missing); return -1; }
    return ivx_open(folder, err, size);
}

void sdm_abort(void) { stop = 1; }

/* ---------------------------------------------------- the engine's own tags */

enum { T_TEXT, T_ENGINE, T_PAUSE, T_MARK, T_VOICE, T_VOLUME };
enum { E_PITCH = 1, E_RATE = 2, E_VOLUME = 4, E_VOICE = 8 };
enum { V_NONE, V_NUMBER, V_ANY, V_VOICE };
typedef struct { int kind, length; unsigned effects; unsigned long number; char tag[260], speaker[256], language[256], accent[256]; } Tag;
static const struct { const char *name; int value, kind; unsigned effects; } tag_names[] = {
    { "pit", V_NUMBER, T_ENGINE, E_PITCH }, { "spd", V_NUMBER, T_ENGINE, E_RATE }, { "vol", V_NUMBER, T_VOLUME, E_VOLUME },
    { "rst", V_NONE, T_ENGINE, E_PITCH | E_RATE | E_VOICE }, { "vce", V_VOICE, T_VOICE, 0 }, { "pau", V_NUMBER, T_PAUSE, 0 },
    { "mrk", V_NUMBER, T_MARK, 0 }, { "emp", V_NONE, T_ENGINE, 0 }, { "chr", V_ANY, T_ENGINE, 0 }, { "com", V_ANY, T_ENGINE, 0 },
    { "ctx", V_ANY, T_ENGINE, 0 }, { "prn", V_ANY, T_ENGINE, 0 }, { "pro", V_ANY, T_ENGINE, 0 }, { "prt", V_ANY, T_ENGINE, 0 } };

static int blank(char c) { return c == ' ' || (c >= 9 && c <= 13) || (unsigned char)c == 0xa0; }

/* Speaker="Lucy", Language=German ... */
static int read_voice(const char *s, int n, Tag *t)
{
    static const char *const keys[] = { "Speaker", "Language", "Accent", "Gender", "Age" };
    char shape[256] = "";
    int i = 0;
    for (;;) {
        char value[256];
        int a = i, b, k;
        while (i < n && s[i] != '=' && s[i] != ',' && s[i] != '"') i++;
        if (i == n || s[i] != '=') return 0;
        b = i++;
        while (a < b && blank(s[a])) a++;
        while (b > a && blank(s[b - 1])) b--;
        for (k = 0; k < 5; k++) if ((int)strlen(keys[k]) == b - a && !strncasecmp(keys[k], s + a, (size_t)(b - a))) break;
        if (k == 5) return 0;
        while (i < n && blank(s[i])) i++;
        if (i < n && s[i] == '"') {
            a = ++i;
            while (i < n && s[i] != '"') i++;
            if (i == n) return 0;
            b = i++;
            while (i < n && blank(s[i])) i++;
        } else {
            a = i;
            while (i < n && s[i] != ',' && s[i] != '"') i++;
            if (i < n && s[i] == '"') return 0;
            b = i;
            while (b > a && blank(s[b - 1])) b--;
        }
        if (a == b) return 0;
        snprintf(value, sizeof value, "%.*s", b - a, s + a);
        if (k == 0) memcpy(t->speaker, value, sizeof value);
        else if (k == 1) memcpy(t->language, value, sizeof value);
        else if (k == 2) memcpy(t->accent, value, sizeof value);
        else {
            size_t m = strlen(shape);
            if (snprintf(shape + m, sizeof shape - m, "%s%s=\"%s\"", m ? "," : "", keys[k], value) >= (int)(sizeof shape - m)) return 0;
        }
        if (i == n) break;
        if (s[i++] != ',') return 0;
    }
    *t->tag = 0;
    if (*shape && snprintf(t->tag, sizeof t->tag, "\\Vce=%s\\", shape) < (int)sizeof t->tag) t->effects = E_VOICE;
    return 1;
}

/* A tag is one only when it is exactly well formed: C:\Windows\System32 is text. */
static int read_tag(const char *s, int left, Tag *t)
{
    int close = 1, name = 0, n;
    size_t k;
    const char *value;
    while (close < left && s[close] != '\\' && close <= 256) close++;
    if (close >= left || s[close] != '\\') return 0;
    while (name < close - 1 && s[1 + name] != '=') name++;
    value = name < close - 1 ? s + 2 + name : NULL;
    n = value ? close - name - 2 : 0;
    for (k = 0; k < sizeof tag_names / sizeof *tag_names; k++) {
        int want = tag_names[k].value, i;
        if (name != 3 || strncasecmp(s + 1, tag_names[k].name, 3)) continue;
        memset(t, 0, sizeof *t);
        t->kind = tag_names[k].kind;
        t->effects = tag_names[k].effects;
        t->length = close + 1;
        snprintf(t->tag, sizeof t->tag, "%.*s", close + 1, s);
        if (want == V_NONE) return !value;
        if (!value || !n) return 0;
        if (want == V_NUMBER) {
            unsigned long long v = 0;
            if (n > 10) return 0;
            for (i = 0; i < n; i++) { if (!isdigit((unsigned char)value[i])) return 0; v = v * 10 + (unsigned)(value[i] - '0'); }
            if (v > 0xffffffffull) return 0;
            t->number = (unsigned long)v;
        }
        return want == V_VOICE ? read_voice(value, n, t) : 1;
    }
    return 0;
}

static int contains(const char *text, const char *part) { return strcasestr(text, part) != NULL; }

static int answers(const Vox *v, const char *name, int loose)
{
    char windows[300];                   /* as SAPI 5 lists it */
    snprintf(windows, sizeof windows, "Infovox 330 %s - %s", v->speaker, v->language);
    if (loose) return contains(v->name, name) || (!v->own && contains(windows, name));
    return !strcasecmp(v->token, name) || !strcasecmp(v->name, name) || (!v->own && !strcasecmp(windows, name));
}

/* The voice a \Vce= tag means; a language gets its first man, as the engine itself would choose. */
static const Vox *voice_named(const Tag *t, const Vox *speaking)
{
    const Vox *list[2];
    int n[2], loose, l, i;
    list[0] = vox_list(&n[0], &list[1], &n[1]);
    for (loose = 0; *t->speaker && loose < 2; loose++)
        for (l = 0; l < 2; l++)
            for (i = 0; i < n[l]; i++) if (answers(&list[l][i], t->speaker, loose)) return &list[l][i];
    if (*t->language) {
        char want[600];
        int part = !strcasecmp(t->language, "American") || !strcasecmp(t->language, "British");
        if (!strcasecmp(t->language, "English") && (!strcasecmp(t->accent, "American") || !strcasecmp(t->accent, "British")))
            snprintf(want, sizeof want, "%s English", t->accent);
        else snprintf(want, sizeof want, "%s%s", t->language, part ? " English" : "");
        for (loose = 0; loose < 2; loose++) {
            const Vox *first = NULL;
#define SPEAKS(v) (loose ? contains((v)->language, want) : !strcasecmp((v)->language, want))
            if (SPEAKS(speaking)) return speaking;
            for (i = 0; i < n[1]; i++) {
                if (!SPEAKS(&list[1][i])) continue;
                if (list[1][i].kind == 'm') return &list[1][i];
                if (!first) first = &list[1][i];
            }
            if (first) return first;
        }
    }
    return NULL;
}

/* ------------------------------------------------- one stretch of one voice */

enum { K_INDEX, K_PAUSE, K_VOLUME };
typedef struct { int kind, value; } Mark;                /* an index mark's id, milliseconds, percent */
static struct { uint16_t *s; int n, cap; Mark *marks; int nmarks, capmarks; int words; } run;

static void *need(void *p) { if (!p) { fputs("sd_infovox330: out of memory\n", stderr); exit(1); } return p; }

static void put_wide(uint16_t c)
{
    if (run.n + 2 > run.cap) run.s = need(realloc(run.s, (size_t)(run.cap = run.cap * 2 + 256) * 2));
    run.s[run.n++] = c;
    run.s[run.n] = 0;
}

static void put_raw(const char *s) { for (; *s; s++) put_wide(wl_unicode((unsigned char)*s)); }

static void put_mark(int kind, int value)
{
    char tag[32];
    if (run.nmarks == run.capmarks) run.marks = need(realloc(run.marks, (size_t)(run.capmarks = run.capmarks * 2 + 32) * sizeof *run.marks));
    run.marks[run.nmarks].kind = kind;
    run.marks[run.nmarks++].value = value;
    snprintf(tag, sizeof tag, "\\mrk=%d\\", run.nmarks);
    put_raw(tag);
}

/* \Pau= and \Vol= change nothing in the sound the engine makes, so they are
 * marks at which the sound pauses or is turned down here. */
static void put_tag(const Tag *t)
{
    if (t->kind == T_PAUSE) put_mark(K_PAUSE, t->number > 60000 ? 60000 : (int)t->number);
    else if (t->kind == T_VOLUME) put_mark(K_VOLUME, (int)((t->number > 65535 ? 65535 : t->number) * 100 / 65535));
    else put_raw(t->tag);
}

/* tags that stay in force when the voice changes in the middle of a text */
static struct { unsigned effects; Tag tag; } carried[8];
static int ncarried;

static void forget(unsigned effects)
{
    int i, k = 0;
    for (i = 0; i < ncarried; i++) if (carried[i].effects & ~effects) carried[k++] = carried[i];
    ncarried = k;
}

static void note(const Tag *t)
{
    if (!t->effects || !*t->tag) return;
    forget(t->effects);
    if (ncarried == 8) return;
    carried[ncarried].effects = t->effects;
    carried[ncarried++].tag = *t;
}

static int is_letter(unsigned char c) { return isalpha(c) || (c >= 0xc0 && c != 0xd7 && c != 0xf7) || c == 0x8a || c == 0x8c || c == 0x8e || c == 0x9a || c == 0x9c || c == 0x9e || c == 0x9f; }
static int is_word(unsigned char c) { return is_letter(c) || isdigit(c) || c == '\'' || c == '-'; }

/* Some letters and signs make the rules of a language give up on the whole
 * sentence, and it is not spoken at all, on Windows as here. Those were found
 * by trying every one in every voice; what is put in their place is here. */
static const char *instead(int langid, unsigned char before, unsigned char c, unsigned char after)
{
    switch (langid) {
    case 0x409:                          /* American English */
        switch (c) {
        case 0xe4: case 0xe5: return "a";
        case 0xc4: case 0xc5: return "A";
        case 0xe6: return "ae";
        case 0xc6: return "Ae";
        case 0xfc: return "u";
        case 0xdc: return "U";
        }
        break;
    case 16:                             /* Italian */
        if (c == 0xf8) return "o";
        if (c == 0xd8) return "O";
        if ((c == '-' || c == 0xad) && isdigit(before) && !is_letter(after) && !isdigit(after)) return " ";
        break;
    case 29:                             /* Swedish */
        if ((c == '\'' || c == 0xb4) && !is_letter(before) && !is_letter(after)) return " ";
        if (c == 0xf1 && !is_letter(after)) return "n";
        if (c == 0xd1 && !is_letter(after)) return "N";
        break;
    }
    return NULL;
}

/* Text without tags: a literal backslash is written twice. */
static void put_text(const Vox *v, const char *s, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        const char *other = !OPT(O_PLAIN) ? NULL : instead(v->langid, i ? (unsigned char)s[i - 1] : ' ', (unsigned char)s[i], i + 1 < n ? (unsigned char)s[i + 1] : ' ');
        if (is_letter((unsigned char)s[i]) || isdigit((unsigned char)s[i])) run.words = 1;
        if (other) put_raw(other);
        else {
            if (s[i] == '\\') put_wide('\\');
            put_wide(wl_unicode((unsigned char)s[i]));
        }
    }
}

static int to_1252(const char *utf8, char *out, int size)
{
    int n = 0;
    while (*utf8 && n < size - 1) {
        unsigned c = (unsigned char)*utf8++, k = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0, i;
        if (k) c &= 0x3fu >> k;
        for (; k && (*utf8 & 0xc0) == 0x80; k--) c = c << 6 | (unsigned)(*utf8++ & 0x3f);
        if (c < 0x80 || (c >= 0xa0 && c < 0x100)) { out[n++] = (char)c; continue; }
        for (i = 0x80; i < 0xa0; i++) if (wl_unicode((unsigned char)i) == c) { out[n++] = (char)i; break; }
    }
    out[n] = 0;
    return n;
}

static int same_word(const char *a, const char *b, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        unsigned char x = (unsigned char)a[i], y = (unsigned char)b[i];
        if (x >= 0xc0 && x <= 0xde && x != 0xd7) x += 32;
        if (y >= 0xc0 && y <= 0xde && y != 0xd7) y += 32;
        if (tolower(x) != tolower(y)) return 0;
    }
    return 1;
}

/* One word with the signs around it, blanks not included. */
static void put_word(const Vox *v, const char *s, int n)
{
    int a = 0, b = n, i;
    while (a < b && !is_word((unsigned char)s[a])) a++;
    while (b > a && !is_word((unsigned char)s[b - 1])) b--;
    for (i = 0; a < b && i < v->nwords; i++) {
        char from[256], to[1024];
        int k = to_1252(v->words[i].from, from, sizeof from);
        if (k != b - a || !same_word(from, s + a, k)) continue;
        k = to_1252(v->words[i].to, to, sizeof to);
        put_text(v, s, a);
        put_text(v, to, k);
        put_text(v, s + b, n - b);
        return;
    }
    put_text(v, s, n);
}

/* ------------------------------------------------------------------ sound */

static struct {
    int gain, tag_gain;                  /* percent */
    long done;                           /* samples of this stretch that were given on */
    int loud;                            /* there was something to hear in them */
    struct { long at; int mark; } *wait; /* marks that are told before their sound comes */
    int nwait, capwait;
    char *reached;
    int capreached;
} out;

static int obey(int mark)
{
    static const short silence[1600];
    Mark *m = &run.marks[mark];
    if (out.reached[mark]) return 0;
    out.reached[mark] = 1;
    if (m->kind == K_INDEX) return sdm_out(NULL, NULL, 0, m->value);
    if (m->kind == K_VOLUME) { out.tag_gain = m->value; return 0; }
    {
        long left = (long)m->value * IVX_RATE / 1000;
        for (; left > 0; left -= 1600) if (sdm_out(NULL, silence, left < 1600 ? (int)left : 1600, -1)) return 1;
    }
    return 0;
}

static int release(long upto)
{
    int i, rc = 0;
    for (i = 0; i < out.nwait && out.wait[i].at <= upto && !rc; i++) rc = obey(out.wait[i].mark);
    memmove(out.wait, out.wait + i, (size_t)(out.nwait - i) * sizeof *out.wait);
    out.nwait -= i;
    return rc;
}

static int sound(void *user, const short *pcm, int n)
{
    (void)user;
    while (n > 0) {
        short louder[1024];
        int k = n > 1024 ? 1024 : n, i, gain = out.gain * out.tag_gain / 100;
        if (release(out.done)) return 1;
        if (out.nwait && out.wait[0].at < out.done + k) k = (int)(out.wait[0].at - out.done);
        for (i = 0; i < k && !out.loud; i++) out.loud = pcm[i] > 300 || pcm[i] < -300;
        if (gain != 100) {
            for (i = 0; i < k; i++) { int x = pcm[i] * gain / 100; louder[i] = (short)(x > 32767 ? 32767 : x < -32768 ? -32768 : x); }
            if (sdm_out(NULL, louder, k, -1)) return 1;
        } else if (sdm_out(NULL, pcm, k, -1)) return 1;
        pcm += k;
        n -= k;
        out.done += k;
    }
    return 0;
}

static void mark_at(void *user, uint32_t number, long at)
{
    (void)user;
    if (!number || number > (uint32_t)run.nmarks) return;
    if (out.nwait == out.capwait) out.wait = need(realloc(out.wait, (size_t)(out.capwait = out.capwait * 2 + 32) * sizeof *out.wait));
    if (out.nwait && at < out.wait[out.nwait - 1].at) at = out.wait[out.nwait - 1].at;
    out.wait[out.nwait].at = at;
    out.wait[out.nwait++].mark = (int)number - 1;
}

/* the slider's place, 0 to 100 with 50 as the voice's own, as a value of the engine */
static int reach(const IvxRange *r, int own, double times, int place)
{
    double base = own < 0 ? r->own : own < r->min ? r->min : own > r->max ? r->max : own;
    double t = (place - 50) / 50.0, end = t > 0 ? r->max : r->min > 1 ? r->min : 1, v;
    if (base < 1) base = 1;
    v = times > 0 ? base * pow(times, t) : base * pow(end / base, fabs(t));
    v = floor(v + 0.5);
    return v < r->min ? r->min : v > r->max ? r->max : (int)v;
}

/* Nothing but letters, digits and the signs that end a phrase. */
static void simplify(void)
{
    int i;
    for (i = 0; i < run.n; i++) {
        static const char plain[] = "AAAAAAACEEEEIIIIDNOOOOO OUUUUYTsaaaaaaaceeeeiiiidnooooo ouuuuyty";
        uint16_t c = run.s[i];
        if (c == '\\' && run.s[i + 1] != '\\') { while (++i < run.n && run.s[i] != '\\') ; continue; }
        if (c >= 0xc0 && c < 0x100) run.s[i] = (uint16_t)plain[c - 0xc0];
        else if (c >= 0x80 || (ispunct(c) && !strchr(".,;:!?", c))) run.s[i] = ' ';
    }
}

static int speak_run(const Vox *v, const SdmParams *p)
{
    IvxSink sink = { sound, mark_at, NULL, &stop };
    IvxRange speed, pitch;
    int i, rc = 0, voice, again;
    if (!run.n || stop) return 0;
    voice = ivx_voice(v->guid);
    if (voice < 0) { fprintf(stderr, "sd_infovox330: the voice %s could not be opened\n", v->speaker); return -1; }
    ivx_ranges(voice, &speed, &pitch);
    if (run.nmarks > out.capreached) out.reached = need(realloc(out.reached, (size_t)(out.capreached = run.nmarks + 64)));
    if (run.nmarks) memset(out.reached, 0, (size_t)run.nmarks);
    out.gain = p->volume * v->volume / 100;
    out.tag_gain = 100;
    out.loud = 0;
    for (again = 0; again < 2; again++) {
        out.done = 0;
        out.nwait = 0;
        rc = ivx_speak(voice, run.s, run.n, reach(&speed, v->rate, v->rate_reach, p->rate),
                       reach(&pitch, v->pitch, v->pitch_reach, p->pitch),
                       OPT(O_ENGINEVOLUME) ? p->volume * 65535 / 100 : 65535, OPT(O_REALTIME), &sink);
        if (rc < 0) voice = ivx_voice(v->guid);          /* the engine was started again */
        if (stop || voice < 0 || out.loud || !run.words || !OPT(O_PLAIN)) break;
        simplify();                      /* silence for words: once more, without the signs */
    }
    release(1L << 30);
    for (i = 0; i < run.nmarks && !stop; i++) if (obey(i)) break;        /* after the last full stop it drops them */
    return rc;
}

static void new_run(const Vox *v)
{
    int i;
    run.n = run.nmarks = run.words = 0;
    /* The blank matters: a tag at the end of the prefix would swallow the next one. */
    if (*v->prefix) { char s[256]; to_1252(v->prefix, s, sizeof s); put_raw(s); put_wide(' '); }
    for (i = 0; i < ncarried; i++) put_tag(&carried[i].tag);
}

int sdm_speak(const char *text, const SdmParams *p, const int *offs, const int *ids, int n)
{
    Vox v;
    const Vox *chosen;
    int i = 0, m = 0, len = (int)strlen(text), rc;
    stop = 0;
    if (!shown) sdm_voices(&rc);
    pthread_mutex_lock(&list_mx);
    if (p->voice < shown_count) v = shown[p->voice];
    pthread_mutex_unlock(&list_mx);
    if (p->voice >= shown_count) return -1;
    ncarried = 0;
    new_run(&v);
    while (i < len) {
        Tag t;
        int e;
        if (blank(text[i])) { put_wide(' '); i++; continue; }
        while (m < n && offs[m] <= i) put_mark(K_INDEX, ids[m++]);
        if (text[i] == '\\' && OPT(O_TAGS) && read_tag(text + i, len - i, &t)) {
            i += t.length;
            if (t.kind == T_MARK) continue;              /* its number means something to the program that wrote it only */
            if (t.kind == T_VOICE) {
                int other;
                pthread_mutex_lock(&list_mx);
                chosen = voice_named(&t, &v);
                other = chosen && strcasecmp(chosen->token, v.token);
                if (other) {
                    Vox next = *chosen;
                    pthread_mutex_unlock(&list_mx);
                    if ((rc = speak_run(&v, p)) < 0) return rc;
                    if (stop) return 0;
                    v = next;
                    forget(E_PITCH | E_VOICE);
                    new_run(&v);
                } else pthread_mutex_unlock(&list_mx);
                if (!*t.tag) continue;
            }
            put_tag(&t);
            note(&t);
            continue;
        }
        /* one word, to the next blank or tag */
        for (e = i + 1; e < len && !blank(text[e]); e++) {
            if (text[e] == '\\' && OPT(O_TAGS) && read_tag(text + e, len - e, &t)) break;
            /* A mark inside a word waits for its end, or the engine would read 145.2 as
             * something else; but the end of a sentence is one, even without a blank. */
            if (m < n && offs[m] == e && strchr(".!?;:", text[e - 1]) && is_letter((unsigned char)text[e])) break;
        }
        put_word(&v, text + i, e - i);
        if (e < len && !blank(text[e]) && text[e] != '\\') put_wide(' ');
        i = e;
    }
    while (m < n) put_mark(K_INDEX, ids[m++]);
    return speak_run(&v, p);
}
