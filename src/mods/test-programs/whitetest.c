/* whitetest.c — checks the colours of white-mode/white_mode.c: every one of the 65536 RGB565 values against
 * the same formula in plain C, and the cut-outs of put_row pixel by pixel.
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0 */
#define constructor unused                 /* do not start the mod itself here */
#include "../white-mode/white_mode.c"
static int soft_c(int v){ int m = v < 128 ? v : 255 - v; v -= (m >> 2) + (m >> 3); return v - (v >> 4) + 6; }
static uint16_t light_c(uint16_t p){
    int r = p >> 11, g = p >> 5 & 63, b = p & 31;
    r = r << 3 | r >> 2; g = g << 2 | g >> 4; b = b << 3 | b >> 2;
    int mx = r > g ? r : g, mn = r < g ? r : g;
    if (b > mx) mx = b;
    if (b < mn) mn = b;
    int a = 255 - mx - mn;
    return (uint16_t)(soft_c(r + a) >> 3 << 11 | soft_c(g + a) >> 2 << 5 | soft_c(b + a) >> 3);
}
static uint16_t src[FB_W + 8], scr[FB_W * FB_H];
int main(void){
    int bad = 0, n = 0;
    for (int p = 0; p < 65536; p += 8){
        uint16_t in[8], out[8];
        for (int i = 0; i < 8; i++) in[i] = (uint16_t)(p + i);
        vst1q_u16(out, light8(vld1q_u16(in)));
        for (int i = 0; i < 8; i++, n++) if (out[i] != light_c(in[i]) && bad++ < 5)
            printf("FAIL colour %04x: %04x, should be %04x\n", in[i], out[i], light_c(in[i]));
    }
    g_fb = scr;
    srand(1);
    for (int t = 0; t < 4000; t++){
        Rect k[4]; int nk = rand() % 5, y = rand() % FB_H, x0 = rand() % FB_W, x1 = x0 + 1 + rand() % (FB_W - x0);
        for (int i = 0; i < nk; i++){ int a = rand() % FB_W, b = rand() % FB_H; k[i] = (Rect){ a, b, a + 1 + rand() % 200, b + 1 + rand() % 300 }; }
        for (int x = 0; x < FB_W; x++){ src[x] = (uint16_t)rand(); scr[y * FB_W + x] = 0x1234; }
        put_row(y, x0, x1, src, k, nk);
        for (int x = 0; x < FB_W; x++, n++){
            int keep = 0;
            for (int i = 0; i < nk; i++) keep |= x >= k[i].x0 && x < k[i].x1 && y >= k[i].y0 && y < k[i].y1;
            uint16_t want = x < x0 || x >= x1 ? 0x1234 : keep ? src[x] : light_c(src[x]);
            if (scr[y * FB_W + x] != want && bad++ < 9) printf("FAIL row %d x %d: %04x, should be %04x\n", y, x, scr[y * FB_W + x], want);
        }
    }
    printf("%d checks, %d failed\n", n, bad);
    return bad != 0;
}
