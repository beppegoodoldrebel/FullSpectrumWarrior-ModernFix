# dsound.dll proxy

## How the game uses audio (FSW.dll)
- Imports DSOUND.dll by ordinal: 1 DirectSoundCreate, 2 DirectSoundEnumerateA,
  6 DirectSoundCaptureCreate, 7 DirectSoundCaptureEnumerateA, 9 GetDeviceID, 11 DirectSoundCreate8.
  Capture = multiplayer voice (Speex wideband strings, "VoiceEnabled").
- IIDs in the binary: IDirectSound8, IDirectSoundBuffer8, IDirectSound3DBuffer,
  IDirectSound3DListener, IKsPropertySet, EAX 2.0 listener/buffer property sets. Option
  "EnableEAX", preset names ("Preset NoReverb").
- Sounds come from XACT-style wave/sound banks (`%s.xwb`, `%s.xsb`, `.\Music-DVD.xwb`, "(Stereo,
  ADPCM)"), decoded by the game; `.stream` files for streamed vehicle / cinematic sounds.
- Bink: `BinkSetSoundSystem(BinkOpenDirectSound, ...)` with the game's DirectSound object
  (binkw32 itself only imports waveOut).
- Since Vista DirectSound is software only: no hardware 3D buffers, no EAX -> no reverb.

## Run 1 (`out/dsound_run1.log`, FakeEAX=1 but EAX stayed greyed out)
- DirectSoundCreate8 on the default device, GetCaps (hardware 3D buffers 0), PRIORITY level,
  primary PRIMARY|CTRL3D + listener, Play(LOOPING) on the primary.
- EAX probe: a 64-byte LOCHARDWARE|CTRL3D buffer -> E_NOTIMPL on modern Windows, and the options
  menu calls GetCaps repeatedly: EAX is decided before IKsPropertySet. FakeEAX now also turns a
  refused LOCHARDWARE buffer into a software one and reports 64 hardware (3D) voices in GetCaps.
- The game mixes with a fixed voice pool: 16 3D buffers (LOCSOFTWARE|CTRL3D|MUTE3DATMAXDISTANCE,
  DS3DALG_NO_VIRTUALIZATION, mono 44.1 kHz 16-bit, 13228 bytes = 150 ms) + 4 mono and 1 stereo 2D
  buffers (CTRLVOLUME), all playing LOOPING and refilled with Lock/Unlock (~60-90 per second).
  3D: SetPosition / SetVelocity / Min-MaxDistance per voice, listener position, velocity and
  orientation every frame (deferred + CommitDeferredSettings).
- A second DirectSound (DirectSoundCreate, cooperative level NORMAL) with one 8 kHz mono buffer:
  voice chat; plus DirectSoundCaptureCreate.

## Run 2: the game wants EAX 4.0
On the probe buffer it queries IKsPropertySet QuerySupport for the EAX 4.0 sets: Context
{1D4870AD-...} id 1, FXSlot0-3 id 0x10001, Source {1B86B823-...} id 1, then a Set with a null GUID
id 2 and Get Context id 6 (LASTERROR). FakeEAX now covers EAX 4 and 5 GUIDs. So step 2 needs an
EAX 4 emulation: context, up to 4 FX slots (reverb, also chorus/echo etc. possible) and per-source
sends/occlusion/obstruction.

## Run 3 (`out/dsound_run3_eax4.log`): EAX enabled in the options with FakeEAX
- With EAX on, the game recreates DirectSound and changes its voices: 2D voices become
  LOCHARDWARE|CTRLVOLUME mono, a 6-channel WAVE_FORMAT_EXTENSIBLE buffer (5.1, 150 ms) appears,
  3D voices are LOCHARDWARE|CTRL3D with DS3DALG_HRTF_FULL (DS_NO_VIRTUALIZATION returned).
- Start-up: Context PRIMARYFXSLOTID = slot 0; then for environments 0..22 and 26 it sets
  EAXREVERB_ENVIRONMENT on slot 0 and reads EAXREVERB_ALLPARAMETERS (112 bytes): it builds its
  preset table from the driver. Then Get LOCK / LOADEFFECT on slot 0, loads the DISTORTION effect
  (EAXDISTORTIONPROPERTIES 0.2, -2600, 7000, 1250, 500) and locks the slot; ~100 commits.
- In the mission (zeros returned for every preset) no EAX traffic at all, no Source properties.
- FakeEAX is now a stateful EAX 4 context (`src/dsound/eax4.h`: layouts, ids, effect GUIDs and the
  26 reverb presets from OpenAL Soft `al/eax/presets.hpp`), so the game reads real presets.

## Run 4 (`out/dsound_run4_presets.log`): real presets returned
- In missions the game sets the reverb on slot 0 with EAXREVERB_ALLPARAMETERS (112 bytes, its
  own copy of a preset, ulEnvironment 0): every 10-20 s, same values in this run (MOUNTAINS:
  size 100, diffusion 0.27, roomHF -2500, decay 1.49 s...). Distortion parameters (20 bytes)
  go to the same slot. No EAX Source properties at all (no per-voice occlusion/obstruction).
- The game reads LOCK of slot 0 before loading the distortion: it searches for a free slot. Creative
  drivers lock slots 0 (reverb) and 1 (chorus); FakeEAX now does the same and refuses LOADEFFECT on
  a locked slot, so the distortion should land in slot 2.
- So the emulation needs: one global reverb (slot 0, from EAXREVERBPROPERTIES), one distortion slot,
  3D voices, 2D voices and the 5.1 buffer. Much simpler than full EAX 4.

## Step 2: DirectSound 8 on XAudio2 (`src/dsound/emu.inl`, `[Audio] Engine=1`)
- Only the game's DirectSoundCreate8 object is emulated; DirectSoundCreate (DS7, voice chat),
  capture, enumeration stay on the system DirectSound. If XAudio2 fails, the real DS is used.
- One XAudio2 2.9 instance per DirectSound object (mastering voice at 48 kHz on the default
  device, the device's speaker layout). xaudio2_9.dll is loaded at run time. A helper thread keeps
  the process MTA alive (CreateMasteringVoice fails with CO_E_NOTINITIALIZED on a thread without
  COM) and destroys dropped voices (DestroyVoice blocks for an audio pass).
- Each secondary buffer = one source voice reading the game's memory directly: one looping
  XAUDIO2_BUFFER over the whole buffer (plus a partial one when starting mid-buffer). Lock returns
  pointers into that memory, Unlock does nothing. Play cursor = start + SamplesPlayed delta
  (mod length); write cursor = play + 30 ms. A one-shot that reached its end reports stopped and
  position 0. XAudio2 cannot seek inside queued data, so SetCurrentPosition (or a loop-mode change)
  on a submitted buffer swaps in a fresh voice.
- Volume 10^(mB/2000), DirectSound pan (one side attenuated), frequency ratio.
- 3D: DirectSound distance model (min distance, rolloff, clamp at max distance,
  MUTE3DATMAXDISTANCE); X3DAudio for the speaker matrix (flat volume curve, normalised so the
  loudest speaker gets full level like DS panning) and Doppler (listener Doppler factor, speed of
  sound / distance factor). HEADRELATIVE and DISABLE modes. Deferred settings applied on the
  listener's CommitDeferredSettings.
- EAX (`EAX=1`): GetCaps reports 64 hardware 3D voices, LOCHARDWARE buffers are accepted,
  IKsPropertySet answers through the FakeEAX EAX 4 state. Reverb parameters set on the primary FX
  slot (ALLPARAMETERS or single properties, not ENVIRONMENT: FSW uses that only to read its preset
  table) -> I3DL2 -> ReverbConvertI3DL2ToNative -> XAudio2 reverb submix (stereo in, speaker layout
  out). 3D voices send to it at volume x sqrt(distance gain) x ReverbGain (reverb fades slower than
  the direct sound). A device gets the last reverb once the game talks EAX to it. Distortion (slot 2)
  is not rendered: no source sends it.
- `tools/test_dsound.cpp` (18 checks, audible): EAX probe, listener, 2D ring buffer rate/wrap/stop,
  a 3D voice circling the listener, EAX reverb on slot 0, far away / muted beyond max distance,
  one-shot end/replay, SetCurrentPosition, 5.1 extensible buffer, Duplicate, system export redirect.
  All pass with Engine=1 and Engine=0 (2026-12-07).

## Run 5 (`out/dsound_run5_xaudio2.log`): first in-game run on XAudio2 - constant crackling
- With IKsPropertySet on every voice the game now also sends EAX 4 Source properties (~1600 in
  the run): id 2 obstruction (e.g. -950 mB, LF ratio 0.19), id 3 occlusion, 5/6, 22, 27 (active
  FX slots). Not rendered yet (candidate: obstruction/occlusion as a low-pass + level on the voice).
- The game glides the slot-0 reverb between environments one property per call, ~50 calls/s;
  each one was passed to the XAudio2 reverb (size/delay changes rebuild its delay lines): likely
  crackle source. Now: applied by the helper thread at most 10 times/s, quantised (size 10 ft,
  delays 5 ms, decay 0.05 s, gains 0.5 dB), identical results skipped.
- Game writes are timer driven: ~130 Lock/s for ~14 voices but only ~25 GetCurrentPosition/s.
  Lock diagnostics added (unread data ahead of the write; LATE < 10 ms, OVERWRITE over unread
  data), summed in the 5 s line.

## Run 6 (`out/dsound_run6_lockdiag.log`): crackling also with ReverbGain=0 - the play cursor
- XAudio2 itself consumes at the exact rate (standalone check: 44084-44149 frames/s over 8 s, no
  glitches), so not an engine problem.
- FSW refills every buffer each ~100 ms tick from its last write right up to the play cursor
  (it fills the whole 150 ms ring), sometimes a few ms beyond it (timer estimate). Lock log:
  40-57 ms unread ahead + ~101 ms written > 150 ms -> OVERWRITE on most refills.
- In DirectSound that is harmless: the mixer has already read up to the write cursor, 10-30 ms
  past the play cursor. The emulation reported the exact XAudio2 read position as the play cursor,
  so the overshoot hit data about to be read (150 ms old audio for a few ms = crackle).
- Fix: the play cursor shown to the game trails the read position by 15 ms (never before the
  start of playback); write cursor = read position + 10 ms. Harness refills with a 5 ms overshoot
  like the game: 0 OVERWRITE.

## Run 7: crackling gone (confirmed by the user, ReverbGain=1)
- Lock summary in missions: ~95-97% fine. The remaining LATE / OVERWRITE counts track Play calls:
  the game's first refill right after Play writes from offset 0 while the voice has just started
  (read position a few frames in), which is harmless (the data arrives before it is read).

## EAX 4 source properties (`out/dsound_run7_cursorfix.log`)
- What FSW sends per voice: obstruction (id 2) 0 .. -1000 mB with LF ratio = 0.0002 x |level|
  (gliding as the sound goes behind cover), occlusion (id 3) always 0 / 0 / 1.5 / 1, direct and
  directHF (5, 6) 0, room / roomHF (7, 8) 0 or -10000 (reverb off for some voices), flags (22) 7,
  sends (23) slot 0 at 0/0 and slot 2 (distortion) at -10000/-10000, active slots (27) {slot 0,
  slot 2} or none. It never reads them back.
- Rendering (EAX=1): every send of a voice carries an XAudio2 filter. Direct path: level
  Direct + Obstruction x LF + Occlusion x DirectRatio x LF; the rest of the attenuation applies to
  the highs: a 2-pole Butterworth low-pass placed so that it attenuates that much at the context
  HF reference (5 kHz). Reverb path: Room + send + occlusion x RoomRatio + exclusion, same split,
  and nothing when the reverb slot is not among the active slots.
- Harness: obstruction -2500 mB / LF 0.2 for 2 s on a 3D voice. The 5 s line counts source sets and
  the obstructed and reverb-less voices.

## Plan
1. (done) Logging proxy (`src/dsound/dsound.cpp`, `tools/build_dsound.bat`,
   `tools/test_dsound.cpp`): wraps the real DirectSound (made through its class factory; the
   system DirectSoundCreate/8 are redirected to the proxy because FSW.DLL gets reloaded), logs
   buffer creation (flags, format, size, 3D algorithm), QueryInterface, 3D / listener calls,
   IKsPropertySet traffic, a 5 s summary of call counts and playing buffers. `[Audio] FakeEAX=1`
   answers EAX QuerySupport with get|set and swallows Set calls (logged) to see what the game
   would send.
2. DirectSound on XAudio2 + X3DAudio, EAX 2.0 environment -> XAudio2 reverb (I3DL2-like
   parameters), occlusion/obstruction -> filters.
