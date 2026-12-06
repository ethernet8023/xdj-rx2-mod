# Cross-compile the LD_PRELOAD shims for ARM, linked against the RX2's OWN libc
# (glibc 2.13), not the toolchain's modern glibc. Otherwise the loader rejects the
# shim with "GLIBC_2.34 not found" — e.g. dlsym moved libdl->libc at glibc 2.34.
#
# We keep the toolchain's HEADERS (compatible for these basic decls) but force the
# LINKER to resolve symbols against the device libs in the sysroot, so the recorded
# symbol versions match glibc 2.13.
# NB: CC must be ':=' not '?=' — make predefines CC=cc, which '?=' would not override.
CC := arm-linux-gnueabi-gcc
SYSROOT ?= ../build/sysroot

CFLAGS  := -shared -fPIC -O2 -Wall
LDFLAGS := -nodefaultlibs -L$(SYSROOT)/lib -L$(SYSROOT)/usr/lib \
           -Wl,-rpath-link,$(SYSROOT)/lib:$(SYSROOT)/usr/lib
# device libc + libdl (old symbol versions) + toolchain libgcc (ARM helpers, unversioned)
LDLIBS  := -l:libc.so.6 -l:libdl.so.2 -lgcc

all: fbshim.so control-shim.so segtrace.so

%.so: %.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS) $(LDLIBS)

clean:
	rm -f *.so
