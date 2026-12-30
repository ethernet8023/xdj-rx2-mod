/* crush_dsp.h — the bitcrush itself, apart from rbp so it can be tested on any computer.
 * SPDX-License-Identifier: MPL-2.0    Based on the effect by ethernet8023 (see bitcrush.c).
 *
 * Both sides of COLOR hold samples (a lower sample rate). The right side then goes through a
 * high-pass that opens up with the knob, like CRUSH on Pioneer's mixers. Rounding to fewer bits
 * is not used: it is hardly heard down to 5 bits, and below that quiet music turns into silence.
 * The right side holds 16 samples at most: with longer ones whole notes land below the high-pass. */
#define CRUSH_FADE 256                   /* samples from dry to crushed and back, 6 ms */
#define CRUSH_HP_MAX 900.0f              /* Hz, high-pass with COLOR fully right */
typedef struct {
    float l, r; int left, fade;          /* held sample, samples it still holds, 0..CRUSH_FADE */
    float g, z[4];                       /* high-pass: coefficient (0 = off), memory */
} CrushState;
static CrushState g_st[2];

static float clamp01(float v){ return v > 0 ? (v < 1 ? v : 1) : 0; }     /* NaN -> 0 */

/* `n` stereo samples in place. color, param: the knobs, 0..1. on = 0 fades out. */
static void crush_block(CrushState *s, float *b, int n, int on, float color, float param){
    float d = (clamp01(color) - 0.5f) * 2, a = d < 0 ? -d : d, goal = 0;
    int hold = 1;
    param = clamp01(param);
    if (a >= 0.002f){
        hold = (int)(1.5f + a * (3 + (d < 0 ? 60 : 12) * param));
        if (d > 0) goal = (3.14159265f / 44100) * (20 + (CRUSH_HP_MAX - 20) * a * a);
    }
    s->g += (goal - s->g) * 0.15f;                           /* follows the knob in about 10 ms */
    if (!goal && s->g < 1e-4f){ s->g = 0; s->z[0] = s->z[1] = s->z[2] = s->z[3] = 0; }
    float g = s->g, k = g + 1.41421356f, m = 1 / (1 + g * k);    /* 12 dB per octave, no resonance */
    if (s->left > hold) s->left = hold;                      /* the knob came back while a long one ran */
    for (int i = 0; i < n; i++, b += 2){
        if (s->left <= 0){ s->l = b[0]; s->r = b[1]; s->left = hold; }
        s->left--;
        float l = s->l, r = s->r;
        if (g > 0){
            float *z = s->z, h, v;
            h = (l - k * z[0] - z[1]) * m; v = g * h; l = h; h = v + z[0]; z[0] = h + v; v = g * h; z[1] += 2 * v;
            h = (r - k * z[2] - z[3]) * m; v = g * h; r = h; h = v + z[2]; z[2] = h + v; v = g * h; z[3] += 2 * v;
        }
        if (on){ if (s->fade < CRUSH_FADE) s->fade++; }
        else if (s->fade > 0) s->fade--;
        if (s->fade == CRUSH_FADE){ b[0] = l; b[1] = r; }
        else {
            float w = s->fade * (1.0f / CRUSH_FADE);
            b[0] += w * (l - b[0]); b[1] += w * (r - b[1]);
        }
    }
    if (!s->fade){ s->left = 0; s->g = 0; s->z[0] = s->z[1] = s->z[2] = s->z[3] = 0; }
}
