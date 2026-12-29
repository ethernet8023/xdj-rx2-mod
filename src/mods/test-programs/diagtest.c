/* diagtest.c — checks ../shared-code/rx2diag.c (the log on the stick, the crash handler) without a player. Run: diagtest.sh
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0 */
#define _GNU_SOURCE
#include <stdio.h>
extern char __executable_start, etext;
#define DG_RBP_TEXT (uint32_t)&__executable_start, (uint32_t)&etext
#define RX2MM_SETTINGS
#include "../shared-code/rx2reg.c"

static int bad, checks;
#define CK(c) do { checks++; if (!(c)){ bad++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)
#define F "/stick/RX2_LOGS/RX2_LOG.txt"
static char b[LG_SIZE * 3], r[LG_SIZE * 3];
static int rd(const char *p, char *o){ int f = open(p, O_RDONLY); if (f < 0) return -1; int n = read(f, o, LG_SIZE * 3 - 1); close(f); o[n < 0 ? 0 : n] = 0; return n; }
static void wr(const char *p, const void *t, int n){ int f = open(p, O_WRONLY|O_CREAT|O_TRUNC, 0644); if (write(f, t, n) != n) printf("wr %s\n", p); close(f); }
static int count(const char *h, const char *n){ int c = 0; for (h = strstr(h, n); h; h = strstr(h + 1, n)) c++; return c; }
static void flush(void){ int d = rs_dir("/stick"); if (d < 0){ printf("no stick\n"); exit(1); } lg_flush(d); close(d); }
static void session(void){ wr(RX2_RAMLOG, "", 0); memset(&lg, 0, sizeof lg); }
/* the file is whole: its size, the end line once, only blanks behind it, sessions in order, the RAM log in it */
static int whole(int text){
    int n = rd(F, b), ok = n == LG_SIZE && (int)strlen(b) == (text ? n : (int)strlen(b));
    char *e = strstr(b, LG_END);
    if (!e || count(b, LG_END) != 1) return 0;
    for (char *p = e + sizeof LG_END - 1; p < b + n; p++) if (*p != ' ' && *p != '\n') ok = 0;
    int last = 0;
    for (char *p = strstr(b, LG_SEP); p; p = strstr(p + 1, LG_SEP)){ int k = atoi(p + sizeof LG_SEP - 1); if (last && k != last + 1) ok = 0; last = k; }
    *e = 0; rd(RX2_RAMLOG, r);
    int l = strlen(r); ok &= e - b >= l && !strcmp(e - l, r) && last == lg.num;
    return ok;
}
static volatile int *nowhere = 0;
static void *crasher(void *a){ prctl(PR_SET_NAME, "Crasher:1", 0, 0, 0); if (a) abort(); *nowhere = 5; return 0; }
static void crash(int how, int hang){                   /* a program like rbp that crashes in another thread */
    session(); unlink(F);
    pid_t p = fork();
    if (!p){
        if (pipe(dg_wake)) _exit(9);
        dg_self = (pid_t)syscall(SYS_gettid); dg_arm(1);
        pthread_t t; pthread_create(&t, 0, crasher, (void *)(intptr_t)how);
        if (hang) for (;;) sleep(9);                       /* a stick that hangs */
        for (;;){ int noted; dg_wait(); noted = dg_noted; flush(); if (noted) dg_saved = 1; }
    }
    int st; unsigned long t0 = rx2_uptime(); waitpid(p, &st, 0);
    CK(WIFSIGNALED(st) && WTERMSIG(st) == (how ? SIGABRT : SIGSEGV)); CK(rx2_uptime() - t0 <= (hang ? 4 : 1));
    rd(hang ? RX2_RAMLOG : F, b); CK(count(b, "CRASH: signal") == 1 && strstr(b, "in thread Crasher:1 at rbp ") && strstr(b, "CRASH: sp "));
    if (!how) CK(strstr(b, "address 00000000") != 0);
    char *e = strstr(b, "CRASH"); e = e ? strstr(e, "r12") : 0; if (e) e[12] = 0; puts(strstr(b, "CRASH") - 9);
}
int main(void){
    struct stat s0, s1;
    g_reg = calloc(1, sizeof *g_reg);
    wr(RX2_LOGFLAG, "/stick\n", 7);
    session(); rtlogf("first %d", 1); flush();
    CK(whole(1)); CK(strstr(b, "session 1 ") && strstr(b, "] first 1\n")); stat(F, &s0);
    for (int i = 0; i < 300; i++){ rtlogf("line %d", i); if (i % 3 == 0) flush(); } flush(); CK(whole(1)); CK(strstr(b, "line 299\n") != 0);
    /* many sessions of every size: always whole, never another size or file */
    unsigned x = 7;
    for (int k = 2; k < 160; k++){
        session();
        int lines = (x = x * 1103515245 + 12345) >> 16 & 511;
        for (int i = 0; i < lines; i++){ rtlogf("s%d line %d %.*s", k, i, (int)(x >> 7 & 63), "................................................................"); if (i % 40 == 39){ flush(); if (!whole(1)){ CK(0); break; } } }
        rtlogf("s%d last", k); flush(); if (!whole(1)) CK(!"whole"); checks++;
        char w[32]; sprintf(w, "s%d last\n", k); CK(strstr(b, w) != 0); sprintf(w, "session %d ", k - 1); CK(strstr(b, w) != 0);
    }
    stat(F, &s1); CK(s0.st_ino == s1.st_ino && s1.st_size == LG_SIZE);
    /* one endless session: its beginning and its end stay */
    session(); for (int i = 0; i < 4000; i++){ rtlogf("endless %d ..........................", i); if (i % 25 == 0){ flush(); if (!whole(1)){ CK(!"endless"); break; } } }
    flush(); CK(whole(1)); CK(strstr(b, "endless 0 ") && strstr(b, "endless 3999 ") && strstr(b, "lines dropped") && lg_ram() <= LG_RAMMAX);
    rd(RX2_RAMLOG, r); CK(count(r, "lines dropped") == 1);
    /* pulled in the middle of a write, or rubbish in the file: the next session is fine all the same */
    for (int k = 0; k < 40; k++){
        rd(F, r); for (int i = 0; i < 6; i++){ int o = ((x = x * 1103515245 + 12345) >> 12) % (LG_SIZE / 512) * 512; if (k & 1) memset(r + o, k & 2 ? 0 : 0xe5, 512); else memmove(r + o, r + ((o + 8192) & (LG_SIZE - 1)), 512); }
        wr(F, r, k % 5 == 4 ? 3000 : LG_SIZE); session(); rtlogf("after rubbish %d", k); flush();
        int n = rd(F, b); CK(n == LG_SIZE); char *e = memmem(b, n, LG_END, sizeof LG_END - 1), w[40]; sprintf(w, "after rubbish %d\n", k); CK(e && memmem(b, n, w, strlen(w)) && !lg.dead);
    }
    wr(F, "", 0); session(); rtlogf("empty"); flush(); CK(whole(1));
    { int f = open(F, O_WRONLY | O_TRUNC); for (int i = 0; i < 300; i++) (void)!write(f, "somebody's own text, no log\n", 28); close(f); } session(); rtlogf("own"); flush(); rd(F, b); CK(strstr(b, "] own\n") != 0);
    /* nothing new: not written */
    stat(F, &s0); usleep(20000); flush(); stat(F, &s1); CK(s0.st_mtim.tv_nsec == s1.st_mtim.tv_nsec);
    /* a full stick: no half file, no second try, the player goes on */
    unlink(F); { int f = open("/stick/fill", O_WRONLY|O_CREAT, 0644); memset(r, 1, 4096); while (write(f, r, 4096) == 4096); close(f); }
    session(); rtlogf("full"); flush(); CK(lg.dead); rd(RX2_RAMLOG, b); CK(strstr(b, "could not be written") != 0); CK(stat(F, &s1) || s1.st_size == 0);
    rtlogf("more"); flush(); CK(lg.dead); unlink("/stick/fill"); session(); rtlogf("room again"); flush(); CK(whole(1));
    /* where an address is */
    char o[200]; dg_where(o, (uint32_t)&main); CK(!strncmp(o, "rbp ", 4)); dg_where(o, (uint32_t)&s0); CK(!strncmp(o, "memory ", 7) || strstr(o, "nowhere") || strstr(o, "+")); dg_where(o, 4); CK(!strcmp(o, "nowhere 00000004"));
    crash(0, 0); crash(1, 0); crash(0, 1);
    /* logs off: the default handlers are back */
    struct sigaction a; dg_arm(1); dg_arm(0); sigaction(SIGSEGV, 0, &a); CK(a.sa_handler == SIG_DFL);
    /* the looks themselves run without a player's files */
    wr(RX2MM_READY, "", 0); session(); dg_audio(); dg_load(); dg_sticks(); dg_threads(); dg_kernel(); dg_hello();
    printf("%d checks, %d failed\n", checks, bad);
    return bad != 0;
}
