/* rx2log.h — the one log of all mods. Written only while MOD LOGS is ON in UTILITY (OFF by default).
 *
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 *
 * Every mod and autoexec.sh add their lines to one file in RAM, each with the seconds since the player was
 * switched on: `[  123] text`. rx2diag.c copies it to RX2_LOGS/RX2_LOG.txt on the stick while it grows.
 * The flag file says whether logs are on and holds the mount point of the stick they belong to. autoexec.sh
 * sets it before the first mod loads (it looks for MOD LOGS in RX2_MODS.txt), from then on the watcher in
 * rx2reg.c keeps it equal to the switch.
 *
 * What belongs in here: what a maintainer needs to find out why a player did something odd. Not: "everything
 * is fine" from every mod, pointers, or lines per audio block. */
#ifndef RX2LOG_H
#define RX2LOG_H
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>
#define RX2_LOGFLAG "/dev/shm/rx2mods.logs"
#define RX2_RAMLOG  "/dev/shm/rx2mods.log"
#define RX2_LOGNAME "MOD LOGS"

static inline int rx2_logs(void){ return access(RX2_LOGFLAG, F_OK) == 0; }
/* seconds since the player was switched on (glibc 2.13 has clock_gettime only in librt) */
static unsigned long rx2_uptime(void){
    long ts[2] = { 0, 0 };
    syscall(SYS_clock_gettime, 1 /* CLOCK_MONOTONIC */, ts);
    return (unsigned long)ts[0];
}
/* Add one line. Only system calls: also used while other threads are stopped, and in the crash handler. */
static void rx2_logline(const char *m){
    char b[640];
    unsigned long v = rx2_uptime();
    int n = strlen(m);
    if (n > (int)sizeof b - 12) n = sizeof b - 12;
    b[0] = '['; b[7] = ']'; b[8] = ' ';
    for (int i = 6; i > 0; i--){ b[i] = v || i == 6 ? '0' + v % 10 : ' '; v /= 10; }
    memcpy(b + 9, m, n);
    b[9 + n] = '\n';
    int fd = open(RX2_RAMLOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0){ (void)!write(fd, b, n + 10); close(fd); }
}
__attribute__((unused, format(printf, 1, 2)))
static void rtlogf(const char *fmt, ...){
    if (!rx2_logs()) return;
    char b[400]; va_list ap; va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    rx2_logline(b);
}
#endif
