Place save packages under Save/:

  Save/<Folder>/savedata.txt                     package (depth 1, any name)
  Save/<Folder>/<Folder>/savedata.txt            package (depth 2)
  Save/<Folder>/<Folder>/<Folder>/savedata.txt   package (depth 3)

Without savedata.txt a package must be a title-ID folder:

  Save/<TitleID>/...                             fallback raw/bundle package
  Save/<GameName>/<TitleID>/...                  fallback raw/bundle package
  Save/<GameName>/<TitleID>/<Package>/...        optional grouping

<TitleID> is a 16-hex token; it can also be embedded in a folder name like
010042D022AEA000-OtherText and will be extracted. The game name is inferred
from the bundled title database when savedata.txt does not set it.

Game folder examples (aliases still accepted):
  Minecraft/        Minecraft (Bedrock Edition)
  Seedsow/          Seedsow Lullaby Demo/, Seedsow Lullaby/, Seedsow Demo/
  Civilization7/    Civ7/, Civilization VII/

Each package folder can contain either:
  - the save files/folders directly (mirroring the installed save root),
    e.g. a JKSV dump (root .nx_save_meta.bin is ignored), or
  - a gamevault-style files/ folder next to manifest.txt/seal.bin/etc.
    (OunceKnife uses files/ as the save tree and ignores the metadata), or
  - legacy save-<id>/files/.

Optional savedata.txt in the package folder:
  name = My Save
  description = Exploit savefile note
  title_id = 010042D022AEA000

name aliases: title, label; description aliases: note, notes;
title_id aliases: titleid, title-id, id. A plain first non-empty line is used
as the name if no name= key is present. title_id.txt in the package overrides
savedata.txt. Title ID precedence: package title_id.txt -> savedata.txt
title_id -> source title_id.txt -> folder name title ID -> built-in alias.

Built-in title IDs:
  Minecraft        0100D71004694000
  Seedsow          010042D022AEA000
  Civilization VII 0100C3601518C000
Any other 16-hex title ID is supported too.
