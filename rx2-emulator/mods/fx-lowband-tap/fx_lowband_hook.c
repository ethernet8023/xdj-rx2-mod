/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public License,
 * v. 2.0. If a copy was not distributed with this file, obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * fx_lowband_hook.c — TAP toggles whether the LOW band passes through BEAT FX.
 *
 * Target: XDJ-RX2 rbp v1.43 (ARM EABI5, ET_EXEC). dlopen'd INTO the live rbp by the ptrace
 * injector (no restart). TWO-PHASE install (rbp is multithreaded):
 *   Phase 1 (constructor, siblings running): ONLY mmap trampolines + engine self-test on our
 *     own dummy. Does NOT patch rbp code.
 *   Phase 2 (exported fx_install(), injector has STOPPED ALL threads): write the prologue
 *     patches + cache-flush, alloc/stdio-free.
 *
 * CLEAN RELEASE (device-proven): both detours confirmed working on real hardware.
 *   TAP toggles whether the low band passes through the BEAT FX; the tempo/BPM tap is
 *   disabled. No LED handling (the panel LED is left as-is). Default = bass DRY.
 *
 * Hooks (rbp v1.43 .symtab, all ARM, prologues verified PIC-safe for the 8-byte trampoline):
 *   0x00072cc4 operateBeatEffect(Float2*,int,bool)  push;mov   -> band split (ACTIVE)
 *   0x002e9cf4 MasterInnards::onEv_Tap(bool)         cmp;push   -> toggle + CONSUME (no tempo tap)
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
#define ADDR_ONEV_TAP       0x002e9cf4u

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
    rt_open(); if (g_rtfd >= 0) (void)write(g_rtfd, b, n + 1);
    (void)write(2, b, n + 1);                 /* also stderr if a console is attached */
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

/* ======================= DSP: ~284 Hz COMPLEMENTARY split =================
 * Only ONE filter (the low-pass) runs; the high band is the exact complement
 * high = in - low. So low + high == in SAMPLE-EXACT. When operateBeatEffect is
 * a pass-through (a channel is FX-assigned but no effect is engaged), the hook
 * therefore returns the input unchanged -> no level/tone shift. (The earlier
 * build used a SEPARATE Butterworth high-pass; LP+HP did not reconstruct to
 * unity -> a dip near ~284 Hz + ~0.96x at DC, heard as the deck getting quieter
 * whenever its channel was routed to the BEAT FX, even with the effect off.)
 */
typedef struct { float b0,b1,b2,a1,a2; float z1,z2; } Biquad;
static float bq(Biquad *s, float x){
    float y = s->b0*x + s->z1;
    s->z1 = s->b1*x - s->a1*y + s->z2;
    s->z2 = s->b2*x - s->a2*y;
    return y;
}
static const float A1=-1.9407f, A2=0.9424f;
static Biquad lpL={4.09e-4f,8.18e-4f,4.09e-4f,A1,A2,0,0}, lpR={4.09e-4f,8.18e-4f,4.09e-4f,A1,A2,0,0};

#define MAXBLK 4096
static Float2 g_low[MAXBLK];
static volatile int g_low_through_fx = 0;   /* 0 = bass dry (default); 1 = full band */

/* ======================= shared debounced toggle ======================== */
static long g_last_toggle_ms = 0;
static long now_ms(void){ struct timeval tv; gettimeofday(&tv,0); return tv.tv_sec*1000L + tv.tv_usec/1000L; }
static void set_tap_led(int on){ (void)on; /* TODO(led): panel/sub-MCU LED path */ }
static void tap_toggle(const char *src, int arg){
    long t = now_ms();
    if (t - g_last_toggle_ms > 250){        /* collapse press+release / repeats into one */
        g_low_through_fx = !g_low_through_fx; g_last_toggle_ms = t; set_tap_led(g_low_through_fx);
        rtlogf("TAP %s arg=%d -> TOGGLED, g_low_through_fx=%d", src, arg, g_low_through_fx);
    } else {
        rtlogf("TAP %s arg=%d (debounced, state=%d)", src, arg, g_low_through_fx);
    }
}

/* ======================= the hooks ====================================== */
typedef void (*operate_fn)(void *self, Float2 *blk, int n, int flag);
typedef void (*tap1_fn)(void *self, int pressed);
static operate_fn real_operate = 0;
static tap1_fn    real_onev    = 0;      /* intentionally NOT called (consume the tap) */

static volatile int g_op_seen = 0;
static void hook_operateBeatEffect(void *self, Float2 *blk, int n, int flag){
    if (!g_op_seen){ g_op_seen = 1;
        rtlogf("operate ENTER self=%p blk=%p n=%d flag=%d real=%p", self,(void*)blk,n,flag,(void*)real_operate); }
    if (!blk || !real_operate || g_low_through_fx || n <= 0 || n > MAXBLK){
        if (real_operate) real_operate(self, blk, n, flag);   /* full band */
        return;
    }
    for (int i=0;i<n;i++){
        float lo_l = bq(&lpL, blk[i].l), lo_r = bq(&lpR, blk[i].r);
        g_low[i].l = lo_l;  g_low[i].r = lo_r;
        blk[i].l  -= lo_l;  blk[i].r  -= lo_r;    /* complementary high = in - low (mid+high) */
    }
    real_operate(self, blk, n, flag);                                        /* effect on mid+high */
    for (int i=0;i<n;i++){ blk[i].l += g_low[i].l; blk[i].r += g_low[i].r; } /* + dry lows => bypass EXACT */
}

/* onEv_Tap: debounced toggle, then CONSUME — do not call the original, so the tempo/BPM tap
 * (onEv_Tap -> setBeatEffectBpmDetectMode) no longer fires. (void self, int pressed) */
static void hook_onEv_Tap(void *self, int pressed){
    (void)self;
    tap_toggle("onEv_Tap", pressed);
    /* original intentionally NOT called */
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
    { ADDR_ONEV_TAP,       (void*)&hook_onEv_Tap,          (void**)&real_onev,    "onEv_Tap" },
};
#define NDET ((int)(sizeof g_dets / sizeof g_dets[0]))

/* ======================= phase-1 constructor ============================ */
__attribute__((constructor))
static void fxlowband_init(void){
    rtlogf("init(phase1): default bass DRY; instrumenting %d detours", NDET);

    void *dtr = prepare_tramp((uint32_t)(uintptr_t)&dummy_target);
    if (dtr && commit_detour((uint32_t)(uintptr_t)&dummy_target, (void*)&hook_dummy) == 0){
        real_dummy = (int(*)(int))dtr; int got = dummy_entry(5);
        rtlogf("SELFTEST %s (dummy_target(5)=%d want 600)", got==600?"PASS":"FAIL", got);
    } else rtlogf("SELFTEST prepare/commit failed");

    for (int i=0;i<NDET;i++){
        *g_dets[i].realp = prepare_tramp(g_dets[i].addr);
        rtlogf("prep %-8s @0x%08x tramp=%p", g_dets[i].name, g_dets[i].addr, *g_dets[i].realp);
    }
}

/* ======================= phase-2 entry (injector, all threads stopped) ==== */
__attribute__((visibility("default")))
int fx_install(void){
    int bad = 0;
    for (int i=0;i<NDET;i++){
        if (!*g_dets[i].realp){ rawlog("[fxlowband] fx_install: missing tramp\n"); bad++; continue; }
        if (commit_detour(g_dets[i].addr, g_dets[i].hook) != 0){
            rawlog("[fxlowband] fx_install: commit FAIL\n"); bad++;
        } else rawlog("[fxlowband] fx_install: commit OK\n");
    }
    return bad ? -bad : 0;
}
