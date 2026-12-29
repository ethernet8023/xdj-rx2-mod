/* artist_name.c — ARTIST IN TITLE: "Title - Artist" in the browse list and on the decks
 * (rbp v1.43, RAM only).
 *
 * SPDX-License-Identifier: MPL-2.0
 *
 * The artist is appended to the title text before rbp's UI gets it, so the stock list row and the
 * stock deck title field draw it, in their own font, and cut it off where the field ends. No
 * drawing code is touched and nothing polls: the work happens once per list row rbp requests and
 * once per loaded track.
 *
 * Browse list (DB server task): DBSMain_ListBufRec2CommCmd (0x1c9b34) turns a list record into
 * the 72-byte command sent to the list client: +24 content id, +28 title size in bytes with its
 * terminator, +32 title (UTF-16, edbmalloc, freed with the command), +44 type of column 1 | type
 * of column 2 << 8. Record: +0 id, +16/+17 the two types, +18 bits 0-2 database kind if set.
 * Track rows (type 4 or 101) of a rekordbox database (kind 1) get the artist from djdbContent
 * (idxContent, column 5 = artist id) and DsqlArtist_GetName. The database is selected for this
 * task while the command runs, as rbp's own DsqlContent_GetAutoLoadHotcue in there relies on it.
 * Files browsed in FOLDER keep their file name: their tags are only read on load.
 *
 * Deck title (DB client task): DbReqSongData (0x229f84) asks GetOneData_SongInfo (0x2292c8) for
 * type 4 (title) and 15 (key) and sends both to the UI task. The hook recognises the title call
 * by its return address and asks for type 7 (artist) the same way; this also covers files
 * without a rekordbox database, from their tags. rbp often answers the title from the list row it
 * already has, which the browse hook has extended: join() leaves such a title alone. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>

#define FN_REC2CMD   0x001c9b34u
#define FN_ONEDATA   0x002292c8u
#define RET_TITLE    0x0022a0acu        /* DbReqSongData, behind its title request */
#define FN_MALLOC    0x00140098u        /* edbmalloc_core(bytes) */
#define FN_FREE      0x001402d4u        /* edbfree_core(p) */
#define FN_FREESTR   0x0021deb0u        /* dbcl_FreeString(item) */
#define FN_SELECT    0x00392114u
#define FN_NEXTROW   0x00392a28u
#define FN_COLUMN    0x00392ac0u
#define FN_CLOSE     0x003927d4u
#define FN_ARTIST    0x0023cb58u        /* DsqlArtist_GetName(id, &text) */
#define TBL_CONTENT  0x004e8aa0u        /* "djdbContent", +16 "idxContent" */
#define KEY_IS       0x004aefa0u        /* "=" */
#define T_TITLE      4
#define T_TITLE2     101
#define T_ARTIST     7
#define MAX_CHARS    120                /* no field shows more */

static int g_rtfd = -2;
static void rtlogf(const char *fmt, ...){
    char b[200]; va_list ap; va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b - 1, fmt, ap); va_end(ap);
    if (n < 0) return; if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n] = '\n';
    if (g_rtfd == -2) g_rtfd = open("/dev/shm/artistname-rt.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (g_rtfd >= 0) (void)write(g_rtfd, b, n + 1);
}
static void rawlog(const char *s){ (void)write(2, s, strlen(s)); }

#include "../shared-code/rx2modmenu.c"
static volatile int32_t *g_on = &g_rx2mm_always_on;

#define CALL(type, addr) ((type)(uintptr_t)(addr))
typedef void *(*malloc_fn)(unsigned);
typedef void (*ptr_fn)(void *);

static unsigned wlen(const uint16_t *s){ unsigned n = 0; while (s[n]) n++; return n; }

static int same(const uint16_t *a, const uint16_t *b, unsigned n){     /* A-Z = a-z */
    for (unsigned i = 0; i < n; i++){
        unsigned x = a[i], y = b[i];
        if (x - 'A' < 26) x += 32;
        if (y - 'A' < 26) y += 32;
        if (x != y) return 0;
    }
    return 1;
}
/* does the title already read "... - artist" or "artist - ..."? */
static int has_artist(const uint16_t *t, unsigned nt, const uint16_t *a, unsigned na){
    static const uint16_t sep[3] = { ' ', '-', ' ' };
    if (nt < na + 3) return 0;
    return (same(t + nt - na, a, na) && same(t + nt - na - 3, sep, 3)) || (same(t, a, na) && same(t + na, sep, 3));
}

/* "title - artist" in a new edbmalloc block (*chars = its length), 0 = leave the title alone */
static uint16_t *join(const uint16_t *title, const uint16_t *artist, unsigned *chars){
    if (!title || !artist || !artist[0]) return 0;
    unsigned t = wlen(title), a = wlen(artist);
    if (t == 0 || t + 4 > MAX_CHARS || has_artist(title, t, artist, a)) return 0;
    if (a > MAX_CHARS - t - 3) a = MAX_CHARS - t - 3;
    if ((artist[a - 1] & 0xfc00) == 0xd800) a--;                /* no half surrogate pair */
    uint16_t *s = CALL(malloc_fn, FN_MALLOC)((t + 3 + a + 1) * 2);
    if (!s) return 0;
    memcpy(s, title, t * 2);
    s[t] = ' '; s[t + 1] = '-'; s[t + 2] = ' ';
    memcpy(s + t + 3, artist, a * 2);
    s[t + 3 + a] = 0;
    *chars = t + 3 + a;
    return s;
}

/* the artist id of a track of the selected rekordbox database, 0 = none */
static uint32_t artist_id(uint32_t content){
    uint32_t err = 0, id = 0; uint8_t null = 0;
    const uint32_t *arg = &content;
    void *rows = CALL(void *(*)(uint32_t *, const char *, const char *, void *, int, int, const char *, int, const uint32_t **), FN_SELECT)
        (&err, (const char *)TBL_CONTENT, (const char *)TBL_CONTENT + 16, 0, 0, 0, (const char *)KEY_IS, 1, &arg);
    if (!rows) return 0;
    if (!err){
        void *row = CALL(void *(*)(void *, uint32_t *), FN_NEXTROW)(rows, &err);
        if (row){
            const uint32_t *v = CALL(const uint32_t *(*)(void *, int, uint8_t *), FN_COLUMN)(row, 5, &null);
            if (v && !((uintptr_t)v & 3) && !null) id = *v;
        }
    }
    CALL(int (*)(void *), FN_CLOSE)(rows);
    return id;
}

static uint32_t *g_tramp;               /* per function: its first two instructions, then a jump behind them */
enum { TR_REC = 0, TR_ONE = 4 };

typedef char *(*rec2cmd_fn)(void *, const uint8_t *, int, int, uint32_t, uint32_t);
static char *hook_rec2cmd(void *ctx, const uint8_t *rec, int slot, int kind, uint32_t a5, uint32_t a6){
    char *cmd = ((rec2cmd_fn)(g_tramp + TR_REC))(ctx, rec, slot, kind, a5, a6);
    if (!cmd || !*g_on) return cmd;
    unsigned type = cmd[44], type2 = cmd[45];
    if (type != T_TITLE && type != T_TITLE2) return cmd;
    if (type2 == T_ARTIST) return cmd;                          /* the list has an artist column */
    if (slot != 1 && (rec[18] & 7)) kind = rec[18] & 7;
    uint32_t id = *(uint32_t *)(cmd + 24);
    if (kind != 1 || !id) return cmd;
    uint32_t aid = artist_id(id);
    if (!aid || aid == 0xffffffffu) return cmd;                 /* rbp answers these with constants */
    uint16_t *artist = 0;
    if (CALL(int (*)(uint32_t, uint16_t **), FN_ARTIST)(aid, &artist) != 0 || !artist) return cmd;
    unsigned n;
    uint16_t **title = (uint16_t **)(cmd + 32), *s = join(*title, artist, &n);
    CALL(ptr_fn, FN_FREE)(artist);
    if (s){
        CALL(ptr_fn, FN_FREE)(*title);
        *title = s;
        *(uint32_t *)(cmd + 28) = n * 2 + 2;
    }
    return cmd;
}

typedef struct { uint32_t key; uint16_t *text; uint32_t rest[8]; } DbItem;     /* 40 bytes */
typedef int (*onedata_fn)(void *, void *, uint32_t, uint32_t, uint32_t, DbItem *);
static int hook_onedata(void *ctx, void *info, uint32_t lo, uint32_t hi, uint32_t type, DbItem *out){
    onedata_fn stock = (onedata_fn)(g_tramp + TR_ONE);
    uintptr_t ret = (uintptr_t)__builtin_return_address(0);
    int rc = stock(ctx, info, lo, hi, type, out);
    if (rc != 0 || ret != RET_TITLE || type != T_TITLE || !*g_on) return rc;
    DbItem a; memset(&a, 0, sizeof a);
    if (stock(ctx, info, lo, hi, T_ARTIST, &a) == 0){
        unsigned n;
        uint16_t *s = join(out->text, a.text, &n);
        CALL(ptr_fn, FN_FREESTR)(&a);
        if (s){ CALL(ptr_fn, FN_FREE)(out->text); out->text = s; }
    }
    return rc;
}

static const struct { uint32_t fn, w0, w1; int tr; void *hook; } DET[] = {
    { FN_REC2CMD, 0xe92d4ff0u, 0xe1a06000u, TR_REC, (void *)hook_rec2cmd },     /* push {..}; mov r6, r0 */
    { FN_ONEDATA, 0xe92d4070u, 0xe24dd048u, TR_ONE, (void *)hook_onedata },     /* push {..}; sub sp, sp, #72 */
};
#define N(a) (sizeof(a) / sizeof((a)[0]))

static int g_ok;
__attribute__((constructor))
static void artistname_init(void){
    for (unsigned i = 0; i < N(DET); i++){
        volatile uint32_t *f = (volatile uint32_t *)(uintptr_t)DET[i].fn;
        if (f[0] != DET[i].w0 || f[1] != DET[i].w1){ rtlogf("artistname: code is not firmware 1.43's, not registering"); return; }
    }
    g_tramp = mmap(0, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (g_tramp == MAP_FAILED){ rtlogf("artistname: no trampoline page"); return; }
    for (unsigned i = 0; i < N(DET); i++){
        uint32_t *t = g_tramp + DET[i].tr;
        t[0] = DET[i].w0; t[1] = DET[i].w1; t[2] = 0xE51FF004u; t[3] = DET[i].fn + 8;   /* ldr pc,[pc,#-4] */
    }
    __builtin___clear_cache((char *)g_tramp, (char *)(g_tramp + 8));
    g_ok = 1;
    g_on = rx2mod_register("ARTIST IN TITLE", RX2MM_START(1));
    rx2menu_prepare();
    rx2mm_start_watcher();
    rtlogf("artistname: registered, switch %s", *g_on ? "ON" : "OFF");
}

__attribute__((visibility("default")))
int artistname_install(void){
    if (!g_ok){ rawlog("[artistname] not firmware 1.43\n"); return -1; }
    int bad = 0;
    long pg = sysconf(_SC_PAGESIZE);
    for (unsigned i = 0; i < N(DET); i++){
        void *base = (void *)(uintptr_t)(DET[i].fn & ~((uint32_t)pg - 1));
        if (mprotect(base, 2 * pg, PROT_READ | PROT_WRITE | PROT_EXEC) != 0){ bad++; continue; }
        rx2mm_note(DET[i].fn, 2, 0);
        volatile uint32_t *f = (volatile uint32_t *)(uintptr_t)DET[i].fn;
        f[1] = (uint32_t)(uintptr_t)DET[i].hook;
        f[0] = 0xE51FF004u;
        __builtin___clear_cache((char *)f, (char *)(f + 2));
        mprotect(base, 2 * pg, PROT_READ | PROT_EXEC);
    }
    if (bad) rawlog("[artistname] commit FAIL\n");
    if (rx2menu_install() < 0){ rawlog("[artistname] modmenu commit FAIL\n"); bad++; }
    return bad ? -bad : 0;
}
