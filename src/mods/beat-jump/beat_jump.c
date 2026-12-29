/* beat_jump.c — BEAT JUMP 4-32: the beat jump pads jump four times as far (rbp v1.43, RAM only).
 *
 * SPDX-License-Identifier: MPL-2.0
 *
 * UTILITY "BEAT JUMP" = 4-32: pads 1/2 jump 4 beats back/forward, 3/4 8, 5/6 16, 7/8 32 (stock,
 * "1-8": 1, 2, 4, 8). A loop that is playing moves by the same distances.
 *
 * The player jumps only inside the audio it holds in memory (about 17 s each way), so 32 beats fit
 * from about 109 BPM. rbp checks that itself: Player::playBeatJump (0x88f80) compares the distance
 * with Player::getJumpableNumOfBeats and refuses. The pad lights use the same two numbers.
 *
 *   0x0004ba68  DjEngineIF::playBeatJump(ch, n)        one caller, the pad key handler: n x 4
 *   0x0004b988  DjEngineIF::getJumpableNumOfBeats(ch)  one caller, the UI's deck status that the pad
 *               lights are made from {u16 forward, u16 back}: / 4, so a pad lights when its own
 *               distance fits
 *   0x000e7f30  UiGetPlayBeatJumpLatestNum(deck)       the latest jump for the yellow number in the
 *               deck panel, which knows only 1, 2, 4, 8: / 4
 *   0x00417300  render table slot of NS_PALRender_DrawImage: the yellow digit images 1, 2, 4, 8
 *               (0x464, 0x465, 0x467, 0x46b; used by that number only) become 4, 8, 16, 32, the last
 *               two drawn as two digits
 * The three functions load a PC-relative literal in their first words, so they get no trampoline:
 * the hooks replace them (they only hand on to the play engine). */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>

#define FN_JUMP         0x0004ba68u
#define FN_JUMPABLE     0x0004b988u
#define FN_LATEST       0x000e7f30u
#define PE_JUMP         0x00060ce8u   /* PlayEngine::playBeatJump(ch, n) */
#define PE_JUMPABLE     0x00060c78u   /* PlayEngine::getJumpableNumOfBeats(ch) */
#define PLAY_ENGINE     0x01109df8u   /* PlayEngine *; set long before the first key */
#define STATWATCH_LATEST 0x002588dcu  /* ui::StatWatcher::getBeatJumpLatestNum(deck) */
#define UI_STAT         0x018aa620u   /* +56 = StatWatcher * */
#define VT_DRAWIMAGE    0x00417300u
#define FN_DRAWIMAGE    0x001972ccu

/* ======================= runtime log ======================= */
static int g_rtfd = -2;
static void rtlogf(const char *fmt, ...){
    char b[200]; va_list ap; va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b - 1, fmt, ap); va_end(ap);
    if (n < 0) return; if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n] = '\n';
    if (g_rtfd == -2) g_rtfd = open("/dev/shm/beatjump-rt.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (g_rtfd >= 0 && lseek(g_rtfd, 0, SEEK_END) > 65536) (void)ftruncate(g_rtfd, 0);   /* RAM log stays small */
    if (g_rtfd >= 0) (void)write(g_rtfd, b, n + 1);
}
static void rawlog(const char *s){ (void)write(2, s, strlen(s)); }

#include "../shared-code/rx2modmenu.c"
static volatile int32_t *g_on = &g_rx2mm_always_on;

/* ======================= the hooks ======================= */
#define MULT 4
static unsigned g_nlog;
static int hook_jump(void *eng, int ch, int n){
    (void)eng;
    void *pe = *(void *volatile *)PLAY_ENGINE;
    if (!pe) return 0;
    if (*g_on) n *= MULT;
    int r = ((int (*)(void *, int, int))PE_JUMP)(pe, ch, n);
    if (g_nlog < 60){ g_nlog++; rtlogf("deck %d: jump %d beats -> %d", ch + 1, n, r & 0xff); }
    return r;
}
static uint32_t hook_jumpable(void *eng, int ch){
    (void)eng;
    void *pe = *(void *volatile *)PLAY_ENGINE;
    if (!pe) return 0;
    uint32_t v = ((uint32_t (*)(void *, int))PE_JUMPABLE)(pe, ch);
    return *g_on ? (v & 0xffff) / MULT | (v >> 16) / MULT << 16 : v;
}
static int hook_latest(int deck){
    char *u = *(char *volatile *)UI_STAT;
    void *sw = u ? *(void **)(u + 56) : 0;
    if (!sw) return 0;
    int n = ((int (*)(void *, int))STATWATCH_LATEST)(sw, deck);
    return !*g_on ? n : n % MULT ? 0 : n / MULT;
}

typedef void (*drawimg_fn)(void *, char *);
#define DIGIT(n) (0x463 + (n))            /* yellow digits 0..9, 16 x 20 */
#define TENS_DX  14
static void hook_drawimage(void *render, char *gl){
    drawimg_fn stock = (drawimg_fn)FN_DRAWIMAGE;
    uint32_t *id = (uint32_t *)(gl + 68), id0 = *id;
    if (id0 - DIGIT(1) > 7 || !*g_on){ stock(render, gl); return; }
    int tens, ones;
    switch (id0 - DIGIT(0)){
        case 1: tens = 0; ones = 4; break;
        case 2: tens = 0; ones = 8; break;
        case 4: tens = 1; ones = 6; break;
        case 8: tens = 3; ones = 2; break;
        default: stock(render, gl); return;
    }
    *id = DIGIT(ones);
    stock(render, gl);
    if (tens){
        int16_t *x1 = (int16_t *)(gl + 24), *x2 = (int16_t *)(gl + 28);
        *x1 -= TENS_DX; *x2 -= TENS_DX;
        *id = DIGIT(tens);
        stock(render, gl);
        *x1 += TENS_DX; *x2 += TENS_DX;
    }
    *id = id0;
}

/* ======================= phase 1 / phase 2 ======================= */
static const struct { uint32_t fn, w0, w1; void *hook; } DET[] = {
    { FN_JUMP,     0xe92d41f0u, 0xe1a05001u, (void *)hook_jump },
    { FN_JUMPABLE, 0xe92d40f0u, 0xe1a05001u, (void *)hook_jumpable },
    { FN_LATEST,   0xe59f301cu, 0xe1a01000u, (void *)hook_latest } };
#define N(a) (sizeof(a) / sizeof((a)[0]))
static const uint16_t o_stock[] = { '1','-','8',0 }, o_big[] = { '4','-','3','2',0 };
static const uint16_t *OPTS[2] = { o_stock, o_big };

static int g_ok;
__attribute__((constructor))
static void beatjump_init(void){
    for (unsigned i = 0; i < N(DET); i++){
        volatile uint32_t *f = (volatile uint32_t *)(uintptr_t)DET[i].fn;
        if (f[0] != DET[i].w0 || f[1] != DET[i].w1){
            rtlogf("beatjump: code is not firmware 1.43's (%08x: %08x %08x), not registering", DET[i].fn, f[0], f[1]); return; }
    }
    if (*(volatile uint32_t *)VT_DRAWIMAGE != FN_DRAWIMAGE){ rtlogf("beatjump: render table is not firmware 1.43's, not registering"); return; }
    g_ok = 1;
    g_on = rx2mod_register_opts("BEAT JUMP", RX2MM_START(1), OPTS, 2);
    rx2menu_prepare();
    rx2mm_start_watcher();
    rtlogf("beatjump: registered, option %d", (int)*g_on);
}

static int set_words(uint32_t at, int nw, uint32_t w0, uint32_t w1){
    long pg = sysconf(_SC_PAGESIZE);
    void *base = (void *)(uintptr_t)(at & ~((uint32_t)pg - 1));
    if (mprotect(base, 2 * pg, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) return 1;
    rx2mm_note(at, nw, 0);
    volatile uint32_t *f = (volatile uint32_t *)(uintptr_t)at;
    if (nw > 1) f[1] = w1;
    f[0] = w0;
    __builtin___clear_cache((char *)f, (char *)(f + nw));
    mprotect(base, 2 * pg, PROT_READ | PROT_EXEC);
    return 0;
}
__attribute__((visibility("default")))
int beatjump_install(void){
    if (!g_ok){ rawlog("[beatjump] not firmware 1.43\n"); return -1; }
    int bad = 0;
    for (unsigned i = 0; i < N(DET); i++) bad += set_words(DET[i].fn, 2, 0xE51FF004u, (uint32_t)(uintptr_t)DET[i].hook);
    bad += set_words(VT_DRAWIMAGE, 1, (uint32_t)(uintptr_t)hook_drawimage, 0);
    if (bad) rawlog("[beatjump] commit FAIL\n");
    if (rx2menu_install() < 0){ rawlog("[beatjump] modmenu commit FAIL\n"); bad++; }
    return bad ? -bad : 0;
}
