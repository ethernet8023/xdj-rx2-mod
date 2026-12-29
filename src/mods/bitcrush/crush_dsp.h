/* crush_dsp.h — the bitcrush itself, apart from rbp so it can be tested on any computer.
 * SPDX-License-Identifier: MPL-2.0    Effect by ethernet8023 (see bitcrush.c). */
#define CRUSH_FADE 256                   /* samples from dry to crushed and back, 6 ms */
typedef struct { float l, r; int left, fade; } CrushState;   /* held sample, samples it still holds, 0..CRUSH_FADE */
static CrushState g_st[2];

static float crush_round(float v, float steps){
    v *= steps;
    return (float)(int)(v >= 0 ? v + 0.5f : v - 0.5f) / steps;
}
static float clamp01(float v){ return v > 0 ? (v < 1 ? v : 1) : 0; }     /* NaN -> 0 */

/* `n` stereo samples in place. color, param: the knobs, 0..1. on = 0 fades out. */
static void crush_block(CrushState *s, float *b, int n, int on, float color, float param){
    float d = (clamp01(color) - 0.5f) * 2, a = d < 0 ? -d : d;
    param = clamp01(param);
    int hold = 1, bits = 0;                                  /* 0 = all of them */
    if (a >= 0.002f){
        if (d < 0) hold = (int)(1.5f + a * (3 + 60 * param));
        else if ((bits = 16 - (int)(a * (4 + 10 * param) + 0.5f)) < 2) bits = 2;
    }
    float steps = (float)((1 << bits) - 1);
    if (s->left > hold) s->left = hold;                      /* the knob came back while a long one ran */
    for (int i = 0; i < n; i++, b += 2){
        if (s->left <= 0){
            s->l = bits ? crush_round(b[0], steps) : b[0];
            s->r = bits ? crush_round(b[1], steps) : b[1];
            s->left = hold;
        }
        s->left--;
        if (on){ if (s->fade < CRUSH_FADE) s->fade++; }
        else if (s->fade > 0) s->fade--;
        if (s->fade == CRUSH_FADE){ b[0] = s->l; b[1] = s->r; }
        else {
            float w = s->fade * (1.0f / CRUSH_FADE);
            b[0] += w * (s->l - b[0]); b[1] += w * (s->r - b[1]);
        }
    }
    if (!s->fade) s->left = 0;
}
