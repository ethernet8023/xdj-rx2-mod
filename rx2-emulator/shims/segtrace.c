/* segtrace.c — catch rbp's SIGSEGV/SIGABRT and print the faulting PC + return
 * addresses, so we can name the crashing function. LD_PRELOADed into rbp.
 *
 * rbp is ET_EXEC (fixed load addresses) with a full .symtab, so the raw addresses
 * printed here map directly to functions offline (scripts/resolve_syms.py). No gdb
 * needed. The handler uses only async-signal-safe-ish writes.
 */
#define _GNU_SOURCE
#include <signal.h>
#include <ucontext.h>
#include <unistd.h>
#include <execinfo.h>
#include <string.h>
#include <stdint.h>

static void wstr(const char *s){ write(2, s, strlen(s)); }
static void whex(unsigned long v){
    char b[11]; b[0]='0'; b[1]='x';
    for(int i=0;i<8;i++){ int nib=(v>>((7-i)*4))&0xf; b[2+i]= nib<10?('0'+nib):('a'+nib-10); }
    write(2,b,10); write(2," ",1);
}

static void handler(int sig, siginfo_t *si, void *ctx){
    ucontext_t *uc = (ucontext_t*)ctx;
    wstr("\n=== SEGTRACE: signal ");
    { char c = '0'+sig; write(2,&c,1); }
    wstr(" fault_addr="); whex((unsigned long)si->si_addr); wstr("\n");
#if defined(__arm__)
    unsigned long pc = uc->uc_mcontext.arm_pc;
    unsigned long lr = uc->uc_mcontext.arm_lr;
    unsigned long fp = uc->uc_mcontext.arm_fp;
    unsigned long sp = uc->uc_mcontext.arm_sp;
    wstr("PC="); whex(pc);
    wstr("LR="); whex(lr);
    wstr("FP="); whex(fp);
    wstr("SP="); whex(sp); wstr("\n");
#endif
    void *bt[48];
    int n = backtrace(bt, 48);
    wstr("BT:");
    for(int i=0;i<n;i++) whex((unsigned long)bt[i]);
    wstr("\n=== SEGTRACE END ===\n");
    _exit(139);
}

__attribute__((constructor)) static void install(void){
    struct sigaction sa; memset(&sa,0,sizeof sa);
    sa.sa_sigaction = handler;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, 0);
    sigaction(SIGABRT, &sa, 0);
    sigaction(SIGBUS,  &sa, 0);
}
