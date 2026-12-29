/* gate_cue.c — GATE CUE: a hot cue plays only while its pad is held (rbp v1.43, RAM only).
 *
 * SPDX-License-Identifier: MPL-2.0
 *
 * With the UTILITY switch "GATE CUE" ON and the deck standing still, a hot cue pad plays from its
 * hot cue for as long as it is held. Letting go stops the deck and puts it back on the hot cue.
 *   - several pads: letting one go while another is still held jumps to that one (stock behaviour);
 *     the deck stops when the last pad is released, on the hot cue that played last.
 *   - PLAY while a pad is held keeps the deck playing after the release.
 *   - CUE while a pad is held is stock (back to the cue point) and ends the gate.
 * A deck that is already playing, or has SLIP on, keeps the stock hot cues. OFF = stock.
 *
 * The keys reach ui::PlayerInnards (one object per deck, +0x26 = deck 1/2, +0x30 = DjEngineIF*):
 *   0x0029d830  onKey_Pad(IKeyInput const&)       key code at +8 (0x4117.. = pads 1..8), state in
 *               the low nibble of +11 (0 press, 1 hold, 2/3 release). +0x7c = pad mode (0/1 = hot
 *               cue), +0x80 = std::list of the pads held now, +0x98 = u16 pad that played last
 *   0x0029c3d0  onKey_PlayPause, 0x0029c544  onKey_Cue
 * Stopping is what the player itself does without vinyl brake and without the CDJ-mode stutter:
 * DjEngineIF::pause(ch, 0, 0, 0); then Player::setPlayingPosition to the hot cue's sample
 * (the PCM reader's cue table: virtual +0x40 (type) -> Cue, +0x20 = position, -1 = none). */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>

#define FN_KEY_PAD      0x0029d830u
#define FN_KEY_PLAY     0x0029c3d0u
#define FN_KEY_CUE      0x0029c544u
#define FN_IS_PLAYING   0x00047b44u   /* DjEngineIF::isPlaying(ch) */
#define FN_IS_SLIP_ON   0x0004ca0cu   /* DjEngineIF::isSlipModeOn(ch) */
#define FN_PAUSE        0x000478d4u   /* DjEngineIF::pause(ch, brake, stutter, b) */
#define FN_SET_POS      0x00083edcu   /* Player::setPlayingPosition(long sample, bool) */
#define PLAY_ENGINE     0x01109df8u   /* PlayEngine *, +12 = Player *[] */
#define N_CHANNELS      0x003ee33cu

/* ======================= runtime log ======================= */
static int g_rtfd = -2;
static void rtlogf(const char *fmt, ...){
    char b[200]; va_list ap; va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b - 1, fmt, ap); va_end(ap);
    if (n < 0) return; if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n] = '\n';
    if (g_rtfd == -2) g_rtfd = open("/dev/shm/gatecue-rt.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (g_rtfd >= 0 && lseek(g_rtfd, 0, SEEK_END) > 65536) (void)ftruncate(g_rtfd, 0);   /* RAM log stays small */
    if (g_rtfd >= 0) (void)write(g_rtfd, b, n + 1);
}
static void rawlog(const char *s){ (void)write(2, s, strlen(s)); }

#include "../shared-code/rx2modmenu.c"
static volatile int32_t *g_on = &g_rx2mm_always_on;

/* ======================= the gate ======================= */
typedef int (*key_fn)(char *pi, const uint8_t *key);
static uint32_t *g_tramp;                /* per function: its first two instructions, then a jump behind them */
enum { TR_PAD = 0, TR_PLAY = 4, TR_CUE = 8 };
static uint8_t g_gate[2];                /* this deck plays only because a pad is held */

static int key_state(const uint8_t *key){ return key[11] & 15; }
static int pads_held(const char *pi){ return *(const char *const *)(pi + 0x80) != pi + 0x80; }
static int ask(char *pi, int ch, uint32_t fn){
    return ((int (*)(void *, int))(uintptr_t)fn)(*(void **)(pi + 0x30), ch) & 0xff;
}

/* Stop the deck on the hot cue that played last. */
static void gate_end(char *pi, int ch){
    g_gate[ch] = 0;
    if (!ask(pi, ch, FN_IS_PLAYING)) return;              /* CUE, the end of the track, a new track */
    char *pe = *(char **)PLAY_ENGINE;
    if (!pe || (uint32_t)ch >= *(volatile uint32_t *)N_CHANNELS) return;
    char *player = (*(char ***)(pe + 12))[ch];
    char *pcm = player ? *(char **)(player + 0xbc) : 0;
    unsigned pad = *(uint16_t *)(pi + 0x98);
    if (!pcm || pad > 7) return;
    char *cue = (*(char *(**)(void *, int))(*(char **)pcm + 0x40))(pcm, pad + 1);
    int32_t pos = cue ? *(int32_t *)(cue + 0x20) : -1;
    if (pos < 0) return;                                   /* the hot cue is gone: leave the deck alone */
    ((int (*)(void *, int, int, int, int))FN_PAUSE)(*(void **)(pi + 0x30), ch, 0, 0, 0);
    /* The audio thread still finishes its block and would move the new position on (up to 11 ms):
     * wait until the deck's position (+0xe68) has stood for 9 ms, 40 ms at most. */
    volatile int32_t *at = (volatile int32_t *)(player + 0xe68);
    int32_t last = *at;
    for (int i = 0, still = 0; i < 13 && still < 3; i++){
        usleep(3000);
        int32_t now = *at;
        still = now == last ? still + 1 : 0; last = now;
    }
    ((void (*)(void *, long, int))FN_SET_POS)(player, pos, 0);
}

static unsigned g_nlog;
static int hook_pad(char *pi, const uint8_t *key){
    key_fn stock = (key_fn)(g_tramp + TR_PAD);
    int ch = pi[0x26] == 2, st = key_state(key), mode = *(int *)(pi + 0x7c);
    if (st == 1 || !(*g_on || g_gate[ch])) return stock(pi, key);
    if (st == 0){
        if (!pads_held(pi)) g_gate[ch] = 0;
        int was = *g_on && (mode == 0 || mode == 1) && !g_gate[ch]
                  && !ask(pi, ch, FN_IS_PLAYING) && !ask(pi, ch, FN_IS_SLIP_ON);
        int r = stock(pi, key);
        if (was && ask(pi, ch, FN_IS_PLAYING)){            /* this press started the deck */
            g_gate[ch] = 1;
            if (g_nlog < 40){ g_nlog++; rtlogf("deck %d: pad %d plays while held", ch + 1, *(uint16_t *)(pi + 0x98) + 1); }
        }
        return r;
    }
    int r = stock(pi, key);
    if (g_gate[ch] && !pads_held(pi)) gate_end(pi, ch);
    return r;
}
static int hook_play(char *pi, const uint8_t *key){
    int ch = pi[0x26] == 2;
    if (g_gate[ch] && key_state(key) == 0){
        g_gate[ch] = 0;
        if (ask(pi, ch, FN_IS_PLAYING)) return 1;          /* keep playing: PLAY would pause here */
    }
    return ((key_fn)(g_tramp + TR_PLAY))(pi, key);
}
static int hook_cue(char *pi, const uint8_t *key){
    if (key_state(key) == 0) g_gate[pi[0x26] == 2] = 0;
    return ((key_fn)(g_tramp + TR_CUE))(pi, key);
}

/* ======================= phase 1 / phase 2 ======================= */
static const struct { uint32_t fn, w0, w1; void *hook; int tr; } DET[] = {
    { FN_KEY_PAD,  0xe1d130b8u, 0xe92d4ff0u, (void *)hook_pad,  TR_PAD },
    { FN_KEY_PLAY, 0xe92d41f0u, 0xe1a04000u, (void *)hook_play, TR_PLAY },
    { FN_KEY_CUE,  0xe92d47f0u, 0xe1a07000u, (void *)hook_cue,  TR_CUE } };
#define N(a) (sizeof(a) / sizeof((a)[0]))

static int g_ok;
__attribute__((constructor))
static void gatecue_init(void){
    for (unsigned i = 0; i < N(DET); i++){
        volatile uint32_t *f = (volatile uint32_t *)(uintptr_t)DET[i].fn;
        if (f[0] != DET[i].w0 || f[1] != DET[i].w1){
            rtlogf("gatecue: code is not firmware 1.43's (%08x: %08x %08x), not registering", DET[i].fn, f[0], f[1]); return; }
    }
    g_tramp = mmap(0, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (g_tramp == MAP_FAILED){ rtlogf("gatecue: no trampoline page"); return; }
    for (unsigned i = 0; i < N(DET); i++){
        uint32_t *t = g_tramp + DET[i].tr;
        t[0] = DET[i].w0; t[1] = DET[i].w1; t[2] = 0xE51FF004u; t[3] = DET[i].fn + 8;   /* ldr pc,[pc,#-4] */
    }
    __builtin___clear_cache((char *)g_tramp, (char *)(g_tramp + 12));
    g_ok = 1;
    g_on = rx2mod_register("GATE CUE", 0);
    rx2menu_prepare();
    rx2mm_start_watcher();
    rtlogf("gatecue: registered, switch %s", *g_on ? "ON" : "OFF");
}

static int set_words(uint32_t at, uint32_t w0, uint32_t w1){
    long pg = sysconf(_SC_PAGESIZE);
    void *base = (void *)(uintptr_t)(at & ~((uint32_t)pg - 1));
    if (mprotect(base, 2 * pg, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) return 1;
    rx2mm_note(at, 2, 0);
    volatile uint32_t *f = (volatile uint32_t *)(uintptr_t)at;
    f[1] = w1; f[0] = w0;
    __builtin___clear_cache((char *)f, (char *)(f + 2));
    mprotect(base, 2 * pg, PROT_READ | PROT_EXEC);
    return 0;
}
__attribute__((visibility("default")))
int gatecue_install(void){
    if (!g_ok){ rawlog("[gatecue] not firmware 1.43\n"); return -1; }
    int bad = 0;
    g_gate[0] = g_gate[1] = 0;
    for (unsigned i = 0; i < N(DET); i++) bad += set_words(DET[i].fn, 0xE51FF004u, (uint32_t)(uintptr_t)DET[i].hook);
    if (bad) rawlog("[gatecue] commit FAIL\n");
    if (rx2menu_install() < 0){ rawlog("[gatecue] modmenu commit FAIL\n"); bad++; }
    return bad ? -bad : 0;
}
