#!/bin/sh
# auxbench.sh — build and run auxbench (TEST ONLY). From src/:  sh mods/test-programs/auxbench.sh
cd "$(dirname "$0")/../.." || exit 1
docker run --rm -v "$PWD":/work -w /work/mods/test-programs rx2-mods:latest sh -ec '
S=/work/build/sysroot
arm-linux-gnueabi-gcc -shared -fPIC -O2 -s -marm -march=armv7-a -mfpu=neon -mfloat-abi=softfp -Wall -nodefaultlibs -o /tmp/auxbench.so auxbench.c \
  -L$S/lib -Wl,-rpath-link,$S/lib -l:libc.so.6 -l:libm.so.6 -l:libdl.so.2 -lgcc
rm -f /dev/shm/rx2mods.reg /dev/shm/rx2mods.log; : > /dev/shm/rx2mods.logs
qemu-arm-static -L $S -E LD_LIBRARY_PATH=$S/lib:$S/usr/lib -E LD_PRELOAD=/tmp/auxbench.so $S/root/pdj/rbp'
