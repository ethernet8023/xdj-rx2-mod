#!/bin/sh
# settingstest.sh — build and run settingstest.c in the build image (from src/: sh mods/<this folder>/settingstest.sh)
cd "$(dirname "$0")/../.."; D="mods/$(basename "$(dirname "$0")")"; [ -d "$D" ] || D=mods/test-programs
IMG="${IMG:-rx2-mods:latest}"
docker run --rm --tmpfs /stick:size=256k -v "$PWD":/work:ro -w "/work/$D" "$IMG" sh -ec '
sed -n "/^logs_on(){/,/^}/p" ../all-mods-stick/autoexec.sh > /tmp/logs_on.sh; echo logs_on >> /tmp/logs_on.sh
arm-linux-gnueabi-gcc -static -marm -march=armv7-a -O1 -g -Wall -Wno-misleading-indentation -Wno-unused-function -Wno-pointer-to-int-cast -o /tmp/t settingstest.c -lpthread
qemu-arm-static /tmp/t'
