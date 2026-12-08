# Cheat codes in FSW.DLL (PC)

Extras -> Cheat Codes -> `APPLY_CHEAT` -> 0x101ab270 -> CCheatCodeManager check 0x1018bd90.
The typed text is hashed with the engine's string id (0x103e6cd0 / 0x103e6d80: CRC-32,
MSB-first table at 0x106e09e0, characters case-folded through the table at 0x106e0de0,
see `tools/fswhash.py`) and compared with 8 constants. A match sets bits in the manager's
flags (+0x10, saved in the profile at +0x180); `IsCheat(bit)` is 0x1018bfc0.

| Code | Hash | Effect in code |
|---|---|---|
| APANPAPANSNALE9 | 0x00497326 | flags \|= 0x3 (all chapters, per cheat sites) |
| LASVEGAS | 0x406b3328 | calls 0x1000d945 on the profile (all bonuses, per cheat sites) |
| BULGARIANNINJA | 0x8ac80283 | 0x10 (cloak / stealth, per cheat sites) |
| CANADIANVISION | 0x0b9ad065 | 0x20 (enemies on GPS) |
| NAKEDOP4 | 0xfacd09e2 | 0x40 (OPFOR without cover) |
| MERCENARIES | 0x8ddd28c8 | 0x80 (unlimited ammo) |
| ROCKETARENA | 0xd8d2fda0 | 0x100 (unlimited rockets and grenades) |
| NICKWEST | 0x7fc9df04 | 0x200 (big heads) |

Not accepted on PC: HA2P1PY9TUR5TLE (0x8c6c64a3, the Xbox "Army version") and SWEDISHARMY.
Their hashes appear nowhere in FSW.DLL and the English text has no Army-version strings:
the Army version was left out of the PC port. Bit 0x8 is not set by any code: it is tested
together with profile +0xc14 to add the "Iron" difficulty to the list (0x101b39b0).

# Other notable things in FSW.DLL (2026-12-07 scan)

- Tuning files `camera.ini` ([GlobalCameraSettings]: tilt limits, default radius, speeds, wall
  avoidance), `health.ini` ([Health]: cover protection, HP/injury modifiers per difficulty,
  burst sizes) and `ai.ini` ([AI]: ~80 soldier AI parameters). Copies live in the chapter PAKs.
  The code opens camera.ini for reading ("rb") and writing ("w") through the file class
  0x103ee340 (loaders 0x101f7df0 / 0x101f7970, ai.ini 0x100ce330, health.ini 0x10152320).
  Whether a loose file in the game folder overrides the PAK copy: to be measured with
  `[General] FileLog=1` (dinput8 proxy, writes fsw_files.log: kernel32 CreateFileA/W,
  GetFileAttributesA, FindFirstFileA, each path and result once with the calling module).
- Co-op uses GameSpy (master/available/natneg/peerchat .gamespy.com, closed in 2014; OpenSpy
  could replace them) and has a direct-IP join; lockstep turns with a desync debug log.
- Leftovers: Xbox Live screens (friends, save trading), E3 demo bits
  (CTechnicalSummonerDemo, E3_trucksmoke, OPTIONSMENU_DEMO.CSV).

## FileLog run 1 (2026-12-07)
At start-up FSW.DLL scans the folders with FindFirstFile (`.\*.*`, `.\Chapters\*.*`,
`.\Cinematics`, `.\Language`, `.\Movies`, `.\Saves`, `.\Audio`), then opens Shell.pak and the
chapter PAK. No CreateFile for the .ini files: they come from the PAK. The ini files are plain
text in the PAKs, 0-padded between files (Chapter1_1.PAK: ai.ini at 0x12AE710, camera.ini at
0x12AEF10, then [Rules] + HUD + [Health] text). Extracted copies: out\pak_ini.
Test 2: camera.ini copied to the game folder with `_DefaultRadius` 2.0 -> 3.0, to see
whether a loose file overrides the PAK copy (the folder scan suggests it might).
Result (run 2): no effect and no CreateFile for camera.ini: loose files do NOT override PAK content (test file removed). An override would need the proxy to patch the ini text while the PAK is read (ReadFile/mapping hook, same length).

## Loose-file override (development feature; proxy option removed 2026-12-08)
FSW.DLL file open 0x103edde0 (thiscall name, mode): provider hook [0x107e7858] (never set) ->
names with a path or write modes go straight to `_open` -> name hash (0x103e6cd0) looked up in
the OVERRIDE index (count 0x107e7860, tree root 0x107e7864, entry +0x18 hash, +0x1c folder id,
path "%s\%s") -> audio index (0x107e787c, filled by scanner 0x103ee160 for .\Audio and the
DVD drive) -> PAK entries (list 0x107e7870) -> search path (0x103ec2d0). The override index is
filled by the recursive scanner 0x103ee260 (cdecl dir, recurse), which nothing calls in the
shipped game. dinput8 proxy `[General] ModFolder=<folder>`: hooks the file open of each FSW.DLL
instance (patched when it calls DirectInput8Create) and runs the scanner on the folder at the
first open. FileLog=1 also logs every name the game asks for ("FSW open").
Result (2026-12-07): first try did nothing (DirectInput8Create reached the proxy through the Steam
overlay's hook, so the caller was gameoverlayrenderer.dll; now FSW.DLL is found by
GetModuleHandle). Second try CONFIRMED by the user: Override\camera.ini (_DefaultRadius 4.0)
is read (CreateFileA Override\camera.ini) and the camera changed.
Removed 2026-12-08 at the user's request (not needed): the proxy no longer has ModFolder; only the
FileLog hook on the file open remains. The notes above are kept to re-create it.
Names the game asks for by name (FileLog "FSW open", Chapter1_1): Italian.lip/.lng, *-Mem.xwb,
menu CSVs (ControlTemplate, THQMenu, MainMenu, PlayMenu, SoloDeployMenu, PauseMenu, ...),
ai.ini, health.ini (object HP), rules.ini (hit chances, cover, injuries), ui.ini (HUD: cursor,
markers, compass), camera.ini, level.mopp/.cell/.occ/.smp/.sky/.ltr, VOAI.csv, VOReports.csv,
KeyMap.txt. Text copies from Chapter1_1.PAK: out\pak_ini (rules/ui/health split by section).
