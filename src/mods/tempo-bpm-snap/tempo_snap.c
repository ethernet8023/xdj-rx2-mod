/* tempo_snap.c — TEMPO BPM SNAP: the tempo fader lands on whole BPM (rbp v1.43, RAM only).
 *
 * SPDX-License-Identifier: MPL-2.0
 *
 * With the UTILITY switch "TEMPO BPM SNAP" ON, moving a deck's tempo fader sets the tempo whose
 * BPM is the whole number nearest to where the fader is: a 128.00 track goes 128 -> 129 -> 130
 * as the fader moves, and stays on each value over ~1 BPM of fader travel (that is the "detent").
 * The BPM display then reads 129.0, 130.0, ... (the tempo is the smallest step at or above the
 * whole BPM; the display truncates to 0.1 BPM). Ranges ±6/±10/±16 %; WIDE (±100 %, 0.5 % steps)
 * is left as it is. Without a BPM (track not analysed and none detected yet) the fader is stock.
 * SYNC is untouched: with SYNC on rbp ignores the fader anyway. OFF = stock.
 *
 * The fader reaches the engine through
 *   0x0005f638  playengine::PlayEngine::setTempoSlider(EnPlayerChannel ch, float pos)
 *       if (ch < *(u32 *)0x3ee33c && players[ch]) Player::setTempoSlider(players[ch], pos)
 *   0x00084114  playengine::Player::setTempoSlider(float)  -> Tempo::setSliderPosition (0x97750):
 *       units = trunc(pos * range * 100 / step) * step   (0.01 % units; table 0x3f9ae8 =
 *       {range %, step, 1/step}: ±6 % step 0.02 %, ±10/±16 % step 0.05 %, WIDE step 0.5 %),
 *       then the player's speed follows.
 * setTempoSlider's prologue loads a PC-relative literal, so it gets no trampoline: the hook
 * replaces the whole (tiny) function and moves `pos` to the fader position whose stepped tempo
 * is closest to the whole BPM. Player+0xe84 = Tempo*, Tempo+8 = range index (0..3).
 * The track's own BPM: UiGetPlayOrgnalBpm(deck) (0xe74c8, BPM x 100, 0xffff / 0 = none). */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>

#define ADDR_PE_SET_TEMPO     0x0005f638u   /* detoured (whole function replaced) */
#define ADDR_PLAYER_SET_TEMPO 0x00084114u
#define ADDR_ORIG_BPM         0x000e74c8u
#define ADDR_N_CHANNELS       0x003ee33cu   /* u32: number of player channels */
#define ADDR_RANGE_TABLE      0x003f9ae8u   /* {i32 range %, i32 step (0.01 %), f64 1/step} x4 */
#define PLAYER_TEMPO          0xe84
#define TEMPO_RANGE           8

/* ======================= runtime log ======================= */
static int g_rtfd = -2;
static void rtlogf(const char *fmt, ...){
    char b[200]; va_list ap; va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b - 1, fmt, ap); va_end(ap);
    if (n < 0) return; if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n] = '\n';
    if (g_rtfd == -2) g_rtfd = open("/dev/shm/temposnap-rt.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (g_rtfd >= 0 && lseek(g_rtfd, 0, SEEK_END) > 65536) (void)ftruncate(g_rtfd, 0);   /* RAM log stays small */
    if (g_rtfd >= 0) (void)write(g_rtfd, b, n + 1);
}
static void rawlog(const char *s){ (void)write(2, s, strlen(s)); }

/* ======================= detour (no trampoline needed) ======================= */
#define ARM_LDR_PC_M4 0xE51FF004u          /* LDR PC,[PC,#-4] ; .word target */
static int commit_detour(uint32_t target, void *hook){
    long pgsz = sysconf(_SC_PAGESIZE);
    uintptr_t pg = (uintptr_t)target & ~((uintptr_t)pgsz - 1);
    if (mprotect((void*)pg, pgsz * 2, PROT_READ|PROT_WRITE|PROT_EXEC) != 0) return -1;
    volatile uint32_t *t = (volatile uint32_t*)(uintptr_t)target;
    t[1] = (uint32_t)(uintptr_t)hook;
    t[0] = ARM_LDR_PC_M4;
    __builtin___clear_cache((char*)(uintptr_t)target, (char*)(uintptr_t)target + 8);
    mprotect((void*)pg, pgsz * 2, PROT_READ|PROT_EXEC);
    return 0;
}

/* ======================= UTILITY switch ======================= */
#include "../shared-code/rx2modmenu.c"
static volatile int32_t *g_on = &g_rx2mm_always_on;

/* ======================= the hook ======================= */
typedef void     (*player_set_fn)(void *player, float pos);
typedef uint32_t (*orig_bpm_fn)(int deck);
typedef struct { int32_t range, step; double inv_step; } RangeEnt;
/* floor/ceil without libm (the values stay far inside the int range) */
static double fl(double x){ double i = (double)(int32_t)x; return i > x ? i - 1.0 : i; }
static double ce(double x){ double i = (double)(int32_t)x; return i < x ? i + 1.0 : i; }

/* The fader position whose stepped tempo gives the whole BPM nearest to `pos`'s BPM. */
static float snap(void *player, int deck, float pos){
    uint32_t b100 = ((orig_bpm_fn)ADDR_ORIG_BPM)(deck);
    if (b100 == 0 || b100 >= 0xffff) return pos;                       /* no BPM: stock */
    void *tempo = *(void **)((char *)player + PLAYER_TEMPO);
    if (!tempo) return pos;
    uint32_t ri = *(volatile uint32_t *)((char *)tempo + TEMPO_RANGE);
    if (ri > 2) return pos;                                             /* WIDE: stock */
    const RangeEnt *re = (const RangeEnt *)ADDR_RANGE_TABLE + ri;
    double r = re->range, step = re->step, bpm0 = b100 / 100.0;
    double bpm = bpm0 * (1.0 + pos * r / 100.0);
    double lo = bpm0 * (1.0 - r / 100.0), hi = bpm0 * (1.0 + r / 100.0);
    double target = fl(bpm + 0.5);
    if (target > hi) target = fl(hi);
    if (target < lo) target = ce(lo);
    double units = (target / bpm0 - 1.0) * 10000.0;                     /* tempo in 0.01 % */
    /* the smallest tempo step at or above the whole BPM: the display truncates to 0.1 BPM, so
     * it then reads exactly target.0 (one step is < 0.1 BPM in every range snapped here). rbp's own
     * BPM can come out ~0.002 BPM below the exact product, so a step closer than 0.003 BPM to the
     * whole number does not count; tempo 0 is exact. */
    double margin = units > -1e-6 && units < 1e-6 ? -1e-6 : 0.003 / bpm0 * 10000.0;
    double n = ce((units + margin) / step);
    double full = r * 100.0;                                            /* units at pos = ±1 */
    if (n * step > full) n = fl(full / step);
    if (n * step < -full) n = -fl(full / step);
    /* rbp truncates pos*full/step: aim a quarter step past n so it lands on n exactly */
    double p = (n * step + (n > 0 ? 0.25 : n < 0 ? -0.25 : 0.0) * step) / full;
    if (p > 1.0) p = 1.0;
    if (p < -1.0) p = -1.0;
    return (float)p;
}

static unsigned g_nlog;
static int hook_pe_set_tempo(void *pe, uint32_t ch, float pos){
    if (ch >= *(volatile uint32_t *)ADDR_N_CHANNELS) return 0;
    void *player = (*(void ***)((char *)pe + 12))[ch];
    if (!player) return 0;
    if (*g_on){
        float p2 = snap(player, (int)ch, pos);
        if (g_nlog < 40){ g_nlog++;
            rtlogf("deck %u: fader %.4f -> %.4f (track %u.%02u BPM)", ch + 1, pos, p2,
                   ((orig_bpm_fn)ADDR_ORIG_BPM)((int)ch) / 100, ((orig_bpm_fn)ADDR_ORIG_BPM)((int)ch) % 100); }
        pos = p2;
    }
    ((player_set_fn)ADDR_PLAYER_SET_TEMPO)(player, pos);
    return 1;
}

/* ======================= phase 1 / phase 2 ======================= */
static int g_ok;
__attribute__((constructor))
static void temposnap_init(void){
    /* firmware 1.43's words: PlayEngine::setTempoSlider starts push {r3,lr}; ldr r3,[pc,#48];
     * the range table starts {6, 2} */
    volatile uint32_t *f = (volatile uint32_t *)ADDR_PE_SET_TEMPO, *t = (volatile uint32_t *)ADDR_RANGE_TABLE;
    g_ok = f[0] == 0xe92d4008u && f[1] == 0xe59f3030u && t[0] == 6 && t[1] == 2;
    if (!g_ok){ rtlogf("temposnap: code is not firmware 1.43's (%08x %08x), not registering", f[0], f[1]); return; }
    g_on = rx2mod_register("TEMPO BPM SNAP", RX2MM_START(1));
    rx2menu_prepare();
    rx2mm_start_watcher();
    rtlogf("temposnap: registered, switch %s", *g_on ? "ON" : "OFF");
}

__attribute__((visibility("default")))
int temposnap_install(void){
    if (!g_ok){ rawlog("[temposnap] not firmware 1.43\n"); return -1; }
    int bad = 0;
    rx2mm_note(ADDR_PE_SET_TEMPO, 2, 0);
    if (commit_detour(ADDR_PE_SET_TEMPO, (void *)hook_pe_set_tempo) != 0){ rawlog("[temposnap] commit FAIL\n"); bad++; }
    if (rx2menu_install() < 0){ rawlog("[temposnap] modmenu commit FAIL\n"); bad++; }
    return bad ? -bad : 0;
}
