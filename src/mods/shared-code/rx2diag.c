/* rx2diag.c — the diagnosis log: what a maintainer needs when somebody writes "my player did ...".
 *
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 *
 * Included by rx2reg.c with rx2settings.c (only flac_hook.c). Runs in the watcher thread, every 2 s, and only
 * while MOD LOGS is ON; when it is OFF the cost is one access() per look. Nothing in rbp is patched for it.
 *
 * It adds to the RAM log (rx2log.h): a crash with the place in the code, a standstill of the screen, the keys
 * or the audio, audio dropouts, sticks coming and going, USB and file system errors of the kernel, the
 * loaded titles, low memory, heat, and every 5 min one line with CPU, memory and temperature.
 *
 * And it copies the RAM log to RX2_LOGS/RX2_LOG.txt while it grows: a player that hangs or crashes is
 * switched off, and the RAM is gone with it. The file is made for a stick that carries music and is pulled
 * without a warning (see rx2settings.c): it always has LG_SIZE bytes, later writes stay inside them, and so the
 * FAT and the folder never change. It holds the last sessions, the newest one at the end; the oldest go first. */
#include <dirent.h>
#include <poll.h>
#include <ucontext.h>
#include <sys/prctl.h>

#ifndef RX2MM_VERSION
#define RX2MM_VERSION "(test build)"             /* build-mods.sh sets it */
#endif
#define LG_SIZE   65536
#define LG_RAMMAX 32768                        /* one session; then its middle part is dropped */
#define LG_DIR    "RX2_LOGS"
#define LG_FILE   LG_DIR "/RX2_LOG.txt"
#define LG_SEP    "\n======== session "
#define LG_END    "\n---- end of the log ---- (the blank rest is reserved, so the file never changes its size)\n"
#ifndef DG_RBP_TEXT
#define DG_RBP_TEXT 0x8000u, 0x004deeb4u       /* rbp's code */
#endif

static struct { int ready, dead, sep, base, flushed, num; } lg;
static struct {
    unsigned tick, looks, gaps, gaps_new, gap_lines, klines, cpu[2][2], sum[2], max[2], n;
    unsigned long gap_t;
    int abuf[6], alag[6], gap_max, gap_new;
    pid_t tid[3]; unsigned long sw[3]; int still[3];
    char mounts[96], title[2][72], ktail[49];
    int hot, lowmem, busy[2], said;
} dg;
static int dg_wake[2] = { -1, -1 };            /* the crash handler wakes the watcher */
static volatile int dg_crashed, dg_noted, dg_saved, dg_armed;
static volatile pid_t dg_self;

/* ------------------------------------------------------------------ small readers (system calls only) */

static int dg_read(const char *path, char *b, int max){
    int f = open(path, O_RDONLY), n = 0, k;
    if (f < 0){ b[0] = 0; return -1; }
    while (n < max - 1 && (k = read(f, b + n, max - 1 - n)) > 0) n += k;
    close(f);
    b[n] = 0;
    return n;
}
static char *dg_str(char *p, const char *s){ while (*s) *p++ = *s++; *p = 0; return p; }
static char *dg_hex(char *p, uint32_t v){ for (int i = 28; i >= 0; i -= 4) *p++ = "0123456789abcdef"[v >> i & 15]; *p = 0; return p; }
static char *dg_dec(char *p, long v){
    char d[12]; int i = 0;
    if (v < 0){ *p++ = '-'; v = -v; }
    do { d[i++] = '0' + v % 10; v /= 10; } while (v);
    while (i) *p++ = d[--i];
    *p = 0; return p;
}
static uint32_t dg_unhex(const char **s){
    uint32_t v = 0;
    for (;; (*s)++){
        int c = **s, d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (d < 0) return v;
        v = v << 4 | d;
    }
}
/* "/proc/self/task/<tid>/<what>" */
static const char *dg_task(char *b, pid_t t, const char *what){ dg_str(dg_dec(dg_str(b, "/proc/self/task/"), t), what); return b; }

/* `a` as "rbp 001c9b34" or "flac_hook.so+00001234" */
static char *dg_where(char *p, uint32_t a){
    static const uint32_t text[2] = { DG_RBP_TEXT };
    char b[1024]; int f, n, have = 0;
    if (a >= text[0] && a < text[1]) return dg_hex(dg_str(p, "rbp "), a);
    if ((f = open("/proc/self/maps", O_RDONLY)) >= 0){
        while ((n = read(f, b + have, sizeof b - 1 - have)) > 0){
            char *l = b, *e;
            b[have += n] = 0;
            for (; (e = strchr(l, '\n')); l = e + 1){
                const char *q = l;
                *e = 0;
                uint32_t lo = dg_unhex(&q); q++;
                uint32_t hi = dg_unhex(&q);
                if (a < lo || a >= hi) continue;
                const char *nm = strrchr(l, '/');
                while (*q && *q != 'p' && *q != 's') q++;          /* permissions, then the offset */
                q += *q ? 2 : 0;
                uint32_t off = dg_unhex(&q);
                close(f);
                return nm ? dg_hex(dg_str(dg_str(p, nm + 1), "+"), a - lo + off) : dg_hex(dg_str(p, "memory "), a);
            }
            have = strlen(l);
            memmove(b, l, have + 1);
            if (have >= (int)sizeof b - 1) have = 0;
        }
        close(f);
    }
    return dg_hex(dg_str(p, "nowhere "), a);
}
/* The functions of rbp that a thread is in, as far as its stack tells: words that point behind a call.
 * Read through /proc/self/mem, so a bad stack pointer is an error and not a second crash. */
static char *dg_calls(char *p, uint32_t sp, int most){
    uint32_t w[256];
    static const uint32_t text[2] = { DG_RBP_TEXT };
    int f = open("/proc/self/mem", O_RDONLY), n = 0;
    for (int page = 0; f >= 0 && page < 4 && n < most; page++){
        int got = pread64(f, w, sizeof w, (off64_t)(sp & ~3u) + page * sizeof w);
        for (int i = 0; i < got / 4 && n < most; i++){
            if (w[i] < text[0] + 4 || w[i] >= text[1] || w[i] & 3) continue;
            uint32_t c = *(const uint32_t *)(uintptr_t)(w[i] - 4);
            if ((c & 0x0f000000u) != 0x0b000000u && (c & 0x0ffffff0u) != 0x012fff30u) continue;      /* bl, blx */
            p = dg_hex(dg_str(p, n++ ? " " : ", called from "), w[i] - 4);
        }
        if (got < (int)sizeof w) break;
    }
    if (f >= 0) close(f);
    return p;
}

/* ------------------------------------------------------------------ the file on the stick */

static int lg_ram(void){
    int f = open(RX2_RAMLOG, O_RDONLY);
    off_t n = f < 0 ? 0 : lseek(f, 0, SEEK_END);
    if (f >= 0) close(f);
    return (int)n;
}
/* The RAM log is full: keep how the session began and what happened last. */
static void lg_trim(void){
    char *b = malloc(LG_RAMMAX * 2);
    int f = open(RX2_RAMLOG, O_RDWR), n;
    if (b && f >= 0 && (n = pread(f, b, LG_RAMMAX * 2, 0)) > LG_RAMMAX / 2){
        int a = LG_RAMMAX / 4, z = n - LG_RAMMAX / 4;
        static const char m[] = "         ... lines dropped, the log was full ...\n";
        while (a > 0 && b[a - 1] != '\n') a--;
        for (int i = 0; i + (int)sizeof m <= a; i++) if (!memcmp(b + i, m, sizeof m - 1)) a = i;      /* not the first time */
        while (z < n && b[z - 1] != '\n') z++;
        int k = pwrite(f, m, sizeof m - 1, a);
        k += pwrite(f, b + z, n - z, a + sizeof m - 1);
        (void)!ftruncate(f, a + k);
    }
    if (f >= 0) close(f);
    free(b);
}
/* last LG_SEP in b[0..n), or -1 */
static int lg_lastsep(const char *b, int n){
    int l = sizeof LG_SEP - 1;
    for (int i = n - l; i >= 0; i--) if (b[i] == '\n' && !memcmp(b + i, LG_SEP, l)) return i;
    return -1;
}
/* Write the whole file: older sessions as far as they fit, this session, the end line, blanks. */
static int lg_build(int dir, int fresh){
    char *b = malloc(LG_SIZE * 2);
    if (!b) return -1;
    int r = -1, room, ram = lg_ram(), n = 0, end, f;
    mkdirat(dir, LG_DIR, 0755);
    if ((f = openat(dir, LG_FILE, O_RDWR | O_CREAT, 0644)) < 0) goto out;
    off_t have = lseek(f, 0, SEEK_END);
    if (have < 0 || (n = pread(f, b, LG_SIZE, 0)) < 0) goto out;
    b[n] = 0;
    if (fresh || lg.sep > n){                  /* where the old text ends */
        end = n;
        for (int i = n - (int)sizeof LG_END + 1; i >= 0; i--)
            if (b[i] == '\n' && !memcmp(b + i, LG_END, sizeof LG_END - 1)){ end = i; break; }
        while (end > 0 && (b[end - 1] == ' ' || b[end - 1] == '\n' || !b[end - 1])) end--;
        if (end) b[end++] = '\n';
        int s = lg_lastsep(b, end);
        lg.num = s < 0 ? 1 : atoi(b + s + sizeof LG_SEP - 1) + 1;
    } else end = lg.sep;
    if (ram > LG_RAMMAX) ram = LG_RAMMAX;
    room = LG_SIZE - 256 - ram - 8192;         /* and 8 KB to grow before the next rebuild */
    if (end > room){
        int p = end - room, l = sizeof LG_SEP - 1;
        while (p < end && !(b[p] == '\n' && end - p >= l && !memcmp(b + p, LG_SEP, l))) p++;
        memmove(b, b + p, end -= p);
    }
    lg.sep = end;
    char *q = dg_str(b + end, LG_SEP);
    q = dg_dec(q, lg.num);
    q = dg_str(q, " ========\n");
    lg.base = q - b;
    int m = open(RX2_RAMLOG, O_RDONLY);
    int got = m < 0 ? 0 : pread(m, q, ram, 0);
    if (m >= 0) close(m);
    if (got < 0) got = 0;
    q = dg_str(q + got, LG_END);
    for (int i = q - b; i < LG_SIZE; i++) b[i] = (i & 127) == 127 ? '\n' : ' ';
    if (pwrite(f, b, LG_SIZE, 0) == LG_SIZE && !fsync(f)){ r = 0; lg.flushed = got; lg.ready = 1; }
    if (have < LG_SIZE){
        if (r) (void)!ftruncate(f, 0);         /* stick full: leave nothing half behind */
        syscall(RS_SYNCFS, dir);
    }
out:
    if (f >= 0) close(f);
    free(b);
    return r;
}
/* Copy what is new in the RAM log. */
static void lg_flush(int dir){
    int n = lg_ram(), r = 0;
    if (lg.dead) return;
    if (n < lg.flushed) lg.ready = 0;          /* autoexec.sh began a new session */
    if (lg.ready && n == lg.flushed) return;
    if (n > LG_RAMMAX){ lg_trim(); n = lg_ram(); r = 1; }
    if (!lg.ready || r || lg.base + n + (int)sizeof LG_END > LG_SIZE) r = lg_build(dir, !lg.ready);
    else {
        char b[4096 + sizeof LG_END];
        int m = open(RX2_RAMLOG, O_RDONLY), f = openat(dir, LG_FILE, O_WRONLY);
        r = m < 0 || f < 0 ? -1 : 0;
        while (!r && lg.flushed < n){
            int k = pread(m, b, n - lg.flushed > 4096 ? 4096 : n - lg.flushed, lg.flushed);
            if (k <= 0){ r = -1; break; }
            memcpy(b + k, LG_END, sizeof LG_END - 1);
            int all = k + sizeof LG_END - 1;
            if (pwrite(f, b, all, lg.base + lg.flushed) != all){ r = -1; break; }
            lg.flushed += k;
        }
        if (f >= 0){ if (fsync(f)) r = -1; close(f); }
        if (m >= 0) close(m);
    }
    if (r < 0){ lg.dead = 1; rx2_logline("logs: RX2_LOGS could not be written (stick full, write-protected or just pulled?), only in RAM from here on"); }
}

/* ------------------------------------------------------------------ crash */

static struct sigaction dg_old[5];
static const int dg_sigs[5] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
static const char *const dg_signame[5] = { "bad memory access", "bus error", "illegal instruction", "arithmetic error", "abort" };
static void dg_crash(int sig, siginfo_t *si, void *ctx){
    const ucontext_t *u = ctx;
    pid_t me = (pid_t)syscall(SYS_gettid);
    if (!__sync_lock_test_and_set(&dg_crashed, 1)){
        char b[600], nm[17] = "", *p;
        uint32_t pc = u->uc_mcontext.arm_pc, lr = u->uc_mcontext.arm_lr, sp = u->uc_mcontext.arm_sp;
        const unsigned long *r = &u->uc_mcontext.arm_r0;
        int k = 0;
        while (k < 4 && dg_sigs[k] != sig) k++;
        prctl(PR_GET_NAME, nm, 0, 0, 0);
        p = dg_str(dg_str(dg_dec(dg_str(b, "CRASH: signal "), sig), " ("), dg_signame[k]);
        p = dg_where(dg_str(dg_str(dg_str(p, ") in thread "), nm), " at "), pc);
        p = dg_where(dg_str(p, ", back to "), lr);
        if (sig == SIGSEGV || sig == SIGBUS) p = dg_hex(dg_str(p, ", address "), (uint32_t)(uintptr_t)si->si_addr);
        dg_calls(p, sp, 10);
        rx2_logline(b);
        p = dg_hex(dg_str(b, "CRASH: sp "), sp);
        for (int i = 0; i <= 12; i++) p = dg_hex(dg_str(dg_dec(dg_str(p, " r"), i), " "), r[i]);
        rx2_logline(b);
        dg_noted = 1;                          /* both lines are in the RAM log, now it is worth saving */
        if (me != dg_self) (void)!write(dg_wake[1], "x", 1);
    }
    /* the watcher copies the log to the stick; a stick that hangs must not hold the player for long */
    for (int i = 0; i < 30 && !dg_saved && me != dg_self; i++) usleep(100000);
    signal(sig, SIG_DFL);                      /* and now crash as the stock player does */
    syscall(SYS_tgkill, getpid(), me, sig);
}
static void dg_arm(int on){
    if (on == dg_armed) return;
    struct sigaction a;
    memset(&a, 0, sizeof a);
    a.sa_sigaction = dg_crash; a.sa_flags = SA_SIGINFO;
    for (int i = 0; i < 5; i++) if (on) sigaction(dg_sigs[i], &a, &dg_old[i]); else sigaction(dg_sigs[i], &dg_old[i], 0);
    dg_armed = on;
}

/* ------------------------------------------------------------------ looks, every 2 s */

/* number behind `key` in b, or -1 */
static long dg_num(const char *b, const char *key){
    const char *p = strstr(b, key);
    if (!p) return -1;
    p += strlen(key);
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    return atol(p);
}

/* The threads whose standstill the user notices. */
static const struct { const char *name, *what; } dg_watch[3] = {
    { "gui_task", "the screen" }, { "Ui_CycleTask", "keys and menus" }, { "JuceALSA", "the audio" } };
static void dg_threads(void){
    char b[1200], p[64];
    if (!dg.tid[0]){
        DIR *d = opendir("/proc/self/task");
        struct dirent *e;
        while (d && (e = readdir(d))){
            pid_t t = atoi(e->d_name);
            if (t <= 0 || dg_read(dg_task(p, t, "/stat"), b, sizeof b) <= 0) continue;
            char *a = strchr(b, '('), *z = strrchr(b, ')');
            if (!a || !z) continue;
            *z = 0;
            for (int i = 0; i < 3; i++) if (!strcmp(a + 1, dg_watch[i].name)) dg.tid[i] = t;
        }
        if (d) closedir(d);
        if (!dg.tid[0]) dg.tid[0] = -1;
    }
    for (int i = 0; i < 3; i++){
        if (dg.tid[i] <= 0 || dg_read(dg_task(p, dg.tid[i], "/status"), b, sizeof b) <= 0) continue;
        unsigned long sw = dg_num(b, "\nvoluntary_ctxt_switches") + dg_num(b, "nonvoluntary_ctxt_switches");
        if (sw != dg.sw[i]){
            if (dg.still[i] >= 3) rtlogf("hang: %s (%s) runs again after about %d s", dg_watch[i].what, dg_watch[i].name, dg.still[i] * 2);
            dg.sw[i] = sw; dg.still[i] = 0;
            continue;
        }
        if (++dg.still[i] != 3) continue;
        char o[500], *q, wchan[40];
        dg_read(dg_task(p, dg.tid[i], "/wchan"), wchan, sizeof wchan);
        dg_read(dg_task(p, dg.tid[i], "/stat"), b, sizeof b);
        q = strrchr(b, ')');
        if (!q) continue;
        char state = q[2];
        uint32_t f[2] = { 0, 0 };                              /* fields 29, 30: stack pointer, program counter */
        q += 2;
        for (int k = 3; *q && k < 31; k++){
            if (k >= 29) f[k - 29] = strtoul(q, 0, 10);
            while (*q && *q != ' ') q++;
            while (*q == ' ') q++;
        }
        q = dg_str(dg_str(dg_str(dg_str(o, "HANG: "), dg_watch[i].what), " stopped 6 s ago: thread "), dg_watch[i].name);
        q = dg_str(q, state == 'R' ? " runs in a loop at " : state == 'D' ? " waits for a device in " : " waits in ");
        if (state != 'R') q = dg_str(dg_str(q, wchan), " at ");
        dg_calls(dg_where(q, f[1]), f[0], 10);
        rx2_logline(o);
        uint32_t *mx = (uint32_t *)(uintptr_t)0x004e8bf0u;    /* rbp's display lock: held for good = dead keys */
        if (mx[0]) rtlogf("HANG: the display lock is held by thread %u", mx[2]);
    }
}

/* Audio dropouts. rbp lets ALSA play on when it is late (nothing stops or restarts), but ALSA keeps the most
 * frames that were missing in the buffer since the last look (avail_max, reading it starts anew): more than
 * the whole buffer means that sound was missing, and for how long. When rbp stays behind, avail (missing right
 * now) keeps growing; that part was counted at the last look already. */
static int dg_gap(const char *b, const char *key, int buf){ long v = dg_num(b, key) - buf; return v > 0 ? v : 0; }
static void dg_audio(void){
    char b[300], path[48] = "/proc/asound/card0/pcm0p/sub0/";
    int worst = 0, behind = 0;
    for (int i = 0; i < 6; i++){
        path[17] = '0' + i / 3; path[22] = '0' + i % 3;
        if (!dg.abuf[i]){
            strcpy(path + 30, "hw_params"); dg_read(path, b, sizeof b);
            dg.abuf[i] = dg_num(b, "buffer_size");
            if (dg.abuf[i] < 1){ dg.abuf[i] = 0; continue; }
            strcpy(path + 30, "status"); dg_read(path, b, sizeof b);           /* what was before is not ours */
            dg.alag[i] = dg_gap(b, "\navail ", dg.abuf[i]);
            continue;
        }
        strcpy(path + 30, "status"); dg_read(path, b, sizeof b);
        if (strncmp(b, "state: RUNNING", 14)){ dg.abuf[i] = 0; continue; }
        int gap = dg_gap(b, "avail_max", dg.abuf[i]) - dg.alag[i];
        dg.alag[i] = dg_gap(b, "\navail ", dg.abuf[i]);
        if (gap > worst) worst = gap;
        if (dg.alag[i] > behind) behind = dg.alag[i];
    }
    if (worst < 64) return;                    /* 64 frames = one block of rbp, 1.5 ms */
    worst = worst * 10 / 441;
    dg.gaps++; dg.gaps_new++;
    if (worst > dg.gap_max) dg.gap_max = worst;
    if (worst > dg.gap_new) dg.gap_new = worst;
    /* small ones only in the state line; a line for the others, at most one per 10 s, later per minute */
    if (dg.gap_new < 5 || (dg.gap_lines && rx2_uptime() - dg.gap_t < (dg.gap_lines < 10 ? 10 : 60))) return;
    rtlogf("audio: DROPOUT, sound was missing for up to %d ms (%u in the last %lu s)%s", dg.gap_new, dg.gaps_new,
           dg.gap_lines ? rx2_uptime() - dg.gap_t : 2ul,
           behind > 44100 ? ", and the audio does not catch up: the player is overloaded" : "");
    dg.gap_lines++; dg.gap_t = rx2_uptime(); dg.gap_new = dg.gaps_new = 0;
}

/* CPU, memory, temperature */
static void dg_load(void){
    char b[600];
    dg_read("/proc/stat", b, sizeof b);
    for (int c = 0; c < 2; c++){
        const char *p = strstr(b, c ? "\ncpu1" : "\ncpu0");
        unsigned all = 0, idle = 0;
        if (!p) continue;
        p += 5;
        for (int k = 0; k < 8; k++){ unsigned v = strtoul(p, (char **)&p, 10); all += v; if (k == 3 || k == 4) idle += v; }
        unsigned da = all - dg.cpu[c][0], di = idle - dg.cpu[c][1], pct = da ? (da - di) * 100 / da : 0;
        if (dg.cpu[c][0]){
            dg.sum[c] += pct; if (pct > dg.max[c]) dg.max[c] = pct;
            if (pct < 97) dg.busy[c] = 0;
            else if (++dg.busy[c] == 5) rtlogf("cpu: core %d is full for 10 s", c + 1);
        }
        dg.cpu[c][0] = all; dg.cpu[c][1] = idle;
    }
    dg.n++; dg.looks++;
    if (dg.looks % 5) return;
    long kb = 0, temp;
    dg_read("/proc/meminfo", b, sizeof b);
    kb = dg_num(b, "MemFree") + dg_num(b, "\nBuffers") + dg_num(b, "\nCached");
    dg_read("/sys/class/thermal/thermal_zone0/temp", b, sizeof b);
    temp = b[0] ? atol(b) : -1; if (temp > 1000) temp /= 1000;
    if (kb < 24576 && !dg.lowmem){ dg.lowmem = 1; rtlogf("memory: only %ld MB left", kb >> 10); } else if (kb > 40960) dg.lowmem = 0;
    if (temp >= 85 && !dg.hot){ dg.hot = 1; rtlogf("heat: %ld C", temp); } else if (temp < 80) dg.hot = 0;
    if (dg.looks % 150 && dg.looks != 10) return;             /* after 20 s, then every 5 min */
    rtlogf("state: cpu1 %u%% (most %u), cpu2 %u%% (most %u), %ld MB free, %ld C, audio gaps %u (longest %d ms)", dg.sum[0] / dg.n, dg.max[0],
           dg.sum[1] / dg.n, dg.max[1], kb >> 10, temp, dg.gaps, dg.gap_max);
    dg.n = dg.sum[0] = dg.sum[1] = dg.max[0] = dg.max[1] = 0;
}

/* what is plugged in: "usb1 vfat, usb2 vfat read-only" */
static void dg_sticks(void){
    static char b[4096];
    char o[96] = "";
    dg_read("/proc/mounts", b, sizeof b);
    for (char *p = b; (p = strstr(p, " /media/")); p++){
        char *t = strchr(p + 1, ' '), *e = t ? strchr(t + 1, ' ') : 0;
        if (!e || strlen(o) > 60) break;
        if (o[0]) strcat(o, ", ");
        strncat(o, p + 8, 4); strcat(o, " "); strncat(o, t + 1, e - t - 1 > 8 ? 8 : e - t - 1);
        if (!strncmp(e, " ro", 3)) strcat(o, " read-only");
    }
    if (!o[0]) strcpy(o, "none");
    if (strcmp(o, dg.mounts)){ rtlogf("sticks: %s", o); strcpy(dg.mounts, o); }
}

/* loaded titles, as the deck shows them */
static void dg_titles(void){
    static char last[2][72];
    for (int d = 0; d < 2; d++){
        const volatile uint16_t *w = (const volatile uint16_t *)(uintptr_t)(0x01e671a4u + 548 * d + 34);
        char t[72]; int n = 0;
        for (int i = 0; i < 60 && w[i] && n < 68; i++){
            unsigned c = w[i];
            if (c < 0x80) t[n++] = c < 32 ? ' ' : c;
            else if (c < 0x800){ t[n++] = 0xc0 | c >> 6; t[n++] = 0x80 | (c & 63); }
            else { t[n++] = 0xe0 | c >> 12; t[n++] = 0x80 | (c >> 6 & 63); t[n++] = 0x80 | (c & 63); }
        }
        t[n] = 0;
        if (!strcmp(t, last[d]) && strcmp(t, dg.title[d])){                    /* the same twice: not half written */
            if (t[0]) rtlogf("deck %d: %s", d + 1, t);
            strcpy(dg.title[d], t);
        }
        strcpy(last[d], t);
    }
}

/* USB and file system errors of the kernel since the last look */
static void dg_kernel(void){
    static const char *const words[] = { "I/O error", "FAT-fs", "reset high-speed", "reset full-speed", "device descriptor",
        "not accepting", "disconnect", "unable to enumerate", "over-current", "Out of memory", "offline" };
    static char b[4097];
    int n = syscall(SYS_syslog, 3, b, 4096), from = 0;
    if (n <= 0) return;
    b[n] = 0;
    int l = strlen(dg.ktail);
    for (int i = n - l; l && i >= 0; i--) if (!memcmp(b + i, dg.ktail, l)){ from = i + l; break; }
    int first = !l;
    l = n < 48 ? n : 48;
    memcpy(dg.ktail, b + n - l, l); dg.ktail[l] = 0;
    if (first) return;                         /* what was before the session is in autoexec.sh's lines */
    for (char *p = b + from, *e; dg.klines < 40 && (e = strchr(p, '\n')); p = e + 1){
        *e = 0;
        if (p[0] == '<'){ char *g = strchr(p, '>'); if (g) p = g + 1; }
        for (unsigned k = 0; k < sizeof words / sizeof *words; k++)
            if (strstr(p, words[k]) && !strstr(p, "lost page write")){ rtlogf("kernel: %.160s%s", p, ++dg.klines == 40 ? " (no more of these)" : ""); break; }
    }
}

/* once per session: which build this is and what is switched on */
static void dg_hello(void){
    char o[360] = "", v[16];
    if (dg.said || !rs_loaded) return;
    dg.said = 1;
    for (uint32_t i = 0; i < g_reg->n && i < RX2MM_SLOTS; i++){
        int e = g_reg->s[i].enabled;
        if (!e || e >= rs_nopts(i) || !strcmp(g_reg->s[i].name, RX2_LOGNAME)) continue;
        if (o[0]) strcat(o, ", ");
        strncat(o, g_reg->s[i].name, 27); strcat(o, " = "); strcat(o, rs_opt(i, e, v));
        if (strlen(o) > sizeof o - 60) break;
    }
    rtlogf("mods " RX2MM_VERSION ", switched on: %s", o[0] ? o : "nothing");
}

/* a new session, or logs off */
static void dg_reset(void){
    dg_arm(0);
    memset(&lg, 0, sizeof lg);
    memset(&dg, 0, sizeof dg);
}
static void dg_tick(void){
    char src[80];
    int n, d;
    dg_self = (pid_t)syscall(SYS_gettid);
    if (!rx2_logs()){ if (dg.tick) dg_reset(); return; }
    n = dg_read(RX2_LOGFLAG, src, sizeof src);
    while (n > 0 && (src[n - 1] == '\n' || src[n - 1] == ' ')) src[--n] = 0;
    if (n <= 0 || !uw_mounted(src)){
        /* The stick is gone. Empty the flag, or the next stick at the same place gets this session once more
         * before autoexec.sh starts a new log there and fills the flag in again. */
        if (n > 0 && (d = open(RX2_LOGFLAG, O_WRONLY | O_TRUNC)) >= 0) close(d);
        if (dg.tick) dg_reset();
        return;
    }
    if (lg.flushed && lg_ram() < lg.flushed){ dg_reset(); }
    dg.tick++;
    dg_sticks();
    if (!access(RX2MM_READY, F_OK)){           /* not while the loader stops threads and calls into rbp */
        dg_arm(1);
        dg_hello();
        dg_threads(); dg_audio(); dg_load(); dg_titles();
    }
    if (dg.tick % 5 == 1 || dg_crashed) dg_kernel();
    int noted = dg_noted;                      /* asked before the copy: a crash during it is in the next one */
    if ((d = rs_dir(src)) >= 0){ lg_flush(d); close(d); }
    if (noted) dg_saved = 1;
}
/* The watcher's pause: 2 s, or until the crash handler calls. */
static void dg_wait(void){
    struct pollfd p = { dg_wake[0], POLLIN, 0 };
    char c;
    if (dg_wake[0] < 0 && pipe(dg_wake)) dg_wake[0] = -1;
    p.fd = dg_wake[0];
    if (p.fd < 0){ sleep(2); return; }
    if (poll(&p, 1, 2000) > 0) (void)!read(p.fd, &c, 1);
}
