/* SPDX-License-Identifier: MIT
 * unpack.c: takes the engine and the voices out of the Windows installer of
 * this project, without running it.
 *
 *   unpack INSTALLER FOLDER
 *
 * The installer is made with Inno Setup 6, and innoextract does not read the
 * form that Inno Setup has written since 6.5. How such a file is built is known
 * from Inno Setup's own sources (Shared.Struct.pas, Compression.Base.pas). It
 * holds a table that says where things are, a compressed block with the names
 * of the files, one with their places, and the files themselves in one long
 * stream. The records in the blocks grow with nearly every version of Inno
 * Setup. So their size is not taken as known but found out: the places of the
 * files must follow one another, and their numbers must count up. Each file's
 * SHA-256, which the installer holds, then proves that all of it was right. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <lzma.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;

static u32 at16(const u8 *p) { return p[0] | (u32)p[1] << 8; }
static u32 at32(const u8 *p) { return at16(p) | at16(p + 2) << 16; }
static u64 at64(const u8 *p) { return at32(p) | (u64)at32(p + 4) << 32; }

static int damaged(const char *what) { fprintf(stderr, "This installer can't be read: %s.\n", what); return 1; }

/* ---------------------------------------------------------------- SHA-256 */

static const u32 K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
    0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
    0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
    0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
    0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };

static void sha_block(u32 *h, const u8 *p)
{
    u32 w[64], s[8];
    int i;
#define TURN(x, n) ((x) >> (n) | (x) << (32 - (n)))
    for (i = 0; i < 16; i++) w[i] = (u32)p[4 * i] << 24 | (u32)p[4 * i + 1] << 16 | (u32)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (; i < 64; i++) w[i] = w[i - 16] + (TURN(w[i - 15], 7) ^ TURN(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] + (TURN(w[i - 2], 17) ^ TURN(w[i - 2], 19) ^ w[i - 2] >> 10);
    memcpy(s, h, sizeof s);
    for (i = 0; i < 64; i++) {
        u32 a = s[7] + (TURN(s[4], 6) ^ TURN(s[4], 11) ^ TURN(s[4], 25)) + ((s[4] & s[5]) ^ (~s[4] & s[6])) + K[i] + w[i];
        u32 b = (TURN(s[0], 2) ^ TURN(s[0], 13) ^ TURN(s[0], 22)) + ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
        memmove(s + 1, s, 28);
        s[4] += a;
        s[0] = a + b;
    }
    for (i = 0; i < 8; i++) h[i] += s[i];
}

static int sha_is(const u8 *p, size_t n, const u8 *want)
{
    u32 h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    u8 last[128] = { 0 };
    size_t left = n, size;
    int i;
    for (; left >= 64; left -= 64, p += 64) sha_block(h, p);
    memcpy(last, p, left);
    last[left] = 0x80;
    size = left < 56 ? 64 : 128;
    for (i = 0; i < 8; i++) last[size - 1 - (size_t)i] = (u8)((u64)n * 8 >> (8 * i));
    sha_block(h, last);
    if (size == 128) sha_block(h, last + 64);
    for (i = 0; i < 32; i++) if ((u8)(h[i / 4] >> (24 - 8 * (i % 4))) != want[i]) return 0;
    return 1;
}

/* ------------------------------------------------------------- the stream */

static lzma_stream lz = LZMA_STREAM_INIT;

/* Inno Setup writes the plain data of LZMA or LZMA2, after its few bytes of
 * properties. How many those were, or 0. */
static size_t start_stream(const u8 *p, size_t n, int lzma2)
{
    lzma_filter f[2] = { { lzma2 ? LZMA_FILTER_LZMA2 : LZMA_FILTER_LZMA1, NULL }, { LZMA_VLI_UNKNOWN, NULL } };
    size_t props = lzma2 ? 1 : 5;
    lzma_ret rc;
    if (n < props || lzma_properties_decode(&f[0], NULL, p, props) != LZMA_OK) return 0;
    rc = lzma_raw_decoder(&lz, f);
    free(f[0].options);
    if (rc != LZMA_OK) return 0;
    lz.next_in = p + props;
    lz.avail_in = n - props;
    return props;
}

static size_t read_stream(u8 *to, size_t n)
{
    lz.next_out = to;
    lz.avail_out = n;
    while (lz.avail_out) {
        size_t in = lz.avail_in, out = lz.avail_out;
        lzma_ret rc = lzma_code(&lz, LZMA_RUN);
        if (rc != LZMA_OK || (in == lz.avail_in && out == lz.avail_out)) break;
    }
    return n - lz.avail_out;
}

/* A block of the installer's own data: a checksum over the size and a byte
 * that says whether it is compressed, then pieces of 4096 bytes, each after a
 * checksum of its own. Returns where the block ends, or NULL. */
static const u8 *read_block(const u8 *p, const u8 *end, u8 **out, size_t *size)
{
    int wide, packed;
    u64 stored = 0;
    u8 *raw, *o = NULL;
    size_t n = 0, got = 0, cap = 0;
    for (wide = 0; wide < 2; wide++) {   /* the size has 4 bytes, and since 6.7 it has 8 */
        size_t head = wide ? 9 : 5;
        if ((size_t)(end - p) < 4 + head || lzma_crc32(p + 4, head, 0) != at32(p)) continue;
        stored = wide ? at64(p + 4) : at32(p + 4);
        packed = p[3 + head];
        p += 4 + head;
        break;
    }
    if (wide == 2 || stored > (u64)(end - p) || !(raw = malloc(stored + 1))) return NULL;
    end = p + stored;
    while (p < end) {
        size_t k = (size_t)(end - p) > 4100 ? 4096 : (size_t)(end - p) - 4;
        if (end - p < 5 || lzma_crc32(p + 4, k, 0) != at32(p)) { free(raw); return NULL; }
        memcpy(raw + n, p + 4, k);
        n += k;
        p += 4 + k;
    }
    if (!packed) { *out = raw; *size = n; return end; }
    if (!start_stream(raw, n, 0)) { free(raw); return NULL; }
    for (;;) {
        size_t k;
        u8 *q;
        if (cap > 1u << 28 || !(q = realloc(o, cap += 1 << 20))) { free(raw); free(o); return NULL; }
        o = q;
        k = read_stream(o + got, cap - got);
        got += k;
        if (got < cap) break;
    }
    free(raw);
    *out = o;
    *size = got;
    return end;
}

/* --------------------------------------------------- where the files are */

typedef struct { u64 start, inside, size, packed; const u8 *sha; } Place;
static Place *places;
static int nplaces;

static int find_places(const u8 *b, size_t size)
{
    size_t wide, step;
    for (wide = 4; wide <= 8; wide += 4)
        for (step = 60 + wide; step <= 200; step++) {
            int n = (int)(size / step), i;
            if (size % step || n < 4 || !(places = realloc(places, (size_t)n * sizeof *places))) continue;
            for (i = 0; i < n; i++) {
                const u8 *p = b + step * (size_t)i;
                Place *q = &places[i];
                if (at32(p) || at32(p + 4)) break;                       /* everything is in this one file */
                q->start = wide == 8 ? at64(p + 8) : at32(p + 8);
                q->inside = at64(p + 8 + wide);
                q->size = at64(p + 16 + wide);
                q->packed = at64(p + 24 + wide);
                q->sha = p + 32 + wide;
                if (q->size > 1u << 30 || q->packed > 1u << 31) break;
                if (i && q->start == q[-1].start ? q->inside != q[-1].inside + q[-1].size || q->packed != q[-1].packed
                                                 : q->inside || (i && q->start < q[-1].start)) break;
            }
            if (i == n) { nplaces = n; return 0; }
        }
    return -1;
}

/* ------------------------------------------------- what the files are called */

typedef struct { const u8 *after; char name[200]; } Name;
static Name *names;
static int nnames;

static void find_names(const u8 *b, size_t size)
{
    static const u8 app[] = { '{', 0, 'a', 0, 'p', 0, 'p', 0, '}', 0, '\\', 0 };
    const u8 *p = b, *end = b + size;
    while ((p = memmem(p, (size_t)(end - p), app, sizeof app))) {
        u32 n = p - b >= 4 ? at32(p - 4) : 0, i;
        const u8 *s = p + sizeof app;
        Name *q;
        p += 2;
        if (n % 2 || n <= sizeof app || n > 380 || n > (size_t)(end - (s - sizeof app)) || !(q = realloc(names, (size_t)(nnames + 1) * sizeof *q))) continue;
        names = q;
        q += nnames;
        n = (n - (u32)sizeof app) / 2;
        for (i = 0; i < n && s[2 * i] >= 32 && s[2 * i] < 127 && !s[2 * i + 1]; i++) q->name[i] = (char)s[2 * i];
        if (i < n) continue;
        q->name[n] = 0;
        q->after = s + 2 * n;
        nnames++;
    }
}

/* After its strings the record of a file has the number of its place. Finds
 * out how many strings and which byte: then the numbers count up to the last. */
static int join(const u8 *end, int *number)
{
    int strings, first, i;
    size_t at;
    for (strings = 4; strings < 24; strings++)
        for (at = 0; at < 120; at++)
            for (first = 0; first < nnames && first < 8; first++) {
                int most = -1;
                for (i = 0; i < nnames; i++) number[i] = -1;
                for (i = first; i < nnames && most < nplaces - 1; i++) {
                    const u8 *p = names[i].after;
                    int k;
                    u32 v;
                    for (k = 0; k < strings && end - p >= 4 && at32(p) <= (size_t)(end - p) - 4; k++) p += 4 + at32(p);
                    if (k < strings || (size_t)(end - p) < at + 4) break;
                    v = at32(p + at);
                    if (v > (u32)(most + 1)) break;
                    number[i] = (int)v;
                    if ((int)v > most) most = (int)v;
                }
                if (most == nplaces - 1) return 0;
            }
    return -1;
}

/* The place of a file in FOLDER; NULL when the voice doesn't need it. */
static const char *wanted(const char *name)
{
    static char out[256];
    static const char *const folders[] = { "Ivx330", "Voices Ivx330" };
    int i;
    if (!strcasecmp(name, "infovox_host.dll")) return "infovox_host.dll";
    for (i = 0; i < 2; i++) {
        size_t n = strlen(folders[i]);
        if (strncasecmp(name, folders[i], n) || name[n] != '\\' || !name[n + 1] || name[n + 1] == '.' || strpbrk(name + n + 1, "\\/:")) continue;
        snprintf(out, sizeof out, "%s/%s", folders[i], name + n + 1);
        return out;
    }
    return NULL;
}

/* Programs are stored with the addresses in their calls changed, 64 kilobytes
 * at a time, because that packs better. This changes them back. */
static void calls_back(u8 *b, size_t size)
{
    size_t from, i;
    for (from = 0; from < size; from += 65536) {
        size_t n = size - from < 65536 ? size - from : 65536;
        u8 *p = b + from;
        for (i = 0; n >= 5 && i < n - 4; ) {
            u32 v;
            if (p[i] != 0xe8 && p[i] != 0xe9) { i++; continue; }
            i++;
            if (p[i + 3] == 0 || p[i + 3] == 0xff) {
                v = at32(p + i) - (u32)(from + i + 4);
                if (v & 0x800000) p[i + 3] = (u8)~p[i + 3];
                p[i] = (u8)v; p[i + 1] = (u8)(v >> 8); p[i + 2] = (u8)(v >> 16);
            }
            i += 4;
        }
    }
}

static int write_file(const char *path, const u8 *b, size_t n)
{
    FILE *f = fopen(path, "wb");
    int bad = !f || fwrite(b, 1, n, f) != n;
    if (f && fclose(f)) bad = 1;
    if (bad) fprintf(stderr, "%s could not be written: %s\n", path, strerror(errno));
    return bad;
}

int main(int argc, char **argv)
{
    static const u8 id[12] = { 'r', 'D', 'l', 'P', 't', 'S', 0xcd, 0xe6, 0xd7, 0x7b, 0x0b, 0x2a };
    const u8 *file, *end, *t, *p, *q = NULL, *data = NULL;
    u8 *first, *second;
    size_t nfirst, nsecond;
    u64 head = 0, stream = 0;
    struct stat st;
    int fd, i, k, done = 0, *number;
    char path[4096];

    if (argc != 3) { fputs("usage: unpack INSTALLER FOLDER\n", stderr); return 2; }
    fd = open(argv[1], O_RDONLY | O_CLOEXEC);
    if (fd < 0 || fstat(fd, &st)) { fprintf(stderr, "%s: %s\n", argv[1], strerror(errno)); return 1; }
    if (st.st_size < 4096) return damaged("it is too short");
    file = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (file == MAP_FAILED) { fprintf(stderr, "%s: %s\n", argv[1], strerror(errno)); return 1; }
    end = file + st.st_size;

    /* The table is in the program at the front; its checksum tells it from
     * the same letters elsewhere. Version 1 has 4 bytes for a place, 2 has 8. */
    for (t = file; !data && (t = memmem(t, (size_t)(end - t), id, sizeof id)); t++) {
        size_t n;
        if (end - t < 64) break;
        if (at32(t + 12) == 1) {
            n = 40;
            head = at32(t + 32);
            stream = at32(t + 36);
        } else {
            n = 60;
            head = at64(t + 40);
            stream = at64(t + 48);
        }
        if (lzma_crc32(t, n, 0) == at32(t + n)) data = file + stream;
    }
    if (!data) return damaged("it is not made with Inno Setup 6, or not complete");
    if (head > (u64)st.st_size - 200 || stream > (u64)st.st_size - 5 || !stream) return damaged("it is not complete");

    /* 64 bytes say the version. Since 6.5 a record about encryption follows. */
    p = file + head;
    if (memcmp(p, "Inno Setup Setup Data (", 23)) return damaged("it is not made with Inno Setup");
    for (k = 64; k <= 160 && !q; k++) q = read_block(p + k, end, &first, &nfirst);
    if (!q || !read_block(q, end, &second, &nsecond)) {
        fprintf(stderr, "%.63s\n", (const char *)p);
        for (i = 64; i < 192; i++) fprintf(stderr, "%02x%s", p[i], i % 32 == 31 ? "\n" : " ");
        return damaged("this version of Inno Setup is not known here");
    }
    if (find_places(second, nsecond)) {
        fprintf(stderr, "%.63s; %zu bytes\n", (const char *)p, nsecond);
        for (i = 0; i < 384 && i < (int)nsecond; i++) fprintf(stderr, "%02x%s", second[i], i % 32 == 31 ? "\n" : " ");
        return damaged("its list of files is not understood");
    }
    find_names(first, nfirst);
    number = calloc((size_t)nnames + 1, sizeof *number);
    if (!number || join(first + nfirst, number)) {
        fprintf(stderr, "%.63s; %d places, %d names\n", (const char *)p, nplaces, nnames);
        for (k = 0; k < nnames && k < 3; k++) {
            fprintf(stderr, "%s\n", names[k].name);
            for (i = 0; i < 192; i++) fprintf(stderr, "%02x%s", names[k].after[i], i % 32 == 31 ? "\n" : " ");
        }
        return damaged("the names of its files are not understood");
    }

    /* the files, in the order of the stream */
    mkdir(argv[2], 0755);
    snprintf(path, sizeof path, "%s/Ivx330", argv[2]); mkdir(path, 0755);
    snprintf(path, sizeof path, "%s/Voices Ivx330", argv[2]); mkdir(path, 0755);
    for (i = 0; i < nplaces; i++) {
        const Place *l = &places[i];
        const char *to = NULL;
        u8 *b;
        if (!l->inside) {                /* here a stream starts */
            const u8 *s = data + l->start;
            if (l->start > (u64)(end - data) - 5 || l->packed > (u64)(end - data) - l->start - 4 || memcmp(s, "zlb\x1a", 4)) return damaged("it is not complete");
            if (!(s[4] <= 40 ? start_stream(s + 4, l->packed, 1) : start_stream(s + 4, l->packed, 0))) return damaged("its data is packed in another way");
        }
        if (!(b = malloc(l->size + 1))) { fputs("There is not enough memory.\n", stderr); return 1; }
        if (read_stream(b, l->size) != l->size) return damaged("a part of it is broken");
        for (k = 0; k < nnames && !to; k++) if (number[k] == i) to = wanted(names[k].name);
        if (to) {
            if (!sha_is(b, l->size, l->sha)) {
                calls_back(b, l->size);
                if (!sha_is(b, l->size, l->sha)) { fprintf(stderr, "%s\n", to); return damaged("a file in it is broken"); }
            }
            snprintf(path, sizeof path, "%s/%s", argv[2], to);
            if (write_file(path, b, l->size)) return 1;
            done++;
        }
        free(b);
    }
    if (!done) return damaged("Infovox 330 is not in it");
    return 0;
}
