#!/usr/bin/env python3
"""rx2_bridge.py — the "glass" of the emulator.

Serves the emulated RX2 screen to a browser and injects control events back in:
  * GET  /            -> a tiny HTML page that polls the screen
  * GET  /screen.png  -> current framebuffer (/dev/fb0 in the sysroot) as PNG
  * POST /control     -> {"event":"play","deck":1} etc, written to the control FIFO

No third-party deps: PNG is encoded with the stdlib (zlib). The framebuffer is the
file the fbshim redirects rbp's drawing into. Byte order from fbshim = BGRA.

STATUS: screen-out works once rbp draws. Control-in writes raw JSON lines to the
control FIFO for now; the exact on-wire SPI frame per event is the next mapping job
(see config/controls.json and docs/STATUS.md).
"""
import argparse, json, os, struct, zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

CFG = {}

def fb_to_png(path, w, h):
    try:
        with open(path, "rb") as f:
            raw = f.read(w * h * 4)
    except OSError:
        raw = b"\x00" * (w * h * 4)
    if len(raw) < w * h * 4:
        raw += b"\x00" * (w * h * 4 - len(raw))
    # BGRA -> RGBA, prepend PNG filter byte (0) per scanline
    rows = bytearray()
    stride = w * 4
    for y in range(h):
        rows.append(0)
        line = raw[y * stride:(y + 1) * stride]
        rows += bytes(line[i + off] for i in range(0, stride, 4) for off in (2, 1, 0, 3))
    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data +
                struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff))
    sig = b"\x89PNG\r\n\x1a\n"
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)  # 8-bit RGBA
    idat = zlib.compress(bytes(rows), 6)
    return sig + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")

PAGE = b"""<!doctype html><meta charset=utf-8><title>XDJ-RX2 (emulated)</title>
<style>body{background:#111;margin:0;display:grid;place-items:center;height:100vh;font:14px system-ui;color:#ccc}
img{image-rendering:pixelated;max-width:98vw;border:1px solid #333}</style>
<img id=s><div id=st>connecting...</div><script>
const s=document.getElementById('s'),st=document.getElementById('st');
function tick(){s.src='/screen.png?'+Date.now();}
s.onload=()=>{st.textContent='live';};s.onerror=()=>{st.textContent='no frame yet';};
setInterval(tick,100);tick();
// keyboard -> control injection (placeholder mapping; see config/controls.json)
addEventListener('keydown',e=>{fetch('/control',{method:'POST',body:JSON.stringify({key:e.key})});});
</script>"""

class H(BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        if self.path == "/" or self.path.startswith("/index"):
            self._send(200, "text/html", PAGE)
        elif self.path.startswith("/screen.png"):
            png = fb_to_png(CFG["fb"], CFG["w"], CFG["h"])
            self._send(200, "image/png", png)
        else:
            self._send(404, "text/plain", b"not found")
    def do_POST(self):
        n = int(self.headers.get("content-length", 0))
        body = self.rfile.read(n) if n else b"{}"
        try:
            with open(CFG["control"], "w") as f:   # raw passthrough for now
                f.write(body.decode("utf-8", "replace") + "\n")
        except OSError:
            pass
        self._send(200, "application/json", b'{"ok":true}')
    def _send(self, code, ctype, body):
        self.send_response(code); self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body))); self.end_headers()
        self.wfile.write(body)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sysroot", required=True)
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--w", type=int, default=800)
    ap.add_argument("--h", type=int, default=480)
    a = ap.parse_args()
    CFG.update(fb=os.path.join(a.sysroot, "dev/fb0"),
               control=os.path.join(a.sysroot, "dev/rx2-control"),
               w=a.w, h=a.h)
    print(f"bridge: http://localhost:{a.port}  screen {a.w}x{a.h}  fb={CFG['fb']}")
    ThreadingHTTPServer(("0.0.0.0", a.port), H).serve_forever()

if __name__ == "__main__":
    main()
