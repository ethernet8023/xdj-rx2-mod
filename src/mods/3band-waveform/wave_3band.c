/* wave_3band.c — 3BAND waveform beside BLUE and RGB (rbp v1.43, RAM only).
 *
 * SPDX-License-Identifier: MPL-2.0
 *
 * Credits: JaNeinHub/XDJ-RX-Mod was the first RGB / 3-band waveform mod for the XDJ-RX and the inspiration,
 * by way of thomas-alrek/xdj-rx-tools. The colours and the height of the bands follow xdj-rx-tools and Deep
 * Symmetry's beat-link. This is an implementation of its own for the RX2.
 *
 * SHORTCUT > WAVEFORM COLOR gets a third choice, 3BAND: low, mid and high of the music as three
 * layers in three colours, for the scrolling waveform and for the track overview below it. The data
 * is the one rekordbox 6/7 writes for the CDJ-3000 (<track>/ANLZ0000.2EX: PWV7 = detail, 150 columns
 * per second, PWV6 = overview, 1200 columns, 3 bytes low/mid/high each). Tracks without it keep RGB.
 *
 * The choice is the official value 4 of DEVSETTING.DAT (1 = blue, 3 = RGB, 4 = 3 band), so rbp's own
 * code keeps it on the stick, per stick. Without the mod such a stick shows blue.
 *
 * Way of the data (no task, no timer and no large buffer of its own):
 *   rbp loads the RGB waveform of a track in its database task and hands it to a per-deck cache of
 *   allocated blocks. With 3BAND chosen, the same task reads PWV7/PWV6 right after it through rbp's
 *   own reader, and the block goes into the cache with the three bars per column (3 bytes) behind the
 *   stock data. rbp owns and frees it like any other. The UI keeps 8 bytes per column, of which it
 *   uses 1 + 4: the bars go into the 3 unused ones. Drawing a column is then the stock work: up to
 *   52 pixels, in the colours of the bars.
 *
 * Detours (prologues position independent, kept in trampolines):
 *   0x0014e504  CmnFunc_CmnInfo_Ex_WaveDisplay_Req(deck, mid, kind)  cached? -> 0 = load it
 *   0x000c6164  TotalCueWave_GetDBEx_WaveData(deck, mid, kind)       load it (deck task)
 *   0x00221864  dbcl_GetSpecifiedAtomInfo(conn, id, tag, ext, ..)    read from the analysis file (database
 *               task): behind PWV5 (detail) also PWV7, behind PWV4 (overview) also PWV6
 *   0x00106a5c  Ui_ExWaveRenewFlgCheck(deck)      1 = new waveform for the UI
 *   0x0020c49c  ui_PlayMode_Wave_SetUpData(player, x, first, end, zoom in s0)   one column
 *   0x0023edd4  ui_Counter_FillWaveBuff_New()     the overview (RGB)
 *   0x0014eaa8  CmnFunc_CmnInfo_SetDevSetWaveFormColor(dev, slot, colour, r3)
 *   0x0024cdb0  ui_CTRL_SHORTCUT_Set()            which picture each SHORTCUT button shows
 *   0x00270810  TouchPanelHandler::solveCoordToKey(status, mode)     remembers the last touch
 * Words: the colour getter reads 4 as 3 (RGB) for all stock code; the setter and the check of a
 * stick's settings let 4 pass. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>

/* ======================= runtime log ======================= */
static int g_rtfd = -2;
static void rtlogf(const char *fmt, ...){
    char b[200]; va_list ap; va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b - 1, fmt, ap); va_end(ap);
    if (n < 0) return; if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n] = '\n';
    if (g_rtfd == -2) g_rtfd = open("/dev/shm/wave3band-rt.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (g_rtfd >= 0 && lseek(g_rtfd, 0, SEEK_END) > 65536) (void)ftruncate(g_rtfd, 0);   /* RAM log stays small */
    if (g_rtfd >= 0) (void)write(g_rtfd, b, n + 1);
}
static void rawlog(const char *s){ (void)write(2, s, strlen(s)); }

#include "../shared-code/rx2modmenu.c"

#define U32(a)  (*(volatile uint32_t *)(uintptr_t)(a))
#define N(a)    (sizeof (a) / sizeof (a)[0])
#define BAND3   4                        /* DEVSETTING.DAT value */

/* ======================= detours and trampolines ======================= */
enum { T_REQ, T_LOAD, T_ATOM, T_RENEW, T_COL, T_OVER, T_SET, T_SC, T_TOUCH };
static uint32_t *g_tr;                   /* 5 words each: two stock words, jump behind them, literal */
#define STOCK(i) ((void *)(g_tr + 5 * (i)))

static int hook_req(int deck, const uint8_t *mid, int kind);
static int hook_load(int deck, const uint8_t *mid, int kind);
typedef int (*atom_fn)(void *, uint32_t, const char *, const char *, uint32_t *, void **, uint32_t *);
static int hook_atom(void *conn, uint32_t id, const char *tag, const char *ext, uint32_t *size, void **buf, uint32_t *n);
static int hook_renew(int deck);
typedef void (*col_fn)(int, int, uint32_t, uint32_t, float) __attribute__((pcs("aapcs-vfp")));
static void hook_col(int pl, int x, uint32_t i, uint32_t end, float zoom) __attribute__((pcs("aapcs-vfp")));
static void hook_over(void);
static void hook_set(uint32_t dev, uint32_t slot, uint32_t colour, uint32_t r3);
static void hook_sc(void);
static void hook_touch(void *self, const uint32_t *status, const void *mode);

static const struct { uint32_t fn, w0, w1; void *hook; } DET[] = {
    [T_REQ]   = { 0x0014e504u, 0xe92d40f8u, 0xe1a06001u, (void *)hook_req },
    [T_LOAD]  = { 0x000c6164u, 0xe92d47f0u, 0xe1a05000u, (void *)hook_load },
    [T_ATOM]  = { 0x00221864u, 0xe92d4ff0u, 0xe3500000u, (void *)hook_atom },
    [T_RENEW] = { 0x00106a5cu, 0xe92d4ff0u, 0xe24dd00cu, (void *)hook_renew },
    [T_COL]   = { 0x0020c49cu, 0xe92d4ff0u, 0xed2d8b02u, (void *)hook_col },
    [T_OVER]  = { 0x0023edd4u, 0xe92d4ff0u, 0xe30910e8u, (void *)hook_over },
    [T_SET]   = { 0x0014eaa8u, 0xe92d40f8u, 0xe2504000u, (void *)hook_set },
    [T_SC]    = { 0x0024cdb0u, 0xe92d47f0u, 0xe59f3868u, (void *)hook_sc },
    [T_TOUCH] = { 0x00270810u, 0xe92d45f0u, 0xe1a07002u, (void *)hook_touch },
};
static const struct { uint32_t at, stock, word; } WORDS[] = {
    { 0x0014e9b4u, 0xe3500003u, 0xe3500002u },     /* getter: cmp r0,#3   -> cmp   r0,#2 */
    { 0x0014e9b8u, 0x13500001u, 0x83a00003u },     /*         cmpne r0,#1 -> movhi r0,#3 */
    { 0x0014e9bcu, 0x13a00001u, 0x93a00001u },     /*         movne r0,#1 -> movls r0,#1 */
    { 0x0014eb00u, 0xe3530002u, 0xe3530003u },     /* setter: colour 1..3 -> 1..4 */
    { 0x0014e91cu, 0xe3520002u, 0xe3520003u },     /* check of a stick's settings: the same */
};

/* The mods are in use: from the install until the stick with them is pulled (the unload clears
 * menu_pid first and leaves the hooks in for 0.8 s more). */
static int32_t g_pid;
static int live(void){ return g_reg && g_reg->menu_pid == g_pid; }

/* ======================= rbp's data ======================= */
#define CMNINFO   0x01e4d97cu
#define WK(deck)  (0x01e28810u + (uint32_t)(deck) * 0x113e8u)           /* CueWaveGetTASK */
#define UIWK(deck)(0x01e6b3b0u + (uint32_t)(deck) * 0x1e898u)           /* stUiExWaveWk */
#define BLOCK(deck) (0x039aa7f8u + (uint32_t)(deck) * 0x2ee20u)         /* ui_PlayModeWaveData */
#define MAXCOL    540000u

static void *(*const edb_malloc)(uint32_t) = (void *(*)(uint32_t))0x00140098u;
static void  (*const edb_free)(void *)     = (void (*)(void *))0x001402d4u;
static uint8_t *(*const cache_find)(int, const uint8_t *) = (uint8_t *(*)(int, const uint8_t *))0x000cabecu;

/* the colour a stick is set to, as it is stored (the getter's table access) */
static int colour_of(uint32_t dev, uint32_t slot){
    if (dev > 44 || slot - 1 > 4) return 1;
    if (dev && (dev == U32(CMNINFO + 0x17cc) || dev == U32(CMNINFO + 0x17d0))) dev = 0;
    return *(volatile uint8_t *)(uintptr_t)(CMNINFO + dev * 0x494 + slot * 0xbc + 0x3200 + 0x3a);
}

/* A cached RGB waveform: {u32 count, bytes; u16 2, 150; u8 3, 5; ..; void *data; u16 data[count]}.
 * Ours has this behind it: */
typedef struct {
    uint32_t magic, count;
    uint8_t  over[900];                  /* overview: 300 columns, rows of low, mid, high (0..34) */
    uint8_t  rows[];                     /* detail: count columns, rows of low, mid, high (0..46) */
} Bands;
#define BMAGIC 0x444e4233u               /* "3BND" */
static Bands *bands_of(void *wave, uint32_t size){
    if (!wave || size < 20) return 0;
    uint32_t n = *(uint32_t *)wave, off = (20 + 2 * n + 3) & ~3u;
    if (n > MAXCOL || size < off + sizeof(Bands) + 3 * n) return 0;     /* a stock block is smaller */
    Bands *b = (Bands *)((uint8_t *)wave + off);
    return b->magic == BMAGIC && b->count == n ? b : 0;
}

/* ======================= loading ======================= */
/* One load at a time asks the database task for the bands too. */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile struct { int on; uint32_t id; void *detail, *over; } g_want;

static int hook_req(int deck, const uint8_t *mid, int kind){
    uint32_t ra = (uint32_t)(uintptr_t)__builtin_return_address(0);
    if (ra == 0x000c850cu && kind == 1 && live() && colour_of(mid[0], mid[1]) == BAND3){
        uint8_t *e = cache_find(deck, mid);
        if (e && *(uint32_t *)(e + 0x24) == 1 && !bands_of(*(void **)(e + 0xe3c), *(uint32_t *)(e + 0xe40)))
            return 0;                    /* cached without the bands: load again */
    }
    return ((int (*)(int, const uint8_t *, int))STOCK(T_REQ))(deck, mid, kind);
}

static uint32_t be32(const uint8_t *p){ uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
/* an atom as the reader returns it: u32 length, then tag, header size, size, entry size, count */
static const uint8_t *atom(const uint8_t *p, const char *tag, uint32_t *count){
    if (!p) return 0;
    uint32_t len; memcpy(&len, p, 4);
    const uint8_t *a = p + 4;
    if (len < 20 || memcmp(a, tag, 4)) return 0;
    uint32_t hdr = be32(a + 4), all = be32(a + 8), es = be32(a + 12), n = be32(a + 16);
    if (es != 3 || all > len || hdr < 20 || hdr > all || n > (all - hdr) / 3) return 0;
    *count = n;
    return a + hdr;
}
/* Rows of a bar. Detail, 46 rows: low x 0.6, mid x 0.45, high x 0.75, as the CDJ-3000 weighs them.
 * Overview, 34 rows: its highs are peaks (1.6 x the mean of the detail's, low and mid 0.6 x), so it
 * has weights of its own to show the same proportions. */
static const uint8_t WEIGHT[2][3] = { { 154, 115, 192 }, { 179, 118, 77 } };       /* /256 */
static uint8_t g_rows[2][3][256];
static void mkrows(void){
    for (int t = 0; t < 2; t++) for (int b = 0; b < 3; b++) for (int v = 0; v < 256; v++){
        int r = (v * WEIGHT[t][b] + 128) >> 8, top = t ? 34 : 46;
        g_rows[t][b][v] = r > top ? top : r;
    }
}

/* The bars of the overviews last loaded, by track. rbp loads the overview before the detail: from
 * the database task the stick is not known yet (key 0), with the detail it is (device | slot << 8). */
static struct { volatile uint32_t id; uint32_t key; uint8_t rows[900]; } g_ov[8];
static const uint8_t *over_find(uint32_t id, uint32_t key){
    const uint8_t *any = 0;
    for (unsigned i = 0; i < N(g_ov); i++) if (id && g_ov[i].id == id){
        if (g_ov[i].key == key) return g_ov[i].rows;
        if (!g_ov[i].key) any = g_ov[i].rows;
    }
    return any;
}
static void over_put(uint32_t id, uint32_t key, const uint8_t *rows){
    static unsigned next;
    unsigned i = 0;
    while (i < N(g_ov) && !(g_ov[i].id == id && g_ov[i].key == key)) i++;
    if (i == N(g_ov)) i = __sync_fetch_and_add(&next, 1) % N(g_ov);
    g_ov[i].id = 0; __sync_synchronize();
    memcpy(g_ov[i].rows, rows, 900); g_ov[i].key = key; __sync_synchronize();
    g_ov[i].id = id;
}
static void over_rows(uint8_t *out, const uint8_t *o, uint32_t n){        /* 1200 columns -> 300, the peaks */
    memset(out, 0, 900);
    for (uint32_t c = 0; o && n >= 300 && c < 300; c++)
        for (uint32_t k = c * n / 300; k < (c + 1) * n / 300; k++)
            for (int x = 0; x < 3; x++){
                uint8_t v = g_rows[1][x][o[3 * k + x]];
                if (v > out[3 * c + x]) out[3 * c + x] = v;
            }
}

static void *read_2ex(void *conn, uint32_t id, const char *tag){
    uint32_t sz = 0, n = 0; void *p = 0;
    if (((atom_fn)STOCK(T_ATOM))(conn, id, tag, "2EX", &sz, &p, &n) < 0 && p){ edb_free(p); p = 0; }
    return p;
}
static int hook_atom(void *conn, uint32_t id, const char *tag, const char *ext, uint32_t *size, void **buf, uint32_t *n){
    uint32_t ra = (uint32_t)(uintptr_t)__builtin_return_address(0);
    int r = ((atom_fn)STOCK(T_ATOM))(conn, id, tag, ext, size, buf, n);
    if (!conn || !live()) return r;
    if (ra == 0x00217c0cu && g_want.on && g_want.id == id){              /* GetRGBParWaveData */
        g_want.detail = read_2ex(conn, id, "PWV7");
        if (g_want.detail) g_want.over = read_2ex(conn, id, "PWV6");
    } else if (ra == 0x002175b4u && (colour_of(0, 3) == BAND3 || colour_of(0, 4) == BAND3)){   /* ReqLoadWave */
        void *p = read_2ex(conn, id, "PWV6");
        uint32_t k = 0; const uint8_t *o = atom(p, "PWV6", &k);
        if (o){ uint8_t t[900]; over_rows(t, o, k); over_put(id, 0, t); }
        if (p) edb_free(p);
    }
    return r;
}

static int hook_load(int deck, const uint8_t *mid, int kind){
    int (*stock)(int, const uint8_t *, int) = (int (*)(int, const uint8_t *, int))STOCK(T_LOAD);
    if (kind != 1 || !live()) return stock(deck, mid, kind);
    int want = colour_of(mid[0], mid[1]) == BAND3;
    uint32_t id; memcpy(&id, mid + 4, 4);
    pthread_mutex_lock(&g_lock);
    g_want.id = id; g_want.detail = g_want.over = 0;
    __sync_synchronize();
    g_want.on = want;
    int r = stock(deck, mid, kind);
    g_want.on = 0;
    uint8_t *pd = g_want.detail, *po = g_want.over;
    pthread_mutex_unlock(&g_lock);
    if (!want) return r;

    void **pw = (void **)(uintptr_t)(WK(deck) + 0x10c04);
    uint32_t *ps = (uint32_t *)(uintptr_t)(WK(deck) + 0x10c08);
    uint32_t n = 0, no = 0, cnt = r && *pw ? *(uint32_t *)*pw : 0;
    const uint8_t *d = atom(pd, "PWV7", &n), *o = atom(po, "PWV6", &no);
    int done = 0;
    if (cnt && cnt <= MAXCOL && d && n){
        uint32_t off = (20 + 2 * cnt + 3) & ~3u, size = off + sizeof(Bands) + 3 * cnt;
        uint8_t *w = edb_malloc(size);
        if (w){
            memcpy(w, *pw, 20 + 2 * cnt);
            *(void **)(w + 16) = w + 20;
            Bands *b = (Bands *)(w + off);
            b->magic = BMAGIC; b->count = cnt;
            uint32_t m = n < cnt ? n : cnt;
            for (uint32_t i = 0; i < 3 * m; i += 3){
                for (int x = 0; x < 3; x++) b->rows[i + x] = g_rows[0][x][d[i + x]];
            }
            memset(b->rows + 3 * m, 0, 3 * (cnt - m));
            over_rows(b->over, o, no);
            void *old = *pw;
            *pw = w; *ps = size;
            edb_free(old);
            done = 1;
        }
    }
    rtlogf("deck %d track %u: %u columns, 3-band detail %u, overview %u -> %s", deck + 1, id, cnt, n, no,
           done ? "3BAND" : "RGB");
    if (pd) edb_free(pd);
    if (po) edb_free(po);
    return r;
}

/* ======================= UI: new waveform, mode of each deck ======================= */
static volatile uint8_t g_band[2];       /* the deck shows three bands */
static void buttons(int on);
static volatile uint8_t g_pend[6];       /* slots whose stick says 3BAND, read before the mod was in */

/* The overview is drawn again from its data (Ui_WaveRenewFlgCheck's flag). Only for a deck that has an
 * overview, grey (0x03a22860) or RGB (0x03a22f88): with the flag set and neither there, stock
 * ui_dataIO_Backup_CounterWaveData (0x001558f4) returns without giving rbp's dispatch lock back, and
 * every key is dead until the next power cycle. */
static void redraw_overview(int deck){
    if (U32(0x03a22860u + 916 * deck + 4) == 1 || U32(0x03a22f88u + 1816 * deck + 4) == 1)
        U32(CMNINFO + 4 * (deck + 1370) + 4) = 1;
}

static int hook_renew(int deck){
    uint32_t ra = (uint32_t)(uintptr_t)__builtin_return_address(0);
    int on = live();
    buttons(on);
    if (on) for (int s = 1; s < 6; s++) if (g_pend[s]){
        g_pend[s] = 0;
        if (colour_of(0, s) != BAND3)
            ((void (*)(uint32_t, uint32_t, uint32_t, uint32_t))STOCK(T_SET))(0, s, BAND3, 0);
    }
    int r = ((int (*)(int))STOCK(T_RENEW))(deck);
    if (ra != 0x00157934u || (unsigned)deck > 1) return r;
    static uint8_t was[2];
    if (!on){
        g_band[deck] = 0;
        if (was[deck]){ was[deck] = 0; redraw_overview(deck); }
        return r;
    }
    was[deck] = 1;
    if (r != 1) return r;
    uint32_t u = UIWK(deck);
    const uint8_t *mid = (const uint8_t *)(uintptr_t)(u + 4);
    Bands *b = 0;
    if (U32(u + 0xc) == 1 && colour_of(mid[0], mid[1]) == BAND3)
        b = bands_of((void *)(uintptr_t)U32(u + 0x1c), U32(u + 0x20));
    if (b){
        uint8_t *e = (uint8_t *)(uintptr_t)U32(BLOCK(deck) + 0x2ee18);
        const uint8_t *s = b->rows;
        for (uint32_t n = b->count; n; n--, e += 8, s += 3){ e[1] = s[0]; e[2] = s[1]; e[3] = s[2]; }
        over_put(*(const uint32_t *)(mid + 4), mid[0] | mid[1] << 8, b->over);
    }
    if (b || g_band[deck]) redraw_overview(deck);
    g_band[deck] = b != 0;
    return r;
}

/* ======================= drawing ======================= */
#define RGB(r, g, b) (uint16_t)(((r) >> 3) << 11 | ((g) >> 2) << 5 | (b) >> 3)
#define C_LOW   RGB(0x20, 0x53, 0xd9)
#define C_MID   RGB(0xf2, 0xaa, 0x3c)
#define C_BOTH  RGB(0xa9, 0x6b, 0x27)
#define C_HIGH  RGB(0xf8, 0xee, 0xda)
#define PITCH   536                      /* pixels per line of the play mode canvas */

/* one column, foot at p, upwards; returns behind the top row drawn */
static inline uint16_t *bars(uint16_t *p, int step, int lo, int mi, int hi){
    int both = lo < mi ? lo : mi, top = lo > mi ? lo : mi, k = 0;
    uint16_t c = lo > mi ? C_LOW : C_MID;
    for (; k < hi; k++, p -= step) *p = C_HIGH;
    for (; k < both; k++, p -= step) *p = C_BOTH;
    for (; k < top; k++, p -= step) *p = c;
    return p;
}

static uint16_t g_fade[53];
static void hook_col(int pl, int x, uint32_t i, uint32_t end, float zoom){
    if (!g_band[pl & 1]){ ((col_fn)STOCK(T_COL))(pl, x, i, end, zoom); return; }
    uint32_t blk = U32(U32(0x01752c60u + 32 * pl + 4));
    const uint8_t *e = (const uint8_t *)(uintptr_t)U32(blk + 0x2ee18) + 8 * i;
    int lo = e[1], mi = e[2], hi = e[3];
    if (zoom > 1.0f && zoom <= 32.0f)
        for (const uint8_t *q = e + 8; ++i < end; q += 8){
            if (q[1] > lo) lo = q[1];
            if (q[2] > mi) mi = q[2];
            if (q[3] > hi) hi = q[3];
        }
    if (!(lo | mi | hi)) lo = 1;
    uint16_t *foot = (uint16_t *)(uintptr_t)U32(0x01752c60u + 68) + (pl * 136 + 65) * PITCH + x;
    uint16_t *p = bars(foot, PITCH, lo, mi, hi);
    int k = (int)(foot - p) / PITCH;
    /* above the bar, as stock: hot cue / loop / beat lines, else the fading background */
    uint32_t f = ((const uint8_t *)(uintptr_t)U32(blk + 0x2ee10))[16 * ((e - (const uint8_t *)(uintptr_t)U32(blk + 0x2ee18)) / 8) + 12];
    if (f & 14){
        uint16_t c = f & 10 ? 0xb300 : 0x3186;
        for (; k < 52; k++, p -= PITCH) *p = c;
    } else
        for (; k < 52; k++, p -= PITCH) *p = g_fade[k];
}

/* the overview: 300 x 34 in its own window; then the stock red cue lines */
#define CNT 0x018a90e8u
static void hook_over(void){
    uint32_t deck = U32(CNT + 8);
    const uint8_t *b = 0;
    if (deck < 2 && live()){             /* whose overview is it, and what is that stick set to? */
        uint32_t m = 0x03a22f88u + 1816 * deck + 8, who = U32(m) & 0xffff;
        if (colour_of(who & 255, who >> 8) == BAND3) b = over_find(U32(m + 4), who);
    }
    if (!b){ ((void (*)(void))STOCK(T_OVER))(); return; }
    int   (*lock)(uint32_t, void **, uint32_t *) = (int (*)(uint32_t, void **, uint32_t *))0x00168718u;
    int   (*unlock)(uint32_t) = (int (*)(uint32_t))0x00168780u;
    uint32_t win = U32(CNT + 24 + 4 * deck), pitch = 0;
    void *pix = 0;
    if (!win || lock(win, &pix, &pitch) != 0) return;
    if (pix){
        pitch /= 2;
        uint16_t *px = pix;
        memset(px, 0, pitch * 34 * 2);
        for (int x = 0; x < 300; x++, b += 3)
            bars(px + 33 * pitch + x, pitch, (b[0] | b[1] | b[2]) ? b[0] : 1, b[1], b[2]);
        const uint8_t *q = (const uint8_t *)(uintptr_t)(0x01f291f0u + 1616 * deck);   /* {u32 x; u8 flags; ..} x 101 */
        for (int i = 0; i < 101; i++, q += 16){
            if (!(q[4] & 2)) continue;
            int x = *(volatile int32_t *)q;
            if (x == 0) *(volatile int32_t *)q = x = 1;                 /* as stock */
            uint16_t *p = px + x - 1;
            for (int y = 0; y < 34; y++, p += pitch){ p[0] = 0; p[1] = p[2] = 0xf800; p[3] = 0; }
        }
    }
    unlock(win);
}

/* ======================= SHORTCUT: three buttons in the place of two ======================= */
/* The stock buttons are two pictures of 70 x 53 pixels side by side (456 and 526, 137), six of each:
 * state 0 normal, 1 chosen, 2 disabled, 3..5 the same pressed. Ours show three buttons of 46 pixels
 * across both, so a state is now one picture of the pair:
 *   left:  0 none, 1 BLUE chosen, 2 disabled, 4 RGB chosen      right: 0 none, 1 RGB, 2 disabled, 4 3BAND
 * They are made of the stock pictures' own pixels; only where each picture's pixels lie is changed. */
#define IMG_W 72
#define IMG_H 53
#define IMG_TABLE 0x03a1df00u            /* -> imagedata.dat in memory: 44 byte entries, +32 pixel offset */
static const uint16_t IMG_ID[2][6] = { { 1281, 1284, 1283, 1282, 1285, 1286 }, { 1287, 1290, 1289, 1288, 1291, 1292 } };
static const uint8_t  IMG_OF[6] = { 0, 1, 2, 0, 3, 2 };          /* state -> our picture */
static const int8_t   CHOSEN[4] = { -1, 0, -1, 1 };              /* our left picture -> chosen button; right: + 1 */
static uint16_t (*g_img)[IMG_W * IMG_H];  /* [side * 4 + picture] */
static uint32_t g_off[2][6];             /* stock pixel offsets */
static uint32_t g_base;
static int g_painted;

static const char *const GLYPH[5][11] = {
    { "+%@@* ", "#=--%+", "    +@", "    +%", " .::%*", " @@@% ", "  .-#*", "    -@", "    -@", "#=--%*", "=%@@* " },
    { "@@@@%-", "@=--*@", "@-  =@", "@-  =@", "@-::+%", "@@@@@*", "@=--=@", "@-   @", "@-   @", "@=--=@", "@@@@%+" },
    { "  -@-  ", "  *@*  ", "  %+%  ", " -@ @- ", " +% %+ ", " %* *% ", " @- -@ ", "-@@@@@-", "+%---%+", "%*   *%", "@-   -@" },
    { "@+   @", "@%   @", "@@-  @", "@+%  @", "@ @- @", "@ +% @", "@  @-@", "@  +%@", "@  -@@", "@   %@", "@   +@" },
    { "@@@@+ ", "@=-=%+", "@-  =%", "@-  -@", "@-   @", "@-   @", "@-   @", "@-  -@", "@-  =%", "@=-=%+", "@@@@+ " },
};
static const uint8_t GX[5] = { 5, 13, 20, 28, 36 };              /* in a button of 46 */

static const uint16_t *stock_img(int side, int state){
    return (const uint16_t *)(uintptr_t)(g_base + g_off[side][state]);
}
static uint16_t mix(uint16_t a, uint16_t b, int t){              /* t 0..9: a -> b */
    int r = (a >> 11) * (9 - t) + (b >> 11) * t, g = ((a >> 5) & 63) * (9 - t) + ((b >> 5) & 63) * t,
        l = (a & 31) * (9 - t) + (b & 31) * t;
    return (uint16_t)((r / 9) << 11 | (g / 9) << 5 | l / 9);
}
/* one row of button `k` (0 BLUE, 1 RGB, 2 3BAND), stock state `s`, into out[w] */
static void button_row(uint16_t *out, int w, int k, int s, int y){
    const uint16_t *a = stock_img(0, s) + y * IMG_W, *b = stock_img(1, s) + y * IMG_W, *src = k == 1 ? b : a;
    for (int x = 0; x < w; x++) out[x] = a[3 + (x & 1)];                        /* plain background */
    if (k == 0){ out[0] = a[0]; out[1] = a[1]; }
    if (k == 2){ out[w - 2] = b[67]; out[w - 1] = b[68]; } else out[w - 1] = a[69];
    int x0 = k == 0 ? 1 : 0, in = w - 1 - x0;                                   /* inside, without the borders */
    if (y >= 12 && y <= 22){                                                    /* the colour bar, stock 51 wide, here 35 */
        static const uint16_t T[3] = { C_LOW, C_MID, C_HIGH };
        int bx = x0 + (in - 35) / 2;
        for (int x = 0; x < 35; x++){
            int sx = 9 + x * 50 / 34;
            uint16_t c = src[sx];
            if (k == 2 && y > 12 && y < 22 && x > 0 && x < 34) c = s == 2 ? mix(0, T[(x - 1) / 11], 3) : T[(x - 1) / 11];
            out[bx + x] = c;
        }
    }
    if (y >= 31 && y <= 41){                                                    /* the name */
        if (k < 2){
            int sx = k ? 23 : 20, tw = k ? 25 : 30, tx = x0 + (in - tw) / 2;
            for (int x = 0; x < tw; x++) out[tx + x] = src[sx + x];
        } else {
            uint16_t ink = stock_img(0, s)[33 * IMG_W + 35];                    /* the colour of "BLUE" */
            for (int g = 0; g < 5; g++){
                const char *r = GLYPH[g][y - 31];
                for (int x = 0; r[x]; x++){
                    int t = (int)(strchr(" .:-=+*#%@", r[x]) - " .:-=+*#%@");
                    if (t) out[GX[g] - 1 + x] = mix(out[GX[g] - 1 + x], ink, t);
                }
            }
        }
    }
}
static void paint(void){                  /* phase 1: the pictures into our own memory */
    static const uint8_t X0[4] = { 0, 47, 93, 139 };
    for (int pic = 0; pic < 4; pic++) for (int side = 0; side < 2; side++){
        int chosen = pic == 0 || pic == 2 ? -1 : CHOSEN[pic] + side;
        uint16_t *o = g_img[side * 4 + pic];
        for (int y = 0; y < IMG_H; y++, o += IMG_W){
            uint16_t row[139 + 5];
            for (int k = 0; k < 3; k++) button_row(row + X0[k], X0[k + 1] - X0[k], k, pic == 2 ? 2 : k == chosen, y);
            for (int x = 0; x < IMG_W; x++) o[x] = 0xf81f;                      /* transparent */
            memcpy(o, row + (side ? 70 : 0), (side ? 69 : 70) * 2);
        }
    }
}
static void buttons(int on){
    if (on == g_painted || !g_img) return;
    g_painted = on;
    for (int side = 0; side < 2; side++) for (int s = 0; s < 6; s++)
        U32(g_base + 44 * IMG_ID[side][s] + 32) =
            on ? (uint32_t)(uintptr_t)g_img[side * 4 + IMG_OF[s]] - g_base : g_off[side][s];
}

/* The UI's copy of the screen's values is fresh before every draw: {BLUE, RGB} = {1, 0}, {0, 1}, or
 * {2, 2} = disabled. */
#define SC_STATE 0x01ea84f0u
static void hook_sc(void){
    uint32_t st = SC_STATE + 528;
    if (live() && g_painted && U32(st) != 2){
        const uint32_t *m = ((const uint32_t *(*)(int))0x000f6c9cu)(9);     /* {valid, device, slot, ..} */
        int c = m && m[0] ? colour_of(m[1], m[2]) : 1;
        U32(st)     = c == BAND3 ? 0 : c == 3 ? 4 : 1;
        U32(st + 4) = c == BAND3 ? 4 : c == 3 ? 1 : 0;
    }
    ((void (*)(void))STOCK(T_SC))();
}

static volatile struct { int x, y; } g_at;
static void hook_touch(void *self, const uint32_t *status, const void *mode){
    if (*(const uint8_t *)status){ g_at.x = (int)status[1]; g_at.y = (int)status[2]; }
    ((void (*)(void *, const uint32_t *, const void *))STOCK(T_TOUCH))(self, status, mode);
}
static void hook_set(uint32_t dev, uint32_t slot, uint32_t colour, uint32_t r3){
    uint32_t ra = (uint32_t)(uintptr_t)__builtin_return_address(0);
    /* from the two keys of the SHORTCUT screen: which of the three buttons was touched? */
    if ((ra == 0x000f8b20u || ra == 0x000f8c40u) && g_painted && g_at.y >= 137 && g_at.y < 190 && g_at.x >= 456 && g_at.x < 596)
        colour = g_at.x < 456 + 47 ? 1 : g_at.x < 456 + 93 ? 3 : BAND3;
    ((void (*)(uint32_t, uint32_t, uint32_t, uint32_t))STOCK(T_SET))(dev, slot, colour, r3);
}

/* ======================= phase 1 / phase 2 ======================= */
/* rbp reads a stick's settings when it is plugged in and turns a 4 into 1. The stick that brings the
 * mod (and one that was in before) was read too early: look again. */
static void read_sticks(void){
    static char m[8192];
    int fd = open("/proc/mounts", O_RDONLY), n = 0, k;
    if (fd < 0) return;
    while (n < (int)sizeof m - 1 && (k = read(fd, m + n, sizeof m - 1 - n)) > 0) n += k;
    close(fd);
    m[n] = 0;
    for (char *p = m; (p = strstr(p, " /media/usb")); ){
        char *e = strchr(++p, ' '), path[160];
        if (!e) break;
        int stick = p[10] - '0';
        snprintf(path, sizeof path, "%.*s/PIONEER/DEVSETTING.DAT", (int)(e - p), p);
        p = e;
        uint8_t c = 0;
        if (stick < 1 || stick > 2 || (fd = open(path, O_RDONLY)) < 0) continue;
        if (pread(fd, &c, 1, 0x72) == 1 && c == BAND3) g_pend[2 + stick] = 1;
        close(fd);
        rtlogf("wave3band: stick %d is set to colour %d", stick, c);
    }
}

static int g_ok;
__attribute__((constructor))
static void wave3band_init(void){
    int ok = 1;
    for (unsigned i = 0; i < N(DET); i++)
        if (U32(DET[i].fn) != DET[i].w0 || U32(DET[i].fn + 4) != DET[i].w1) ok = 0;
    for (unsigned i = 0; i < N(WORDS); i++) if (U32(WORDS[i].at) != WORDS[i].stock) ok = 0;
    if (!ok){ rtlogf("wave3band: code is not firmware 1.43's, not installing"); return; }
    g_tr = mmap(0, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (g_tr == MAP_FAILED){ rtlogf("wave3band: no trampoline page"); return; }
    for (unsigned i = 0; i < N(DET); i++){
        uint32_t *t = g_tr + 5 * i;
        t[0] = U32(DET[i].fn); t[1] = U32(DET[i].fn + 4); t[2] = 0xE51FF004u; t[3] = DET[i].fn + 8;
        if (i == T_SC){ t[1] = 0xe59f3004u; t[4] = SC_STATE; }      /* ldr r3,=state: the literal moves along */
    }
    __builtin___clear_cache((char *)g_tr, (char *)(g_tr + 5 * N(DET)));
    g_pid = (int32_t)getpid();
    mkrows();
    for (int k = 0; k < 52; k++)         /* the stock fade of the RGB waveform */
        g_fade[k] = ((uint16_t (*)(int, int, int))0x00158680u)(52 - k, 52 - k, 52 - k);
    g_base = U32(IMG_TABLE);
    g_img = g_base ? malloc(8 * sizeof *g_img) : 0;
    if (g_img){
        for (int side = 0; side < 2; side++) for (int s = 0; s < 6; s++)
            g_off[side][s] = U32(g_base + 44 * IMG_ID[side][s] + 32);
        paint();
    }
    read_sticks();
    rx2mm_map();
    rx2menu_prepare();
    rx2mm_start_watcher();
    g_ok = 1;
    rtlogf("wave3band: ready");
}

static int set_words(uint32_t at, int nw, uint32_t w0, uint32_t w1){
    long pg = sysconf(_SC_PAGESIZE);
    void *base = (void *)(uintptr_t)(at & ~((uint32_t)pg - 1));
    if (mprotect(base, 2 * pg, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) return 1;
    rx2mm_note(at, nw, 0);
    if (nw > 1) U32(at + 4) = w1;
    U32(at) = w0;
    __builtin___clear_cache((char *)(uintptr_t)at, (char *)(uintptr_t)(at + 4 * nw));
    mprotect(base, 2 * pg, PROT_READ | PROT_EXEC);
    return 0;
}
__attribute__((visibility("default")))
int wave3band_install(void){
    if (!g_ok){ rawlog("[wave3band] not firmware 1.43\n"); return -1; }
    int bad = 0;
    for (unsigned i = 0; i < N(WORDS); i++) bad += set_words(WORDS[i].at, 1, WORDS[i].word, 0);
    for (unsigned i = 0; i < N(DET); i++) bad += set_words(DET[i].fn, 2, 0xE51FF004u, (uint32_t)(uintptr_t)DET[i].hook);
    if (bad) rawlog("[wave3band] commit FAIL\n");
    if (rx2menu_install() < 0){ rawlog("[wave3band] modmenu commit FAIL\n"); bad++; }
    return bad ? -bad : 0;
}
