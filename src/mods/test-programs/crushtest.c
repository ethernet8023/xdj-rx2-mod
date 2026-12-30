/* crushtest.c — checks crush_dsp.h (the bitcrush) on any computer. Run: sh mods/test-programs/crushtest.sh */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "../bitcrush/crush_dsp.h"
static long checks, failed;
#define CHECK(c, ...) do { checks++; if (!(c)){ failed++; if (failed < 20){ printf("FAIL " __VA_ARGS__); puts(""); } } } while (0)
static float rnd(void){ return rand() / (float)RAND_MAX; }
static CrushState S;
static float X[2 * 44100], Y[2 * 44100];
static void run(int n, int on, float c, float p){ for (int i = 0; i + 64 <= n; i += 64) crush_block(&S, Y + 2 * i, 64, on, c, p); }
static void sine(float hz, float amp){ for (int i = 0; i < 44100; i++) X[2*i] = X[2*i+1] = amp * sinf(2 * (float)M_PI * hz * i / 44100); memcpy(Y, X, sizeof X); }
static double level(const float *v){ double e = 0; for (int i = 22050; i < 44000; i++) e += v[2*i] * v[2*i]; return 10 * log10(e / 21950 + 1e-30); }

int main(void){
    /* off, or COLOR in the middle: nothing changes, to the bit */
    for (int i = 0; i < 2 * 44100; i++) X[i] = 3 * (rnd() - 0.5f);
    memcpy(Y, X, sizeof X); memset(&S, 0, sizeof S); run(44100, 0, 1, 1);   CHECK(!memcmp(X, Y, sizeof X), "off is not dry");
    memcpy(Y, X, sizeof X); memset(&S, 0, sizeof S); S.fade = CRUSH_FADE; run(44100, 1, 0.5f, 1); CHECK(!memcmp(X, Y, sizeof X), "middle is not dry");
    /* left: plain sample and hold */
    for (int c = 0; c < 50; c++) for (int p = 0; p <= 10; p++){
        float a = 1 - c * 0.02f; int hold = (int)(1.5f + a * (3 + 60 * p * 0.1f));
        if (fabsf(a * (3 + 6 * p) + 1.5f - rintf(a * (3 + 6 * p) + 1.5f)) < 1e-3f) continue;     /* on the edge between two steps */
        memcpy(Y, X, sizeof X); memset(&S, 0, sizeof S); S.fade = CRUSH_FADE; run(6400, 1, c * 0.01f, p * 0.1f);
        int bad = 0; for (int i = 0; i < 6400; i++) bad += Y[2*i] != X[2*(i / hold * hold)] || Y[2*i+1] != X[2*(i / hold * hold)+1];
        CHECK(!bad, "left c %d p %d: %d", c, p, bad);
    }
    /* right: the high-pass, quiet music stays (this was the fault of rounding to few bits) */
    for (int p = 0; p <= 10; p++) for (int c = 55; c <= 100; c += 5){
        double q[2];
        for (int k = 0; k < 2; k++){ sine(1500, k ? 0.02f : 0.8f); memset(&S, 0, sizeof S); run(44100, 1, c * 0.01f, p * 0.1f); q[k] = level(Y) - level(X); }
        CHECK(q[0] > -6 && q[0] < 3, "right c %d p %d: 1500 Hz %.1f dB", c, p, q[0]);
        CHECK(fabs(q[0] - q[1]) < 0.05, "right c %d p %d: loud %.2f quiet %.2f", c, p, q[0], q[1]);
    }
    sine(60, 0.8f); memset(&S, 0, sizeof S); run(44100, 1, 1, 0); CHECK(level(Y) - level(X) < -36 /* what is left are the images of the crush */, "bass stays: %.1f", level(Y) - level(X));
    /* on, off and fast knob moves: no clicks in a bass note, no bad number ever */
    float top = 0, last = 0;
    sine(50, 0.8f); memset(&S, 0, sizeof S);
    for (int i = 0; i + 64 <= 44100; i += 64){
        float t = i / 44100.0f, c = t < 0.5f ? 0.5f + t : 1 - (t - 0.5f);
        crush_block(&S, Y + 2 * i, 64, t > 0.05f && t < 0.9f, c, 0);
        for (int j = 0; j < 64; j++){ float v = Y[2*(i+j)]; if (fabsf(v - last) > top) top = fabsf(v - last); last = v; }
    }
    CHECK(top < 0.05f, "click of %.3f", top);
    memset(&S, 0, sizeof S);
    for (int k = 0; k < 200000; k++){
        float b[128], big = 0; int n = 1 + rand() % 64;
        for (int i = 0; i < 2 * n; i++) b[i] = 4 * (rnd() - 0.5f);
        crush_block(&S, b, n, rand() % 8 > 0, k % 97 ? 1.4f * rnd() - 0.2f : NAN, k % 89 ? 1.4f * rnd() - 0.2f : NAN);
        for (int i = 0; i < 2 * n; i++){ if (!isfinite(b[i])) big = 1e9f; if (fabsf(b[i]) > big) big = fabsf(b[i]); }
        CHECK(big < 12, "random block %d: %g", k, big);
    }
    printf("%ld checks, %ld failed\n", checks, failed);
    return failed != 0;
}
