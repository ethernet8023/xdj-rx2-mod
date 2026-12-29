# Build environment for the mods: ARM cross-compiler, ISO tools and Python for packing autoexec.bin.
# (qemu-user-static is only needed by mods/test-programs/auxbench.sh.)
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

WORKDIR /work
