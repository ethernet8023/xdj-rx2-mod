/* auxbench.c — TEST ONLY: runs rbp's own mixer channels offline (no real time, no player) and
 * checks the aux-eq mod against rbp's EQ tables.  SPDX-License-Identifier: CC-BY-NC-SA-4.0
 *   qemu-arm-static -L <sysroot> -E LD_PRELOAD=<this> <sysroot>/root/pdj/rbp     (see auxbench.sh)
 * It takes the place of rbp's main(): builds the stock MixerEngine, then calls update() of the MIC
 * and AUX channels block by block, as the audio thread does. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <unistd.h>
#include <dlfcn.h>
#include <time.h>
#define FS 44100
#define NF 8
static const int FQ[NF] = { 30, 100, 300, 1000, 3000, 5000, 10000, 16000 };
typedef struct { float l, r; } F2;
typedef void (*update_fn)(char *, int);
static uint32_t *me; static char *mic, *aux;
static volatile int32_t *sw;
static int fails;
#define CALL(ret, a, ...) ((ret (*)(__VA_ARGS__))(uintptr_t)(a))
static void knob(int ch, int band, float v){ CALL(int, 0x57a50, void *, int, int, float)(me, ch, band, v); }
static void ok(int c, const char *t){ printf("%s  %s\n", c ? "PASS" : "FAIL", t); if (!c) fails++; }

/* n frames of `in` (NULL = silence) through both channels in blocks of bs; output kept if keep */
static void go(const F2 *in, int n, int bs, F2 *om, F2 *oa){
    static F2 a[1024], b[1024];
    F2 **rm = CALL(F2 **, 0x6e2fc, int)(2), **ra = CALL(F2 **, 0x6e2fc, int)(3);
    for (int p = 0; p < n; p += bs){
        int k = n - p < bs ? n - p : bs;
        if (in){ memcpy(a, in + p, k * 8); memcpy(b, in + p, k * 8); } else { memset(a, 0, k * 8); memset(b, 0, k * 8); }
        *rm = a; *ra = b;
        (*(update_fn **)mic)[2](mic, k);
        (*(update_fn **)aux)[2](aux, k);
        if (*ra != b){ ok(0, "source pointer restored"); exit(1); }
        if (oa) memcpy(oa + p, *(F2 **)(aux + 32), k * 8);
        if (om) memcpy(om + p, *(F2 **)(mic + 32), k * 8);
    }
}
static double amp(const F2 *x, int f, int right){
    double re = 0, im = 0;
    for (int i = 0; i < FS; i++){ double w = 2 * M_PI * ((long long)f * i % FS) / FS; double v = right ? x[i].r : x[i].l; re += v * cos(w); im += v * sin(w); }
    return sqrt(re * re + im * im);
}
static double tab(uint32_t base, int i, int f){
    const float *c = (const float *)(uintptr_t)(base + 20 * i); double w = 2 * M_PI * f / FS;
    double nr = c[0] + c[1] * cos(w) + c[2] * cos(2 * w), ni = c[1] * sin(w) + c[2] * sin(2 * w);
    double dr = 1 + c[3] * cos(w) + c[4] * cos(2 * w), di = c[3] * sin(w) + c[4] * sin(2 * w);
    return 10 * log10((nr * nr + ni * ni) / (dr * dr + di * di));
}
static F2 *multi, *om, *oa;
/* gains in dB, relative to `ref` */
static void gains(double *gm, double *ga){
    go(multi, FS, 64, om, oa); go(multi, FS, 64, om, oa);
    for (int k = 0; k < NF; k++){
        double i = amp(multi, FQ[k], 0);
        gm[k] = 20 * log10(amp(om, FQ[k], 0) / i); ga[k] = 20 * log10(amp(oa, FQ[k], 0) / i);
    }
}
static double g0m[NF], g0a[NF];
static void check(const char *t, int mh, int ml, int ah, int al){
    double gm[NF], ga[NF], em = 0, ea = 0; char b[300]; int l;
    gains(gm, ga);
    l = snprintf(b, sizeof b, "%s: AUX", t);
    for (int k = 0; k < NF; k++){
        double x = fabs(gm[k] - g0m[k] - tab(0x3ff870, mh, FQ[k]) - tab(0x400c70, ml, FQ[k]));
        double y = fabs(ga[k] - g0a[k] - tab(0x3ff870, ah, FQ[k]) - tab(0x400c70, al, FQ[k]));
        if (!(x <= em)) em = isfinite(x) ? x : 999;      /* NaN counts as an error */
        if (!(y <= ea)) ea = isfinite(y) ? y : 999;
        l += snprintf(b + l, sizeof b - l, " %+.1f", ga[k] - g0a[k]);
    }
    snprintf(b + l, sizeof b - l, " dB; largest error AUX %.3f dB, MIC %.3f dB", ea, em);
    ok(ea < 0.05 && em < 0.05, b);
}
/* largest second difference of a 200 Hz sine's output, relative to a clean sine at the loudest level in it */
static F2 *sine;
static double rough(const F2 *y, int n){
    double d = 0, pk = 0, w = 2 * M_PI * 200 / FS;
    for (int i = 2; i < n; i++){ double s = fabs(y[i].l - 2.0 * y[i-1].l + y[i-2].l); if (s > d) d = s; if (fabs(y[i].l) > pk) pk = fabs(y[i].l); }
    return d / (pk * w * w);
}
static double now(void){ struct timespec t; clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

static int test_main(int argc, char **argv, char **envp){
    (void)argc; (void)argv; (void)envp;
    setvbuf(stdout, 0, _IONBF, 0);
    /* rbp builds the AUX channel only on its own board (juce::SystemStats::board_is_rev) */
    *(int *)0x506674 = CALL(int, 0x3783a0, void)() & 0xf00;
    me = CALL(uint32_t *, 0x55900, void)();
    uint32_t *ch = (uint32_t *)(uintptr_t)me[0];
    for (unsigned i = 0; i < (me[1] - me[0]) / 4; i++) printf("channel %u: vtable %08x id %u eq %08x\n", i, *(uint32_t *)(uintptr_t)ch[i], *(uint32_t *)(uintptr_t)(ch[i] + 20), **(uint32_t **)(uintptr_t)(ch[i] + 0xa8));
    mic = (char *)(uintptr_t)ch[2]; aux = (char *)(uintptr_t)ch[3];
    for (int i = 2; i < 4; i++) CALL(void, 0x7fdc0, void *, int)((void *)(uintptr_t)ch[i], 1024);
    CALL(int, 0x57a14, void *, unsigned long, int)(me, FS, 1024);
    for (int i = 0; i < 2; i++) CALL(int, 0x58ad0, void *, int, int)(me, 2 + i, 1);
    CALL(int, 0x592a4, void *, int)(me, 1);                 /* AUX switch 0 dB */
    CALL(int, 0x575a0, void *, int, float)(me, 3, 1.0f);    /* AUX level full */
    multi = calloc(FS, 8); sine = calloc(FS, 8); om = calloc(FS, 8); oa = calloc(FS, 8);
    for (int i = 0; i < FS; i++){
        for (int k = 0; k < NF; k++){ multi[i].l += .03 * sin(2 * M_PI * ((long long)FQ[k] * i % FS) / FS + k); }
        multi[i].r = multi[i].l; sine[i].l = sine[i].r = .25 * sin(2 * M_PI * 200 * i / FS);
    }
    knob(2, 0, .5f); knob(2, 2, .5f);
    go(0, FS, 64, 0, 0);
    gains(g0m, g0a);
    printf("stock level: MIC %+.2f dB, AUX %+.2f dB at 1 kHz\n", g0m[3], g0a[3]);
    check("stock, knobs in the middle", 128, 128, 128, 128);
    knob(2, 0, 1); knob(2, 2, 0);
    check("stock, HI full LOW zero", 255, 0, 128, 128);
    F2 *ref = calloc(FS, 8); go(0, FS, 64, 0, 0); go(multi, FS, 64, 0, ref);

    char *so = getenv("AUXSO"); void *h = dlopen(so ? so : "/work/mods/aux-eq/aux_eq.so", RTLD_NOW);
    if (!h){ printf("FAIL dlopen %s\n", dlerror()); return 1; }
    int (*inst)(void) = (int (*)(void))dlsym(h, "auxeq_install");
    int rc = inst(); ok(rc == 0, "install");
    { char l[600]; FILE *f = fopen("/dev/shm/rx2mods.log", "r"); while (f && fgets(l, sizeof l, f)) printf("  log: %s", l); if (f) fclose(f); }
    char *reg = 0; { FILE *f = fopen("/proc/self/maps", "r"); char l[300]; while (f && fgets(l, sizeof l, f)) if (strstr(l, "rx2mods.reg")) reg = (char *)strtoul(l, 0, 16); if (f) fclose(f); }
    if (!reg || strcmp(reg + 16, "AUX EQ")){ ok(0, "switch in the registry"); return 1; }
    sw = (volatile int32_t *)(reg + 16 + 28);
    ok(*sw == 0, "switch AUX EQ starts OFF");

    go(0, FS, 64, 0, 0); go(multi, FS, 64, 0, oa);
    ok(!memcmp(oa, ref, FS * 8), "OFF: AUX bit-exact as without the mod");
    check("OFF, HI full LOW zero", 255, 0, 128, 128);
    *sw = 1;
    check("ON, knobs untouched (HI full LOW zero)", 255, 0, 255, 0);
    knob(2, 0, 0); knob(2, 2, 1);
    check("ON, HI zero LOW full, MIC keeps its EQ", 255, 0, 0, 255);
    knob(2, 0, 1); check("ON, both full", 255, 0, 255, 255);
    knob(2, 0, .25f); knob(2, 2, .75f); check("ON, HI 1/4 LOW 3/4", 255, 0, 64, 191);
    knob(2, 0, .5f); knob(2, 2, .5f); check("ON, both in the middle", 255, 0, 128, 128);
    knob(2, 0, .1f); knob(2, 2, .9f);
    *sw = 0;
    check("OFF again: AUX flat, MIC takes the knobs", 26, 230, 128, 128);
    go(0, FS, 64, 0, 0); go(multi, FS, 64, 0, oa);
    ok(!memcmp(oa, ref, FS * 8), "OFF again: AUX bit-exact as without the mod");

    /* clicks: knobs jump / the switch toggles in the middle of a 200 Hz sine; the stock MIC as yardstick */
    { double wa = 0, wm = 0; F2 *y = calloc(FS, 8), *ym = calloc(FS, 8);
      *sw = 0; go(sine, FS, 64, 0, 0);
      for (int r = 0; r < 10; r++){
        for (int k = 0; k < 10; k++){ if (k % 5 == 2) *sw ^= 1; else if (k & 1){ knob(2, 0, (rand() % 256) / 255.f); knob(2, 2, (rand() % 256) / 255.f); }
            go(sine + k * 4410, 4410, 64, ym + k * 4410, y + k * 4410); }
        double a = rough(y, FS), m = rough(ym, FS); if (a > wa) wa = a; if (m > wm) wm = m;
      }
      char b[160]; snprintf(b, sizeof b, "no clicks: roughness AUX %.2f, stock MIC %.2f (1 = clean sine)", wa, wm);
      ok(wa < wm * 1.3 + .2, b); }
    /* random stress with other block sizes */
    { int bad = 0; double pk = 0;
      for (int r = 0; r < 4000; r++){
        int bs = 1 + rand() % 1024; if (rand() % 3 == 0) *sw ^= 1;
        knob(2, rand() & 2, (rand() % 1001) / 1000.f);
        int at = rand() % (FS - 1024); go(multi + at, bs, bs, 0, oa);
        for (int i = 0; i < bs; i++){ if (!(fabs(oa[i].l) < 20) || oa[i].l != oa[i].r) bad++; else if (fabs(oa[i].l) > pk) pk = fabs(oa[i].l); } }
      char b[160]; snprintf(b, sizeof b, "4000 random switches, knobs and block sizes: %d bad samples, peak %.2f", bad, pk);
      ok(!bad, b); }
    /* cost relative to the stock microphone channel */
    { F2 **ra = CALL(F2 **, 0x6e2fc, int)(3), **rm = CALL(F2 **, 0x6e2fc, int)(2); double t[4]; *rm = *ra = multi;
      for (int k = 0; k < 4; k++){ *sw = k == 1; go(multi, FS / 2, 64, 0, 0); *rm = *ra = multi; double s = now();
        for (int i = 0; i < 6000; i++) (*(update_fn **)(k == 3 ? mic : aux))[2](k == 3 ? mic : aux, 64);
        t[k] = (now() - s) / 6000 * 1e6; }
      printf("cost per block (this machine, relative only): AUX OFF %.1f us, ON %.1f us, stock MIC %.1f us\n", t[0], t[1], t[3]); }
    printf("%d failures\n", fails);
    _exit(fails ? 1 : 0);
}
int __libc_start_main(int (*m)(int, char **, char **), int c, char **v, void (*i)(void), void (*f)(void), void (*r)(void), void *s){
    (void)m; unsetenv("LD_PRELOAD");
    int (*real)(void *, int, char **, void (*)(void), void (*)(void), void (*)(void), void *) = dlsym(RTLD_NEXT, "__libc_start_main");
    return real((void *)test_main, c, v, i, f, r, s);
}
