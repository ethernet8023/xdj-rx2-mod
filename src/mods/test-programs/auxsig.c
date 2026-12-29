/* auxsig.c — TEST ONLY, never on a stick: feeds a test signal into the MIC and AUX channels of a
 * running rbp (the emulator delivers silence there) and measures what the channels make of it.
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 * Load it after the mods:  inject <rbp pid> /dev/shm/auxsig.so <offset of auxsig_install>
 * Then write one letter to /dev/shm/auxsig.cmd; the answer is appended to /dev/shm/auxsig.txt:
 *   t  multitone (8 frequencies, whole Hz): gain of MIC and AUX per frequency in dB, 1 s window
 *   c  200 Hz sine for 3 s: largest second difference of the AUX output, in units of the clean sine
 *      (clicks), and whether output == input * level bit by bit over the last 0.2 s
 * It wraps update() in both channels' vtables (+8), behind which the mod's hook sits. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
typedef void (*update_fn)(char *, int);
#define FS 44100
#define CAP (3 * FS)
static const int FQ[8] = { 30, 100, 300, 1000, 3000, 5000, 10000, 16000 };
static float *g_sig, *g_in[2], *g_out[2];      /* one channel (left) each */
static volatile int g_mode, g_pos[2];
static update_fn g_next[2];
static uint32_t g_slot[2];
static float *(*g_unused);

static void run(int k, char *ch, int n){
    int id = *(int *)(ch + 20);
    if (!g_mode){ g_next[k](ch, n); return; }
    float **src = ((float **(*)(int))0x0006e2fcu)(id), *in = *src;
    int p = g_pos[k];
    static float tmp[2][2048];
    if (!in || n > 1024){ g_next[k](ch, n); return; }
    for (int i = 0; i < n; i++) tmp[k][2 * i] = tmp[k][2 * i + 1] = g_sig[(p + i) % FS];
    *src = tmp[k];
    g_next[k](ch, n);
    *src = in;
    const float *out = *(float **)(ch + 32);
    for (int i = 0; i < n && p + i < CAP; i++){ g_in[k][p + i] = tmp[k][2 * i]; g_out[k][p + i] = out[2 * i]; }
    g_pos[k] = p + n;
}
static void up_mic(char *ch, int n){ run(0, ch, n); }
static void up_aux(char *ch, int n){ run(1, ch, n); }

static void say(const char *f, ...){
    char b[400]; va_list a; va_start(a, f); int n = vsnprintf(b, sizeof b, f, a); va_end(a);
    int fd = open("/dev/shm/auxsig.txt", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0){ (void)write(fd, b, n); close(fd); }
}
/* sin/cos by recurrence in double, no libm */
static double s1(double x){ double t = x, s = x; for (int k = 1; k < 12; k++){ t *= -x * x / ((2 * k) * (2 * k + 1)); s += t; } return s; }
static double c1(double x){ double t = 1, s = 1; for (int k = 1; k < 12; k++){ t *= -x * x / ((2 * k - 1) * (2 * k)); s += t; } return s; }
static double pw(const float *x, int f){
    double w = 2 * 3.14159265358979 * f / FS, c = c1(w), s = s1(w), a = 1, b = 0, re = 0, im = 0;
    for (int i = 0; i < FS; i++){ re += x[i] * a; im += x[i] * b; double t = a * c - b * s; b = a * s + b * c; a = t; }
    return re * re + im * im;
}
static double lg(double v){ int e = 0; while (v >= 2){ v /= 2; e++; } while (v < 1){ v *= 2; e--; }
    double z = (v - 1) / (v + 1), t = z, s = 0; for (int k = 1; k < 30; k += 2){ s += t / k; t *= z * z; }
    return (e * 0.693147180559945 + 2 * s) / 2.302585092994046; }
static void tone(int nf, const int *f, double amp){
    memset(g_sig, 0, FS * 4);
    for (int k = 0; k < nf; k++){
        double w = 2 * 3.14159265358979 * f[k] / FS, c = c1(w), s = s1(w), a = c1(k * .7), b = s1(k * .7);
        for (int i = 0; i < FS; i++){ g_sig[i] += amp * b; double t = a * c - b * s; b = a * s + b * c; a = t; }
    }
}
static void *work(void *u){
    (void)u;
    for (;;){
        usleep(50000);
        char c = 0; int fd = open("/dev/shm/auxsig.cmd", O_RDONLY);
        if (fd < 0) continue;
        (void)read(fd, &c, 1); close(fd); unlink("/dev/shm/auxsig.cmd");
        int clicks = c == 'c', two = 200;
        if (clicks) tone(1, &two, 0.25); else tone(8, FQ, 0.03);
        g_pos[0] = g_pos[1] = 0; __sync_synchronize(); g_mode = 1;
        int need = clicks ? CAP : FS * 3 / 2, w = 0;
        while ((g_pos[0] < need || g_pos[1] < need) && w++ < 600) usleep(50000);
        g_mode = 0; usleep(20000);
        if (w >= 600){ say("TIMEOUT %d %d\n", g_pos[0], g_pos[1]); continue; }
        if (!clicks) for (int k = 0; k < 2; k++){
            char b[200]; int l = 0;
            for (int j = 0; j < 8; j++){
                double r = pw(g_out[k] + FS / 2, FQ[j]) / pw(g_in[k] + FS / 2, FQ[j]);
                int m = r > 1e-12 ? (int)(1000 * lg(r)) : -99999;          /* 10*log10 in 1/100 dB */
                l += snprintf(b + l, sizeof b - l, " %d:%s%d.%02d", FQ[j], m < 0 ? "-" : "+", abs(m) / 100, abs(m) % 100);
            }
            say("%s%s\n", k ? "AUX" : "MIC", b);
        } else {
            float lv = 0, d2 = 0, ref = 0; int same = 1, at = 0;
            for (int i = 2; i < need; i++){
                float y = g_out[1][i] - 2 * g_out[1][i - 1] + g_out[1][i - 2], x = g_in[1][i] - 2 * g_in[1][i - 1] + g_in[1][i - 2];
                if (y < 0) y = -y;
                if (x < 0) x = -x;
                if (y > d2){ d2 = y; at = i; }
                if (x > ref) ref = x;
            }
            for (int i = need - FS / 5; i < need; i++) if (g_in[1][i] > .2f){ lv = g_out[1][i] / g_in[1][i]; break; }
            for (int i = need - FS / 5; i < need; i++){
                float e = g_out[1][i] - g_in[1][i] * lv; if (e < 0) e = -e;
                if (e > 3e-8f) same = 0;
            }
            say("CLICK max2nd=%d%% of the sine at sample %d, level=%d/1000, last 0.2 s pure gain: %s\n",
                (int)(100 * d2 / ref), at, (int)(1000 * lv), same ? "yes" : "no");
        }
    }
    return 0;
}
__attribute__((constructor)) static void init(void){
    g_sig = calloc(FS, 4);
    for (int k = 0; k < 2; k++){ g_in[k] = calloc(CAP + 2048, 4); g_out[k] = calloc(CAP + 2048, 4); }
    pthread_t t; pthread_create(&t, 0, work, 0);
    (void)g_unused;
}
__attribute__((visibility("default"))) int auxsig_install(void){
    uint32_t *ch = (uint32_t *)(uintptr_t)(*(uint32_t **)0x011099d8u)[0];
    static const update_fn f[2] = { up_mic, up_aux };
    for (int k = 0; k < 2; k++){
        g_slot[k] = *(uint32_t *)(uintptr_t)ch[2 + k] + 8;
        mprotect((void *)(uintptr_t)(g_slot[k] & ~4095u), 4096, PROT_READ | PROT_WRITE | PROT_EXEC);
        g_next[k] = *(update_fn *)(uintptr_t)g_slot[k];
        __sync_synchronize();
        *(volatile update_fn *)(uintptr_t)g_slot[k] = f[k];
        mprotect((void *)(uintptr_t)(g_slot[k] & ~4095u), 4096, PROT_READ | PROT_EXEC);
    }
    return 0;
}
