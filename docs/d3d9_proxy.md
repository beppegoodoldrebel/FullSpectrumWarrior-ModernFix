# d3d9.dll proxy

## How the game uses Direct3D 9
- `Launcher.exe` imports `Direct3DCreate9` and creates the device (0x401760):
  - size from `Resolution.cfg` (`width height flag`, the flag at 0x40d062 forces mixed vertex
    processing), A8R8G8B8 back buffer x1, `SwapEffect DISCARD`, auto depth D24S8,
    `Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER`;
  - fullscreen at the desktop refresh rate (`GetAdapterDisplayMode`), interval DEFAULT (vsync);
    windowed (0x40d060) with interval IMMEDIATE;
  - behaviour 0x50 (HW VP + pure device) or 0x80 (mixed).
- The Launcher's 0x401 message handler (0x401460) calls `PreReset`, `Reset`, `PostReset` of FSW.DLL.
- FSW.DLL also imports `Direct3DCreate9` (one call, 0x10481168) and draws with the Launcher's device.

## Proxy (`src/d3d9/d3d9.cpp`)
- Loaded by Launcher.exe at start-up and pinned, so FSW.DLL reloads do not matter.
- No interface wrappers: entries of the IDirect3D9 / IDirect3DDevice9 vtables are patched.
  The device vtable is on the heap and d3d9 rewrites entries (SetSamplerState during `Reset`),
  so hooks are re-applied after `Reset` and every `Present` (found with `tools/test_d3d9.cpp`).
- Options (`fsw_fix.ini` [Graphics], defaults = original): `VSync`, `FrameLimit` (waitable
  high-resolution timer), `Anisotropy` (LINEAR min filter -> ANISOTROPIC), `MSAA` (see below;
  if `CreateDevice` fails with the options it retries with the game's parameters).
- MSAA on the back buffer (first attempt) BROKE the game (menu stops rendering): the game draws
  into its own render-target textures (2560x1440 x3, 844x475 x2, 512x512, 256x64 at 2560x1440)
  with the auto depth buffer, which became multisampled.
- MSAA now (2026-12-07), "twins": the present parameters are left alone. Every render target as
  large as the back buffer (the game's 2560x1440 textures and the back buffer) gets a
  multisampled twin (`CreateRenderTarget`, created on first bind, initial content copied), and
  the depth buffer used with it a multisampled depth twin. Hooks: `SetRenderTarget` (RT0) binds
  the twin; `SetDepthStencilSurface` binds the depth twin while a twin is bound (the real one with
  smaller targets); `GetRenderTarget` / `GetDepthStencilSurface` return the game's own surfaces.
  Draws and target clears mark the bound twin dirty; a dirty twin is resolved (`StretchRect`
  NONE) into the game's surface when the game leaves it (`SetRenderTarget` of another target),
  samples it (`SetTexture`), copies from it (`StretchRect`, `GetRenderTargetData`), and for the
  back buffer before post-processing and `Present`. A `StretchRect` into a surface with a twin
  marks the twin stale (refreshed on the next bind). Depth/stencil clears without rects are
  owed to the other depth variant and applied when it is next bound. All twins and our
  references are released before `Reset` and rebuilt after it. PUREDEVICE is stripped.
  Logs: one line per twin, stats every 2000 frames. Known: we hold references to the game's
  bound surfaces, so the device's final `Release` does not reach 0 (exit only).
  Test: `tools/test_msaa.cpp` (scene into a screen-sized RT texture with depth, composite 1:1,
  direct draw into the back buffer, read back; counts edge pixels with in-between values,
  checks depth, Get* identity, Reset): MSAA=0 -> 0 edge pixels, MSAA=4 -> 485 + 279, MSAA=8,
  and MSAA=4 with FXAA + Sharpen all pass. Installed with MSAA=4: confirmed working in game by
  the user (2026-12-07).
- `Widescreen=1` (confirmed working at 2560x1440 on 2026-12-06: 3D proportions, HUD and menus
  fine): the renderer's GetAspect (vtable +0x48; base 0x10401ed0 returns
  rdata 4/3, DX9 renderer 0x10465990 returns the .data float 0x106e6460 = 4/3, never written)
  gets width/height written by the proxy each Present (FSW.DLL reloads reset it). The engine
  already computes (4/3)/aspect at 0x1030b231. Other uses of the rdata 4/3 constant:
  0x101d76c2, 0x10315477 (unclear yet).
- `FXAA=1` (`src/d3d9/fxaa.h`, own ps_3_0 implementation compiled at run time with the system
  d3dcompiler_47.dll): in Present, back buffer -> texture (StretchRect), full-screen quad with
  the shader back into the back buffer. State saved with a D3DSBT_ALL state block, so the device
  is created without D3DCREATE_PUREDEVICE when FXAA is on. Copy texture and state block are
  released before Reset. Applied to the whole frame (HUD included). Checked with
  `tools/test_d3d9.cpp ... shot` + `tools/bmpcmp.py`.
- `Sharpen=0..1` (`kSharpenHlsl` in `src/d3d9/fxaa.h`): contrast-adaptive sharpening, own
  implementation of the CAS idea; runs after FXAA in the same post-processing chain (one copy
  texture, one state block). Leaves pure black/white and strong edges alone.
- `Borderless=1`: when the game asks for fullscreen the device is created windowed and the game's
  window becomes a WS_POPUP covering its monitor (re-applied at every Reset); the cursor is
  clipped to that window while it is in the foreground. Tested with `test_d3d9.exe ... fs`.
- `HUD43=1`, second version (run 7 showed the first one squeezed nothing: the VSH2D shaders only
  composite off-screen render targets; the real menus/HUD are pre-transformed XYZRHW draws, about
  25 per frame, mostly `DrawPrimitive` from vertex buffers, untouched by the viewport):
  a pre-transformed draw (no vertex shader, no ps_3_0 pixel shader) into the back buffer or a
  screen-sized RT, not sampling a game RT texture, is drawn with a vs_2_0 shader generated (at
  run time, d3dcompiler_47) for its vertex declaration: POSITIONT read as POSITION,
  x' = x * (H*4/3)/W + x0, then pixels -> clip space for the current viewport, times 1/rhw;
  colours (default white/black), fog = specular alpha and texture coordinates pass through.
  Constants c250-c251 saved/restored; FVF or declaration restored after the draw; our own
  post-processing passes are excluded. Harness: XYZRHW triangle, UP quad and VB strip all land in
  x 27..292 at 320x200. The log lists each distinct 2D draw kind once ("HUD43 draw: ...", with the
  bounding box when the vertices are readable). Text gets resampled (scale 0.75 at 2560x1440).
  Run 8: HUD and menus fine, but a full-screen 2D lighting/tint layer was squeezed too (visible
  edge at the 4:3 border). The game's VBs are DEFAULT DYNAMIC|WRITEONLY (positions not readable),
  so the shader keeps vertices lying on the screen edges (x <= 0.5 or x >= W-1.5, constant c252)
  in place: full-screen layers stay full width, elements inside are mapped. A HUD panel touching
  a screen edge would get stretched.
  Run 9: user found menu buttons and thumbnails too narrow (the menus are laid out by the game for
  the real screen). Now `HUD43=1` applies only when the previous frame had a 3D scene (>= 20
  draws that are neither pre-transformed nor VSH2D), i.e. in missions; `HUD43=2` = everywhere.
  Run 11 (frame dumps via shadowed dynamic VBs, `out/d3d9_run11_dumps.log`): in missions the
  pre-transformed draws are full-screen untextured quads (z 1, kept by the edge rule), a 512x512
  and a full-screen textured quad (tex sampled from the game, z 0.9), and otherwise only
  3D-anchored things or pixel-sized text: squad labels (untextured arrow + text drawn twice with
  a 2 px shadow, font texture), enemy "?" markers (~19x26 px), 96x72 icons, the compass strip at
  the top (14 vertices, x 110..2202), the reticle, the "Squadra X" box and the subtitles. The
  weapon / fire-team panel is NOT pre-transformed (the game draws it itself, proportions right).
  So in missions HUD43 squeezes exactly the elements the game already places for the real
  screen: the user saw narrow enemy markers. Conclusion: the game's 2D is already resolution
  aware; HUD43 is not useful as is.
- `HUD43=1` (first version, 2D in a centred 4:3 box): FSW.DLL's shaders are embedded vs_1_1 bytecode whose
  comment block holds the source path; the 2D ones are `...\Shaders\Vsh\2d\VSH2D_T0..T4.vsh`
  (around 0x10660248-0x106607f8). `CreateVertexShader` (vtable 91) records those shaders. In
  `Draw*` (81-84), a draw with one of them into the back buffer (or a screen-sized render target),
  not sampling one of the game's render-target textures (full-screen composites), gets its
  viewport (and scissor rect) squeezed horizontally into the centred 4:3 box and restored after
  the draw. Needs `Get*` calls, so PUREDEVICE is removed. Log line "HUD43 5s" counts squeezed /
  skipped 2D draws and pre-transformed (XYZRHW, no vertex shader) draws, which are not touched.
  Tested with `test_d3d9.exe` (it draws a strip with a fake `VSH2D_T0` shader: 320 px wide ->
  x 27..292 at 320x200). Known risks: full-screen 2D backgrounds get side bands; 2D markers
  placed at 3D positions (unit icons, waypoints) may be off if they go through the same shaders.
- Log `fsw_d3d9.log`: device/reset parameters, render targets / depth surfaces / viewports, fps.

## Menu slider marker with Widescreen=1 (2026-12-08)
With the aspect >= 1.5 (0x106db548) the menu draw (0x10192a3d) sets 0x10736780 and the image draw
(0x101af90a) squeezes every menu image to 75 % of its width around its own centre (the game's own
wide-screen menu mode). CUISliderControl (0x10186xxx) places the marker on the full width, so it drifts
off the squeezed bar towards the ends (seen on the replay TimeLine slider). The dinput8 proxy
(PatchSliderMarker) maps the marker images into the squeezed bar around the slider's centre (calls at
0x10186c66 / 0x10186cbe) and maps the mouse back in the hit test (0x1018675b) and drag (0x10186863),
only while the aspect is >= 1.5.

## Bloom strength (`Bloom=0..1`)

The game's bloom is three embedded ps_1_1 passes (FSW.DLL, source paths in the bytecode comments):
`PSH_BloomBltDX9` keeps the pixels whose alpha marks them bright (alpha > 0.51), `PSH_BloomBlurDX9`
blurs them (4 taps x 0.26) on the 844x475 targets, `PSH_BloomFinalDX9` draws the result over the
scene with colour = blurred colour and alpha = saturate(16 * blurred alpha). Each level turns it on
in `level.sky` (`BloomInfo() { Enable(1); IncludeFlat(0); }`); the player can turn it off in
Options > Video > Advanced > Blooming.

The proxy hooks CreatePixelShader (106) / SetPixelShader (107) and recognises the final shader by
its path. `Bloom` < 1: the final draw goes through an own ps_2_0 shader (pairs with the game's
vs_1_1) with c0 = (colour scale, alpha scale): when the blend reads the source alpha only the alpha
is scaled, otherwise colour and alpha. `Bloom=0` skips the final draw. `Bloom=1` touches nothing.
The blend state of the first final draw and a 30 s count of scaled/skipped passes are logged.

## Heat haze (`HeatHaze=0/1/2`)

Measured with the per-shader draw log (GraphicsLog=1: the first 3 draws of each named game pixel
shader and 30 s counts): once per frame `PSH_DX9_Heat1` renders a distortion map into the 256x64
target (noise 128x128 + the 512x512 render target), then `PSH_DX9_Heat2` draws on the 2560x1440
scene with blend SRCALPHA/INVSRCALPHA, sampling the distortion map (t0) and, through texm3x2tex,
the 512x512 render target as the scene (t2). Around fires the scene is redrawn from a 512x512 copy:
a ~5x magnification, the "blur" around flames. The same 512x512 target also backs the pause screen
(`PSH_UIPauseDX9`) and is read by the FB_* world shaders (t1/t2).

`HeatHaze=2`: before the Heat2 draw the proxy copies the render target that is really bound (the
MSAA twin when MSAA is on; StretchRect resolves) into an own full-resolution texture and binds it on
stage 2 for that draw only. `HeatHaze=0` skips the Heat2 draw. `1` touches nothing.

Bloom pass measurements: BloomBlt 2560x1440 -> 844x475, 8 BloomBlur passes per frame on 844x475
(4 taps), BloomFinal 844x475 -> scene with blend SRCALPHA/ONE.

## Alpha to coverage (removed 2026-12-08)

An `AlphaToCoverage` option existed for a day: around alpha-tested draws into a multisampled twin
the driver hack was switched on (NVIDIA `D3DRS_ADAPTIVETESS_Y = 'ATOC'`, else `D3DRS_POINTSIZE =
'A2M1'`). Findings kept for reference: the ambient passes (`PSH_Amb_T1_VL/Sun/TL`) use ALPHAFUNC
NOTEQUAL 255 with a `cnd` on texture alpha (alpha is not opacity: alpha to coverage drew their
discarded texels, e.g. a black background around a cable); the diffuse pass `PSH_FB_T1_Diffuse`
(ps_1_1: `mul_x2 r0, t0, t1 / mad r0, t0, t2, r0 / mul r0.xyz, r0, v0 / lrp r0.xyz, v1.w, r0, c7`)
uses GREATER 170 with RGB writes only and overwrites the ambient colour, so plain alpha to
coverage left a dark rim; the last version redrew that pass with an own ps_2_0 copy whose alpha
was a coverage ramp (0.25 below the threshold). The RTX 4070 Ti reports PixelShader1xMaxValue
65504 (no ps_1_x clamping), so the copy was colour-exact. Removed at the user's request: almost no
visible gain, and distant surfaces flickered in their lighting when the camera moved (texture
alpha of the lower mips sits near the threshold, so the ramp's partial coverage changed every
frame). The launcher drops the key from fsw_fix.ini on save.
## MSAA had no effect: D3DRS_MULTISAMPLEANTIALIAS

Frame trace (Ctrl+F12 with GraphicsLog=1: render target switches, copies, clears, draws per run
with pixel shader names and MULTISAMPLEANTIALIAS / ZENABLE, plus BMP dumps of the screen-sized
targets) showed MULTISAMPLEANTIALIAS = 0 on every pass: the game turns it off, so all samples of a
pixel got the same value and the twins produced no anti-aliasing (alpha to coverage still changed
coverage). SetRenderState (vtable 57) is hooked: with MSAA on, MULTISAMPLEANTIALIAS stays TRUE.

Frame structure seen: scene RT 2560x1440 (ambient pass, 46 draws) -> 512x512 (1 FFP draw) -> scene
(diffuse/FB pass, particles) -> bloom (844x475 ping-pong, 1 blt + 7 blurs) -> BloomFinal on scene ->
512x512 copy -> heat (256x64 map, Heat2 + fog/FFP on scene) -> occluders/T0 -> back buffer (1 FFP
full-screen draw of the scene texture).

## Frame timing and resource census (GraphicsLog=1)

Every 5 s next to the fps: per frame, the game's CPU time between Presents (hooks and driver
included), the time inside the real draw calls, our draw-hook overhead, our work at Present and the
real Present. Measured 2026-12-08 in a mission (VSync=1, Borderless=1, MSAA=4): game ~1.5-2.7 ms,
600-1600 draws, driver ~0.2-0.3 ms, proxy hooks ~0.1 ms, Present ~8 ms, fps exactly 100: the
classic windowed swap chain is composed by DWM at the 100 Hz of the second monitor (game monitor
180 Hz). Not CPU or GPU bound.
Census: textures MANAGED ~1900 (+3 cube, 3 volume), DEFAULT 9 (render targets), vertex buffers
MANAGED 73 + DEFAULT dynamic ~500, index buffers MANAGED 40 + DEFAULT dynamic; the game fills
MANAGED textures with texture LockRect (~2 per texture at load).

## Flip model (`FlipModel=1`, with Borderless=1)

Direct3DCreate9 hands out a D3D9Ex object; CreateDevice becomes CreateDeviceEx with
D3DSWAPEFFECT_FLIPEX, >= 2 back buffers, no lockable back buffer, SetMaximumFrameLatency(1); Reset
keeps the same parameters; Present's S_PRESENT_OCCLUDED / S_PRESENT_MODE_CHANGED become D3D_OK.
Ex devices have no MANAGED pool: MANAGED textures (2D, cube, volume) are created DEFAULT with a
SYSTEMMEM twin of the same levels (1 level with AUTOGENMIPMAP) stored as IUnknown private data of
the real texture (released with it); the real texture keeps a raw back-pointer on the twin. Texture
LockRect/UnlockRect/AddDirtyRect (vtable 19/20/21), cube LockRect/UnlockRect, volume
LockBox/UnlockBox go to the twin. GetSurfaceLevel (18) hands out the twin's surface; surface
UnlockRect (14) finds the real texture through the twin's container. Dirty regions are recorded for
level 0 only, and UpdateTexture copies the matching region of every level; the game fills level 0
first, then each mip level. A first version updated on every unlock: the mips were copied while
still empty and never again (distant textures black, 2026-12-08). Now every unlock marks the whole
twin dirty and queues it; the queue copies a texture when it is bound (SetTexture), and everything
left at Present and Reset. MANAGED vertex/index buffers become DEFAULT.
If CreateDeviceEx fails the classic device is created. tools\test_d3d9.cpp (fs mode) checks the
content of MANAGED textures (level 0, and mip level 1 of a two-level texture) filled through
LockRect and through GetSurfaceLevel: 0 wrong pixels with
FlipModel=0 and 1.

## LOD bias (LodBias, 2026-12-08)

`LodBias` (-3..3, default 0) is added to D3DSAMP_MIPMAPLODBIAS of all 16 samplers: below 0 the
GPU picks sharper mip levels on distant and slanted surfaces. Applied after CreateDevice and Reset
(which reset sampler states); if the game sets a bias itself, the proxy keeps the game's value per
sampler and sends game + ours (logged, first 5). Render targets have one level, so the post passes are
unaffected. Launcher: Video page slider "Texture LOD bias" (0..-2.00).

## Gamma ramp in borderless (Gamma, 2026-12-08)

The user saw a brighter, flatter image with Borderless=1, already in the main menu. FSW sets the
display gamma ramp (device SetGammaRamp, vtable 21; its menu has a Gamma button). D3D9 applies a
ramp only on a fullscreen device; Borderless makes it windowed, so the ramp was lost. The proxy
keeps the last ramp of swap chain 0 (logged, first 20 changes) and, with `Gamma=1` (default) when
Borderless turned the device into a window, draws it as the last post pass: back buffer copy ->
256x1 A16B16G16R16 lookup (dynamic, DEFAULT pool, linear between entries), skipped while the ramp
is the identity (within 64/65535). Harness (shot fs, FlipModel=0, ramp x^1.4): grey bands
0/64/128/192/255 -> 0/37/97/171/255, exactly the expected values.

## Mip filter (measured 2026-12-08)

With GraphicsLog=1 the log counts every 30 s, per draw and stage 0..3, the MIPFILTER the game set
and whether the bound texture has mip levels. In a mission: LINEAR 1513770 draws on mipmapped
textures, POINT 0, NONE only on textures without mips. The game already filters trilinearly; a
Trilinear option (POINT -> LINEAR) changed nothing and was removed.

## Bloom resolution (BloomResolution=1/2/3, 2026-12-08)

Probe (GraphicsLog=1, first 40 PSH_Bloom* draws): the two bloom targets are 0.33 of the screen
(844x475 at 2560x1440) with viewport 844x475; BloomBlt reads the scene with one bilinear tap;
VSH_BloomBlurDX9 adds c0..c3 = (-1/844,-1/475) (1/844,-1/475) (1/844,1/475) (-1/844,1/475) to the
texture coordinates, PSH_BloomBlurDX9 sums the 4 taps x 0.26; all quads are in clip space. With
factor k > 1: the targets are created k times larger (CreateTexture, RT, 1 level, DEFAULT, size
0.33 of the back buffer within 1.5 px), the 0.33 viewport on them is scaled, and each blur draw is
replaced by k*k draws through an own ps_2_0 (4 taps x 1.04^(1/(k*k))/4) with c0..c3 = +-1 new texel,
ping-ponging in two own targets and ending in the game's target: same spread (variance k*k new
texels per axis = 1 old texel squared) and gain. Measured at k=2: 32 blur passes per frame (8 x 4),
game+hooks ~1 ms/frame unchanged. User: edges of the bloom look better. Launcher: "Bloom
resolution" Game / 2x / 3x. Default 2 (user's request, 2026-12-08).

## Camera distance (CameraDistance, dinput8 proxy, 2026-12-08)

The user found the view too close with Widescreen. FSW builds its projection itself (no D3DX) and
camera.ini has no field of view; its _DefaultRadius (main camera distance, first value 2.0) acts
much like a wider view. The main camera reads camera.ini in 0x101ff100; _DefaultRadius goes through
the ini reader 0x103edce0 (cdecl varargs: ini, key, " = %f, %f", &radius, &second; -1 if missing)
into camera +0x1dc/+0x1e0. The dinput8 proxy redirects that one call (0x101ff13f, checked: E8 to
0x103edce0 after push of the "_DefaultRadius" string) to its own function: the game's reader runs,
then the radius is set to CameraDistance. Applied to every FSW.DLL instance (DLL load notification,
like the menu slider fix). Range 2.0 .. 4.0 (0 = the game's value); user tested 4.0 and chose 3.0.
Launcher: Video page slider "Camera distance" (GAME = 2.00 .. 4.00). First-run default 3.0.
