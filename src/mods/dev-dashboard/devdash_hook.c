/* devdash_hook.c — DEV MODE dashboard on the XDJ-RX2's own screen (rbp v1.43, RAM only).
 *
 * SPDX-License-Identifier: MPL-2.0
 *
 * The UTILITY switch "DEV DASHBOARD" starts OFF: then the rekordbox key works as stock and the
 * mod does nothing (no statistics, no drawing). With the switch ON, the rekordbox key (top left
 * of the screen) opens a panel over the browser area that shows
 *   - load of both CPU cores and of the player (rbp), screen updates per second
 *   - memory in use, rbp's own memory
 *   - CPU chip temperature (i.MX6 anatop sensor, /sys/devices/virtual/thermal/thermal_zone0)
 *   - for every mod: is it really in rbp (its detours / code words checked in memory) and is
 *     its UTILITY switch ON
 * Press rekordbox again to close it. Switching OFF closes it and gives the key back.
 *
 * Detours (8-byte LDR-PC trampolines, prologues PIC-safe):
 *   0x000fd9b4  UiKey_rekordbox(ev)   key handler from the browse key table (0x1e6ad28, 16-byte
 *               entries {state, ?, event, handler}); BrowseKeyProcessing calls it while the
 *               entry's event word is set (UiKey_KeyPush: 2 = pressed), the handler clears it
 *   0x0016cb28  DS_HW_UpdateScreen(layer)  the draw task: blits the changed areas into a DirectFB
 *               back buffer, then Flip()s it to the screen. Before it, the panel is written into
 *               that back buffer, so the flip shows it (see find_back_buffer)
 *   0x0016b14c  DS_HW_Core_Surface_Blit(dst, src, rect{x0,y0,x1,y1}, dx, dy, flags)  the copy
 *               itself; while the panel is open, copies made by DS_HW_UpdateScreen are split
 *               into up to four parts around the panel, so rbp never paints over it. Other
 *               callers (DS_HW_CreateWindow) pass through.
 * The frame buffer is /dev/fb0: 800x480, RGB565, one buffer. The panel is rendered into its own
 * buffer (mapped only while open) once a second, with new statistics, and copied into the back
 * buffer before every update. Closed or switched OFF: no statistics, no drawing. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/stat.h>

#define ADDR_KEY_REKORDBOX  0x000fd9b4u
#define ADDR_HW_UPDATE      0x0016cb28u
#define ADDR_SURF_BLIT      0x0016b14cu

/* ======================= runtime log ======================= */
static int g_rtfd = -2;
static void rtlogf(const char *fmt, ...){
    char b[256]; va_list ap; va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b - 1, fmt, ap); va_end(ap);
    if (n < 0) return; if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n] = '\n';
    if (g_rtfd == -2) g_rtfd = open("/dev/shm/devdash-rt.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (g_rtfd >= 0 && lseek(g_rtfd, 0, SEEK_END) > 65536) (void)ftruncate(g_rtfd, 0);   /* RAM log stays small */
    if (g_rtfd >= 0) (void)write(g_rtfd, b, n + 1);
}
static void rawlog(const char *s){ (void)write(2, s, strlen(s)); }

/* ======================= ARM detour engine ======================= */
#define ARM_LDR_PC_M4 0xE51FF004u          /* LDR PC,[PC,#-4] ; .word target */
static long g_pagesize;
static void *prepare_tramp(uint32_t target){
    if (!g_pagesize) g_pagesize = sysconf(_SC_PAGESIZE);
    uint32_t *tr = mmap(NULL, 16, PROT_READ|PROT_WRITE|PROT_EXEC, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    if (tr == MAP_FAILED) return 0;
    memcpy(tr, (void*)(uintptr_t)target, 8);
    tr[2] = ARM_LDR_PC_M4;
    tr[3] = target + 8;
    __builtin___clear_cache((char*)tr, (char*)tr + 16);
    return tr;
}
static int commit_detour(uint32_t target, void *hook){
    if (!g_pagesize) g_pagesize = sysconf(_SC_PAGESIZE);
    uintptr_t pg = (uintptr_t)target & ~((uintptr_t)g_pagesize - 1);
    if (mprotect((void*)pg, g_pagesize * 2, PROT_READ|PROT_WRITE|PROT_EXEC) != 0) return -1;
    volatile uint32_t *t = (volatile uint32_t*)(uintptr_t)target;
    t[1] = (uint32_t)(uintptr_t)hook;
    t[0] = ARM_LDR_PC_M4;
    __builtin___clear_cache((char*)(uintptr_t)target, (char*)(uintptr_t)target + 8);
    mprotect((void*)pg, g_pagesize * 2, PROT_READ|PROT_EXEC);
    return 0;
}

/* ======================= UTILITY switch ======================= */
#include "../shared-code/rx2modmenu.c"
static volatile int32_t *g_on = &g_rx2mm_always_on;

/* ======================= 5x7 font (uppercase, digits, a few signs) ======================= */
typedef struct { char c; const char *r[7]; } Glyph;
static const Glyph FONT[] = {
 {'A',{".###.","#...#","#...#","#####","#...#","#...#","#...#"}},
 {'B',{"####.","#...#","#...#","####.","#...#","#...#","####."}},
 {'C',{".###.","#...#","#....","#....","#....","#...#",".###."}},
 {'D',{"####.","#...#","#...#","#...#","#...#","#...#","####."}},
 {'E',{"#####","#....","#....","####.","#....","#....","#####"}},
 {'F',{"#####","#....","#....","####.","#....","#....","#...."}},
 {'G',{".###.","#...#","#....","#.###","#...#","#...#",".####"}},
 {'H',{"#...#","#...#","#...#","#####","#...#","#...#","#...#"}},
 {'I',{".###.","..#..","..#..","..#..","..#..","..#..",".###."}},
 {'J',{"..###","...#.","...#.","...#.","...#.","#..#.",".##.."}},
 {'K',{"#...#","#..#.","#.#..","##...","#.#..","#..#.","#...#"}},
 {'L',{"#....","#....","#....","#....","#....","#....","#####"}},
 {'M',{"#...#","##.##","#.#.#","#.#.#","#...#","#...#","#...#"}},
 {'N',{"#...#","#...#","##..#","#.#.#","#..##","#...#","#...#"}},
 {'O',{".###.","#...#","#...#","#...#","#...#","#...#",".###."}},
 {'P',{"####.","#...#","#...#","####.","#....","#....","#...."}},
 {'Q',{".###.","#...#","#...#","#...#","#.#.#","#..#.",".##.#"}},
 {'R',{"####.","#...#","#...#","####.","#.#..","#..#.","#...#"}},
 {'S',{".####","#....","#....",".###.","....#","....#","####."}},
 {'T',{"#####","..#..","..#..","..#..","..#..","..#..","..#.."}},
 {'U',{"#...#","#...#","#...#","#...#","#...#","#...#",".###."}},
 {'V',{"#...#","#...#","#...#","#...#","#...#",".#.#.","..#.."}},
 {'W',{"#...#","#...#","#...#","#.#.#","#.#.#","#.#.#",".#.#."}},
 {'X',{"#...#","#...#",".#.#.","..#..",".#.#.","#...#","#...#"}},
 {'Y',{"#...#","#...#",".#.#.","..#..","..#..","..#..","..#.."}},
 {'Z',{"#####","....#","...#.","..#..",".#...","#....","#####"}},
 {'0',{".###.","#...#","#..##","#.#.#","##..#","#...#",".###."}},
 {'1',{"..#..",".##..","..#..","..#..","..#..","..#..",".###."}},
 {'2',{".###.","#...#","....#","...#.","..#..",".#...","#####"}},
 {'3',{"#####","...#.","..#..","...#.","....#","#...#",".###."}},
 {'4',{"...#.","..##.",".#.#.","#..#.","#####","...#.","...#."}},
 {'5',{"#####","#....","####.","....#","....#","#...#",".###."}},
 {'6',{"..##.",".#...","#....","####.","#...#","#...#",".###."}},
 {'7',{"#####","....#","...#.","..#..",".#...",".#...",".#..."}},
 {'8',{".###.","#...#","#...#",".###.","#...#","#...#",".###."}},
 {'9',{".###.","#...#","#...#",".####","....#","...#.",".##.."}},
 {'.',{".....",".....",".....",".....",".....",".##..",".##.."}},
 {',',{".....",".....",".....",".....",".##..","..#..",".#..."}},
 {':',{".....",".##..",".##..",".....",".##..",".##..","....."}},
 {'%',{"##...","##..#","...#.","..#..",".#...","#..##","...##"}},
 {'/',{".....","....#","...#.","..#..",".#...","#....","....."}},
 {'-',{".....",".....",".....","#####",".....",".....","....."}},
 {'+',{".....","..#..","..#..","#####","..#..","..#..","....."}},
 {'=',{".....",".....","#####",".....","#####",".....","....."}},
 {'(',{"...#.","..#..",".#...",".#...",".#...","..#..","...#."}},
 {')',{".#...","..#..","...#.","...#.","...#.","..#..",".#..."}},
 {'[',{".###.",".#...",".#...",".#...",".#...",".#...",".###."}},
 {']',{".###.","...#.","...#.","...#.","...#.","...#.",".###."}},
 {'>',{".#...","..#..","...#.","....#","...#.","..#..",".#..."}},
 {'!',{"..#..","..#..","..#..","..#..","..#..",".....","..#.."}},
 {'?',{".###.","#...#","....#","...#.","..#..",".....","..#.."}},
 {'*',{".##..","#..#.","#..#.",".##..",".....",".....","....."}},   /* degree sign */
};
static uint8_t g_font[128][7];             /* row bitmaps, bit 4 = leftmost column */
static void font_init(void){
    for (unsigned g = 0; g < sizeof FONT / sizeof FONT[0]; g++)
        for (int y = 0; y < 7; y++){
            uint8_t b = 0;
            for (int x = 0; x < 5; x++) if (FONT[g].r[y][x] == '#') b |= 0x10 >> x;
            g_font[(unsigned char)FONT[g].c][y] = b;
        }
}

/* ======================= drawing (into the panel's own buffer) ======================= */
#define FB_W 800
#define FB_H 480
static volatile uint16_t *g_fb = 0;
/* The panel sits over the browser list, above the deck area (y >= 310). */
#define PX 110
#define PY 6
#define PW 580
#define PH 302
static uint16_t *g_pan = 0;       /* PW x PH, RGB565; mapped only while the panel is open */
#define RGB(r,g,b) (uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3))
/* the player's own colours: black list, dark-blue title bars, white/grey text */
#define C_BG     RGB(14, 14, 16)
#define C_HEAD   RGB(22, 46, 104)
#define C_LINE   RGB(60, 60, 66)
#define C_TXT    RGB(235, 235, 235)
#define C_DIM    RGB(150, 150, 156)
#define C_BAR    RGB(120, 150, 200)
#define C_BARBG  RGB(38, 38, 44)
#define C_WARN   RGB(240, 160, 40)
#define C_BAD    RGB(230, 50, 50)
#define C_OK     RGB(90, 190, 110)

static void fill(int x, int y, int w, int h, uint16_t c){       /* panel coordinates */
    if (x < 0) { w += x; x = 0; } if (y < 0) { h += y; y = 0; }
    if (x + w > PW) w = PW - x; if (y + h > PH) h = PH - y;
    for (int j = 0; j < h; j++){
        uint16_t *p = g_pan + (y + j) * PW + x;
        for (int i = 0; i < w; i++) p[i] = c;
    }
}
static int text_w(const char *t, int s){ return (int)strlen(t) * 6 * s - s; }
static int text(int x, int y, int s, uint16_t c, const char *t){   /* -> x after the text */
    for (; *t; t++){
        unsigned ch = (unsigned char)*t;
        if (ch >= 'a' && ch <= 'z') ch -= 32;
        if (ch < 128 && ch != ' ')
            for (int r = 0; r < 7; r++){
                uint8_t b = g_font[ch][r];
                for (int col = 0; col < 5; col++) if (b & (0x10 >> col)) fill(x + col * s, y + r * s, s, s, c);
            }
        x += 6 * s;
    }
    return x;
}
/* the same font at 1.5 times its size (8 x 11 pixels, 9 per letter): a pixel that a dot covers only in part is
 * mixed with the background */
static int text_small_w(const char *t){ return (int)strlen(t) * 9 - 1; }
static void text_small(int x, int y, uint16_t c, const char *t){
    uint16_t mix[5];
    for (int k = 0; k < 5; k++){
        int r = ((c >> 11) * k + (C_BG >> 11) * (4 - k)) / 4, g = ((c >> 5 & 63) * k + (C_BG >> 5 & 63) * (4 - k)) / 4;
        mix[k] = (uint16_t)(r << 11 | g << 5 | ((c & 31) * k + (C_BG & 31) * (4 - k)) / 4);
    }
    for (; *t; t++, x += 9){
        unsigned ch = (unsigned char)*t;
        if (ch >= 'a' && ch <= 'z') ch -= 32;
        if (ch >= 128 || ch == ' ' || x < 0 || y < 0 || x + 8 > PW || y + 11 > PH) continue;
        for (int j = 0; j < 11; j++)
            for (int i = 0; i < 8; i++){
                int k = 0;                                  /* quarters of the pixel inside a dot */
                for (int q = 0; q < 4; q++){
                    int row = (2 * j + (q >> 1)) / 3, col = (2 * i + (q & 1)) / 3;
                    if (row < 7 && col < 5 && g_font[ch][row] & (0x10 >> col)) k++;
                }
                if (k) g_pan[(y + j) * PW + x + i] = mix[k];
            }
    }
}
static uint16_t level(int pct, int warn, int bad, uint16_t normal){ return pct >= bad ? C_BAD : pct >= warn ? C_WARN : normal; }
static void bar(int x, int y, int w, int h, int pct, uint16_t c){
    if (pct < 0) pct = 0; if (pct > 100) pct = 100;
    fill(x, y, w, h, C_BARBG);
    fill(x, y, w * pct / 100, h, c);
}
/* copy the part of the panel inside the screen rectangle [x0,x1) x [y0,y1) to the frame buffer */
static void show_rect(int x0, int y0, int x1, int y1){
    if (x0 < PX) x0 = PX; if (y0 < PY) y0 = PY;
    if (x1 > PX + PW) x1 = PX + PW; if (y1 > PY + PH) y1 = PY + PH;
    if (x0 >= x1 || y0 >= y1) return;
    for (int y = y0; y < y1; y++)
        memcpy((void *)(g_fb + y * FB_W + x0), g_pan + (y - PY) * PW + (x0 - PX), (size_t)(x1 - x0) * 2);
}

/* ======================= statistics (once a second, while open) ======================= */
typedef struct {
    int core[2];          /* % busy per core */
    int rbp;              /* % of one core used by rbp (0..200) */
    int ups;              /* screen updates per second */
    int mem_used_mb, mem_total_mb, mem_pct, rbp_mb;
    int temp_c;           /* -1 = no sensor */
    long uptime_s;
} Stats;
static Stats g_st;
static unsigned long long g_prev_core[2][2];   /* busy, total */
static unsigned long g_prev_rbp; static double g_prev_t;
static volatile unsigned g_updates;

static int readf(const char *path, char *buf, int n){
    int fd = open(path, O_RDONLY); if (fd < 0) return -1;
    int r = read(fd, buf, n - 1); close(fd);
    if (r < 0) return -1; buf[r] = 0; return r;
}
static double now_s(void){ struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }

static int stats_update(void){           /* 1 = rates over a full interval, 0 = first call after open */
    char b[2048];
    double t = now_s(), dt = g_prev_t ? t - g_prev_t : 0;
    if (readf("/proc/stat", b, sizeof b) > 0){
        for (int c = 0; c < 2; c++){
            char key[8]; snprintf(key, sizeof key, "cpu%d ", c);
            char *p = strstr(b, key); if (!p) continue;
            unsigned long long v[8] = {0}; p += strlen(key);
            for (int i = 0; i < 8; i++) v[i] = strtoull(p, &p, 10);
            unsigned long long tot = 0; for (int i = 0; i < 8; i++) tot += v[i];
            unsigned long long busy = tot - v[3] - v[4];
            unsigned long long dtot = tot - g_prev_core[c][1], dbusy = busy - g_prev_core[c][0];
            if (g_prev_core[c][1] && dtot) g_st.core[c] = (int)(100 * dbusy / dtot);
            g_prev_core[c][0] = busy; g_prev_core[c][1] = tot;
        }
    }
    if (readf("/proc/self/stat", b, sizeof b) > 0){
        char *p = strrchr(b, ')');
        if (p){ p += 2; for (int i = 0; i < 11; i++) { p = strchr(p, ' '); if (!p) break; p++; }
            if (p){ unsigned long ut = strtoul(p, &p, 10), stt = strtoul(p, &p, 10);
                if (dt > 0 && g_prev_rbp) g_st.rbp = (int)((ut + stt - g_prev_rbp) / (100.0 * dt) * 100);
                g_prev_rbp = ut + stt; } }
    }
    g_st.ups = dt > 0 ? (int)(g_updates / dt + 0.5) : 0;
    g_updates = 0;                         /* also on open: what ran while closed does not count */
    g_prev_t = t;
    if (readf("/proc/meminfo", b, sizeof b) > 0){
        long tot = 0, fr = 0, bu = 0, ca = 0; char *p;
        if ((p = strstr(b, "MemTotal:"))) tot = strtol(p + 9, 0, 10);
        if ((p = strstr(b, "MemFree:")))  fr  = strtol(p + 8, 0, 10);
        if ((p = strstr(b, "Buffers:")))  bu  = strtol(p + 8, 0, 10);
        if ((p = strstr(b, "\nCached:"))) ca  = strtol(p + 8, 0, 10);
        long used = tot - fr - bu - ca;
        g_st.mem_total_mb = (int)(tot / 1024); g_st.mem_used_mb = (int)(used / 1024);
        g_st.mem_pct = tot ? (int)(100 * used / tot) : 0;
    }
    if (readf("/proc/self/status", b, sizeof b) > 0){
        char *p = strstr(b, "VmRSS:"); if (p) g_st.rbp_mb = (int)(strtol(p + 6, 0, 10) / 1024);
    }
    g_st.temp_c = -1;
    if (readf("/sys/devices/virtual/thermal/thermal_zone0/temp", b, 32) > 0){
        long v = strtol(b, 0, 10); g_st.temp_c = (int)(v > 1000 ? v / 1000 : v);
    }
    if (readf("/proc/uptime", b, 64) > 0) g_st.uptime_s = strtol(b, 0, 10);
    return dt > 0;
}

/* ======================= mod check (what is really in rbp) ======================= */
/* a function starts with our jump, or a vtable word (rbp's .rodata) points out of rbp into a hook */
static int is_detour(uint32_t a){
    uint32_t w = *(volatile uint32_t *)(uintptr_t)a;
    return a >= 0x003d4328u ? w > 0x04000000u : w == ARM_LDR_PC_M4;
}
typedef struct { const char *name; uint32_t addr[9]; int n; int sw; } ModCheck;   /* sw: has a UTILITY switch */
static const ModCheck MODS[] = {           /* in the order of the UTILITY list */
    { "FLAC PLAYBACK",    { 0x0023890c, 0x00044098, 0x001dd0ec, 0x00039c28, 0x000398f0, 0x00039fd8, 0x0003a054 }, 7, 0 },
    { "BEAT FX BASS DRY", { 0x00072cc4 }, 1, 1 },
    { "DEV DASHBOARD",    { ADDR_KEY_REKORDBOX, ADDR_HW_UPDATE, ADDR_SURF_BLIT }, 3, 1 },
    { "TEMPO BPM SNAP",   { 0x0005f638 }, 1, 1 },
    { "KEY SHIFT",        { 0x0029d150, 0x0029d3b0, 0x0004848c, 0x00234850 }, 4, 1 },
    { "ARTIST IN TITLE",  { 0x001c9b34, 0x002292c8 }, 2, 1 },
    { "MASTER REC",       { 0x002e9a90, 0x0005d8e0, 0x0005d824, 0x0005d720, 0x00051564, 0x002bb4d0, 0x002bb6a4 }, 7, 1 },
    { "GATE CUE",         { 0x0029d830, 0x0029c3d0, 0x0029c544 }, 3, 1 },
    { "BEAT JUMP",        { 0x0004ba68, 0x0004b988, 0x000e7f30 }, 3, 1 },
    { "AUX EQ",           { 0x003f54d8, 0x004020a4 }, 2, 1 },
    { "BITCRUSH",         { 0x0032028c, 0x0031cdb0, 0x0031c8e4, 0x00269388, 0x0026668c, 0x0007ed50 }, 6, 1 },
    { "UI FPS BOOST",     { 0 }, 0, 1 },
    { "3BAND WAVEFORM",   { 0x0014e504, 0x000c6164, 0x00221864, 0x00106a5c, 0x0020c49c, 0x0023edd4, 0x0014eaa8, 0x0024cdb0, 0x00270810 }, 9, 0 },
};
#define NMODS (sizeof MODS / sizeof MODS[0])
#define ROWS  ((NMODS + 1) / 2)            /* two columns */
/* what the mod's UTILITY row shows: OFF/ON, or the chosen option (kept as UTF-16 in rbp) */
static const char *state_text(const Rx2ModSlot *sl, char *o, int n){
    int i = (int)(sl - g_reg->s), v = sl->enabled;
    if (!g_reg->opts[i] || v < 0 || v >= g_reg->nopts[i]) return v ? "ON" : "OFF";
    const uint16_t *t = ((const uint16_t *const *)(uintptr_t)g_reg->opts[i])[v];
    int k = 0;
    for (; k < n - 1 && t[k]; k++) o[k] = t[k] < 128 ? (char)t[k] : '?';
    o[k] = 0;
    return o;
}
static Rx2ModSlot *slot_by_name(const char *nm){
    if (!g_reg || !nm) return 0;
    for (uint32_t i = 0; i < g_reg->n && i < RX2MM_SLOTS; i++)
        if (!strncmp(g_reg->s[i].name, nm, sizeof g_reg->s[i].name)) return &g_reg->s[i];
    return 0;
}

/* ======================= load log ======================= */
/* While the panel is open, one line per 10 s goes to the log (autoexec.sh copies it to the stick on the
 * next insert): what each UI FPS BOOST step really draws and costs. A change of the step starts anew. */
static void load_log(void){
    static int n = -1, step, ups, c0, c0max, c1, rbp;
    const Rx2ModSlot *sl = slot_by_name("UI FPS BOOST");
    int v = sl ? sl->enabled : 0;
    if (n < 0 || v != step){ n = -1; step = v; ups = c0 = c0max = c1 = rbp = 0; }   /* skip the second of the change */
    if (n >= 0){
        ups += g_st.ups; c0 += g_st.core[0]; c1 += g_st.core[1]; rbp += g_st.rbp;
        if (g_st.core[0] > c0max) c0max = g_st.core[0];
    }
    if (++n < 10) return;
    char o[16];
    rtlogf("load: UI FPS BOOST %s: %d updates/s, CPU 1 %d%% (peak %d%%), CPU 2 %d%%, player %d%% of 200%%, %d C",
           sl ? state_text(sl, o, sizeof o) : "?", (ups + 5) / 10, c0 / 10, c0max, c1 / 10, rbp / 10, g_st.temp_c);
    n = ups = c0 = c0max = c1 = rbp = 0;
}

/* ======================= the panel ======================= */
static void fmt_line(char *o, int n, const char *fmt, ...){ va_list ap; va_start(ap, fmt); vsnprintf(o, n, fmt, ap); va_end(ap); }

static void render_panel(void){            /* into g_pan; once a second */
    char s[80];
    const int L = 14, BX = 160, BW = 300, VX = PW - 14;   /* label x, bar x/width, value right edge */
    fill(0, 0, PW, PH, C_BG);
    fill(0, 0, PW, 30, C_HEAD);                           /* title bar like the browser's */
    text(L, 8, 2, C_TXT, "DEV MODE");
    long u = g_st.uptime_s;
    fmt_line(s, sizeof s, "UPTIME %ld:%02ld:%02ld", u / 3600, (u / 60) % 60, u % 60);
    text(VX - text_w(s, 2), 8, 2, C_DIM, s);
    int y = 42;
    for (int c = 0; c < 2; c++){
        fmt_line(s, sizeof s, "CPU %d", c + 1); text(L, y, 2, C_TXT, s);
        bar(BX, y + 1, BW, 12, g_st.core[c], level(g_st.core[c], 70, 90, C_BAR));
        fmt_line(s, sizeof s, "%d%%", g_st.core[c]); text(VX - text_w(s, 2), y, 2, C_TXT, s);
        y += 22;
    }
    fmt_line(s, sizeof s, "PLAYER %d%% OF 200%%   SCREEN UPDATES/S %d", g_st.rbp, g_st.ups);
    text(L, y, 2, C_DIM, s);
    y += 26;
    text(L, y, 2, C_TXT, "RAM");
    bar(BX, y + 1, BW, 12, g_st.mem_pct, level(g_st.mem_pct, 85, 95, C_BAR));
    fmt_line(s, sizeof s, "%d%%", g_st.mem_pct); text(VX - text_w(s, 2), y, 2, C_TXT, s);
    y += 22;
    fmt_line(s, sizeof s, "%d OF %d MB   PLAYER %d MB", g_st.mem_used_mb, g_st.mem_total_mb, g_st.rbp_mb);
    text(L, y, 2, C_DIM, s);
    y += 26;
    text(L, y, 2, C_TXT, "TEMPERATURE");
    if (g_st.temp_c >= 0){
        fmt_line(s, sizeof s, "%d *C", g_st.temp_c);
        text(VX - text_w(s, 2), y, 2, level(g_st.temp_c, 75, 85, C_TXT), s);
    } else text(VX - text_w("NO SENSOR", 2), y, 2, C_DIM, "NO SENSOR");
    y += 22;
    fill(L, y, PW - 2 * L, 1, C_LINE);
    y += 8;
    const int CW = (PW - 2 * L - 24) / 2;                /* column width */
    for (unsigned m = 0; m < NMODS; m++){
        const ModCheck *mc = &MODS[m];
        const Rx2ModSlot *sl = mc->sw ? slot_by_name(mc->name) : 0;
        int in = !mc->sw || sl != 0, x = L + (int)(m / ROWS) * (CW + 24), yy = y + (int)(m % ROWS) * 15;
        for (int k = 0; k < mc->n; k++) if (!is_detour(mc->addr[k])) in = 0;
        fill(x, yy + 3, 5, 5, in ? C_OK : C_BAD);       /* small status dot: is it in rbp? */
        text_small(x + 12, yy, C_TXT, mc->name);
        const char *st = !in ? "FAIL" : !mc->sw ? "ON" : state_text(sl, s, sizeof s);
        text_small(x + CW - text_small_w(st), yy, !in ? C_BAD : !strcmp(st, "OFF") ? C_DIM : C_OK, st);
    }
}

/* ======================= hooks ======================= */
typedef int (*key_fn)(void *ev);
typedef int (*upd_fn)(int layer);
typedef int (*blit_fn)(void *dst, void *src, int32_t *rect, int dx, int dy, int flags);
static key_fn  real_key = 0;
static upd_fn  real_upd = 0;
static blit_fn real_blit = 0;
static int g_clip;                       /* set by hook_upd (draw thread) while the panel is open */
static volatile int g_show = 0;
static double g_restore_until;          /* repaint the screen until then (after closing) */
static double g_last_stats;

static int hook_key(void *ev){
    if (!*g_on) return real_key(ev);               /* switch OFF: the stock rekordbox key */
    volatile uint32_t *e = ev;
    uint32_t what = e[2];
    e[2] = 0;                                      /* event consumed (as KeyOffNotEffect does) */
    if (what != 2) return 0;                       /* only a new press toggles */
    g_show = !g_show;
    if (g_show){ g_prev_t = 0; memset(g_prev_core, 0, sizeof g_prev_core); g_prev_rbp = 0; stats_update(); }
    else g_restore_until = now_s() + 0.4;            /* repaint what the panel covered */
    rtlogf("dashboard %s", g_show ? "open" : "closed");
    return 0;
}
/* DS_HW_UpdateScreen(layer) copies the dirty rectangle of the layer's off-screen surface into the
 * frame buffer; the layer records are 164 bytes at 0x171bb28, dirty rect = ints x0,y0,x1,y1 at
 * +0x34 (empty when x0 >= x1). Marking the whole screen dirty makes rbp repaint what the panel
 * covered. */
#define LAYER_TAB   0x0171bb28u
#define LAYER_SIZE  164
static void mark_all_dirty(int layer){
    if (layer < 0 || layer > 7) return;
    uintptr_t L = LAYER_TAB + LAYER_SIZE * layer;
    volatile int32_t *r = (volatile int32_t *)(L + 0x34);
    r[0] = 0; r[1] = 0; r[2] = FB_W; r[3] = FB_H;
    /* its windows (list at +0x70, next at +0x84; visible when +4 has bit 3): update rect at +0x40,
     * window-local; DirectFB clips a source rect to the window's surface */
    int guard = 0;
    for (volatile uint32_t *w = *(uint32_t * volatile *)(L + 0x70); w && guard < 64; w = (volatile uint32_t *)(uintptr_t)w[0x84 / 4], guard++){
        if (!(w[1] & 8)) continue;
        w[0x40 / 4] = 0; w[0x44 / 4] = 0; w[0x48 / 4] = FB_W; w[0x4c / 4] = FB_H;
    }
}
/* A screen copy of the source rect to (dx,dy), minus the panel: up to four copies around it. */
static int hook_blit(void *dst, void *src, int32_t *rect, int dx, int dy, int flags){
    if (!g_clip || !rect) return real_blit(dst, src, rect, dx, dy, flags);
    int w = rect[2] - rect[0], h = rect[3] - rect[1];
    int x0 = dx, y0 = dy, x1 = dx + w, y1 = dy + h;            /* destination on screen */
    int px1 = PX + PW, py1 = PY + PH;
    if (w <= 0 || h <= 0 || x1 <= PX || x0 >= px1 || y1 <= PY || y0 >= py1)
        return real_blit(dst, src, rect, dx, dy, flags);     /* does not touch the panel */
    int ok = 1;
    int part[4][4], n = 0;                                    /* screen rects x0,y0,x1,y1 */
    int my0 = y0 > PY ? y0 : PY, my1 = y1 < py1 ? y1 : py1;   /* rows beside the panel */
    if (y0 < PY)              { part[n][0] = x0; part[n][1] = y0;  part[n][2] = x1; part[n][3] = PY;  n++; }
    if (y1 > py1)             { part[n][0] = x0; part[n][1] = py1; part[n][2] = x1; part[n][3] = y1;  n++; }
    if (x0 < PX && my0 < my1) { part[n][0] = x0; part[n][1] = my0; part[n][2] = PX; part[n][3] = my1; n++; }
    if (x1 > px1 && my0 < my1){ part[n][0] = px1; part[n][1] = my0; part[n][2] = x1; part[n][3] = my1; n++; }
    for (int i = 0; i < n; i++){
        int32_t r[4] = { rect[0] + part[i][0] - dx, rect[1] + part[i][1] - dy,
                         rect[0] + part[i][2] - dx, rect[1] + part[i][3] - dy };
        if (!real_blit(dst, src, r, part[i][0], part[i][1], flags)) ok = 0;
    }
    return ok;
}

/* DS_HW_UpdateScreen ends with IDirectFBSurface::Flip(NULL, WAIT|ONSYNC) on every surface in the
 * table at 0x17191f8 (36-byte entries, +8 == 1 in use, +0x1c the interface): rbp's blits go to that
 * back buffer and the flip copies all of it to the screen. So the panel is written into the back
 * buffer before the update; the flip then shows it, and the (split) blits never touch it.
 * IDirectFBSurface methods (DirectFB 1.4; offsets match rbp's own calls of SetSrcColorKey 0x68,
 * SetBlittingFlags 0x78, Blit 0x7c, Flip 0x40): GetSize 0x18, Lock 0x34, Unlock 0x3c. */
#define FLIP_TAB  0x017191f8u
#define FLIP_N    55
typedef int (*dfb_size_fn)(void *s, int *w, int *h);
typedef int (*dfb_lock_fn)(void *s, int flags, void **ptr, int *pitch);
typedef int (*dfb_unlock_fn)(void *s);
static int g_bb_state;                   /* 0 = not tried, 1 = back buffer found, -1 = use fb */
static void *g_bb_surf;
static void *dfb_method(void *s, unsigned off){ return *(void **)((char *)s + off); }
static void find_back_buffer(void){
    for (int i = 0; i < FLIP_N && !g_bb_surf; i++){
        uintptr_t e = FLIP_TAB + 36 * i;
        if (*(volatile int32_t *)(e + 8) != 1) continue;
        void *sf = *(void * volatile *)(e + 0x1c);
        if (!sf) continue;
        int w = 0, h = 0;
        if (((dfb_size_fn)dfb_method(sf, 0x18))(sf, &w, &h) != 0 || w != FB_W || h != FB_H) continue;
        void *px; int pitch;
        if (((dfb_lock_fn)dfb_method(sf, 0x34))(sf, 3, &px, &pitch) != 0) continue;
        ((dfb_unlock_fn)dfb_method(sf, 0x3c))(sf);
        rtlogf("back buffer: table entry %d surface %p, pitch %d", i, sf, pitch);
        if (pitch == FB_W * 2) g_bb_surf = sf;
    }
    g_bb_state = g_bb_surf ? 1 : -1;
    if (!g_bb_surf) rtlogf("no 800x480 RGB16 back buffer found, drawing to the frame buffer");
}
static void panel_to_back_buffer(void){
    void *px; int pitch;
    if (((dfb_lock_fn)dfb_method(g_bb_surf, 0x34))(g_bb_surf, 3, &px, &pitch) != 0) return;
    for (int y = 0; y < PH; y++)
        memcpy((char *)px + (PY + y) * pitch + PX * 2, g_pan + y * PW, PW * 2);
    ((dfb_unlock_fn)dfb_method(g_bb_surf, 0x3c))(g_bb_surf);
}

static int hook_upd(int layer){
    if (g_show && !*g_on){ g_show = 0; g_restore_until = now_s() + 0.4; }   /* switched OFF */
    int show = g_show && g_fb;
    if (!show && g_restore_until && now_s() < g_restore_until) mark_all_dirty(layer);
    if (show && g_pan && g_bb_state == 0) find_back_buffer();
    if (show && g_pan && g_bb_state > 0) panel_to_back_buffer();   /* the flip shows it */
    g_clip = show && g_pan;              /* the panel is on screen: keep rbp's copies off it */
    int r = real_upd(layer);
    g_clip = 0;
    g_updates++;
    /* the panel buffer belongs to this (draw) thread: mapped on open, unmapped on close */
    if (show && !g_pan){
        void *p = mmap(0, PW * PH * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) return r;
        g_pan = p; g_last_stats = 0;     /* rendered and shown just below */
    } else if (!show && g_pan){
        munmap(g_pan, PW * PH * 2); g_pan = 0;
    }
    if (show){
        double t = now_s();
        if (t - g_last_stats >= 1.0){            /* new numbers: render once, show it whole */
            if (stats_update()) load_log(); g_last_stats = t;
            render_panel();
            show_rect(PX, PY, PX + PW, PY + PH);    /* at once, also when nothing else changes */
        }
        if (g_bb_state < 0) show_rect(PX, PY, PX + PW, PY + PH);   /* fallback: after every flip */
        g_restore_until = 0;
    } else if (g_restore_until && now_s() >= g_restore_until) g_restore_until = 0;
    return r;
}

/* ======================= phase 1 / phase 2 ======================= */
__attribute__((constructor))
static void devdash_init(void){
    font_init();
    int fd = open("/dev/fb0", O_RDWR);
    if (fd >= 0){
        void *p = mmap(0, FB_W * FB_H * 2, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
        if (p != MAP_FAILED) g_fb = p;
    }
    rtlogf("init: fb=%p", (void *)g_fb);
    g_on = rx2mod_register("DEV DASHBOARD", 0);
    rx2menu_prepare();
    real_key = (key_fn)prepare_tramp(ADDR_KEY_REKORDBOX);
    real_upd = (upd_fn)prepare_tramp(ADDR_HW_UPDATE);
    real_blit = (blit_fn)prepare_tramp(ADDR_SURF_BLIT);
    rtlogf("prep key tramp=%p upd tramp=%p blit tramp=%p", (void *)real_key, (void *)real_upd, (void *)real_blit);
    rx2mm_start_watcher();
}

__attribute__((visibility("default")))
int devdash_install(void){
    int bad = 0;
    rx2mm_note(ADDR_KEY_REKORDBOX, 2, 0);
    rx2mm_note(ADDR_SURF_BLIT, 2, 0);
    rx2mm_note(ADDR_HW_UPDATE, 2, 0);
    if (!real_key || commit_detour(ADDR_KEY_REKORDBOX, (void *)hook_key) != 0){ rawlog("[devdash] key commit FAIL\n"); bad++; }
    if (!real_blit || commit_detour(ADDR_SURF_BLIT, (void *)hook_blit) != 0){ rawlog("[devdash] blit commit FAIL\n"); bad++; }
    if (!real_upd || commit_detour(ADDR_HW_UPDATE, (void *)hook_upd) != 0){ rawlog("[devdash] update commit FAIL\n"); bad++; }
    if (rx2menu_install() < 0){ rawlog("[devdash] modmenu commit FAIL\n"); bad++; }
    return bad ? -bad : 0;
}
