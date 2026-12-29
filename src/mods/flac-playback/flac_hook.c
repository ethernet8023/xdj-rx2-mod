/* flac_hook.c — make FLAC files playable on the XDJ-RX2 (rbp v1.43).
 *
 * SPDX-License-Identifier: MPL-2.0
 *
 * Routes FLAC through the player's LINEAR PCM path (the one WAV/AIFF use), instead of
 * reimplementing a decoder plugin. dlopen'd INTO the live rbp by the ptrace injector (no
 * restart). Two-phase install identical to the beat-fx-bass-dry mod:
 *   Phase 1 (constructor, siblings running): allocate trampolines only (no code patch).
 *   Phase 2 (exported flac_install(), injector has STOPPED ALL threads): commit prologue
 *     detours + __clear_cache.
 *
 * Detours (rbp v1.43 .symtab, ARM, prologues verified PIC-safe for the 8-byte tramp):
 *   0x0023890c  DBSA_file_type_check(?, wpath)    -> ".FLAC" => 11 (WAV) so the USB FOLDER
 *               browser lists it (the dir scan DBSA_dir_anlz skips a file whose type is -1)
 *   0x00044098  endsWithIgnoreCase(path, suffix)  -> FLAC path tested vs ".wav" => say YES
 *   0x001dd0ec  wav_analyze(ctx, info)            -> FLAC/rejected WAV: title and artist tags
 *   0x00039c28  common::FileReadWav::analyze(StVbrInfo&)       -> if path is FLAC: fill fields
 *   0x000398f0  common::FileReadWav::fileRead(start,Float2*,n) -> if ours: dr_flac -> Float2
 *
 * WHY this works (reverse-engineered on-device v0.2, see DESIGN.md):
 *   - The deck-load path is ReaderImpl::loadFile(StTrackInfo&, type). It does NOT dispatch on
 *     the typecode: it picks the reader by EXTENSION, calling endsWithIgnoreCase(path,".WAV"),
 *     then ".MP3",".AAC",".M4A",".MP4",".AIF",".AIFF". FLAC matches none -> "unsupported"
 *     fallthrough -> E-8395. (DBSA_file_type_check runs ONLY in the media SCAN, not at load,
 *     so hooking it never routed FLAC to a reader — that was the v0/v0.1 dead end.)
 *   - So we hook endsWithIgnoreCase: when a FLAC path is tested against ".wav", return true.
 *     loadFile then takes the WAV branch -> new common::FileReadWav -> fileOpen() copies the
 *     REAL .flac path to this+0x40 -> analyze() runs (our hook) -> dr_flac decodes.
 *   - Every reader implements fileRead(startSample, Float2* out, count): linear, sample-
 *     addressed stereo-float. FLAC decodes straight into that.
 *
 * NOTE: device-unverified v0. See DESIGN.md §6 for the items that need on-hardware iteration
 * (is DBSA the only browse gate; path offset; seek accuracy under scratch; waveform/BPM).
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/mman.h>

#include "thirdparty/dr_flac.h"
#define DR_WAV_NO_STDIO
#include "thirdparty/dr_wav.h"   /* for WAV bit depths the native reader rejects (e.g. 32-bit) */

/* ---- rbp v1.43 target addresses (ET_EXEC: runtime addr == link addr) ---- */
#define ADDR_ENDSWITH       0x00044098u   /* endsWithIgnoreCase(path, suffix) */
#define ADDR_FILE_TYPE      0x0023890cu   /* DBSA_file_type_check(?, const uint16_t *wpath) */
#define FILE_TYPE_WAV       11            /* its codes: MP3 1, AAC 2, MP4 3, M4A 4, WAV 11, AIFF 12,
                                             dir 100, JPEG 200, -1 = not listed */
#define ADDR_WAV_ANALYZE    0x00039c28u
#define ADDR_WAV_FILEREAD   0x000398f0u
#define ADDR_WAV_DTOR_D2    0x00039fd8u   /* ~FileReadWav (base dtor)                 */
#define ADDR_WAV_DTOR_D0    0x0003a054u   /* ~FileReadWav (deleting dtor; NOT via D2) */
#define ADDR_WAV_TAGS       0x001dd0ecu   /* wav_analyze(ctx, info): tags for the FOLDER browser */
#define ADDR_ID3V2_ANALYZE  0x001dc4c8u
#define ADDR_TPS_CONST      0x00039fc0u   /* the +0x28 "double" literal, copied verbatim */

/* ---- FileReadWav object layout (verified against real analyze @0x39c28) ---- */
#define OFF_LENGTH     0x14   /* u32 TOTAL sample-frames = dataSize/(ch*bytesPerSample) <-- the
                                 engine reads track length HERE (v0.4 bug: I wrote it to 0x20;
                                 0x14 stayed 0 -> "0-length track" -> NOW LOADING hang) */
#define OFF_SAMPLERATE 0x18   /* u32 */
#define OFF_CHANNELS   0x1c   /* u16 */
#define OFF_BITS       0x1e   /* u16 */
#define OFF_RATEBITS   0x20   /* u32 = rate * channels * bits (NOT the length) */
#define OFF_TPS        0x28   /* double (copied verbatim from ADDR_TPS_CONST) */
#define OFF_BYTESPS    0x30   /* u16 bytes per sample */
#define OFF_PATH       0x40   /* inline narrow path (StTrackInfo copied here by fileOpen) */

typedef struct { float l, r; } Float2;   /* common::Float2 */

/* ======================= runtime log (to /dev/shm) ====================== */
static int g_rtfd = -2;
static void rt_open(void){ if (g_rtfd == -2) g_rtfd = open("/dev/shm/flac-rt.log",
                           O_WRONLY|O_CREAT|O_APPEND, 0644); }
static void rtlogf(const char *fmt, ...){
    char b[256]; va_list ap; va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b - 1, fmt, ap); va_end(ap);
    if (n < 0) return; if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n] = '\n';
    rt_open();
    if (g_rtfd >= 0 && lseek(g_rtfd, 0, SEEK_END) > 65536) (void)ftruncate(g_rtfd, 0);   /* RAM log stays small */
    if (g_rtfd >= 0) (void)write(g_rtfd, b, n + 1);
}
static void rawlog(const char *s){ (void)write(2, s, strlen(s)); }  /* phase-2, alloc-free */

#include "../shared-code/rx2reg.c"   /* shared registry: patch log + unload watcher */

/* ======================= ARM detour engine (from beat-fx-bass-dry) ========= */
#define ARM_LDR_PC_M4 0xE51FF004u          /* LDR PC,[PC,#-4] ; .word target  (8 bytes) */
static long g_pagesize;

static void *prepare_tramp(uint32_t target){     /* phase 1: allocate only */
    if (!g_pagesize) g_pagesize = sysconf(_SC_PAGESIZE);
    uint32_t *tr = mmap(NULL, 16, PROT_READ|PROT_WRITE|PROT_EXEC,
                        MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    if (tr == MAP_FAILED) return 0;
    memcpy(tr, (void*)(uintptr_t)target, 8);     /* saved prologue (PIC-safe) */
    tr[2] = ARM_LDR_PC_M4;
    tr[3] = target + 8;
    __builtin___clear_cache((char*)tr, (char*)tr + 16);
    return tr;
}
static int commit_detour(uint32_t target, void *hook){   /* phase 2: no alloc, no stdio */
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

/* ======================= per-object FLAC state (side table) ============== */
#define KIND_FLAC 0
#define KIND_WAV  1
typedef struct {
    void        *self;  /* FileReadWav* key; NULL = free slot (published last) */
    int          fd;
    int          kind;  /* KIND_FLAC => use h (dr_flac); KIND_WAV => use w (dr_wav) */
    drflac      *h;
    drwav       *w;
    uint32_t     ch;
    uint32_t     dec;   /* integer decimation factor D (1 = none); src rate = out rate * D.
                           Lets >48 kHz hi-res (e.g. 88.2/96) play by 2:1 downsampling, since
                           the RX2 engine's isSupportedSampleRate only accepts <= 48 kHz. */
    uint64_t     next;  /* next OUTPUT pcm-frame the decoder is positioned at (avoid O(n^2) reseeks) */
    int          err;   /* reading the file failed (stick pulled): silence from now on */
    int          fails; /* short reads in a row */
    uint64_t     end;   /* 0 = unknown, else: no audio from this OUTPUT frame on */
    volatile int lock;  /* 1 = a thread is inside the decoder for this slot (non-reentrant) */
} FlacSlot;
#define NSLOT 16
static FlacSlot g_slot[NSLOT];

static FlacSlot *slot_find(void *self){
    for (int i=0;i<NSLOT;i++) if (g_slot[i].self == self) return &g_slot[i];
    return 0;
}
/* how many readers of ours are alive, for the unload watcher (rx2reg.c) */
static void readers_sync(void){
    int n = 0;
    for (int i=0;i<NSLOT;i++) if (g_slot[i].self) n++;
    if (g_reg) g_reg->readers = n;
}
static void slot_free(FlacSlot *s){
    void *k = s->self; s->self = 0; __sync_synchronize();   /* unpublish first */
    if (s->h)  drflac_close(s->h);
    if (s->w){ drwav_uninit(s->w); free(s->w); }
    if (s->fd >= 0) close(s->fd);
    s->h = 0; s->w = 0; s->fd = -1; s->ch = 0; s->dec = 1; s->next = 0; s->err = 0; s->fails = 0; s->end = 0; s->lock = 0; s->kind = KIND_FLAC; (void)k;
    readers_sync();
}
static FlacSlot *slot_alloc(void *self){
    FlacSlot *s = slot_find(self);                 /* reuse address if it came back */
    if (s) { slot_free(s); return s; }
    for (int i=0;i<NSLOT;i++) if (!g_slot[i].self) return &g_slot[i];
    slot_free(&g_slot[0]); return &g_slot[0];      /* crude evict (v0) */
}

/* ======================= dr_flac I/O over a plain fd ==================== */
static size_t cb_read(void *u, void *buf, size_t n){
    FlacSlot *s = u; int fd = s->fd; size_t done = 0; char *p = buf;
    while (done < n && !s->err){
        ssize_t r = read(fd, p + done, n - done);
        if (r > 0) { done += (size_t)r; continue; }
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) s->err = 1;
        break;                                     /* 0 = EOF, <0 = error */
    }
    return done;
}
static drflac_bool32 cb_seek(void *u, int off, drflac_seek_origin origin){
    int fd = ((FlacSlot*)u)->fd;
    int whence = (origin == DRFLAC_SEEK_CUR) ? SEEK_CUR
               : (origin == DRFLAC_SEEK_END) ? SEEK_END : SEEK_SET;
    return lseek(fd, off, whence) >= 0 ? DRFLAC_TRUE : DRFLAC_FALSE;
}
static drflac_bool32 cb_tell(void *u, drflac_int64 *cursor){
    off_t p = lseek(((FlacSlot*)u)->fd, 0, SEEK_CUR);
    if (p < 0) return DRFLAC_FALSE; *cursor = (drflac_int64)p; return DRFLAC_TRUE;
}
/* dr_wav uses the same fd; cb_read is shared, seek/tell need dr_wav's own enum/types. */
static drwav_bool32 cbw_seek(void *u, int off, drwav_seek_origin origin){
    int fd = ((FlacSlot*)u)->fd;
    int whence = (origin == DRWAV_SEEK_CUR) ? SEEK_CUR
               : (origin == DRWAV_SEEK_END) ? SEEK_END : SEEK_SET;
    return lseek(fd, off, whence) >= 0 ? DRWAV_TRUE : DRWAV_FALSE;
}
static drwav_bool32 cbw_tell(void *u, drwav_int64 *cursor){
    off_t p = lseek(((FlacSlot*)u)->fd, 0, SEEK_CUR);
    if (p < 0) return DRWAV_FALSE; *cursor = (drwav_int64)p; return DRWAV_TRUE;
}

static int ends_with_ci(const char *s, const char *suf){
    size_t ls = strlen(s), lf = strlen(suf);
    if (lf > ls) return 0; s += ls - lf;
    for (; *suf; ++s, ++suf){
        char a = *s, b = *suf;
        if (a>='A'&&a<='Z') a += 32; if (b>='A'&&b<='Z') b += 32;
        if (a != b) return 0;
    }
    return 1;
}

/* ======================= the hooks ====================================== */
typedef int           (*analyze_fn)(void *self, const void *vbr);
typedef unsigned long (*fileread_fn)(void *self, unsigned long start, Float2 *out, unsigned long count);
typedef int           (*endswith_fn)(const char *path, const char *suffix);
typedef void          (*dtor_fn)(void *self);
static analyze_fn  real_analyze   = 0;
static fileread_fn real_fileread  = 0;
static endswith_fn real_endswith  = 0;
static dtor_fn     real_dtor_d2   = 0;
static dtor_fn     real_dtor_d0   = 0;

/* ---- ~FileReadWav: release our side-table slot (close fd + drflac) so a long session can't
 * leak file descriptors/decoders. D0 (deleting) does NOT call D2 here, so both are hooked;
 * slot_find guards against any double-free. Freed BEFORE the real dtor (D0 frees `self`). */
static void flac_release(void *self){
    FlacSlot *s = slot_find(self);
    if (s){ rtlogf("dtor: free FLAC slot %p (fd+decoder closed)", self); slot_free(s); }
}
static void hook_dtor_d2(void *self){ flac_release(self); real_dtor_d2(self); }
static void hook_dtor_d0(void *self){ flac_release(self); real_dtor_d0(self); }

/* ---- endsWithIgnoreCase(path, suffix): make a FLAC path answer YES to the ".wav" test ----
 * loadFile picks the reader by extension; its FIRST test is endsWithIgnoreCase(path,".WAV").
 * We only ever lie in that one case (suffix==".wav" AND path ends .flac/.fla); every other
 * call is passed through unchanged, so nothing else in rbp is affected. */
static int hook_endswith(const char *path, const char *suffix){
    int rc = real_endswith(path, suffix);
    if (!rc && path && suffix && strlen(suffix) == 4 && ends_with_ci(suffix, ".wav")
            && (ends_with_ci(path, ".flac") || ends_with_ci(path, ".fla"))){
        rtlogf("endswith: FLAC '%s' -> treated as .wav (load dispatch)", path);
        return 1;
    }
    return rc;
}

/* ---- DBSA_file_type_check(r0, wpath): the USB folder scan's extension filter ----
 * wpath is UTF-16 (NUL-terminated). The real one reads the last 3-4 code units and returns -1 for
 * anything it doesn't know, and DBSA_dir_anlz then drops the file -> a .flac never shows in the
 * folder browser. We only answer when the real one says -1 AND the name ends in .flac: WAV's code,
 * so the entry is listed and a load takes the WAV reader (whose analyze/fileRead we own). */
typedef int (*filetype_fn)(void *a0, const uint16_t *wpath, void *a2);
static filetype_fn real_filetype = 0;
static int wends_flac(const uint16_t *w){
    static const char suf[] = ".FLAC";
    if (!w) return 0;
    size_t n = 0; while (n < 1024 && w[n]) n++;
    if (n < 6 || n >= 1024) return 0;
    for (int i = 0; i < 5; i++){
        uint16_t c = w[n - 5 + i];
        if (c >= 'a' && c <= 'z') c -= 32;
        if (c != (uint16_t)suf[i]) return 0;
    }
    return 1;
}
static int hook_filetype(void *a0, const uint16_t *wpath, void *a2){
    int rc = real_filetype(a0, wpath, a2);
    if (rc == -1 && wends_flac(wpath)){
        static unsigned long nlog = 0;
        if (nlog++ < 20) rtlogf("file_type_check: .flac -> %d (WAV) for the folder browser", FILE_TYPE_WAV);
        return FILE_TYPE_WAV;
    }
    return rc;
}

/* ---- wav_analyze(ctx, info): title, artist ... of a file browsed in FOLDER ----
 * rbp reads them with a second parser of its own. That one returns -1 for a FLAC and for the WAV
 * formats its player rejects, and the deck title then stays empty: not even the file name is shown.
 * We only step in on -1. ctx: +0 abort flag, +4 FILE *, +36 chunk header size for id3v2_analyze.
 * info (1616 bytes, zeroed by the caller): +0/+4 file size, +8 seconds, +16 audio offset, +70 kbit/s,
 * +74 = 3 and low bits of +76/+77 = 1/5 for WAV, +77 bits 3-5 channels, +78 rate code, +79 one bit per
 * UTF-16 text, texts of 256 bytes at +80 title, +336 album, +592 artist, +848 comment, +1360 genre.
 * A text left empty gets rbp's own default, for the title the file name. */
typedef int (*wavtag_fn)(uint32_t *ctx, uint8_t *info);
typedef int (*id3v2_fn)(uint32_t *ctx, uint8_t *info, uint32_t offset);
static wavtag_fn real_wavtag = 0;
#define TAG_TEXT   127                  /* characters (bytes for RIFF INFO) taken of a text */
#define TAG_BLOCK  65536u               /* a comment block is read up to here (it may hold a picture) */

static uint32_t le32(const uint8_t *b){ return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24; }
static int rd_at(FILE *f, uint32_t pos, void *buf, uint32_t n){
    return fseek(f, (long)pos, SEEK_SET) == 0 && fread(buf, 1, n, f) == n;
}
static void put_utf8(uint8_t *info, unsigned off, uint8_t bit, const uint8_t *s, unsigned n){
    uint8_t *o = info + off; unsigned k = 0;
    if (info[79] & bit) return;                                  /* the first one counts */
    for (unsigned i = 0; i < n && k < TAG_TEXT; ){
        uint32_t c = s[i++], more = c < 0x80 ? 0 : c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
        if (c >= 0x80) c &= 0x3f >> more;
        while (more-- && i < n && (s[i] & 0xc0) == 0x80) c = c << 6 | (s[i++] & 0x3f);
        if (!c) break;
        if (c > 0xffff) c = '?';
        o[2 * k] = (uint8_t)c; o[2 * k + 1] = (uint8_t)(c >> 8); k++;
    }
    if (k){ o[2 * k] = o[2 * k + 1] = 0; info[79] |= bit; }
}
static void read_comments(FILE *f, uint32_t pos, uint32_t len, uint8_t *info){
    static const struct { const char *key; uint16_t off; uint8_t bit; } K[] = {
        { "TITLE=", 80, 2 }, { "ALBUM=", 336, 4 }, { "ARTIST=", 592, 8 }, { "COMMENT=", 848, 16 }, { "GENRE=", 1360, 32 } };
    if (len > TAG_BLOCK) len = TAG_BLOCK;
    uint8_t *b = malloc(len ? len : 1);
    if (!b) return;
    if (fseek(f, (long)pos, SEEK_SET) == 0) len = fread(b, 1, len, f); else len = 0;
    uint32_t p = 4;
    if (len >= 8 && le32(b) <= len - 8){
        p += le32(b); uint32_t left = le32(b + p); p += 4;
        while (left-- && p + 4 <= len){
            uint32_t n = le32(b + p); p += 4;
            if (n > len - p) break;
            for (unsigned i = 0; i < sizeof K / sizeof K[0]; i++){
                unsigned kl = strlen(K[i].key);
                if (n > kl && strncasecmp((const char *)b + p, K[i].key, kl) == 0) put_utf8(info, K[i].off, K[i].bit, b + p + kl, n - kl);
            }
            p += n;
        }
    }
    free(b);
}
static void read_riff_info(FILE *f, uint32_t pos, uint32_t len, uint8_t *info){
    static const struct { const char *key; uint16_t off; } K[] = {
        { "INAM", 80 }, { "IPRD", 336 }, { "IART", 592 }, { "ICMT", 848 }, { "IGNR", 1360 } };
    uint8_t h[8], id[4];
    if (len < 4 || !rd_at(f, pos, id, 4) || memcmp(id, "INFO", 4)) return;
    for (uint32_t p = 4; p + 8 <= len && rd_at(f, pos + p, h, 8); ){
        uint32_t n = le32(h + 4);
        if (n > len - p - 8) return;
        for (unsigned i = 0; i < sizeof K / sizeof K[0]; i++)
            if (!memcmp(h, K[i].key, 4) && !info[K[i].off]) (void)!fread(info + K[i].off, 1, n < TAG_TEXT ? n : TAG_TEXT, f);
        p += 8 + n + (n & 1);
    }
}
static int hook_wavtag(uint32_t *ctx, uint8_t *info){
    int rc = real_wavtag(ctx, info);
    if (rc != -1 || ctx[0] || (info[76] & 15)) return rc;
    FILE *f = (FILE *)(uintptr_t)ctx[1];
    uint8_t h[40];
    uint32_t size, rate = 0, ch = 0, audio = 0, secs = 0, pos;
    long end;
    if (fseek(f, 0, SEEK_END) != 0 || (end = ftell(f)) < 44 || !rd_at(f, 0, h, 12)) return rc;
    size = (uint32_t)end;
    if (!memcmp(h, "fLaC", 4)){
        pos = 4;
        for (int i = 0; i < 128 && pos < size - 4 && rd_at(f, pos, h, 4); i++){
            uint32_t type = h[0] & 127, last = h[0] & 128, len = (uint32_t)h[1] << 16 | h[2] << 8 | h[3];
            if (type == 127 || len > size - pos - 4) return rc;
            if (type == 0 && len >= 34 && rd_at(f, pos + 4, h, 34)){
                rate = (uint32_t)h[10] << 12 | h[11] << 4 | h[12] >> 4; ch = (h[12] >> 1 & 7) + 1;
                uint64_t frames = (uint64_t)(h[13] & 15) << 32 | (uint32_t)h[14] << 24 | h[15] << 16 | h[16] << 8 | h[17];
                if (rate) secs = (uint32_t)((frames + rate - 1) / rate);
            } else if (type == 4) read_comments(f, pos + 4, len, info);
            pos += 4 + len;
            if (last) break;
        }
        audio = pos;
    } else if (!memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4)){
        uint32_t bps = 0;
        pos = 12;
        for (int i = 0; i < 128 && pos < size - 8 && rd_at(f, pos, h, 8); i++){
            uint32_t len = le32(h + 4), left = size - pos - 8, n = len < left ? len : left;
            if (!memcmp(h, "fmt ", 4)){ if (n >= 16 && rd_at(f, pos + 8, h, 16)){ ch = h[2] | h[3] << 8; rate = le32(h + 4); bps = le32(h + 8); } }
            else if (!memcmp(h, "data", 4)){ audio = pos + 8; if (bps) secs = (uint32_t)(((uint64_t)n + bps - 1) / bps); }
            else if (!memcmp(h, "LIST", 4)) read_riff_info(f, pos + 8, n, info);
            else if (!strncasecmp((char *)h, "id3 ", 4)){
                ctx[9] = 11; ((id3v2_fn)(uintptr_t)ADDR_ID3V2_ANALYZE)(ctx, info, pos + 8); ctx[9] = 0;
                if (ctx[0]) return rc;
            }
            if (len >= left) break;
            pos += 8 + len + (len & 1);
        }
    } else return rc;
    if (!rate || !audio || ch < 1 || ch > 2) return rc;
    *(uint32_t *)info = *(uint32_t *)(info + 4) = size;
    *(uint32_t *)(info + 8) = secs; *(uint32_t *)(info + 12) = 0; *(uint32_t *)(info + 16) = audio;
    *(uint16_t *)(info + 70) = secs ? (uint16_t)((uint64_t)size * 8 / secs / 1000) : 0;
    info[74] = 3;
    info[76] = (info[76] & 0xe0) | 1;
    info[77] = (info[77] & 0xc0) | ch << 3 | 5;
    info[78] = (info[78] & 0xf0) | (rate % 48000 == 0 ? 3 : 4);  /* the rate it plays at: 48 or 44.1 kHz */
    rtlogf("tags: %s", (info[79] & 2) || info[80] ? "title found" : "no title, the file name is shown");
    return 0;
}

/* does the engine accept this sample rate? (the same virtual gate the real analyze uses) */
static int rate_ok(void *self, uint32_t rate){
    void **vt = *(void***)self;
    int (*f)(void*, unsigned long) = (int(*)(void*,unsigned long))vt[0x1c/4];
    return f(self, rate);
}
/* The RX2 engine only accepts <= 48 kHz. For a higher source rate, find the smallest integer
 * decimation D (1..4) that lands on an ACCEPTED rate (88.2/96 -> /2 = 44.1/48; 176.4/192 -> /4).
 * Returns the playable out-rate and sets *pD; returns 0 if nothing works (truly unsupported). */
static uint32_t pick_rate(void *self, uint32_t rate, uint32_t *pD){
    for (uint32_t D = 1; D <= 4; D++){
        if (rate % D) continue;
        uint32_t rr = rate / D;
        if (rate_ok(self, rr)){ *pD = D; return rr; }
    }
    *pD = 1; return 0;
}
/* fill the object fields exactly like the real WAV analyze does for a 16-bit stereo PCM track
 * (we always deliver interleaved stereo float via fileRead, so bits=16/bytesPerSample=2). */
static void wav_set_fields(void *self, uint32_t rate, uint64_t frames){
    *(uint32_t*)((char*)self + OFF_LENGTH)     = (uint32_t)frames;   /* total sample-frames */
    *(uint32_t*)((char*)self + OFF_SAMPLERATE) = rate;
    *(uint16_t*)((char*)self + OFF_CHANNELS)   = 2;
    *(uint16_t*)((char*)self + OFF_BITS)       = 16;
    *(uint32_t*)((char*)self + OFF_RATEBITS)   = rate * 2 * 16;
    *(uint16_t*)((char*)self + OFF_BYTESPS)    = 2;
    memcpy((char*)self + OFF_TPS, (void*)(uintptr_t)ADDR_TPS_CONST, 8);
}

/* ---- FileReadWav::analyze ----
 * FLAC paths: decode via dr_flac. Real .wav: let the native reader try first; it only accepts
 * 16/24-bit PCM, so for the bit depths it REJECTS (e.g. 32-bit int/float) we take over with
 * dr_wav. 16/24-bit stays 100% native. */
static int hook_analyze(void *self, const void *vbr){
    const char *path = (const char*)self + OFF_PATH;
    { char sn[72]; int i; for (i=0;i<71 && path[i];i++){ char c=path[i]; sn[i]=(c>=32&&c<127)?c:'.'; }
      sn[i]=0; rtlogf("analyze enter: path=\"%s\"", sn); }

    int is_flac = (path[0]=='/' && (ends_with_ci(path, ".flac") || ends_with_ci(path, ".fla")));
    int is_wav  = (path[0]=='/' && (ends_with_ci(path, ".wav")  || ends_with_ci(path, ".wave")));

    /* ===== real .wav: native first; only step in if the native reader rejects it ===== */
    if (is_wav){
        int rrc = real_analyze(self, vbr);
        if (rrc){ return rrc; }                          /* native handled (16/24-bit) */
        int fd = open(path, O_RDONLY);
        if (fd < 0){ rtlogf("analyze: WAV open FAIL %s", path); return 0; }
        FlacSlot *s = slot_alloc(self);
        s->fd = fd; s->kind = KIND_WAV; s->h = 0; s->w = 0; s->ch = 0; s->next = 0; s->lock = 0;
        drwav *w = (drwav*)malloc(sizeof(drwav));
        if (!w || !drwav_init(w, cb_read, cbw_seek, cbw_tell, s, NULL)){
            rtlogf("analyze: drwav_init FAIL %s", path); if (w) free(w); slot_free(s); return 0; }
        uint32_t rate = w->sampleRate, ch = w->channels; uint64_t frames = w->totalPCMFrameCount;
        unsigned bits = w->bitsPerSample;
        if (ch < 1 || ch > 2){ rtlogf("analyze: WAV ch=%u unsupported %s", ch, path); drwav_uninit(w); free(w); slot_free(s); return 0; }
        uint32_t D, out_rate = pick_rate(self, rate, &D);
        if (!out_rate){ rtlogf("analyze: WAV rate %u rejected %s", rate, path); drwav_uninit(w); free(w); slot_free(s); return 0; }
        wav_set_fields(self, out_rate, frames / D);
        s->w = w; s->ch = ch; s->dec = D; s->next = 0; s->lock = 0;
        __sync_synchronize(); s->self = self;            /* publish last */
        readers_sync();
        if (D > 1) rtlogf("analyze: WAV(%u-bit) %u->%u Hz (1/%u) via dr_wav ok ch=%u frames=%llu %s",
                          bits, rate, out_rate, D, ch, (unsigned long long)(frames / D), path);
        else       rtlogf("analyze: WAV(%u-bit) via dr_wav ok rate=%u ch=%u frames=%llu %s",
                          bits, rate, ch, (unsigned long long)frames, path);
        return 1;
    }

    if (!is_flac) return real_analyze(self, vbr);        /* mp3/aac/etc -> native */

    /* ===== FLAC ===== dr_flac KEEPS pUserData for every later read -> use the PERSISTENT slot. */
    int fd = open(path, O_RDONLY);
    if (fd < 0){ rtlogf("analyze: open FAIL %s", path); return real_analyze(self, vbr); }
    FlacSlot *s = slot_alloc(self);
    s->fd = fd; s->kind = KIND_FLAC; s->h = 0; s->w = 0; s->ch = 0; s->next = 0; s->lock = 0;

    drflac *h = drflac_open(cb_read, cb_seek, cb_tell, s, NULL);
    if (!h){ rtlogf("analyze: drflac_open FAIL %s", path); slot_free(s); return real_analyze(self, vbr); }

    uint32_t rate = h->sampleRate, ch = h->channels;
    uint64_t frames = h->totalPCMFrameCount;
    if (ch < 1 || ch > 2){ rtlogf("analyze: unsupported ch=%u %s", ch, path); drflac_close(h); slot_free(s); return 0; }
    uint32_t D, out_rate = pick_rate(self, rate, &D);
    if (!out_rate){ rtlogf("analyze: rate %u rejected %s", rate, path); drflac_close(h); slot_free(s); return 0; }

    wav_set_fields(self, out_rate, frames / D);
    s->h = h; s->ch = ch; s->dec = D; s->next = 0; s->lock = 0;   /* decoder sits at frame 0 */
    __sync_synchronize(); s->self = self;             /* publish last (fd was set before open) */
    readers_sync();
    if (D > 1) rtlogf("analyze: FLAC %u->%u Hz (1/%u) ok ch=%u frames=%llu %s",
                      rate, out_rate, D, ch, (unsigned long long)(frames / D), path);
    else       rtlogf("analyze: FLAC ok rate=%u ch=%u frames=%llu %s", rate, ch, (unsigned long long)frames, path);
    return 1;
}

/* ---- FileReadWav::fileRead: decode FLAC -> Float2 ----
 * The engine calls this virtually, sequentially, in small chunks (the real WAV impl caps at
 * 512 frames/iter) and does NOT use the return value as a frame count (its error path returns
 * the buffer pointer). So we just fill `out` with `count` frames from `start`, zero-pad at EOF.
 *
 * CRITICAL (v0.3 hang fix): dr_flac has no usable seektable here, so drflac_seek_to_pcm_frame
 * decodes forward from the start. Seeking on EVERY call made sequential reads O(n^2) -> the
 * waveform/overview scan over ~8.6M frames never finished ("NOW LOADING" forever, worker wedged).
 * We track the decoder position (s->next) and only seek on a real jump (scratch/loop/cue). */
#define CHUNK 512
static unsigned long hook_fileread(void *self, unsigned long start, Float2 *out, unsigned long count){
    FlacSlot *s = slot_find(self);
    if (!s) return real_fileread(self, start, out, count);
    if (!out || count == 0) return 0;

    static unsigned long g_frn = 0;
    unsigned long n = __sync_fetch_and_add(&g_frn, 1);
    int log_this = (n < 6) || (n % 50000 == 0);
    if (log_this) rtlogf("fileRead enter #%lu start=%lu count=%lu next=%llu",
                         n, start, count, (unsigned long long)s->next);

    /* The drflac handle is a single non-reentrant stream. If two threads (e.g. overview scan +
     * realtime audio) race into it, its bit-reader corrupts and can spin forever. Guard it; a
     * contended call returns silence instead of blocking/corrupting (never a hang). */
    if (__sync_lock_test_and_set(&s->lock, 1)){
        for (unsigned long i=0;i<count;i++){ out[i].l=0.f; out[i].r=0.f; }
        if (log_this) rtlogf("fileRead #%lu BUSY->silence start=%lu count=%lu", n, start, count);
        return count;
    }

    /* Nothing can be read here any more: no seek. Without this, every further block of a track whose
     * stick was pulled made dr_flac decode again from the start of the file (what is still cached),
     * on a real-time thread: the whole player froze. */
    if (s->err || (s->end && start >= s->end)){
        for (unsigned long i=0;i<count;i++){ out[i].l=0.f; out[i].r=0.f; }
        __sync_lock_release(&s->lock);
        return count;
    }

    /* positions (start, s->next) are in OUTPUT frames; the decoder runs at D input frames per
     * output frame. For D>1 we average each group of D input frames (a cheap 2-tap/4-tap
     * anti-alias) and emit one output frame -> an integer 2:1 / 4:1 downsample. */
    unsigned long D = s->dec ? s->dec : 1;
    int did_seek = 0;
    if (start != s->next){
        unsigned long long in_pos = (unsigned long long)start * D;
        int found = s->kind == KIND_WAV ? (int)drwav_seek_to_pcm_frame(s->w, (drwav_uint64)in_pos)
                                        : (int)drflac_seek_to_pcm_frame(s->h, (drflac_uint64)in_pos);
        if (!found){                        /* a cut-off or damaged file: nothing to hear from here on */
            s->next = ~(uint64_t)0;         /* the decoder stands anywhere: the next read seeks again */
            if (!s->end || start < s->end) s->end = start ? start : 1;
            for (unsigned long i=0;i<count;i++){ out[i].l=0.f; out[i].r=0.f; }
            rtlogf("fileRead: frame %lu cannot be reached (%s), silent from there", start, s->err ? "reading failed" : "file ends early");
            __sync_lock_release(&s->lock);
            return count;
        }
        s->next = start; did_seek = 1;
    }

    float tmp[CHUNK * 2];
    unsigned long ch = s->ch, done = 0;
    const float inv_d = 1.0f / (float)D;
    while (done < count){
        unsigned long in_want = (count - done) * D;
        if (in_want > CHUNK) in_want = CHUNK - (CHUNK % D);   /* keep a whole number of groups */
        unsigned long got_in = (s->kind == KIND_WAV)
            ? (unsigned long)drwav_read_pcm_frames_f32(s->w, in_want, tmp)
            : (unsigned long)drflac_read_pcm_frames_f32(s->h, in_want, tmp);
        unsigned long got_out = got_in / D;
        if (D == 1 && ch == 2){                              /* the common case: a plain copy */
            memcpy(out + done, tmp, got_out * sizeof(Float2));
        } else if (D == 1){                                  /* mono: both sides */
            for (unsigned long o = 0; o < got_out; o++){ float v = tmp[o * ch]; out[done + o].l = v; out[done + o].r = ch > 1 ? tmp[o * ch + 1] : v; }
        } else for (unsigned long o = 0; o < got_out; o++){
            float l = 0.f, r = 0.f;
            for (unsigned long k = 0; k < D; k++){
                unsigned long idx = (o * D + k) * ch;
                l += tmp[idx + 0];
                r += tmp[idx + (ch > 1 ? 1 : 0)];
            }
            out[done + o].l = l * inv_d;                     /* 1/D: 0.5 or 0.25, exact */
            out[done + o].r = r * inv_d;
        }
        done    += got_out;
        s->next += (uint64_t)got_out;
        if (got_in < in_want) break;                         /* EOF */
    }
    for (unsigned long i = done; i < count; i++){ out[i].l = 0.f; out[i].r = 0.f; }  /* pad */
    if (done == count) s->fails = 0;
    else if (++s->fails >= 3){ s->end = start ? start : 1; s->fails = 0; }   /* the end, or a damaged file */
    if (s->err) rtlogf("fileRead: reading failed at frame %lu, the rest is silent", start);

    __sync_lock_release(&s->lock);
    if (log_this) rtlogf("fileRead #%lu start=%lu count=%lu seek=%d got=%lu", n, start, count, did_seek, done);
    return count;
}

/* ======================= self-test (phase 1) ============================ */
static int (*real_dummy)(int) = 0;
static __attribute__((noinline)) int dummy_target(int x){ __asm__ volatile(""); return x + 1; }
static int hook_dummy(int x){ return real_dummy(x) * 100; }
static int (*volatile dummy_entry)(int) = &dummy_target;

/* ======================= detour table =================================== */
/* group 1 = reader detours: on unload they stay until no deck holds a FLAC/WAV of ours */
struct det { uint32_t addr; void *hook; void **realp; const char *name; int group; };
static struct det g_dets[] = {
    { ADDR_FILE_TYPE,   (void*)&hook_filetype, (void**)&real_filetype, "filetype", 0 },
    { ADDR_ENDSWITH,    (void*)&hook_endswith, (void**)&real_endswith, "endswith", 0 },
    { ADDR_WAV_TAGS,    (void*)&hook_wavtag,   (void**)&real_wavtag,   "wavtag",   0 },
    { ADDR_WAV_ANALYZE, (void*)&hook_analyze,  (void**)&real_analyze,  "analyze",  1 },
    { ADDR_WAV_FILEREAD,(void*)&hook_fileread, (void**)&real_fileread, "fileRead", 1 },
    { ADDR_WAV_DTOR_D2, (void*)&hook_dtor_d2,  (void**)&real_dtor_d2,  "dtorD2",   1 },
    { ADDR_WAV_DTOR_D0, (void*)&hook_dtor_d0,  (void**)&real_dtor_d0,  "dtorD0",   1 },
};
#define NDET ((int)(sizeof g_dets / sizeof g_dets[0]))

/* ======================= phase-1 constructor ============================ */
__attribute__((constructor))
static void flac_init(void){
    for (int i=0;i<NSLOT;i++){ g_slot[i].self = 0; g_slot[i].fd = -1; }
    rtlogf("init(phase1): FLAC-playback, instrumenting %d detours (dr_flac %s)",
           NDET, DRFLAC_VERSION_STRING);

    void *dtr = prepare_tramp((uint32_t)(uintptr_t)&dummy_target);
    if (dtr && commit_detour((uint32_t)(uintptr_t)&dummy_target, (void*)&hook_dummy) == 0){
        real_dummy = (int(*)(int))dtr; int got = dummy_entry(5);
        rtlogf("SELFTEST %s (dummy_target(5)=%d want 600)", got==600?"PASS":"FAIL", got);
    } else rtlogf("SELFTEST prepare/commit failed");

    for (int i=0;i<NDET;i++){
        *g_dets[i].realp = prepare_tramp(g_dets[i].addr);
        rtlogf("prep %-8s @0x%08x tramp=%p", g_dets[i].name, g_dets[i].addr, *g_dets[i].realp);
    }
    rx2mm_start_watcher();
}

/* ======================= phase-2 entry (injector, all threads stopped) ==== */
__attribute__((visibility("default")))
int flac_install(void){
    int bad = 0;
    if (g_reg) g_reg->installs++;            /* a pending unload of the reader hooks stops */
    for (int i=0;i<NDET;i++){
        if (!*g_dets[i].realp){ rawlog("[flac] install: missing tramp\n"); bad++; continue; }
        rx2mm_note(g_dets[i].addr, 2, g_dets[i].group);
        if (commit_detour(g_dets[i].addr, g_dets[i].hook) != 0){
            rawlog("[flac] install: commit FAIL\n"); bad++;
        } else rawlog("[flac] install: commit OK\n");
    }
    return bad ? -bad : 0;
}
