/* probe.c — the smallest possible injected payload. Its only job: prove that a library
 * was dlopen'd INTO the already-running rbp (no restart) and its constructor ran, WITHOUT
 * touching rbp's code, audio, or the GPU. If rbp keeps playing normally after injection
 * and this marker appears, live injection works and we can graduate to the real hook.
 *
 * It writes a marker file in RAM and, if a known runtime dir exists, a copy the loader can
 * harvest to the stick. It does NOTHING else — no detour, no mprotect, no signals. */
#define _GNU_SOURCE
#include <stdio.h>
#include <unistd.h>
#include <time.h>

__attribute__((constructor))
static void probe_init(void){
    FILE *f = fopen("/tmp/rx2-fxlowband/probe-ran.txt", "w");
    if (f){
        fprintf(f, "probe loaded into rbp pid=%d at t=%ld — live injection WORKS, rbp not restarted\n",
                (int)getpid(), (long)time(0));
        fclose(f);
    }
    /* also shout on stderr (rbp's stdio is captured by the loader) */
    fprintf(stderr, "[fxprobe] constructor ran inside rbp pid=%d (no restart)\n", (int)getpid());
}
