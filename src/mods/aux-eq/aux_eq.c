/* aux_eq.c — AUX EQ: the MIC EQ knobs (HI / LOW) work on the AUX input (rbp v1.43, RAM only).
 *
 * SPDX-License-Identifier: MPL-2.0
 *
 * With the UTILITY switch "AUX EQ" ON, the two EQ knobs of the microphone section set the treble
 * and bass of the AUX input. The microphone keeps the EQ it had at that moment. OFF = stock: the
 * AUX input is flat again and the microphone takes the knobs' current position.
 *
 * The stock mixer has a mixerengine::TwoBandEqualizer (68 bytes) for the microphone only
 * (MicChannel +0xa8). This mod builds a second one with rbp's own constructor, so AUX gets the
 * same curves (HI and LOW shelf, 256 steps) and the same smoothing (one step per 14 samples).
 *
 * Two data words are changed, no code:
 *   0x3f54d8  AuxChannel vtable +8, update(int n): the audio thread calls it for every block. The
 *             input block is equalized into a buffer of ours and the stock update reads that one
 *             (its source pointer: MixerRouteMngr::getPlayEngineDataPointer(3)). So level, the
 *             AUX switch and BEAT FX come after the EQ, as in the microphone channel.
 *   0x4020a4  TwoBandEqualizer vtable +44, volumeConvert(band, 0..1): not passed on for the
 *             microphone while ON. InputChannel::setEqualizerVolume has stored the knob in the
 *             microphone's equalizer before (+0x10 HI, +0x18 LOW), which is where both sides of the
 *             switch read it.
 * Once OFF and flat the equalizer is skipped, so OFF passes AUX through bit-exact. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <malloc.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>

#define MIXER_ENGINE    0x011099d8u   /* MixerEngine *, {InputChannel **begin, **end}; 2 = MIC, 3 = AUX */
#define VT_AUX          0x003f54d0u
#define VT_TBE          0x00402078u
#define SLOT_AUX_UPDATE (VT_AUX + 8)
#define SLOT_TBE_VOL    (VT_TBE + 44)
#define FN_AUX_UPDATE   0x0007e22cu
#define FN_TBE_VOL      0x000a42b8u
#define FN_TBE_CTOR     0x000a4a50u
#define FN_TBE_EXECUTE  0x000a4328u   /* (this, const Float2 *in, Float2 *out, int n) */
#define FN_TBE_INIT     0x000a4cd4u   /* initResources(int frames): the buffer between the two filters */
#define FN_TBE_RESET    0x000a4d84u   /* assignReset(): clears the filters' history */
#define FN_ROUTE_PTR    0x0006e2fcu   /* MixerRouteMngr::getPlayEngineDataPointer(ch) -> Float2 ** */
#define CH_MIC          2
#define CH_AUX          3
#define BAND_HI         0
#define BAND_LOW        2
#define FLAT            128           /* step of the middle position: b == a, output = input */
#define FRAMES          1024          /* a block is 64 frames */

/* ======================= runtime log ======================= */
static int g_rtfd = -2;
static void rtlogf(const char *fmt, ...){
    char b[200]; va_list ap; va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b - 1, fmt, ap); va_end(ap);
    if (n < 0) return; if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n] = '\n';
    if (g_rtfd == -2) g_rtfd = open("/dev/shm/auxeq-rt.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (g_rtfd >= 0 && lseek(g_rtfd, 0, SEEK_END) > 65536) (void)ftruncate(g_rtfd, 0);   /* RAM log stays small */
    if (g_rtfd >= 0) (void)write(g_rtfd, b, n + 1);
}
static void rawlog(const char *s){ (void)write(2, s, strlen(s)); }

#include "../shared-code/rx2modmenu.c"
static volatile int32_t *g_on = &g_rx2mm_always_on;

/* ======================= the equalizer ======================= */
typedef void (*update_fn)(char *ch, int n);
typedef void (*vol_fn)(char *tbe, int band, float v);
#define STOCK_UPDATE ((update_fn)FN_AUX_UPDATE)
#define STOCK_VOL    ((vol_fn)FN_TBE_VOL)

static char *g_mic;                      /* the microphone's TwoBandEqualizer */
static char *g_eq;                       /* ours, for AUX */
static float *g_buf;                     /* FRAMES stereo frames */
static int g_was, g_active, g_tail;      /* audio thread only */

static float knob(int band){ return *(volatile float *)(g_mic + 16 + 4 * band); }
/* a band's smoother: +12 step to reach, +16 step now, +24 done */
static int32_t *smoother(int band){ return *(int32_t **)(g_eq + 48 + 4 * band); }
static int flat(int band){ int32_t *s = smoother(band); return s[3] == FLAT && s[4] == FLAT; }

/* audio thread, once per block: no allocation, no file access, no lock */
static void hook_update(char *ch, int n){
    int on = *g_on != 0;
    if (on != g_was){
        g_was = on;
        if (on && !g_active){ ((void (*)(char *))FN_TBE_RESET)(g_eq); g_active = 1; }
        if (!on){                                  /* the microphone takes the knobs back */
            STOCK_VOL(g_mic, BAND_HI, knob(BAND_HI));
            STOCK_VOL(g_mic, BAND_LOW, knob(BAND_LOW));
        }
        g_tail = 0;
    }
    if (!g_active || n <= 0 || n > FRAMES){ STOCK_UPDATE(ch, n); return; }
    STOCK_VOL(g_eq, BAND_HI, on ? knob(BAND_HI) : 0.5f);
    STOCK_VOL(g_eq, BAND_LOW, on ? knob(BAND_LOW) : 0.5f);
    if (!on && flat(BAND_HI) && flat(BAND_LOW) && (g_tail += n) > 4096)
        g_active = 0;                              /* flat, and the filters have run out */
    float **src = ((float **(*)(int))FN_ROUTE_PTR)(CH_AUX), *in = *src;
    if (!in){ STOCK_UPDATE(ch, n); return; }
    ((void (*)(char *, const float *, float *, int))FN_TBE_EXECUTE)(g_eq, in, g_buf, n);
    *src = g_buf;
    STOCK_UPDATE(ch, n);
    __sync_bool_compare_and_swap(src, g_buf, in);  /* not if the route changed meanwhile */
}
/* the thread that reads the panel */
static void hook_vol(char *tbe, int band, float v){
    if (*g_on && tbe == g_mic) return;
    STOCK_VOL(tbe, band, v);
}

/* ======================= phase 1 / phase 2 ======================= */
static const struct { uint32_t at, stock; void *hook; } DET[] = {
    { SLOT_AUX_UPDATE, FN_AUX_UPDATE, (void *)hook_update },
    { SLOT_TBE_VOL,    FN_TBE_VOL,    (void *)hook_vol } };
static const struct { uint32_t at, w; } CODE[] = {  /* first words of what we call */
    { FN_TBE_CTOR, 0xe92d4070u }, { FN_TBE_EXECUTE, 0xe92d4ff0u }, { FN_TBE_INIT, 0xe92d4038u },
    { FN_TBE_RESET, 0xe92d4010u }, { FN_AUX_UPDATE, 0xe92d4ff8u } };
#define N(a) (sizeof(a) / sizeof((a)[0]))
static uint32_t rd(uint32_t a){ return *(volatile uint32_t *)(uintptr_t)a; }

static int g_ok;
__attribute__((constructor))
static void auxeq_init(void){
    for (unsigned i = 0; i < N(DET); i++)
        if (rd(DET[i].at) != DET[i].stock){
            rtlogf("auxeq: word %08x is %08x, not firmware 1.43's, not registering", DET[i].at, rd(DET[i].at)); return; }
    for (unsigned i = 0; i < N(CODE); i++)
        if (rd(CODE[i].at) != CODE[i].w){
            rtlogf("auxeq: code %08x is %08x, not firmware 1.43's, not registering", CODE[i].at, rd(CODE[i].at)); return; }
    uint32_t *me = *(uint32_t **)MIXER_ENGINE;
    if (!me || me[1] - me[0] < 4 * 4){ rtlogf("auxeq: no mixer yet"); return; }
    uint32_t *ch = (uint32_t *)(uintptr_t)me[0];
    char *mic = (char *)(uintptr_t)ch[CH_MIC], *aux = (char *)(uintptr_t)ch[CH_AUX];
    if (*(uint32_t *)(mic + 20) != CH_MIC || *(uint32_t *)(aux + 20) != CH_AUX || *(uint32_t *)aux != VT_AUX
        || **(uint32_t **)(mic + 0xa8) != VT_TBE){ rtlogf("auxeq: MIC/AUX channels not found"); return; }
    g_mic = *(char **)(mic + 0xa8);
    g_eq = calloc(1, 128);
    g_buf = memalign(16, FRAMES * 8);
    if (!g_eq || !g_buf){ rtlogf("auxeq: no memory"); return; }
    ((void (*)(char *))FN_TBE_CTOR)(g_eq);
    *(uint32_t *)(g_eq + 4) = 44100; *(float *)(g_eq + 8) = 1.0f / 44100; *(int32_t *)(g_eq + 12) = FRAMES;
    ((void (*)(char *, int))FN_TBE_INIT)(g_eq, FRAMES);
    for (int b = 0; b < 3; b++){ int32_t *s = smoother(b); s[3] = s[4] = FLAT; }   /* the constructor starts at 0 */
    g_ok = 1;
    g_on = rx2mod_register("AUX EQ", 0);
    rx2menu_prepare();
    rx2mm_start_watcher();
    rtlogf("auxeq: registered, switch %s, knobs HI %d LOW %d (0..255)", *g_on ? "ON" : "OFF",
           (int)(knob(BAND_HI) * 255 + 0.5f), (int)(knob(BAND_LOW) * 255 + 0.5f));
}

__attribute__((visibility("default")))
int auxeq_install(void){
    if (!g_ok){ rawlog("[auxeq] not firmware 1.43\n"); return -1; }
    int bad = 0;
    uintptr_t pg = sysconf(_SC_PAGESIZE);
    for (unsigned i = 0; i < N(DET); i++){
        void *base = (void *)(uintptr_t)(DET[i].at & ~(pg - 1));
        if (mprotect(base, pg, PROT_READ | PROT_WRITE | PROT_EXEC) != 0){ bad++; continue; }
        rx2mm_note(DET[i].at, 1, 0);
        *(volatile uint32_t *)(uintptr_t)DET[i].at = (uint32_t)(uintptr_t)DET[i].hook;
        mprotect(base, pg, PROT_READ | PROT_EXEC);
    }
    if (bad) rawlog("[auxeq] commit FAIL\n");
    if (rx2menu_install() < 0){ rawlog("[auxeq] modmenu commit FAIL\n"); bad++; }
    return bad ? -bad : 0;
}
