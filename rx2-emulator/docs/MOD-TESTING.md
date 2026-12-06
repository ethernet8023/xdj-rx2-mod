# Headless mod testing (no GUI needed)

Test an RX2 mod **before** you ever touch the hardware. This reproduces exactly
what the deck does with a modded USB stick, on your Mac, and tells you three
things that matter before flashing:

1. **Will the deck accept the image?** — it builds `autoexec.bin` the way the deck
   requires (ISO 9660 volume `UsbAuto`, encrypted per 512-byte sector with
   AES-256, the same scheme as the deck's `losetup -e aes`) and verifies it
   decrypts back to a valid ISO.
2. **What does the mod do?** — it runs your `autoexec.sh` **as root** inside a
   throwaway copy of the real RX2 root filesystem, under ARM emulation, and shows
   its output.
3. **Is it safe / reversible?** — it diffs the device root filesystem before and
   after and reports any **persistent** change. A clean mod touches only the USB
   stick and `/tmp` (volatile — gone on reboot). Anything written into `/root`,
   `/etc`, `/usr`, `/lib`, or any flash/block device is flagged.

## How a mod is shaped

A mod is a folder with an `autoexec.sh` (and any extra files it needs):

```
mods/my-mod/
  autoexec.sh        # run as root on the deck; $1 = the USB stick's mount path
```

Rules for a safe, reversible mod (the harness checks these):
- Write only under `$1` (the stick) or `/tmp`. Never into the device rootfs.
- Never write a flash/block device (`/dev/mtd*`, `nandwrite`, `fw_setenv`, `mkfs`, …).
- The deck runs `./autoexec.sh`, so it must be executable — the builder forces
  `+x` for you, so editing it on macOS/Windows is fine.

See `mods/sample-hello/autoexec.sh` for a minimal, well-behaved example.

## Run it

```bash
docker-compose run --rm rx2 bash /rx2/scripts/40-mod-test.sh mods/sample-hello
```

Point it at your own folder to test your own mod:

```bash
docker-compose run --rm rx2 bash /rx2/scripts/40-mod-test.sh mods/my-mod
```

The finished, flashable image is left at `build/autoexec.bin`; its decrypted
contents at `build/mod-extracted/`.

## Just build / inspect an image (no run)

```bash
# build autoexec.bin from a folder
docker-compose run --rm rx2 python3 /rx2/tools/mkautoexec.py build mods/my-mod build/autoexec.bin
# check an existing autoexec.bin the deck would accept
docker-compose run --rm rx2 python3 /rx2/tools/mkautoexec.py verify build/autoexec.bin
# decrypt one back to a plain ISO you can open
docker-compose run --rm rx2 python3 /rx2/tools/mkautoexec.py decrypt build/autoexec.bin build/autoexec.iso
```

## What this does NOT prove

- It runs the mod against the **root filesystem**, not the live DJ app `rbp`
  (the GUI does not render under emulation — see `docs/STATUS.md`). A mod that
  only rearranges files, preloads a library, or changes config is fully covered.
  A mod whose effect is only visible *inside* the running player's UI can be
  built and safety-checked here, but its on-screen result still needs the deck.
- The AES key is **your** `aes256.key` (never stored in this repo); the harness
  reads it from the assembled sysroot.
