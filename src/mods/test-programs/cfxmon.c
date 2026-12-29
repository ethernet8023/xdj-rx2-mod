/* cfxmon.c — dump rbp's SOUND COLOR FX state live (read only, /proc/PID/mem). rbp 1.43.
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 * usage: cfxmon [words]   one line per input channel: id, type now/requested, effect vtable,
 * COLOR (0..1), PARAMETER (0..1), then <words> 32-bit words of the effect object from +24 as hex.
 * Chain: *(0x11099d8) MixerEngine {InputChannel **begin, **end}; InputChannel +40 active
 * SoundColorFx*, +48/+52/+56/+60 the four effects, +64 type now, +68 type requested;
 * SoundColorFx +16 COLOR, +20 PARAMETER.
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
int main(int argc, char **argv){
    int words = argc > 1 ? atoi(argv[1]) : 24, pid = find_rbp(); char p[64];
    if (!pid){ fprintf(stderr, "no rbp\n"); return 1; }
    snprintf(p, sizeof p, "/proc/%d/mem", pid);
    if ((g_fd = open(p, O_RDONLY)) < 0){ perror(p); return 1; }
    uint32_t me = u32(0x011099d8), b = u32(me), e = u32(me + 4);
    for (uint32_t a = b; a < e && a < b + 64; a += 4){
        uint32_t ic = u32(a); if (!ic) continue;
        uint32_t fx = u32(ic + 40);
        printf("ch@%08x type=%u req=%u fx=%08x vt=%08x color=%.4f param=%.4f fx4=%08x %08x %08x %08x |",
               ic, u32(ic + 64), u32(ic + 68), fx, u32(fx), f32(fx + 16), f32(fx + 20),
               u32(ic + 48), u32(ic + 52), u32(ic + 56), u32(ic + 60));
        for (int i = 0; i < words; i++) printf(" %08x", u32(fx + 24 + 4 * i));
        printf("\n");
    }
    return 0;
}
