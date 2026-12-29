/* bfxmon.c — dump rbp's BEAT FX state live (read only, /proc/PID/mem). rbp 1.43.
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 * usage: bfxmon [words]   one line: effect in use, type now/requested, ON, BEAT button now/requested,
 * LEVEL/DEPTH, quantize flags, the effect's time and beat limits, then <words> 32-bit words of the
 * effect object from +0 as hex.
 * Chain: *(0x11099d8) MixerEngine +60 BeatEffectManager: +8 effect in use, +12 the other one,
 * +16 Off +20 Reverb +24 Trans +28 Roll +32 Flanger +36 Echo +40 Delay +44 Spiral +48 Pitch,
 * +4 CH SELECT, +52 type now, +56 type requested, +160/+164 BEAT button, +168 LEVEL/DEPTH (float), +172 quantize.
 * BeatEffect: +28 time, +56 ON (byte), +64 BEAT button, +68 max / +72 min BEAT button.
 * While BEAT FX is off the manager holds the Off effect in +8 and the selected one in +12; the
 * fields shown are the selected effect's (the one in +8 when it is not Off).
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
static int g_fd;
static uint32_t u32(uint32_t a){ uint32_t v = 0; return pread(g_fd, &v, 4, a) == 4 ? v : 0; }
static uint8_t u8(uint32_t a){ uint8_t v = 0; pread(g_fd, &v, 1, a); return v; }
static float f32(uint32_t a){ float v = 0; pread(g_fd, &v, 4, a); return v; }
static int find_rbp(void){
    DIR *d = opendir("/proc"); struct dirent *e; char p[300], b[32];
    while (d && (e = readdir(d))){
        snprintf(p, sizeof p, "/proc/%s/comm", e->d_name);
        FILE *f = fopen(p, "r"); if (!f) continue;
        if (fgets(b, sizeof b, f) && !strncmp(b, "rbp", 3) && (b[3] == '\n' || b[3] == '_')){ fclose(f); closedir(d); return atoi(e->d_name); }
        fclose(f);
    }
    if (d) closedir(d);
    return 0;
}
static const char *names[] = { "OFF", "REVERB", "TRANS", "ROLL", "FLANGER", "ECHO", "DELAY", "SPIRAL", "PITCH" };
static const char *which(uint32_t m, uint32_t fx){
    for (int i = 0; i < 9; i++) if (u32(m + 16 + 4 * i) == fx) return names[i];
    return "?";
}
int main(int argc, char **argv){
    int words = argc > 1 ? atoi(argv[1]) : 24, pid = find_rbp(); char p[64];
    if (!pid){ fprintf(stderr, "no rbp\n"); return 1; }
    snprintf(p, sizeof p, "/proc/%d/mem", pid);
    if ((g_fd = open(p, O_RDONLY)) < 0){ perror(p); return 1; }
    uint32_t m = u32(u32(0x011099d8) + 60), cur = u32(m + 8), o = u32(m + 12);
    uint32_t fx = cur == u32(m + 16) ? o : cur;          /* the selected effect */
    printf("mgr=%08x ch=%u cur=%s sel=%s@%08x type=%u req=%u on=%u btn=%u req=%u level=%.4f q=%u,%u,%u "
           "time=%u(%.3f) btn=%u max=%u min=%u |",
           m, u32(m + 4), which(m, cur), which(m, fx), fx, u32(m + 52), u32(m + 56), u8(fx + 56),
           u32(m + 160), u32(m + 164), f32(m + 168), u8(m + 172), u8(m + 173), u8(m + 174),
           u32(fx + 28), f32(fx + 28), u32(fx + 64), u32(fx + 68), u32(fx + 72));
    for (int i = 0; i < words; i++) printf(" %08x", u32(fx + 4 * i));
    printf("\n");
    return 0;
}
