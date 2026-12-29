/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public License,
 * v. 2.0. If a copy of this file was not distributed with it, obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * bitcrush_delay_hook.c — two extra live-RAM mods for XDJ-RX2 rbp v1.43:
 *
 *  1) BITCRUSH (master + booth + headphones), toggled by LONG-PRESSING the
 *     DUB ECHO Sound Color FX selector (key 0x50a5, long-press 500 ms).
 *     While bitcrush is ON the DUB ECHO LED is forced to flash at double the
 *     stock blink rate (period 125 ms instead of 250 ms), and the normal
 *     short-press DUB ECHO toggle is preserved (deferred until release).
 *
 *  2) HEADPHONE-ONLY CONFIGURABLE DELAY (0..500 ms).
 *     The deck has three independent stereo output streams (master / headphone /
 *     booth).  mixerengine::HeadPhone::update() writes ONLY output slot 1
 *     (headphone DAC), so delaying its output leaves master + booth untouched.
 *     Config: integer milliseconds in /dev/shm/rx2-hpdelay.cfg (written by the
 *     loader from hpdelay.ms on the USB stick); default 0 = bypass.
 *     Delay state is a static 32768-frame Float2 ring (256 KiB), pre-faulted in
 *     phase 1; the audio hook performs no allocation or syscalls.
 *
 * Two-phase install (same engine as fx_lowband_hook.c):
 *   Phase 1 (constructor, rbp threads running): mmap trampolines, read delay
 *     config, pre-fault the delay ring, self-test the detour engine.
 *   Phase 2 (exported crush_install(), injector stops all threads): patch the
 *     8-byte prologues below, flush caches.  All targets are disjoint from the
 *     FLAC/WAV hook and the low-band FX hook.
 *
 * rbp v1.43 targets (ARM, ET_EXEC runtime == link; first 8 bytes verified PIC-safe):
 *   0x0032028c ui::KeyInput::getLongPressTime()          b830d0e1 202104e3
 *   0x0031cdb0 uif::IKeyManager::onKey(KeyInput*)        f04f2de9 0140a0e1
 *   0x0031c8e4 uif::IKeyManager::onLongPress(...)        f8452de9 0380a0e1
 *   0x00269388 ui::MixerChInnards::onEv_ColorFxSW(...)   f8452de9 0050a0e1
 *   0x0026668c ui::Mixer::checkLedStat(...)              f04f2de9 0050a0e1
 *   0x0005cbac mixerengine::HeadPhone::update(int,int)   70402de9 0240a0e1
 *   0x00046a3c djengine::DjEngineIF::audioDeviceIOCallback f0472de9 0390a0e1
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>

/* ---- rbp v1.43 target addresses (ET_EXEC: runtime addr == link addr) ---- */
#define ADDR_GET_LONGPRESS      0x0032028cu
#define ADDR_IKEY_ONKEY         0x0031cdb0u
#define ADDR_IKEY_ONLONGPRESS   0x0031c8e4u
#define ADDR_ONEV_COLORFXSW     0x00269388u
#define ADDR_CHECK_LEDSTAT      0x0026668cu
#define ADDR_HEADPHONE_UPDATE   0x0005cbacu

#define ADDR_LED_SETSTATE       0x00261814u
#define ADDR_GET_OUT_PTR        0x0006dfdcu   /* DeviceRouteMngr::getOutputDeviceDataPointer */
#define ADDR_OVERSAMPLING_RATE  0x003edeacu   /* DjEngineIF::OVER_SAMPLING_RATE (44100) */
#define ADDR_UPDATE_CH_STATUS   0x00265ef4u   /* ui::Mixer::updateChannelStatus(Channel,bool) */
#define ADDR_ONEV_COLORFXOFF    0x00268e10u   /* MixerChInnards::onEv_ColorFxOff() */
#define ADDR_INPUT_OPERATE_SCFX 0x0007ed50u   /* InputChannel::operateSoundColorFx(Float2*,int) */

/* ---- tunables ---- */
#ifndef RX2_CRUSH_HOLD
#define RX2_CRUSH_HOLD 16            /* sample-and-hold factor */
#endif
#ifndef RX2_CRUSH_BITS
#define RX2_CRUSH_BITS 8             /* quantization bit depth */
#endif
#ifndef RX2_HP_DELAY_MS_DEFAULT
#define RX2_HP_DELAY_MS_DEFAULT 0    /* bypass unless hpdelay.ms is supplied */
#endif
#define RX2_HP_DELAY_MAX_MS 500
#define HP_RING_FRAMES 32768         /* 256 KiB of Float2; > 500 ms @ 48 kHz */

#define CRUSH_STEPS ((float)((1L << RX2_CRUSH_BITS) - 1L))

typedef struct { float l, r; } Float2;   /* common::Float2 */

/* ======================= runtime log (to /dev/shm) ====================== */
static int g_rtfd = -2;
static void rt_open(void){ if (g_rtfd == -2) g_rtfd = open("/dev/shm/crushdelay-rt.log",
                           O_WRONLY|O_CREAT|O_APPEND, 0644); }
static void rtlogf(const char *fmt, ...){
    char b[192]; va_list ap; va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b - 1, fmt, ap); va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof b - 2) n = (int)sizeof b - 2;
    b[n] = '\n';
    rt_open(); if (g_rtfd >= 0) (void)write(g_rtfd, b, n + 1);
    (void)write(2, b, n + 1);
}
static void rawlog(const char *s){ (void)write(2, s, strlen(s)); }

/* ======================= ARM detour engine ============================== */
#define ARM_LDR_PC_M4 0xE51FF004u          /* LDR PC,[PC,#-4] ; .word target */
static long g_pagesize;

static void *prepare_tramp(uint32_t target){
    if (!g_pagesize) g_pagesize = sysconf(_SC_PAGESIZE);
    uint32_t *tr = mmap(NULL, 16, PROT_READ|PROT_WRITE|PROT_EXEC,
                        MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    if (tr == MAP_FAILED) return 0;
    memcpy(tr, (void*)(uintptr_t)target, 8);
    tr[2] = ARM_LDR_PC_M4;
    tr[3] = target + 8;
    __builtin___clear_cache((char*)tr, (char*)tr + 16);
    return tr;
}
static int commit_detour(uint32_t target, void *hook){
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

/* ======================= global state =================================== */
static volatile int g_crush_on = 0;     /* UI writes, audio callback reads */
#define MAX_DUB_PENDING 8
typedef struct { void *self; uint32_t ui_ch; } DubPending;
static DubPending g_dub[MAX_DUB_PENDING]; /* deferred DUB ECHO press, one per channel */
static int g_dub_n = 0;
static int g_dub_long = 0;              /* long press fired during this press */
static int g_long_fired = 0;            /* debounce duplicate per-channel long presses */
static int g_dub_crush_press = 0;       /* bitcrush was ON when DubEcho was pressed */
static void *g_mixer_self = 0;          /* ui::Mixer*, captured in checkLedStat */

/* ======================= bitcrush DSP =================================== */
/* Per-channel crush state (InputChannel id 0/1).  The effect is a virtual
 * Sound Color FX layered on the channel buffers:
 *   - per-channel amount knob (ColorKnob) is bipolar from center = off:
 *       LEFT  (below center) = sample-rate crush / sample-and-hold ("crush down"),
 *       RIGHT (above center) = bit-depth crush / quantization ("crush up");
 *   - min-max knob (CfxParameterKnob) scales the crush range: at 0 max hold=4x
 *     and 12-bit floor, at 0.5 hold up to ~34x / 9-bit floor, at 1 hold 64x /
 *     2-bit floor.  (The floor means min-max shapes character, never mutes it.)
 * The raw knob values live on the current SoundColorFx object at
 * InputChannel+0x28 (+0x10 amount, +0x14 parameter), propagated across SCFX
 * switches by the engine itself. */
typedef struct { float hold_l, hold_r; int phase; } CrushState;
static CrushState g_crush_st[2];

static inline float clamp01(float v){
    if (!(v == v)) return 0.0f;
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}
static inline float crush_quant(float v, float steps){
    if (!(v == v)) return 0.0f;
    if (v > 1.0f) v = 1.0f;
    else if (v < -1.0f) v = -1.0f;
    float s = v * steps;
    s = (s >= 0.0f) ? (s + 0.5f) : (s - 0.5f);
    int q = (int)s;
    return (float)q / steps;
}
static void crush_process(Float2 *buf, int n, CrushState *st,
                          int hold, float steps){
    int phase = st->phase;
    float hl = st->hold_l, hr = st->hold_r;
    if (hold < 1) hold = 1;
    for (int i = 0; i < n; i++){
        if (phase <= 0){
            hl = crush_quant(buf[i].l, steps);
            hr = crush_quant(buf[i].r, steps);
            phase = hold;
        }
        phase--;
        buf[i].l = hl;
        buf[i].r = hr;
    }
    st->phase = phase; st->hold_l = hl; st->hold_r = hr;
}

/* ======================= headphone delay DSP ============================ */
static Float2 g_hp_ring[HP_RING_FRAMES];
static int g_hp_delay_samples = 0;      /* 0 = bypass */
static int g_hp_write_pos = 0;

static int read_hp_delay_ms(void){
    int fd = open("/dev/shm/rx2-hpdelay.cfg", O_RDONLY);
    if (fd < 0) return RX2_HP_DELAY_MS_DEFAULT;
    char b[32];
    int n = read(fd, b, sizeof b - 1);
    close(fd);
    if (n <= 0) return RX2_HP_DELAY_MS_DEFAULT;
    b[n] = 0;
    int v = 0, seen = 0;
    for (int i = 0; i < n; i++){
        char c = b[i];
        if (c >= '0' && c <= '9'){
            if (v < 100000) v = v * 10 + (c - '0');
            seen = 1;
        } else if (seen) {
            break;
        }
    }
    if (!seen) return RX2_HP_DELAY_MS_DEFAULT;
    if (v < 0) v = 0;
    if (v > RX2_HP_DELAY_MAX_MS) v = RX2_HP_DELAY_MAX_MS;
    return v;
}

static void hp_delay_process(Float2 *buf, int n){
    int d = g_hp_delay_samples;
    if (d <= 0 || !buf || n <= 0) return;
    int w = g_hp_write_pos;
    for (int i = 0; i < n; i++){
        Float2 in = buf[i];
        Float2 out = g_hp_ring[w];
        g_hp_ring[w] = in;
        buf[i] = out;
        w++;
        if (w >= d) w = 0;
    }
    g_hp_write_pos = w;
}

/* ======================= hook types ===================================== */
typedef uint32_t (*get_longpress_fn)(void *self);
typedef uint32_t (*ikey_onkey_fn)(void *self, void *keyinput);
typedef uint32_t (*ikey_onlongpress_fn)(void *self, int keyCode, int channel, void *holder);
typedef uint32_t (*on_ev_colorfx_sw_fn)(void *self, int evType, int sw_on_off);
typedef uint32_t (*check_ledstat_fn)(void *self, void *ledStat);
typedef uint32_t (*hp_update_fn)(void *self, int internalSamples, int outSamples);
typedef uint32_t (*input_operate_scfx_fn)(void *self, Float2 *buf, int n);
typedef void (*led_setstate_fn)(void *led, int state, unsigned period, unsigned phase,
                                long lng, int brightness);

static get_longpress_fn   real_getLongPressTime = 0;
static ikey_onkey_fn      real_IKeyManager_onKey = 0;
static ikey_onlongpress_fn real_IKeyManager_onLongPress = 0;
static on_ev_colorfx_sw_fn real_onEv_ColorFxSW = 0;
static check_ledstat_fn   real_checkLedStat = 0;
static hp_update_fn       real_HeadPhone_update = 0;
static input_operate_scfx_fn real_operateSoundColorFx = 0;

/* ======================= UI / key hooks ================================= */
/* Make the DUB ECHO selector report a 500 ms long-press time. */
static uint32_t hook_getLongPressTime(void *self){
    uint16_t kc = self ? *(uint16_t*)((char*)self + 8) : 0;
    if (kc == 0x50a5) return 0x1f4u;    /* 500 ms */
    return real_getLongPressTime ? real_getLongPressTime(self) : 0;
}

static void update_status_ui(int ui_ch){
    if (ui_ch && g_mixer_self){
        typedef void (*upd_fn)(void*, int, int);
        ((upd_fn)(uintptr_t)ADDR_UPDATE_CH_STATUS)(g_mixer_self, ui_ch, 1);
    }
}

/* Turn SCFX off on all pending mixer channels (when bitcrush takes over). */
static void scfx_off_pending(void){
    int n = g_dub_n;
    typedef uint32_t (*off_fn)(void*);
    for (int i = 0; i < n; i++){
        void *s = g_dub[i].self;
        if (!s) continue;
        uint32_t r = ((off_fn)(uintptr_t)ADDR_ONEV_COLORFXOFF)(s);
        rtlogf(" bitcrush-on SCFX off self=%p ui_ch=%u ret=%u", s,
               (unsigned)g_dub[i].ui_ch, r);
        if (r == 1) update_status_ui((int)g_dub[i].ui_ch);
    }
}

/* Defer the normal short-press DubEcho SCFX toggle until release.
 * Shared SCFX keys can arrive once per mixer channel (two MixerChInnards
 * objects); keep every pending channel object, not just the last one. */
static uint32_t hook_onEv_ColorFxSW(void *self, int evType, int sw_on_off){
    if (evType == 2){                   /* DUB ECHO (SoundColorFxType 3) */
        if (self){
            int n = g_dub_n;
            int found = 0;
            for (int i = 0; i < n; i++){
                if (g_dub[i].self == self){ found = 1; break; }
            }
            if (!found && n < MAX_DUB_PENDING){
                if (n == 0){
                    g_dub_long = 0;
                    g_dub_crush_press = g_crush_on;
                }
                g_dub[n].self = self;
                g_dub[n].ui_ch = *(uint8_t*)((char*)self + 0x26);
                g_dub_n = n + 1;
            }
            rtlogf("ColorFxSW defer self=%p ui_ch=%u n=%d crush=%d", self,
                   (unsigned)*(uint8_t*)((char*)self + 0x26), g_dub_n,
                   g_dub_crush_press);
        }
        /* Return 0 so MixerSkeleton skips updateChannelStatus; we replay
         * real onEv plus updateChannelStatus on release for a short press. */
        return 0;
    }
    /* Pressing Filter/Sweep/Noise while bitcrush is ON leaves bitcrush and
     * switches to the requested SCFX effect. */
    if (g_crush_on){
        g_crush_on = 0;
        rtlogf("SCFX evType=%d -> bitcrush OFF", evType);
    }
    return real_onEv_ColorFxSW ? real_onEv_ColorFxSW(self, evType, sw_on_off) : 0;
}

/* Long press of DUB ECHO toggles bitcrush and consumes the long-press event.
 * Duplicate channel timers both fire on a shared button; toggle only once. */
static uint32_t hook_IKeyManager_onLongPress(void *self, int keyCode, int channel, void *holder){
    if (keyCode == 0x50a5){
        g_dub_long = 1;
        if (!g_long_fired){
            g_long_fired = 1;
            if (!g_crush_on){
                g_crush_on = 1;
                scfx_off_pending();     /* bitcrush replaces the active SCFX effect */
                rtlogf("DUB ECHO long-press ch=%d -> bitcrush ON", channel);
            } else {
                g_crush_on = 0;
                rtlogf("DUB ECHO long-press ch=%d -> bitcrush OFF", channel);
            }
        } else {
            rtlogf("DUB ECHO long-press duplicate ch=%d ignored", channel);
        }
        return 0;
    }
    return real_IKeyManager_onLongPress ?
           real_IKeyManager_onLongPress(self, keyCode, channel, holder) : 0;
}

/* Observe release so a short press toggles SCFX (or disables bitcrush if it
 * was ON when pressed); clear state. */
static uint32_t hook_IKeyManager_onKey(void *self, void *keyinput){
    uint16_t kc = 0;
    uint8_t op = 0xff, ch = 0;
    if (keyinput){
        kc = *(uint16_t*)((char*)keyinput + 8);
        ch = *(uint8_t*)((char*)keyinput + 0x0a);
        op = (uint8_t)(*((uint8_t*)keyinput + 0x0b) & 0x0f);
    }
    if (kc == 0x50a5 && op == 0){        /* fresh physical press: re-arm long press */
        g_long_fired = 0;
        rtlogf("DUB ECHO press ch=%u n=%d", ch, g_dub_n);
    }
    uint32_t ret = real_IKeyManager_onKey ? real_IKeyManager_onKey(self, keyinput) : 0;
    if (kc == 0x50a5 && (op == 2 || op == 3)){
        int n = g_dub_n;
        int do_toggle = (op == 2 && !g_dub_long);
        rtlogf("DUB ECHO release op=%u ch=%u n=%d long=%d fire=%d toggle=%d crushpress=%d cr=on=%d",
               op, ch, n, g_dub_long, g_long_fired, do_toggle, g_dub_crush_press, g_crush_on);
        if (do_toggle && n > 0){
            if (g_dub_crush_press || g_crush_on){
                /* bitcrush was ON: pressing DUB ECHO disables bitcrush; SCFX stays off */
                if (g_crush_on){
                    g_crush_on = 0;
                    rtlogf("DUB ECHO short press -> bitcrush OFF");
                }
                for (int i = 0; i < n; i++) update_status_ui((int)g_dub[i].ui_ch);
            } else if (real_onEv_ColorFxSW){
                for (int i = 0; i < n; i++){
                    uint32_t r = real_onEv_ColorFxSW(g_dub[i].self, 2, 2);
                    rtlogf(" replay self=%p ui_ch=%u ret=%u", g_dub[i].self,
                           (unsigned)g_dub[i].ui_ch, r);
                    if (r == 1) update_status_ui((int)g_dub[i].ui_ch);
                }
            }
        }
        g_dub_n = 0;
        g_dub_long = 0;
        g_long_fired = 0;
        g_dub_crush_press = 0;
    }
    return ret;
}

/* While bitcrush is ON, force the DUB ECHO LED (ID 0x29) to blink at 125 ms. */
static uint32_t hook_checkLedStat(void *self, void *ledStat){
    g_mixer_self = self;
    uint32_t ret = real_checkLedStat ? real_checkLedStat(self, ledStat) : 0;
    if (!g_crush_on || !ledStat) return ret;
    uint16_t stride = *(uint16_t*)((char*)ledStat + 0x0e);
    uint16_t *map = *(uint16_t**)((char*)ledStat + 0x10);
    void *leds = *(void**)((char*)ledStat + 0x08);
    if (!map || !leds || stride == 0) return ret;
    uint16_t slot = map[(size_t)0x29 * stride];    /* LED ID 0x29 = CfxDubEcho */
    if (!slot) return ret;
    void *led = (char*)leds + (size_t)0x2c * (size_t)(slot - 1);
    uint32_t now = *(uint32_t*)ledStat;
    led_setstate_fn setstate = (led_setstate_fn)(uintptr_t)ADDR_LED_SETSTATE;
    setstate(led, 2, 125u, now, 0, 0);
    return ret;
}

/* ======================= audio hooks ==================================== */
/* Headphone-only delay: HeadPhone::update writes output slot 1 (headphone DAC). */
static uint32_t hook_HeadPhone_update(void *self, int internalSamples, int outSamples){
    uint32_t ret = real_HeadPhone_update ?
                   real_HeadPhone_update(self, internalSamples, outSamples) : 0;
    if (g_hp_delay_samples <= 0 || !self || outSamples <= 0) return ret;
    int devId = *(int*)((char*)self + 4);          /* EnOutputDevice = 1 (headphone) */
    typedef void *(*get_out_fn)(int);
    Float2 *out = ((get_out_fn)(uintptr_t)ADDR_GET_OUT_PTR)(devId);
    if (out) hp_delay_process(out, outSamples);
    return ret;
}

/* Per-channel bitcrush: InputChannel::operateSoundColorFx gets this channel's
 * Float2 buffer; process after the stock SCFX (which is Off while bitcrush is
 * active).  Reading the current SoundColorFx object's raw knob fields gives
 * this channel's amount + the min-max parameter. */
static uint32_t hook_operateSoundColorFx(void *self, Float2 *buf, int n){
    uint32_t ret = real_operateSoundColorFx ?
                   real_operateSoundColorFx(self, buf, n) : 0;
    if (!self || !buf || n <= 0) return ret;
    int id = *(int*)((char*)self + 0x14);          /* InputChannel::getId() */
    if (id < 0 || id > 1) id = 0;
    if (!g_crush_on){
        g_crush_st[id].phase = 0;
        return ret;
    }
    void *scfx = *(void**)((char*)self + 0x28);    /* current SoundColorFx object */
    if (!scfx){
        g_crush_st[id].phase = 0;
        return ret;
    }
    float raw_amt = *(volatile float*)((char*)scfx + 0x10);
    float raw_par = *(volatile float*)((char*)scfx + 0x14);
    raw_amt = clamp01(raw_amt == raw_amt ? raw_amt : 0.5f);
    raw_par = clamp01(raw_par == raw_par ? raw_par : 0.5f);
    float delta = raw_amt - 0.5f;
    float mag = delta < 0.0f ? -delta : delta;
    if (mag < 0.001f){                             /* center detent = dry / off */
        g_crush_st[id].phase = 0;
        return ret;
    }
    float a = mag * 2.0f;                          /* 0..1 away from center */
    if (a > 1.0f) a = 1.0f;
    if (delta < 0.0f){
        /* "crush down": sample-rate reduction / sample-and-hold */
        float max_hold = 4.0f + 60.0f * raw_par;   /* 4 .. 64 */
        int hold = (int)(1.0f + a * (max_hold - 1.0f) + 0.5f);
        if (hold < 1) hold = 1; else if (hold > 64) hold = 64;
        crush_process(buf, n, &g_crush_st[id], hold, 65535.0f);
    } else {
        /* "crush up": bit-depth reduction / quantization */
        float max_reduce = 4.0f + 10.0f * raw_par; /* 4 .. 14 bits */
        int bits = 16 - (int)(a * max_reduce + 0.5f);
        if (bits < 2) bits = 2; else if (bits > 16) bits = 16;
        float steps = (float)((1L << bits) - 1L);
        crush_process(buf, n, &g_crush_st[id], 1, steps);
    }
    return ret;
}

/* ======================= self-test (phase 1) ============================ */
static int (*real_dummy)(int) = 0;
static __attribute__((noinline)) int dummy_target(int x){ __asm__ volatile(""); return x + 1; }
static int hook_dummy(int x){ return real_dummy(x) * 100; }
static int (*volatile dummy_entry)(int) = &dummy_target;

/* ======================= detour table =================================== */
struct det { uint32_t addr; void *hook; void **realp; const char *name; };
static struct det g_dets[] = {
    { ADDR_GET_LONGPRESS,     (void*)&hook_getLongPressTime,             (void**)&real_getLongPressTime,      "getLongPressTime" },
    { ADDR_IKEY_ONKEY,        (void*)&hook_IKeyManager_onKey,            (void**)&real_IKeyManager_onKey,      "IKeyManager::onKey" },
    { ADDR_IKEY_ONLONGPRESS,  (void*)&hook_IKeyManager_onLongPress,      (void**)&real_IKeyManager_onLongPress,"IKeyManager::onLongPress" },
    { ADDR_ONEV_COLORFXSW,    (void*)&hook_onEv_ColorFxSW,               (void**)&real_onEv_ColorFxSW,         "onEv_ColorFxSW" },
    { ADDR_CHECK_LEDSTAT,     (void*)&hook_checkLedStat,                 (void**)&real_checkLedStat,           "checkLedStat" },
    { ADDR_HEADPHONE_UPDATE,  (void*)&hook_HeadPhone_update,             (void**)&real_HeadPhone_update,       "HeadPhone::update" },
    { ADDR_INPUT_OPERATE_SCFX,(void*)&hook_operateSoundColorFx,          (void**)&real_operateSoundColorFx,    "InputChannel::operateSoundColorFx" },
};
#define NDET ((int)(sizeof g_dets / sizeof g_dets[0]))

/* ======================= phase-1 constructor ============================ */
__attribute__((constructor))
static void crushdelay_init(void){
    int ms = read_hp_delay_ms();
    int sr = *(volatile int*)(uintptr_t)ADDR_OVERSAMPLING_RATE;
    if (sr < 8000 || sr > 192000) sr = 44100;
    long long ds = ((long long)sr * (long long)ms) / 1000LL;
    if (ds < 0) ds = 0;
    if (ds > HP_RING_FRAMES) ds = HP_RING_FRAMES;
    g_hp_delay_samples = (int)ds;
    for (int i = 0; i < HP_RING_FRAMES; i++){ g_hp_ring[i].l = 0.0f; g_hp_ring[i].r = 0.0f; }
    rtlogf("init(phase1): bitcrush OFF; hp delay %d ms = %d samples @ %d Hz; %d detours",
           ms, g_hp_delay_samples, sr, NDET);

    void *dtr = prepare_tramp((uint32_t)(uintptr_t)&dummy_target);
    if (dtr && commit_detour((uint32_t)(uintptr_t)&dummy_target, (void*)&hook_dummy) == 0){
        real_dummy = (int(*)(int))dtr; int got = dummy_entry(5);
        rtlogf("SELFTEST %s (dummy_target(5)=%d want 600)", got==600?"PASS":"FAIL", got);
    } else rtlogf("SELFTEST prepare/commit failed");

    for (int i = 0; i < NDET; i++){
        *g_dets[i].realp = prepare_tramp(g_dets[i].addr);
        rtlogf("prep %-20s @0x%08x tramp=%p", g_dets[i].name, g_dets[i].addr, *g_dets[i].realp);
    }
}

/* ======================= phase-2 entry (threads stopped) ================ */
__attribute__((visibility("default")))
int crush_install(void){
    int bad = 0;
    for (int i = 0; i < NDET; i++){
        if (!*g_dets[i].realp){ rawlog("[crushdelay] crush_install: missing tramp\n"); bad++; continue; }
        if (commit_detour(g_dets[i].addr, g_dets[i].hook) != 0){
            rawlog("[crushdelay] crush_install: commit FAIL\n"); bad++;
        } else rawlog("[crushdelay] crush_install: commit OK\n");
    }
    return bad ? -bad : 0;
}
