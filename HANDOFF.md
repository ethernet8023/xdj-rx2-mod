# XDJ-RX2 Mod — Handoff (Stand 2026-12-05)

## ⭐ STATUS: STAGE 1 am Gerät BEWIESEN (live injection, no restart)
Device-Log: Loader lädt probe von `/mnt/iso/probe.so` → `inject: dlopen handle=0x44820d8 OK`,
rc 0, `LIVE INJECTION WORKS`, rbp pid 2768 unverändert, kein Freeze. Der komplette ptrace-Weg
(attach → public `dlopen` im Target → detach, ohne Neustart) funktioniert. **Nächstes: Stage 2.**

### tmpfs-Befund (steuert Stage 2)
`df /tmp` → `rwfs  512 1K-blocks, 0 available, 100%` — /tmp ist 512-KB-RAM-fs und RANDVOLL.
Deshalb scheiterte die Kopie. Stage-1-probe von ISO geladen = ok (wegwerfbar). Aber der echte
Hook muss **persistent in RAM** liegen (rbp mappt ihn dauerhaft; ISO wird unmounted + Stick
gezogen → ISO-Mapping stirbt mit SIGBUS).

## STAGE 2 GEBAUT (2026-12-05) — Device-Test ausstehend
`autoexec.bin` = 974.848 B (Stage-2), in `/Users/admin/Documents/RX2 MOD/`. Enthält:
`autoexec-hook-stage2.sh` + `inject.bin` (phase-2-fähig) + `fx_lowband_hook.so`.

**Persistenz gelöst:** NICHT /tmp (=rwfs, 512k, voll). Stattdessen **`/dev/shm`** — tmpfs ohne
size-Limit (default ~½ RAM), writable, stick-unabhängig (bleibt bis Reboot). `/dev` ist auch
tmpfs. Loader kopiert Hook nach `/dev/shm/fx_lowband_hook.so`, Größencheck, dlopen von dort;
Fallback ISO (nur gültig solange Stick steckt).

**Live-Patch-Race gelöst (rbp multithreaded: Audio+UI laufen) — ZWEI-PHASEN:**
- Phase 1 = .so-Konstruktor (während dlopen, Siblings LAUFEN): nur `mmap` der Trampoline +
  Engine-Selftest an eigener dummy-Fn. Patcht rbp-Code NICHT → kein halbgeschriebener Patch
  wird ausgeführt, dlopen-malloc deadlockt nicht gegen eingefrorenen Sibling.
- Phase 2 = exportiertes `fx_install()` (offset **0xe0c**), vom Injector gerufen **nachdem er
  ALLE rbp-Threads gestoppt hat** (`/proc/pid/task/*` → PTRACE_ATTACH je TID). Schreibt die
  zwei 8-Byte-Prologue-Patches + `__clear_cache`; alloc-/stdio-frei (raw `write(2)`), damit ein
  eingefrorener Sibling mit malloc-Lock nicht blockiert. Siblings laufen bei jeder Thread-PC
  korrekt weiter (Prolog wird innerhalb eines Calls nie erneut ausgeführt).
- Prologe verifiziert PIC-safe (operate: push;mov / tap: cmp;push) → 8-Byte-memcpy-Trampoline gültig.

Injector-Aufruf Stage 2: `inject <pid> /dev/shm/fx_lowband_hook.so 0xe0c`. Exit: 0=Hook
installiert, 2=dlopen NULL, 10=ABI-Test fail, 11=fx_install fail, 3–9=ptrace.

**Erwartung im Device-Log:** `ABI self-test OK`, `dlopen handle=… OK`, `phase2 … stopped N
sibling thread(s)`, `fx_install: operate OK` / `tap OK`, `fx_install() returned 0`,
`HOOK INSTALLED, rbp alive`. Dann: BEAT-FX-Effekt starten → Bass bleibt dry; TAP drücken →
Vollband; TAP wieder → Bass raus. (Selftest `SELFTEST PASS dummy_target(5)=600` im injector-Log.)

**Risiko/Recovery:** Prologue-Patch auf echtem Cortex-A9 ist der einzige unbewiesene Punkt
(I-Cache). Geht er schief → rbp-Freeze → Stromzyklus; nichts im Flash, Reboot ohne Stick = Stock.

### Offene Punkte NACH erfolgreichem Stage 2
(a) Audio-Ergebnis am echten RX2 verifizieren (Crossover-Koeffizienten ggf. an `Isolator`
    anpassen — aktuell fs=44100/f0=284/Q=0.707 Platzhalter; Blockgröße n & Float2-Layout an
    `operateBeatEffect` am Live-Log prüfen: `ENTER operate: … n=… flag=…`).
(b) **TAP-LED physisch** (Panel/Sub-MCU über `/dev/subucom_spi*` — noch unmapped; `set_tap_led()` ist Stub).
(c) `onEv_Tap`-Signatur am Live-Log bestätigen (`ENTER onEv_Tap: pressed=…`).

## Ziel
TAP-Taste → Toggle für BEAT-FX-Bandverhalten. **TAP dunkel (neuer Default)** = Bass (Lows) bleibt
dry, nur Mid+High gehen in den Effekt. **TAP an** = Stock-Vollband. TAP-Tempo-Funktion deaktiviert.
Constraints: RAM-only, reversibel (Reboot ohne Stick = Stock), **nie Flash schreiben** (kein Brick),
ressourcensparend. Delivery = verschlüsselte `autoexec.bin`, auf USB-Stick ziehen.

## Hardware / Target
- i.MX6 (ARMv7-A Cortex-A9), Linux **3.0.101**, rootfs = **read-only cramfs**, winziges tmpfs `/tmp`, busybox.
- DirectFB + Vivante GPU (galcore), GPU-init nur einmalig beim Boot (`/etc/rc.d/rc_gpu.S`).
- `rbp` = komplettes Player-Programm. **ET_EXEC**, fw **1.43**, glibc **2.13**, volle `.symtab`.
  DT_NEEDED u.a. **libpthread** (→ multithreaded), **libdl**, libasound, libdirectfb, libstdc++.
- Start: `/root/pdj/apl_start` startet `rbp` **einmal** beim Boot (`rbp $tsc_option &`, cwd /root/pdj),
  **kein respawn** (inittab).

## Delivery-Mechanismus (verifiziert)
- USB-Insert → udev (`12-usb-memory-auto-mount.rules`) → `/root/pdj/decrypt_autoexec.sh`
  → `losetup -e aes` decrypt + mount ISO nach `/mnt/iso` → `cd /mnt/iso; ./autoexec.sh $pathname` **als root**.
- `autoexec.bin` = ISO9660 Rock Ridge (Vol „UsbAuto“), **per-512B-Sektor AES-256-CBC**,
  IV = LE32(sector)+12×0x00, Key = Zeile 1 von `aes256.key` [:31]+NUL.
- Builder: `rx2-emulator/tools/mkautoexec.py build <stagedir> <out.bin>` (chmod 0755 für `.sh`/`.bin`,
  damit sie in place von der RO-ISO laufen). AES-Key default in Docker; auf Host `--key build/sysroot/usr/local/pdj/aes256.key`.

## Brick-Safety (verifiziert)
rootfs RO (cramfs) → kein Schreiben möglich; kein `fw_setenv`/Flash-Write; alles in RAM.
Recovery bei Freeze = Stromtrennung + Neustart. Einschalt-Reihenfolge egal.

## Ansatz-Historie — WICHTIG
- **Restart-Ansatz (LD_PRELOAD + rbp neu starten): TOT.** Jeder `rbp`-Neustart **friert den RX2 ein**
  (GPU/Display re-init scheitert), mit UND ohne Hook — vom User am Gerät bestätigt. Nicht mehr verfolgen.
- **Aktuell: Live-Injection via ptrace, OHNE Neustart.** An laufenden `rbp` attachen, im Zielprozess
  `dlopen` aufrufen → unsere `.so` lädt in place, `rbp` läuft weiter (gleiche PID, kein Freeze).

## Stand Live-Injection (am Gerät getestet)
Stufenplan: **Stage 1** = do-nothing `probe.so` injizieren (beweist Injection). **Stage 2** = echten
`fx_lowband_hook.so` injizieren. Aktuell hängen wir in Stage 1.

**Device-Log (pid 2768) beweist:**
1. ✅ Call-Injection-ABI **perfekt auf HW**: injiziertes `getpid()` == echte PID. (Register/Stack/
   Rücksprung-Falle via lr=0→SIGSEGV@pc0 alle korrekt.)
2. ✅ Richtige Funktion (Prologue `e92d4010 e24dd010`), Pfad-String intakt.
3. ❗ `__libc_dlopen_mode` läuft sauber durch und gibt **deterministisch NULL** zurück
   (`sig=11 faultpc=0x0`, 4/4 identisch) — **kein Crash, nicht transient**. Loader verweigert bewusst.
4. ✅ **`probe.so` ist unschuldig**: lädt headless unter qemu+chroot fehlerfrei (`dlopen` OK, dlerror clean).
5. ✅ **Offset exakt**: sysroot-libc == Device-libc byte-identisch (aus firmware rootfs.cramfs).

## Verifizierte Fakten / Offsets (fw 1.43, device-identische sysroot-libs)
- libc-2.13.so: `__libc_dlopen_mode` **0xf87a4**, `getpid` **0x9467c**, `malloc` 0x6e708, `__errno_location` 0x17bc0.
- libdl-2.13.so: `dlopen@@GLIBC_2.4` **0xae4**, `dlerror` **0xe5c**, `dlsym` 0xbcc, `dlclose` 0xb70.
- Runtime (pid 2768): libc-Base 0x2afb7000 → dlopen 0x2b0af7a4; getpid 0x2b04b67c.
- Hook-Targets (für Stage 2): `BeatEffectManager::operateBeatEffect` **@0x00072cc4**, `onEv_Tap` **@0x002e9cf4**.
- Crossover: Deck-eigener Isolator ~**284 Hz** (`mixerengine::Isolator`) wiederverwenden; ein Hook deckt alle FX-Typen.

## ROOT CAUSE GEFUNDEN (2026-12-05, v3-Device-Log)
`dlerror() = "/tmp/rx2-fxlowband/probe.so: file too short"`. Die `.so` ist korrekt; der
**Loader-Mechanismus ist vollständig bewiesen** (getpid-ABI-Test + public dlopen + dlerror
alle via ptrace injiziert, rbp überlebt). Problem war simpel: die `cp`-Kopie der 7336-B
`probe.so` ins winzige RAM-**tmpfs `/tmp` wird TRUNKIERT** → ELF zu kurz → dlopen lehnt ab.
Das war die Ursache ALLER vorherigen NULLs. Auf der ISO liegt sie intakt (7336 B, im `ls` sichtbar).

## FIX gebaut (autoexec.bin, 964.608 B, in `/Users/admin/Documents/RX2 MOD/autoexec.bin`)
Loader `autoexec-inject-stage1.sh` dlopen't die probe jetzt **direkt von der gemounteten ISO**
(`$D/probe.so`, absolut aufgelöst), **keine /tmp-Kopie**. Kopie nur noch als Option mit
Byte-für-Byte-Größencheck; bei Trunkierung Fallback auf ISO-Pfad. Loggt zusätzlich `df /tmp`
+ Quell/Ziel-Größen. Erfolg = Injector rc 0 (dlopen-handle), Marker optional.
→ **TODO: diese autoexec.bin am RX2 testen.** Erwartung: `dlerror` weg, `dlopen handle=0x… OK`,
rc 0, rbp lebt weiter → Stage 1 erledigt, Injection bewiesen.

## STAGE-2-VORBEHALT (aus dem tmpfs-Befund)
Der echte `fx_lowband_hook.so` muss **persistent in RAM** liegen (rbp mappt ihn dauerhaft; ISO
wird nach autoexec.sh unmounted, Stick wird gezogen → ISO-Mapping stirbt). `/tmp` ist offenbar
zu klein. **TODO Stage 2:** passenden beschreibbaren tmpfs mit Platz finden (`df` im neuen Log
auswerten; Kandidaten /dev/shm, /var, /mnt/*), Hook dorthin kopieren + Größe verifizieren, dann
von dort dlopen. Alternativ Hook so klein wie möglich halten.

## Danach (Stage 2 + Rest)
1. Sobald `probe.so` lädt: **`fx_lowband_hook.so` injizieren** (ARM-Prologue-Detour-Engine + Biquad-
   Crossover-DSP, bereits geschrieben in `rx2-emulator/mods/fx-lowband-tap/fx_lowband_hook.c`).
2. **I-Cache-Kohärenz** des Detours auf echtem Cortex-A9 verifizieren (Prologue-Overwrite + Trampoline;
   ggf. `__clear_cache`/cacheflush-Syscall nach Patch) — headless/qemu nicht beweisbar.
3. **TAP-LED physisch** ansteuern (Panel/Sub-MCU-Pfad über `/dev/subucom_spi*` noch unmapped).
4. Audio-Ergebnis am echten RX2 verifizieren (Emulator hat kein Audio/GUI).

## Dateien / Pfade
- Projekt: `/Users/admin/Documents/RX2 MOD/` ; Emulator: `…/rx2-emulator/`.
- Mod: `rx2-emulator/mods/fx-lowband-tap/` → `inject.c` (Injector, v3), `probe.c`/`probe.so`,
  `autoexec-inject-stage1.sh` (Stage-1-Loader, no-restart), `fx_lowband_hook.c` (Stage-2-Hook),
  `dist/autoexec.bin` (= Deliverable). Build-Helfer: `tools/abipatch.py` (ELF NT_GNU_ABI_TAG 3.2.0→2.6.16,
  sonst „kernel too old“ auf 3.0).
- Build-Umgebung: Docker `rx2-emulator-rx2:latest`, `-v "$PWD":/rx2`, Cross-GCC `arm-linux-gnueabi-gcc`.
  Injector: `arm-linux-gnueabi-gcc -static -O2 -o inject inject.c` → `python3 -I tools/abipatch.py inject`.
- sysroot = aus decrypted fw: `rx2-emulator/build/sysroot/` (libc/libdl device-identisch).
- qemu-user kann **cross-process-ptrace NICHT** emulieren → Injection nur auf echter HW testbar.
- Memory-Hookmap (voll): `~/.claude/projects/-Users-admin-Documents-RX2-MOD/memory/rx2-fx-lowband-hookmap.md`.

## Injector-Exit-Codes
0 = dlopen handle OK · 2 = dlopen NULL · 10 = ABI-Selbsttest (getpid) failed · 3–9 = ptrace/setup-Fehler.

## 2026-12-06 — FINAL CLEAN + Re-Insert-Guard
- Finale Stick-Version: 2 Detours — `operateBeatEffect` (Band-Split, Bass standardmäßig DRY aus allen BEAT FX)
  + `onEv_Tap` (debounced Toggle + CONSUME → Tempo-Tap deaktiviert). Kein LED-Hook. `fx_install` @0xe7c.
  Entry-Loader = `autoexec-hook-stage2.sh`; Image enthält nur AUTOEXEC.SH + INJECT.BIN + FX_LOWBA.SO.
- Re-Insert-Guard (nur Loader, kein Recompile): RAM-Marker `/dev/shm/fx-lowband.installed`. Nach
  erfolgreichem Install setzt der Loader den Marker; beim erneuten Einstecken DESSELBEN Boots →
  `STAGE2 SKIP: already installed` → exit 0, kein Re-Patch. Marker liegt in RAM → nach Reboot weg →
  dann frische Installation. Erneutes Einstecken ohne Reboot ist damit harmlos.
- Image neu gepackt (inject.bin + .so byte-identisch aus Vorgänger-Image übernommen): `dist/autoexec.bin`
  + `dist/autoexec-FINAL.bin` = 976.896 B, geliefert als `/Users/admin/Documents/RX2 MOD/autoexec.bin`.
