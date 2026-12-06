# RX2 emulator runtime: a small Debian box with ARM user-mode emulation + proot +
# an ARM cross-compiler for the shims. The RX2 app (rbp) is an ARM Linux binary;
# qemu-arm runs it, proot gives it the assembled sysroot as /, LD_PRELOAD injects
# the hardware shims, and the Python bridge serves the screen to your browser.
FROM debian:bookworm-slim

RUN apt-get update && apt-get install -y --no-install-recommends \
        qemu-user-static \
        proot \
        make \
        gcc-arm-linux-gnueabi \
        libc6-dev-armel-cross \
        python3 python3-pip \
        python3-cryptography \
        genisoimage \
        libarchive-tools \
        file xxd strace \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /rx2
COPY . /rx2

# Build the sysroot inside the container (reads ../firmware_analysis via the mount).
# Then build the shims and launch. The compose file mounts the project + firmware.
ENV RX2_FW=/firmware/decrypted_v143
EXPOSE 8080
CMD ["/bin/bash", "-lc", "scripts/10-build-sysroot.sh && make -C shims && scripts/20-run.sh"]
