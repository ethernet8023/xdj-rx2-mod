/* control-shim.c — stub the RX2's control-surface and sub-MCU devices so rbp runs
 * without the real hardware. LD_PRELOADed into rbp.
 *
 * rbp opens these (seen in the binary's strings):
 *   /dev/subucom_spi1.0  /dev/subucom_spi2.0   -> SPI link to the panel MCU (EUP/SUB)
 *   /dev/tsc2007_2-0048                         -> resistive touch controller
 *   /dev/gpiodrv                                -> button/LED GPIO driver
 * and reads control events + writes LED frames over the SPI link.
 *
 * This skeleton makes the ioctls succeed and leaves the FIFOs (made by 20-run.sh)
 * as the data path, so the bridge can inject key/jog/touch events and read LED state.
 *
 * STATUS: skeleton. The exact SPI frame format (control event codes, LED byte map)
 * must be mapped from rbp + the RX3 reference; config/controls.json holds what the
 * panel layout gives us so far. See docs/STATUS.md.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdarg.h>
#include <string.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/select.h>

static int (*real_ioctl)(int, unsigned long, ...);
static int (*real_select)(int, fd_set*, fd_set*, fd_set*, struct timeval*);

__attribute__((constructor)) static void init(void){
    if(!real_ioctl)  real_ioctl  = dlsym(RTLD_NEXT, "ioctl");
    if(!real_select) real_select = dlsym(RTLD_NEXT, "select");
}

/* rbp was built for Linux 3.0, which tolerated select() timeouts with
 * tv_usec >= 1000000 (e.g. {0, 2000000} meaning 2 s). The modern host kernel that
 * qemu-user forwards to rejects that with EINVAL, so rbp spins and then crashes on a
 * NULL deref. Normalise the timeout (carry microseconds into seconds) so select works
 * and the hardware-poll loops block as the app expects. */
int select(int nfds, fd_set *r, fd_set *w, fd_set *e, struct timeval *t){
    init();
    struct timeval fixed;
    if(t && t->tv_usec >= 1000000){
        fixed.tv_sec  = t->tv_sec + t->tv_usec / 1000000;
        fixed.tv_usec = t->tv_usec % 1000000;
        t = &fixed;
    }
    return real_select(nfds, r, w, e, t);
}

int ioctl(int fd, unsigned long req, ...){
    va_list ap; va_start(ap, req); void *arg = va_arg(ap, void*); va_end(ap);
    /* SPI_IOC_* and touch ioctls: pretend success so the app proceeds.
     * TODO: discriminate by fd (track opens of the subucom/tsc nodes) and model
     * real SPI transfers against config/controls.json. */
    (void)arg;
    unsigned type = (req >> 8) & 0xff;
    if(type == 'k' /* SPI_IOC_MAGIC */ || type == 'T') return 0;
    return real_ioctl(fd, req, arg);
}
