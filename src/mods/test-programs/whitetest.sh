#!/bin/sh
# whitetest.sh — build and run whitetest.c in the build image (from src/: sh mods/<this folder>/whitetest.sh)
cd "$(dirname "$0")/../.."; D="mods/$(basename "$(dirname "$0")")"; [ -d "$D" ] && [ "$D" != mods/. ] || D=mods/test-programs
IMG="${IMG:-rx2-mods:latest}"
docker run --rm -v "$PWD":/work:ro -w "/work/$D" "$IMG" sh -ec '
arm-linux-gnueabi-gcc -static -O2 -marm -march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=softfp -Wall -Wno-misleading-indentation -Wno-unused-function -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast -Wl,-z,muldefs -o /tmp/t whitetest.c -lpthread -lrt
qemu-arm-static /tmp/t'
