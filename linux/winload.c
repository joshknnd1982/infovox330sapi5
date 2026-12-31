/* SPDX-License-Identifier: MIT
 * winload.c: loads a few 32-bit Windows libraries into a 32-bit Linux program.
 *
 * It maps the library, moves it if its own address is taken, and connects its
 * imports to the functions below. They do what the Windows documentation says
 * for the ways these libraries call them; what has no meaning here (a dialog,
 * the registry, a device) says that it is not there. A function that is not
 * below ends the call from wl_run with an error, and so does a crash inside a
 * library: the program itself goes on.
 *
 * One thread at a time runs Windows code. */
#define _GNU_SOURCE
#include <asm/ldt.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "winload.h"

#if !defined __i386__
#error "This file is for 32-bit x86: gcc -m32"
#endif

typedef uint32_t u32;
typedef uint16_t u16;
typedef unsigned char u8;
#define STD static __attribute__((stdcall, force_align_arg_pointer))
#define CDE static __attribute__((cdecl, force_align_arg_pointer))

/* --------------------------------------------------------------- failures */

static char error_text[256];
static __thread sigjmp_buf *way_back;

const char *wl_error(void) { return error_text; }

static void __attribute__((noreturn, format(printf, 1, 2))) fail(const char *f, ...)
{
    va_list a;
    va_start(a, f);
    vsnprintf(error_text, sizeof error_text, f, a);
    va_end(a);
    if (way_back) siglongjmp(*way_back, 1);
    fprintf(stderr, "%s\n", error_text);
    abort();
}

static void crashed(int sig, siginfo_t *si, void *context)
{
    (void)context;
    if (!way_back) { signal(sig, SIG_DFL); raise(sig); return; }
    snprintf(error_text, sizeof error_text, "the engine stopped with signal %d at address %p", sig, si->si_addr);
    siglongjmp(*way_back, 1);
}

/* ----------------------------------------------------------------- memory */

/* The size is kept in front: HeapSize and HeapReAlloc need it. */
void *wl_alloc(u32 n)
{
    u32 *p = n < 0x70000000 ? calloc(1, (size_t)n + 16) : NULL;
    if (!p) return NULL;
    p[0] = n;
    return p + 4;
}

void wl_free(void *p) { if (p) free((u32 *)p - 4); }

static u32 size_of(const void *p) { return ((const u32 *)p)[-4]; }

static void *resize(void *old, u32 n)
{
    u32 *p, was;
    if (!old) return wl_alloc(n);
    was = size_of(old);
    p = n < 0x70000000 ? realloc((u32 *)old - 4, (size_t)n + 16) : NULL;
    if (!p) return NULL;
    p[0] = n;
    if (n > was) memset((u8 *)(p + 4) + was, 0, n - was);
    return p + 4;
}

/* ------------------------------------------------------------- characters */

/* code page 1252 from 0x80 to 0x9f */
static const u16 high[32] = {
    0x20ac, 0x81, 0x201a, 0x192, 0x201e, 0x2026, 0x2020, 0x2021, 0x2c6, 0x2030, 0x160, 0x2039, 0x152, 0x8d, 0x17d, 0x8f,
    0x90, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x2dc, 0x2122, 0x161, 0x203a, 0x153, 0x9d, 0x17e, 0x178 };

u16 wl_unicode(u8 c) { return c >= 0x80 && c < 0xa0 ? high[c - 0x80] : c; }

static int to_1252(u16 u)                /* -1: it has no such character */
{
    int i;
    if (u < 0x80 || (u >= 0xa0 && u < 0x100)) return u;
    for (i = 0; i < 32; i++) if (high[i] == u) return 0x80 + i;
    return -1;
}

static u8 lower(u8 c)
{
    if ((c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7)) return c + 32;
    return c == 0x8a || c == 0x8c || c == 0x8e ? c + 16 : c == 0x9f ? 0xff : c;
}

static u8 upper(u8 c)
{
    if ((c >= 'a' && c <= 'z') || (c >= 0xe0 && c <= 0xfe && c != 0xf7)) return c - 32;
    return c == 0x9a || c == 0x9c || c == 0x9e ? c - 16 : c == 0xff ? 0x9f : c;
}

static u16 kind_of(int c)                /* what GetStringType calls C1_... */
{
    u16 k = 0;
    if (c < 0) return 0;
    if (lower((u8)c) != c) k |= 1 | 0x100;                               /* a capital letter */
    else if (upper((u8)c) != c || c == 0xaa || c == 0xb5 || c == 0xba || c == 0xdf || c == 0x83) k |= 2 | 0x100;
    else if (c == 0x88) k |= 0x100;
    if ((c >= '0' && c <= '9') || c == 0xb2 || c == 0xb3 || c == 0xb9) k |= 4;
    if ((c >= 9 && c <= 13) || c == ' ' || c == 0xa0) k |= 8;
    if (c == ' ' || c == 9 || c == 0xa0) k |= 0x40;
    if (c < 0x20 || c == 0x7f || c == 0x81 || c == 0x8d || c == 0x8f || c == 0x90 || c == 0x9d) k |= 0x20;
    if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f')) k |= 0x80;
    if (!k && !(c >= 0xbc && c <= 0xbe)) k = 0x10;                       /* every other sign */
    return k;
}

static u32 wide_length(const u16 *s) { u32 n = 0; while (s[n]) n++; return n; }

/* ------------------------------------------------------------------ files */

#define DRIVE "C:\\infovox\\"
static struct Entry { char *win, *here; int folder; } *entries;      /* win: "voices ivx330\am00.ddb" */
static int nentries;

static int add_entry(const char *win, const char *here, int folder)
{
    struct Entry *e = realloc(entries, (size_t)(nentries + 1) * sizeof *entries);
    char *p;
    if (!e) return -1;
    entries = e;
    e += nentries;
    if (!(e->win = strdup(win)) || !(e->here = strdup(here))) return -1;
    for (p = e->win; *p; p++) *p = (char)lower((u8)*p);
    e->folder = folder;
    nentries++;
    return 0;
}

static int list_folder(const char *here, const char *win, int deep)
{
    DIR *d = opendir(here);
    struct dirent *f;
    if (!d) return -1;
    while ((f = readdir(d))) {
        char path[4096], name[512];
        struct stat st;
        if (f->d_name[0] == '.') continue;
        if (snprintf(path, sizeof path, "%s/%s", here, f->d_name) >= (int)sizeof path
            || snprintf(name, sizeof name, "%s%s", win, f->d_name) >= (int)sizeof name || stat(path, &st)) continue;
        add_entry(name, path, S_ISDIR(st.st_mode));
        if (S_ISDIR(st.st_mode) && deep) { strcat(name, "\\"); list_folder(path, name, deep - 1); }
    }
    closedir(d);
    return 0;
}

int wl_folder(const char *folder) { return entries ? 0 : list_folder(folder, "", 1); }

static struct Entry *entry(const char *path)
{
    char want[512];
    size_t n = strlen(DRIVE);
    char *p;
    int i;
    if (!strncasecmp(path, DRIVE, n)) snprintf(want, sizeof want, "%s", path + n);
    else {                               /* a bare name means the engine's own folder */
        const char *last = strrchr(path, '\\');
        if (path[0] == '\\' && path[1] == '\\') return NULL;             /* a device */
        snprintf(want, sizeof want, "Ivx330\\%s", last ? last + 1 : path);
    }
    for (p = want; *p; p++) *p = *p == '/' ? '\\' : (char)lower((u8)*p);
    for (i = 0; i < nentries; i++) if (!strcmp(entries[i].win, want)) return &entries[i];
    return NULL;
}

const char *wl_file(const char *winpath)
{
    struct Entry *e = entry(winpath);
    return e ? e->here : NULL;
}

/* ---------------------------------------------------------------- handles */

enum { H_NONE, H_FILE, H_PAGES, H_OTHER };
static struct Handle { int kind; const u8 *data; void *view; u32 size, pos; time_t time; } *handles;
static int nhandles;
#define NO_HANDLE ((void *)-1)

static void *new_handle(struct Handle h)
{
    int i;
    for (i = 0; i < nhandles && handles[i].kind; i++) ;
    if (i == nhandles) {
        struct Handle *p = realloc(handles, (size_t)(nhandles + 64) * sizeof h);
        if (!p) return NULL;
        memset(p + nhandles, 0, 64 * sizeof h);
        handles = p;
        nhandles += 64;
    }
    handles[i] = h;
    return (void *)(uintptr_t)(0x100 + 4 * i);
}

static struct Handle *handle(void *h, int kind)
{
    u32 i = ((u32)(uintptr_t)h - 0x100) / 4;
    return i < (u32)nhandles && handles[i].kind && (!kind || handles[i].kind == kind) ? &handles[i] : NULL;
}

static u32 last_error;
static u32 bad(u32 error, u32 result) { last_error = error; return result; }

/* Windows counts 100 nanoseconds from the year 1601 */
static void file_time(time_t t, u32 *out)
{
    uint64_t v = ((uint64_t)t + 11644473600ull) * 10000000ull;
    out[0] = (u32)v;
    out[1] = (u32)(v >> 32);
}

static void system_time(time_t t, int local, u16 *out)
{
    struct tm tm;
    if (local) localtime_r(&t, &tm); else gmtime_r(&t, &tm);
    out[0] = (u16)(tm.tm_year + 1900); out[1] = (u16)(tm.tm_mon + 1); out[2] = (u16)tm.tm_wday; out[3] = (u16)tm.tm_mday;
    out[4] = (u16)tm.tm_hour; out[5] = (u16)tm.tm_min; out[6] = (u16)tm.tm_sec; out[7] = 0;
}

/* --------------------------------------------------------------- libraries */

typedef struct { char name[64]; u8 *at; u32 size; } Library;
static Library libraries[32];
static int nlibraries;
static u8 system_library[16];            /* the address stands for kernel32.dll and its like */
typedef int (__attribute__((stdcall)) *Entry3)(void *, u32, void *);
static void *system_function(const char *name);
static void *missing(const char *name);

static u32 at32(const u8 *p) { u32 v; memcpy(&v, p, 4); return v; }
static u32 at16(const u8 *p) { u16 v; memcpy(&v, p, 2); return v; }

static const char *file_part(const char *path)
{
    const char *a = strrchr(path, '\\'), *b = strrchr(path, '/');
    if (b > a) a = b;
    return a ? a + 1 : path;
}

static Library *library(const char *name)
{
    int i;
    char with[80];
    name = file_part(name);
    snprintf(with, sizeof with, "%s%s", name, strchr(name, '.') ? "" : ".dll");
    for (i = 0; i < nlibraries; i++) if (!strcasecmp(libraries[i].name, with)) return &libraries[i];
    return NULL;
}

static Library *library_at(void *at)
{
    int i;
    for (i = 0; i < nlibraries; i++) if (libraries[i].at == at) return &libraries[i];
    return NULL;
}

/* A part of the loaded library that its own header names; NULL when it lies outside. */
static u8 *part(const Library *l, u32 rva, u32 size)
{
    return rva && rva < l->size && size <= l->size - rva ? l->at + rva : NULL;
}

static const u8 *header(const Library *l) { return l->at + at32(l->at + 0x3c); }

static void *exported(const Library *l, const char *name, u32 number)
{
    const u8 *h = header(l), *e = part(l, at32(h + 0x78), 40);
    u32 i, count, names;
    if (!e) return NULL;
    count = at32(e + 20);
    names = at32(e + 24);
    if (name) {
        const u8 *list = part(l, at32(e + 32), names * 4), *ords = part(l, at32(e + 36), names * 2);
        for (i = 0; list && ords && i < names; i++) {
            const char *n = (const char *)part(l, at32(list + 4 * i), 1);
            if (n && !strcmp(n, name)) break;
        }
        if (!list || !ords || i == names) return NULL;
        i = at16(ords + 2 * i);
    } else
        i = number - at32(e + 16);
    if (i >= count || !(h = part(l, at32(e + 28), count * 4)) || !at32(h + 4 * i)) return NULL;
    return part(l, at32(h + 4 * i), 1);
}

static int relocate(const Library *l, u32 delta)
{
    const u8 *h = header(l);
    u32 rva = at32(h + 0xa0), size = at32(h + 0xa4), i, done = 0;
    if (!delta) return 0;
    if (!part(l, rva, size)) return -1;
    while (size - done >= 8) {
        const u8 *block = l->at + rva + done;
        u32 page = at32(block), n = at32(block + 4);
        if (n < 8 || n > size - done) break;
        for (i = 8; i + 1 < n; i += 2) {
            u32 r = at16(block + i);
            u8 *p = part(l, page + (r & 0xfff), 4);
            if (r >> 12 != 3) continue;
            if (!p) return -1;
            *(u32 *)(void *)p += delta;
        }
        done += n;
    }
    return 0;
}

static int import(const Library *l)
{
    const u8 *d = part(l, at32(header(l) + 0x80), 20);
    char text[96];
    for (; d && at32(d + 12); d += 20) {
        const char *from = (const char *)part(l, at32(d + 12), 1);
        u32 names = at32(d) ? at32(d) : at32(d + 16), slots = at32(d + 16), i;
        char path[128];
        void *own = NULL;
        if (!from) return -1;
        snprintf(path, sizeof path, DRIVE "Ivx330\\%s", from);
        if (wl_file(path)) own = wl_load(path);          /* one of the engine's own, not of Windows */
        for (i = 0; ; i += 4) {
            const u8 *n = part(l, names + i, 4);
            u8 *slot = part(l, slots + i, 4);
            void *f;
            if (!n || !slot) return -1;
            if (!at32(n)) break;
            if (at32(n) >> 31) {
                snprintf(text, sizeof text, "%s#%u", from, at32(n) & 0xffff);
                f = own ? exported(library_at(own), NULL, at32(n) & 0xffff) : system_function(text);
            } else {
                const char *name = (const char *)part(l, at32(n) + 2, 1);
                if (!name) return -1;
                snprintf(text, sizeof text, "%s", name);
                f = own ? exported(library_at(own), name, 0) : system_function(name);
            }
            *(void **)(void *)slot = f ? f : missing(text);
        }
    }
    return 0;
}

void *wl_load(const char *winpath)
{
    const char *path = wl_file(winpath);
    Library *l = library(winpath);
    struct stat st;
    const u8 *file, *h;
    u32 want, i, sections, headers;
    u8 *at;
    int fd;
    if (l) return l->at;
    if (!path) { last_error = 126; return NULL; }
    if (nlibraries == (int)(sizeof libraries / sizeof *libraries)) fail("too many libraries");
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0 || fstat(fd, &st)) { if (fd >= 0) close(fd); last_error = 5; return NULL; }
    file = st.st_size > 0x200 ? mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    close(fd);
    if (file == MAP_FAILED) { last_error = 193; return NULL; }
    if (at16(file) != 0x5a4d || at32(file + 0x3c) > (u32)st.st_size - 0x100 || at32(file + at32(file + 0x3c)) != 0x4550) goto bad;
    h = file + at32(file + 0x3c);
    if (at16(h + 4) != 0x14c || at16(h + 24) != 0x10b) goto bad;         /* 32-bit x86 */
    l = &libraries[nlibraries];
    memset(l, 0, sizeof *l);
    snprintf(l->name, sizeof l->name, "%s", file_part(winpath));
    want = at32(h + 0x34);
    l->size = (at32(h + 0x50) + 0xfff) & ~0xfffu;
    sections = at16(h + 6);
    headers = at32(h + 0x54);
    if (l->size < 0x1000 || l->size > 0x10000000 || headers > (u32)st.st_size || headers > l->size
        || (size_t)(h - file) + 24 + at16(h + 20) + 40 * sections > headers) goto bad;
    at = mmap((void *)(uintptr_t)want, l->size, PROT_READ | PROT_WRITE | PROT_EXEC,
              MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (at != MAP_FAILED && (u32)(uintptr_t)at != want) { munmap(at, l->size); at = MAP_FAILED; }
    if (at == MAP_FAILED) at = mmap(NULL, l->size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (at == MAP_FAILED) fail("no memory for %s, or this computer does not allow it to run", l->name);
    l->at = at;
    memcpy(at, file, headers);
    for (i = 0; i < sections; i++) {
        const u8 *s = h + 24 + at16(h + 20) + 40 * i;
        u32 va = at32(s + 12), raw = at32(s + 16), from = at32(s + 20), size = at32(s + 8);
        if (raw > size && size) raw = (size + 0xfff) & ~0xfffu;
        if (raw > at32(s + 16)) raw = at32(s + 16);
        if (!raw) continue;
        if (va >= l->size || from > (u32)st.st_size) goto bad;
        if (raw > (u32)st.st_size - from) raw = (u32)st.st_size - from;
        if (raw > l->size - va) raw = l->size - va;
        memcpy(at + va, file + from, raw);
    }
    munmap((void *)(uintptr_t)file, (size_t)st.st_size);
    nlibraries++;
    if (relocate(l, (u32)(uintptr_t)at - want)) fail("%s can't be moved in memory", l->name);
    if (import(l)) fail("%s is damaged", l->name);
    h = header(l);
    if (at32(h + 0x28)) {
        Entry3 start = (Entry3)(void *)part(l, at32(h + 0x28), 1);
        if (!start || !start(at, 1, (void *)1)) fail("%s did not start", l->name);
    }
    return at;
bad:
    munmap((void *)(uintptr_t)file, (size_t)st.st_size);
    last_error = 193;
    return NULL;
}

void *wl_symbol(void *at, const char *name)
{
    Library *l = library_at(at);
    return l ? exported(l, name, 0) : NULL;
}

/* A function that is not here: a few bytes of code that say its name. */
static void __attribute__((cdecl, noreturn, force_align_arg_pointer)) absent(const char *name)
{
    fail("the engine called the Windows function %s, which is not here", name);
}

static void *missing(const char *name)
{
    static u8 *code;
    static u32 left;
    char *copy = strdup(name);
    u32 v;
    u8 *p;
    if (left < 16) {
        code = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (code == MAP_FAILED) fail("no memory");
        left = 0x1000;
    }
    p = code;
    code += 16;
    left -= 16;
    p[0] = 0x68; v = (u32)(uintptr_t)copy; memcpy(p + 1, &v, 4);         /* push name */
    p[5] = 0xb8; v = (u32)(uintptr_t)absent; memcpy(p + 6, &v, 4);       /* mov eax, absent */
    p[10] = 0xff; p[11] = 0xd0;                                          /* call eax */
    return p;
}

/* ---------------------------------------------------------------- kernel32 */

STD u32 GetLastError_(void) { return last_error; }
STD void SetLastError_(u32 e) { last_error = e; }
STD void OneThread(void *section) { (void)section; }     /* critical sections: only one thread is ever here */
STD int InterlockedIncrement_(int *p) { return ++*p; }
STD int InterlockedDecrement_(int *p) { return --*p; }
static void *tls[64];
static u32 ntls;
STD u32 TlsAlloc_(void) { return ntls < 64 ? ntls++ : bad(8, 0xffffffff); }
STD void *TlsGetValue_(u32 i) { last_error = 0; return i < 64 ? tls[i] : NULL; }
STD int TlsSetValue_(u32 i, void *v) { if (i >= 64) return 0; tls[i] = v; return 1; }
STD int TlsFree_(u32 i) { if (i < 64) tls[i] = NULL; return 1; }
STD u32 GetCurrentThreadId_(void) { return 100; }
STD u32 GetCurrentProcessId_(void) { return (u32)getpid(); }
STD void *GetCurrentProcess_(void) { return (void *)-1; }
STD u32 GetTickCount_(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (u32)((uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000);
}
STD u32 GetVersion_(void) { return 0x0a280105; }         /* Windows XP, the engine's own time */
STD int GetVersionExA_(u32 *p)
{
    p[1] = 5; p[2] = 1; p[3] = 2600; p[4] = 2;
    strcpy((char *)(p + 5), "Service Pack 3");
    return 1;
}
STD void *HeapCreate_(u32 a, u32 b, u32 c) { (void)a; (void)b; (void)c; return (void *)0x1230000; }
STD int HeapDestroy_(void *h) { (void)h; return 1; }
STD void *HeapAlloc_(void *h, u32 f, u32 n) { (void)h; (void)f; return wl_alloc(n); }
STD int HeapFree_(void *h, u32 f, void *p) { (void)h; (void)f; wl_free(p); return 1; }
STD void *HeapReAlloc_(void *h, u32 f, void *p, u32 n) { (void)h; (void)f; return resize(p, n); }
STD u32 HeapSize_(void *h, u32 f, void *p) { (void)h; (void)f; return size_of(p); }
STD void *VirtualAlloc_(void *a, u32 n, u32 type, u32 prot)
{
    void *p;
    (void)type; (void)prot;
    if (a) return a;                     /* already there: it was all made usable the first time */
    p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    return p == MAP_FAILED ? NULL : p;
}
STD int VirtualFree_(void *a, u32 n, u32 type) { (void)a; (void)n; (void)type; return 1; }
STD int VirtualProtect_(void *a, u32 n, u32 prot, u32 *old) { (void)a; (void)n; (void)prot; if (old) *old = 0x40; return 1; }
STD u32 VirtualQuery_(void *a, u32 *p, u32 n)
{
    u32 page = (u32)(uintptr_t)a & ~0xfffu;
    if (n < 28) return 0;
    p[0] = p[1] = page; p[2] = 0x40; p[3] = 0x1000; p[4] = 0x1000; p[5] = 0x40; p[6] = 0x1000000;
    return 28;
}
STD int FlushInstructionCache_(void *a, void *b, u32 n) { (void)a; (void)b; (void)n; return 1; }
STD void Sleep_(u32 ms) { if (ms) usleep(ms < 1000 ? ms * 1000 : 1000000); }
STD void GetStartupInfoA_(void *p) { memset(p, 0, 68); }
STD void *GetStdHandle_(u32 n) { (void)n; return NULL; }
STD u32 GetFileType_(void *h) { return handle(h, H_FILE) ? 1 : 0; }
STD u32 SetHandleCount_(u32 n) { return n; }
STD int SetStdHandle_(u32 n, void *h) { (void)n; (void)h; return 1; }
STD char *GetCommandLineA_(void) { static char s[] = "infovox"; return s; }
STD char *GetEnvironmentStrings_(void) { static char s[] = "SystemRoot=C:\\WINDOWS\0"; return s; }
STD u16 *GetEnvironmentStringsW_(void) { static u16 s[] = { 'A', '=', 'B', 0, 0 }; return s; }
STD int FreeEnvironmentStrings_(void *p) { (void)p; return 1; }
STD u32 GetEnvironmentVariableA_(const char *n, char *b, u32 s) { (void)n; (void)b; (void)s; return bad(203, 0); }
STD int SetEnvironmentVariableA_(const char *n, const char *v) { (void)n; (void)v; return 1; }
STD u32 GetACP_(void) { return 1252; }
STD u32 GetOEMCP_(void) { return 850; }
STD int GetCPInfo_(u32 cp, u8 *p) { (void)cp; memset(p, 0, 18); p[0] = 1; p[4] = '?'; return 1; }
STD int IsDBCSLeadByteEx_(u32 cp, u32 c) { (void)cp; (void)c; return 0; }
STD int GetStringTypeW_(u32 type, const u16 *s, int n, u16 *out)
{
    int i;
    if (n < 0) n = (int)wide_length(s) + 1;
    for (i = 0; i < n; i++) out[i] = type == 1 ? kind_of(to_1252(s[i])) : 0;
    return 1;
}
STD int GetStringTypeA_(u32 locale, u32 type, const u8 *s, int n, u16 *out)
{
    int i;
    (void)locale;
    if (n < 0) n = (int)strlen((const char *)s) + 1;
    for (i = 0; i < n; i++) out[i] = type == 1 ? kind_of(s[i]) : 0;
    return 1;
}
static u8 mapped(u32 flags, u8 c) { return flags & 0x100 ? lower(c) : flags & 0x200 ? upper(c) : c; }
STD int LCMapStringW_(u32 locale, u32 flags, const u16 *s, int n, u16 *d, int size)
{
    int i;
    (void)locale;
    if (n < 0) n = (int)wide_length(s) + 1;
    if (!size) return n;
    for (i = 0; i < n && i < size; i++) { int c = to_1252(s[i]); d[i] = c < 0 ? s[i] : wl_unicode(mapped(flags, (u8)c)); }
    return i;
}
STD int LCMapStringA_(u32 locale, u32 flags, const u8 *s, int n, u8 *d, int size)
{
    int i;
    (void)locale;
    if (n < 0) n = (int)strlen((const char *)s) + 1;
    if (!size) return n;
    for (i = 0; i < n && i < size; i++) d[i] = mapped(flags, s[i]);
    return i;
}
STD int CompareStringA_(u32 locale, u32 flags, const u8 *a, int na, const u8 *b, int nb)
{
    int i;
    (void)locale;
    if (na < 0) na = (int)strlen((const char *)a);
    if (nb < 0) nb = (int)strlen((const char *)b);
    for (i = 0; i < na && i < nb; i++) {
        int x = flags & 1 ? lower(a[i]) : a[i], y = flags & 1 ? lower(b[i]) : b[i];
        if (x != y) return x < y ? 1 : 3;
    }
    return na == nb ? 2 : na < nb ? 1 : 3;
}
STD int CompareStringW_(u32 locale, u32 flags, const u16 *a, int na, const u16 *b, int nb)
{
    int i;
    (void)locale;
    if (na < 0) na = (int)wide_length(a);
    if (nb < 0) nb = (int)wide_length(b);
    for (i = 0; i < na && i < nb; i++) {
        int x = to_1252(a[i]), y = to_1252(b[i]);
        if (flags & 1) { if (x >= 0) x = lower((u8)x); if (y >= 0) y = lower((u8)y); }
        if (x != y) return x < y ? 1 : 3;
    }
    return na == nb ? 2 : na < nb ? 1 : 3;
}
STD int MultiByteToWideChar_(u32 cp, u32 f, const u8 *s, int n, u16 *d, int size)
{
    int i;
    (void)cp; (void)f;
    if (n < 0) n = (int)strlen((const char *)s) + 1;
    if (!size) return n;
    for (i = 0; i < n && i < size; i++) d[i] = wl_unicode(s[i]);
    return i;
}
STD int WideCharToMultiByte_(u32 cp, u32 f, const u16 *s, int n, u8 *d, int size, const char *def, int *used)
{
    int i;
    (void)cp; (void)f;
    if (used) *used = 0;
    if (n < 0) n = (int)wide_length(s) + 1;
    if (!size) return n;
    for (i = 0; i < n && i < size; i++) {
        int c = to_1252(s[i]);
        if (c < 0) { c = def ? (u8)*def : '?'; if (used) *used = 1; }
        d[i] = (u8)c;
    }
    return i;
}
STD void *SetUnhandledExceptionFilter_(void *f) { (void)f; return NULL; }
STD int IsBadPtr(const void *p, u32 n) { (void)n; return (uintptr_t)p < 0x10000; }
STD int IsBadCodePtr_(const void *p) { return (uintptr_t)p < 0x10000; }
STD u32 SetErrorMode_(u32 n) { (void)n; return 0; }
STD void *GetModuleHandleA_(const char *name)
{
    static const char *const known[] = { "kernel32", "user32", "msvcrt", "advapi32", "ole32", NULL };
    Library *l;
    int i;
    if (!name) return system_library;
    if ((l = library(name))) return l->at;
    name = file_part(name);
    for (i = 0; known[i]; i++) if (!strncasecmp(name, known[i], strlen(known[i]))) return system_library;
    last_error = 126;
    return NULL;
}
STD void *GetModuleHandleW_(const u16 *name)
{
    char s[260];
    int i;
    if (!name) return system_library;
    for (i = 0; i < 259 && name[i]; i++) s[i] = (char)to_1252(name[i]);
    s[i] = 0;
    return GetModuleHandleA_(s);
}
static u32 give(char *b, u32 size, const char *s)        /* what the Get...Path functions do */
{
    u32 n = (u32)strlen(s);
    if (!b || n >= size) { if (b && size) { memcpy(b, s, size - 1); b[size - 1] = 0; } return n + 1; }
    memcpy(b, s, n + 1);
    return n;
}
STD u32 GetModuleFileNameA_(void *h, char *b, u32 size)
{
    Library *l = library_at(h);
    char s[128];
    snprintf(s, sizeof s, DRIVE "Ivx330\\%s", l ? l->name : "infovox.exe");
    return give(b, size, s);
}
STD void *GetProcAddress_(void *h, const char *name)
{
    Library *l = library_at(h);
    void *f;
    if ((uintptr_t)name < 0x10000) f = l ? exported(l, NULL, (u32)(uintptr_t)name) : NULL;
    else f = l ? exported(l, name, 0) : system_function(name);
    if (!f) last_error = 127;
    return f;
}
STD void *LoadLibraryA_(const char *name) { return wl_load(name); }
STD void *LoadLibraryExA_(const char *name, void *h, u32 f) { (void)h; (void)f; return wl_load(name); }
STD int FreeLibrary_(void *h) { (void)h; return 1; }
STD int DisableThreadLibraryCalls_(void *h) { (void)h; return 1; }

STD void *CreateFileA_(const char *name, u32 access, u32 share, void *sec, u32 how, u32 flags, void *t)
{
    struct Entry *e = entry(name);
    struct Handle h = { .kind = H_FILE };
    struct stat st;
    int fd;
    (void)share; (void)sec; (void)how; (void)flags; (void)t;
    if (!e || e->folder) { last_error = 2; return NO_HANDLE; }
    if (access & 0x40000000) { last_error = 5; return NO_HANDLE; }       /* nothing is ever written */
    fd = open(e->here, O_RDONLY | O_CLOEXEC);
    if (fd < 0 || fstat(fd, &st) || st.st_size > 0x7fffffff) { if (fd >= 0) close(fd); last_error = 5; return NO_HANDLE; }
    h.size = (u32)st.st_size;
    h.time = st.st_mtime;
    if (h.size) h.data = mmap(NULL, h.size, PROT_READ, MAP_SHARED, fd, 0);
    if (h.size) posix_fadvise(fd, 0, 0, POSIX_FADV_WILLNEED);
    close(fd);
    if (h.data == MAP_FAILED) { last_error = 8; return NO_HANDLE; }
    return new_handle(h);
}
STD int CloseHandle_(void *p)
{
    struct Handle *h = handle(p, 0);
    if (!h) return 0;
    if (h->kind == H_FILE && h->size) munmap((void *)(uintptr_t)h->data, h->size);
    h->kind = H_NONE;                    /* the pages of H_PAGES stay: a view may still be in use */
    return 1;
}
STD int ReadFile_(void *p, void *to, u32 n, u32 *got, void *ov)
{
    struct Handle *h = handle(p, H_FILE);
    (void)ov;
    if (got) *got = 0;
    if (!h) return (int)bad(6, 0);
    if (n > h->size - h->pos) n = h->size - h->pos;
    memcpy(to, h->data + h->pos, n);
    h->pos += n;
    if (got) *got = n;
    return 1;
}
STD u32 SetFilePointer_(void *p, int by, int *up, u32 from)
{
    struct Handle *h = handle(p, H_FILE);
    int64_t at;
    if (!h) return bad(6, 0xffffffff);
    at = (int64_t)by + (from == 1 ? h->pos : from == 2 ? h->size : 0);
    if (at < 0) return bad(131, 0xffffffff);
    if (up) *up = 0;
    h->pos = at > h->size ? h->size : (u32)at;
    last_error = 0;
    return h->pos;
}
STD u32 GetFileSize_(void *p, u32 *up)
{
    struct Handle *h = handle(p, H_FILE);
    if (up) *up = 0;
    return h ? h->size : bad(6, 0xffffffff);
}
STD int GetFileTime_(void *p, u32 *a, u32 *b, u32 *c)
{
    struct Handle *h = handle(p, H_FILE);
    if (!h) return 0;
    if (a) file_time(h->time, a);
    if (b) file_time(h->time, b);
    if (c) file_time(h->time, c);
    return 1;
}
STD int GetFileInformationByHandle_(void *p, u32 *out)
{
    struct Handle *h = handle(p, H_FILE);
    if (!h) return 0;
    memset(out, 0, 52);
    out[0] = 0x20;
    file_time(h->time, out + 1); file_time(h->time, out + 3); file_time(h->time, out + 5);
    out[9] = h->size;
    out[10] = 1;
    return 1;
}
STD void *CreateFileMappingA_(void *p, void *sec, u32 prot, u32 up, u32 n, const char *name)
{
    struct Handle *f = handle(p, H_FILE), h = { .kind = H_PAGES };
    (void)sec; (void)prot; (void)up; (void)name;
    last_error = 0;
    h.size = f ? f->size : n;
    h.view = mmap(NULL, h.size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (h.view == MAP_FAILED) { last_error = 8; return NULL; }
    if (f) memcpy(h.view, f->data, f->size);
    return new_handle(h);
}
STD void *MapViewOfFile_(void *p, u32 access, u32 up, u32 from, u32 n)
{
    struct Handle *h = handle(p, H_PAGES);
    (void)access; (void)up; (void)n;
    return h && from < h->size ? (u8 *)h->view + from : NULL;
}
STD int UnmapViewOfFile_(void *p) { (void)p; return 1; }
STD int FlushViewOfFile_(void *p, u32 n) { (void)p; (void)n; return 1; }
STD u32 GetFileAttributesA_(const char *name)
{
    struct Entry *e = entry(name);
    return e ? e->folder ? 0x10 : 0x20 : bad(2, 0xffffffff);
}
STD void *FindFirstFileA_(const char *name, u32 *out)
{
    struct Entry *e = entry(name);
    struct Handle h = { .kind = H_OTHER };
    struct stat st;
    if (!e || stat(e->here, &st)) { last_error = 2; return NO_HANDLE; }
    memset(out, 0, 320);
    out[0] = e->folder ? 0x10 : 0x20;
    file_time(st.st_mtime, out + 1); file_time(st.st_mtime, out + 3); file_time(st.st_mtime, out + 5);
    out[8] = e->folder ? 0 : (u32)st.st_size;
    snprintf((char *)(out + 11), 260, "%s", file_part(e->here));
    return new_handle(h);
}
STD int FindNextFileA_(void *h, void *out) { (void)h; (void)out; return (int)bad(18, 0); }
STD u32 GetFullPathNameA_(const char *name, u32 size, char *b, char **last)
{
    char s[512];
    u32 n;
    snprintf(s, sizeof s, "%s%s", name[0] && name[1] == ':' ? "" : DRIVE "Ivx330\\", name);
    n = give(b, size, s);
    if (last && n < size) *last = (char *)(uintptr_t)file_part(b);
    return n;
}
STD u32 GetShortPathNameA_(const char *name, char *b, u32 size) { return give(b, size, name); }
STD u32 GetCurrentDirectoryA_(u32 size, char *b) { return give(b, size, DRIVE "Ivx330"); }
STD u32 GetWindowsDirectoryA_(char *b, u32 size) { return give(b, size, "C:\\WINDOWS"); }
STD u32 GetSystemDirectoryA_(char *b, u32 size) { return give(b, size, "C:\\WINDOWS\\system32"); }
STD int GetVolumeInformationA_(const char *root, char *name, u32 n, u32 *serial, u32 *longest, u32 *flags, char *fs, u32 nfs)
{
    (void)root;
    if (name && n) *name = 0;
    if (serial) *serial = 0;
    if (longest) *longest = 255;
    if (flags) *flags = 0;
    if (fs && nfs) give(fs, nfs, "NTFS");
    return 1;
}
STD u32 GetDriveTypeA_(const char *root) { (void)root; return 3; }
STD int GetDiskFreeSpaceA_(const char *root, u32 *a, u32 *b, u32 *c, u32 *d)
{
    (void)root;
    *a = 8; *b = 512; *c = 1000000; *d = 2000000;
    return 1;
}
STD void *CreateMutexA_(void *a, int own, const char *n) { struct Handle h = { .kind = H_OTHER }; (void)a; (void)own; (void)n; last_error = 0; return new_handle(h); }
STD void *CreateEventA_(void *a, int m, int on, const char *n) { struct Handle h = { .kind = H_OTHER }; (void)a; (void)m; (void)on; (void)n; last_error = 0; return new_handle(h); }
STD int Yes1(void *h) { (void)h; return 1; }             /* SetEvent, ResetEvent, ReleaseMutex, FindClose */
STD u32 WaitForSingleObject_(void *h, u32 ms) { (void)h; (void)ms; return 0; }
STD int DuplicateHandle_(void *a, void *h, void *b, void **out, u32 c, int d, u32 e) { (void)a; (void)b; (void)c; (void)d; (void)e; *out = h; return 1; }
STD int lstrlenA_(const char *s) { return s ? (int)strlen(s) : 0; }
STD char *lstrcpyA_(char *d, const char *s) { return strcpy(d, s); }
STD char *lstrcatA_(char *d, const char *s) { return strcat(d, s); }
STD char *lstrcpynA_(char *d, const char *s, int n) { if (n > 0) { d[0] = 0; strncat(d, s, (size_t)n - 1); } return d; }
CDE int stricmp_(const u8 *a, const u8 *b)
{
    while (*a && lower(*a) == lower(*b)) { a++; b++; }
    return lower(*a) - lower(*b);
}
STD int lstrcmpiA_(const u8 *a, const u8 *b) { return stricmp_(a, b); }
STD void GetLocalTime_(u16 *p) { system_time(time(NULL), 1, p); }
STD void GetSystemTime_(u16 *p) { system_time(time(NULL), 0, p); }
STD u32 GetTimeZoneInformation_(void *p) { memset(p, 0, 172); return 0; }
STD int FileTimeToLocalFileTime_(const u32 *a, u32 *b) { b[0] = a[0]; b[1] = a[1]; return 1; }
STD int FileTimeToSystemTime_(const u32 *a, u16 *b)
{
    system_time((time_t)((((uint64_t)a[1] << 32) | a[0]) / 10000000ull - 11644473600ull), 0, b);
    return 1;
}
/* What would change a file, open a device or read another program: not here. */
STD int No1(u32 a) { (void)a; return (int)bad(5, 0); }
STD int No2(u32 a, u32 b) { (void)a; (void)b; return (int)bad(5, 0); }
STD int No3(u32 a, u32 b, u32 c) { (void)a; (void)b; (void)c; return (int)bad(5, 0); }
STD int No4(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return (int)bad(5, 0); }
STD int No5(u32 a, u32 b, u32 c, u32 d, u32 e) { (void)a; (void)b; (void)c; (void)d; (void)e; return (int)bad(5, 0); }
STD int No6(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return (int)bad(5, 0); }
STD int No8(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; return (int)bad(1, 0); }
STD int LockFile_(void *h, u32 a, u32 b, u32 c, u32 d) { (void)h; (void)a; (void)b; (void)c; (void)d; return 1; }
STD int llseek_(void *h, int by, u32 from) { return (int)SetFilePointer_(h, by, NULL, from); }
STD void *lopen_(const char *name, int mode) { return CreateFileA_(name, mode & 3 ? 0x40000000 : 0x80000000, 0, NULL, 3, 0, NULL); }
STD int lclose_(void *h) { CloseHandle_(h); return 0; }
STD int lread_(void *h, void *b, u32 n) { u32 got; return ReadFile_(h, b, n, &got, NULL) ? (int)got : -1; }
STD u32 GetPrivateProfileIntA_(const char *s, const char *k, u32 d, const char *f) { (void)s; (void)k; (void)f; return d; }
STD u32 GetPrivateProfileStringA_(const char *s, const char *k, const char *d, char *b, u32 n, const char *f)
{
    (void)s; (void)k; (void)f;
    if (!n) return 0;
    snprintf(b, n, "%s", d ? d : "");
    return (u32)strlen(b);
}
STD void RaiseException_(u32 code, u32 f, u32 n, const u32 *a) { (void)f; (void)n; (void)a; fail("the engine raised the exception %x", code); }
STD void RtlUnwind_(void *a, void *b, void *c, u32 d) { (void)a; (void)b; (void)c; (void)d; fail("the engine unwound an exception"); }
STD void ExitProcess_(u32 code) { fail("the engine ended itself with code %u", code); }
STD int TerminateProcess_(void *h, u32 code) { (void)h; fail("the engine ended itself with code %u", code); }

/* ------------------------------------------------------------------ user32 */

typedef int (__attribute__((stdcall)) *WindowProc)(u32, u32, u32, void *);
typedef void (__attribute__((stdcall)) *TimerProc)(u32, u32, u32, u32);
static struct { char name[64]; WindowProc proc; } classes[16];
static struct { WindowProc proc; } windows[256];
static struct { u32 window, id, ms; TimerProc fn; int set; } timers[256];
static u32 nclasses, nwindows;

STD int GetClassInfoA_(void *h, const char *name, void *out) { (void)h; (void)name; (void)out; return (int)bad(1411, 0); }
STD u32 RegisterClassA_(const u32 *c)
{
    const char *name = (const char *)(uintptr_t)c[9];
    u32 i;
    for (i = 0; i < nclasses && strcasecmp(classes[i].name, name); i++) ;
    if (i == 16) fail("too many window classes");
    snprintf(classes[i].name, sizeof classes[i].name, "%s", name);
    classes[i].proc = (WindowProc)(uintptr_t)c[1];
    if (i == nclasses) nclasses++;
    return 0xc000 + i;
}
/* A window that is never seen: the engine's timers need one. */
STD u32 CreateWindowExA_(u32 ex, const char *cls, const char *name, u32 style, u32 x, u32 y, u32 w, u32 h,
                         u32 parent, u32 menu, u32 inst, u32 param)
{
    u32 made[12] = { param, inst, menu, parent, h, w, y, x, style, (u32)(uintptr_t)name, (u32)(uintptr_t)cls, ex };
    u32 i, id;
    for (i = 0; i < nclasses && strcasecmp(classes[i].name, cls); i++) ;
    if (i == nclasses) return bad(1407, 0);
    if (nwindows == 256) fail("too many windows");
    windows[nwindows].proc = classes[i].proc;
    id = 0x10000 + 2 * ++nwindows;
    windows[nwindows - 1].proc(id, 0x81, 0, made);       /* WM_NCCREATE, WM_CREATE */
    windows[nwindows - 1].proc(id, 1, 0, made);
    return id;
}
STD int DestroyWindow_(u32 w)
{
    u32 i;
    for (i = 0; i < 256; i++) if (timers[i].set && timers[i].window == w) timers[i].set = 0;
    return 1;
}
STD int DefWindowProcA_(u32 w, u32 m, u32 a, void *b) { (void)w; (void)a; (void)b; return m == 0x81; }
STD u32 SetTimer_(u32 w, u32 id, u32 ms, TimerProc fn)
{
    u32 i, at = 256;
    for (i = 0; i < 256; i++) {
        if (timers[i].set && timers[i].window == w && timers[i].id == id) { at = i; break; }
        if (!timers[i].set && at == 256) at = i;
    }
    if (at == 256) fail("too many timers");
    timers[at].window = w; timers[at].id = id; timers[at].ms = ms; timers[at].fn = fn; timers[at].set = 1;
    return id ? id : 1;
}
STD int KillTimer_(u32 w, u32 id)
{
    u32 i;
    for (i = 0; i < 256; i++) if (timers[i].set && timers[i].window == w && timers[i].id == id) { timers[i].set = 0; return 1; }
    return 0;
}

/* The engine sets short timers to be called again soon, never to wait for a
 * moment: so they run at once, and nobody waits. */
int wl_timers(void)
{
    u32 i, n = 0;
    int due[256];
    for (i = 0; i < 256; i++) due[i] = timers[i].set && timers[i].ms < 5000;
    for (i = 0; i < 256; i++) {
        u32 w = timers[i].window, k;
        if (!due[i] || !timers[i].set) continue;
        n++;
        k = (w - 0x10000) / 2 - 1;
        if (timers[i].fn) timers[i].fn(w, 0x113, timers[i].id, GetTickCount_());
        else if (k < nwindows) windows[k].proc(w, 0x113, timers[i].id, NULL);
    }
    return (int)n;
}

STD char *CharLowerA_(char *p)
{
    u8 *s;
    if ((uintptr_t)p < 0x10000) return (char *)(uintptr_t)lower((u8)(uintptr_t)p);
    for (s = (u8 *)p; *s; s++) *s = lower(*s);
    return p;
}
STD char *CharUpperA_(char *p)
{
    u8 *s;
    if ((uintptr_t)p < 0x10000) return (char *)(uintptr_t)upper((u8)(uintptr_t)p);
    for (s = (u8 *)p; *s; s++) *s = upper(*s);
    return p;
}
CDE int wsprintfA_(char *d, const char *f, ...) { va_list a; int n; va_start(a, f); n = vsprintf(d, f, a); va_end(a); return n; }
STD int LoadStringA_(void *h, u32 id, char *b, int n) { (void)h; (void)id; if (n > 0) *b = 0; return 0; }
STD int MessageBoxA_(u32 w, const char *text, const char *title, u32 f)
{
    (void)w; (void)f;
    fprintf(stderr, "The engine says: %s: %s\n", title ? title : "", text ? text : "");
    return 1;
}

/* ------------------------------------- advapi32, ole32: there is no registry */

STD int NoKey3(u32 a, u32 b, u32 *c) { (void)a; (void)b; if (c) *c = 0; return 2; }
STD int NoKey4(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return 2; }
STD int NoKey5(u32 a, u32 b, u32 c, u32 d, u32 e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 2; }
STD int NoKey6(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return 2; }
STD int NoKey8(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; return 2; }
STD int NoKey9(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h, u32 i) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; return 5; }
STD int NoKey12(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h, u32 i, u32 j, u32 k, u32 l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; return 2; }
STD int NoKey2(u32 a, u32 b) { (void)a; (void)b; return 2; }
STD int RegCloseKey_(u32 k) { (void)k; return 0; }
STD int GetNameA(char *b, u32 *n)        /* GetUserNameA, GetComputerNameA */
{
    if (*n < 6) return (int)bad(122, 0);
    strcpy(b, "linux");
    *n = 5;
    return 1;
}
STD void *CoTaskMemAlloc_(u32 n) { return wl_alloc(n); }
STD void CoTaskMemFree_(void *p) { wl_free(p); }
STD int CoInitialize_(void *p) { (void)p; return 0; }
STD u32 CoCreateInstance_(void *c, void *o, u32 x, void *i, void **pp) { (void)c; (void)o; (void)x; (void)i; if (pp) *pp = NULL; return 0x80040154; }
STD void InitCommonControls_(void) { }

/* ------------------------------------------------------------------ msvcrt */

typedef void (*Starter)(void);
static u32 iob[32 * 8];                  /* stdin, stdout, stderr: nothing is written there */
static int one_byte = 1, crt_errno;
CDE void initterm_(Starter *a, Starter *b) { for (; a < b; a++) if (*a) (*a)(); }
CDE void amsg_exit_(int n) { fail("a library did not start (%d)", n); }
CDE void abort_(void) { fail("a library ended itself"); }
CDE int *errno_(void) { return &crt_errno; }
CDE void *malloc_(u32 n) { return wl_alloc(n); }
CDE void *calloc_(u32 a, u32 b) { return b && a > 0x7fffffff / b ? NULL : wl_alloc(a * b); }
CDE void *realloc_(void *p, u32 n) { return resize(p, n); }
CDE void free_(void *p) { wl_free(p); }
CDE void *memcpy_(void *d, const void *s, u32 n) { return memmove(d, s, n); }
CDE void *memset_(void *d, int c, u32 n) { return memset(d, c, n); }
CDE u32 strlen_(const char *s) { return (u32)strlen(s); }
CDE u32 wcslen_(const u16 *s) { return wide_length(s); }
CDE char *strchr_(const char *s, int c) { return (char *)(uintptr_t)strchr(s, c); }
CDE char *strrchr_(const char *s, int c) { return (char *)(uintptr_t)strrchr(s, c); }
CDE char *strstr_(const char *a, const char *b) { return (char *)(uintptr_t)strstr(a, b); }
CDE char *strcpy_(char *d, const char *s) { return strcpy(d, s); }
CDE int strncmp_(const char *a, const char *b, u32 n) { return strncmp(a, b, n); }
CDE char *strdup_(const char *s) { u32 n = (u32)strlen(s) + 1; char *p = wl_alloc(n); if (p) memcpy(p, s, n); return p; }
CDE int atoi_(const char *s) { return atoi(s); }
CDE int snprintf_(char *d, u32 n, const char *f, ...)
{
    va_list a;
    int k;
    va_start(a, f);
    k = vsnprintf(d, n, f, a);
    va_end(a);
    return k >= 0 && (u32)k <= n ? k : -1;
}
CDE void *fopen_(const char *n, const char *m) { (void)n; (void)m; crt_errno = 2; return NULL; }     /* log files */
CDE int fclose_(void *f) { (void)f; return 0; }
CDE int vfprintf_(void *f, const char *s, void *a) { (void)f; (void)s; (void)a; return 0; }
CDE int fputc_(int c, void *f) { (void)f; return c; }
CDE u32 fwrite_(const void *p, u32 a, u32 n, void *f) { (void)p; (void)a; (void)f; return n; }
CDE void lock_(int n) { (void)n; }
CDE void *localeconv_(void) { return localeconv(); }
CDE char *setlocale_(int c, const char *s) { static char C[] = "C"; (void)c; (void)s; return C; }
CDE char *strerror_(int e) { return strerror(e); }

static const struct { const char *name; void *fn; } functions[] = {
#define F(n) { #n, (void *)n##_ }
#define G(n, f) { #n, (void *)f }
    F(GetLastError), F(SetLastError), F(InterlockedIncrement), F(InterlockedDecrement), F(TlsAlloc), F(TlsGetValue), F(TlsSetValue),
    F(TlsFree), F(GetCurrentThreadId), F(GetCurrentProcessId), F(GetCurrentProcess), F(GetTickCount), F(GetVersion), F(GetVersionExA),
    G(InitializeCriticalSection, OneThread), G(DeleteCriticalSection, OneThread), G(EnterCriticalSection, OneThread), G(LeaveCriticalSection, OneThread),
    F(HeapCreate), F(HeapDestroy), F(HeapAlloc), F(HeapFree), F(HeapReAlloc), F(HeapSize), F(VirtualAlloc), F(VirtualFree),
    F(VirtualProtect), F(VirtualQuery), F(FlushInstructionCache), F(Sleep), F(GetStartupInfoA), F(GetStdHandle), F(SetStdHandle), F(GetFileType),
    F(SetHandleCount), F(GetCommandLineA), F(GetEnvironmentStrings), F(GetEnvironmentStringsW), G(FreeEnvironmentStringsA, FreeEnvironmentStrings_),
    G(FreeEnvironmentStringsW, FreeEnvironmentStrings_), F(GetEnvironmentVariableA), F(SetEnvironmentVariableA), F(GetACP), F(GetOEMCP),
    F(GetCPInfo), F(IsDBCSLeadByteEx), F(GetStringTypeW), F(GetStringTypeA), F(LCMapStringW), F(LCMapStringA), F(CompareStringA), F(CompareStringW),
    F(MultiByteToWideChar), F(WideCharToMultiByte), F(SetUnhandledExceptionFilter), G(IsBadReadPtr, IsBadPtr), G(IsBadWritePtr, IsBadPtr),
    F(IsBadCodePtr), F(SetErrorMode), F(GetModuleHandleA), F(GetModuleHandleW), F(GetModuleFileNameA), F(GetProcAddress), F(LoadLibraryA),
    F(LoadLibraryExA), F(FreeLibrary), F(DisableThreadLibraryCalls), F(CreateFileA), F(CloseHandle), F(ReadFile), F(SetFilePointer), F(GetFileSize),
    F(GetFileTime), F(GetFileInformationByHandle), F(CreateFileMappingA), F(MapViewOfFile), F(UnmapViewOfFile), F(FlushViewOfFile), F(GetFileAttributesA),
    F(FindFirstFileA), F(FindNextFileA), G(FindClose, CloseHandle_), F(GetFullPathNameA), F(GetShortPathNameA), F(GetCurrentDirectoryA),
    F(GetWindowsDirectoryA), F(GetSystemDirectoryA), F(GetVolumeInformationA), F(GetDriveTypeA), F(GetDiskFreeSpaceA), F(CreateMutexA), F(CreateEventA),
    G(SetEvent, Yes1), G(ResetEvent, Yes1), G(ReleaseMutex, Yes1), F(WaitForSingleObject), F(DuplicateHandle), F(lstrlenA), F(lstrcpyA), F(lstrcatA),
    F(lstrcpynA), F(lstrcmpiA), F(GetLocalTime), F(GetSystemTime), F(GetTimeZoneInformation), F(FileTimeToLocalFileTime), F(FileTimeToSystemTime),
    F(LockFile), G(UnlockFile, LockFile_), G(_llseek, llseek_), G(_lopen, lopen_), G(_lclose, lclose_), G(_lread, lread_), G(_lwrite, No3),
    G(_lcreat, No2), G(DeleteFileA, No1), G(MoveFileA, No2), G(SetFileAttributesA, No2), G(FlushFileBuffers, No1), G(SetEndOfFile, No1),
    G(WriteFile, No5), G(PeekNamedPipe, No6), G(DeviceIoControl, No8), F(GetPrivateProfileIntA), F(GetPrivateProfileStringA), F(RaiseException),
    F(RtlUnwind), F(ExitProcess), F(TerminateProcess),
    F(GetClassInfoA), F(RegisterClassA), F(CreateWindowExA), F(DestroyWindow), F(DefWindowProcA), F(SetTimer), F(KillTimer), F(CharLowerA), F(CharUpperA),
    F(wsprintfA), F(LoadStringA), F(MessageBoxA), G(DialogBoxParamA, No5), G(EndDialog, No2), G(EnableWindow, No2), G(GetDlgCtrlID, No1), G(GetDlgItem, No2),
    G(GetWindowTextA, No3), G(GetWindowTextLengthA, No1), G(SetWindowTextA, No2), G(IsWindow, No1), G(MessageBeep, No1), G(SendMessageA, No4), G(SetFocus, No1),
    G(CreateFontIndirectA, No1), G(DeleteObject, No1), G(GetObjectA, No3), G(GetFileTitleA, No3), G(GetOpenFileNameA, No1), G(GetSaveFileNameA, No1),
    G(RegOpenKeyA, NoKey3), G(RegOpenKeyExA, NoKey5), G(RegCreateKeyExA, NoKey9), G(RegDeleteKeyA, NoKey2), G(RegDeleteValueA, NoKey2), G(RegEnumKeyExA, NoKey8),
    G(RegQueryInfoKeyA, NoKey12), G(RegQueryValueA, NoKey4), G(RegQueryValueExA, NoKey6), G(RegSetValueA, NoKey5), G(RegSetValueExA, NoKey6), F(RegCloseKey),
    G(GetUserNameA, GetNameA), G(GetComputerNameA, GetNameA), F(CoTaskMemAlloc), F(CoTaskMemFree), F(CoInitialize), F(CoCreateInstance),
    { "COMCTL32.dll#17", (void *)InitCommonControls_ },
    G(_initterm, initterm_), G(_amsg_exit, amsg_exit_), G(_errno, errno_), G(_iob, iob), G(__mb_cur_max, &one_byte), G(_lock, lock_), G(_unlock, lock_),
    F(abort), F(malloc), F(calloc), F(realloc), F(free), F(memcpy), F(memset), F(strlen), F(wcslen), F(strchr), F(strrchr), F(strstr), F(strcpy), F(strncmp),
    G(_strdup, strdup_), G(_stricmp, stricmp_), F(atoi), G(_snprintf, snprintf_), F(fopen), F(fclose), F(vfprintf), F(fputc), F(fwrite), F(localeconv),
    F(setlocale), F(strerror),
    { NULL, NULL } };

static void *system_function(const char *name)
{
    int i;
    for (i = 0; functions[i].name; i++) if (!strcmp(functions[i].name, name) || (strchr(name, '#') && !strcasecmp(functions[i].name, name))) return functions[i].fn;
    return NULL;
}

/* ------------------------------------------------------------------ entering */

/* What the fs segment shows on Windows: the end of the chain of exception
 * handlers, the stack, and the block's own address. */
static u32 block[1024] __attribute__((aligned(4096)));

static int enter(void)
{
    static __thread u32 selector;
    static __thread u8 *signal_stack;
    static int ready;
    const u16 cw = 0x27f;                /* 53-bit arithmetic, as Windows starts every thread */
    if (!ready) {
        static const int signals[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE };
        struct sigaction s = { .sa_flags = SA_SIGINFO | SA_ONSTACK };
        size_t i;
        s.sa_sigaction = crashed;
        for (i = 0; i < sizeof signals / sizeof *signals; i++) sigaction(signals[i], &s, NULL);
        block[0] = 0xffffffff;
        block[1] = 0xfffff000;
        block[6] = (u32)(uintptr_t)block;
        block[0x24 / 4] = 100;
        block[0x2c / 4] = (u32)(uintptr_t)(block + 512);
        ready = 1;
    }
    if (!selector) {
        struct user_desc d;
        memset(&d, 0, sizeof d);
        d.entry_number = (unsigned)-1;
        d.base_addr = (unsigned)(uintptr_t)block;
        d.limit = 0xfffff;
        d.seg_32bit = 1;
        d.limit_in_pages = 1;
        d.useable = 1;
        if (syscall(SYS_set_thread_area, &d)) {
            snprintf(error_text, sizeof error_text, "Linux gave no thread block: %s", strerror(errno));
            return -1;
        }
        selector = d.entry_number * 8 + 3;
        signal_stack = malloc(65536);
        if (signal_stack) { stack_t st = { .ss_sp = signal_stack, .ss_size = 65536 }; sigaltstack(&st, NULL); }
    }
    __asm__ volatile("movw %w0, %%fs" : : "q"(selector));
    __asm__ volatile("fldcw %0" : : "m"(cw));
    return 0;
}

int wl_run(void (*fn)(void *), void *arg)
{
    sigjmp_buf here, *volatile before = way_back;
    if (enter()) return -1;
    if (sigsetjmp(here, 1)) {
        const u16 cw = 0x27f;
        __asm__ volatile("fninit; fldcw %0" : : "m"(cw));
        block[0] = 0xffffffff;
        way_back = before;
        return -1;
    }
    way_back = &here;
    fn(arg);
    way_back = before;
    return 0;
}

void wl_forget(void)                     /* what is lost of its memory stays lost: it can't be trusted */
{
    nlibraries = 0;
    nclasses = nwindows = 0;
    memset(timers, 0, sizeof timers);
}
