# RX2 emulator — status & roadmap

## What exists now (scaffold)
- **Project structure** modelled on the public RX3 emulator (nanocodium/xdj-rx3-emu)
  and the RX toolkit (thomas-alrek/xdj-rx-tools) — both run the same i.MX6 / Linux
  3.0.101 family the RX2 uses.
- **Sysroot assembly** (`scripts/10-build-sysroot.sh`): unpacks `rootfs.cramfs`,
  overlays `pdj.tar.gz` to `/root/pdj`, drops the AES key in `/usr/local/pdj`, creates
  the device nodes / FIFOs / `/proc` pipes `rbp` expects, stamps `smdj.rev = 1.43`.
  **Runs on macOS today** (no qemu needed for this step).
- **Shim skeletons**: `fbshim.c` (redirects `/dev/fb0`, answers geometry ioctls),
  `control-shim.c` (stubs SPI/touch ioctls).
- **Bridge**: serves the framebuffer as PNG to the browser and accepts control POSTs
  (stdlib only, no Pillow).
- **Control map**: `config/controls.json` transcribed from the RX2 panel photo.

## Verified facts (from our firmware)
- `rbp`: ARM 32-bit EABI5, dynamically linked (`/lib/ld-linux.so.3`), **not stripped**,
  ~35k symbols. Launched by `apl_start` from `/root/pdj`.
- Devices `rbp` opens: `/dev/fb0`, `/dev/gpiodrv`, `/dev/subucom_spi1.0`,
  `/dev/subucom_spi2.0`, `/dev/tsc2007_2-0048`.
- Boot: `/etc/inittab` → `/etc/rc.d/rcS`, `rc_mxc.S`, `rc_gpu.S`; DirectFB UI.
- Autoexec (the mod entry point) is live: udev rule `12-usb-memory-auto-mount.rules`
  → `decrypt_autoexec.sh` → runs `autoexec.sh` from an AES-encrypted `autoexec.bin`.

## Open unknowns (help needed / to reverse)
1. **Panel resolution** — `RX2_FB_W/H` default 800×480. Confirm from a full-screen GUI
   asset or by reading what DirectFB requests. (grep didn't surface a `WxH` string.)
2. **G2D blitter** — the centre waveform is drawn via the i.MX6 G2D hardware, not plain
   framebuffer writes. Needs a software `g2d-shim` (as nanocodium did for the RX3).
3. **Control SPI frame format** — exact event codes for keys/pads/jog and the LED byte
   map over `subucom_spi*`. Map from `rbp` + the RX3 reference, fill `controls.json`.
4. **Audio** — ALSA path (RX3 emits S24_LE 6ch @44.1k). Optional for feature-UI testing.
5. **`/proc` pipe protocol** — `udev_usb*` mount/eject notification lines (RX3:
   `connect` then `mount /media/usb1/sda1`); confirm RX2 slot mapping (`usb1`/`usb2`).

## Roadmap
1. Get a Docker/qemu runtime up (`scripts/00-check-host.sh`).
2. First boot: run `rbp` under qemu+proot, watch where it stops (missing dev/ioctl),
   iterate the shims until the DirectFB UI paints to `/dev/fb0`.
3. Wire control injection end-to-end (browser → FIFO → `rbp`), using `controls.json`.
4. Load a test `autoexec.bin` (built with our key) to preview a mod feature in the UI.
5. Optional: audio out, second deck, jog feel.

## Reference emulators to mine (not copied in; different models)
- nanocodium/xdj-rx3-emu — closest UX (fb→browser, control inject, proot+qemu-arm).
- thomas-alrek/xdj-rx-tools — full-system qemu for the RX; good for boot/update paths.
