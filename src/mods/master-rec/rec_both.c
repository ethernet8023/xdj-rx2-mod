/* rec_both.c — MASTER REC to USB2, USB1 or both sticks (rbp v1.43, RAM only).
 *
 * SPDX-License-Identifier: MPL-2.0
 *
 * UTILITY "MASTER REC":
 *   USB2     stock: rbp's WavWriter records to USB2, nothing without a stick there
 *   USB1     rbp's WavWriter records to USB1, nothing without a stick there
 *   USB1+2   both sticks plugged: rbp's WavWriter records to USB2 and a thread of ours writes the
 *            same audio to USB1; only one plugged: that one
 *
 * USB1 as rbp's recording stick (g_primary == 1): the REC handler prepares the WavWriter for that
 * stick right before the start and shows it the USB1 manager (it only asks "is it mounted?").
 * Pulling USB1 or USB1 STOP while recording stops the recording first and unloads the decks once
 * the file is closed, as rbp does for USB2 (request_play_unload / notify_rec_complete). USB2 can
 * come and go meanwhile. rbp creates "PIONEER REC" on a USB2 stick when it mounts it, before its
 * database reads the stick; with the switch not at USB2 it does so on USB1 too (ADDR_MKDIR).
 *
 * Both: the WavWriter's own thread hands each finished block (8192 frames, 16 bit, behind the
 * recording compressor) to a 2 MB ring (11.8 s). Our thread writes it to USB1, so a slow or pulled
 * USB1 never holds up USB2. Ring and thread exist only while such a recording runs. The file gets
 * rbp's own 116-byte header, rewritten after each batch, and is synced every 5 s: a pulled stick
 * keeps the audio up to there (as RECTMP.WAV). */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <dirent.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statfs.h>

#define FN_ONREC      0x002e9a90u       /* ui::MasterInnards::onEv_Rec(this, on) */
#define FN_RECPREP    0x0005d720u       /* mixerengine::WavWriter::RecPrepare(this, dir, write protected) */
#define FN_SENDING    0x0005d8e0u       /* WavWriter::executeSending(this, frames): converts + writes a block */
#define FN_RECEXIT    0x0005d824u       /* WavWriter::eventRecExit(this): closes the file, every way out */
#define FN_CREATE     0x0005e05cu       /* WavWriter::createFile(this): start and TRACK MARK */
#define VT_CREATE     0x003f291cu       /* its vtable word */
#define FN_UNLOAD     0x002bb4d0u       /* ui::UsbStorageManager::request_play_unload(this, deck) */
#define FN_RECDONE    0x002bb6a4u       /* UsbStorageManager::notify_rec_complete(this, msg, path) */
#define FN_MIXER      0x002b3474u       /* IUiObjManager::getMixerSkeleton() */
#define FN_REQREC     0x002e2e48u       /* MixerSkeleton::requestToRec(this, on) */
#define FN_RECSTATUS  0x00051564u       /* DjEngineIF::getRecordingStatus() */
#define MGR_STOP_LO   0x002bb594u       /* UsbStorageManager's stop/pull handlers: they ask it for USB2 */
#define MGR_STOP_HI   0x002bbf20u
#define ADDR_MKDIR    0x002b6880u       /* PathDecider::timerCallback: "is this USB2?" before mk_dir(PIONEER REC) */
#define FN_CHECKWP    0x0015d7c0u       /* vfs_check_wp(66 = USB2, 67 = USB1): 1 = write protected */
#define FN_DETECT     0x001498c4u       /* CmnInfo_GetMountInfo_DeviceDetectFlg(0, 2 = USB1 / 3 = USB2): 2 = ready */
#define FN_UNCAUTION  0x00254c10u       /* ui::CautionObj::unsetRecCaution() */
#define FN_TOTALSEND  0x000d8b80u       /* Total_MainSendMessage_Arg */
#define TID_DB        0x03a1def0u
#define TID_TOTAL     0x01e6155cu
#define G_UIOBJ       0x018ab248u       /* ui::UiObjectManager *: +216 UsbStorageManager *[2], +224 count */
#define G_ENGINE      0x011099d8u       /* mixerengine::MixerEngine * */

/* WavWriter */
#define W_PCM      140
#define W_DIR      160
#define W_OPEN     172
#define W_READY    173
#define W_REC      180
#define W_NUM      192
#define W_HEADER   216
#define W_NOSTICK  333
/* UsbStorageManager */
#define M_CHANNEL  132
#define M_STATE    136                  /* 2 = mounted, 3 = pulled, 4 = STOP pressed */
#define M_RECSTOP  148                  /* 1 = asked, 2 = waiting for the file, 0 = done */
#define M_UNLOAD   149
#define M_MOUNT    160                  /* "/media/usb1/sda1" */
#define M_FLAGS    976

#define HDR        116
#define MARGIN     (32ll << 20)         /* rbp keeps the same 32 MB free */
#define RING       (2u << 20)
#define BATCH      65536u
#define SYNC       (44100u * 4 * 5)     /* 5 s of audio */

static int g_rtfd = -2;
static void rtlogf(const char *fmt, ...){
    char b[200]; va_list ap; va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b - 1, fmt, ap); va_end(ap);
    if (n < 0) return; if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n] = '\n';
    if (g_rtfd == -2) g_rtfd = open("/dev/shm/recboth-rt.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (g_rtfd >= 0) (void)write(g_rtfd, b, n + 1);
}
static void rawlog(const char *s){ (void)write(2, s, strlen(s)); }

#include "../shared-code/rx2modmenu.c"
static volatile int32_t *g_mode = &g_rx2mm_always_on;
enum { REC_USB2, REC_USB1, REC_BOTH };

#define CALL(type, addr) ((type)(uintptr_t)(addr))
#define P32(p, o) (*(volatile uint32_t *)((uintptr_t)(p) + (o)))
#define P8(p, o)  (*(volatile uint8_t *)((uintptr_t)(p) + (o)))
typedef int (*fn1)(void *);
typedef int (*fn2)(void *, int);
typedef int (*fn3)(void *, int, const char *);
typedef int (*prep_fn)(void *, const char *, int);

static uint32_t *g_tramp;
enum { TR_ONREC = 0, TR_PREP = 4, TR_SEND = 8, TR_EXIT = 12, TR_UNLOAD = 16, TR_DONE = 20, TR_WORDS = 24 };
#define TRAMP(type, i) ((type)(g_tramp + (i)))

static volatile int g_primary = 2;      /* the stick rbp's WavWriter records to */

static void *stick(int ch){             /* UsbStorageManager of USB1 / USB2 */
    uint32_t o = P32(G_UIOBJ, 0);
    if (!o || P32(o, 224) < 2 || !P32(o, 216)) return 0;
    return (void *)(uintptr_t)P32(P32(o, 216), (ch - 1) * 4);
}
static void *writer(void){
    uint32_t e = P32(G_ENGINE, 0);
    if (!e || !(e = P32(e, 36))) return 0;
    return (void *)(uintptr_t)P32(e, 108);
}
static int usable(int ch){              /* mounted, a file system rbp supports, writable */
    void *m = stick(ch);
    if (!m || P32(m, M_STATE) != 2 || (P8(m, M_FLAGS) & 4)) return 0;
    return CALL(int (*)(int), FN_CHECKWP)(ch == 2 ? 66 : 67) != 1;
}
static void recdir(int ch, char *out, int n){
    snprintf(out, n, "%s/PIONEER REC", (const char *)stick(ch) + M_MOUNT);
}
/* is this the WavWriter's folder? (a juce::String, 32 bit per character) */
static int writes_to(void *w, const char *dir){
    const uint32_t *t = (const uint32_t *)(uintptr_t)P32(w, W_DIR);
    if (!t) return 0;
    while (*dir && *t == (uint8_t)*dir){ t++; dir++; }
    return *t == 0 && *dir == 0;
}
/* new file REC<num> on a stick: rbp's DB reads it in (Total_MainUsbMessageProc sends this for USB2) */
static void reanalyse(int ch, int num){
    int dev = ch == 2 ? 3 : 2;
    if (num < 1 || CALL(int (*)(int, int), FN_DETECT)(0, dev) != 2) return;
    CALL(int (*)(int, uint32_t, uint32_t, int, int, int, int, int, int, int, int, int), FN_TOTALSEND)
        (1005, P32(TID_DB, 0), P32(TID_TOTAL, 0), dev, 1, num, 0, 0, 0, 0, 0, 0);
}
static void msleep(int ms){ struct timespec t = { ms / 1000, (ms % 1000) * 1000000l }; nanosleep(&t, 0); }

/* ------------------------------------------------------------- the second file, on USB1 */

static struct {
    pthread_mutex_t lock;
    pthread_cond_t  wake;
    volatile int    alive, stop;
    uint8_t        *ring;
    uint32_t        wr, rd;             /* free-running byte counters */
    uint32_t        cut[8]; int ncut;   /* TRACK MARKs: a new file starts at these positions */
    int             num[8];             /* rbp's number of the file that starts there */
    uint32_t        dropped;
    uint8_t         hdr[HDR];
    char            dir[80];
} mir = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER };

typedef struct { int fd, num; uint32_t bytes, synced; long long room; } OutFile;

static int rec_number(const char *s){   /* REC001.WAV -> 1, anything else 0 */
    if (strncmp(s, "REC", 3) || strcasecmp(s + 6, ".WAV")) return 0;
    for (int i = 3; i < 6; i++) if (s[i] < '0' || s[i] > '9') return 0;
    return (s[3] - '0') * 100 + (s[4] - '0') * 10 + (s[5] - '0');
}
static int out_header(OutFile *f){
    uint32_t riff = f->bytes + HDR - 8;
    char d[4];
    memcpy(mir.hdr + 4, &riff, 4);
    memcpy(mir.hdr + HDR - 4, &f->bytes, 4);
    snprintf(d, sizeof d, "%03d", f->num);
    memcpy(mir.hdr + 59, d, 3);         /* INAM "REC001" */
    return pwrite(f->fd, mir.hdr, HDR, 0) == HDR ? 0 : -1;
}
static int out_open(OutFile *f, int num){
    char p[100];
    struct statfs st;
    f->fd = -1; f->bytes = f->synced = 0;
    DIR *d = opendir(mir.dir);
    if (!d){ rtlogf("usb1: no folder %s (%d)", mir.dir, errno); return -1; }
    for (struct dirent *e; (e = readdir(d));){ int k = rec_number(e->d_name); if (k >= num) num = k + 1; }
    closedir(d);
    if (num > 999){ rtlogf("usb1: REC999 reached"); return -1; }
    f->num = num;                       /* the same number as on USB2 unless USB1 is already further */
    if (statfs(mir.dir, &st) != 0 || (f->room = (long long)st.f_bsize * st.f_bavail) < MARGIN){
        rtlogf("usb1: stick full"); return -1; }
    snprintf(p, sizeof p, "%s/RECTMP.WAV", mir.dir);
    f->fd = open(p, O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (f->fd < 0 || out_header(f) != 0 || lseek(f->fd, HDR, SEEK_SET) != HDR){
        rtlogf("usb1: cannot create %s (%d)", p, errno);
        if (f->fd >= 0) close(f->fd);
        f->fd = -1;
        return -1;
    }
    return 0;
}
static void out_close(OutFile *f){
    char a[100], b[100];
    if (f->fd < 0) return;
    int bad = out_header(f) != 0;
    bad |= fsync(f->fd) != 0;
    close(f->fd);
    f->fd = -1;
    snprintf(a, sizeof a, "%s/RECTMP.WAV", mir.dir);
    snprintf(b, sizeof b, "%s/REC%03d.WAV", mir.dir, f->num);
    bad |= rename(a, b) != 0;
    rtlogf("usb1: REC%03d.WAV %s, %u frames", f->num, bad ? "NOT closed cleanly" : "closed", f->bytes / 4);
    if (!bad) reanalyse(1, f->num);
}

static void *mirror_thread(void *arg){
    (void)arg;
    OutFile f;
    int ok;
    pthread_mutex_lock(&mir.lock);
    int num = mir.num[0];
    pthread_mutex_unlock(&mir.lock);
    ok = out_open(&f, num) == 0;
    while (ok){
        pthread_mutex_lock(&mir.lock);
        while (!mir.stop && !mir.ncut && mir.wr - mir.rd < BATCH){
            struct timespec t; clock_gettime(CLOCK_REALTIME, &t); t.tv_sec++;
            pthread_cond_timedwait(&mir.wake, &mir.lock, &t);
            if (*g_mode != REC_BOTH) mir.stop = 1;      /* switched, or the mods were unloaded */
        }
        uint32_t end = mir.ncut ? mir.cut[0] : mir.wr, n = end - mir.rd, off = mir.rd % RING;
        int cut = mir.ncut, stop = mir.stop, next = mir.ncut ? mir.num[0] : 0;
        pthread_mutex_unlock(&mir.lock);
        if (n > RING - off) n = RING - off;
        if (n > BATCH * 4) n = BATCH * 4;
        if (n){
            if ((f.room -= n) < MARGIN){ rtlogf("usb1: stick full"); break; }
            ssize_t k = write(f.fd, mir.ring + off, n);
            if (k != (ssize_t)n){ rtlogf("usb1: write error (%d)", errno); break; }
            f.bytes += n;
            if (out_header(&f) != 0) break;
            if (f.bytes - f.synced >= SYNC){ f.synced = f.bytes; if (fsync(f.fd) != 0){ rtlogf("usb1: write error (%d)", errno); break; } }
            pthread_mutex_lock(&mir.lock);
            mir.rd += n;
            pthread_mutex_unlock(&mir.lock);
        } else if (cut){                /* everything before the TRACK MARK is written */
            out_close(&f);
            pthread_mutex_lock(&mir.lock);
            mir.ncut--;
            memmove(mir.cut, mir.cut + 1, sizeof mir.cut[0] * mir.ncut);
            memmove(mir.num, mir.num + 1, sizeof mir.num[0] * mir.ncut);
            pthread_mutex_unlock(&mir.lock);
            ok = out_open(&f, next) == 0;
        } else if (stop) break;
    }
    if (ok) out_close(&f);
    pthread_mutex_lock(&mir.lock);
    munmap(mir.ring, RING);
    mir.ring = 0;
    if (mir.dropped) rtlogf("usb1: too slow, %u frames missing", mir.dropped / 4);
    mir.alive = 0;
    pthread_mutex_unlock(&mir.lock);
    return 0;
}

/* stop the second file; wait up to `ms` until it is closed */
static void mirror_stop(int ms){
    pthread_mutex_lock(&mir.lock);
    if (mir.alive){ mir.stop = 1; pthread_cond_signal(&mir.wake); }
    pthread_mutex_unlock(&mir.lock);
    for (; ms > 0 && mir.alive; ms -= 10) msleep(10);
}

/* rbp has opened a new file (REC or TRACK MARK); writer thread */
static void mirror_file(void *w){
    if (mir.alive && !mir.stop){
        pthread_mutex_lock(&mir.lock);
        if (mir.alive && mir.ncut < 8){
            mir.cut[mir.ncut] = mir.wr; mir.num[mir.ncut++] = (int)P32(w, W_NUM);
            pthread_cond_signal(&mir.wake);
        }
        pthread_mutex_unlock(&mir.lock);
        return;
    }
    if (*g_mode != REC_BOTH || g_primary != 2) return;
    if (!usable(1)){ rtlogf("rec: USB2 only (USB1 not there or write protected)"); return; }
    mirror_stop(3000);                  /* the previous recording's file is still being closed */
    if (mir.alive){ rtlogf("usb1: still busy with the last file, this one goes to USB2 only"); return; }
    recdir(1, mir.dir, sizeof mir.dir);
    mkdir(mir.dir, 0755);
    uint8_t *ring = mmap(0, RING, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (ring == MAP_FAILED){ rtlogf("usb1: no memory"); return; }
    mir.ring = ring;
    mir.wr = mir.rd = mir.dropped = 0; mir.ncut = 0; mir.stop = 0;
    mir.num[0] = (int)P32(w, W_NUM);
    memcpy(mir.hdr, (const uint8_t *)w + W_HEADER, HDR);
    mir.alive = 1;
    pthread_t t; pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&a, 64 * 1024);
    if (pthread_create(&t, &a, mirror_thread, 0) != 0){ mir.alive = 0; mir.ring = 0; munmap(ring, RING); rtlogf("usb1: no thread"); }
    pthread_attr_destroy(&a);
    if (mir.alive) rtlogf("rec: USB2 and USB1");
}
static void mirror_push(const uint8_t *pcm, uint32_t n){
    pthread_mutex_lock(&mir.lock);
    if (mir.alive && !mir.stop){
        if (RING - (mir.wr - mir.rd) < n) mir.dropped += n;
        else {
            uint32_t off = mir.wr % RING, k = n < RING - off ? n : RING - off;
            memcpy(mir.ring + off, pcm, k);
            memcpy(mir.ring, pcm + k, n - k);
            mir.wr += n;
        }
        if (mir.wr - mir.rd >= BATCH) pthread_cond_signal(&mir.wake);
    }
    pthread_mutex_unlock(&mir.lock);
}

/* ------------------------------------------------------------- hooks: writer thread */

static int hook_create(void *w){
    int r = CALL(fn1, FN_CREATE)(w);
    if (r && P8(w, W_OPEN)) mirror_file(w);
    return r;
}
static int hook_sending(void *w, int frames){
    int r = TRAMP(fn2, TR_SEND)(w, frames);
    if (r && mir.alive && frames > 0) mirror_push((const uint8_t *)(uintptr_t)P32(w, W_PCM), (uint32_t)frames * 4);
    return r;
}
static int hook_recexit(void *w){
    if (mir.alive) mirror_stop(0);
    return TRAMP(fn1, TR_EXIT)(w);
}

/* ------------------------------------------------------------- hooks: UI thread */

/* point the WavWriter at a stick and wait until it has looked at it; 1 = ready to record */
static int prepare(void *w, int ch){
    char dir[80];
    recdir(ch, dir, sizeof dir);
    if (P8(w, W_READY) && writes_to(w, dir)) return 1;
    mkdir(dir, 0755);
    P8(w, W_READY) = 0; P8(w, W_NOSTICK) = 0;
    TRAMP(prep_fn, TR_PREP)(w, dir, 0);
    for (int t = 0; t < 600 && !P8(w, W_READY) && !P8(w, W_NOSTICK); t += 5) msleep(5);
    return P8(w, W_READY);
}

static int hook_onrec(void *self, int on){
    fn2 stock = TRAMP(fn2, TR_ONREC);
    void *w = writer(), *m1 = stick(1);
    int mode = *g_mode;
    if (!on || !w || !m1 || P8(w, W_REC)) return stock(self, on);
    g_primary = 2;
    if (mode != REC_USB1 && usable(2)){
        char d1[80];
        recdir(1, d1, sizeof d1);
        /* USB2: only undo a writer left on USB1; a stick rbp itself refused stays refused */
        if (mode == REC_USB2 && !writes_to(w, d1)) return stock(self, on);
        if (prepare(w, 2) || mode == REC_USB2) return stock(self, on);
    }
    if (mode == REC_USB2 || (mode == REC_BOTH && !usable(1))) return stock(self, on);
    /* USB1: not plugged = nothing happens, write protected or full = rbp's own message */
    g_primary = 1;
    if (P32(m1, M_STATE) == 2){
        if (usable(1)) prepare(w, 1); else TRAMP(prep_fn, TR_PREP)(w, "", 1);
    }
    uint32_t m2 = P32(self, 52);
    P32(self, 52) = (uint32_t)(uintptr_t)m1;
    int r = stock(self, on);
    P32(self, 52) = m2;
    rtlogf("rec: USB1");
    return r;
}

/* USB2 goes while the WavWriter records to USB1: its manager must not stop that recording */
static int hook_recstatus(void){
    uintptr_t ret = (uintptr_t)__builtin_return_address(0);
    void *w = writer();
    if (g_primary == 1 && ret >= MGR_STOP_LO && ret < MGR_STOP_HI) return 0;
    return w ? P8(w, W_REC) : 0;
}

/* a stick was plugged into USB2: not while the WavWriter records to USB1 (hook_recdone catches up) */
static int hook_recprepare(void *w, const char *dir, int wp){
    if (P8(w, W_REC) && g_primary == 1) return 0;
    return TRAMP(prep_fn, TR_PREP)(w, dir, wp);
}

static int g_caution;                   /* rbp's message about a failed recording to USB1 is up */
/* A key press only closes that message. rbp takes it away when USB2 goes; the same for USB1. */
static void uncaution(void){
    if (g_caution) CALL(void (*)(void), FN_UNCAUTION)();
    g_caution = 0;
}

/* USB1 goes (pulled or USB STOP): close its file before the decks are unloaded and it is unmounted */
static int hook_unload(void *m, int deck){
    void *w = writer();
    if (P32(m, M_CHANNEL) == 1 && (unsigned)deck < 2 && P8(m, M_UNLOAD + deck) == 1){
        if (P8(m, M_RECSTOP) == 2) return 0;
        if (g_primary == 1 && w && P8(w, W_REC)){
            P8(m, M_RECSTOP) = 2;
            CALL(fn2, FN_REQREC)(CALL(void *(*)(void), FN_MIXER)(), 0);
            return 0;
        }
        if (mir.alive) mirror_stop(1500);
        uncaution();
    }
    return TRAMP(fn2, TR_UNLOAD)(m, deck);
}

/* m = the USB2 manager; msg 2 started, 3 stopped, 4 TRACK MARK, negative = error */
static int hook_recdone(void *m, int msg, const char *path){
    void *w = writer(), *m1 = stick(1);
    if (g_primary != 1 || !w || !m1) return TRAMP(fn3, TR_DONE)(m, msg, path);
    const char *name = path ? strrchr(path, '/') : 0;
    if (msg == 3 || msg == 4) reanalyse(1, name ? rec_number(name + 1) : 0);
    if (P8(w, W_REC)) return 0;
    g_primary = 2;
    if (msg < 0){ g_caution = 1; if (P32(m1, M_STATE) != 2) uncaution(); }
    if (P8(m1, M_RECSTOP) == 2){
        P8(m1, M_RECSTOP) = 0;
        TRAMP(fn2, TR_UNLOAD)(m1, 0);
        TRAMP(fn2, TR_UNLOAD)(m1, 1);
    }
    uint32_t st = P32(m, M_STATE);
    if (st == 2 && !(P8(m, M_FLAGS) & 4)){      /* back to USB2, as rbp expects it */
        char dir[80];
        int wp = CALL(int (*)(int), FN_CHECKWP)(66) == 1;
        recdir(2, dir, sizeof dir);
        TRAMP(prep_fn, TR_PREP)(w, dir, wp);
    }
    return 0;
}

static const struct { uint32_t fn, w0, w1; int tr; void *hook; } DET[] = {
    { FN_ONREC,   0xe92d45f8u, 0xe1a04000u, TR_ONREC,  (void *)hook_onrec },       /* push {..}; mov r4, r0 */
    { FN_RECPREP, 0xe3520000u, 0xe3a03002u, TR_PREP,   (void *)hook_recprepare },  /* cmp r2, #0; mov r3, #2 */
    { FN_SENDING, 0xeef50b00u, 0xe3110001u, TR_SEND,   (void *)hook_sending },     /* vmov d16, #0.25; tst r1, #1 */
    { FN_RECEXIT, 0xe92d4070u, 0xe1a04000u, TR_EXIT,   (void *)hook_recexit },     /* push {..}; mov r4, r0 */
    { FN_UNLOAD,  0xe0802001u, 0xe92d4010u, TR_UNLOAD, (void *)hook_unload },      /* add r2, r0, r1; push {r4, lr} */
    { FN_RECSTATUS, 0xe92d4070u, 0xe59f408cu, -1,      (void *)hook_recstatus },   /* replaced as a whole */
    { FN_RECDONE, 0xe5903084u, 0xe92d4070u, TR_DONE,   (void *)hook_recdone },     /* ldr r3, [r0, #132]; push {..} */
};
#define N(a) (sizeof(a) / sizeof((a)[0]))

#define MKDIR_STOCK 0xe3590002u          /* cmp r9, #2 */
#define MKDIR_ALL   0xe1590009u          /* cmp r9, r9: USB1 as well */
static Rx2ModSlot *g_slot;
static int g_ok;
__attribute__((constructor))
static void recboth_init(void){
    for (unsigned i = 0; i < N(DET); i++){
        volatile uint32_t *f = (volatile uint32_t *)(uintptr_t)DET[i].fn;
        if (f[0] != DET[i].w0 || f[1] != DET[i].w1){
            rtlogf("recboth: code @%08x is not firmware 1.43's (%08x %08x), not registering", DET[i].fn, f[0], f[1]); return; }
    }
    if (P32(VT_CREATE, 0) != FN_CREATE || P32(ADDR_MKDIR, 0) != MKDIR_STOCK){ rtlogf("recboth: code or vtable is not firmware 1.43's, not registering"); return; }
    g_tramp = mmap(0, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (g_tramp == MAP_FAILED){ rtlogf("recboth: no trampoline page"); return; }
    for (unsigned i = 0; i < N(DET); i++){
        if (DET[i].tr < 0) continue;
        uint32_t *t = g_tramp + DET[i].tr;
        t[0] = DET[i].w0; t[1] = DET[i].w1; t[2] = 0xE51FF004u; t[3] = DET[i].fn + 8;   /* ldr pc,[pc,#-4] */
    }
    __builtin___clear_cache((char *)g_tramp, (char *)(g_tramp + TR_WORDS));
    g_ok = 1;
    static const uint16_t o2[] = { 'U','S','B','2',0 }, o1[] = { 'U','S','B','1',0 }, o12[] = { 'U','S','B','1','+','2',0 };
    static const uint16_t *opts[] = { o2, o1, o12 };
    g_mode = rx2mod_register_opts("MASTER REC", RX2MM_START(REC_BOTH), opts, 3);
    g_slot = g_rx2mm_last;
    if (g_slot){ g_slot->paddr[0] = ADDR_MKDIR; g_slot->pon[0] = MKDIR_ALL; g_slot->poff[0] = MKDIR_STOCK; }
    rx2menu_prepare();
    rx2mm_start_watcher();
    rtlogf("recboth: registered, option %d", (int)*g_mode);
}

static int put(uint32_t addr, uint32_t w0, uint32_t w1, int nw){
    long pg = sysconf(_SC_PAGESIZE);
    void *base = (void *)(uintptr_t)(addr & ~((uint32_t)pg - 1));
    if (mprotect(base, 2 * pg, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) return 1;
    rx2mm_note(addr, nw, 0);
    volatile uint32_t *f = (volatile uint32_t *)(uintptr_t)addr;
    if (nw > 1) f[1] = w1;
    f[0] = w0;
    __builtin___clear_cache((char *)f, (char *)(f + nw));
    mprotect(base, 2 * pg, PROT_READ | PROT_EXEC);
    return 0;
}

__attribute__((visibility("default")))
int recboth_install(void){
    if (!g_ok){ rawlog("[recboth] not firmware 1.43\n"); return -1; }
    int bad = 0;
    for (unsigned i = 0; i < N(DET); i++) bad += put(DET[i].fn, 0xE51FF004u, (uint32_t)(uintptr_t)DET[i].hook, 2);
    bad += put(VT_CREATE, (uint32_t)(uintptr_t)hook_create, 0, 1);
    if (g_slot){ rx2mm_note(ADDR_MKDIR, 1, 0); rx2mm_apply_patches(g_slot); }
    if (bad) rawlog("[recboth] commit FAIL\n");
    if (rx2menu_install() < 0){ rawlog("[recboth] modmenu commit FAIL\n"); bad++; }
    return bad ? -bad : 0;
}
