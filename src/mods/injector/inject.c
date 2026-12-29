/* inject.c — attach to the ALREADY-RUNNING rbp and dlopen a shared object into it,
 * WITHOUT restarting the process. This sidesteps the RX2's fatal rbp-restart freeze
 * (the relaunched player cannot re-init the GPU/display): rbp keeps running, we only
 * add our library to it in place.
 *
 * Technique (standard ptrace + __libc_dlopen_mode call injection, ARM EABI, glibc 2.13):
 *   1. PTRACE_ATTACH to rbp, save its registers.
 *   2. Find rbp's libc base from /proc/<pid>/maps; a libc function in the target is at
 *      target_libc_base + (its offset inside the device libc file). The device libc is
 *      byte-identical to our sysroot copy (both are the decrypted firmware's rootfs.cramfs
 *      libc-2.13.so), so these offsets are exact. We bake them in rather than dlsym (dlsym
 *      would drag in GLIBC_2.34): libdl dlopen @0xae4, dlerror @0xe5c; libc getpid @0x9467c (fw 1.43).
 *      We call libdl's PUBLIC dlopen (the exact function that loads this .so standalone),
 *      not libc's __libc_dlopen_mode, and on a clean NULL we inject dlerror() to log why.
 *   3. Poke the .so path onto rbp's stack, set r0=path, r1=mode, lr=0, pc=func, then CONT.
 *      The call runs IN rbp; lr=0 makes it "return" to 0 -> SIGSEGV at pc=0, which we catch
 *      to regain control. Read r0 (the return value), restore the saved regs, DETACH.
 *
 * This build is SELF-DIAGNOSING (hardware iterations are expensive): it first injects a
 * trivial getpid() and checks the return equals rbp's pid — that proves the whole
 * call-injection ABI (register/stack setup, trap, return capture) works on the real
 * device. Only then does it inject __libc_dlopen_mode, logging for each attempt the stop
 * signal + faulting PC (so a clean "loader returned NULL" is distinguishable from a crash
 * mid-call) and retrying a clean NULL a few times (handles a transient loader/alloc state
 * from interrupting the live process at an arbitrary instant).
 *
 * Usage: inject <pid> </abs/path/to/lib.so>
 * Exit:  0 ok (handle non-NULL), 2 dlopen returned NULL every attempt,
 *        3-9 ptrace/setup errors, 10 call-ABI self-test (getpid) failed.
 * Build: STATIC (needs none of the device libc at runtime, dodges glibc symbol versioning):
 *     arm-linux-gnueabi-gcc -static -O2 -o inject inject.c
 *   then patch the ELF NT_GNU_ABI_TAG min-kernel down to 2.6.16 (device kernel is 3.0;
 *   a static binary otherwise declares GNU/Linux 3.2.0 and aborts "kernel too old").
 */
#ifndef DLOPEN_OFFSET
#define DLOPEN_OFFSET 0xae4u          /* PUBLIC dlopen offset in device libdl-2.13.so (GLIBC_2.4) */
#endif
#ifndef DLERROR_OFFSET
#define DLERROR_OFFSET 0xe5cu         /* dlerror offset in device libdl-2.13.so */
#endif
#ifndef GETPID_OFFSET
#define GETPID_OFFSET 0x9467cu        /* getpid offset in libc — used only to self-test the call ABI */
#endif
#ifndef DLOPEN_MODE
#define DLOPEN_MODE 0x00000002        /* RTLD_NOW */
#endif
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <dirent.h>
#include <sys/ptrace.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/user.h>
#ifndef __WALL
#define __WALL 0x40000000
#endif

/* ARM pt_regs: 18 words. Indices we need. */
#define R_ARG0 0
#define R_ARG1 1
#define R_SP   13
#define R_LR   14
#define R_PC   15
#define R_CPSR 16
#define CPSR_T 0x20u              /* Thumb state bit */

struct pt_regs { unsigned long uregs[18]; };

static unsigned long find_lib_base(pid_t pid, const char *needle){
    char path[64]; snprintf(path, sizeof path, "/proc/%d/maps", (int)pid);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[512]; unsigned long base = 0;
    while (fgets(line, sizeof line, f)){
        if (strstr(line, needle)){
            base = strtoul(line, 0, 16);   /* first field = start addr */
            break;
        }
    }
    fclose(f);
    return base;
}

static int poke_mem(pid_t pid, unsigned long addr, const void *buf, size_t len){
    const unsigned long *w = (const unsigned long*)buf;
    size_t words = (len + sizeof(long) - 1) / sizeof(long);
    for (size_t i = 0; i < words; i++){
        if (ptrace(PTRACE_POKEDATA, pid, (void*)(addr + i*sizeof(long)), (void*)w[i]) < 0)
            return -1;
    }
    return 0;
}

static unsigned long peek_word(pid_t pid, unsigned long addr){
    errno = 0;
    return (unsigned long)ptrace(PTRACE_PEEKDATA, pid, (void*)addr, 0);
}

/* read a NUL-terminated string out of the target, word by word */
static void read_cstr(pid_t pid, unsigned long addr, char *out, size_t max){
    size_t i = 0;
    if (!addr){ if (max) out[0] = 0; return; }
    while (i + 4 <= max){
        errno = 0;
        unsigned long w = (unsigned long)ptrace(PTRACE_PEEKDATA, pid, (void*)(addr + i), 0);
        if (errno){ break; }
        for (int b = 0; b < 4 && i < max - 1; b++, i++){
            char c = (char)((w >> (8*b)) & 0xff);
            out[i] = c;
            if (!c){ return; }
        }
    }
    out[i < max ? i : max - 1] = 0;
}

/* One injected call. Builds registers from *tmpl, puts the call on the stack top at
 * straddr, runs func(a0,a1), traps on return. Fills *ret with r0 and the stop details.
 * Returns 0 if the stop was a clean return-to-0 trap (SIGSEGV at pc 0), -1 if it crashed
 * somewhere else inside the call (ret->retval is then not a real return value). */
struct callresult { unsigned long retval; int stopsig; unsigned long faultpc; };
static int remote_call(pid_t pid, const struct pt_regs *tmpl, unsigned long func,
                       unsigned long a0, unsigned long a1, unsigned long straddr,
                       struct callresult *ret){
    struct pt_regs regs = *tmpl;
    regs.uregs[R_ARG0] = a0;
    regs.uregs[R_ARG1] = a1;
    regs.uregs[R_SP]   = straddr & ~0x7ul;
    regs.uregs[R_LR]   = 0;                 /* return to 0 -> SIGSEGV we catch */
    if (func & 1){                          /* thumb entry */
        regs.uregs[R_PC]   = func & ~1ul;
        regs.uregs[R_CPSR] = tmpl->uregs[R_CPSR] | CPSR_T;
    } else {
        regs.uregs[R_PC]   = func;
        regs.uregs[R_CPSR] = tmpl->uregs[R_CPSR] & ~CPSR_T;
    }
    memset(ret, 0, sizeof *ret);
    if (ptrace(PTRACE_SETREGS, pid, 0, &regs) < 0){ perror("SETREGS"); return -1; }
    if (ptrace(PTRACE_CONT,    pid, 0, 0)     < 0){ perror("CONT");    return -1; }
    int st; waitpid(pid, &st, 0);
    if (!WIFSTOPPED(st)){ ret->stopsig = -1; return -1; }
    ret->stopsig = WSTOPSIG(st);
    struct pt_regs r2;
    if (ptrace(PTRACE_GETREGS, pid, 0, &r2) == 0){
        ret->retval  = r2.uregs[R_ARG0];
        ret->faultpc = r2.uregs[R_PC];
    }
    /* clean return == we trapped BECAUSE lr=0 sent pc to 0 */
    return (ret->stopsig == SIGSEGV && ret->faultpc == 0) ? 0 : -1;
}

/* Stop every thread of the group EXCEPT `main_pid` (already ptrace-stopped). Fills tids[]
 * with the ones we attached; returns their count. Used so phase-2 code patching never runs
 * while another thread executes. */
static int stop_siblings(pid_t main_pid, pid_t *tids, int max){
    char dir[64]; snprintf(dir, sizeof dir, "/proc/%d/task", (int)main_pid);
    DIR *d = opendir(dir); if (!d) return 0;
    struct dirent *e; int n = 0;
    while ((e = readdir(d)) && n < max){
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        pid_t tid = (pid_t)atoi(e->d_name);
        if (tid == main_pid) continue;
        if (ptrace(PTRACE_ATTACH, tid, 0, 0) < 0) continue;  /* may have just exited */
        tids[n++] = tid;
    }
    closedir(d);
    /* wait only once all have their stop signal: the audio thread (top real-time priority) can keep
     * a CPU to itself, and a thread below it there would never get to stop while audio still runs */
    for (int i = 0; i < n; i++){ int st; waitpid(tids[i], &st, __WALL); }
    return n;
}
static void resume_siblings(pid_t *tids, int n){
    for (int i = 0; i < n; i++) ptrace(PTRACE_DETACH, tids[i], 0, 0);
}

int main(int argc, char **argv){
    if (argc < 3){ fprintf(stderr, "usage: %s <pid> <abs-so-path> [install_off_hex]\n", argv[0]); return 9; }
    pid_t pid = (pid_t)atoi(argv[1]);
    const char *so = argv[2];
    /* optional: offset of an exported alloc-free init fn in the .so, called with ALL threads
     * stopped after load (phase 2). 0/absent = just dlopen (stage-1 probe). */
    unsigned long install_off = (argc > 3) ? strtoul(argv[3], 0, 16) : 0;
    size_t solen = strlen(so) + 1;

    /* libc: only for the getpid ABI self-test. libdl: the real dlopen + dlerror. */
    unsigned long t_libc = find_lib_base(pid, "libc-2.13.so");
    if (!t_libc) t_libc = find_lib_base(pid, "libc.so.6");
    unsigned long t_libdl = find_lib_base(pid, "libdl-2.13.so");
    if (!t_libdl) t_libdl = find_lib_base(pid, "libdl.so.2");
    if (!t_libc || !t_libdl){
        fprintf(stderr, "inject: base not found (libc=0x%lx libdl=0x%lx)\n", t_libc, t_libdl); return 8; }
    unsigned long t_dlopen  = t_libdl + (unsigned long)DLOPEN_OFFSET;   /* PUBLIC dlopen */
    unsigned long t_dlerror = t_libdl + (unsigned long)DLERROR_OFFSET;
    unsigned long t_getpid  = t_libc  + (unsigned long)GETPID_OFFSET;
    fprintf(stderr, "inject: libc=0x%lx libdl=0x%lx dlopen=0x%lx dlerror=0x%lx getpid=0x%lx mode=0x%x\n",
            t_libc, t_libdl, t_dlopen, t_dlerror, t_getpid, (unsigned)DLOPEN_MODE);

    if (ptrace(PTRACE_ATTACH, pid, 0, 0) < 0){ perror("ATTACH"); return 3; }
    int st; waitpid(pid, &st, 0);

    struct pt_regs saved;
    if (ptrace(PTRACE_GETREGS, pid, 0, &saved) < 0){
        perror("GETREGS"); ptrace(PTRACE_DETACH,pid,0,0); return 4; }

    /* stash the .so path on the stack, below sp, 8-byte aligned; read it back to confirm */
    unsigned long sp = saved.uregs[R_SP];
    unsigned long straddr = (sp - solen - 16) & ~0x7ul;
    if (poke_mem(pid, straddr, so, solen) < 0){
        perror("POKE str"); ptrace(PTRACE_SETREGS,pid,0,&saved); ptrace(PTRACE_DETACH,pid,0,0); return 5; }
    char back[64]; read_cstr(pid, straddr, back, sizeof back);
    fprintf(stderr, "inject: path@0x%lx = '%s'\n", straddr, back);

    /* --- Stage A: prove the call-injection ABI on real hardware with getpid() --- */
    struct callresult r;
    if (remote_call(pid, &saved, t_getpid, 0, 0, straddr, &r) == 0 && r.retval == (unsigned long)pid){
        fprintf(stderr, "inject: ABI self-test OK — injected getpid()=%lu == pid %d\n", r.retval, (int)pid);
    } else {
        fprintf(stderr, "inject: ABI self-test FAILED — getpid ret=%lu sig=%d faultpc=0x%lx (expected %d)\n",
                r.retval, r.stopsig, r.faultpc, (int)pid);
        ptrace(PTRACE_SETREGS, pid, 0, &saved); ptrace(PTRACE_DETACH, pid, 0, 0);
        return 10;
    }

    /* --- Stage B: inject the PUBLIC dlopen (the exact function proven to load this .so
     *     standalone). If it still returns NULL, inject dlerror() and read the reason. --- */
    unsigned long handle = 0;
    int clean = remote_call(pid, &saved, t_dlopen, straddr, (unsigned long)DLOPEN_MODE, straddr, &r);
    fprintf(stderr, "inject: dlopen ret=0x%lx sig=%d faultpc=0x%lx (%s)\n",
            r.retval, r.stopsig, r.faultpc, clean==0 ? "clean return" : "CRASHED mid-call");
    if (clean == 0 && r.retval){
        handle = r.retval;
    } else if (clean == 0){
        /* clean NULL — ask the target WHY via dlerror() (same thread, error still set) */
        struct callresult e;
        if (remote_call(pid, &saved, t_dlerror, 0, 0, straddr, &e) == 0 && e.retval){
            char msg[256]; read_cstr(pid, e.retval, msg, sizeof msg);
            fprintf(stderr, "inject: dlerror() = \"%s\"\n", msg);
        } else {
            fprintf(stderr, "inject: dlerror() gave no string (ret=0x%lx sig=%d)\n", e.retval, e.stopsig);
        }
    }

    int install_rc = 0;
    if (handle && install_off){
        /* --- Phase 2: run the .so's alloc-free install fn with ALL threads STOPPED, so the
         *     live prologue patches are never half-executed by the audio/UI thread. --- */
        /* basename of the .so, to find its load base in the target's maps */
        const char *bn = strrchr(so, '/'); bn = bn ? bn + 1 : so;
        unsigned long t_lib = find_lib_base(pid, bn);
        if (!t_lib){
            fprintf(stderr, "inject: phase2 ABORT — .so base not found in maps (bn=%s)\n", bn);
            install_rc = -1;
        } else {
            unsigned long t_install = t_lib + install_off;
            pid_t tids[256]; int nt = stop_siblings(pid, tids, 256);
            fprintf(stderr, "inject: phase2 lib=0x%lx fx_install=0x%lx; stopped %d sibling thread(s)\n",
                    t_lib, t_install, nt);
            struct callresult ir;
            int c = remote_call(pid, &saved, t_install, 0, 0, straddr, &ir);
            resume_siblings(tids, nt);
            if (c == 0){
                install_rc = (int)ir.retval;
                fprintf(stderr, "inject: fx_install() returned %d (0=both detours committed)\n", install_rc);
            } else {
                fprintf(stderr, "inject: fx_install CRASHED (sig=%d faultpc=0x%lx)\n", ir.stopsig, ir.faultpc);
                install_rc = -2;
            }
        }
    }

    /* restore rbp exactly and let it carry on */
    ptrace(PTRACE_SETREGS, pid, 0, &saved);
    ptrace(PTRACE_DETACH, pid, 0, 0);

    if (!handle){ fprintf(stderr, "inject: dlopen returned NULL (lib load failed in target)\n"); return 2; }
    fprintf(stderr, "inject: dlopen handle=0x%lx OK\n", handle);
    if (install_off && install_rc != 0){ fprintf(stderr, "inject: phase2 install failed rc=%d\n", install_rc); return 11; }
    return 0;
}
