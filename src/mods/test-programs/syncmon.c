/* syncmon.c — read rbp's sync and beat-grid state live (read only, /proc/PID/mem).
 *
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 *
 * usage: syncmon [count [interval_ms [l|s|j]]]   (rbp 1.43; "l" = loop/quantize, "s" = slip, "j" = jog view)
 * One line per sample:
 *   master, then per deck: sync state, SYNC on, playing position, beat in bar + phase in the beat
 *   (from the beat grid), tempo % (fader / sync), grid BPM at the position.
 * Pointer chain:
 *   *(0x1109df8) PlayEngine (*(0x11099d8) = MixerEngine); +12 Player *array; +0x4c SyncMgr; +0x50 SyncMaster
 *   SyncMgr +12 SyncInfoMgr {int n; SyncInfo *arr (116 bytes each: +4 state, +9 sync on)}
 *   SyncMaster +12 master index (+28 while +26 is set: dummy master)
 *   Player +0xe68 position (samples, 44.1 kHz), +0xe84 Tempo*, +0xbc ReaderOwner*
 *   Tempo +16 tempo (fraction), +48 sync tempo, +37/+64 flags
 *   ReaderOwner +4 -> +0x6a0 BeatPosition {u32 n; i32 offset_ms; ...; myBeat *begin @16, *end @20}
 *   myBeat {u16 beat_in_bar; u16 bpm_x100; u32 msec}
 * Loop view ("l"):
 *   Player +0xeb0 LoopStatusManager {LoopStatus *arr; int n (10); u8; int current}
 *   LoopStatus (28 bytes) +0 LoopPoint* current, +4 basic, +8 third; LoopPoint {i32 in; i32 out; u16 num; u16 den}
 *   Player +0xc0 TimeStretchManager: +8 TimeStretch* {+16 out->in on, +17 in->out on, +20 in, +24 out,
 *   +32 quantize pending, +36 quantize point (samples)}; Player +0xedc quantize beat value
 * Slip view ("s"): Player +0xf25 SLIP on, +0xf26 slipping, +0xf44 slip-off position (valid while
 *   +0xf56), +0xf5f/+0xf60 slip loop / slip reverse waiting; Player +0xee4 LoopAdjust {+24 mode
 *   (1 = IN ADJUST, 2 = OUT ADJUST), +28 in, +32 out}; then the words +0xf28..+0xf40 (ms if they
 *   look like a position).
 * Jog view ("j"): Player +0xe98 VINYL mode, +0xe99 jog touched, +0xe9c jog speed (float, 1.0 = one turn
 *   per 1.8 s), +0xea4 jog state (1 scratch, 2-4 spin, 5 pitch bend), Tempo +24 pitch bend (fraction); Player +0xeac VinylSpeedAdjust
 *   {+4 step scale, +8 base speed, +12 target, +16 speed now, +20 knob value 0..255, +24 ramp running,
 *   +28..+34 flags (+30 TOUCH, +31 RELEASE adjust on)}.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <time.h>

static int g_fd;
static int rd(uint32_t a, void *o, int n){ return pread(g_fd, o, n, a) == n ? 0 : -1; }
static uint32_t u32(uint32_t a){ uint32_t v = 0; rd(a, &v, 4); return v; }
static uint8_t u8(uint32_t a){ uint8_t v = 0; rd(a, &v, 1); return v; }
static double f64(uint32_t a){ double v = 0; rd(a, &v, 8); return v; }
static const char *sms(int32_t v, char *b){ if (v == 0x7fffffff) return "-"; snprintf(b, 16, "%.0f", v / 44.1); return b; }

static const char *st(uint32_t s){
    switch (s){
    case 0x8000: return "UNLOADED";
    case 0x0100: return "INV_M_OFF"; case 0x0110: return "INV_M_ON";
    case 0x0200: return "INV_S_OFF"; case 0x0210: return "INV_S_ON";
    case 0x1100: return "M_OFF";     case 0x1101: return "M_OFF_STBY";
    case 0x1110: return "M_ON_STBY"; case 0x1111: return "M_ON_BPM";
    case 0x1200: return "S_OFF";     case 0x1201: return "S_OFF_STBY";
    case 0x1210: return "S_ON_STBY"; case 0x1219: return "S_ON_BPM";
    case 0x121a: return "S_ON_BEAT"; case 0x121b: return "S_OUT_RANGE";
    } return "?";
}

static int find_rbp(void){
    DIR *d = opendir("/proc"); struct dirent *e; char p[64], b[32];
    while (d && (e = readdir(d))){
        snprintf(p, sizeof p, "/proc/%s/comm", e->d_name);
        FILE *f = fopen(p, "r"); if (!f) continue;
        if (fgets(b, sizeof b, f) && !strncmp(b, "rbp", 3) && (b[3] == '\n' || b[3] == '_')){ fclose(f); closedir(d); return atoi(e->d_name); }
        fclose(f);
    }
    if (d) closedir(d);
    return 0;
}

int main(int argc, char **argv){
    int count = argc > 1 ? atoi(argv[1]) : 1, ms = argc > 2 ? atoi(argv[2]) : 500;
    int loopview = argc > 3 && argv[3][0] == 'l', slipview = argc > 3 && argv[3][0] == 's';
    int jogview = argc > 3 && argv[3][0] == 'j';
    int pid = find_rbp(); char p[64];
    if (!pid){ fprintf(stderr, "no rbp\n"); return 1; }
    snprintf(p, sizeof p, "/proc/%d/mem", pid);
    if ((g_fd = open(p, O_RDONLY)) < 0){ perror(p); return 1; }
    for (int k = 0; k < count; k++){
        uint32_t pe = u32(0x01109df8);
        uint32_t smgr = u32(pe + 0x4c), smas = u32(pe + 0x50), sim = u32(smgr + 12);
        int master = u8(smas + 26) ? (int)u32(smas + 28) : (int)u32(smas + 12);
        uint32_t n = u32(sim), arr = u32(sim + 4), players = u32(pe + 12);
        printf("master=%d", master);
        for (uint32_t i = 0; i < n && i < 2; i++){
            uint32_t s = u32(arr + 116 * i + 4); int on = u8(arr + 116 * i + 9);
            uint32_t pl = u32(players + 4 * i);   /* PE+12 = Player *array */
            if (!pl){ printf(" | D%u -", i + 1); continue; }
            uint32_t pos = u32(pl + 0xe68), tp = u32(pl + 0xe84);
            double tempo = f64(tp + 16), stempo = f64(tp + 48);
            double pos_ms = pos / 44.1;
            /* beat grid */
            uint32_t ro = u32(pl + 0xbc), rimpl = ro ? u32(ro + 4) : 0, bp = rimpl ? u32(rimpl + 0x6a0) : 0;
            char beat[48] = "no grid";
            if (bp){
                int32_t off = (int32_t)u32(bp + 4); uint32_t b0 = u32(bp + 16), b1 = u32(bp + 20);
                uint32_t nb = (b1 - b0) / 8, lo = 0, hi = nb;
                double t = pos_ms - off;
                while (lo < hi){ uint32_t m = (lo + hi) / 2; if (u32(b0 + 8 * m + 4) <= t) lo = m + 1; else hi = m; }
                if (lo > 0 && lo < nb){
                    uint32_t a = b0 + 8 * (lo - 1);
                    double t0 = u32(a + 4), t1 = u32(a + 12);
                    uint16_t bib, bpm; rd(a, &bib, 2); rd(a + 2, &bpm, 2);
                    snprintf(beat, sizeof beat, "beat %u.%03d grid %.2f", bib, (int)(1000 * (t - t0) / (t1 - t0)), bpm / 100.0);
                }
            }
            if (jogview){
                uint32_t v = u32(pl + 0xeac); float js, a4, a8, a12, a16;
                rd(pl + 0xe9c, &js, 4); rd(v + 4, &a4, 4); rd(v + 8, &a8, 4); rd(v + 12, &a12, 4); rd(v + 16, &a16, 4);
                struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
                printf(" | t=%ld D%u pos=%.1f vinyl=%d touch=%d js=%+.3f st=%d pb=%+.4f | vsa val=%u run=%d spd=%.3f tgt=%.3f base=%.3f k=%.3f fl=%02x%02x%02x%02x%02x%02x%02x",
                       (long)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000), i + 1, pos_ms, u8(pl + 0xe98), u8(pl + 0xe99), js, (int)u32(pl + 0xea4), f64(u32(pl + 0xe84) + 24),
                       u32(v + 20), (int)u32(v + 24), a16, a12, a8, a4,
                       u8(v + 28), u8(v + 29), u8(v + 30), u8(v + 31), u8(v + 32), u8(v + 33), u8(v + 34));
                continue;
            }
            if (slipview){
                uint32_t la = u32(pl + 0xee4), lsm = u32(pl + 0xeb0), cur = u32(lsm + 12), lp = u32(u32(lsm) + 28 * cur);
                char a1[16], a2[16], a3[16], a4[16], a5[16];
                printf(" | D%u pos=%.0f slip=%d/%d off=%s%s stby=%d/%d adj=%u %s-%s loop %s-%s |",
                       i + 1, pos_ms, u8(pl + 0xf25), u8(pl + 0xf26), sms((int32_t)u32(pl + 0xf44), a1),
                       u8(pl + 0xf56) ? "" : "(x)", u8(pl + 0xf5f), u8(pl + 0xf60), u32(la + 24),
                       sms((int32_t)u32(la + 28), a2), sms((int32_t)u32(la + 32), a3),
                       sms((int32_t)u32(lp), a4), sms((int32_t)u32(lp + 4), a5));
                for (uint32_t o = 0xf28; o <= 0xf40; o += 4){
                    int32_t v = (int32_t)u32(pl + o);
                    if (v > 1000 && v < 44100 * 1200) printf(" %x=%.0fms", o, v / 44.1); else printf(" %x=%d", o, v);
                }
                continue;
            }
            if (loopview){
                uint32_t lsm = u32(pl + 0xeb0), cur = u32(lsm + 12), lp = u32(u32(lsm) + 28 * cur);
                int32_t in = (int32_t)u32(lp), out = (int32_t)u32(lp + 4); uint16_t nd[2]; rd(lp + 8, nd, 4);
                uint32_t ts = u32(pl + 0xc8);
                char a1[16], a2[16], a3[16], a4[16], a5[16];
                printf(" | D%u pos=%.0f %s slot=%u loop %s-%s %u/%u | ts on=%d/%d %s-%s q=%d@%s qv=%d",
                       i + 1, pos_ms, beat, cur, sms(in, a1), sms(out, a2), nd[0], nd[1],
                       u8(ts + 16), u8(ts + 17), sms((int32_t)u32(ts + 20), a3), sms((int32_t)u32(ts + 24), a4),
                       u8(ts + 32), sms((int32_t)u32(ts + 36), a5), (int)u32(pl + 0xedc));
                continue;
            }
            printf(" | D%u %-11s sync=%d pos=%8.0fms %s tempo=%+.2f%% stempo=%+.2f%%",
                   i + 1, st(s), on, pos_ms, beat, tempo * 100, stempo * 100);
        }
        printf("\n"); fflush(stdout);
        if (k + 1 < count) usleep(ms * 1000);
    }
    return 0;
}
