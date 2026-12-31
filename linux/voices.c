/* SPDX-License-Identifier: MIT
 * voices.c: which voices there are.
 *
 * The engine's own stand in VoiceDescriptions.txt among its voices. A person's
 * own voices, and changes to the engine's, stand in a file written the way the
 * configuration program for Windows writes its config.ini (src/ivx_config.cpp),
 * with the same names and the same rules:
 *
 *   [Settings]
 *   HideBuiltInVoices=1
 *   [CustomVoice:Slow Larry]
 *   Base=Larry
 *   Rate=110
 *   Substitutions=GNOME<tab>guh nome|NVDA<tab>N V D A
 *   [Voice:Lucy]
 *   Pitch=180
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "voices.h"

#define FILE_NAME "infovox330-voices.ini"
#define SYSTEM_FOLDER "/var/lib/infovox330"

const char vox_missing[] =
    "The engine and the voices of Infovox 330 are not on this computer yet. "
    "The command infovox330-voice-setup puts them in place, from the Windows installer of Infovox 330 or from a Windows computer's disk";

/* ------------------------------------------------------------------ files */

char *vox_read(const char *path)
{
    FILE *f = fopen(path, "rb");
    char *b = NULL;
    size_t n = 0, got;
    if (!f) return NULL;
    do {
        char *p = realloc(b, n + 65537);
        if (!p) { free(b); fclose(f); return NULL; }
        b = p;
        got = fread(b + n, 1, 65536, f);
        n += got;
    } while (got);
    fclose(f);
    b[n] = 0;
    if (n >= 3 && !memcmp(b, "\xef\xbb\xbf", 3)) memmove(b, b + 3, n - 2);
    return b;
}

/* On a disk that numbers its files past 32 bits (virtiofs, a big XFS), readdir
 * and stat fail in a 32-bit program that is built without 64-bit file numbers. */
_Static_assert(sizeof(ino_t) == 8, "build with -D_FILE_OFFSET_BITS=64");

/* A file in a folder, upper and lower case alike. */
static int find_in(const char *folder, const char *name, char *out, size_t size)
{
    DIR *d = opendir(folder);
    struct dirent *f;
    int found = 0;
    if (!d) return 0;
    while (!found && (f = readdir(d)))
        if (!strcasecmp(f->d_name, name))
            found = (size_t)snprintf(out, size, "%s/%s", folder, f->d_name) < size;
    closedir(d);
    return found;
}

static int is_complete(const char *folder)
{
    char a[2048], b[2048];
    return find_in(folder, "infovox_host.dll", a, sizeof a)
        && find_in(folder, "Ivx330", a, sizeof a) && find_in(a, "Ivx330nt.dll", b, sizeof b)
        && find_in(folder, "Voices Ivx330", a, sizeof a) && find_in(a, "VoiceDescriptions.txt", b, sizeof b);
}

const char *vox_folder(void)
{
    static char found[1024];
    const char *one = getenv("SDM_DATADIR"), *x = getenv("XDG_DATA_HOME"), *h = getenv("HOME");
    char own[1024] = "";
    const char *places[3];
    int i;
    if (*found) return found;
    if (one && *one) {                   /* for the tests and the setup: this folder and no other */
        if (!is_complete(one)) return NULL;
        snprintf(found, sizeof found, "%s", one);
        return found;
    }
    if (x && *x == '/') snprintf(own, sizeof own, "%s/infovox330", x);
    else if (h && *h == '/') snprintf(own, sizeof own, "%s/.local/share/infovox330", h);
    places[0] = own;
    places[1] = SYSTEM_FOLDER;
#ifdef SDM_DATADIR
    places[2] = SDM_DATADIR;
#else
    places[2] = "";
#endif
    for (i = 0; i < 3; i++)
        if (*places[i] && is_complete(places[i])) {
            snprintf(found, sizeof found, "%s", places[i]);
            return found;
        }
    return NULL;
}

const char *vox_file(int everybody)
{
    static char path[2][1100];
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (everybody) snprintf(path[1], sizeof path[1], "/etc/speech-voices/" FILE_NAME);
    else if (x && *x == '/') snprintf(path[0], sizeof path[0], "%s/speech-voices/" FILE_NAME, x);
    else snprintf(path[0], sizeof path[0], "%s/.config/speech-voices/" FILE_NAME, h ? h : "");
    return path[everybody ? 1 : 0];
}

static char *trim(char *s)
{
    char *e;
    while (*s == ' ' || *s == '\t' || *s == '\r') s++;
    e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) *--e = 0;
    return s;
}

/* -------------------------------------------------------------- languages */

static const struct { int id; const char *code; } languages[] = {
    /* the engine's */
    { 0x406, "da-DK" }, { 0x413, "nl-NL" }, { 0x409, "en-US" }, { 0x809, "en-GB" }, { 0x40b, "fi-FI" }, { 0x40c, "fr-FR" },
    { 0x407, "de-DE" }, { 0x40f, "is-IS" }, { 0x410, "it-IT" }, { 0x414, "nb-NO" }, { 0x40a, "es-ES" }, { 0x41d, "sv-SE" },
    /* others that a person's own voice may say it speaks */
    { 0xc0a, "es-ES" }, { 0x80a, "es-MX" }, { 0x814, "nn-NO" }, { 0xc09, "en-AU" }, { 0x1009, "en-CA" }, { 0x1409, "en-NZ" },
    { 0x1809, "en-IE" }, { 0x4009, "en-IN" }, { 0x1c09, "en-ZA" }, { 0x813, "nl-BE" }, { 0x80c, "fr-BE" }, { 0xc0c, "fr-CA" },
    { 0x100c, "fr-CH" }, { 0x807, "de-CH" }, { 0xc07, "de-AT" }, { 0x810, "it-CH" }, { 0x81d, "sv-FI" }, { 0x438, "fo-FO" },
    { 0x416, "pt-BR" }, { 0x816, "pt-PT" }, { 0x403, "ca-ES" }, { 0x456, "gl-ES" }, { 0x42d, "eu-ES" }, { 0x415, "pl-PL" },
    { 0x405, "cs-CZ" }, { 0x40e, "hu-HU" }, { 0x425, "et-EE" }, { 0x426, "lv-LV" }, { 0x427, "lt-LT" }, { 0x41f, "tr-TR" } };

const char *vox_code(const char *text)
{
    static char out[24];
    size_t i, n = strlen(text);
    char *end;
    long v = strtol(text, &end, 16);
    if (n && !*end && isdigit((unsigned char)*text)) {
        for (i = 0; i < sizeof languages / sizeof *languages; i++) if (languages[i].id == v) return languages[i].code;
        return NULL;
    }
    if (n < 2 || n >= sizeof out) return NULL;
    for (i = 0; i < n; i++) {
        if (!isalnum((unsigned char)text[i]) && text[i] != '-' && text[i] != '_') return NULL;
        out[i] = text[i] == '_' ? '-' : text[i];
    }
    out[n] = 0;
    n = strcspn(out, "-");
    return n == 2 || n == 3 ? out : NULL;
}

/* --------------------------------------------------- the engine's own voices */

static int guid(const char *s, uint8_t *out)     /* "{49F5FE21-1F71-11d3-8F19-0060970A81FF}" */
{
    static const int place[16] = { 3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15 };
    int n = 0;
    for (; *s && n < 16; s++) {
        unsigned v;
        if (*s == '{' || *s == '-') continue;
        if (!isxdigit((unsigned char)s[0]) || !isxdigit((unsigned char)s[1]) || sscanf(s, "%2x", &v) != 1) return -1;
        out[place[n++]] = (uint8_t)v;
        s++;
    }
    return n == 16 ? 0 : -1;
}

typedef struct { Vox *v; int n, cap; } List;

static Vox *add(List *l)
{
    if (l->n == l->cap) {
        Vox *p = realloc(l->v, (size_t)(l->cap + 32) * sizeof *p);
        if (!p) return NULL;
        l->v = p;
        l->cap += 32;
    }
    memset(&l->v[l->n], 0, sizeof *l->v);
    l->v[l->n].rate = l->v[l->n].pitch = -1;
    l->v[l->n].volume = 100;
    return &l->v[l->n++];
}

static void read_built_in(List *l, const char *folder)
{
    char voices[1100], path[1400], *text, *line, *save = NULL;
    Vox *v = NULL;
    int known = 0, lost = 0, i;
    if (!find_in(folder, "Voices Ivx330", voices, sizeof voices)
        || !find_in(voices, "VoiceDescriptions.txt", path, sizeof path) || !(text = vox_read(path))) return;
#define FINISH() do { if (v && (!known || lost)) l->n--; v = NULL; } while (0)     /* what can't speak is not offered */
    for (line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char *key = trim(line), *value;
        size_t n = strlen(key);
        if (!*key || *key == ';' || *key == '#') continue;
        if (*key == '[' && key[n - 1] == ']') {
            char *open = strchr(key, '(');
            FINISH();
            if (!(v = add(l))) break;
            key[n - 1] = 0;
            if (open) { *open++ = 0; open[strcspn(open, ")")] = 0; }
            snprintf(v->speaker, sizeof v->speaker, "%s", trim(key + 1));
            snprintf(v->language, sizeof v->language, "%s", open ? trim(open) : "");
            v->kind = 'm';
            known = lost = 0;
            continue;
        }
        if (!v || !(value = strchr(key, '='))) continue;
        *value++ = 0;
        key = trim(key);
        value = trim(value);
        if (!strcasecmp(key, "ModeGUID")) known = !guid(value, v->guid);
        else if (!strcasecmp(key, "LanguageID")) v->langid = atoi(value);
        else if (!strcasecmp(key, "SpeakerName") && *value) snprintf(v->speaker, sizeof v->speaker, "%s", value);
        else if (!strcasecmp(key, "Gender")) v->kind = atoi(value) == 1 ? 'f' : 'm';
        else if (*value && (!strcasecmp(key, "DiphoneFile") || !strcasecmp(key, "MappingFile")
                            || !strcasecmp(key, "LanguageFile") || !strcasecmp(key, "LibraryFile"))
                 && !find_in(voices, value, path, sizeof path)) lost = 1;        /* this language was left out */
    }
    FINISH();
    free(text);
    for (i = 0; i < l->n; i++) {
        char id[16];
        const char *code;
        v = &l->v[i];
        /* the file says 6 for Danish, and the whole number for the two kinds of English */
        snprintf(id, sizeof id, "%x", (unsigned)(v->langid >> 10 ? v->langid : v->langid | 0x400));
        code = vox_code(id);
        snprintf(v->code, sizeof v->code, "%s", code ? code : "en-US");
        snprintf(v->token, sizeof v->token, "%s", v->speaker);
        snprintf(v->name, sizeof v->name, "%s%s%s", v->language, *v->language ? " " : "", v->speaker);
    }
}

/* ------------------------------------------------------ the person's voices */

typedef struct { char token[128], shown[128], base[64], code[24]; char kind, age; int own; Vox v; } Section;
static struct { Section *s; int n, hide; } said;

static Section *section(const char *kind, const char *name)
{
    int own = !strcasecmp(kind, "CustomVoice"), i;
    Section *p;
    if ((!own && strcasecmp(kind, "Voice")) || !*name) return NULL;
    for (i = 0; i < said.n; i++) if (said.s[i].own == own && !strcasecmp(said.s[i].token, name)) return &said.s[i];
    p = realloc(said.s, (size_t)(said.n + 1) * sizeof *p);
    if (!p) return NULL;
    said.s = p;
    p += said.n++;
    memset(p, 0, sizeof *p);
    snprintf(p->token, sizeof p->token, "%s", name);
    p->own = own;
    p->v.rate = p->v.pitch = -1;
    p->v.volume = 100;
    return p;
}

static int whole(const char *s, int least, int most, int otherwise)
{
    char *end;
    long v = strtol(s, &end, 10);
    return end == s || v < 0 ? otherwise : v < least ? least : v > most ? most : (int)v;
}

static double times(const char *s) { double v = strtod(s, NULL); return v > 0 ? v : 0; }

static void read_words(Vox *v, char *value)
{
    char *save = NULL, *item;
    v->words = NULL;
    v->nwords = 0;
    for (item = strtok_r(value, "|", &save); item; item = strtok_r(NULL, "|", &save)) {
        char *tab = strchr(item, '\t');
        VoxWord *p;
        if (tab) *tab++ = 0;
        item = trim(item);
        if (!*item || !(p = realloc(v->words, (size_t)(v->nwords + 1) * sizeof *p))) continue;
        v->words = p;
        p[v->nwords].from = strdup(item);
        p[v->nwords++].to = strdup(tab ? trim(tab) : "");
    }
}

static int is_yes(const char *s) { return !strcasecmp(s, "1") || !strcasecmp(s, "yes") || !strcasecmp(s, "true") || !strcasecmp(s, "on"); }

static void set_key(Section *s, const char *key, char *value)
{
    if (!strcasecmp(key, "Rate")) s->v.rate = whole(value, 0, 10000, -1);
    else if (!strcasecmp(key, "Pitch")) s->v.pitch = whole(value, 0, 10000, -1);
    else if (!strcasecmp(key, "Volume")) s->v.volume = whole(value, 0, 200, 100);
    else if (!strcasecmp(key, "RateReach")) s->v.rate_reach = times(value);
    else if (!strcasecmp(key, "PitchReach")) s->v.pitch_reach = times(value);
    else if (!strcasecmp(key, "RateSpan")) s->v.rate_reach = times(value) == 3 ? 0 : times(value);       /* as older files say it */
    else if (!strcasecmp(key, "PitchSpan")) s->v.pitch_reach = times(value) == 2 ? 0 : times(value);
    else if (!strcasecmp(key, "Prefix")) snprintf(s->v.prefix, sizeof s->v.prefix, "%s", value);
    else if (!strcasecmp(key, "Substitutions")) read_words(&s->v, value);
    else if (!strcasecmp(key, "Language")) { const char *c = vox_code(value); snprintf(s->code, sizeof s->code, "%s", c ? c : ""); }
    else if (!strcasecmp(key, "Gender")) s->kind = !strcasecmp(value, "Female") ? 'f' : *value ? 'm' : 0;
    else if (!strcasecmp(key, "Age")) s->age = !strcasecmp(value, "Child") ? 'c' : *value ? 'a' : 0;
    else if (s->own && !strcasecmp(key, "DisplayName")) snprintf(s->shown, sizeof s->shown, "%s", value);
    else if (s->own && !strcasecmp(key, "Base")) snprintf(s->base, sizeof s->base, "%s", value);
}

static void read_file(const char *path)
{
    char *text = vox_read(path), *line, *save = NULL;
    Section *s = NULL;
    int settings = 0;
    for (line = text ? strtok_r(text, "\n", &save) : NULL; line; line = strtok_r(NULL, "\n", &save)) {
        char *key = trim(line), *value;
        size_t n = strlen(key);
        if (!*key || *key == ';' || *key == '#') continue;
        if (*key == '[' && key[n - 1] == ']') {
            char *name = strchr(key, ':');
            key[n - 1] = 0;
            if (name) *name++ = 0;
            key = trim(key + 1);
            settings = !strcasecmp(key, "Settings");
            s = name ? section(key, trim(name)) : NULL;
            continue;
        }
        if (!(value = strchr(key, '='))) continue;
        *value++ = 0;
        key = trim(key);
        value = trim(value);
        if (s) set_key(s, key, value);
        else if (settings && !strcasecmp(key, "HideBuiltInVoices")) said.hide = is_yes(value);
    }
    free(text);
}

static void take(Vox *v, const Section *s)
{
    v->rate = s->v.rate;
    v->pitch = s->v.pitch;
    v->volume = s->v.volume;
    v->rate_reach = s->v.rate_reach;
    v->pitch_reach = s->v.pitch_reach;
    memcpy(v->prefix, s->v.prefix, sizeof v->prefix);
    v->words = s->v.words;
    v->nwords = s->v.nwords;
}

static int changed(void)
{
    static struct { long long sec, nsec, size, ino; } seen[2];
    static int before;
    int i, new = !before;
    before = 1;
    for (i = 0; i < 2; i++) {
        struct stat st;
        long long sec = 0, nsec = 0, size = -1, ino = 0;
        if (!stat(vox_file(1 - i), &st)) { sec = st.st_mtim.tv_sec; nsec = st.st_mtim.tv_nsec; size = st.st_size; ino = (long long)st.st_ino; }
        if (sec != seen[i].sec || nsec != seen[i].nsec || size != seen[i].size || ino != seen[i].ino) new = 1;
        seen[i].sec = sec; seen[i].nsec = nsec; seen[i].size = size; seen[i].ino = ino;
    }
    return new;
}

const Vox *vox_list(int *count, const Vox **built_in, int *built_in_count)
{
    static List engine, all;
    static int have;
    static const Vox none[1];
    const char *folder = vox_folder();
    int i, k;
    if (folder && !have) { read_built_in(&engine, folder); have = 1; all.v = NULL; }
    if (have && (changed() || !all.v)) {
        List l = { NULL, 0, 0 };
        said.s = NULL;                   /* the old ones may still be in use */
        said.n = said.hide = 0;
        read_file(vox_file(1));
        read_file(vox_file(0));
        for (i = 0; i < engine.n; i++) {
            Vox clean = engine.v[i];
            clean.rate = clean.pitch = -1; clean.volume = 100; clean.rate_reach = clean.pitch_reach = 0;
            *clean.prefix = 0; clean.words = NULL; clean.nwords = 0;
            for (k = 0; k < said.n; k++) if (!said.s[k].own && !strcasecmp(said.s[k].token, clean.token)) take(&clean, &said.s[k]);
            engine.v[i] = clean;
        }
        for (i = 0; !said.hide && i < engine.n; i++) { Vox *v = add(&l); if (v) *v = engine.v[i]; }
        for (k = 0; k < said.n; k++) {
            const Section *s = &said.s[k];
            const Vox *base = NULL;
            Vox *v;
            int clash = 0;
            if (!s->own) continue;
            for (i = 0; i < engine.n; i++) if (!strcasecmp(engine.v[i].speaker, s->base)) base = &engine.v[i];
            for (i = 0; i < l.n; i++) if (!strcasecmp(l.v[i].token, s->token)) clash = 1;
            if (!base || clash || !(v = add(&l))) {
                fprintf(stderr, "infovox330: your voice \"%s\" is left out: %s\n", s->token,
                        clash ? "another voice has this name" : *s->base ? "the voice it speaks through is not here" : "it has no line Base=, the voice it speaks through");
                continue;
            }
            *v = *base;
            v->own = 1;
            snprintf(v->token, sizeof v->token, "%s", s->token);
            snprintf(v->name, sizeof v->name, "%s", *s->shown ? s->shown : s->token);
            take(v, s);
            if (*s->code) snprintf(v->code, sizeof v->code, "%s", s->code);
            if (s->kind) v->kind = s->kind;
            if (s->age == 'c') v->kind = 'c';
        }
        if (!l.n) for (i = 0; i < engine.n; i++) { Vox *v = add(&l); if (v) *v = engine.v[i]; }       /* never no voice at all */
        for (i = 0; i < l.n; i++) for (k = 0; l.v[i].name[k]; k++) if ((unsigned char)l.v[i].name[k] < 32) l.v[i].name[k] = ' ';
        all = l;
    }
    if (count) *count = all.v ? all.n : 0;
    if (built_in) *built_in = engine.v ? engine.v : none;
    if (built_in_count) *built_in_count = engine.n;
    return all.v ? all.v : none;
}
