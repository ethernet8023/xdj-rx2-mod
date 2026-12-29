/* rtprio.c — emulator only: rtprio <tid> <0 = normal | 1..99 = SCHED_FIFO>.  SPDX-License-Identifier: CC-BY-NC-SA-4.0
 * On a busy Mac the emulated audio thread falls behind and starves every other real-time thread; with normal
 * priority the player stays usable (the sound is then broken). */
#define _GNU_SOURCE
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
int main(int c, char **v){
    if (c < 3) return 2;
    struct sched_param p = { .sched_priority = atoi(v[2]) };
    if (sched_setscheduler(atoi(v[1]), p.sched_priority ? SCHED_FIFO : SCHED_OTHER, &p)){ perror("sched_setscheduler"); return 1; }
    return 0;
}
