#!/usr/bin/env python3
"""Generate premultiplied RGBA logo arrays for the OunceKnife UI renderer."""
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
DIM = 128

LOGOS = [
    ("ok_logo_ounceknife", "ounceknife.png", "OK_LOGO_OUNCEKNIFE"),
    ("ok_logo_exfat", "exfat.png", "OK_LOGO_EXFAT"),
]


def emit_array(name: str, pixels: list[int]) -> str:
    out = [f"const unsigned int {name}[{len(pixels)}] = {{"]
    row = []
    for value in pixels:
        row.append(f"0x{value:08x}u,")
        if len(row) == 8:
            out.append("    " + "".join(row))
            row = []
    if row:
        out.append("    " + "".join(row))
    out.append("};")
    out.append("")
    return "\n".join(out)


def main() -> None:
    header = ["#pragma once", "", "#include <stddef.h>", ""]
    source = ['#include "logos_data.h"', ""]
    for sym, filename, macro in LOGOS:
        im = Image.open(ROOT / "assets" / "logos" / filename).convert("RGBA")
        im = im.resize((DIM, DIM), Image.Resampling.LANCZOS)
        pixels = []
        for r, g, b, a in im.getdata():
            pr = (r * a + 127) // 255
            pg = (g * a + 127) // 255
            pb = (b * a + 127) // 255
            pixels.append(pr | (pg << 8) | (pb << 16) | (a << 24))
        header.append(f"#define {macro}_DIM {DIM}")
        header.append(f"extern const unsigned int {sym}[{DIM * DIM}];")
        header.append("")
        source.append(emit_array(sym, pixels))

    hpath = ROOT / "include" / "logos_data.h"
    cpath = ROOT / "source" / "logos_data.c"
    htext = "\n".join(header).replace("\n\n\n", "\n\n").rstrip() + "\n"
    ctext = "\n".join(source).replace("\n\n\n", "\n\n").rstrip() + "\n"
    hpath.write_text(htext, encoding="utf-8", newline="\n")
    cpath.write_text(ctext, encoding="utf-8", newline="\n")
    print("logos_data generated")


if __name__ == "__main__":
    main()
