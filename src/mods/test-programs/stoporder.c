/* stoporder.c — why the unload helper signals every thread before it waits for the first one.
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 * A process like rbp: a thread with priority 58 that wakes up now and then on CPU 2, and after it (higher tid)
 * one with priority 99 that keeps CPU 2 busy (the audio thread at full load). A second process
 * ptrace-stops all threads: "old" waits for each before the next one, "new" signals all, then waits.
 * usage (in the guest, as root): stoporder old|new   -> "stopped after N ms" or "STUCK" (5 s) */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sched.h>
#include <pthread.h>
#include <signal.h>
#include <time.h>
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <sys/syscall.h>
#ifndef __WALL
#define __WALL 0x40000000
#endif
static volatile pid_t tid[2];
static void on_cpu(int c){ cpu_set_t s; CPU_ZERO(&s); CPU_SET(c, &s); sched_setaffinity(0, sizeof s, &s); }
static void *low(void *a){ on_cpu(1); struct sched_param p = { 58 }; sched_setscheduler(0, SCHED_RR, &p);
    tid[0] = syscall(SYS_gettid); for (;;) pause(); return a; }
static void *audio(void *a){ on_cpu(1); struct sched_param p = { 99 }; sched_setscheduler(0, SCHED_FIFO, &p);
    tid[1] = syscall(SYS_gettid); for (volatile unsigned i = 0;; i++); return a; }
static long ms(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000; }
int main(int c, char **v){
    int newer = c > 1 && !strcmp(v[1], "new"), pp[2], st;
    pipe(pp); on_cpu(0);
    pid_t p = fork();
    if (!p){ pthread_t t; pthread_create(&t, 0, low, 0); while (!tid[0]) usleep(1000); usleep(50000);
        pthread_create(&t, 0, audio, 0); while (!tid[1]) usleep(1000); usleep(100000);
        write(pp[1], (void *)tid, sizeof tid); for (;;) pause(); }
    pid_t t[2]; read(pp[0], t, sizeof t);
    pid_t h = fork();
    if (!h){ long a = ms();
        for (int i = 0; i < 2; i++){ if (ptrace(PTRACE_ATTACH, t[i], 0, 0) < 0) perror("attach"); if (!newer) waitpid(t[i], &st, __WALL); }
        if (newer) for (int i = 0; i < 2; i++) waitpid(t[i], &st, __WALL);
        printf("%s: stopped after %ld ms\n", v[1], ms() - a); fflush(stdout); _exit(0); }
    long a = ms(); int done = 0;
    while (ms() - a < 5000 && !(done = waitpid(h, &st, WNOHANG) == h)) usleep(20000);
    if (!done) printf("%s: STUCK, not stopped after 5 s\n", newer ? "new" : "old");
    kill(p, SIGKILL); kill(h, SIGKILL); return !done;
}
