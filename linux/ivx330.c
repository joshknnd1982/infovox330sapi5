/* SPDX-License-Identifier: MIT
 * ivx330.c: speaks with the engine of Infovox 330.
 *
 * The engine is a SAPI 4 engine of 2002. It is reached the way the Windows
 * version of this project reaches it (src/ivx_engine.cpp): infovox_host.dll
 * loads it and gives its list of voices, and it hands its sound to an audio
 * object of ours. Here no thread and no window stands between: the engine
 * speaks inside our own call and gives each piece of sound as it is made.
 *
 * One engine keeps every voice that was used open, so changing back to one
 * takes no time. After a failure the engine is loaded anew. */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ivx330.h"
#include "winload.h"

typedef uint32_t u32;
typedef void *Obj;
#define STD static WL_STDCALL

/* a method of one of the engine's objects, by its place in the table */
#define CALL(o, i, types, ...) (((int (__attribute__((stdcall)) *) types)(*(void ***)(o))[i])(o, ##__VA_ARGS__))

typedef struct { u32 a[4]; } Guid;
static const Guid
    IID_Unknown      = { { 0x00000000, 0x00000000, 0x000000c0, 0x46000000 } },
    IID_Audio        = { { 0xf546b340, 0x11cdc743, 0xaa00e580, 0x504b3e00 } },
    IID_AudioDest    = { { 0x2ec34da0, 0x11cdc743, 0xaa00e580, 0x504b3e00 } },
    IID_Notify       = { { 0xc0fa8f40, 0x101b4a46, 0xaa001a93, 0x4fba4700 } },
    IID_BufNotify    = { { 0xe4963d40, 0x11cdc743, 0xaa00e580, 0x504b3e00 } },
    IID_Attributes   = { { 0x1287a280, 0x101b4a47, 0xaa001a93, 0x4fba4700 } };
#define FAILED_NO_FORMAT ((int)0x8004021b)
#define E_NOINTERFACE ((int)0x80004002)
#define ORIGIN 2147483647u               /* the mark that every text starts with */
#define ROOM_MOST 64000

typedef struct {
    const void *audio, *dest;            /* two tables: this is an IAudio, and 4 bytes on an IAudioDest */
    Guid mode;
    Obj central, attrs, notify;
    IvxRange speed, pitch;
    uint8_t format[18];
    int has_format, claimed, room, stopped;
    int64_t written;
    int later[64];                       /* what the engine is told once it has returned */
    int nlater;
} Voice;

static Voice *voices[64];
static int nvoices, room_size = 2048, opened;
static Obj list;                         /* the engine's list of voices */
static char folder_of[1024];
static uint8_t (*modes)[16];
static int nmodes;

/* the text being spoken */
static Voice *now;
static const IvxSink *sink;
static int stopping, have_origin;
static int64_t origin;

const char *ivx_error(void) { return wl_error(); }

static int same(const Guid *a, const Guid *b) { return !memcmp(a, b, 16); }
static Voice *of_dest(Obj o) { return (Voice *)(void *)((char *)o - offsetof(Voice, dest)); }

static void tell_later(Voice *v, int what)
{
    if (v->nlater < 64) v->later[v->nlater++] = what;
}

/* ----------------------------------------------------- IAudio, IAudioDest */

STD u32 AddRef(Obj o) { (void)o; return 2; }
STD u32 Release(Obj o) { (void)o; return 1; }
STD int AudioQuery(Obj o, const Guid *want, Obj *out)
{
    Voice *v = o;
    *out = same(want, &IID_Unknown) || same(want, &IID_Audio) ? (Obj)v : same(want, &IID_AudioDest) ? (Obj)&v->dest : NULL;
    return *out ? 0 : E_NOINTERFACE;
}
STD int DestQuery(Obj o, const Guid *want, Obj *out) { return AudioQuery(of_dest(o), want, out); }
STD int Fine0(Voice *v) { return v->has_format ? 0 : FAILED_NO_FORMAT; }
STD int Fine2(Voice *v, u32 a, u32 b) { (void)a; (void)b; return v->has_format ? 0 : FAILED_NO_FORMAT; }
STD int LevelGet(Voice *v, u32 *p) { if (!v->has_format) return FAILED_NO_FORMAT; *p = 0xffffffff; return 0; }
STD int LevelSet(Voice *v, u32 p) { (void)p; return v->has_format ? 0 : FAILED_NO_FORMAT; }
STD int PassNotify(Voice *v, Obj notify, Guid iid) { (void)iid; v->notify = notify; return 0; }
STD int PosnGet(Voice *v, int64_t *p) { if (!v->has_format) return FAILED_NO_FORMAT; *p = v->written; return 0; }
STD int Claim(Voice *v)
{
    if (!v->has_format) return FAILED_NO_FORMAT;
    if (v->claimed) return (int)0x80040202;
    v->claimed = 1;
    tell_later(v, 4);                    /* AudioStart */
    return 0;
}
STD int UnClaim(Voice *v)
{
    if (!v->has_format) return FAILED_NO_FORMAT;
    if (!v->claimed) return (int)0x8004021e;
    v->claimed = 0;
    tell_later(v, 3);                    /* AudioStop: everything is taken already */
    return 0;
}
/* It has to say no while no format is set: then the engine chooses its own. */
STD int FormatGet(Voice *v, u32 *data)
{
    void *copy;
    data[0] = data[1] = 0;
    if (!v->has_format) return FAILED_NO_FORMAT;
    copy = wl_alloc(18);
    memcpy(copy, v->format, 18);
    data[0] = (u32)(uintptr_t)copy;
    data[1] = 18;
    return 0;
}
STD int FormatSet(Voice *v, const uint8_t *data, u32 size)
{
    memset(v->format, 0, sizeof v->format);
    memcpy(v->format, data, size < 18 ? size : 18);
    v->has_format = 1;
    return 0;
}
STD int FreeSpace(Obj o, u32 *bytes, int *eof)
{
    Voice *v = of_dest(o);
    if (sink && *sink->stop) stopping = 1;
    *bytes = stopping ? 0 : (u32)v->room;
    if (eof) *eof = 0;
    return 0;
}
STD int DataSet(Obj o, const short *pcm, u32 bytes)
{
    Voice *v = of_dest(o);
    v->written += bytes;
    v->room = bytes < (u32)v->room ? v->room - (int)bytes : 0;
    if (!sink || v != now) return 0;
    if (!stopping && (*sink->stop || sink->sound(sink->user, pcm, (int)(bytes / 2)))) stopping = 1;
    return 0;
}
/* The engine puts marks of its own here, and wants to hear of each at once. */
STD int DestMark(Obj o, u32 id)
{
    Voice *v = of_dest(o);
    if (v->notify) CALL(v->notify, 6, (Obj, u32, int), id, 0);
    return 0;
}
static const void *const audio_table[] = {
    AudioQuery, AddRef, Release, Fine0 /* Flush */, LevelGet, LevelSet, PassNotify, PosnGet, Claim, UnClaim,
    Fine0 /* Start */, Fine0 /* Stop */, PosnGet /* TotalGet */, Fine2 /* ToFileTime */, FormatGet, FormatSet };
static const void *const dest_table[] = { DestQuery, AddRef, Release, FreeSpace, DataSet, DestMark };

/* --------------------------------------- what the engine tells about a text */

STD int NotifyQuery(Obj o, const Guid *want, Obj *out)
{
    *out = same(want, &IID_Unknown) || same(want, &IID_Notify) ? o : NULL;
    return *out ? 0 : E_NOINTERFACE;
}
STD int AttribChanged(Obj o, u32 which) { (void)o; (void)which; return 0; }
STD int AudioStarted(Obj o, int64_t at) { (void)o; (void)at; return 0; }
STD int AudioStopped(Obj o, int64_t at) { (void)o; (void)at; if (now) now->stopped = 1; return 0; }
STD int Visual(Obj o, int64_t at, u32 a, u32 b, u32 c, void *mouth) { (void)o; (void)at; (void)a; (void)b; (void)c; (void)mouth; return 0; }
static const void *const notify_table[] = { NotifyQuery, AddRef, Release, AttribChanged, AudioStarted, AudioStopped, Visual };
static const void *notify_object[1] = { notify_table };

STD int BufQuery(Obj o, const Guid *want, Obj *out)
{
    *out = same(want, &IID_Unknown) || same(want, &IID_BufNotify) ? o : NULL;
    return *out ? 0 : E_NOINTERFACE;
}
STD int TextDone(Obj o, int64_t at, u32 flags) { (void)o; (void)at; (void)flags; return 0; }
STD int TextStarted(Obj o, int64_t at) { (void)o; (void)at; return 0; }
/* The engine's clock runs on from text to text and is not our count of bytes,
 * but it is the same clock for every mark: the first one shows the difference. */
STD int TextMark(Obj o, int64_t at, u32 number)
{
    (void)o;
    if (!now || !sink || stopping) return 0;
    if (number == ORIGIN) {
        origin = at;
        have_origin = 1;
    } else
        sink->mark(sink->user, number, have_origin && at > origin ? (long)((at - origin) / 2) : 0);
    return 0;
}
STD int WordPosition(Obj o, int64_t at, u32 where) { (void)o; (void)at; (void)where; return 0; }
static const void *const buf_table[] = { BufQuery, AddRef, Release, TextDone, TextStarted, TextMark, WordPosition };
static const void *buf_object[1] = { buf_table };

/* ----------------------------------------------------------------- engine */

static uint16_t *wide(const char *s)
{
    uint16_t *w = wl_alloc((u32)strlen(s) * 2 + 2);
    int i;
    for (i = 0; s[i]; i++) w[i] = (uint8_t)s[i];
    return w;
}

struct Open { int rc; };
static void open_engine(void *arg)
{
    typedef int (*Init)(const uint16_t *, const uint16_t *);     /* both cdecl */
    typedef int (*Enumerator)(Obj *);
    struct Open *o = arg;
    void *host = wl_load("C:\\infovox\\infovox_host.dll");
    Init init = host ? (Init)wl_symbol(host, "IVX_Init") : NULL;
    Enumerator create = host ? (Enumerator)wl_symbol(host, "IVX_CreateEnumerator") : NULL;
    uint8_t *mode;
    u32 got;
    o->rc = -1;
    if (!init || !create) return;
    o->rc = -2;
    if (init(wide("C:\\infovox\\Ivx330\\Ivx330nt.dll"), wide("C:\\infovox\\Voices Ivx330")) || create(&list) || !list) return;
    CALL(list, 5, (Obj));                /* Reset */
    mode = wl_alloc(2800);
    nmodes = 0;
    for (;;) {
        void *p;
        got = 0;
        if (CALL(list, 3, (Obj, u32, void *, u32 *), 1, mode, &got) || !got) break;
        if (!(p = realloc(modes, (size_t)(nmodes + 1) * sizeof *modes))) break;
        modes = p;
        memcpy(modes[nmodes++], mode + 1064, 16);
    }
    wl_free(mode);
    o->rc = nmodes ? 0 : -3;
}

static int start(char *err, int size)
{
    struct Open o = { -1 };
    if (wl_run(open_engine, &o)) { snprintf(err, (size_t)size, "%s", wl_error()); return -1; }
    if (o.rc) {
        snprintf(err, (size_t)size, "%s", o.rc == -1 ? "infovox_host.dll could not be loaded"
                 : o.rc == -2 ? "Ivx330nt.dll did not start" : "the engine lists no voices");
        return -1;
    }
    opened = 1;
    return 0;
}

int ivx_open(const char *folder, char *err, int size)
{
    const char *r = getenv("INFOVOX330_ROOM");           /* for the tests: bytes of sound in one piece */
    if (r && atoi(r) >= 256 && atoi(r) <= ROOM_MOST) room_size = atoi(r) & ~1;
    snprintf(folder_of, sizeof folder_of, "%s", folder);
    if (wl_folder(folder)) { snprintf(err, (size_t)size, "%s can't be read", folder); return -1; }
    return start(err, size);
}

/* After a failure: everything of the old engine is left where it is, and a new
 * one is loaded beside it. Not without end, for each costs some memory. */
static int start_again(void)
{
    static int times;
    char err[256];
    fprintf(stderr, "sd_infovox330: %s; the engine is started again\n", wl_error());
    if (++times > 20) { fprintf(stderr, "sd_infovox330: it failed too often\n"); exit(1); }
    wl_forget();
    memset(voices, 0, sizeof voices);
    nvoices = 0;
    opened = 0;
    if (!start(err, sizeof err)) return 0;
    fprintf(stderr, "sd_infovox330: %s\n", err);
    exit(1);                             /* Speech Dispatcher then uses another voice */
}

static void read_range(Obj attrs, int get, u32 low, u32 high, int back, IvxRange *r)
{
    u32 own = 0, a = 0, b = 0;
    CALL(attrs, get, (Obj, u32 *), &own);
    CALL(attrs, get + 1, (Obj, u32), low);
    CALL(attrs, get, (Obj, u32 *), &a);
    CALL(attrs, get + 1, (Obj, u32), high);
    CALL(attrs, get, (Obj, u32 *), &b);
    CALL(attrs, get + 1, (Obj, u32), own);
    r->min = (int)a;
    r->max = (int)b - back;              /* as on Windows: at its very highest value the engine acts otherwise */
    r->own = (int)own < r->min ? r->min : (int)own > r->max ? r->max : (int)own;
}

struct Pick { const uint8_t *guid; int index; };
static void open_voice(void *arg)
{
    struct Pick *p = arg;
    Voice *v = calloc(1, sizeof *v);
    u32 key;
    p->index = -1;
    if (!v || nvoices == 64) { free(v); return; }
    v->audio = audio_table;
    v->dest = dest_table;
    v->room = room_size;
    memcpy(&v->mode, p->guid, 16);
    if (CALL(list, 7, (Obj, Guid, Obj *, Obj), v->mode, &v->central, v) || !v->central) return;
    CALL(v->central, 12, (Obj, Obj, Guid, u32 *), notify_object, IID_Notify, &key);
    if (CALL(v->central, 0, (Obj, const Guid *, Obj *), &IID_Attributes, &v->attrs) || !v->attrs) return;
    read_range(v->attrs, 7, 0, 0xffffffff, 1, &v->speed);
    read_range(v->attrs, 3, 0, 0xffff, 0, &v->pitch);
    voices[nvoices] = v;
    p->index = nvoices++;
}

int ivx_voice(const uint8_t *guid)
{
    struct Pick p = { guid, -1 };
    int i;
    for (i = 0; i < nvoices; i++) if (!memcmp(&voices[i]->mode, guid, 16)) return i;
    for (i = 0; i < nmodes; i++) if (!memcmp(modes[i], guid, 16)) break;
    if (!opened || i == nmodes) return -1;
    if (wl_run(open_voice, &p)) { start_again(); return -1; }
    return p.index;
}

void ivx_ranges(int voice, IvxRange *speed, IvxRange *pitch)
{
    *speed = voices[voice]->speed;
    *pitch = voices[voice]->pitch;
}

struct Say { Voice *v; const uint16_t *text; int n, speed, pitch, volume, realtime, rc; };
static void say(void *arg)
{
    struct Say *s = arg;
    Voice *v = s->v;
    int idle = 0, reset = 0, i;
    int64_t seen = -1;
    if (s->speed >= 0) CALL(v->attrs, 8, (Obj, u32), (u32)s->speed);
    if (s->pitch >= 0) CALL(v->attrs, 4, (Obj, u32), (u32)s->pitch);
    if (s->volume >= 0) CALL(v->attrs, 10, (Obj, u32), (u32)s->volume | (u32)s->volume << 16);
    if (s->realtime >= 0) CALL(v->attrs, 6, (Obj, u32), (u32)s->realtime);
    v->stopped = 0;
    v->room = room_size;
    s->rc = CALL(v->central, 7, (Obj, u32, u32, const void *, u32, Obj, Guid),
                 0, 1, s->text, (u32)(s->n + 1) * 2, buf_object, IID_BufNotify);
    if (s->rc) return;
    while (!v->stopped || v->nlater) {
        if (v->nlater) {
            int what[64], n = v->nlater;
            for (i = 0; i < n; i++) what[i] = v->later[i];
            v->nlater = 0;
            for (i = 0; i < n; i++) {
                if (what[i] == 4) CALL(v->notify, 4, (Obj));
                else CALL(v->notify, 3, (Obj, u32), 0);
            }
        } else if (stopping && !reset) {
            reset = 1;
            CALL(v->central, 11, (Obj)); /* AudioReset */
        } else if (v->claimed && v->room < room_size && !stopping) {
            v->room = room_size;
            CALL(v->notify, 5, (Obj, u32, int), (u32)room_size, 0);
        } else {
            idle += wl_timers() ? 1 : 100;
            if (v->written == seen && idle > 100000) {
                s->rc = -1;              /* it neither speaks nor ends */
                return;
            }
        }
        if (v->written != seen) { seen = v->written; idle = 0; }
    }
}

int ivx_speak(int voice, const uint16_t *text, int n, int speed, int pitch, int volume, int realtime, const IvxSink *to)
{
    struct Say s = { voices[voice], NULL, 0, speed, pitch, volume, realtime, 0 };
    static uint16_t *whole;
    static int cap;
    char tag[24];
    int i, k = snprintf(tag, sizeof tag, "\\mrk=%u\\", ORIGIN), rc;
    if (n + k + 1 > cap) {
        uint16_t *p = realloc(whole, (size_t)(n + k + 1) * 4);
        if (!p) return -1;
        whole = p;
        cap = (n + k + 1) * 2;
    }
    for (i = 0; i < k; i++) whole[i] = (uint8_t)tag[i];
    memcpy(whole + k, text, (size_t)n * 2);
    whole[k + n] = 0;
    s.text = whole;
    s.n = k + n;
    now = s.v;
    sink = to;
    stopping = have_origin = 0;
    rc = wl_run(say, &s);
    now = NULL;
    sink = NULL;
    if (rc) { start_again(); return -1; }
    return s.rc ? -1 : 0;
}
