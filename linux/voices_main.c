/* SPDX-License-Identifier: MIT
 * voices_main.c: infovox330-voices, the command for voices of one's own. It
 * does in a terminal what the configuration program does in a window on
 * Windows, and writes the same kind of file. */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "voices.h"

static int everybody;
static const char *const custom = "CustomVoice", *const built = "Voice";

static int complain(const char *f, const char *a) { fprintf(stderr, f, a); fputc('\n', stderr); return 2; }

/* ---------------------------------------------------------- the file itself */

typedef struct { char **l; int n; } Lines;
static Lines lines;

static void *need(void *p) { if (!p) { fputs("out of memory\n", stderr); exit(1); } return p; }

static void insert(int at, const char *text)
{
    lines.l = need(realloc(lines.l, (size_t)(lines.n + 1) * sizeof *lines.l));
    memmove(lines.l + at + 1, lines.l + at, (size_t)(lines.n - at) * sizeof *lines.l);
    lines.l[at] = need(strdup(text));
    lines.n++;
}

static void take_out(int at, int n)
{
    memmove(lines.l + at, lines.l + at + n, (size_t)(lines.n - at - n) * sizeof *lines.l);
    lines.n -= n;
}

static void load(const char *path)
{
    char *b = vox_read(path), *s = b, *e;
    lines.n = 0;
    while (s && *s) {
        e = strchr(s, '\n');
        if (e) *e = 0;
        if (*s && s[strlen(s) - 1] == '\r') s[strlen(s) - 1] = 0;
        insert(lines.n, s);
        s = e ? e + 1 : NULL;
    }
    free(b);
}

static int store(const char *path)
{
    char tmp[1200], dir[1200], *p;
    FILE *f;
    int i;
    snprintf(dir, sizeof dir, "%s", path);
    for (p = dir + 1; (p = strchr(p, '/')); p++) { *p = 0; mkdir(dir, 0755); *p = '/'; }
    snprintf(tmp, sizeof tmp, "%s.new", path);
    if (!(f = fopen(tmp, "w"))) { fprintf(stderr, "%s could not be written: %s\n", path, strerror(errno)); return 1; }
    for (i = 0; i < lines.n; i++) fprintf(f, "%s\n", lines.l[i]);
    if (fclose(f) || rename(tmp, path)) { fprintf(stderr, "%s could not be written: %s\n", path, strerror(errno)); return 1; }
    return 0;
}

static int is_header(const char *l) { while (*l == ' ' || *l == '\t') l++; return *l == '['; }

static int find_section(const char *kind, const char *name)      /* the line of its header, or -1 */
{
    char want[200];
    int i;
    snprintf(want, sizeof want, name ? "[%s:%s]" : "[%s]", kind, name);
    for (i = 0; i < lines.n; i++) {
        const char *l = lines.l[i];
        char have[400];
        int n = 0;
        if (!is_header(l)) continue;
        for (; *l && n < 399; l++) {     /* blanks round the colon and the brackets mean nothing */
            if ((*l == ' ' || *l == '\t') && (!n || have[n - 1] == '[' || have[n - 1] == ':' || l[1] == ' ' || l[1] == ':' || l[1] == ']' || !l[1])) continue;
            have[n++] = *l;
        }
        have[n] = 0;
        if (!strcasecmp(have, want)) return i;
    }
    return -1;
}

static int end_of(int at) { for (at++; at < lines.n && !is_header(lines.l[at]); at++) ; return at; }

static int find_key(int at, const char *key)
{
    int i, e = end_of(at);
    for (i = at + 1; i < e; i++) {
        const char *l = lines.l[i];
        size_t n = strlen(key);
        while (*l == ' ' || *l == '\t') l++;
        if (!strncasecmp(l, key, n)) { l += n; while (*l == ' ' || *l == '\t') l++; if (*l == '=') return i; }
    }
    return -1;
}

static void set(const char *kind, const char *name, const char *key, const char *value)     /* value NULL: take it out */
{
    int at = find_section(kind, name), k;
    char *l;
    if (at < 0) {
        char head[200];
        if (!value) return;
        snprintf(head, sizeof head, name ? "[%s:%s]" : "[%s]", kind, name);
        if (lines.n && *lines.l[lines.n - 1]) insert(lines.n, "");
        insert(lines.n, head);
        at = lines.n - 1;
    }
    k = find_key(at, key);
    if (k >= 0) take_out(k, 1);
    if (!value) return;
    if (k < 0) { k = end_of(at); while (k > at + 1 && !*lines.l[k - 1]) k--; }
    need(asprintf(&l, "%s=%s", key, value) < 0 ? NULL : l);
    insert(k, l);
    free(l);
}

static const char *get(const char *kind, const char *name, const char *key)
{
    int at = find_section(kind, name), k = at < 0 ? -1 : find_key(at, key);
    const char *v = k < 0 ? "" : strchr(lines.l[k], '=') + 1;
    while (*v == ' ' || *v == '\t') v++;
    return v;
}

/* ------------------------------------------------------------- the voices */

static const Vox *built_in(const char *name)
{
    const Vox *b;
    int n, i;
    vox_list(NULL, &b, &n);
    for (i = 0; i < n; i++) if (!strcasecmp(b[i].token, name) || !strcasecmp(b[i].name, name)) return &b[i];
    return NULL;
}

static const Vox *any(const char *name)
{
    int n, i;
    const Vox *v = vox_list(&n, NULL, NULL);
    for (i = 0; i < n; i++) if (!strcasecmp(v[i].token, name) || !strcasecmp(v[i].name, name)) return &v[i];
    return built_in(name);
}

static void tell(const Vox *v)
{
    int i;
    printf("%s speaks %s", v->own ? v->token : v->name, v->code);
    if (v->own) printf(", through %s", v->speaker);
    if (v->own && strcmp(v->token, v->name)) printf(", and is listed as %s", v->name);
    printf(".\n");
    if (v->rate >= 0) printf("  Rate %d words a minute\n", v->rate);
    if (v->pitch >= 0) printf("  Pitch %d hertz\n", v->pitch);
    if (v->volume != 100) printf("  Volume %d percent\n", v->volume);
    if (v->rate_reach > 0) printf("  RateReach %g: the rate slider ends at %g times the voice's own rate\n", v->rate_reach, v->rate_reach);
    if (v->pitch_reach > 0) printf("  PitchReach %g: the pitch slider ends at %g times the voice's own pitch\n", v->pitch_reach, v->pitch_reach);
    if (*v->prefix) printf("  Prefix %s\n", v->prefix);
    for (i = 0; i < v->nwords; i++) printf("  Word %s is said as %s\n", v->words[i].from, *v->words[i].to ? v->words[i].to : "nothing");
}

static int is_changed(const Vox *v)
{
    return v->own || v->rate >= 0 || v->pitch >= 0 || v->volume != 100 || v->rate_reach > 0 || v->pitch_reach > 0 || *v->prefix || v->nwords;
}

static int list(void)
{
    int n, nb, i, one = 0;
    const Vox *b, *v = vox_list(&n, &b, &nb);
    if (!vox_folder()) { fprintf(stderr, "%s.\n", vox_missing); return 1; }
    for (i = 0; i < n; i++) if (is_changed(&v[i])) { tell(&v[i]); one = 1; }
    if (!one) puts("There are no voices of your own yet. This makes one:\n  infovox330-voices add \"Slow Larry\" Larry\n  infovox330-voices set \"Slow Larry\" Rate 110");
    printf("%s", n && v[0].own ? "Only these are offered to screen readers. The engine's own voices, to build on:" : "The engine's own voices:");
    for (i = 0; i < nb; i++) printf("%s %s", i ? "," : "", b[i].token);
    puts(".");
    return 0;
}

/* What a setting may hold; the words written to the file go to out. */
static int check(const char *key, const char *value, char *out, size_t size)      /* value NULL: is there such a setting? */
{
    static const struct { const char *name; int least, most; } numbers[] = { { "Rate", 1, 1000 }, { "Pitch", 1, 1000 }, { "Volume", 0, 200 } };
    static const char *const all[] = { "Rate", "Pitch", "Volume", "RateReach", "PitchReach", "Prefix", "Language", "Gender", "Age", "Base", "DisplayName", NULL };
    size_t i;
    char *end;
    for (i = 0; all[i] && strcasecmp(all[i], key); i++) ;
    if (!all[i]) {
        fprintf(stderr, "There is no setting called %s. They are Rate, Pitch, Volume, RateReach, PitchReach, Prefix, Language, Gender, Age, Base and DisplayName.\n", key);
        return -1;
    }
    if (!value) return 0;
    snprintf(out, size, "%s", value);
    for (i = 0; i < 3; i++) if (!strcasecmp(key, numbers[i].name)) {
        long v = strtol(value, &end, 10);
        if (!*value || *end || v < numbers[i].least || v > numbers[i].most) {
            fprintf(stderr, "%s is a number from %d to %d, or default.\n", numbers[i].name, numbers[i].least, numbers[i].most);
            return -1;
        }
        return 0;
    }
    if (!strcasecmp(key, "RateReach") || !strcasecmp(key, "PitchReach")) {
        double v = strtod(value, &end);
        if (!*value || *end || v < 0 || v > 20 || (v > 0 && v < 1)) {
            fprintf(stderr, "%s is a number from 1 to 20, or 0 for as far as the engine goes.\n", key);
            return -1;
        }
    } else if (!strcasecmp(key, "Language")) {
        const char *c = vox_code(value);
        if (!c) { fputs("Language is a code such as en-GB, or the number that Windows uses for it, such as 809.\n", stderr); return -1; }
        snprintf(out, size, "%s", c);
    } else if (!strcasecmp(key, "Gender")) {
        if (strcasecmp(value, "Male") && strcasecmp(value, "Female")) { fputs("Gender is Male or Female.\n", stderr); return -1; }
    } else if (!strcasecmp(key, "Age")) {
        if (strcasecmp(value, "Child") && strcasecmp(value, "Adult") && strcasecmp(value, "Senior")) { fputs("Age is Child, Adult or Senior.\n", stderr); return -1; }
    } else if (!strcasecmp(key, "Base")) {
        const Vox *b = built_in(value);
        if (!b) { fprintf(stderr, "There is no voice called %s to speak through.\n", value); return -1; }
        snprintf(out, size, "%s", b->speaker);
    }
    return 0;
}

static int good_name(const char *name)
{
    if (!*name || strlen(name) > 100 || strpbrk(name, "\\/[]=:\t\n")) {
        fputs("A name must not be empty, and has none of these signs: \\ / [ ] = :\n", stderr);
        return 0;
    }
    return 1;
}

/* the section a voice's settings stand in */
static const char *kind_of(const char *name, char *token, size_t size)
{
    const Vox *v = any(name);
    if (v) snprintf(token, size, "%s", v->token);
    else snprintf(token, size, "%s", name);
    if (find_section(custom, token) >= 0 || (v && v->own)) return custom;
    return v ? built : NULL;
}

/* words of a voice: "from<tab>to|from<tab>to" */
static void set_word(const char *kind, const char *token, const char *from, const char *to)
{
    char *old = need(strdup(get(kind, token, "Substitutions"))), *save = NULL, *item, *new = need(calloc(1, strlen(old) + strlen(from) + strlen(to) + 4));
    for (item = strtok_r(old, "|", &save); item; item = strtok_r(NULL, "|", &save)) {
        size_t n = strcspn(item, "\t");
        if (n == strlen(from) && !strncasecmp(item, from, n)) continue;
        if (*new) strcat(new, "|");
        strcat(new, item);
    }
    if (*to) {
        if (*new) strcat(new, "|");
        strcat(strcat(strcat(new, from), "\t"), to);
    }
    set(kind, token, "Substitutions", *new ? new : NULL);
    free(old);
    free(new);
}

/* another command of this package: it lies beside this one */
static int run(char *const *args)
{
    char path[2048];
    ssize_t n = readlink("/proc/self/exe", path, sizeof path - 64);
    int status = 0;
    pid_t p;
    path[n > 0 ? n : 0] = 0;
    strcpy(strrchr(path, '/') ? strrchr(path, '/') + 1 : path, args[0]);
    fflush(stdout);
    p = fork();
    if (!p) { execv(path, args); perror(path); _exit(127); }
    if (p < 0 || waitpid(p, &status, 0) < 0) return 1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

/* takes over the settings file of the Windows version */
static int import(const char *path)
{
    Lines own = lines, theirs;
    char *section = need(strdup("")), *left = need(strdup(""));
    int i, voices = 0;
    lines.l = NULL;
    load(path);
    theirs = lines;
    lines = own;
    if (!theirs.n) { fprintf(stderr, "%s is empty or can't be read.\n", path); return 1; }
    for (i = 0; i < theirs.n; i++) {
        char *l = theirs.l[i], *eq, *name;
        while (*l == ' ' || *l == '\t') l++;
        if (*l == '[') {
            free(section);
            section = need(strdup(l + 1));
            section[strcspn(section, "]")] = 0;
            if (!strncasecmp(section, "CustomVoice:", 12) || !strncasecmp(section, "Voice:", 6)) voices++;
            continue;
        }
        if (!*l || *l == ';' || *l == '#' || !(eq = strchr(l, '='))) continue;
        *eq++ = 0;
        name = strchr(section, ':');
        if (name) {
            char kind[32];
            snprintf(kind, sizeof kind, "%.*s", (int)(name - section), section);
            if (!strcasecmp(kind, custom) || !strcasecmp(kind, built)) set(!strcasecmp(kind, custom) ? custom : built, name + 1, l, *eq ? eq : NULL);
        } else if (!strcasecmp(section, "Settings")) {
            int yes = !strcmp(eq, "1") || !strcasecmp(eq, "yes") || !strcasecmp(eq, "true") || !strcasecmp(eq, "on");
            static char module[] = "sd_infovox330", say[] = "--settings", system[] = "--system", on[] = "yes", off[] = "no";
            char *args[7];
            int k = 0;
            args[k++] = module;
            args[k++] = say;
            if (everybody) args[k++] = system;
            args[k++] = l;
            args[k++] = !strcasecmp(l, "RealTime") ? eq : yes ? on : off;
            args[k] = NULL;
            if (!strcasecmp(l, "HideBuiltInVoices")) set("Settings", NULL, "HideBuiltInVoices", yes ? "1" : NULL);
            else if (!strcasecmp(l, "ControlTags") || !strcasecmp(l, "SetEngineVolume") || !strcasecmp(l, "RealTime")) run(args);
            else if (*eq && (strcasecmp(l, "SoftwareVolume") || !yes)) {
                char *more;
                need(asprintf(&more, "%s%s%s", left, *left ? ", " : "", l) < 0 ? NULL : more);
                free(left);
                left = more;
            }
        }
    }
    if (store(vox_file(everybody))) return 1;
    printf("The settings of %d voice%s are taken over from %s.\n", voices, voices == 1 ? "" : "s", path);
    if (*left) printf("These have no meaning on Linux and were left out: %s.\n", left);
    free(section);
    free(left);
    return 0;
}

static int help(void)
{
    puts("infovox330-voices                             lists your own voices and what you changed\n"
         "infovox330-voices add NAME VOICE              makes a voice that speaks through VOICE, Larry for example\n"
         "infovox330-voices set NAME SETTING VALUE      changes one of its settings; the value default puts it back\n"
         "infovox330-voices word NAME WORD SAY          says WORD as SAY; without SAY, as before\n"
         "infovox330-voices show NAME                   tells about one voice\n"
         "infovox330-voices say NAME [TEXT]             speaks with it, so that you can hear it\n"
         "infovox330-voices rename NAME NEWNAME\n"
         "infovox330-voices remove NAME                 takes it away; an engine's own voice is as it was at first\n"
         "infovox330-voices only-mine yes               offers only your own voices to screen readers; no offers all\n"
         "infovox330-voices import FILE                 takes over config.ini of the Windows version\n"
         "The settings are Rate in words a minute, Pitch in hertz, Volume in percent up to 200, RateReach and\n"
         "PitchReach, how many times its own rate or pitch the voice reaches at the end of a slider, 0 for as far\n"
         "as the engine goes, Prefix, engine tags before every text, Language, Gender and Age, what the voice says\n"
         "about itself, Base, the voice it speaks through, and DisplayName, the name that is listed.\n"
         "Rate and Pitch and the rest can be set for the engine's own voices too: infovox330-voices set Lucy Pitch 180\n"
         "With --system as the first word it is for everybody on this computer; that needs sudo.");
    return 0;
}

int main(int argc, char **argv)
{
    const char *what, *path, *kind;
    char token[128], value[4096] = "", clean[4096];
    int i = 1, k;
    if (i < argc && !strcmp(argv[i], "--system")) { everybody = 1; i++; }
    argc -= i;
    argv += i;
    if (!argc) return list();
    what = argv[0];
    if (!strcmp(what, "--help") || !strcmp(what, "-h") || !strcmp(what, "help")) return help();
    if (!vox_folder()) { fprintf(stderr, "%s.\n", vox_missing); return 1; }
    path = vox_file(everybody);
    load(path);
    if (!strcmp(what, "only-mine") && argc == 2) {
        int yes = !strcasecmp(argv[1], "yes"), n, own = 0;
        const Vox *v = vox_list(&n, NULL, NULL);
        if (!yes && strcasecmp(argv[1], "no")) return complain("%s: say yes or no.", argv[1]);
        for (k = 0; k < n; k++) own += v[k].own;
        set("Settings", NULL, "HideBuiltInVoices", yes ? "1" : "0");
        if (store(path)) return 1;
        puts(!yes ? "All voices are offered." : own ? "Only your own voices are offered." : "Only your own voices are offered, as soon as you make one. Until then it is all of them.");
        return 0;
    }
    if (!strcmp(what, "import") && argc == 2) return import(argv[1]);
    if (argc < 2) { help(); return 2; }
    if (!strcmp(what, "add")) {
        const Vox *b = argc == 3 ? built_in(argv[2]) : NULL;
        if (argc != 3) return complain("%s", "Say its name and the voice it speaks through: infovox330-voices add \"Slow Larry\" Larry");
        if (!good_name(argv[1])) return 2;
        if (!b) return complain("There is no voice called %s to speak through.", argv[2]);
        if (any(argv[1]) || find_section(custom, argv[1]) >= 0) return complain("There is a voice called %s already.", argv[1]);
        set(custom, argv[1], "Base", b->speaker);
        if (store(path)) return 1;
        printf("%s is a voice now. It speaks through %s and is in the list of your screen reader when that asks for it again.\n", argv[1], b->speaker);
        return 0;
    }
    if (!(kind = kind_of(argv[1], token, sizeof token))) return complain("There is no voice called %s.", argv[1]);
    if (!strcmp(what, "show") && argc == 2) {
        const Vox *v = any(token);
        if (!v) return complain("%s can't speak: the voice it is built on is not here.", token);
        tell(v);
        return 0;
    }
    if (!strcmp(what, "say")) {
        const Vox *v = any(token);
        static char say[] = "infovox330-say", dash_v[] = "-v";
        char *args[] = { say, dash_v, NULL, value, NULL };
        if (!v) return complain("%s can't speak: the voice it is built on is not here.", token);
        args[2] = need(strdup(v->name));
        for (k = 2; k < argc; k++) snprintf(value + strlen(value), sizeof value - strlen(value), "%s%s", k > 2 ? " " : "", argv[k]);
        if (!*value) strcpy(value, "The quick brown fox jumps over the lazy dog. One, two, three.");
        return run(args);
    }
    if (!strcmp(what, "set") && argc >= 4) {
        const char *key = argv[2];
        static const char *const own_only[] = { "Base", "DisplayName", "Language", "Gender", "Age", NULL };
        int back = argc == 4 && !strcasecmp(argv[3], "default");
        for (k = 0; kind == built && own_only[k]; k++)
            if (!strcasecmp(key, own_only[k])) { fprintf(stderr, "%s is one of the engine's own voices: %s can be set only for a voice that you made.\n", token, own_only[k]); return 2; }
        if (back && !strcasecmp(key, "Base")) return complain("%s", "A voice needs one to speak through.");
        for (k = 3; k < argc; k++) snprintf(value + strlen(value), sizeof value - strlen(value), "%s%s", k > 3 ? " " : "", argv[k]);
        if (check(key, back ? NULL : value, clean, sizeof clean)) return 2;
        set(kind, token, key, back ? NULL : clean);
    } else if (!strcmp(what, "word") && (argc == 3 || argc >= 4)) {
        for (k = 3; k < argc; k++) snprintf(value + strlen(value), sizeof value - strlen(value), "%s%s", k > 3 ? " " : "", argv[k]);
        if (!*argv[2] || strpbrk(argv[2], " \t|") || strpbrk(value, "\t|")) return complain("%s", "A pronunciation is for one whole word, and neither side has the sign | in it.");
        set_word(kind, token, argv[2], value);
    } else if (!strcmp(what, "rename") && argc == 3) {
        char head[200];
        if (kind != custom) return complain("%s is one of the engine's own voices and keeps its name. Make a voice of your own that speaks through it.", token);
        if (!good_name(argv[2])) return 2;
        if (strcasecmp(argv[2], token) && any(argv[2])) return complain("There is a voice called %s already.", argv[2]);
        if ((k = find_section(custom, token)) < 0) return complain("%s stands in the file for everybody: infovox330-voices --system rename ...", token);
        snprintf(head, sizeof head, "[%s:%s]", custom, argv[2]);
        lines.l[k] = need(strdup(head));
        set(custom, argv[2], "DisplayName", NULL);
        if (store(path)) return 1;
        printf("%s is called %s now. Programs that were set to %s have to be told.\n", token, argv[2], token);
        return 0;
    } else if (!strcmp(what, "remove") && argc == 2) {
        if ((k = find_section(kind, token)) < 0) {
            if (kind == custom) return complain("%s stands in the file for everybody: infovox330-voices --system remove ...", token);
            printf("%s is as it was at first.\n", token);
            return 0;
        }
        take_out(k, end_of(k) - k);
        if (store(path)) return 1;
        printf(kind == custom ? "%s is no longer a voice.\n" : "%s is as it was at first.\n", token);
        return 0;
    } else { help(); return 2; }
    if (store(path)) return 1;
    {
        const Vox *v = any(token);
        if (v) tell(v);
        else printf("%s is changed.\n", token);
    }
    return 0;
}
