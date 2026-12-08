# In-game keyboard/mouse buttons dead on modern PCs

Symptom: menus work, but in game no key and no mouse button does anything (mouse movement
does). Unplugging other USB devices makes it work.

## Layout
- `Launcher.exe` is a tiny host; the game is `FSW.dll` (image base 0x10000000, no ASLR, 2004).
- Input: DirectInput 8 (`DirectInput8Create`, IAT 0x10a2a7ec), init at ~0x104541f0:
  - `IDirectInput8A*` at 0x10a24264.
  - Mouse: `CreateDevice(GUID_SysMouse)` -> 0x10a24268, `c_dfDIMouse`, coop level 5 (exclusive|foreground).
  - Keyboard: `CreateDevice(GUID_SysKeyboard)` -> 0x10a2426c, `c_dfDIKeyboard`, coop 0x16
    (nonexclusive|foreground|nowinkey), `DIPROP_BUFFERSIZE` 32. Read with `GetDeviceData` at 0x10453d10.
  - Controllers: `EnumDevices(DI8DEVCLASS_GAMECTRL, cb=0x10453c00, 0, DIEDFL_ATTACHEDONLY)`.

## The bug
The callback 0x10453c00 creates each controller, sets `c_dfDIJoystick`, coop level 6, axis range
±0x4000 and dead zone 1000, then:

```
mov eax, [0x10a24278]              ; count
mov [eax*4 + 0x10a24270], device   ; array of 2 slots: 0x10a24270, 0x10a24274
inc [0x10a24278]
return DIENUM_CONTINUE             ; never stops, no bound check
```

The 3rd controller overwrites the counter (0x10a24278) with a pointer; the 4th write goes to
`0x10a24270 + (ptr+1)*4`, i.e. anywhere. Windows 11 with wheels/HOTAS/VR emulation/RGB
peripherals easily reports 4+ HID game controllers.

## FSW.DLL is reloaded between menu and mission
The run-3 crash dump shows the Launcher frees FSW.DLL and loads it again when a mission starts
(and it is not always at 0x10000000). The reloaded FSW.DLL binds its `DINPUT8.dll` import to the
system dinput8 already in memory (the proxy had been unloaded with the first FSW.DLL), so the
controller filter never applied in missions. The proxy now pins itself and patches the system
`DirectInput8Create` with a jump to the proxy (it builds DirectInput through `DllGetClassObject`
+ `Initialize`, never calling the patched export). `tools/test_dinput8.cpp` checks both paths.

**Confirmed fixed (run 4, 2026-12-06):** keyboard and mouse work in missions. The log shows
3 `DirectInput8Create` calls (menu, mission, back), all through the proxy, controllers hidden
each time. The watcher showed `+0x19` always 0, so the hypothesis below was wrong.

## Hypothesis (DISPROVEN by run 4): input disabled after a D3D "device not reset"
Run 2 (controllers hidden): DirectInput works, but once in a mission the game stops calling
`GetDeviceState` at all. Input polling (0x10455130) runs only while `0x10a24260` is set, and the
game calls `SetInputEnabled(!byte[[0x10737ec8]+0x19])` (0x10454610, also exported as `OnActivate`).

`+0x19` is set to 1 only by the render loop (0x10458e6e) when `TestCooperativeLevel` returns
`D3DERR_DEVICENOTRESET` (0x88760869), together with `+0x04 = 1` and `PostMessage(hwnd, 0x401)`.
The Launcher's 0x401 handler (0x401460) returns early when the resolution did not change
(unless 0x40d04c is set); otherwise PreReset, `IDirect3DDevice9::Reset` (HRESULT ignored), PostReset.
To confirm: the proxy's watcher thread logs `+0x19`, `+0x04` and `0x10a24260`.

## Gamepads on PC: read, but never used (2026-12-08)
With `Controllers=1` an Xbox One pad is passed and works at the DirectInput level: the game opens
it with `c_dfDIJoystick2` (272 bytes), calls Poll + GetDeviceState 100 times a second in menus and
missions, and receives buttons, sticks and POV (InputLog run: 196 pad events in a mission).
Processing 0x10453e70 copies the state, turns POV into virtual keys (0x10a238d8 + 0x12a..) and
buttons into virtual keys 0x10a.., and calls an axis callback [0x10a24280] and a button callback
[0x10a24284]. Their setters (0x10454670 / 0x10454680) are never called, and KeyMap.txt key names
stop at the mouse (no pad names in the name table), so no command can be bound to a pad input.
The pad support of the console versions was not connected in the PC port.
Ways to play with a pad: Steam Input (keyboard/mouse template), or a proxy option mapping pad
inputs to the keys of KeyMap.txt (not done).

KeyMap test (2026-12-08): in game a few pad buttons do fixed actions (A = SELECT_AR, L3 =
ACTION_BUTTON). The proxy added PAD1..PAD16 / PADUP..PADLEFT (codes 0x10a.., 0x12a..) to the key
name table (`PatchKeyNames`: free slots after 0x106de6d0, the four `push 0x67`, sorted flag
0x1078dc3c; re-applied on every FSW.DLL load through LdrRegisterDllNotification). KeyMap.txt
`GPS E PAD1` then parses: a memory dump of the binding object (template 1..14 at +0, map[0x1ca] at
+0x50) showed map[0x10a] = 13 (GPS). A still did SELECT_AR: the map is only consulted by the
keyboard/mouse event handlers (0x102ff9f0, 0x102ffb70, 0x102ffce0 call the lookup 0x10321310);
pad buttons reach the game through another path, not found. After KeyMap.txt is parsed the
game calls 0x10321230/0x10321250/0x10321290 only when parsing fails (restore the template and
the default table 0x106deb38, which has no pad codes). Stopped here at the user's request:
`Controllers=0` is now the default and the launcher has no Controller page. The pad names are
still added by the proxy (harmless).

## Fix (first cause)
`src/dinput8/dinput8.cpp`: proxy `dinput8.dll` next to `Launcher.exe`, wraps `IDirectInput8A`
and filters `EnumDevices`: at most 2 controllers, default none (`fsw_fix.ini` [Input]
Controllers / MaxControllers). Log in `fsw_fix.log`. The game files are not modified.
