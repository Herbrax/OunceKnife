#!/usr/bin/env python3
"""Generate the bundled title-ID -> game-name lookup (source/titles_data.c).

The source mapping lives in assets/titles.tsv (ID<TAB>Name, sorted by ID).
Use `python tools/gen_titles.py --update sw1.wiki sw2.wiki US.en.json` to
rebuild assets/titles.tsv from Switchbrew Title_list/Games + Switch_2:Title_list/Games
wikitext and blawar/titledb US.en.json.
"""

import json
import re
import sys
import unicodedata
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TSV = ROOT / "assets" / "titles.tsv"
OUT_C = ROOT / "source" / "titles_data.c"
OUT_H = ROOT / "include" / "titles_data.h"

# Names verified/needed by OunceKnife itself (override any external source).
MANUAL = {
    "0100D71004694000": "Minecraft (Bedrock Edition)",
    "010042D022AEA000": "Seedsow Lullaby",
    "0100C3601518C000": "Sid Meier's Civilization VII",
    "04008A90274EC000": "Minecraft: Nintendo Switch 2 Edition",
}


def norm_name(s: str) -> str:
    s = s.replace("\ufeff", "")
    for a, b in [
        ("\u2122", ""), ("\u00ae", ""), ("\u00a9", ""),
        ("\u2019", "'"), ("\u2018", "'"),
        ("\u201c", '"'), ("\u201d", '"'),
        ("\u2013", "-"), ("\u2014", "-"), ("\u2212", "-"),
        ("\u2026", "..."), ("\u00d7", "x"), ("\u2022", "-"),
        ("\u266a", ""), ("\u00a0", " "),
    ]:
        s = s.replace(a, b)
    s = unicodedata.normalize("NFKD", s).encode("ascii", "ignore").decode("ascii")
    s = re.sub(r"\s+", " ", s).strip()
    if len(s) > 120:
        s = s[:120].rstrip()
    return s


def parse_switchbrew(path: Path) -> dict[str, str]:
    out: dict[str, str] = {}
    text = path.read_text(encoding="utf-8", errors="replace")
    for line in text.splitlines():
        if not line.startswith("|"):
            continue
        cells = [c.strip() for c in line[1:].split("||")]
        if len(cells) < 2:
            continue
        if not re.fullmatch(r"0[14][0-9A-Fa-f]{14}", cells[0]):
            continue
        name = cells[1]
        name = re.sub(r"\[\[([^|\]]*\|)?([^\]]*)\]\]", r"\2", name)
        name = re.sub(r"<ref[^>]*>.*?</ref>", "", name, flags=re.S)
        name = re.sub(r"<[^>]+>", "", name)
        name = re.sub(r"\[https?://[^ \]]+ ([^\]]+)\]", r"\1", name)
        name = re.sub(r"\{\{[^}]*\}\}", "", name)
        name = name.replace("'''", "").replace("''", "")
        name = name.replace("&amp;", "&").replace("&nbsp;", " ")
        name = norm_name(name)
        tid = cells[0].upper()
        if name and tid not in out:
            out[tid] = name
    return out


def parse_titledb(path: Path) -> dict[str, str]:
    out: dict[str, str] = {}
    data = json.loads(path.read_text(encoding="utf-8", errors="replace"))
    for v in data.values():
        tid = (v.get("id") or "").upper()
        if not re.fullmatch(r"[0-9A-F]{16}", tid):
            continue
        name = norm_name(v.get("name") or "")
        if name and tid not in out:
            out[tid] = name
    return out


def update_tsv(sw1: Path, sw2: Path, titledb: Path) -> None:
    names: dict[str, str] = {}
    # Switchbrew first (preferred names), titledb fills the rest.
    names.update(parse_switchbrew(sw1))
    names.update(parse_switchbrew(sw2))
    trust = set(names)
    for tid, name in parse_titledb(titledb).items():
        if tid not in names:
            names[tid] = name
    names.update(MANUAL)
    rows = sorted(names.items(), key=lambda kv: int(kv[0], 16))
    TSV.parent.mkdir(parents=True, exist_ok=True)
    with TSV.open("w", encoding="ascii", newline="\n") as f:
        for tid, name in rows:
            f.write(f"{tid}\t{name}\n")
    print(f"titles.tsv written: {len(rows)} entries ({len(trust)} from Switchbrew/titledb overlap)")


def c_escape(s: str) -> str:
    return s.replace("\\", "\\\\").replace('"', '\\"')


def generate() -> None:
    rows: list[tuple[int, str]] = []
    for line in TSV.read_text(encoding="ascii").splitlines():
        if not line or line.startswith("#"):
            continue
        parts = line.split("\t", 1)
        if len(parts) != 2:
            continue
        tid, name = parts[0].strip().upper(), parts[1].strip()
        if not re.fullmatch(r"[0-9A-F]{16}", tid) or not name:
            continue
        rows.append((int(tid, 16), name))
    rows.sort(key=lambda r: r[0])
    # de-duplicate IDs (keep first)
    seen = set()
    uniq = []
    for tid, name in rows:
        if tid in seen:
            continue
        seen.add(tid)
        uniq.append((tid, name))
    rows = uniq

    offsets = []
    pos = 0
    blob_lines = []
    for _, name in rows:
        offsets.append(pos)
        pos += len(name) + 1
        blob_lines.append('    "' + c_escape(name) + '\\0"')

    hdr = [
        "#pragma once",
        "",
        "#ifdef __cplusplus",
        'extern "C" {',
        "#endif",
        "",
        f"#define OK_TITLE_ID_COUNT {len(rows)}",
        "extern const unsigned int ok_title_id_count;",
        "extern const unsigned long long ok_title_ids[];",
        "extern const unsigned int ok_title_name_offsets[];",
        "extern const char ok_title_names[];",
        "",
        "#ifdef __cplusplus",
        "}",
        "#endif",
        "",
    ]
    OUT_H.write_text("\n".join(hdr), encoding="utf-8")

    src = [
        '#include "titles_data.h"',
        "",
        "const unsigned int ok_title_id_count = OK_TITLE_ID_COUNT;",
        "",
        "const unsigned long long ok_title_ids[OK_TITLE_ID_COUNT] = {",
    ]
    for i in range(0, len(rows), 6):
        src.append("    " + ", ".join(f"0x{tid:016X}ULL" for tid, _ in rows[i:i + 6]) + ",")
    src += ["};", ""]
    src.append("const unsigned int ok_title_name_offsets[OK_TITLE_ID_COUNT] = {")
    for i in range(0, len(offsets), 10):
        src.append("    " + ", ".join(str(x) for x in offsets[i:i + 10]) + ",")
    src += ["};", ""]
    src.append("const char ok_title_names[] =")
    src += blob_lines
    src += [";", ""]
    OUT_C.write_text("\n".join(src), encoding="utf-8")
    print(f"titles_data generated: {len(rows)} titles, {pos} name bytes")


def main() -> None:
    if len(sys.argv) >= 5 and sys.argv[1] == "--update":
        update_tsv(Path(sys.argv[2]), Path(sys.argv[3]), Path(sys.argv[4]))
    elif len(sys.argv) != 1:
        print("usage: gen_titles.py [--update sw1.wiki sw2.wiki US.en.json]")
        raise SystemExit(2)
    generate()


if __name__ == "__main__":
    main()
