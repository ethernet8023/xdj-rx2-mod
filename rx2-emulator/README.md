# XDJ-RX2 Emulator (scaffold)

Run the **real** XDJ-RX2 firmware application (`rbp`) on your computer, see its screen
in a browser, and inject button/pad/jog events — so mod features can be tried **before**
touching the hardware. Modelled on the public RX3/RX emulators (proot + `qemu-arm` +
`LD_PRELOAD` hardware shims + a browser bridge), rebuilt for the RX2 from our own
decrypted firmware.

> Status (2026-12-05):
> - ✅ **Headless mod testing works today** — build, verify, run and safety-check a mod
>   without the GUI. This is the fastest way to check a mod before flashing. See
>   [`docs/MOD-TESTING.md`](docs/MOD-TESTING.md).
> - ⏸ **Visible GUI is paused** — `rbp` now runs its main loop under emulation (5 blockers
>   cleared) but the Vivante G2D GPU, which the UI draws through, is not emulable without a
>   large software-GPU rewrite. See [`docs/STATUS.md`](docs/STATUS.md).

## Test a mod before flashing (no GUI)
```bash
docker-compose run --rm rx2 bash /rx2/scripts/40-mod-test.sh mods/sample-hello
```
Builds `autoexec.bin` exactly as the deck requires (encrypted ISO `UsbAuto`), verifies the
deck would accept it, runs `autoexec.sh` as root in a throwaway copy of the RX2 filesystem,
and reports whether it changed anything persistent. Point it at your own `mods/<name>/`
folder to test your own mod. Full guide: [`docs/MOD-TESTING.md`](docs/MOD-TESTING.md).

## How it fits together
```
firmware_analysis/decrypted_v143/images/{rootfs.cramfs, pdj.tar.gz, uImage}
        │  10-build-sysroot.sh (host, no qemu)
        ▼
   build/sysroot/   ← real RX2 filesystem + the rbp app
        │  20-run.sh (inside Linux+qemu)
        ▼
  qemu-arm + proot runs rbp ──LD_PRELOAD──► shims/ (fake screen, controls)
        │                                        │
        └── bridge/rx2_bridge.py ──► http://localhost:8080  (watch & click)
```

## Prerequisites (one-time)
Running `rbp` means running ARM Linux code → needs `qemu-arm` inside a small Linux env.
Check your machine and get the exact command:
```bash
./scripts/00-check-host.sh
```
On macOS that prints a Homebrew + Colima + Docker setup (needs your password). Once a
Docker runtime is up, everything else is automatic.

## Run
```bash
docker-compose up --build
```
Then open **http://localhost:8080**. The container builds the sysroot, cross-compiles
the shims, launches `rbp`, and serves the screen.

### Run the pieces by hand (on a Linux host with qemu-user-static + proot)
```bash
./scripts/10-build-sysroot.sh     # assemble build/sysroot  (works on macOS too)
make -C shims                     # cross-compile the shims (needs arm-linux-gnueabi-gcc)
./scripts/20-run.sh               # boot rbp + bridge
```

## Layout
- `scripts/` — host check, sysroot assembly, run.
- `shims/` — `fbshim.c` (screen), `control-shim.c` (buttons/pads/jog/touch), `Makefile`.
- `bridge/rx2_bridge.py` — screen→browser + control injection (stdlib only).
- `config/controls.json` — RX2 control map (from the panel photo).
- `tools/cramfs_extract.py` — unpacks `rootfs.cramfs` (used by the build).
- `docs/STATUS.md` — what works, what's next, known unknowns.

## Note on contents
This project ships **no** Pioneer code. It reads the firmware you decrypted yourself
from `../firmware_analysis/` (mounted read-only in Docker). The AES key and firmware
stay outside the image.
