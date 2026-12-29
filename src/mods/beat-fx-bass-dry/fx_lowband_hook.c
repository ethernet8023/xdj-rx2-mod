/* fx_lowband_hook.c — BEAT FX on mid+high only: the LOW band stays dry (UTILITY switch).
 *
 * Target: XDJ-RX2 rbp v1.43 (ARM EABI5, ET_EXEC). dlopen'd INTO the live rbp by the ptrace
 * injector (no restart). TWO-PHASE install (rbp is multithreaded):
 *   Phase 1 (constructor, siblings running): ONLY mmap trampolines + engine self-test on our
 *     own dummy. Does NOT patch rbp code.
 *   Phase 2 (exported fx_install(), injector has STOPPED ALL threads): write the prologue
 *     patches + cache-flush, alloc/stdio-free.
 *
 * The UTILITY entry "BEAT FX BASS DRY" (../shared-code/rx2modmenu.c) switches it: ON = the
 * low band bypasses the beat effect, OFF = the stock full-band effect (the hook only calls the
 * original). TAP is not hooked: it keeps its stock tempo/BPM tap function.
 *
 * Hook (rbp v1.43 .symtab, ARM, prologue verified PIC-safe for the 8-byte trampoline):
 *   0x00072cc4 operateBeatEffect(Float2*,int,bool)  push;mov   -> band split
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/time.h>
#include <sys/mman.h>

/* ---- rbp v1.43 target addresses (ET_EXEC: runtime addr == link addr) ---- */
#define ADDR_OPERATE_BEATFX 0x00072cc4u

typedef struct { float l, r; } Float2;   /* common::Float2 */

/* ======================= runtime log (to /dev/shm, harvested by dump stick) ===== */
static int g_rtfd = -2;
static void rt_open(void){ if (g_rtfd == -2) g_rtfd = open("/dev/shm/fxlowband-rt.log",
                           O_WRONLY|O_CREAT|O_APPEND, 0644); }
static void rtlogf(const char *fmt, ...){
    char b[192]; va_list ap; va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b - 1, fmt, ap); va_end(ap);
    if (n < 0) return; if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n] = '\n';
    rt_open();
    if (g_rtfd >= 0 && lseek(g_rtfd, 0, SEEK_END) > 65536) (void)ftruncate(g_rtfd, 0);   /* RAM log stays small */
    if (g_rtfd >= 0) (void)write(g_rtfd, b, n + 1);
}
static void rawlog(const char *s){ (void)write(2, s, strlen(s)); }   /* phase-2, alloc-free */

/* ======================= ARM detour engine ============================== */
#define ARM_LDR_PC_M4 0xE51FF004u          /* LDR PC,[PC,#-4] ; .word target  (8 bytes) */
static long g_pagesize;

static void *prepare_tramp(uint32_t target){     /* phase 1: allocate only */
    if (!g_pagesize) g_pagesize = sysconf(_SC_PAGESIZE);
    uint32_t *tr = mmap(NULL, 16, PROT_READ|PROT_WRITE|PROT_EXEC,
                        MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    if (tr == MAP_FAILED) return 0;
    memcpy(tr, (void*)(uintptr_t)target, 8);     /* saved prologue (verified PIC-safe) */
    tr[2] = ARM_LDR_PC_M4;
    tr[3] = target + 8;
    __builtin___clear_cache((char*)tr, (char*)tr + 16);
    return tr;
}
static int commit_detour(uint32_t target, void *hook){   /* phase 2: no alloc, no stdio */
    if (!g_pagesize) g_pagesize = sysconf(_SC_PAGESIZE);
    uintptr_t pg = (uintptr_t)target & ~((uintptr_t)g_pagesize - 1);
    if (mprotect((void*)pg, g_pagesize * 2, PROT_READ|PROT_WRITE|PROT_EXEC) != 0) return -1;
    volatile uint32_t *t = (volatile uint32_t*)(uintptr_t)target;
    t[1] = (uint32_t)(uintptr_t)hook;
    t[0] = ARM_LDR_PC_M4;
    __builtin___clear_cache((char*)(uintptr_t)target, (char*)(uintptr_t)target + 8);
    mprotect((void*)pg, g_pagesize * 2, PROT_READ|PROT_EXEC);
    return 0;
}

/* ======================= DSP: 284 Hz Linkwitz-Riley crossover (4th order) ===========
 * LOW = two Butterworth low-passes in series, HIGH = two Butterworth high-passes in series
 * (fc 284 Hz = the isolator's split). LOW + HIGH has a flat magnitude (an all-pass), so with no
 * effect change the level is unchanged. 24 dB/oct: at 100 Hz only -36 dB of the bass reaches the
 * effect, at 50 Hz -60 dB. (The earlier one-filter split high = in - low was exact but leaked
 * -6 dB at 100 Hz and nearly all of 200 Hz into the effect, measured +4.6 dB bass with ECHO.)
 * The filters run on every block, so their state is warm when the split switches in.
 */
typedef struct { float b0,b1,b2,a1,a2; float z1,z2; } Biquad;
static float bq(Biquad *s, float x){
    float y = s->b0*x + s->z1;
    s->z1 = s->b1*x - s->a1*y + s->z2;
    s->z2 = s->b2*x - s->a2*y;
    return y;
}
#define A1 (-1.94279144f)
#define A2 0.94438295f
#define LPB 3.97879717e-4f, 7.95759435e-4f, 3.97879717e-4f, A1, A2, 0, 0
#define HPB 0.97179360f, -1.94358720f, 0.97179360f, A1, A2, 0, 0
static Biquad lp[2][2] = {{{LPB},{LPB}},{{LPB},{LPB}}}, hp[2][2] = {{{HPB},{HPB}},{{HPB},{HPB}}};

#define MAXBLK 4096
static Float2 g_low[MAXBLK];

/* ======================= UTILITY switch (RAM only) ======================= */
#include "../shared-code/rx2modmenu.c"
static volatile int32_t *g_on = &g_rx2mm_always_on;   /* 0 = act like the stock player */

/* ======================= the hooks ====================================== */
typedef void (*operate_fn)(void *self, Float2 *blk, int n, int flag);
static operate_fn real_operate = 0;
static int g_was_on = 0;

static volatile int g_op_seen = 0;
static void hook_operateBeatEffect(void *self, Float2 *blk, int n, int flag){
    if (!g_op_seen){ g_op_seen = 1;
        rtlogf("operate ENTER self=%p blk=%p n=%d flag=%d real=%p", self,(void*)blk,n,flag,(void*)real_operate); }
    /* BeatEffectManager +52 = the effect running now. TRANS (14), ROLL (15) and PITCH (20) cut,
     * loop or re-pitch the whole signal: a dry bass under them keeps playing unchopped or in the
     * old key, so those three stay stock (full band). Bass stays dry for REVERB, FLANGER, ECHO,
     * DELAY and SPIRAL. */
    int type = self ? *(volatile int32_t *)((char *)self + 52) : 0;
    /* type 0 = no effect running: stock, bit-exact. */
    int stock = type == 0 || type == 14 || type == 15 || type == 20;
    if (!blk || !real_operate || n <= 0 || n > MAXBLK){
        if (real_operate) real_operate(self, blk, n, flag);
        return;
    }
    if (!*g_on){ g_was_on = 0; real_operate(self, blk, n, flag); return; }   /* switch OFF */
    if (!g_was_on){                       /* just switched ON: start the filters from silence */
        g_was_on = 1;
        for (int c = 0; c < 2; c++) for (int k = 0; k < 2; k++){
            lp[c][k].z1 = lp[c][k].z2 = hp[c][k].z1 = hp[c][k].z2 = 0; }
    }
    for (int i = 0; i < n; i++){          /* keep the filters running in every case */
        float l = blk[i].l, r = blk[i].r;
        g_low[i].l = bq(&lp[0][1], bq(&lp[0][0], l));
        g_low[i].r = bq(&lp[1][1], bq(&lp[1][0], r));
        float hl = bq(&hp[0][1], bq(&hp[0][0], l)), hr = bq(&hp[1][1], bq(&hp[1][0], r));
        if (!stock){ blk[i].l = hl; blk[i].r = hr; }
    }
    real_operate(self, blk, n, flag);
    if (stock) return;                    /* no effect, TRANS, ROLL, PITCH: stock, full band */
    for (int i = 0; i < n; i++){ blk[i].l += g_low[i].l; blk[i].r += g_low[i].r; } /* + dry lows */
}

/* ======================= self-test (phase 1) ============================ */
static int (*real_dummy)(int) = 0;
static __attribute__((noinline)) int dummy_target(int x){ __asm__ volatile(""); return x + 1; }
static int hook_dummy(int x){ return real_dummy(x) * 100; }
static int (*volatile dummy_entry)(int) = &dummy_target;

/* ======================= detour table =================================== */
struct det { uint32_t addr; void *hook; void **realp; const char *name; };
static struct det g_dets[] = {
    { ADDR_OPERATE_BEATFX, (void*)&hook_operateBeatEffect, (void**)&real_operate, "operate"  },
};
#define NDET ((int)(sizeof g_dets / sizeof g_dets[0]))

/* ======================= phase-1 constructor ============================ */
__attribute__((constructor))
static void fxlowband_init(void){
    rtlogf("init(phase1): instrumenting %d detours", NDET);
    g_on = rx2mod_register("BEAT FX BASS DRY", RX2MM_START(1));
    rx2menu_prepare();

    void *dtr = prepare_tramp((uint32_t)(uintptr_t)&dummy_target);
    if (dtr && commit_detour((uint32_t)(uintptr_t)&dummy_target, (void*)&hook_dummy) == 0){
        real_dummy = (int(*)(int))dtr; int got = dummy_entry(5);
        rtlogf("SELFTEST %s (dummy_target(5)=%d want 600)", got==600?"PASS":"FAIL", got);
    } else rtlogf("SELFTEST prepare/commit failed");

    for (int i=0;i<NDET;i++){
        *g_dets[i].realp = prepare_tramp(g_dets[i].addr);
        rtlogf("prep %-8s @0x%08x tramp=%p", g_dets[i].name, g_dets[i].addr, *g_dets[i].realp);
    }
    rx2mm_start_watcher();
}

/* ======================= phase-2 entry (injector, all threads stopped) ==== */
__attribute__((visibility("default")))
int fx_install(void){
    int bad = 0;
    for (int i=0;i<NDET;i++){
        if (!*g_dets[i].realp){ rawlog("[fxlowband] fx_install: missing tramp\n"); bad++; continue; }
        rx2mm_note(g_dets[i].addr, 2, 0);
        if (commit_detour(g_dets[i].addr, g_dets[i].hook) != 0){
            rawlog("[fxlowband] fx_install: commit FAIL\n"); bad++;
        } else rawlog("[fxlowband] fx_install: commit OK\n");
    }
    if (rx2menu_install() < 0){ rawlog("[fxlowband] fx_install: modmenu commit FAIL\n"); bad++; }
    return bad ? -bad : 0;
}
