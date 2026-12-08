# Full Spectrum Warrior – Modern Fix

A set of drop-in proxy DLLs and a settings launcher that make **Full Spectrum Warrior** (2004, PC / Steam)
work properly on modern Windows PCs. They fix the input bug, add widescreen and borderless
support, improve image quality and bring back 3D sound and EAX reverb.

**No game file is modified.** Everything is done at run time by three DLLs placed next to the
game, and every feature can be switched in `fsw_fix.ini` or in the included launcher
(`FSWConfig.exe`). To uninstall, delete the files.

> This is a fan project. It is not affiliated with or endorsed by the game's developers or
> publishers. You need your own copy of the game.

---

## Installation

1. Download `FSW-ModernFix-1.0.zip` from the [Releases](../../releases) page.
2. Open the game folder. On Steam: right-click *Full Spectrum Warrior* → *Manage* → *Browse local files*.
   It is the folder that contains `Launcher.exe` and `FSW.dll`.
3. Extract **all** files from the zip into that folder:

   | File | What it is |
   |---|---|
   | `dinput8.dll` | input fix, camera distance, menu slider fix |
   | `d3d9.dll` | graphics: widescreen, borderless, flip model, anti-aliasing, image quality |
   | `dsound.dll` | audio: DirectSound rebuilt on XAudio2, EAX 4 reverb |
   | `FSWConfig.exe` | settings launcher |
   | `fsw_fix.ini` | settings (also written by the launcher) |

4. Run `FSWConfig.exe`, check the settings, press **Save**, then **Play** (or start the game from Steam as usual).

The defaults are tuned for a modern PC: widescreen, borderless flip model, 4x MSAA, 16x anisotropic
filtering and XAudio2 sound with EAX. Set the resolution in the launcher (Video page) or in the game's own menu.

**Requirements:** Windows 10 or 11, a Direct3D 9 capable GPU (any current one), .NET Framework 4.x
for the launcher (included with Windows). Tested with the Steam version.

### Uninstall

Delete `dinput8.dll`, `d3d9.dll`, `dsound.dll`, `FSWConfig.exe`, `fsw_fix.ini` and any `fsw_*.log`
from the game folder. The launcher backs up `KeyMap.txt` to `KeyMap.txt.bak` the first time it changes it.

---

## Features

### Fixes
- **Keyboard and mouse dead in missions** – the game can hold only 2 game controllers; with more
  connected (wheels, pedals, HOTAS, some RGB keyboards and mice) its input state is corrupted.
  The fix hides game controllers from the game (`Controllers`). It also keeps working after the game
  reloads `FSW.dll` between menu and mission.
- **Menu sliders on widescreen** – the slider marker follows the bar the game squeezes in its wide
  menu mode, for drawing and for mouse dragging.
- **Borderless brightness** – in a window Direct3D ignores the game's gamma curve, so the image looked
  brighter and flatter. The fix draws the game's curve into the image (`Gamma`).

### Display
- **Widescreen** – correct 3D proportions on any aspect ratio, not stretched 4:3 (`Widescreen`).
- **Camera distance** – the squad camera can sit farther back, 2.0–4.0; the game's value is 2.0 and the
  default here is 3.0. On wide screens this shows more of the street, much like a wider field of view (`CameraDistance`).
- **Borderless window** – instead of exclusive fullscreen: fast Alt+Tab, overlays work, and the mouse stays on
  the game's monitor (`Borderless`).
- **Flip model presentation** – D3D9Ex flip model in borderless mode: the full refresh rate of the monitor,
  G-Sync/FreeSync and lower input lag (`FlipModel`).
- **VSync and frame limiter** – `VSync`, `FrameLimit`.

### Image quality
- **MSAA 2x/4x/8x** – it works even though the game renders into its own render targets and turns
  multisampling off itself (`MSAA`).
- **Anisotropic filtering** up to 16x (`Anisotropy`).
- **Texture LOD bias** – sharper distant textures (`LodBias`).
- **Bloom** – adjustable strength (`Bloom`), plus a higher-resolution bloom with cleaner edges and less
  shimmer of small lights (`BloomResolution`).
- **Sharp heat haze** – the shimmer around fires reads a full-resolution copy of the screen instead of
  a blurry 512x512 one (`HeatHaze`).
- **Post-processing** – contrast-adaptive sharpening (`Sharpen`) and FXAA (`FXAA`, `FXAASubpixel`).

### Audio
- **XAudio2 sound engine** – DirectSound is rebuilt on XAudio2, so 3D positional sound works again on
  modern Windows (`Engine`).
- **EAX 4 environmental reverb** – the game sees an EAX 4 sound card: turn on *EAX* in the game's audio
  options and its reverb environments, occlusion and obstruction are rendered (`EAX`, `ReverbGain`).

### Launcher (`FSWConfig.exe`)
Styled after the game's own menus. It covers:
- **Video:** resolution, display and image-quality options.
- **Audio:** sound engine, EAX and reverb level.
- **Keys:** a `KeyMap.txt` editor with duplicate checking.
- **General:** game language and log files.

**Default** restores the recommended settings.

---

## Settings reference

All options live in `fsw_fix.ini` next to the game. Every key is commented in the file itself.
Keys missing from the file take built-in defaults.

| Section | Key | Values |
|---|---|---|
| Input | `Controllers` | 0 = keyboard + mouse only, 1 = gamepads only, 2 = any controller |
| Input | `MaxControllers` | 0–2 |
| Input | `CoopFix` | 1 = non-exclusive keyboard/mouse (experimental) |
| Graphics | `Widescreen` | 0/1 |
| Graphics | `CameraDistance` | 0 = game, 2.0–4.0 |
| Graphics | `Borderless`, `FlipModel`, `Gamma` | 0/1 |
| Graphics | `VSync` | -1 = game, 0 = off, 1 = on |
| Graphics | `FrameLimit` | fps, 0 = none |
| Graphics | `Anisotropy` | 0, 2, 4, 8, 16 |
| Graphics | `MSAA` | 0, 2, 4, 8 |
| Graphics | `LodBias` | e.g. -0.5 … -2.0, 0 = game |
| Graphics | `Bloom` | 0.0–1.0 |
| Graphics | `BloomResolution` | 1 = game, 2, 3 |
| Graphics | `HeatHaze` | 0 = off, 1 = game, 2 = sharp |
| Graphics | `Sharpen` | 0 = off, 0.1–1.0 |
| Graphics | `FXAA`, `FXAASubpixel` | 0/1, 0.0–1.0 |
| Graphics | `HUD43` | 0 = off, 1 = missions, 2 = everywhere (mission HUD in a 4:3 box) |
| Audio | `Engine` | 0 = Windows DirectSound, 1 = XAudio2 |
| Audio | `EAX`, `ReverbGain` | 0/1, 0.0–4.0 |
| General | `Log`, `InputLog`, `FileLog`, `GraphicsLog` | 0/1 – diagnostic logs (`fsw_*.log`) |

---

## Known limitations

- The PC version reads a gamepad but never lets you bind its buttons, so this fix does not add
  gamepad support. Use Steam Input if you want a pad.
- The EAX *distortion* effect is not rendered (the reverb is).
- Online play: the original GameSpy servers are gone. Other community tools that redirect the game
  to OpenSpy can be used alongside this fix.

---

## Building from source

- **DLLs:** Visual Studio 2022 or newer with the C++ x86 tools. Run `tools\build_d3d9.bat`,
  `tools\build_dinput8.bat` and `tools\build_dsound.bat`.
- **Launcher:** the .NET Framework 4.x C# compiler that ships with Windows. Run `tools\build_launcher.bat`.

Output goes to `out\build\`. `tools\test_*.cpp` are small test programs for the proxies.
`docs\` holds the technical notes: the input bug analysis, the D3D9 and DirectSound proxies, the PAK
format and the launcher.

The DLLs need nothing extra at run time: they are statically linked. The FXAA, sharpening and bloom
shaders are compiled at run time with Windows' own `d3dcompiler_47.dll`.

---

## License

The code of this project is released under the **MIT License** – see [LICENSE](LICENSE).

*Full Spectrum Warrior* and all related names, trademarks and game content belong to their
respective owners. This repository contains no game files or game assets, except the launcher icon,
which is taken from the game.

### Third-party notices
- **EAX 4.0** structure layouts and property identifiers follow Creative Labs' public EAX 4 SDK
  headers. EAX is a trademark of Creative Technology Ltd.
- The **EAX reverb environment preset values** match those in OpenAL Soft (`al/eax/presets.hpp`,
  LGPL-2.0 or later), which derive from Creative's published EFX/EAX presets.
- **FXAA** and **contrast-adaptive sharpening** are this project's own implementations of the
  publicly described techniques (FXAA by Timothy Lottes / NVIDIA, CAS by AMD FidelityFX). They
  contain no code from those projects.
- XAudio2, X3DAudio, DirectInput, DirectSound and Direct3D are Microsoft Windows components, used
  through the system.
