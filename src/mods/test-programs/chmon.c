/* chmon.c — dump rbp's mixer channel objects live (read only, /proc/PID/mem). rbp 1.43.
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 * usage: chmon                 list the channels: index, object, vtable, id (+4)
 *        chmon <i> <off> <n>   n words of channel i from byte offset off: offset, hex, float
 *        chmon <i> <off> <n> p same, but follow the pointer at <off> first (dump the pointed object)
 *        <i> = e: the MixerEngine itself (+48 HeadPhone, +52 BoothMonitor)
 *        chmon v <vtable>      find objects with that vtable among pointers in the MixerEngine and one level below
 * Chain: *(0x11099d8) MixerEngine {InputChannel **begin, **end}; CH1, CH2, MIC, AUX (EnMixerChannel 0..3).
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
    int pid = find_rbp(); char p[64];
    if (!pid){ fprintf(stderr, "no rbp\n"); return 1; }
    snprintf(p, sizeof p, "/proc/%d/mem", pid);
    if ((g_fd = open(p, O_RDONLY)) < 0){ perror(p); return 1; }
    uint32_t me = u32(0x011099d8), b = u32(me), e = u32(me + 4);
    if (argc < 4){
        for (uint32_t a = b, i = 0; a < e && i < 16; a += 4, i++){
            uint32_t o = u32(a);
            printf("%u obj=%08x vt=%08x id=%u\n", i, o, u32(o), u32(o + 4));
        }
        return 0;
    }
    if (argv[1][0] == 'v'){
        uint32_t vt = strtoul(argv[2], 0, 0);
        for (uint32_t k = 0; k < 0x200; k += 4){
            uint32_t p1 = u32(me + k);
            if (p1 < 0x1000000) continue;
            if (u32(p1) == vt) printf("me+%03x -> %08x\n", k, p1);
            for (uint32_t j = 0; j < 0x200; j += 4){
                uint32_t p2 = u32(p1 + j);
                if (p2 >= 0x1000000 && u32(p2) == vt) printf("me+%03x +%03x -> %08x\n", k, j, p2);
            }
        }
        return 0;
    }
    uint32_t o = argv[1][0] == 'e' ? me : u32(b + 4 * atoi(argv[1])), off = strtoul(argv[2], 0, 0), n = atoi(argv[3]);
    if (argc > 4 && argv[4][0] == 'p'){ o = u32(o + off); off = 0; }
    for (uint32_t k = 0; k < n; k++){
        uint32_t v = u32(o + off + 4 * k); float f; memcpy(&f, &v, 4);
        printf("%03x %08x %g\n", off + 4 * k, v, f);
    }
    return 0;
}
