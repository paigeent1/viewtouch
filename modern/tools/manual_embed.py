#!/usr/bin/env python3
"""The manual with its pictures inside it (data: addresses), for making the PDF.

  manual_embed.py manual.html OUT.html

LibreOffice (an update between 2026-11-25 and 2026-12-29) leaves pictures linked from an HTML file out of a headless
conversion without saying so: the PDF had 238 pages and no pictures. Stops, naming it, on a missing picture."""
import base64
import mimetypes
import pathlib
import re
import sys

src, out = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
missing, count = [], 0


def embed(m):
    global count
    f = src.parent / m[2]
    if m[2].startswith("data:"):
        return m[0]
    if not f.is_file():
        missing.append(m[2])
        return m[0]
    count += 1
    kind = mimetypes.guess_type(f.name)[0] or "image/png"
    return f"{m[1]}data:{kind};base64,{base64.b64encode(f.read_bytes()).decode()}{m[3]}"


text = re.sub(r'(<img\b[^>]*?\bsrc=")([^"]+)(")', embed, src.read_text(encoding="utf-8"))
if missing:
    sys.exit("Missing pictures:\n" + "\n".join(sorted(set(missing))))
out.write_text(text, encoding="utf-8")
print(f"{count} pictures inside {out.name}")
