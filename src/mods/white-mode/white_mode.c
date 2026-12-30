/* white_mode.c — WHITE MODE: the player's screen in light colours (rbp v1.43, RAM only).
 *
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 *
 * With the UTILITY switch "WHITE MODE" ON, dark and light change places on the screen: black
 * becomes a soft white, white text becomes black, dark blue becomes light blue. The hue stays, so
 * red is still red and the waveforms keep their colours. OFF = stock.
 *
 * rbp draws every picture into a back buffer (800x480, RGB565) and DS_HW_UpdateScreen then calls
 * IDirectFBSurface::Flip, which copies that buffer to the screen. One detour, at that call:
 *   0x0016ceac  ldr r3,[r3,#64] ; blx r3     r0 = surface, r5 = layer record
 * While ON, the changed rectangle (layer +0x34: x0, y0, x1, y1) is converted from the back buffer
 * straight into the frame buffer instead. rbp's own buffers keep the stock colours, so switching
 * OFF needs nothing but the next flip.
 * Lock must ask for writing too: read alone gives the front buffer, which is the screen itself.
 *
 * The conversion, per pixel: c' = c + 255 - max(r,g,b) - min(r,g,b). That mirrors the lightness and
 * keeps hue and saturation. The middle tones are then made darker (`firm`): grey text that is
 * easy to read on black would be pale on white. NEON does eight pixels at a time, without a table.
 *
 * Kept as they are:
 *   - covers: rbp shows them in windows of their own, at fixed places (is_cover)
 *   - the preview in the browser and the list in the track information, which are light in the stock
 *     colours too (LIGHT) */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <arm_neon.h>
#include <sys/mman.h>

#define ADDR_FLIP   0x0016ceacu
#define ADDR_BACK   0x0016ceb4u
#define CODE_0      0xe5933040u          /* ldr r3,[r3,#64] */
#define CODE_1      0xe12fff33u          /* blx r3 */
#define FB_W 800
#define FB_H 480

/* ======================= runtime log ======================= */
#include "../shared-code/rx2log.h"
static void rawlog(const char *s){ (void)write(2, s, strlen(s)); }

#include "../shared-code/rx2modmenu.c"
static volatile int32_t *g_on = &g_rx2mm_always_on;

/* ======================= colours ======================= */
static uint16_t *g_fb;                   /* the screen, /dev/fb0 */
static int g_fbfd = -1;

static inline uint8x8_t soft(uint8x8_t v){ return vadd_u8(vsub_u8(v, vshr_n_u8(v, 4)), vdup_n_u8(6)); }   /* 0..255 -> 6..246 */
/* 3/8 of the distance to the nearer end is taken off: 0 and 255 stay, 128 becomes 82 */
static inline uint8x8_t firm(uint8x8_t v){
    uint8x8_t m = vmin_u8(v, vmvn_u8(v));
    return vsub_u8(v, vsra_n_u8(vshr_n_u8(m, 2), m, 3));
}
static inline uint16x8_t light8(uint16x8_t p){
    uint8x8_t r = vand_u8(vshrn_n_u16(p, 8), vdup_n_u8(0xf8));
    uint8x8_t g = vand_u8(vshrn_n_u16(p, 3), vdup_n_u8(0xfc));
    uint8x8_t b = vshl_n_u8(vmovn_u16(p), 3);
    r = vsri_n_u8(r, r, 5); g = vsri_n_u8(g, g, 6); b = vsri_n_u8(b, b, 5);
    uint8x8_t sum = vadd_u8(vmax_u8(vmax_u8(r, g), b), vmin_u8(vmin_u8(r, g), b));
    uint8x8_t add = vmvn_u8(sum);        /* 255 - max - min; the sums below stay in 0..255 (mod 256) */
    r = soft(firm(vadd_u8(r, add))); g = soft(firm(vadd_u8(g, add))); b = soft(firm(vadd_u8(b, add)));
    uint16x8_t o = vshll_n_u8(r, 7);
    o = vaddq_u16(o, o);
    uint16x8_t gw = vshll_n_u8(g, 7), bw = vshll_n_u8(b, 7);
    o = vsriq_n_u16(o, vaddq_u16(gw, gw), 5);
    return vsriq_n_u16(o, vaddq_u16(bw, bw), 11);
}
/* The screen is memory without cache, so rows are finished in `out` first. */
static void light_row(uint16_t *dst, const uint16_t *src, int n){
    uint16_t out[FB_W + 8] __attribute__((aligned(16)));
    int i = 0;
    for (; i + 8 <= n; i += 8) vst1q_u16(out + i, light8(vld1q_u16(src + i)));
    if (i < n){
        uint16_t in[8] = { 0 };
        memcpy(in, src + i, (size_t)(n - i) * 2);
        vst1q_u16(out + i, light8(vld1q_u16(in)));
    }
    memcpy(dst, out, (size_t)n * 2);
}

/* ======================= what keeps its colours ======================= */
typedef struct { int x0, y0, x1, y1; } Rect;
#define KEEP_MAX 13

/* a window: size at +8/+10 (u16), position at +84/+88 */
static int is_cover(int x, int y, int w, int h){
    return (x == 17 && w == 80 && h == 28)          /* browser, one per row */
        || (x == 675 && y == 94 && w == 128)        /* browser, large on the right */
        || (x == 595 && y == 78 && w == 144);       /* track information */
}
/* a track without a cover has a black window: nothing to keep */
static int is_empty(const uint16_t *p, int pitch, int w, int h){
    for (int y = 1; y < 5; y++) for (int x = 1; x < 8; x++) if (p[h * y / 5 * pitch + w * x / 8]) return 0;
    return 1;
}
/* boxes that are light in the stock colours; three light points tell that the box is there */
static const struct { Rect r; short p[3][2]; } LIGHT[] = {
    { { 471, 33, 800, 278 }, { { 796, 38 }, { 796, 272 }, { 476, 272 } } },      /* browser: preview */
    { { 145, 33, 536, 278 }, { { 534, 38 }, { 534, 275 }, { 146, 275 } } },      /* track information */
    { { 690, 33, 800, 278 }, { { 796, 38 }, { 796, 272 }, { 700, 272 } } },      /* preview beside the DEV DASHBOARD */
};
static int light(uint16_t p){ return (p >> 11) >= 26 && (p >> 5 & 63) >= 52 && (p & 31) >= 26; }
static int find_keep(const uint32_t *layer, const uint16_t *bb, int pitch, Rect *k){
    int n = 0, guard = 0;
    for (const uint32_t *w = (const uint32_t *)(uintptr_t)layer[0x70 / 4]; w && guard < 64 && n < KEEP_MAX - 2;
         w = (const uint32_t *)(uintptr_t)w[0x84 / 4], guard++){
        if (!(w[1] & 8)) continue;                  /* not visible */
        int x = (int)w[84 / 4], y = (int)w[88 / 4], ww = ((const uint16_t *)w)[4], h = ((const uint16_t *)w)[5];
        if (is_cover(x, y, ww, h) && y >= 0 && y + h <= FB_H && !is_empty(bb + y * pitch + x, pitch, ww, h)) k[n++] = (Rect){ x, y, x + ww, y + h };
    }
    for (int i = 0; i < 3; i++){
        const short (*q)[2] = LIGHT[i].p;
        if (light(bb[q[0][1] * pitch + q[0][0]]) && light(bb[q[1][1] * pitch + q[1][0]]) && light(bb[q[2][1] * pitch + q[2][0]]))
        {
            if (i == 2 && n && k[n - 1].x1 == FB_W) break;      /* the whole preview is there */
            k[n++] = LIGHT[i].r;
        }
    }
    return n;
}

/* one screen row from x0 to x1: `k` cut out and copied unchanged */
static void put_row(int y, int x0, int x1, const uint16_t *src, const Rect *k, int n){
    while (x0 < x1){
        int end = x1, keep = 0;
        for (int i = 0; i < n; i++){
            if (y < k[i].y0 || y >= k[i].y1 || x0 >= k[i].x1) continue;
            if (x0 >= k[i].x0){ if (!keep || k[i].x1 > end) end = k[i].x1 < x1 ? k[i].x1 : x1; keep = 1; }
            else if (!keep && k[i].x0 < end) end = k[i].x0;
        }
        if (keep) memcpy(g_fb + y * FB_W + x0, src + x0, (size_t)(end - x0) * 2);
        else light_row(g_fb + y * FB_W + x0, src + x0, end - x0);
        x0 = end;
    }
}

/* ======================= the flip ======================= */
typedef int (*flip_fn)(void *s, const void *region, int flags);
typedef int (*size_fn)(void *s, int *w, int *h);
typedef int (*lock_fn)(void *s, int flags, void **ptr, int *pitch);
typedef int (*unlock_fn)(void *s);
static void *method(void *s, unsigned off){ return *(void **)((char *)s + off); }
static int g_was, g_nkeep;               /* draw thread only */
static struct { int n; double sum, max, px, next; } g_stat;

static double now_ms(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
/* how much time it takes: ten seconds after switching ON, then every five minutes */
static void count(double ms, int px, double t){
    if (!g_stat.next){ memset(&g_stat, 0, sizeof g_stat); g_stat.next = t + 10e3; }
    g_stat.n++; g_stat.sum += ms; g_stat.px += px; if (ms > g_stat.max) g_stat.max = ms;
    if (t < g_stat.next) return;
    rtlogf("white mode: %d pictures, %.1f ms each, longest %.1f ms, %d%% of the screen changed",
           g_stat.n, g_stat.sum / g_stat.n, g_stat.max, (int)(g_stat.px / g_stat.n * 100 / (FB_W * FB_H)));
    memset(&g_stat, 0, sizeof g_stat); g_stat.next = t + 300e3;
}

__attribute__((used))
static int white_flip(void *s, const void *region, int flags, const uint32_t *layer){
    int on = *g_on != 0 && g_fb, w = 0, h = 0, pitch = 0;
    void *px;
    if (!on){ g_was = 0; g_stat.next = 0; return ((flip_fn)method(s, 0x40))(s, region, flags); }
    if (((size_fn)method(s, 0x18))(s, &w, &h) || w != FB_W || h != FB_H)
        return ((flip_fn)method(s, 0x40))(s, region, flags);
    double t = now_ms();
    if (((lock_fn)method(s, 0x34))(s, 3, &px, &pitch)) return ((flip_fn)method(s, 0x40))(s, region, flags);
    if (pitch < FB_W * 2){ ((unlock_fn)method(s, 0x3c))(s); return ((flip_fn)method(s, 0x40))(s, region, flags); }
    pitch /= 2;
    Rect k[KEEP_MAX], d = { (int)layer[13], (int)layer[14], (int)layer[15], (int)layer[16] };
    int n = find_keep(layer, px, pitch, k);
    if (!g_was || n != g_nkeep){ d = (Rect){ 0, 0, FB_W, FB_H }; g_was = 1; g_nkeep = n; }
    if (d.x0 < 0) d.x0 = 0;
    if (d.y0 < 0) d.y0 = 0;
    if (d.x1 > FB_W) d.x1 = FB_W;
    if (d.y1 > FB_H) d.y1 = FB_H;
    for (int y = d.y0; y < d.y1; y++) put_row(y, d.x0, d.x1, (const uint16_t *)px + y * pitch, k, n);
    ((unlock_fn)method(s, 0x3c))(s);
    double e = now_ms();
    count(e - t, d.x1 > d.x0 && d.y1 > d.y0 ? (d.x1 - d.x0) * (d.y1 - d.y0) : 0, e);
    return 0;
}
/* jumped to, not called: r0..r2 = the arguments of Flip, r5 = layer; goes on behind the stock call */
__attribute__((naked, used))
static void flip_site(void){
    __asm__ volatile("mov r3, r5\n\tbl white_flip\n\tldr pc, 1f\n1:\t.word 0x0016ceb4\n");
}

/* ======================= phase 1 / phase 2 ======================= */
static int g_ok;
__attribute__((constructor))
static void white_init(void){
    const volatile uint32_t *c = (const volatile uint32_t *)(uintptr_t)ADDR_FLIP;
    g_ok = c[0] == CODE_0 && c[1] == CODE_1;
    if (!g_ok) rtlogf("white mode: code is not firmware 1.43's");
    g_fbfd = open("/dev/fb0", O_RDWR);
    if (g_fbfd >= 0){
        void *p = mmap(0, FB_W * FB_H * 2, PROT_READ | PROT_WRITE, MAP_SHARED, g_fbfd, 0);
        if (p != MAP_FAILED) g_fb = p;
    }
    if (!g_fb) rtlogf("white mode: no access to the screen");
    g_on = rx2mod_register("WHITE MODE", 0);
    rx2menu_prepare();
    rx2mm_start_watcher();
}

__attribute__((visibility("default")))
int whitemode_install(void){
    int bad = 0;
    if (!g_ok) return -1;
    rx2mm_note(ADDR_FLIP, 2, 0);
    long pg = sysconf(_SC_PAGESIZE);
    uintptr_t p = ADDR_FLIP & ~((uintptr_t)pg - 1);
    if (mprotect((void *)p, pg * 2, PROT_READ | PROT_WRITE | PROT_EXEC) != 0){ rawlog("[white] commit FAIL\n"); bad++; }
    else {
        volatile uint32_t *t = (volatile uint32_t *)(uintptr_t)ADDR_FLIP;
        t[1] = (uint32_t)(uintptr_t)flip_site;
        t[0] = 0xE51FF004u;                          /* ldr pc,[pc,#-4] */
        __builtin___clear_cache((char *)(uintptr_t)ADDR_FLIP, (char *)(uintptr_t)ADDR_BACK);
        mprotect((void *)p, pg * 2, PROT_READ | PROT_EXEC);
    }
    if (rx2menu_install() < 0){ rawlog("[white] modmenu commit FAIL\n"); bad++; }
    return -bad;
}
