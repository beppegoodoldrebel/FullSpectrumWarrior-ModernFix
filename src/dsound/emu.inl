// [Audio] Engine=1: DirectSound 8 emulated on XAudio2 2.9 + X3DAudio (included by dsound.cpp).
//
// Every game buffer becomes an XAudio2 source voice that reads straight from the memory the game
// writes into: one looping XAUDIO2_BUFFER over the whole buffer, which is DirectSound's ring
// buffer. The play cursor comes from the voice's SamplesPlayed. For 3D buffers the volume follows
// the DirectSound distance model (min/max distance, rolloff, mute at max distance); X3DAudio gives
// the speaker matrix and the Doppler shift. With EAX=1 the game is told it has an EAX 4 card (the
// FakeEAX state machine answers it) and the reverb parameters it sends to the primary FX slot
// drive an XAudio2 reverb submix voice fed by the 3D voices.
// DirectSoundCreate (DirectSound 7: the game's voice chat), capture and enumeration stay on the
// system DirectSound.

#include <mmreg.h>
#include <xaudio2.h>
#include <xaudio2fx.h>
#include <x3daudio.h>
#include <vector>
#include <utility>

static int g_engine = 0, g_emuEax = 1;
static float g_reverbGain = 1.0f;
static CRITICAL_SECTION g_ecs;  // all emulator state

typedef HRESULT(WINAPI* PFN_XAudio2Create)(IXAudio2**, UINT32, XAUDIO2_PROCESSOR);
typedef HRESULT(WINAPI* PFN_CreateAudioReverb)(IUnknown**);
typedef HRESULT(__cdecl* PFN_X3DAudioInitialize)(UINT32, FLOAT32, BYTE*);
typedef void(__cdecl* PFN_X3DAudioCalculate)(const BYTE*, const X3DAUDIO_LISTENER*, const X3DAUDIO_EMITTER*, UINT32, X3DAUDIO_DSP_SETTINGS*);
static PFN_XAudio2Create pXAudio2Create;
static PFN_CreateAudioReverb pCreateAudioReverb;
static PFN_X3DAudioInitialize pX3DAudioInitialize;
static PFN_X3DAudioCalculate pX3DAudioCalculate;

static bool LoadXAudio() {
    static int state;  // 0 not tried, 1 loaded, -1 failed
    if (state) return state > 0;
    HMODULE m = LoadLibraryExA("xaudio2_9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (m) {
        pXAudio2Create = (PFN_XAudio2Create)GetProcAddress(m, "XAudio2Create");
        pCreateAudioReverb = (PFN_CreateAudioReverb)GetProcAddress(m, "CreateAudioReverb");
        pX3DAudioInitialize = (PFN_X3DAudioInitialize)GetProcAddress(m, "X3DAudioInitialize");
        pX3DAudioCalculate = (PFN_X3DAudioCalculate)GetProcAddress(m, "X3DAudioCalculate");
    }
    state = pXAudio2Create && pCreateAudioReverb && pX3DAudioInitialize && pX3DAudioCalculate ? 1 : -1;
    Log("xaudio2_9.dll %p: XAudio2Create %p CreateAudioReverb %p X3DAudioInitialize %p X3DAudioCalculate %p", (void*)m,
        (void*)pXAudio2Create, (void*)pCreateAudioReverb, (void*)pX3DAudioInitialize, (void*)pX3DAudioCalculate);
    return state > 0;
}

static float VolGain(LONG mb) { return mb <= DSBVOLUME_MIN ? 0.0f : powf(10.0f, (float)mb / 2000.0f); }
static float Clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static long Clampl(long v, long lo, long hi) { return v < lo ? lo : v > hi ? hi : v; }
static X3DAUDIO_VECTOR XV(const D3DVECTOR& v) { X3DAUDIO_VECTOR r; r.x = v.x; r.y = v.y; r.z = v.z; return r; }
static D3DVECTOR DV(float x, float y, float z) { D3DVECTOR r; r.x = x; r.y = y; r.z = z; return r; }

// DirectSound accepts any front/top pair; X3DAudio wants an orthonormal one.
static void Orthonormal(const D3DVECTOR& f, const D3DVECTOR& t, X3DAUDIO_VECTOR* of, X3DAUDIO_VECTOR* ot) {
    float fx = f.x, fy = f.y, fz = f.z, l = sqrtf(fx * fx + fy * fy + fz * fz);
    if (l < 1e-6f) { fx = 0; fy = 0; fz = 1; l = 1; }
    fx /= l; fy /= l; fz /= l;
    float tx = t.x, ty = t.y, tz = t.z, d = tx * fx + ty * fy + tz * fz;
    tx -= d * fx; ty -= d * fy; tz -= d * fz;
    l = sqrtf(tx * tx + ty * ty + tz * tz);
    if (l < 1e-6f) {  // top parallel to front: take any perpendicular
        if (fabsf(fy) < 0.9f) { tx = -fx * fy; ty = 1 - fy * fy; tz = -fz * fy; } else { tx = 1 - fx * fx; ty = -fy * fx; tz = -fz * fx; }
        l = sqrtf(tx * tx + ty * ty + tz * tz);
    }
    of->x = fx; of->y = fy; of->z = fz;
    ot->x = tx / l; ot->y = ty / l; ot->z = tz / l;
}

// ---- engine: one XAudio2 instance per DirectSound object
struct EBuf;
struct Listener3D {
    D3DVECTOR pos = DV(0, 0, 0), vel = DV(0, 0, 0), front = DV(0, 0, 1), top = DV(0, 1, 0);
    float distF = DS3D_DEFAULTDISTANCEFACTOR, rolloff = DS3D_DEFAULTROLLOFFFACTOR, doppler = DS3D_DEFAULTDOPPLERFACTOR;
};
struct EMem { BYTE* p; DWORD size; LONG ref; };  // buffer memory (shared by DuplicateSoundBuffer)
struct EDead { IXAudio2SourceVoice* v; EMem* m; };
struct Engine {
    LONG ref = 1;  // the DirectSound object, its buffers, and the reaper while it works
    int no = 0;
    IXAudio2* xa = nullptr;
    IXAudio2MasteringVoice* master = nullptr;
    IXAudio2SubmixVoice* reverb = nullptr;
    UINT32 outCh = 2, revIn = 0, revOut = 0;
    DWORD mask = 0;
    BYTE x3d[X3DAUDIO_HANDLE_BYTESIZE] = {};
    float x3dDistF = -1;
    Listener3D cur, pend;
    bool pendDirty = false;
    bool eaxSeen = false, revOn = false;
    XAUDIO2FX_REVERB_PARAMETERS lastRev = {};  // last parameters given to the reverb
    bool lastRevOk = false;
    std::set<EBuf*> bufs;
    std::vector<EDead> dead;  // stopped voices waiting for DestroyVoice (it blocks for an audio pass)
};
static std::set<Engine*> g_engines;
static const UINT32 kRate = 48000, kMaxCh = 8;

static void MemRelease(EMem* m) {
    if (--m->ref) return;
    free(m->p);
    delete m;
}

static void EngineRelease(Engine* e) {  // g_ecs held
    if (--e->ref) return;
    for (auto& d : e->dead) { d.v->DestroyVoice(); MemRelease(d.m); }
    if (e->reverb) e->reverb->DestroyVoice();
    if (e->master) e->master->DestroyVoice();
    if (e->xa) e->xa->Release();
    g_engines.erase(e);
    Log("XAudio2 engine #%d destroyed", e->no);
    delete e;
}

static bool g_revDirty;  // new EAX reverb parameters to pass on
static void ApplyReverb(Engine* e);

// Also applies reverb changes (throttled) and keeps the process MTA alive for its whole life: XAudio2 needs COM to open the audio
// device, and a game thread that never initialised COM then belongs to the MTA implicitly.
static DWORD WINAPI ReaperThread(LPVOID ready) {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Log("XAudio2 helper thread: CoInitializeEx(MTA) 0x%08lx", (unsigned long)hr);
    SetEvent((HANDLE)ready);
    for (;;) {
        Sleep(100);
        std::vector<std::pair<Engine*, std::vector<EDead>>> work;
        EnterCriticalSection(&g_ecs);
        if (g_revDirty) {
            g_revDirty = false;
            for (Engine* e : g_engines) if (e->eaxSeen) ApplyReverb(e);
        }
        for (Engine* e : g_engines)
            if (!e->dead.empty()) { e->ref++; work.emplace_back(e, std::move(e->dead)); e->dead.clear(); }
        LeaveCriticalSection(&g_ecs);
        if (work.empty()) continue;
        for (auto& w : work) for (auto& d : w.second) d.v->DestroyVoice();  // outside the lock
        EnterCriticalSection(&g_ecs);
        for (auto& w : work) { for (auto& d : w.second) MemRelease(d.m); EngineRelease(w.first); }
        LeaveCriticalSection(&g_ecs);
    }
}

static UINT32 MaskFor(UINT32 ch, DWORD mask) {
    if (mask && (UINT32)__popcnt(mask) == ch) return mask;
    switch (ch) {
    case 1: return SPEAKER_MONO;
    case 4: return SPEAKER_QUAD;
    case 6: return SPEAKER_5POINT1;
    case 8: return SPEAKER_7POINT1_SURROUND;
    default: return SPEAKER_STEREO;
    }
}

static void EnsureX3D(Engine* e) {
    float df = e->cur.distF > 1e-4f ? e->cur.distF : 1e-4f;
    if (df == e->x3dDistF) return;
    pX3DAudioInitialize(MaskFor(e->outCh, e->mask), X3DAUDIO_SPEED_OF_SOUND / df, e->x3d);
    e->x3dDistF = df;
}

// ---- reverb (from the EAX 4 reverb the game sets on the primary FX slot)
static EAXREVERBPROPERTIES g_rev;
static bool g_revValid;
static volatile LONG g_revUpdates, g_revSkipped;
static void Recompute3D(Engine* e, bool all);

static void ApplyReverb(Engine* e) {  // g_ecs held
    if (!e->reverb || !g_revValid) return;
    const EAXREVERBPROPERTIES& r = g_rev;
    XAUDIO2FX_REVERB_I3DL2_PARAMETERS i = {};
    i.WetDryMix = 100.0f;
    i.Room = Clampl(r.lRoom, -10000, 0);
    i.RoomHF = Clampl(r.lRoomHF, -10000, 0);
    i.RoomRolloffFactor = Clampf(r.flRoomRolloffFactor, 0.0f, 10.0f);
    i.DecayTime = Clampf(r.flDecayTime, 0.1f, 20.0f);
    i.DecayHFRatio = Clampf(r.flDecayHFRatio, 0.1f, 2.0f);
    i.Reflections = Clampl(r.lReflections, -10000, 1000);
    i.ReflectionsDelay = Clampf(r.flReflectionsDelay, 0.0f, 0.3f);
    i.Reverb = Clampl(r.lReverb, -10000, 2000);
    i.ReverbDelay = Clampf(r.flReverbDelay, 0.0f, 0.1f);
    i.Diffusion = Clampf(r.flEnvironmentDiffusion * 100.0f, 0.0f, 100.0f);
    i.Density = 100.0f;
    i.HFReference = Clampf(r.flHFReference, 20.0f, 20000.0f);
    XAUDIO2FX_REVERB_PARAMETERS n = {};
    ReverbConvertI3DL2ToNative(&i, &n, e->revOut == 8);
    n.RoomSize = Clampf(r.flEnvironmentSize * 3.28f, 1.0f, 100.0f);  // EAX metres -> feet
    if (n.ReflectionsDelay > XAUDIO2FX_REVERB_MAX_REFLECTIONS_DELAY) n.ReflectionsDelay = XAUDIO2FX_REVERB_MAX_REFLECTIONS_DELAY;
    if (n.ReverbDelay > XAUDIO2FX_REVERB_MAX_REVERB_DELAY) n.ReverbDelay = XAUDIO2FX_REVERB_MAX_REVERB_DELAY;
    if (n.EarlyDiffusion > 15) n.EarlyDiffusion = 15;
    if (n.LateDiffusion > 15) n.LateDiffusion = 15;
    n.DecayTime = n.DecayTime < 0.1f ? 0.1f : n.DecayTime;
    n.RoomFilterMain = Clampf(n.RoomFilterMain, -100.0f, 0.0f);
    n.RoomFilterHF = Clampf(n.RoomFilterHF, -100.0f, 0.0f);
    n.ReflectionsGain = Clampf(n.ReflectionsGain, -100.0f, 20.0f);
    n.ReverbGain = Clampf(n.ReverbGain, -100.0f, 20.0f);
    // The game glides between environments one property at a time, every frame. The reverb
    // rebuilds its delay lines on size/delay changes, so only audible steps are passed on.
    n.RoomSize = roundf(n.RoomSize / 10.0f) * 10.0f;
    if (n.RoomSize < 1.0f) n.RoomSize = 1.0f;
    n.ReflectionsDelay = (n.ReflectionsDelay + 2) / 5 * 5;
    if (n.ReflectionsDelay > XAUDIO2FX_REVERB_MAX_REFLECTIONS_DELAY) n.ReflectionsDelay = XAUDIO2FX_REVERB_MAX_REFLECTIONS_DELAY;
    n.ReverbDelay = (BYTE)((n.ReverbDelay + 2) / 5 * 5);
    if (n.ReverbDelay > XAUDIO2FX_REVERB_MAX_REVERB_DELAY) n.ReverbDelay = XAUDIO2FX_REVERB_MAX_REVERB_DELAY;
    n.DecayTime = roundf(n.DecayTime * 20.0f) / 20.0f;
    if (n.DecayTime < 0.1f) n.DecayTime = 0.1f;
    n.RoomFilterMain = roundf(n.RoomFilterMain * 2.0f) / 2.0f;
    n.RoomFilterHF = roundf(n.RoomFilterHF * 2.0f) / 2.0f;
    n.ReflectionsGain = roundf(n.ReflectionsGain * 2.0f) / 2.0f;
    n.ReverbGain = roundf(n.ReverbGain * 2.0f) / 2.0f;
    if (e->lastRevOk && !memcmp(&n, &e->lastRev, sizeof n)) { InterlockedIncrement(&g_revSkipped); return; }
    e->lastRev = n;
    e->lastRevOk = true;
    InterlockedIncrement(&g_revUpdates);
    HRESULT hr = e->reverb->SetEffectParameters(0, &n, sizeof n, XAUDIO2_COMMIT_NOW);
    bool was = e->revOn;
    e->revOn = SUCCEEDED(hr);
    static int logged;
    if (logged++ < 200)
        Log("XAudio2 engine #%d reverb: EAX size %.1f diffusion %.2f room %ld roomHF %ld decay %.2fs HF %.2f refl %ld @%.3f reverb %ld @%.3f"
            " -> native decay %.2fs refl %u ms rev %u ms room %.1f/%.1f dB gains %.1f/%.1f dB size %.0f ft -> 0x%08lx",
            e->no, r.flEnvironmentSize, r.flEnvironmentDiffusion, r.lRoom, r.lRoomHF, r.flDecayTime, r.flDecayHFRatio, r.lReflections,
            r.flReflectionsDelay, r.lReverb, r.flReverbDelay, n.DecayTime, n.ReflectionsDelay, n.ReverbDelay, n.RoomFilterMain, n.RoomFilterHF,
            n.ReflectionsGain, n.ReverbGain, n.RoomSize, (unsigned long)hr);
    if (e->revOn != was) Recompute3D(e, true);
}

static void OnEaxReverb(const EAXREVERBPROPERTIES* p) {
    EnterCriticalSection(&g_ecs);
    if (!g_revValid || memcmp(&g_rev, p, sizeof g_rev) != 0) g_revDirty = true;  // applied by the helper thread, at most 10 times/s
    g_rev = *p;
    g_revValid = true;
    LeaveCriticalSection(&g_ecs);
}

// ---- IKsPropertySet (EAX) shared by primary and secondary buffers
static HRESULT EmuKsGet(int id, REFGUID g, ULONG pid, LPVOID data, ULONG len, PULONG ret) {
    Count(C_KsGet);
    if (!IsEax(g)) return E_NOTIMPL;
    if (data) FakeEaxGet(g, pid, data, len);
    if (ret) *ret = len;
    char b[64], v[400];
    HexFloats(data, len, v, sizeof v);
    if (Detail(C_KsGet, 300)) Log("buf#%d Ks Get %s id %lu len %lu:%s", id, GuidName(g, b, sizeof b), pid, len, v);
    return S_OK;
}
static HRESULT EmuKsSet(Engine* e, int id, REFGUID g, ULONG pid, LPVOID data, ULONG len) {
    Count(C_KsSet);
    if (!IsEax(g)) return E_NOTIMPL;
    EnterCriticalSection(&g_ecs);
    if (!e->eaxSeen) { e->eaxSeen = true; ApplyReverb(e); }  // the game uses EAX on this device
    LeaveCriticalSection(&g_ecs);
    g_eaxRefused = false;
    if (data || !len) FakeEaxSet(g, pid, data, len);
    HRESULT hr = g_eaxRefused ? E_FAIL : S_OK;
    if ((pid & ~EAX_DEFERRED) == 0 && !len) return hr;  // commits are only counted
    char b[64], v[400];
    HexFloats(data, len, v, sizeof v);
    if (Detail(C_KsSet, 3000)) Log("buf#%d Ks Set %s id %lu len %lu:%s -> 0x%08lx", id, GuidName(g, b, sizeof b), pid, len, v, (unsigned long)hr);
    return hr;
}
static HRESULT EmuKsQuery(int id, REFGUID g, ULONG pid, PULONG support) {
    Count(C_KsQuery);
    char b[64];
    HRESULT hr = IsEax(g) ? S_OK : E_NOTIMPL;
    if (support) *support = SUCCEEDED(hr) ? KSPROPERTY_SUPPORT_GET | KSPROPERTY_SUPPORT_SET : 0;
    if (Detail(C_KsQuery, 100)) Log("buf#%d Ks QuerySupport %s id %lu -> 0x%08lx", id, GuidName(g, b, sizeof b), pid, (unsigned long)hr);
    return hr;
}

// ---- EAX 4 per-source properties: obstruction / occlusion / exclusion, direct and room levels,
// sends. FSW sets obstruction (0 .. -1000 mB, LF ratio up to 0.2) as a sound goes behind cover,
// room -10000 on some voices, and the active slots / sends (slot 0 reverb, slot 2 distortion off).
static const GUID kEax4Source = { 0x1B86B823, 0x22DF, 0x4EAE, { 0x8B, 0x3C, 0x12, 0x78, 0xCE, 0x54, 0x42, 0x27 } };
static const GUID kEaxPrimarySlotId = { 0xF317866D, 0x924C, 0x450C, { 0x86, 0x1B, 0xE6, 0xDA, 0xA2, 0x5E, 0x7C, 0x20 } };
struct EaxSrc {
    long direct = 0, directHF = 0, room = 0, roomHF = 0;
    long obstruction = 0; float obsLF = 0.0f;
    long occlusion = 0; float occLF = 0.25f, occRoom = 1.5f, occDirect = 1.0f;
    long exclusion = 0; float exclLF = 1.0f;
    long send = 0, sendHF = 0;  // send to the reverb slot
    bool reverbActive = true;   // the reverb slot is among the source's active FX slots
};
static volatile LONG g_srcSets;

static bool IsReverbSlot(const GUID& g) {
    if (IsEqualGUID(g, kEaxPrimarySlotId)) return true;
    int s = SlotIndex(g);
    return s >= 0 && s == SlotIndex(g_eax.primarySlot);
}

// Returns false if the property is not one of the handled ones.
static bool EaxSrcSet(EaxSrc& s, ULONG pid, const BYTE* d, ULONG len) {
    ULONG id = pid & ~EAX_DEFERRED;
    auto L = [&](ULONG o) { long v; memcpy(&v, d + o, 4); return v; };
    auto F = [&](ULONG o) { float v; memcpy(&v, d + o, 4); return v; };
    if (!d) return false;
    switch (id) {
    case 1:  // ALLPARAMETERS
        if (len < 48) return false;
        s.direct = L(0); s.directHF = L(4); s.room = L(8); s.roomHF = L(12);
        s.obstruction = L(16); s.obsLF = F(20);
        s.occlusion = L(24); s.occLF = F(28); s.occRoom = F(32); s.occDirect = F(36);
        s.exclusion = L(40); s.exclLF = F(44);
        return true;
    case 2: if (len < 8) return false; s.obstruction = L(0); s.obsLF = F(4); return true;
    case 3: if (len < 16) return false; s.occlusion = L(0); s.occLF = F(4); s.occRoom = F(8); s.occDirect = F(12); return true;
    case 4: if (len < 8) return false; s.exclusion = L(0); s.exclLF = F(4); return true;
    case 5: if (len < 4) return false; s.direct = L(0); return true;
    case 6: if (len < 4) return false; s.directHF = L(0); return true;
    case 7: if (len < 4) return false; s.room = L(0); return true;
    case 8: if (len < 4) return false; s.roomHF = L(0); return true;
    case 9: if (len < 4) return false; s.obstruction = L(0); return true;
    case 10: if (len < 4) return false; s.obsLF = F(0); return true;
    case 11: if (len < 4) return false; s.occlusion = L(0); return true;
    case 12: if (len < 4) return false; s.occLF = F(0); return true;
    case 13: if (len < 4) return false; s.occRoom = F(0); return true;
    case 14: if (len < 4) return false; s.occDirect = F(0); return true;
    case 15: if (len < 4) return false; s.exclusion = L(0); return true;
    case 16: if (len < 4) return false; s.exclLF = F(0); return true;
    case 23:    // SENDPARAMETERS: { slot GUID, lSend, lSendHF } [n]
    case 24: {  // ALLSENDPARAMETERS: { slot GUID, lSend, lSendHF, occlusion and exclusion (6 x 4) } [n]
        ULONG step = id == 23 ? 24 : 48;
        for (ULONG o = 0; o + step <= len; o += step) {
            GUID g; memcpy(&g, d + o, 16);
            if (IsReverbSlot(g)) { s.send = L(o + 16); s.sendHF = L(o + 20); }
        }
        return true;
    }
    case 27: {  // ACTIVEFXSLOTID: GUID[n]
        bool active = false;
        for (ULONG o = 0; o + 16 <= len; o += 16) { GUID g; memcpy(&g, d + o, 16); active |= IsReverbSlot(g); }
        s.reverbActive = active;
        return true;
    }
    }
    return false;
}

// Levels in mB: the LF part of an attenuation lowers the whole band, the rest only the highs
// (EAX's LF ratio is the low-frequency share of the attenuation).
static void EaxSrcGains(const EaxSrc& s, float* dGain, float* dHF, float* rGain, float* rHF) {
    float occD = s.occlusion * s.occDirect, occR = s.occlusion * s.occRoom;
    float dLF = s.direct + s.obstruction * s.obsLF + occD * s.occLF;
    float dH = s.directHF + s.obstruction * (1 - s.obsLF) + occD * (1 - s.occLF);
    float rLF = s.room + s.send + occR * s.occLF + s.exclusion * s.exclLF;
    float rH = s.roomHF + s.sendHF + occR * (1 - s.occLF) + s.exclusion * (1 - s.exclLF);
    *dGain = VolGain((LONG)Clampf(dLF, -10000, 0));
    *dHF = VolGain((LONG)Clampf(dH, -10000, 0));
    *rGain = s.reverbActive ? VolGain((LONG)Clampf(rLF, -10000, 0)) : 0.0f;
    *rHF = VolGain((LONG)Clampf(rH, -10000, 0));
}

// A 2-pole Butterworth low-pass whose attenuation at the EAX HF reference is hf.
static float HFFilterFreq(float hf) {
    if (hf >= 0.98f) return XAUDIO2_MAX_FILTER_FREQUENCY;  // pass-through
    if (hf < 0.01f) hf = 0.01f;
    float ref = g_eax.hfReference > 20.0f ? g_eax.hfReference : 5000.0f;
    float fc = ref / powf(1.0f / (hf * hf) - 1.0f, 0.25f);
    float f = 2.0f * sinf(3.14159265f * fc / kRate);
    return f >= XAUDIO2_MAX_FILTER_FREQUENCY ? XAUDIO2_MAX_FILTER_FREQUENCY : f < 0.002f ? 0.002f : f;
}

// ---- secondary buffer
static void FiltCheck(HRESULT hr) { static int n; if (FAILED(hr) && n++ < 5) Log("SetOutputFilterParameters failed 0x%08lx", (unsigned long)hr); }
static volatile LONG g_lockStat[4];  // Lock on: a stopped buffer, fine, late (< 10 ms ahead of the read position), over unread data
static const GUID kMagicEmu = { 0x46535746, 0x4958, 0x4453, { 'X', 'A', 'U', 'D', 'I', 'O', '2', 'B' } };

struct Buf3D {
    D3DVECTOR pos = DV(0, 0, 0), vel = DV(0, 0, 0), coneO = DV(0, 0, 1);
    float minD = DS3D_DEFAULTMINDISTANCE, maxD = DS3D_DEFAULTMAXDISTANCE;
    DWORD mode = DS3DMODE_NORMAL, inA = DS3D_DEFAULTCONEANGLE, outA = DS3D_DEFAULTCONEANGLE;
    LONG coneVol = DS3D_DEFAULTCONEOUTSIDEVOLUME;
};

struct EBuf : IDirectSoundBuffer8, IDirectSound3DBuffer, IKsPropertySet {
    LONG ref = 1;
    int id;
    Engine* e;
    EMem* mem;
    DWORD flags, frames;
    WAVEFORMATEXTENSIBLE fmt = {};
    UINT32 ch, align, rate;
    IXAudio2SourceVoice* v = nullptr;
    bool playing = false, looping = false, submitted = false, subLoop = false;
    UINT64 base = 0;   // SamplesPlayed when the current data was submitted
    DWORD start = 0;   // frame the submitted data starts at (the position while nothing is submitted)
    LONG vol = 0, pan = 0;
    DWORD freq = 0;    // 0 = the format's rate
    Buf3D cur, pend;
    bool pendDirty = false;
    float lastMat[kMaxCh * 2], lastRev[4], lastVol = -1, lastRatio = -1, lastFiltD = -1, lastFiltR = -1;
    bool matOk = false, revOk = false;
    EaxSrc src;  // EAX 4 source properties (obstruction etc.)

    EBuf(Engine* en, EMem* m, DWORD f, const WAVEFORMATEX* w) : e(en), mem(m), flags(f) {  // g_ecs held
        id = InterlockedIncrement(&g_bufNo);
        size_t n = sizeof(WAVEFORMATEX) + (w->wFormatTag == WAVE_FORMAT_PCM ? 0 : w->cbSize);
        memcpy(&fmt, w, n < sizeof fmt ? n : sizeof fmt);
        if (w->wFormatTag == WAVE_FORMAT_PCM) fmt.Format.cbSize = 0;
        ch = w->nChannels; align = w->nBlockAlign; rate = w->nSamplesPerSec;
        frames = m->size / align;
        e->ref++;
        e->bufs.insert(this);
    }
    bool Is3D() const { return (flags & DSBCAPS_CTRL3D) && ch <= 2; }
    DWORD Bytes() const { return frames * align; }

    bool MakeVoice() {  // g_ecs held
        UINT32 sf = g_emuEax ? XAUDIO2_SEND_USEFILTER : 0;  // EAX obstruction/occlusion: a low-pass per send
        XAUDIO2_SEND_DESCRIPTOR sd[2] = { { sf, e->master }, { sf, e->reverb } };
        XAUDIO2_VOICE_SENDS sends = { Is3D() && e->reverb ? 2u : 1u, sd };
        HRESULT hr = e->xa->CreateSourceVoice(&v, &fmt.Format, 0, 8.0f, nullptr, &sends, nullptr);
        if (FAILED(hr)) {
            char w[96]; FmtWave(&fmt.Format, w, sizeof w);
            Log("buf#%d CreateSourceVoice %s -> 0x%08lx", id, w, (unsigned long)hr);
            v = nullptr;
            return false;
        }
        matOk = revOk = false;
        lastVol = lastRatio = lastFiltD = lastFiltR = -1;
        return true;
    }
    void DropVoice() {  // g_ecs held; the voice is destroyed later by the reaper
        if (v) { v->Stop(0); mem->ref++; e->dead.push_back({ v, mem }); v = nullptr; }
        submitted = false;
    }
    void Kill() { DropVoice(); playing = false; }  // the DirectSound object went away

    // Read position (what XAudio2 has consumed). With report=true, the play cursor shown to the
    // game: like DirectSound's, it trails the point the mixer has read up to. FSW refills each
    // buffer right up to the play cursor (estimated with its own timer, a few ms beyond at
    // times); with the cursor at the exact read position those last bytes landed on data not
    // read yet: 150 ms old audio for a few ms, a crackle on every refill.
    void Positions(DWORD* read, DWORD* report) {  // g_ecs held; frames
        if (!v || !submitted) { *read = *report = start; return; }
        XAUDIO2_VOICE_STATE st;
        v->GetState(&st, 0);
        UINT64 played = st.SamplesPlayed - base;
        UINT64 lag = rate * 15 / 1000;
        if (lag > frames / 4) lag = frames / 4;
        UINT64 shown = played > lag ? played - lag : 0;  // never before where playback started
        if (subLoop) {
            *read = (DWORD)((start + played) % frames);
            *report = (DWORD)((start + shown) % frames);
            return;
        }
        if (!st.BuffersQueued || start + played >= frames) {  // a one-shot reached its end
            submitted = playing = false;
            start = 0;
            *read = *report = 0;
            return;
        }
        *read = start + (DWORD)played;
        *report = start + (DWORD)shown;
    }
    DWORD PosFrames(bool report = false) { DWORD r, p; Positions(&r, &p); return report ? p : r; }
    void Submit(bool loop) {  // g_ecs held, nothing queued on the voice
        XAUDIO2_VOICE_STATE st;
        v->GetState(&st, 0);
        base = st.SamplesPlayed;
        if (start >= frames) start = 0;
        XAUDIO2_BUFFER b = {};
        b.AudioBytes = Bytes();
        b.pAudioData = mem->p;
        if (!loop || start) {
            XAUDIO2_BUFFER a = b;
            a.PlayBegin = start;
            a.PlayLength = frames - start;
            v->SubmitSourceBuffer(&a);
        }
        if (loop) { b.LoopCount = XAUDIO2_LOOP_INFINITE; v->SubmitSourceBuffer(&b); }
        submitted = true;
        subLoop = loop;
    }

    void Pan2D(float* m) const {
        UINT32 dn = e->outCh;
        float l = pan > 0 ? VolGain(-pan) : 1.0f, r = pan < 0 ? VolGain(pan) : 1.0f;
        memset(m, 0, sizeof(float) * ch * dn);
        if (dn == 1) { for (UINT32 s = 0; s < ch; s++) m[s] = 1.0f / ch; return; }
        if (ch == 1) { m[0] = l; m[1] = r; }
        else { m[0 * 2 + 0] = l; m[1 * 2 + 1] = r; }
    }
    // DirectSound distance gain, X3DAudio direction (normalised so the loudest speaker gets the full
    // level, like DirectSound's panning) and Doppler.
    float Calc3D(float* m, float* dop) {
        const Listener3D& L = e->cur;
        X3DAUDIO_LISTENER li = {};
        D3DVECTOR lp = DV(0, 0, 0);
        if (cur.mode == DS3DMODE_HEADRELATIVE) {
            li.OrientFront.z = 1; li.OrientTop.y = 1;
        } else {
            lp = L.pos;
            li.Position = XV(L.pos); li.Velocity = XV(L.vel);
            Orthonormal(L.front, L.top, &li.OrientFront, &li.OrientTop);
        }
        static FLOAT32 az[2];
        static X3DAUDIO_DISTANCE_CURVE_POINT flatPts[2] = { { 0.0f, 1.0f }, { 1.0f, 1.0f } };
        static X3DAUDIO_DISTANCE_CURVE flat = { flatPts, 2 };
        X3DAUDIO_EMITTER em = {};
        em.OrientFront.z = 1; em.OrientTop.y = 1;
        em.Position = XV(cur.pos); em.Velocity = XV(cur.vel);
        em.ChannelCount = ch; em.pChannelAzimuths = az;
        em.pVolumeCurve = &flat;
        em.CurveDistanceScaler = 1.0f;
        em.DopplerScaler = L.doppler;
        float dx = cur.pos.x - lp.x, dy = cur.pos.y - lp.y, dz = cur.pos.z - lp.z, d = sqrtf(dx * dx + dy * dy + dz * dz);
        float dc = d < cur.maxD ? d : cur.maxD;
        float gain = dc <= cur.minD ? 1.0f : cur.minD / (cur.minD + L.rolloff * (dc - cur.minD));
        if ((flags & DSBCAPS_MUTE3DATMAXDISTANCE) && d > cur.maxD) gain = 0;
        X3DAUDIO_DSP_SETTINGS dsp = {};
        dsp.SrcChannelCount = ch;
        dsp.DstChannelCount = e->outCh;
        dsp.pMatrixCoefficients = m;
        UINT32 fl = X3DAUDIO_CALCULATE_MATRIX | (L.doppler > 0 ? X3DAUDIO_CALCULATE_DOPPLER : 0);
        EnsureX3D(e);
        pX3DAudioCalculate(e->x3d, &li, &em, fl, &dsp);
        UINT32 n = ch * e->outCh;
        float mx = 0;
        for (UINT32 i = 0; i < n; i++) mx = m[i] > mx ? m[i] : mx;
        float k = mx > 1e-6f ? gain / mx : 0.0f;
        for (UINT32 i = 0; i < n; i++) m[i] *= k;
        *dop = (fl & X3DAUDIO_CALCULATE_DOPPLER) ? Clampf(dsp.DopplerFactor, 0.25f, 4.0f) : 1.0f;
        return gain;
    }
    void ApplyMix() {  // g_ecs held
        if (!v) return;
        float g = VolGain(vol);
        float m[kMaxCh * 2];
        float ratio = (freq ? (float)freq : (float)rate) / (float)rate, rev = 0;
        bool use3D = Is3D() && cur.mode != DS3DMODE_DISABLE;
        if (use3D) {
            float dop = 1;
            float dg = Calc3D(m, &dop);
            ratio *= dop;
            if (dg > 0 && e->revOn) rev = sqrtf(dg) * g_reverbGain;  // reverb falls off slower than the direct sound
        } else if (ch <= 2) Pan2D(m);
        float dGain = 1, dHF = 1, rGain = 1, rHF = 1;
        if (g_emuEax) {
            EaxSrcGains(src, &dGain, &dHF, &rGain, &rHF);
            if (ch <= 2) for (UINT32 i = 0; i < ch * e->outCh; i++) m[i] *= dGain;
            else g *= dGain;
            rev *= rGain;
            float fd = HFFilterFreq(dHF);
            if (fd != lastFiltD) {
                XAUDIO2_FILTER_PARAMETERS fp = { LowPassFilter, fd, fd >= XAUDIO2_MAX_FILTER_FREQUENCY ? 1.0f : 1.4142f };
                FiltCheck(v->SetOutputFilterParameters(e->master, &fp));
                lastFiltD = fd;
            }
            if (Is3D() && e->reverb) {
                float fr = HFFilterFreq(rHF);
                if (fr != lastFiltR) {
                    XAUDIO2_FILTER_PARAMETERS fp = { LowPassFilter, fr, fr >= XAUDIO2_MAX_FILTER_FREQUENCY ? 1.0f : 1.4142f };
                    FiltCheck(v->SetOutputFilterParameters(e->reverb, &fp));
                    lastFiltR = fr;
                }
            }
        }
        if (fabsf(g - lastVol) > 1e-5f) { v->SetVolume(g); lastVol = g; }
        if (ch <= 2) {
            UINT32 n = ch * e->outCh;
            bool diff = !matOk;
            for (UINT32 i = 0; !diff && i < n; i++) diff = fabsf(m[i] - lastMat[i]) > 1e-4f;
            if (diff) { v->SetOutputMatrix(e->master, ch, e->outCh, m); memcpy(lastMat, m, n * sizeof(float)); matOk = true; }
        }
        if (Is3D() && e->reverb) {
            float rm[4];
            UINT32 n = ch * e->revIn;
            for (UINT32 i = 0; i < n; i++) rm[i] = rev / (ch == 2 && e->revIn == 1 ? 2.0f : 1.0f);
            if (ch == 2 && e->revIn == 2) rm[1] = rm[2] = 0;  // L->L, R->R
            bool diff = !revOk;
            for (UINT32 i = 0; !diff && i < n; i++) diff = fabsf(rm[i] - lastRev[i]) > 1e-4f;
            if (diff) { v->SetOutputMatrix(e->reverb, ch, e->revIn, rm); memcpy(lastRev, rm, n * sizeof(float)); revOk = true; }
        }
        ratio = Clampf(ratio, XAUDIO2_MIN_FREQ_RATIO, 8.0f);
        if (fabsf(ratio - lastRatio) > 1e-4f) { v->SetFrequencyRatio(ratio); lastRatio = ratio; }
    }
    void Set3D(DWORD apply) {  // g_ecs held, pend changed
        if (apply == DS3D_DEFERRED) { pendDirty = true; return; }
        cur = pend;
        pendDirty = false;
        if (playing) ApplyMix();
    }

    // IUnknown
    STDMETHOD(QueryInterface)(REFIID iid, void** o) {
        if (!o) return E_POINTER;
        if (IsEqualGUID(iid, kMagicEmu)) { *o = this; return S_OK; }
        if (IsEqualGUID(iid, IID_IUnknown) || IsEqualGUID(iid, IID_IDirectSoundBuffer) || IsEqualGUID(iid, IID_IDirectSoundBuffer8)) *o = static_cast<IDirectSoundBuffer8*>(this);
        else if (IsEqualGUID(iid, IID_IDirectSound3DBuffer) && (flags & DSBCAPS_CTRL3D)) *o = static_cast<IDirectSound3DBuffer*>(this);
        else if (IsEqualGUID(iid, IID_IKsPropertySet) && g_emuEax) *o = static_cast<IKsPropertySet*>(this);
        else {
            char b[64];
            if (Detail(C_Count, 300)) Log("buf#%d QueryInterface %s -> not supported", id, GuidName(iid, b, sizeof b));
            *o = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHOD_(ULONG, AddRef)() { return InterlockedIncrement(&ref); }
    STDMETHOD_(ULONG, Release)() {
        ULONG n = InterlockedDecrement(&ref);
        if (!n) {
            Count(C_Release);
            EnterCriticalSection(&g_ecs);
            DropVoice();
            e->bufs.erase(this);
            MemRelease(mem);
            EngineRelease(e);
            LeaveCriticalSection(&g_ecs);
            delete this;
        }
        return n;
    }
    // IDirectSoundBuffer
    STDMETHOD(GetCaps)(LPDSBCAPS c) {
        if (!c || c->dwSize < sizeof(DSBCAPS)) return DSERR_INVALIDPARAM;
        c->dwFlags = flags | (flags & DSBCAPS_LOCHARDWARE ? 0 : DSBCAPS_LOCSOFTWARE);
        c->dwBufferBytes = Bytes();
        c->dwUnlockTransferRate = 0;
        c->dwPlayCpuOverhead = 0;
        return DS_OK;
    }
    STDMETHOD(GetCurrentPosition)(LPDWORD play, LPDWORD write) {
        Count(C_GetPos);
        EnterCriticalSection(&g_ecs);
        DWORD rd, shown;
        Positions(&rd, &shown);
        DWORD p = shown * align, w = p;
        if (playing) {  // write cursor: the read position plus one 10 ms pass
            DWORD pass = rate / 100;
            if (pass > frames / 4) pass = frames / 4;
            w = (rd + pass) % frames * align;
        }
        LeaveCriticalSection(&g_ecs);
        if (play) *play = p;
        if (write) *write = w;
        return DS_OK;
    }
    STDMETHOD(GetFormat)(LPWAVEFORMATEX f, DWORD n, LPDWORD written) {
        DWORD size = sizeof(WAVEFORMATEX) + fmt.Format.cbSize;
        if (!f) { if (!written) return DSERR_INVALIDPARAM; *written = size; return DS_OK; }
        DWORD c = n < size ? n : size;
        memcpy(f, &fmt, c);
        if (written) *written = c;
        return DS_OK;
    }
    STDMETHOD(GetVolume)(LPLONG p) { if (!p) return DSERR_INVALIDPARAM; *p = vol; return DS_OK; }
    STDMETHOD(GetPan)(LPLONG p) { if (!p) return DSERR_INVALIDPARAM; *p = pan; return DS_OK; }
    STDMETHOD(GetFrequency)(LPDWORD p) { if (!p) return DSERR_INVALIDPARAM; *p = freq ? freq : rate; return DS_OK; }
    STDMETHOD(GetStatus)(LPDWORD s) {
        Count(C_GetStatus);
        if (!s) return DSERR_INVALIDPARAM;
        EnterCriticalSection(&g_ecs);
        PosFrames();
        *s = playing ? DSBSTATUS_PLAYING | (looping ? DSBSTATUS_LOOPING : 0) : 0;
        LeaveCriticalSection(&g_ecs);
        return DS_OK;
    }
    STDMETHOD(Initialize)(LPDIRECTSOUND, LPCDSBUFFERDESC) { return DSERR_ALREADYINITIALIZED; }
    STDMETHOD(Lock)(DWORD off, DWORD n, LPVOID* p1, LPDWORD n1, LPVOID* p2, LPDWORD n2, DWORD f) {
        Count(C_Lock);
        if (!p1 || !n1) return DSERR_INVALIDPARAM;
        DWORD size = Bytes();
        if (f & DSBLOCK_FROMWRITECURSOR) GetCurrentPosition(nullptr, &off);
        if (f & DSBLOCK_ENTIREBUFFER) n = size;
        if (off >= size || !n || n > size) return DSERR_INVALIDPARAM;
        // Diagnostics: where the game writes compared with XAudio2's read position. "ahead" is
        // the unread data left before the written region; under one 10 ms pass XAudio2 may
        // already have read stale data, and a region longer than the free space overwrites
        // data not played yet.
        EnterCriticalSection(&g_ecs);
        bool pl = playing && v;
        DWORD play = PosFrames() * align;
        LeaveCriticalSection(&g_ecs);
        if (!pl) InterlockedIncrement(&g_lockStat[0]);
        else {
            DWORD ahead = (off + size - play) % size;
            DWORD pass = rate / 100 * align;
            int k = ahead < pass ? 2 : ahead + n > size ? 3 : 1;
            InterlockedIncrement(&g_lockStat[k]);
            if (Detail(C_Lock, 150))
                Log("buf#%d Lock off %lu bytes %lu, play %lu: %.1f ms unread ahead, %.1f ms written%s", id, off, n, play,
                    ahead * 1000.0 / (rate * align), n * 1000.0 / (rate * align), k == 2 ? " LATE" : k == 3 ? " OVERWRITES UNREAD DATA" : "");
        }
        *p1 = mem->p + off;
        if (off + n <= size || !p2) {
            *n1 = off + n <= size ? n : size - off;
            if (p2) *p2 = nullptr;
            if (n2) *n2 = 0;
        } else {
            *n1 = size - off;
            *p2 = mem->p;
            if (n2) *n2 = n - *n1;
        }
        return DS_OK;
    }
    STDMETHOD(Play)(DWORD, DWORD, DWORD f) {
        Count((f & DSBPLAY_LOOPING) ? C_PlayLoop : C_Play);
        EnterCriticalSection(&g_ecs);
        HRESULT hr = DS_OK;
        if (v) {
            bool loop = (f & DSBPLAY_LOOPING) != 0;
            DWORD p = PosFrames();
            if (submitted && subLoop != loop) { DropVoice(); start = p; if (!MakeVoice()) hr = DSERR_GENERIC; }
            if (v) {
                if (!submitted) Submit(loop);
                playing = true;
                looping = loop;
                if (pendDirty) { cur = pend; pendDirty = false; }
                ApplyMix();
                v->Start(0);
            }
        }
        LeaveCriticalSection(&g_ecs);
        if (Detail(C_Play, 60)) Log("buf#%d Play flags 0x%lx -> 0x%08lx", id, f, (unsigned long)hr);
        return hr;
    }
    STDMETHOD(SetCurrentPosition)(DWORD pos) {
        Count(C_SetPos);
        if (pos >= Bytes()) return DSERR_INVALIDPARAM;
        EnterCriticalSection(&g_ecs);
        HRESULT hr = DS_OK;
        if (v) {
            // XAudio2 cannot seek inside queued data: start a fresh voice from the new position
            if (submitted) { DropVoice(); if (!MakeVoice()) hr = DSERR_GENERIC; }
            start = pos / align;
            if (v && playing) { Submit(looping); ApplyMix(); v->Start(0); }
        } else start = pos / align;
        LeaveCriticalSection(&g_ecs);
        return hr;
    }
    STDMETHOD(SetFormat)(LPCWAVEFORMATEX) { return DSERR_INVALIDCALL; }
    STDMETHOD(SetVolume)(LONG x) {
        Count(C_SetVolume);
        if (x < DSBVOLUME_MIN || x > DSBVOLUME_MAX) return DSERR_INVALIDPARAM;
        EnterCriticalSection(&g_ecs); vol = x; ApplyMix(); LeaveCriticalSection(&g_ecs);
        return DS_OK;
    }
    STDMETHOD(SetPan)(LONG x) {
        Count(C_SetPan);
        if (x < DSBPAN_LEFT || x > DSBPAN_RIGHT) return DSERR_INVALIDPARAM;
        EnterCriticalSection(&g_ecs); pan = x; ApplyMix(); LeaveCriticalSection(&g_ecs);
        return DS_OK;
    }
    STDMETHOD(SetFrequency)(DWORD x) {
        Count(C_SetFrequency);
        if (x && (x < DSBFREQUENCY_MIN || x > DSBFREQUENCY_MAX)) return DSERR_INVALIDPARAM;
        EnterCriticalSection(&g_ecs); freq = x; ApplyMix(); LeaveCriticalSection(&g_ecs);
        return DS_OK;
    }
    STDMETHOD(Stop)() {
        Count(C_Stop);
        EnterCriticalSection(&g_ecs);
        if (v && playing) { v->Stop(0); playing = false; }
        LeaveCriticalSection(&g_ecs);
        return DS_OK;
    }
    STDMETHOD(Unlock)(LPVOID, DWORD, LPVOID, DWORD) { Count(C_Unlock); return DS_OK; }  // the voice reads this memory directly
    STDMETHOD(Restore)() { Count(C_Restore); return DS_OK; }
    STDMETHOD(SetFX)(DWORD n, LPDSEFFECTDESC, LPDWORD) { Count(C_SetFX); Log("buf#%d SetFX %lu effect(s): not supported", id, n); return DSERR_CONTROLUNAVAIL; }
    STDMETHOD(AcquireResources)(DWORD, DWORD n, LPDWORD res) { for (DWORD i = 0; res && i < n; i++) res[i] = DSFXR_UNALLOCATED; return DS_OK; }
    STDMETHOD(GetObjectInPath)(REFGUID, DWORD, REFGUID, LPVOID* o) { if (o) *o = nullptr; return DSERR_OBJECTNOTFOUND; }
    // IDirectSound3DBuffer
    STDMETHOD(GetAllParameters)(LPDS3DBUFFER p) {
        Count(C_3dGet);
        if (!p || p->dwSize < sizeof(DS3DBUFFER)) return DSERR_INVALIDPARAM;
        p->vPosition = pend.pos; p->vVelocity = pend.vel; p->dwInsideConeAngle = pend.inA; p->dwOutsideConeAngle = pend.outA;
        p->vConeOrientation = pend.coneO; p->lConeOutsideVolume = pend.coneVol; p->flMinDistance = pend.minD; p->flMaxDistance = pend.maxD; p->dwMode = pend.mode;
        return DS_OK;
    }
    STDMETHOD(GetConeAngles)(LPDWORD a, LPDWORD b) { Count(C_3dGet); if (a) *a = pend.inA; if (b) *b = pend.outA; return DS_OK; }
    STDMETHOD(GetConeOrientation)(D3DVECTOR* o) { Count(C_3dGet); if (o) *o = pend.coneO; return DS_OK; }
    STDMETHOD(GetConeOutsideVolume)(LPLONG o) { Count(C_3dGet); if (o) *o = pend.coneVol; return DS_OK; }
    STDMETHOD(GetMaxDistance)(D3DVALUE* o) { Count(C_3dGet); if (o) *o = pend.maxD; return DS_OK; }
    STDMETHOD(GetMinDistance)(D3DVALUE* o) { Count(C_3dGet); if (o) *o = pend.minD; return DS_OK; }
    STDMETHOD(GetMode)(LPDWORD o) { Count(C_3dGet); if (o) *o = pend.mode; return DS_OK; }
    STDMETHOD(GetPosition)(D3DVECTOR* o) { Count(C_3dGet); if (o) *o = pend.pos; return DS_OK; }
    STDMETHOD(GetVelocity)(D3DVECTOR* o) { Count(C_3dGet); if (o) *o = pend.vel; return DS_OK; }
    STDMETHOD(SetAllParameters)(LPCDS3DBUFFER p, DWORD a) {
        Count(C_3dSetAll);
        if (!p) return DSERR_INVALIDPARAM;
        EnterCriticalSection(&g_ecs);
        pend.pos = p->vPosition; pend.vel = p->vVelocity; pend.inA = p->dwInsideConeAngle; pend.outA = p->dwOutsideConeAngle;
        pend.coneO = p->vConeOrientation; pend.coneVol = p->lConeOutsideVolume; pend.minD = p->flMinDistance; pend.maxD = p->flMaxDistance; pend.mode = p->dwMode;
        Set3D(a);
        LeaveCriticalSection(&g_ecs);
        return DS_OK;
    }
    STDMETHOD(SetConeAngles)(DWORD i, DWORD o, DWORD a) { Count(C_3dSetCone); EnterCriticalSection(&g_ecs); pend.inA = i; pend.outA = o; Set3D(a); LeaveCriticalSection(&g_ecs); return DS_OK; }
    STDMETHOD(SetConeOrientation)(D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD a) { Count(C_3dSetCone); EnterCriticalSection(&g_ecs); pend.coneO = DV(x, y, z); Set3D(a); LeaveCriticalSection(&g_ecs); return DS_OK; }
    STDMETHOD(SetConeOutsideVolume)(LONG x, DWORD a) { Count(C_3dSetCone); EnterCriticalSection(&g_ecs); pend.coneVol = x; Set3D(a); LeaveCriticalSection(&g_ecs); return DS_OK; }
    STDMETHOD(SetMaxDistance)(D3DVALUE x, DWORD a) { Count(C_3dSetMaxDist); EnterCriticalSection(&g_ecs); pend.maxD = x; Set3D(a); LeaveCriticalSection(&g_ecs); return DS_OK; }
    STDMETHOD(SetMinDistance)(D3DVALUE x, DWORD a) { Count(C_3dSetMinDist); EnterCriticalSection(&g_ecs); pend.minD = x; Set3D(a); LeaveCriticalSection(&g_ecs); return DS_OK; }
    STDMETHOD(SetMode)(DWORD x, DWORD a) { Count(C_3dSetMode); EnterCriticalSection(&g_ecs); pend.mode = x; Set3D(a); LeaveCriticalSection(&g_ecs); return DS_OK; }
    STDMETHOD(SetPosition)(D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD a) { Count(C_3dSetPosition); EnterCriticalSection(&g_ecs); pend.pos = DV(x, y, z); Set3D(a); LeaveCriticalSection(&g_ecs); return DS_OK; }
    STDMETHOD(SetVelocity)(D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD a) { Count(C_3dSetVelocity); EnterCriticalSection(&g_ecs); pend.vel = DV(x, y, z); Set3D(a); LeaveCriticalSection(&g_ecs); return DS_OK; }
    // IKsPropertySet
    STDMETHOD(Get)(REFGUID g, ULONG pid, LPVOID, ULONG, LPVOID data, ULONG len, PULONG ret) { return EmuKsGet(id, g, pid, data, len, ret); }
    STDMETHOD(Set)(REFGUID g, ULONG pid, LPVOID, ULONG, LPVOID data, ULONG len) {
        if (IsEqualGUID(g, kEax4Source)) {
            Count(C_KsSet);
            EnterCriticalSection(&g_ecs);
            bool ok = EaxSrcSet(src, pid, (const BYTE*)data, len);
            if (ok && playing) ApplyMix();
            LeaveCriticalSection(&g_ecs);
            InterlockedIncrement(&g_srcSets);
            char b[400];
            HexFloats(data, len, b, sizeof b);
            static volatile LONG logged;
            if (InterlockedIncrement(&logged) <= 300) Log("buf#%d EAX source id %lu len %lu:%s%s", id, pid & ~EAX_DEFERRED, len, b, ok ? "" : " (ignored)");
            return S_OK;
        }
        return EmuKsSet(e, id, g, pid, data, len);
    }
    STDMETHOD(QuerySupport)(REFGUID g, ULONG pid, PULONG s) { return EmuKsQuery(id, g, pid, s); }
};

static EBuf* AsEBuf(IUnknown* p) {
    void* o = nullptr;
    if (p && SUCCEEDED(p->QueryInterface(kMagicEmu, &o))) return (EBuf*)o;
    return nullptr;
}

static void Recompute3D(Engine* e, bool all) {  // g_ecs held
    for (EBuf* b : e->bufs)
        if (b->Is3D() && b->v && (all || b->playing)) b->ApplyMix();
}

// ---- primary buffer: master volume and the 3D listener
struct EDS;
struct EPrimary : IDirectSoundBuffer, IDirectSound3DListener, IKsPropertySet {
    LONG ref = 1;
    int id;
    Engine* e;
    EDS* owner;
    DWORD flags;
    WAVEFORMATEX fmt = { WAVE_FORMAT_PCM, 2, 44100, 176400, 4, 16, 0 };
    LONG vol = 0, pan = 0;
    bool playing = false;
    EPrimary(Engine* en, EDS* ow, DWORD f) : e(en), owner(ow), flags(f) { id = InterlockedIncrement(&g_bufNo); e->ref++; }  // g_ecs held

    void SetL(DWORD apply) {  // g_ecs held, e->pend changed
        if (apply == DS3D_DEFERRED) { e->pendDirty = true; return; }
        e->cur = e->pend;
        e->pendDirty = false;
        Recompute3D(e, false);
    }

    STDMETHOD(QueryInterface)(REFIID iid, void** o) {
        if (!o) return E_POINTER;
        if (IsEqualGUID(iid, IID_IUnknown) || IsEqualGUID(iid, IID_IDirectSoundBuffer)) *o = static_cast<IDirectSoundBuffer*>(this);
        else if (IsEqualGUID(iid, IID_IDirectSound3DListener)) *o = static_cast<IDirectSound3DListener*>(this);
        else if (IsEqualGUID(iid, IID_IKsPropertySet) && g_emuEax) *o = static_cast<IKsPropertySet*>(this);
        else {
            char b[64];
            if (Detail(C_Count, 300)) Log("primary QueryInterface %s -> not supported", GuidName(iid, b, sizeof b));
            *o = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHOD_(ULONG, AddRef)() { return InterlockedIncrement(&ref); }
    STDMETHOD_(ULONG, Release)();
    // IDirectSoundBuffer
    STDMETHOD(GetCaps)(LPDSBCAPS c) {
        if (!c || c->dwSize < sizeof(DSBCAPS)) return DSERR_INVALIDPARAM;
        c->dwFlags = flags | DSBCAPS_LOCSOFTWARE; c->dwBufferBytes = 4 * 4410; c->dwUnlockTransferRate = 0; c->dwPlayCpuOverhead = 0;
        return DS_OK;
    }
    STDMETHOD(GetCurrentPosition)(LPDWORD p, LPDWORD w) { if (p) *p = 0; if (w) *w = 0; return DS_OK; }
    STDMETHOD(GetFormat)(LPWAVEFORMATEX f, DWORD n, LPDWORD written) {
        if (!f) { if (!written) return DSERR_INVALIDPARAM; *written = sizeof fmt; return DS_OK; }
        DWORD c = n < sizeof fmt ? n : sizeof fmt;
        memcpy(f, &fmt, c);
        if (written) *written = c;
        return DS_OK;
    }
    STDMETHOD(GetVolume)(LPLONG p) { if (!p) return DSERR_INVALIDPARAM; *p = vol; return DS_OK; }
    STDMETHOD(GetPan)(LPLONG p) { if (!p) return DSERR_INVALIDPARAM; *p = pan; return DS_OK; }
    STDMETHOD(GetFrequency)(LPDWORD) { return DSERR_CONTROLUNAVAIL; }
    STDMETHOD(GetStatus)(LPDWORD s) { if (!s) return DSERR_INVALIDPARAM; *s = playing ? DSBSTATUS_PLAYING | DSBSTATUS_LOOPING : 0; return DS_OK; }
    STDMETHOD(Initialize)(LPDIRECTSOUND, LPCDSBUFFERDESC) { return DSERR_ALREADYINITIALIZED; }
    STDMETHOD(Lock)(DWORD, DWORD, LPVOID*, LPDWORD, LPVOID*, LPDWORD, DWORD) { return DSERR_PRIOLEVELNEEDED; }
    STDMETHOD(Play)(DWORD, DWORD, DWORD f) { if (!(f & DSBPLAY_LOOPING)) return DSERR_INVALIDPARAM; playing = true; return DS_OK; }
    STDMETHOD(SetCurrentPosition)(DWORD) { return DSERR_INVALIDCALL; }
    STDMETHOD(SetFormat)(LPCWAVEFORMATEX f) {
        Count(C_SetFormat);
        if (!f) return DSERR_INVALIDPARAM;
        fmt = *f; fmt.cbSize = 0;
        char w[96]; FmtWave(f, w, sizeof w);
        Log("primary SetFormat %s (XAudio2 mixes at %u Hz float)", w, kRate);
        return DS_OK;
    }
    STDMETHOD(SetVolume)(LONG x) {
        Count(C_SetVolume);
        if (x < DSBVOLUME_MIN || x > DSBVOLUME_MAX) return DSERR_INVALIDPARAM;
        vol = x;
        EnterCriticalSection(&g_ecs); e->master->SetVolume(VolGain(x)); LeaveCriticalSection(&g_ecs);
        if (Detail(C_SetVolume, 30)) Log("primary SetVolume %ld", x);
        return DS_OK;
    }
    STDMETHOD(SetPan)(LONG x) { pan = x; return DS_OK; }
    STDMETHOD(SetFrequency)(DWORD) { return DSERR_CONTROLUNAVAIL; }
    STDMETHOD(Stop)() { playing = false; return DS_OK; }
    STDMETHOD(Unlock)(LPVOID, DWORD, LPVOID, DWORD) { return DSERR_INVALIDCALL; }
    STDMETHOD(Restore)() { return DS_OK; }
    // IDirectSound3DListener
    STDMETHOD(GetAllParameters)(LPDS3DLISTENER p) {
        Count(C_LGet);
        if (!p || p->dwSize < sizeof(DS3DLISTENER)) return DSERR_INVALIDPARAM;
        const Listener3D& l = e->pend;
        p->vPosition = l.pos; p->vVelocity = l.vel; p->vOrientFront = l.front; p->vOrientTop = l.top;
        p->flDistanceFactor = l.distF; p->flRolloffFactor = l.rolloff; p->flDopplerFactor = l.doppler;
        return DS_OK;
    }
    STDMETHOD(GetDistanceFactor)(D3DVALUE* o) { Count(C_LGet); if (o) *o = e->pend.distF; return DS_OK; }
    STDMETHOD(GetDopplerFactor)(D3DVALUE* o) { Count(C_LGet); if (o) *o = e->pend.doppler; return DS_OK; }
    STDMETHOD(GetOrientation)(D3DVECTOR* f, D3DVECTOR* t) { Count(C_LGet); if (f) *f = e->pend.front; if (t) *t = e->pend.top; return DS_OK; }
    STDMETHOD(GetPosition)(D3DVECTOR* o) { Count(C_LGet); if (o) *o = e->pend.pos; return DS_OK; }
    STDMETHOD(GetRolloffFactor)(D3DVALUE* o) { Count(C_LGet); if (o) *o = e->pend.rolloff; return DS_OK; }
    STDMETHOD(GetVelocity)(D3DVECTOR* o) { Count(C_LGet); if (o) *o = e->pend.vel; return DS_OK; }
    STDMETHOD(SetAllParameters)(LPCDS3DLISTENER p, DWORD a) {
        Count(C_LSetAll);
        if (!p) return DSERR_INVALIDPARAM;
        EnterCriticalSection(&g_ecs);
        Listener3D& l = e->pend;
        l.pos = p->vPosition; l.vel = p->vVelocity; l.front = p->vOrientFront; l.top = p->vOrientTop;
        l.distF = p->flDistanceFactor; l.rolloff = p->flRolloffFactor; l.doppler = p->flDopplerFactor;
        SetL(a);
        LeaveCriticalSection(&g_ecs);
        return DS_OK;
    }
    STDMETHOD(SetDistanceFactor)(D3DVALUE x, DWORD a) {
        Count(C_LSetDistance);
        if (Detail(C_LSetDistance)) Log("listener SetDistanceFactor %.4f apply %lu", x, a);
        EnterCriticalSection(&g_ecs); e->pend.distF = x; SetL(a); LeaveCriticalSection(&g_ecs); return DS_OK;
    }
    STDMETHOD(SetDopplerFactor)(D3DVALUE x, DWORD a) {
        Count(C_LSetDoppler);
        if (Detail(C_LSetDoppler)) Log("listener SetDopplerFactor %.3f apply %lu", x, a);
        EnterCriticalSection(&g_ecs); e->pend.doppler = x; SetL(a); LeaveCriticalSection(&g_ecs); return DS_OK;
    }
    STDMETHOD(SetOrientation)(D3DVALUE x, D3DVALUE y, D3DVALUE z, D3DVALUE ux, D3DVALUE uy, D3DVALUE uz, DWORD a) {
        Count(C_LSetOrientation);
        EnterCriticalSection(&g_ecs); e->pend.front = DV(x, y, z); e->pend.top = DV(ux, uy, uz); SetL(a); LeaveCriticalSection(&g_ecs); return DS_OK;
    }
    STDMETHOD(SetPosition)(D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD a) {
        Count(C_LSetPosition);
        EnterCriticalSection(&g_ecs); e->pend.pos = DV(x, y, z); SetL(a); LeaveCriticalSection(&g_ecs); return DS_OK;
    }
    STDMETHOD(SetRolloffFactor)(D3DVALUE x, DWORD a) {
        Count(C_LSetRolloff);
        if (Detail(C_LSetRolloff)) Log("listener SetRolloffFactor %.3f apply %lu", x, a);
        EnterCriticalSection(&g_ecs); e->pend.rolloff = x; SetL(a); LeaveCriticalSection(&g_ecs); return DS_OK;
    }
    STDMETHOD(SetVelocity)(D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD a) {
        Count(C_LSetVelocity);
        EnterCriticalSection(&g_ecs); e->pend.vel = DV(x, y, z); SetL(a); LeaveCriticalSection(&g_ecs); return DS_OK;
    }
    STDMETHOD(CommitDeferredSettings)() {
        Count(C_LCommit);
        EnterCriticalSection(&g_ecs);
        if (e->pendDirty) { e->cur = e->pend; e->pendDirty = false; }
        for (EBuf* b : e->bufs) if (b->pendDirty) { b->cur = b->pend; b->pendDirty = false; }
        Recompute3D(e, false);
        LeaveCriticalSection(&g_ecs);
        return DS_OK;
    }
    // IKsPropertySet
    STDMETHOD(Get)(REFGUID g, ULONG pid, LPVOID, ULONG, LPVOID data, ULONG len, PULONG ret) { return EmuKsGet(id, g, pid, data, len, ret); }
    STDMETHOD(Set)(REFGUID g, ULONG pid, LPVOID, ULONG, LPVOID data, ULONG len) { return EmuKsSet(e, id, g, pid, data, len); }
    STDMETHOD(QuerySupport)(REFGUID g, ULONG pid, PULONG s) { return EmuKsQuery(id, g, pid, s); }
};

// ---- the DirectSound object
struct EDS : IDirectSound8 {
    LONG ref = 1;
    Engine* e;
    EPrimary* prim = nullptr;
    int no;
    EDS(Engine* en, int n) : e(en), no(n) {}

    STDMETHOD(QueryInterface)(REFIID iid, void** o) {
        if (!o) return E_POINTER;
        if (IsEqualGUID(iid, IID_IUnknown) || IsEqualGUID(iid, IID_IDirectSound) || IsEqualGUID(iid, IID_IDirectSound8)) { AddRef(); *o = this; return S_OK; }
        char b[64];
        Log("DirectSound#%d (XAudio2) QueryInterface %s -> not supported", no, GuidName(iid, b, sizeof b));
        *o = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() { return InterlockedIncrement(&ref); }
    STDMETHOD_(ULONG, Release)() {
        ULONG n = InterlockedDecrement(&ref);
        if (!n) {
            EnterCriticalSection(&g_ecs);
            int left = 0;
            for (EBuf* b : e->bufs) { b->Kill(); left++; }  // like DirectSound: its buffers die with it
            if (prim) prim->owner = nullptr;
            Log("DirectSound#%d (XAudio2) released (%d buffers still referenced)", no, left);
            EngineRelease(e);
            LeaveCriticalSection(&g_ecs);
            delete this;
        }
        return n;
    }
    STDMETHOD(CreateSoundBuffer)(LPCDSBUFFERDESC d, LPDIRECTSOUNDBUFFER* out, LPUNKNOWN) {
        Count(C_CreateBuffer);
        if (!d || !out || d->dwSize < sizeof(DSBUFFERDESC1)) return DSERR_INVALIDPARAM;
        *out = nullptr;
        HRESULT hr = DS_OK;
        int bid = 0;
        EnterCriticalSection(&g_ecs);
        if (d->dwFlags & DSBCAPS_PRIMARYBUFFER) {
            if (prim) prim->AddRef(); else prim = new EPrimary(e, this, d->dwFlags);
            *out = static_cast<IDirectSoundBuffer*>(prim);
            bid = prim->id;
        } else {
            const WAVEFORMATEX* w = d->lpwfxFormat;
            if (!w || !w->nChannels || !w->nBlockAlign || !w->nSamplesPerSec || d->dwBufferBytes < DSBSIZE_MIN || d->dwBufferBytes > DSBSIZE_MAX) hr = DSERR_INVALIDPARAM;
            else if (w->wFormatTag != WAVE_FORMAT_PCM && w->wFormatTag != WAVE_FORMAT_EXTENSIBLE && w->wFormatTag != WAVE_FORMAT_IEEE_FLOAT) hr = DSERR_BADFORMAT;
            else if (w->nChannels > kMaxCh) hr = DSERR_BADFORMAT;
            else if ((d->dwFlags & DSBCAPS_LOCHARDWARE) && !g_emuEax) hr = E_NOTIMPL;  // as on Windows: no hardware buffers
            else if (d->dwBufferBytes / w->nBlockAlign == 0) hr = DSERR_INVALIDPARAM;
            else {
                DWORD bytes = d->dwBufferBytes / w->nBlockAlign * w->nBlockAlign;
                EMem* m = new EMem{ (BYTE*)malloc(bytes), bytes, 1 };
                memset(m->p, w->wBitsPerSample == 8 ? 0x80 : 0, bytes);
                EBuf* b = new EBuf(e, m, d->dwFlags, w);
                if (!b->MakeVoice()) { b->Release(); hr = DSERR_BADFORMAT; }
                else { *out = static_cast<IDirectSoundBuffer*>(static_cast<IDirectSoundBuffer8*>(b)); bid = b->id; }
            }
        }
        LeaveCriticalSection(&g_ecs);
        char f[200], w[96], b[64];
        FmtFlags(d->dwFlags, f, sizeof f);
        FmtWave(d->lpwfxFormat, w, sizeof w);
        if (Detail(C_CreateBuffer, 400))
            Log("DirectSound#%d (XAudio2) CreateSoundBuffer flags %s bytes %lu %s alg %s -> 0x%08lx buf#%d", no, f, d->dwBufferBytes, w,
                d->dwSize >= sizeof(DSBUFFERDESC) ? GuidName(d->guid3DAlgorithm, b, sizeof b) : "-", (unsigned long)hr, bid);
        return hr;
    }
    STDMETHOD(GetCaps)(LPDSCAPS c) {
        if (!c || c->dwSize < sizeof(DSCAPS)) return DSERR_INVALIDPARAM;
        DWORD size = c->dwSize;
        memset(c, 0, size);
        c->dwSize = size;
        c->dwFlags = DSCAPS_PRIMARYMONO | DSCAPS_PRIMARYSTEREO | DSCAPS_PRIMARY8BIT | DSCAPS_PRIMARY16BIT | DSCAPS_CONTINUOUSRATE |
                     DSCAPS_SECONDARYMONO | DSCAPS_SECONDARYSTEREO | DSCAPS_SECONDARY8BIT | DSCAPS_SECONDARY16BIT;
        c->dwMinSecondarySampleRate = DSBFREQUENCY_MIN;
        c->dwMaxSecondarySampleRate = DSBFREQUENCY_MAX;
        c->dwPrimaryBuffers = 1;
        DWORD hw = g_emuEax ? 64 : 0;  // EAX: hardware 3D voices, as an EAX card reported
        c->dwMaxHwMixingAllBuffers = c->dwMaxHwMixingStaticBuffers = c->dwMaxHwMixingStreamingBuffers = hw;
        c->dwFreeHwMixingAllBuffers = c->dwFreeHwMixingStaticBuffers = c->dwFreeHwMixingStreamingBuffers = hw;
        c->dwMaxHw3DAllBuffers = c->dwMaxHw3DStaticBuffers = c->dwMaxHw3DStreamingBuffers = hw;
        c->dwFreeHw3DAllBuffers = c->dwFreeHw3DStaticBuffers = c->dwFreeHw3DStreamingBuffers = hw;
        return DS_OK;
    }
    STDMETHOD(DuplicateSoundBuffer)(LPDIRECTSOUNDBUFFER src, LPDIRECTSOUNDBUFFER* out) {
        Count(C_Duplicate);
        if (!out) return DSERR_INVALIDPARAM;
        *out = nullptr;
        EBuf* s = AsEBuf(src);
        if (!s || s->e != e) return DSERR_INVALIDPARAM;
        EnterCriticalSection(&g_ecs);
        s->mem->ref++;
        EBuf* b = new EBuf(e, s->mem, s->flags, &s->fmt.Format);
        b->vol = s->vol; b->pan = s->pan; b->freq = s->freq; b->cur = s->cur; b->pend = s->pend; b->src = s->src;
        HRESULT hr = DS_OK;
        if (!b->MakeVoice()) { b->Release(); hr = DSERR_GENERIC; }
        else *out = static_cast<IDirectSoundBuffer*>(static_cast<IDirectSoundBuffer8*>(b));
        LeaveCriticalSection(&g_ecs);
        if (Detail(C_Duplicate, 60)) Log("DirectSound#%d (XAudio2) DuplicateSoundBuffer buf#%d -> 0x%08lx", no, s->id, (unsigned long)hr);
        return hr;
    }
    STDMETHOD(SetCooperativeLevel)(HWND w, DWORD l) { Log("DirectSound#%d (XAudio2) SetCooperativeLevel %p %lu", no, (void*)w, l); return DS_OK; }
    STDMETHOD(Compact)() { return DS_OK; }
    STDMETHOD(GetSpeakerConfig)(LPDWORD c) {
        if (!c) return DSERR_INVALIDPARAM;
        switch (e->outCh) {
        case 1: *c = DSSPEAKER_MONO; break;
        case 4: *c = DSSPEAKER_QUAD; break;
        case 6: *c = 6; break;   // DSSPEAKER_5POINT1
        case 8: *c = 8; break;   // DSSPEAKER_7POINT1_SURROUND
        default: *c = DSSPEAKER_STEREO; break;
        }
        Log("DirectSound#%d (XAudio2) GetSpeakerConfig 0x%lx", no, *c);
        return DS_OK;
    }
    STDMETHOD(SetSpeakerConfig)(DWORD) { return DS_OK; }
    STDMETHOD(Initialize)(LPCGUID) { return DSERR_ALREADYINITIALIZED; }
    STDMETHOD(VerifyCertification)(LPDWORD c) { if (c) *c = DS_CERTIFIED; return DS_OK; }
};

STDMETHODIMP_(ULONG) EPrimary::Release() {
    ULONG n = InterlockedDecrement(&ref);
    if (!n) {
        EnterCriticalSection(&g_ecs);
        if (owner) owner->prim = nullptr;
        EngineRelease(e);
        LeaveCriticalSection(&g_ecs);
        delete this;
    }
    return n;
}

// Logs XAudio2 critical errors (e.g. the audio device removed or changed): the engine goes
// silent after one and only a new engine recovers.
struct EngineErrors : IXAudio2EngineCallback {
    void STDMETHODCALLTYPE OnProcessingPassStart() override {}
    void STDMETHODCALLTYPE OnProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnCriticalError(HRESULT hr) override {
        Log("XAudio2 CRITICAL ERROR 0x%08lx: output stopped (audio device lost or changed?)", (unsigned long)hr);
    }
};
static EngineErrors g_engineErrors;

static Engine* EngineCreate(int no) {  // g_ecs held
    if (!LoadXAudio()) return nullptr;
    static bool reaper;
    if (!reaper) {
        reaper = true;
        HANDLE ready = CreateEventA(nullptr, TRUE, FALSE, nullptr);
        CloseHandle(CreateThread(nullptr, 0, ReaperThread, ready, 0, nullptr));
        WaitForSingleObject(ready, 2000);  // the thread does not take g_ecs before signalling
        CloseHandle(ready);
    }
    Engine* e = new Engine;
    e->no = no;
    HRESULT hr = pXAudio2Create(&e->xa, 0, XAUDIO2_DEFAULT_PROCESSOR);
    if (SUCCEEDED(hr)) e->xa->RegisterForCallbacks(&g_engineErrors);
    if (SUCCEEDED(hr)) hr = e->xa->CreateMasteringVoice(&e->master, XAUDIO2_DEFAULT_CHANNELS, kRate, 0, nullptr, nullptr, AudioCategory_GameEffects);
    if (SUCCEEDED(hr)) {
        XAUDIO2_VOICE_DETAILS vd;
        e->master->GetVoiceDetails(&vd);
        if (vd.InputChannels > kMaxCh) {  // unusual device layout: mix in stereo, Windows maps it
            e->master->DestroyVoice();
            e->master = nullptr;
            hr = e->xa->CreateMasteringVoice(&e->master, 2, kRate, 0, nullptr, nullptr, AudioCategory_GameEffects);
            if (SUCCEEDED(hr)) e->master->GetVoiceDetails(&vd);
        }
        if (SUCCEEDED(hr)) { e->outCh = vd.InputChannels; e->master->GetChannelMask(&e->mask); }
    }
    if (FAILED(hr)) {
        Log("XAudio2 engine #%d: XAudio2Create / CreateMasteringVoice failed 0x%08lx", no, (unsigned long)hr);
        if (e->master) e->master->DestroyVoice();
        if (e->xa) e->xa->Release();
        delete e;
        return nullptr;
    }
    // reverb submix: stereo (or mono) in, the speaker layout out when the reverb supports it
    UINT32 o = (e->outCh == 6 || e->outCh == 8) ? e->outCh : e->outCh == 1 ? 1 : 2;
    const UINT32 tries[][2] = { { 2, o }, { 1, o }, { 2, 2 }, { 1, 1 } };
    HRESULT rhr = E_FAIL;
    for (auto& t : tries) {
        IUnknown* apo = nullptr;
        rhr = pCreateAudioReverb(&apo);
        if (FAILED(rhr)) break;
        XAUDIO2_EFFECT_DESCRIPTOR ed = { apo, TRUE, t[1] };
        XAUDIO2_EFFECT_CHAIN chain = { 1, &ed };
        rhr = e->xa->CreateSubmixVoice(&e->reverb, t[0], kRate, 0, 0, nullptr, &chain);
        apo->Release();
        if (SUCCEEDED(rhr)) { e->revIn = t[0]; e->revOut = t[1]; break; }
        e->reverb = nullptr;
        Log("XAudio2 engine #%d: reverb %u -> %u channels failed 0x%08lx", no, t[0], t[1], (unsigned long)rhr);
    }
    Log("XAudio2 engine #%d: %u speakers (mask 0x%lx) at %u Hz, reverb %u -> %u channels (0x%08lx), EAX %s, reverb gain %.2f",
        no, e->outCh, e->mask, kRate, e->revIn, e->revOut, (unsigned long)rhr, g_emuEax ? "on" : "off", g_reverbGain);
    g_engines.insert(e);
    return e;
}

static HRESULT CreateEmuDS(void** out, int no) {
    EnterCriticalSection(&g_ecs);
    Engine* e = EngineCreate(no);
    LeaveCriticalSection(&g_ecs);
    if (!e) return E_FAIL;
    *out = static_cast<IDirectSound8*>(new EDS(e, no));
    return DS_OK;
}

static void EmuStats() {
    EnterCriticalSection(&g_ecs);
    int engines = (int)g_engines.size(), bufs = 0, b3d = 0, playing = 0, p3d = 0, dead = 0, obst = 0, noRoom = 0;
    long worst = 0;
    bool rev = false;
    for (Engine* e : g_engines) {
        rev |= e->revOn;
        dead += (int)e->dead.size();
        for (EBuf* b : e->bufs) {
            bufs++;
            if (b->Is3D()) b3d++;
            if (b->playing) {
                playing++;
                if (b->Is3D()) p3d++;
                if (b->src.obstruction < 0 || b->src.occlusion < 0) obst++;
                if (b->src.obstruction < worst) worst = b->src.obstruction;
                if (!b->src.reverbActive || b->src.room <= -10000) noRoom++;
            }
        }
    }
    LONG srcSets = InterlockedExchange(&g_srcSets, 0);
    LeaveCriticalSection(&g_ecs);
    LONG ls[4];
    for (int i = 0; i < 4; i++) ls[i] = InterlockedExchange(&g_lockStat[i], 0);
    LONG ru = InterlockedExchange(&g_revUpdates, 0), rs = InterlockedExchange(&g_revSkipped, 0);
    if (engines)
        Log("5s XAudio2: engines %d, buffers %d (3D %d), playing %d (3D %d), voices to destroy %d, reverb %s (%ld updates, %ld unchanged) |"
            " Lock: stopped %ld, ok %ld, LATE %ld, OVERWRITE %ld | EAX source sets %ld, playing obstructed/occluded %d (strongest %ld mB), without reverb %d",
            engines, bufs, b3d, playing, p3d, dead, rev ? "on" : "off", ru, rs, ls[0], ls[1], ls[2], ls[3], srcSets, obst, worst, noRoom);
}

static void EmuInit(const char* ini) {
    InitializeCriticalSection(&g_ecs);
    g_engine = GetPrivateProfileIntA("Audio", "Engine", 0, ini);
    g_emuEax = GetPrivateProfileIntA("Audio", "EAX", 1, ini);
    char s[32];
    GetPrivateProfileStringA("Audio", "ReverbGain", "1.0", s, sizeof s, ini);
    g_reverbGain = Clampf((float)atof(s), 0.0f, 4.0f);
    g_onReverb = OnEaxReverb;
}
