/* bitcrush.c — BITCRUSH: a fifth Sound Color FX on a long press of DUB ECHO (rbp v1.43, RAM only).
 *
 * SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy
 * of the MPL was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
 *
 * Idea, hook points and effect by ethernet8023:
 *   https://github.com/floracerflipit/xdj-rx2-mod/pull/3
 * Changed here: no headphone delay, UTILITY switch, unload, key handling per channel, no limiting
 * at full scale, a short fade when the effect goes on or off.
 *
 * With the UTILITY switch "BITCRUSH" ON:
 *   DUB ECHO held 500 ms   bitcrush on (the Sound Color FX in use goes off), held again: off
 *   DUB ECHO short         bitcrush off; if it is off already: stock DUB ECHO, on release
 *   FILTER, SWEEP, NOISE   bitcrush off, that effect on
 *   DUB ECHO key           blinks at twice the stock rate while bitcrush is on
 *   COLOR, per channel     centre = dry, left = sample and hold, right = fewer bits
 *   PARAMETER              how far COLOR goes: hold 4..64 samples, 12..2 bits
 * OFF = stock: every hook passes straight on.
 *
 * rbp sends each key press once per mixer channel, so everything about the key is kept per press:
 * which channels hold it, whether the long press has fired, whether the press was dealt with. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>

#define FN_LONG_TIME    0x0032028cu   /* ui::KeyInput::getLongPressTime() -> ms */
#define FN_ON_KEY       0x0031cdb0u   /* uif::IKeyManager::onKey(KeyInput *) */
#define FN_ON_LONG      0x0031c8e4u   /* uif::IKeyManager::onLongPress(key, channel, holder) */
#define FN_CFX_SW       0x00269388u   /* ui::MixerChInnards::onEv_ColorFxSW(effect, sw) */
#define FN_LED_STAT     0x0026668cu   /* ui::Mixer::checkLedStat(LedStat *) */
#define FN_OPERATE_CFX  0x0007ed50u   /* mixerengine::InputChannel::operateSoundColorFx(Float2 *, int); CH1/CH2 only */
#define FN_CFX_OFF      0x00268e10u   /* ui::MixerChInnards::onEv_ColorFxOff() */
#define FN_CH_STATUS    0x00265ef4u   /* ui::Mixer::updateChannelStatus(channel, 1) */
#define FN_LED_SET      0x00261814u   /* Led::setState(state, period, phase, long, brightness) */
#define KEY_DUB_ECHO    0x50a5
#define EV_DUB_ECHO     2
#define LED_DUB_ECHO    0x29
#define LONG_MS         500
#define BLINK_MS        125           /* stock effects blink at 250 */

/* ======================= runtime log ======================= */
static int g_rtfd = -2;
static void rtlogf(const char *fmt, ...){
    char b[200]; va_list ap; va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b - 1, fmt, ap); va_end(ap);
    if (n < 0) return; if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n] = '\n';
    if (g_rtfd == -2) g_rtfd = open("/dev/shm/bitcrush-rt.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (g_rtfd >= 0 && lseek(g_rtfd, 0, SEEK_END) > 65536) (void)ftruncate(g_rtfd, 0);   /* RAM log stays small */
    if (g_rtfd >= 0) (void)write(g_rtfd, b, n + 1);
}
static void rawlog(const char *s){ (void)write(2, s, strlen(s)); }

#include "../shared-code/rx2modmenu.c"
static volatile int32_t *g_on = &g_rx2mm_always_on;
static volatile int32_t g_crush;         /* the UI writes it, the audio thread reads it */

#include "crush_dsp.h"

/* ======================= the key ======================= */
static uint32_t *g_tramp;                /* per function: its first two instructions, then a jump behind them */
enum { TR_LONG_TIME = 0, TR_ON_KEY = 4, TR_ON_LONG = 8, TR_CFX_SW = 12, TR_LED = 16, TR_CFX = 20 };
#define STOCK(tr, type) ((type)(uintptr_t)(g_tramp + (tr)))

static void *g_mixer;                    /* ui::Mixer */
static struct {
    unsigned down;                       /* bit per channel that holds DUB ECHO */
    int lng, done, was_on;               /* long press fired, press dealt with, bitcrush was on */
    int n; char *ch[4];                  /* the channels (MixerChInnards) whose stock press waits for the release */
} g_key;

static void ch_status(char *ch){
    if (g_mixer) ((void (*)(void *, int, int))FN_CH_STATUS)(g_mixer, (uint8_t)ch[0x26], 1);
}
static uint32_t hook_long_time(char *key){
    if (*g_on && *(uint16_t *)(key + 8) == KEY_DUB_ECHO) return LONG_MS;
    return STOCK(TR_LONG_TIME, uint32_t (*)(char *))(key);
}
typedef uint32_t (*sw_fn)(char *, int, int);
static uint32_t hook_cfx_sw(char *ch, int ev, int sw){
    if (*g_on && ev == EV_DUB_ECHO && g_key.down){          /* long or short? known on release */
        int i = 0;
        while (i < g_key.n && g_key.ch[i] != ch) i++;
        if (i == g_key.n && i < 4){ g_key.ch[i] = ch; g_key.n = i + 1; }
        return 0;                                           /* 0 = nothing changed */
    }
    if (g_crush){ g_crush = 0; rtlogf("bitcrush OFF (effect key %d)", ev); }
    return STOCK(TR_CFX_SW, sw_fn)(ch, ev, sw);
}
static uint32_t hook_on_long(void *km, int key, int channel, void *holder){
    if (key != KEY_DUB_ECHO || !g_key.down)
        return STOCK(TR_ON_LONG, uint32_t (*)(void *, int, int, void *))(km, key, channel, holder);
    if (g_key.lng || g_key.done) return 0;                  /* the second channel's timer */
    g_key.lng = 1;
    if (!*g_on) return 0;
    g_crush = !g_crush;
    if (g_crush)
        for (int i = 0; i < g_key.n; i++)
            if (((uint32_t (*)(void *))FN_CFX_OFF)(g_key.ch[i]) == 1) ch_status(g_key.ch[i]);
    rtlogf("bitcrush %s (long press)", g_crush ? "ON" : "OFF");
    return 0;
}
static void short_press(void){
    if (g_key.was_on){
        if (g_crush){ g_crush = 0; rtlogf("bitcrush OFF (short press)"); }
        for (int i = 0; i < g_key.n; i++) ch_status(g_key.ch[i]);
        return;
    }
    for (int i = 0; i < g_key.n; i++)
        if (STOCK(TR_CFX_SW, sw_fn)(g_key.ch[i], EV_DUB_ECHO, 2) == 1) ch_status(g_key.ch[i]);
}
static uint32_t hook_on_key(void *km, const uint8_t *key){
    uint32_t (*stock)(void *, const uint8_t *) = STOCK(TR_ON_KEY, uint32_t (*)(void *, const uint8_t *));
    if (!key || *(const uint16_t *)(key + 8) != KEY_DUB_ECHO || !(*g_on || g_key.down)) return stock(km, key);
    int op = key[11] & 15;
    unsigned bit = 1u << (key[10] & 7);
    if (op == 0){
        if (!g_key.down || (g_key.down & bit)){             /* a new press (also if a release got lost) */
            memset(&g_key, 0, sizeof g_key);
            g_key.was_on = g_crush;
        }
        g_key.down |= bit;
    }
    uint32_t r = stock(km, key);
    if ((op == 2 || op == 3) && (g_key.down & bit)){
        if (!g_key.done){
            g_key.done = 1;
            if (op == 2 && !g_key.lng) short_press();
        }
        g_key.down &= ~bit;
        if (!g_key.down) g_key.n = 0;
    }
    return r;
}
static uint32_t hook_led(void *mixer, char *st){
    g_mixer = mixer;
    uint32_t r = STOCK(TR_LED, uint32_t (*)(void *, char *))(mixer, st);
    if (!*g_on && g_crush) g_crush = 0;                     /* switched off in UTILITY */
    if (!g_crush || !st) return r;
    unsigned stride = *(uint16_t *)(st + 0x0e);
    uint16_t *map = *(uint16_t **)(st + 0x10);
    char *leds = *(char **)(st + 0x08);
    unsigned slot = map && leds && stride ? map[LED_DUB_ECHO * stride] : 0;
    if (slot)
        ((void (*)(void *, int, unsigned, unsigned, long, int))FN_LED_SET)
            (leds + 0x2c * (slot - 1), 2, BLINK_MS, *(uint32_t *)st, 0, 0);
    return r;
}

/* ======================= the audio ======================= */
/* audio thread, once per block and channel: no allocation, no file access, no lock */
static uint32_t hook_cfx(char *ic, float *buf, int n){
    uint32_t r = STOCK(TR_CFX, uint32_t (*)(char *, float *, int))(ic, buf, n);
    unsigned id = *(uint32_t *)(ic + 0x14);
    if (id > 1 || !buf || n <= 0) return r;
    int on = g_crush && *g_on;
    if (!on && !g_st[id].fade) return r;
    char *fx = *(char **)(ic + 0x28);                       /* the effect in use, holds the knobs */
    if (fx) crush_block(&g_st[id], buf, n, on, *(volatile float *)(fx + 0x10), *(volatile float *)(fx + 0x14));
    return r;
}

/* ======================= phase 1 / phase 2 ======================= */
static const struct { uint32_t fn, w0, w1; void *hook; int tr; } DET[] = {
    { FN_LONG_TIME,   0xe1d030b8u, 0xe3042120u, (void *)hook_long_time, TR_LONG_TIME },
    { FN_ON_KEY,      0xe92d4ff0u, 0xe1a04001u, (void *)hook_on_key,    TR_ON_KEY },
    { FN_ON_LONG,     0xe92d45f8u, 0xe1a08003u, (void *)hook_on_long,   TR_ON_LONG },
    { FN_CFX_SW,      0xe92d45f8u, 0xe1a05000u, (void *)hook_cfx_sw,    TR_CFX_SW },
    { FN_LED_STAT,    0xe92d4ff0u, 0xe1a05000u, (void *)hook_led,       TR_LED },
    { FN_OPERATE_CFX, 0xe92d45f8u, 0xed2d8b02u, (void *)hook_cfx,       TR_CFX } };
#define N(a) (sizeof(a) / sizeof((a)[0]))

static int g_ok;
__attribute__((constructor))
static void bitcrush_init(void){
    for (unsigned i = 0; i < N(DET); i++){
        volatile uint32_t *f = (volatile uint32_t *)(uintptr_t)DET[i].fn;
        if (f[0] != DET[i].w0 || f[1] != DET[i].w1){
            rtlogf("bitcrush: code is not firmware 1.43's (%08x: %08x %08x), not registering", DET[i].fn, f[0], f[1]); return; }
    }
    g_tramp = mmap(0, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (g_tramp == MAP_FAILED){ rtlogf("bitcrush: no trampoline page"); return; }
    for (unsigned i = 0; i < N(DET); i++){
        uint32_t *t = g_tramp + DET[i].tr;
        t[0] = DET[i].w0; t[1] = DET[i].w1; t[2] = 0xE51FF004u; t[3] = DET[i].fn + 8;   /* ldr pc,[pc,#-4] */
    }
    __builtin___clear_cache((char *)g_tramp, (char *)(g_tramp + 4 * N(DET)));
    g_ok = 1;
    g_on = rx2mod_register("BITCRUSH", 0);
    rx2menu_prepare();
    rx2mm_start_watcher();
    rtlogf("bitcrush: registered, switch %s", *g_on ? "ON" : "OFF");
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
int bitcrush_install(void){
    if (!g_ok){ rawlog("[bitcrush] not firmware 1.43\n"); return -1; }
    int bad = 0;
    g_crush = 0;
    memset(&g_key, 0, sizeof g_key);
    memset(g_st, 0, sizeof g_st);
    for (unsigned i = 0; i < N(DET); i++) bad += set_words(DET[i].fn, 0xE51FF004u, (uint32_t)(uintptr_t)DET[i].hook);
    if (bad) rawlog("[bitcrush] commit FAIL\n");
    if (rx2menu_install() < 0){ rawlog("[bitcrush] modmenu commit FAIL\n"); bad++; }
    return bad ? -bad : 0;
}
