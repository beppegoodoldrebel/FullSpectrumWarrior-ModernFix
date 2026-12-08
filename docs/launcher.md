# FSWConfig.exe - settings launcher

`src/launcher/FSWConfig.cs`, built by `tools/build_launcher.bat` with the C# compiler that ships
with .NET Framework 4.x (C# 5: no string interpolation, no `?.`). One exe, no install; put it in
the game folder (next to Launcher.exe). Interface in English only.

It only edits files the game or the fix already read:

| Page | File | Notes |
|---|---|---|
| Video | `Resolution.cfg` (`w h x`, x kept), `fsw_fix.ini` [Graphics] | modes of the primary monitor (32 bpp, >= 640x480); Widescreen, CameraDistance, Borderless, VSync, FrameLimit, Anisotropy, MSAA, FXAA, FXAASubpixel, Sharpen, Bloom, BloomResolution, HeatHaze, FlipModel, LodBias |
| Audio | `fsw_fix.ini` [Audio] | Engine, EAX, ReverbGain |
| Keys | `KeyMap.txt` | key names = FSW.DLL's table (F1..WHEELDOWN, MOUSE3..7 only); 3 keys per command; duplicates block saving; arrows (MOVE_*) fixed; comment lines kept; first save backs up `KeyMap.txt.bak` |
| General | `Language.cfg` (1..7), `fsw_fix.ini` [General] | Log |

The ini is written with WritePrivateProfileString (comments kept). A missing `fsw_fix.ini` is
created from the embedded `dist/fsw_fix.ini`.

"Play" saves and starts the game. As a Steam launch option
`"<game dir>\FSWConfig.exe" %command%` it starts the command line Steam passes (overlay, Steam
Input and play time keep working); without arguments it starts `Launcher.exe`.

No controller page: the PC game does not bind pad buttons to commands, so [Input] Controllers stays 0 (edit fsw_fix.ini by hand if needed).

Look: copies the game's menus (Shell.pak CSVs and a menu screenshot): generated map background
with a grid, yellow ruler and dashed line, pale glowing frame, red title bar with a gold glow whose
arrows change the page, red `< value >` selectors (on/off too), red ruler sliders, red buttons,
white small-caps labels and grey values. Font: Copperplate Gothic if installed (the game's), else
Verdana. All controls are painted by hand (Theme, Selector, Toggle, NumberSelector, RulerSlider,
RedButton, TitleBar); sizes scale with the DPI (Theme.S).
