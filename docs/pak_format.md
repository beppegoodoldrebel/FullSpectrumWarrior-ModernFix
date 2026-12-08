# FSW .PAK format (PC) and `tools/fsw_pak.py`

A PAK (`Chapters\*.pak`) is a memory image saved by the engine at build time, not an archive:

- `0x000`-`0x800`: header. `+0x180` size of the image block, `+0x184` size of the next block,
  `+0x1A0` address of the level directory, `+0x1A4` address of the main directory (addresses
  are those of the build machine). `+0x1D4` size of the last block. File size =
  0x800 + `[+0x180]` + `[+0x184]` + `[+0x1D4]`.
- `0x800`: the image. Pointers inside are absolute; the image base is page aligned
  (0x4AAFC000 for every chapter PAK, 0x4ABBF000 for Shell.pak). file offset = 0x800 + ptr - base.
- Directory: dword count, then count x { name hash, size, pointer }. The name hash is the
  engine's string id (CRC-32 MSB-first, case-folded, FSW.DLL 0x103e6cd0; `tools/fswhash.py`).
  This is what the game's file open (0x103edde0) searches after the override index.

Named files (both directories): menu CSVs, `ai/camera/rules/ui/health/console.ini`, VO CSVs,
`*.stream` (paths / camera moves / images), `<lang>.lip`, `*-Mem.xwb` sound banks, `Credits.dat`,
and per level `level.cell/.occ/.smp/.sky/.ltr/.mopp` plus the level file named after the chapter.
Everything else in a PAK (models, textures, animations, scripts) is engine objects inside the
image, reached through pointers and not through names: not extractable as files without
reversing those object layouts.

`console.ini` is in every chapter PAK with size 0 (a development console's config, empty).

Menu CSVs (Shell.pak) describe every screen as data: controls with normalised 0..1 positions,
text ids and the function they call. They could be overridden through the (removed) `ModFolder` option, see docs/cheats.md.
VIDEOMENU.CSV has a hidden "Anti-Aliasing" checkbox (`IsAntiAliasing`, options +0x298, passed to
the renderer init 0x1045b4a0). Test 2026-12-07 (checkbox unhidden through Override, proxy MSAA=0):
the menu loaded from Override, but the device was created with ms=0 and never Reset: on PC the
option has no effect (Launcher.exe creates the device). Test file removed; the proxy's MSAA is the AA.

## Tool
    python -I tools/fsw_pak.py list    "<game dir>" <pak> [...]
    python -I tools/fsw_pak.py extract "<game dir>" <out dir> <pak> [...]
Names are recovered by hashing every string found in FSW.DLL and the PAKs (all 979 files of the
15 PAKs get a name). Extracting all PAKs: 276 MB, 979 files (2026-12-07). The ini files are
identical in every chapter.
