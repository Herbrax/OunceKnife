#!/usr/bin/env python3
"""Install the OunceKnife hbmenu icon (256x256 JPEG) from the logo asset."""
import shutil
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / "assets" / "logos" / "ounceknife.jpg"
TARGET = ROOT / "OunceKnife.jpg"


def main() -> None:
    im = Image.open(SOURCE)
    if im.size == (256, 256) and im.format == "JPEG":
        shutil.copyfile(SOURCE, TARGET)
    else:
        im.convert("RGB").resize((256, 256), Image.Resampling.LANCZOS).save(TARGET, quality=92)
    print("wrote OunceKnife.jpg")


if __name__ == "__main__":
    main()
