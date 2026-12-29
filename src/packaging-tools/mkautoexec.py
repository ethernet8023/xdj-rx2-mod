#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
#
# This Source Code Form is subject to the terms of the Mozilla Public License,
# v. 2.0. If a copy of the MPL was not distributed with this file, You can
# obtain one at https://mozilla.org/MPL/2.0/.
#
# The per-sector AES-256-CBC encryption logic below is derived from the RX3
# toolkit (https://github.com/Tratosca/rx3-toolkit, MPL-2.0),
# app/firmware/firmware_image.py. See the NOTICE file.
"""mkautoexec.py — build an RX2 autoexec.bin from a staging directory.

The RX2 "nice door": a USB stick carrying autoexec.bin is auto-mounted by udev,
then /root/pdj/decrypt_autoexec.sh loop-mounts the image with `losetup -e aes`
and runs ./autoexec.sh AS ROOT while the player runs. The image is:

  * an ISO 9660 (Rock Ridge) filesystem, volume id "UsbAuto", holding autoexec.sh
  * encrypted independently per 512-byte sector with AES-256-CBC, IV =
    LE32(sector_index) + 12 zero bytes  (== util-linux-ng cryptoloop "aes")
  * key = first line of aes256.key, bytes[:31] + NUL  -> 32-byte AES key

Crypto logic mirrors the RX3 toolkit's app/firmware/firmware_image.py (MPL-2.0);
reused here for the RX2 with the RX2 key. The ISO is built with genisoimage so
no Python ISO dependency is needed.

Usage:
  mkautoexec.py build  <staging_dir> <out.bin> [--key KEY]
  mkautoexec.py decrypt <in.bin> <out.iso>     [--key KEY]
  mkautoexec.py verify  <in.bin>               [--key KEY]
"""
import argparse, pathlib, struct, subprocess, sys, tempfile

SECTOR = 512
DEFAULT_KEY = "/rx2/build/sysroot/usr/local/pdj/aes256.key"


def load_key(path):
    lines = pathlib.Path(path).read_bytes().splitlines()
    if not lines:
        raise SystemExit(f"key file empty: {path}")
    return lines[0][:31].ljust(32, b"\0")  # xstrncpy(dst,src,32): 31 bytes + NUL


def _aes():
    try:
        from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
        return Cipher, algorithms, modes
    except ImportError:
        raise SystemExit("python3 'cryptography' is required (apt: python3-cryptography)")


def crypt_openssl(body, key, decrypt):
    # Same per-sector AES-256-CBC with the openssl command line (no Python crypto module).
    import shutil
    if not shutil.which("openssl"):
        raise SystemExit("needs python3 'cryptography' or the openssl command")
    out = bytearray()
    for sec, off in enumerate(range(0, len(body), SECTOR)):
        iv = struct.pack("<I", sec & 0xFFFFFFFF) + bytes(12)
        r = subprocess.run(
            ["openssl", "enc", "-aes-256-cbc", "-d" if decrypt else "-e", "-nopad",
             "-K", key.hex(), "-iv", iv.hex()],
            input=body[off:off + SECTOR], capture_output=True, check=True)
        out += r.stdout
    return bytes(out)


def crypt(body, key, decrypt):
    if len(body) % SECTOR:
        raise SystemExit(f"payload not aligned to {SECTOR} bytes")
    try:
        import cryptography  # noqa: F401
    except ImportError:
        return crypt_openssl(body, key, decrypt)
    Cipher, algorithms, modes = _aes()
    alg = algorithms.AES(key)
    out = bytearray(len(body))
    for sec, off in enumerate(range(0, len(body), SECTOR)):
        iv = struct.pack("<I", sec & 0xFFFFFFFF) + bytes(12)
        c = Cipher(alg, modes.CBC(iv))
        op = c.decryptor() if decrypt else c.encryptor()
        out[off:off + SECTOR] = op.update(body[off:off + SECTOR]) + op.finalize()
    return bytes(out)


def build_iso(staging):
    import os, shutil
    staging = pathlib.Path(staging)
    if not (staging / "autoexec.sh").is_file():
        raise SystemExit(f"{staging}/autoexec.sh is missing (a mod needs one)")
    # Stage into a temp tree and FORCE +x on shell scripts. genisoimage -R records
    # the on-disk mode verbatim; a source autoexec.sh edited on macOS/Windows often
    # loses its executable bit, which would make the deck's `./autoexec.sh` fail with
    # "Permission denied". Normalising here guarantees the image runs on real hardware.
    with tempfile.TemporaryDirectory(prefix="rx2-stage-") as stage:
        tree = pathlib.Path(stage) / "root"
        shutil.copytree(staging, tree)
        # genisoimage -R records the on-disk mode verbatim. Force +x on things the deck must
        # execute in place from the (read-only) ISO: shell scripts and .bin executables
        # (e.g. a ptrace injector too big to copy into the device's tiny RAM /tmp).
        for p in tree.rglob("*"):
            if p.is_file():
                p.chmod(0o755 if p.suffix in (".sh", ".bin") else 0o644)
        with tempfile.NamedTemporaryFile(suffix=".iso", delete=False) as tf:
            iso_path = tf.name
        if shutil.which("genisoimage"):
            subprocess.run(
                ["genisoimage", "-quiet", "-R", "-V", "UsbAuto", "-o", iso_path, str(tree)],
                check=True,
            )
        elif shutil.which("hdiutil"):
            # macOS: ISO 9660 + Joliet (exact file names). No Rock Ridge, so the device's
            # isofs gives every file its default mode r-x for all: scripts still run.
            os.unlink(iso_path)
            subprocess.run(
                ["hdiutil", "makehybrid", "-quiet", "-iso", "-joliet",
                 "-default-volume-name", "UsbAuto", "-o", iso_path, str(tree)],
                check=True,
            )
        else:
            raise SystemExit("needs genisoimage (Linux) or hdiutil (macOS)")
    data = pathlib.Path(iso_path).read_bytes()
    pathlib.Path(iso_path).unlink()
    if len(data) % SECTOR:                       # pad to a whole sector
        data += bytes(SECTOR - len(data) % SECTOR)
    return data


def verify_iso(plain):
    pvd = plain[16 * 2048:16 * 2048 + 2048]
    if len(pvd) < 2048 or pvd[1:6] != b"CD001":
        raise SystemExit("ISO 9660 signature missing: wrong key or corrupt image")
    return pvd[40:72].decode("ascii", "replace").rstrip(" \0")


def cmd_build(a):
    key = load_key(a.key)
    iso = build_iso(a.staging)
    enc = crypt(iso, key, decrypt=False)
    pathlib.Path(a.out).write_bytes(enc)
    vol = verify_iso(iso)
    print(f"built {a.out}: {len(enc):,} bytes ({len(enc)//SECTOR} sectors), "
          f"ISO volume {vol!r}")
    # self-check: decrypt round-trips and the device would see a valid ISO
    assert crypt(enc, key, decrypt=True) == iso
    print("round-trip OK (decrypts back to the same ISO the device will mount)")


def cmd_decrypt(a):
    body = pathlib.Path(a.input).read_bytes()
    plain = crypt(body, load_key(a.key), decrypt=True)
    verify_iso(plain)
    pathlib.Path(a.output).write_bytes(plain)
    print(f"{a.output}: {len(plain):,} bytes, ISO volume {verify_iso(plain)!r}")


def cmd_verify(a):
    body = pathlib.Path(a.input).read_bytes()
    if len(body) % SECTOR:
        raise SystemExit(f"image not aligned to {SECTOR} bytes")
    plain = crypt(body, load_key(a.key), decrypt=True)
    vol = verify_iso(plain)
    print(f"OK: {len(body):,} bytes ({len(body)//SECTOR} sectors), decrypts to "
          f"ISO 9660 volume {vol!r} — the RX2 would accept this image")


def main():
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build"); b.add_argument("staging"); b.add_argument("out")
    b.add_argument("--key", default=DEFAULT_KEY); b.set_defaults(fn=cmd_build)
    d = sub.add_parser("decrypt"); d.add_argument("input"); d.add_argument("output")
    d.add_argument("--key", default=DEFAULT_KEY); d.set_defaults(fn=cmd_decrypt)
    v = sub.add_parser("verify"); v.add_argument("input")
    v.add_argument("--key", default=DEFAULT_KEY); v.set_defaults(fn=cmd_verify)
    a = p.parse_args(); a.fn(a)


if __name__ == "__main__":
    main()
