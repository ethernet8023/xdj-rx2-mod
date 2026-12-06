/* fbshim.c — fake the RX2's framebuffer AND /dev/mem so rbp runs without hardware.
 * LD_PRELOADed into rbp. (This shim owns open()/mmap(); keep /dev/mem here and NOT
 * in a second preloaded lib, because the loader binds open/mmap to the FIRST lib
 * that defines them — two shims overriding open() would fight.)
 *
 * Framebuffer: rbp (via DirectFB) opens /dev/fb0, queries geometry with
 * FBIOGET_[VF]SCREENINFO, then mmap()s it and draws. We:
 *   - redirect open("/dev/fb0") to the file-backed buffer in the sysroot,
 *   - answer the geometry ioctls from RX2_FB_W/H/BPP,
 *   - let the normal mmap() of that file through (bridge reads the same bytes).
 *
 * /dev/mem: rbp's MemoryMap_Get opens /dev/mem and mmap()s i.MX6 register pages at
 * physical offsets. There is no real hardware, so:
 *   - open("/dev/mem") returns a real fd (to /dev/zero) we track,
 *   - mmap() of that fd returns a zeroed ANONYMOUS page (ignoring the phys offset),
 *     so register reads yield 0 and writes are harmless.
 *
 * STATUS: WIP. The i.MX6 G2D blitter (libg2d-viv -> libGAL -> /dev/galcore) is still
 * not emulated — see docs/STATUS.md. Build: make.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <linux/fb.h>
#include <sys/ioctl.h>

static int   (*real_open)(const char *, int, ...);
static int   (*real_open64)(const char *, int, ...);
static int   (*real_ioctl)(int, unsigned long, ...);
static void *(*real_mmap)(void *, size_t, int, int, int, off_t);
static void *(*real_mmap64)(void *, size_t, int, int, int, long long);

static int fb_fd  = -1;
static int mem_fd = -1;

static unsigned fb_w(void){ const char*s=getenv("RX2_FB_W"); return s?atoi(s):800; }
static unsigned fb_h(void){ const char*s=getenv("RX2_FB_H"); return s?atoi(s):480; }
static unsigned fb_bpp(void){ const char*s=getenv("RX2_FB_BPP"); return s?atoi(s):32; }

static void init(void){
    if(!real_open)    real_open    = dlsym(RTLD_NEXT, "open");
    if(!real_open64)  real_open64  = dlsym(RTLD_NEXT, "open64");
    if(!real_ioctl)   real_ioctl   = dlsym(RTLD_NEXT, "ioctl");
    if(!real_mmap)    real_mmap    = dlsym(RTLD_NEXT, "mmap");
    if(!real_mmap64)  real_mmap64  = dlsym(RTLD_NEXT, "mmap64");
}

static int handle_open(const char *path, int flags, mode_t m, int use64){
    init();
    int fd;
    if(path && strcmp(path, "/dev/fb0")==0){
        fd = use64 ? real_open64(path, flags, m) : real_open(path, flags, m);
        fb_fd = fd;
        return fd;
    }
    if(path && strcmp(path, "/dev/mem")==0){
        /* No physical memory here, and the macOS-backed sysroot has no /dev/zero
         * device node. Back the fd with a plain sparse file so reads give 0; mmap()
         * of this fd is redirected to anonymous zeroed RAM below. */
        fd = real_open("/tmp/.rx2mem", O_RDWR|O_CREAT, 0600);
        if(fd >= 0){
            int (*real_ftr)(int,off_t) = dlsym(RTLD_NEXT, "ftruncate");
            if(real_ftr) real_ftr(fd, (off_t)0x4000000); /* 64 MB sparse */
        }
        mem_fd = fd;
        fprintf(stderr, "[fbshim] faked /dev/mem -> fd %d (sparse zeroed file)\n", fd);
        return fd;
    }
    return use64 ? real_open64(path, flags, m) : real_open(path, flags, m);
}

int open(const char *path, int flags, ...){
    va_list ap; va_start(ap, flags); mode_t m = va_arg(ap, int); va_end(ap);
    return handle_open(path, flags, m, 0);
}
int open64(const char *path, int flags, ...){
    va_list ap; va_start(ap, flags); mode_t m = va_arg(ap, int); va_end(ap);
    return handle_open(path, flags, m, 1);
}

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off){
    init();
    if(fd >= 0 && fd == mem_fd){
        /* register window: hand back private zeroed RAM, ignore phys offset */
        return real_mmap(addr, len, prot|PROT_READ|PROT_WRITE,
                         (flags & ~MAP_SHARED) | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    }
    return real_mmap(addr, len, prot, flags, fd, off);
}
void *mmap64(void *addr, size_t len, int prot, int flags, int fd, long long off){
    init();
    if(fd >= 0 && fd == mem_fd){
        return (real_mmap64 ? real_mmap64 : (void*(*)(void*,size_t,int,int,int,long long))real_mmap)
               (addr, len, prot|PROT_READ|PROT_WRITE,
                (flags & ~MAP_SHARED) | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    }
    return (real_mmap64 ? real_mmap64 : (void*(*)(void*,size_t,int,int,int,long long))real_mmap)
           (addr, len, prot, flags, fd, off);
}

int ioctl(int fd, unsigned long req, ...){
    init();
    va_list ap; va_start(ap, req); void *arg = va_arg(ap, void*); va_end(ap);
    if(fd==fb_fd){
        if(req==FBIOGET_VSCREENINFO){
            struct fb_var_screeninfo *v = arg; memset(v,0,sizeof *v);
            v->xres=v->xres_virtual=fb_w(); v->yres=v->yres_virtual=fb_h();
            v->bits_per_pixel=fb_bpp();
            v->red.offset=16; v->green.offset=8; v->blue.offset=0; v->transp.offset=24;
            v->red.length=v->green.length=v->blue.length=v->transp.length=8;
            return 0;
        }
        if(req==FBIOGET_FSCREENINFO){
            struct fb_fix_screeninfo *f = arg; memset(f,0,sizeof *f);
            strcpy(f->id,"rx2fb");
            f->smem_len=fb_w()*fb_h()*(fb_bpp()/8);
            f->line_length=fb_w()*(fb_bpp()/8);
            f->type=FB_TYPE_PACKED_PIXELS; f->visual=FB_VISUAL_TRUECOLOR;
            return 0;
        }
        if(req==FBIOPUT_VSCREENINFO || req==FBIOPAN_DISPLAY) return 0; /* accept */
        /* TODO: FBIO_WAITFORVSYNC and i.MX-specific ioctls */
        return 0;
    }
    return real_ioctl(fd, req, arg);
}
