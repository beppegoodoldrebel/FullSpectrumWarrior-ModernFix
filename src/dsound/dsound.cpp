// dsound.dll proxy for Full Spectrum Warrior (PC, 2004).
//
// FSW.DLL plays everything through DirectSound 8: 3D buffers + listener, EAX 4.0 through
// IKsPropertySet (the "EnableEAX" option), its own streaming (XACT-style .xwb/.xsb banks with
// Xbox ADPCM decoded by the game) and Bink videos (the game hands its IDirectSound to Bink).
// Since Vista DirectSound has no hardware 3D / EAX, so the reverb is gone.
//
// [Audio] Engine=1: the game's DirectSound 8 is emulated on XAudio2 + X3DAudio and its EAX 4
// reverb drives an XAudio2 reverb (emu.inl). Engine=0: the real DirectSound, wrapped and logged
// (fsw_dsound.log); FakeEAX=1 then answers the game's EAX calls without rendering anything.

#define WIN32_LEAN_AND_MEAN
#define INITGUID
#include <windows.h>
#include <mmsystem.h>
#include <dsound.h>
#include <stdio.h>
#include <stdarg.h>
#include <intrin.h>
#include <math.h>
#include <set>

static HMODULE g_real;
static FILE* g_log;
static char g_dir[MAX_PATH];
static int g_logOn = 1, g_fakeEax = 0;
static CRITICAL_SECTION g_cs;

static void Log(const char* fmt, ...) {
    if (!g_log) return;
    EnterCriticalSection(&g_cs);
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(g_log, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list a; va_start(a, fmt); vfprintf(g_log, fmt, a); va_end(a);
    fputc('\n', g_log); fflush(g_log);
    LeaveCriticalSection(&g_cs);
}

// ---- call counters, summed every 5 s
enum Cnt {
    C_CreateBuffer, C_Duplicate, C_Release, C_Lock, C_Unlock, C_Play, C_PlayLoop, C_Stop, C_GetPos, C_SetPos,
    C_GetStatus, C_SetVolume, C_SetPan, C_SetFrequency, C_SetFormat, C_Restore, C_SetFX,
    C_3dSetPosition, C_3dSetVelocity, C_3dSetMinDist, C_3dSetMaxDist, C_3dSetMode, C_3dSetCone, C_3dSetAll, C_3dGet,
    C_LSetPosition, C_LSetVelocity, C_LSetOrientation, C_LSetRolloff, C_LSetDoppler, C_LSetDistance, C_LSetAll,
    C_LCommit, C_LGet, C_KsGet, C_KsSet, C_KsQuery, C_Notify, C_Count
};
static const char* kCntName[C_Count] = {
    "CreateSoundBuffer", "DuplicateSoundBuffer", "buffer released", "Lock", "Unlock", "Play", "Play(LOOPING)", "Stop", "GetCurrentPosition", "SetCurrentPosition",
    "GetStatus", "SetVolume", "SetPan", "SetFrequency", "SetFormat", "Restore", "SetFX",
    "3D SetPosition", "3D SetVelocity", "3D SetMinDistance", "3D SetMaxDistance", "3D SetMode", "3D SetCone*", "3D SetAllParameters", "3D Get*",
    "L SetPosition", "L SetVelocity", "L SetOrientation", "L SetRolloffFactor", "L SetDopplerFactor", "L SetDistanceFactor", "L SetAllParameters",
    "L CommitDeferredSettings", "L Get*", "Ks Get", "Ks Set", "Ks QuerySupport", "SetNotificationPositions",
};
static volatile LONG g_cnt[C_Count + 1];
static volatile LONG g_detail[C_Count + 1];  // detailed log lines per counter so far
static void Count(Cnt c) { InterlockedIncrement(&g_cnt[c]); }
static bool Detail(Cnt c, LONG max = 12) { return InterlockedIncrement(&g_detail[c]) <= max; }

static const char* GuidName(REFGUID g, char* buf, size_t n) {
    static const struct { GUID g; const char* name; } k[] = {
        { IID_IDirectSoundBuffer, "IDirectSoundBuffer" }, { IID_IDirectSoundBuffer8, "IDirectSoundBuffer8" },
        { IID_IDirectSound3DBuffer, "IDirectSound3DBuffer" }, { IID_IDirectSound3DListener, "IDirectSound3DListener" },
        { IID_IKsPropertySet, "IKsPropertySet" }, { IID_IDirectSoundNotify, "IDirectSoundNotify" },
        { IID_IDirectSound, "IDirectSound" }, { IID_IDirectSound8, "IDirectSound8" }, { IID_IUnknown, "IUnknown" },
        { DS3DALG_NO_VIRTUALIZATION, "DS3DALG_NO_VIRTUALIZATION" }, { DS3DALG_HRTF_FULL, "DS3DALG_HRTF_FULL" },
        { DS3DALG_HRTF_LIGHT, "DS3DALG_HRTF_LIGHT" },
        { { 0x0306A6A8, 0xB224, 0x11D2, { 0x99, 0xE5, 0x00, 0x00, 0xE8, 0xD8, 0xC7, 0x22 } }, "EAX2 Listener" },
        { { 0x0306A6A7, 0xB224, 0x11D2, { 0x99, 0xE5, 0x00, 0x00, 0xE8, 0xD8, 0xC7, 0x22 } }, "EAX2 Buffer" },
        { { 0x4A4E6FC1, 0xC341, 0x11D1, { 0xB7, 0x3A, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } }, "EAX1 Listener" },
        { { 0x4A4E6FC0, 0xC341, 0x11D1, { 0xB7, 0x3A, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } }, "EAX1 Buffer" },
        { { 0xA8FA6882, 0xB476, 0x11D3, { 0xBD, 0xB9, 0x00, 0xC0, 0xF0, 0x2D, 0xDF, 0x87 } }, "EAX3 Listener" },
        { { 0xA8FA6881, 0xB476, 0x11D3, { 0xBD, 0xB9, 0x00, 0xC0, 0xF0, 0x2D, 0xDF, 0x87 } }, "EAX3 Buffer" },
        { { 0x1D4870AD, 0x0DEF, 0x43C0, { 0xA4, 0x0C, 0x52, 0x36, 0x32, 0x29, 0x63, 0x42 } }, "EAX4 Context" },
        { { 0xC4D79F1E, 0xF1AC, 0x436B, { 0xA8, 0x1D, 0xA7, 0x38, 0xE7, 0x04, 0x54, 0x69 } }, "EAX4 FXSlot0" },
        { { 0x08C00E96, 0x74BE, 0x4491, { 0x93, 0xAA, 0xE8, 0xAD, 0x35, 0xA4, 0x91, 0x17 } }, "EAX4 FXSlot1" },
        { { 0x1D433B88, 0xF0F6, 0x4637, { 0x91, 0x9F, 0x60, 0xE7, 0xE0, 0x6B, 0x5E, 0xDD } }, "EAX4 FXSlot2" },
        { { 0xEFFF08EA, 0xC7D8, 0x44AB, { 0x93, 0xAD, 0x6D, 0xBD, 0x5F, 0x91, 0x00, 0x64 } }, "EAX4 FXSlot3" },
        { { 0x1B86B823, 0x22DF, 0x4EAE, { 0x8B, 0x3C, 0x12, 0x78, 0xCE, 0x54, 0x42, 0x27 } }, "EAX4 Source" },
        { { 0x57E13437, 0xB932, 0x4AB2, { 0xB8, 0xBD, 0x52, 0x66, 0xC1, 0xA8, 0x87, 0xEE } }, "EAX5 Context" },
        { { 0x91F9590F, 0xC388, 0x407A, { 0x84, 0xB0, 0x1B, 0xAE, 0x0E, 0xF7, 0x1A, 0xBC } }, "EAX5 FXSlot0" },
        { { 0x8F5F7ACA, 0x9608, 0x4965, { 0x81, 0x37, 0x82, 0x13, 0xC7, 0xB9, 0xD9, 0xDE } }, "EAX5 FXSlot1" },
        { { 0x3C0F5252, 0x9834, 0x46F0, { 0xA1, 0xD8, 0x5B, 0x95, 0xC4, 0xA0, 0x0A, 0x30 } }, "EAX5 FXSlot2" },
        { { 0xE2EB0EAA, 0xE806, 0x45E7, { 0x9F, 0x86, 0x06, 0xC1, 0x57, 0x1A, 0x6F, 0xA3 } }, "EAX5 FXSlot3" },
        { { 0x5EDF82F0, 0x24A7, 0x4F38, { 0x8E, 0x64, 0x2F, 0x09, 0xCA, 0x05, 0xDE, 0xE1 } }, "EAX5 Source" },
        { {}, "GUID_NULL" },
    };
    for (auto& e : k) if (IsEqualGUID(g, e.g)) return e.name;
    sprintf_s(buf, n, "{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", g.Data1, g.Data2, g.Data3,
              g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return buf;
}
static bool IsEax(REFGUID g) {
    char b[64];
    return !strncmp(GuidName(g, b, sizeof b), "EAX", 3);
}

// ---- FakeEAX: a stateful EAX 4 context (answers like a driver would; nothing is rendered)
#include "eax4.h"
static const GUID kEax4Context = { 0x1D4870AD, 0x0DEF, 0x43C0, { 0xA4, 0x0C, 0x52, 0x36, 0x32, 0x29, 0x63, 0x42 } };
static const GUID kEax4Slot[4] = {
    { 0xC4D79F1E, 0xF1AC, 0x436B, { 0xA8, 0x1D, 0xA7, 0x38, 0xE7, 0x04, 0x54, 0x69 } },
    { 0x08C00E96, 0x74BE, 0x4491, { 0x93, 0xAA, 0xE8, 0xAD, 0x35, 0xA4, 0x91, 0x17 } },
    { 0x1D433B88, 0xF0F6, 0x4637, { 0x91, 0x9F, 0x60, 0xE7, 0xE0, 0x6B, 0x5E, 0xDD } },
    { 0xEFFF08EA, 0xC7D8, 0x44AB, { 0x93, 0xAD, 0x6D, 0xBD, 0x5F, 0x91, 0x00, 0x64 } },
};
struct FakeSlot { GUID effect; BYTE params[128]; long volume, lock; unsigned long flags; };
static struct {
    bool init;
    GUID primarySlot;
    float distanceFactor, airAbsorptionHF, hfReference;
    FakeSlot slot[4];
} g_eax;

static void EaxInit() {
    if (g_eax.init) return;
    g_eax.init = true;
    g_eax.primarySlot = kEax4Slot[0];
    g_eax.distanceFactor = 1.0f; g_eax.airAbsorptionHF = -5.0f; g_eax.hfReference = 5000.0f;
    for (int i = 0; i < 4; i++) { g_eax.slot[i].flags = 1; }  // EAXFXSLOTFLAGS_ENVIRONMENT
    g_eax.slot[0].effect = EAX_REVERB_EFFECT;  // EAX 4 defaults: slot 0 reverb, slot 1 chorus
    memcpy(g_eax.slot[0].params, &kEaxPresets[0], sizeof(EAXREVERBPROPERTIES));
    g_eax.slot[1].effect = EAX_CHORUS_EFFECT;
    // Slots 0 and 1 start locked (reverb / chorus, as on Creative's EAX 4 drivers): the game checks
    // the lock before loading its distortion, i.e. it looks for a free slot. Unlocked, it took slot 0
    // and then kept sending reverb parameters to it.
    g_eax.slot[0].lock = g_eax.slot[1].lock = 1;
}

static const char* EffectName(REFGUID g) {
    if (IsEqualGUID(g, EAX_REVERB_EFFECT)) return "reverb";
    if (IsEqualGUID(g, EAX_CHORUS_EFFECT)) return "chorus";
    if (IsEqualGUID(g, EAX_DISTORTION_EFFECT)) return "distortion";
    if (IsEqualGUID(g, EAX_ECHO_EFFECT)) return "echo";
    if (IsEqualGUID(g, GUID{})) return "none";
    return "other";
}

static int SlotIndex(REFGUID g) {
    for (int i = 0; i < 4; i++) if (IsEqualGUID(g, kEax4Slot[i])) return i;
    return -1;
}

static bool g_eaxRefused;  // the last Set was refused (locked slot)
// Engine=1: reverb parameters set on the primary FX slot go to the XAudio2 reverb (emu.inl).
// EAXREVERB_ENVIRONMENT is left out: FSW only uses it to read the preset table at start-up.
static void (*g_onReverb)(const EAXREVERBPROPERTIES*);
// Set: keeps the state and logs the meaningful changes. Returns false if not an EAX 4 call.
static bool FakeEaxSet(REFGUID g, ULONG pid, const void* data, ULONG len) {
    EaxInit();
    ULONG id = pid & ~EAX_DEFERRED;
    int s = SlotIndex(g);
    if (IsEqualGUID(g, kEax4Context)) {
        if (id == EAXCONTEXT_PRIMARYFXSLOTID && len >= 16) {
            memcpy(&g_eax.primarySlot, data, 16);
            Log("EAX context: primary FX slot %d", SlotIndex(g_eax.primarySlot));
        } else if (id == EAXCONTEXT_DISTANCEFACTOR && len >= 4) { memcpy(&g_eax.distanceFactor, data, 4); Log("EAX context: distance factor %g", g_eax.distanceFactor); }
        return true;
    }
    if (s < 0) return false;
    FakeSlot& sl = g_eax.slot[s];
    switch (id) {
    case EAXFXSLOT_LOADEFFECT:
        if (sl.lock) { Log("EAX slot %d: load effect refused (slot locked)", s); g_eaxRefused = true; return true; }
        if (len >= 16) {
            memcpy(&sl.effect, data, 16);
            memset(sl.params, 0, sizeof sl.params);
            if (IsEqualGUID(sl.effect, EAX_REVERB_EFFECT)) memcpy(sl.params, &kEaxPresets[0], sizeof(EAXREVERBPROPERTIES));
            Log("EAX slot %d: load effect %s", s, EffectName(sl.effect));
        }
        return true;
    case EAXFXSLOT_VOLUME: if (len >= 4) { memcpy(&sl.volume, data, 4); Log("EAX slot %d: volume %ld mB", s, sl.volume); } return true;
    case EAXFXSLOT_LOCK: if (len >= 4) memcpy(&sl.lock, data, 4); return true;
    case EAXFXSLOT_FLAGS: if (len >= 4) memcpy(&sl.flags, data, 4); return true;
    case EAXFXSLOT_ALLPARAMETERS: return true;
    }
    if (id >= 0x10000) return true;
    // parameters of the loaded effect
    if (IsEqualGUID(sl.effect, EAX_REVERB_EFFECT)) {
        EAXREVERBPROPERTIES* p = (EAXREVERBPROPERTIES*)sl.params;
        if (id == EAXREVERB_ENVIRONMENT && len >= 4) {
            unsigned long e = *(const unsigned long*)data;
            if (e < 26) *p = kEaxPresets[e];
            static int n;
            if (n++ < 2000) Log("EAX slot %d: reverb environment %lu", s, e);
        } else if (id == EAXREVERB_ALLPARAMETERS && len >= sizeof(EAXREVERBPROPERTIES)) {
            memcpy(p, data, sizeof *p);
            if (g_onReverb && s == SlotIndex(g_eax.primarySlot)) g_onReverb(p);
            static int n;
            if (n++ < 2000) Log("EAX slot %d: reverb all parameters: env %lu size %.1f room %ld roomHF %ld decay %.2fs (HF %.2f) refl %ld @%.3f reverb %ld @%.3f flags 0x%lx",
                s, p->ulEnvironment, p->flEnvironmentSize, p->lRoom, p->lRoomHF, p->flDecayTime, p->flDecayHFRatio, p->lReflections, p->flReflectionsDelay, p->lReverb, p->flReverbDelay, p->ulFlags);
        } else if (id != EAXREVERB_NONE && id <= 25 && len >= 4) {
            static const BYTE off[26] = { 0, 0, 0, 4, 8, 12, 16, 20, 24, 28, 32, 36, 40, 44, 56, 60, 64, 76, 80, 84, 88, 92, 96, 100, 104, 108 };
            memcpy(sl.params + off[id], data, id == 13 || id == 16 ? 12 : 4);
            if (g_onReverb && s == SlotIndex(g_eax.primarySlot)) g_onReverb(p);
            static int n;
            if (n++ < 2000) Log("EAX slot %d: reverb property %lu = %g / %ld", s, id, *(const float*)data, *(const long*)data);
        }
    } else if (id == 1 && len <= sizeof sl.params) {
        memcpy(sl.params, data, len);
    }
    return true;
}

static void FakeEaxGet(REFGUID g, ULONG pid, void* data, ULONG len) {
    EaxInit();
    memset(data, 0, len);
    ULONG id = pid & ~EAX_DEFERRED;
    int s = SlotIndex(g);
    if (IsEqualGUID(g, kEax4Context)) {
        if (id == EAXCONTEXT_PRIMARYFXSLOTID && len >= 16) memcpy(data, &g_eax.primarySlot, 16);
        else if (id == EAXCONTEXT_DISTANCEFACTOR && len >= 4) memcpy(data, &g_eax.distanceFactor, 4);
        else if (id == EAXCONTEXT_AIRABSORPTIONHF && len >= 4) memcpy(data, &g_eax.airAbsorptionHF, 4);
        else if (id == EAXCONTEXT_HFREFERENCE && len >= 4) memcpy(data, &g_eax.hfReference, 4);
        else if (id == EAXCONTEXT_ALLPARAMETERS && len >= 28) {
            memcpy(data, &g_eax.primarySlot, 16);
            memcpy((BYTE*)data + 16, &g_eax.distanceFactor, 4);
            memcpy((BYTE*)data + 20, &g_eax.airAbsorptionHF, 4);
            memcpy((BYTE*)data + 24, &g_eax.hfReference, 4);
        }
        return;  // LASTERROR = 0 (EAX_OK)
    }
    if (s < 0) return;
    FakeSlot& sl = g_eax.slot[s];
    switch (id) {
    case EAXFXSLOT_LOADEFFECT: if (len >= 16) memcpy(data, &sl.effect, 16); return;
    case EAXFXSLOT_VOLUME: if (len >= 4) memcpy(data, &sl.volume, 4); return;
    case EAXFXSLOT_LOCK: if (len >= 4) memcpy(data, &sl.lock, 4); return;
    case EAXFXSLOT_FLAGS: if (len >= 4) memcpy(data, &sl.flags, 4); return;
    case EAXFXSLOT_ALLPARAMETERS:
        if (len >= 28) { memcpy(data, &sl.effect, 16); memcpy((BYTE*)data + 16, &sl.volume, 4); memcpy((BYTE*)data + 20, &sl.lock, 4); memcpy((BYTE*)data + 24, &sl.flags, 4); }
        return;
    }
    if (id >= 0x10000) return;
    if (id == 1) memcpy(data, sl.params, len < sizeof sl.params ? len : sizeof sl.params);
    else if (IsEqualGUID(sl.effect, EAX_REVERB_EFFECT) && id >= 2 && id <= 25) {
        static const BYTE off[26] = { 0, 0, 0, 4, 8, 12, 16, 20, 24, 28, 32, 36, 40, 44, 56, 60, 64, 76, 80, 84, 88, 92, 96, 100, 104, 108 };
        memcpy(data, sl.params + off[id], len < 12 ? len : 12);
    }
}

static void FmtFlags(DWORD f, char* out, size_t n) {
    static const struct { DWORD f; const char* s; } k[] = {
        { DSBCAPS_PRIMARYBUFFER, "PRIMARY" }, { DSBCAPS_STATIC, "STATIC" }, { DSBCAPS_LOCHARDWARE, "LOCHARDWARE" },
        { DSBCAPS_LOCSOFTWARE, "LOCSOFTWARE" }, { DSBCAPS_CTRL3D, "CTRL3D" }, { DSBCAPS_CTRLFREQUENCY, "CTRLFREQUENCY" },
        { DSBCAPS_CTRLPAN, "CTRLPAN" }, { DSBCAPS_CTRLVOLUME, "CTRLVOLUME" }, { DSBCAPS_CTRLPOSITIONNOTIFY, "CTRLPOSITIONNOTIFY" },
        { DSBCAPS_CTRLFX, "CTRLFX" }, { DSBCAPS_STICKYFOCUS, "STICKYFOCUS" }, { DSBCAPS_GLOBALFOCUS, "GLOBALFOCUS" },
        { DSBCAPS_GETCURRENTPOSITION2, "GETCURRENTPOSITION2" }, { DSBCAPS_MUTE3DATMAXDISTANCE, "MUTE3DATMAXDISTANCE" },
        { DSBCAPS_LOCDEFER, "LOCDEFER" },
    };
    out[0] = 0;
    for (auto& e : k) if (f & e.f) { if (out[0]) strcat_s(out, n, "|"); strcat_s(out, n, e.s); }
    if (!out[0]) strcpy_s(out, n, "0");
}

static void FmtWave(const WAVEFORMATEX* w, char* out, size_t n) {
    if (!w) { strcpy_s(out, n, "no format"); return; }
    sprintf_s(out, n, "tag 0x%x %u ch %lu Hz %u bit align %u", w->wFormatTag, w->nChannels, w->nSamplesPerSec, w->wBitsPerSample, w->nBlockAlign);
}

static void HexFloats(const void* p, ULONG len, char* out, size_t n) {
    out[0] = 0;
    const DWORD* d = (const DWORD*)p;
    for (ULONG i = 0; p && i < len / 4 && i < 24; i++) {
        char s[40];
        float f;
        memcpy(&f, &d[i], 4);
        if (fabsf(f) > 1e-6f && fabsf(f) < 1e7f) sprintf_s(s, " %g", f); else sprintf_s(s, " %ld", (long)d[i]);
        strcat_s(out, n, s);
    }
}

// ---- wrappers
struct PBuf;
static std::set<PBuf*> g_bufs;
static volatile LONG g_bufNo;

static const GUID kMagic = { 0x46535746, 0x4958, 0x4453, { 'F', 'S', 'W', 'F', 'I', 'X', 'D', 'S' } };

// Interfaces of a buffer answer QueryInterface through the buffer's wrapper, so the game never
// gets an unwrapped interface (the real refcount is shared, so the owner outlives them).
static HRESULT OwnerQI(PBuf* owner, REFIID iid, void** o);

struct P3D : IDirectSound3DBuffer {
    IDirectSound3DBuffer* r; int id; PBuf* owner;
    P3D(IDirectSound3DBuffer* real, int i, PBuf* ow) : r(real), id(i), owner(ow) {}
    STDMETHOD(QueryInterface)(REFIID iid, void** o) { return OwnerQI(owner, iid, o); }
    STDMETHOD_(ULONG, AddRef)() { return r->AddRef(); }
    STDMETHOD_(ULONG, Release)() { ULONG n = r->Release(); if (!n) delete this; return n; }
    STDMETHOD(GetAllParameters)(LPDS3DBUFFER p) { Count(C_3dGet); return r->GetAllParameters(p); }
    STDMETHOD(GetConeAngles)(LPDWORD a, LPDWORD b) { Count(C_3dGet); return r->GetConeAngles(a, b); }
    STDMETHOD(GetConeOrientation)(D3DVECTOR* v) { Count(C_3dGet); return r->GetConeOrientation(v); }
    STDMETHOD(GetConeOutsideVolume)(LPLONG v) { Count(C_3dGet); return r->GetConeOutsideVolume(v); }
    STDMETHOD(GetMaxDistance)(D3DVALUE* v) { Count(C_3dGet); return r->GetMaxDistance(v); }
    STDMETHOD(GetMinDistance)(D3DVALUE* v) { Count(C_3dGet); return r->GetMinDistance(v); }
    STDMETHOD(GetMode)(LPDWORD v) { Count(C_3dGet); return r->GetMode(v); }
    STDMETHOD(GetPosition)(D3DVECTOR* v) { Count(C_3dGet); return r->GetPosition(v); }
    STDMETHOD(GetVelocity)(D3DVECTOR* v) { Count(C_3dGet); return r->GetVelocity(v); }
    STDMETHOD(SetAllParameters)(LPCDS3DBUFFER p, DWORD a) {
        Count(C_3dSetAll);
        if (Detail(C_3dSetAll) && p) Log("buf#%d 3D SetAllParameters pos %.1f %.1f %.1f min %.2f max %.1f mode %lu cone %lu/%lu out %ld apply %lu", id,
            p->vPosition.x, p->vPosition.y, p->vPosition.z, p->flMinDistance, p->flMaxDistance, p->dwMode, p->dwInsideConeAngle, p->dwOutsideConeAngle, p->lConeOutsideVolume, a);
        return r->SetAllParameters(p, a);
    }
    STDMETHOD(SetConeAngles)(DWORD i, DWORD o, DWORD a) { Count(C_3dSetCone); if (Detail(C_3dSetCone)) Log("buf#%d 3D SetConeAngles %lu %lu apply %lu", id, i, o, a); return r->SetConeAngles(i, o, a); }
    STDMETHOD(SetConeOrientation)(D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD a) { Count(C_3dSetCone); return r->SetConeOrientation(x, y, z, a); }
    STDMETHOD(SetConeOutsideVolume)(LONG v, DWORD a) { Count(C_3dSetCone); return r->SetConeOutsideVolume(v, a); }
    STDMETHOD(SetMaxDistance)(D3DVALUE v, DWORD a) { Count(C_3dSetMaxDist); if (Detail(C_3dSetMaxDist)) Log("buf#%d 3D SetMaxDistance %.2f apply %lu", id, v, a); return r->SetMaxDistance(v, a); }
    STDMETHOD(SetMinDistance)(D3DVALUE v, DWORD a) { Count(C_3dSetMinDist); if (Detail(C_3dSetMinDist)) Log("buf#%d 3D SetMinDistance %.2f apply %lu", id, v, a); return r->SetMinDistance(v, a); }
    STDMETHOD(SetMode)(DWORD v, DWORD a) { Count(C_3dSetMode); if (Detail(C_3dSetMode)) Log("buf#%d 3D SetMode %lu apply %lu", id, v, a); return r->SetMode(v, a); }
    STDMETHOD(SetPosition)(D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD a) { Count(C_3dSetPosition); if (Detail(C_3dSetPosition, 30)) Log("buf#%d 3D SetPosition %.2f %.2f %.2f apply %lu", id, x, y, z, a); return r->SetPosition(x, y, z, a); }
    STDMETHOD(SetVelocity)(D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD a) { Count(C_3dSetVelocity); if (Detail(C_3dSetVelocity)) Log("buf#%d 3D SetVelocity %.2f %.2f %.2f apply %lu", id, x, y, z, a); return r->SetVelocity(x, y, z, a); }
};

struct PListener : IDirectSound3DListener {
    IDirectSound3DListener* r; PBuf* owner;
    PListener(IDirectSound3DListener* real, PBuf* ow) : r(real), owner(ow) {}
    STDMETHOD(QueryInterface)(REFIID iid, void** o) { return OwnerQI(owner, iid, o); }
    STDMETHOD_(ULONG, AddRef)() { return r->AddRef(); }
    STDMETHOD_(ULONG, Release)() { ULONG n = r->Release(); if (!n) delete this; return n; }
    STDMETHOD(GetAllParameters)(LPDS3DLISTENER p) { Count(C_LGet); return r->GetAllParameters(p); }
    STDMETHOD(GetDistanceFactor)(D3DVALUE* v) { Count(C_LGet); return r->GetDistanceFactor(v); }
    STDMETHOD(GetDopplerFactor)(D3DVALUE* v) { Count(C_LGet); return r->GetDopplerFactor(v); }
    STDMETHOD(GetOrientation)(D3DVECTOR* a, D3DVECTOR* b) { Count(C_LGet); return r->GetOrientation(a, b); }
    STDMETHOD(GetPosition)(D3DVECTOR* v) { Count(C_LGet); return r->GetPosition(v); }
    STDMETHOD(GetRolloffFactor)(D3DVALUE* v) { Count(C_LGet); return r->GetRolloffFactor(v); }
    STDMETHOD(GetVelocity)(D3DVECTOR* v) { Count(C_LGet); return r->GetVelocity(v); }
    STDMETHOD(SetAllParameters)(LPCDS3DLISTENER p, DWORD a) {
        Count(C_LSetAll);
        if (Detail(C_LSetAll) && p) Log("listener SetAllParameters pos %.1f %.1f %.1f dist %.3f rolloff %.2f doppler %.2f apply %lu", p->vPosition.x, p->vPosition.y, p->vPosition.z, p->flDistanceFactor, p->flRolloffFactor, p->flDopplerFactor, a);
        return r->SetAllParameters(p, a);
    }
    STDMETHOD(SetDistanceFactor)(D3DVALUE v, DWORD a) { Count(C_LSetDistance); if (Detail(C_LSetDistance)) Log("listener SetDistanceFactor %.4f apply %lu", v, a); return r->SetDistanceFactor(v, a); }
    STDMETHOD(SetDopplerFactor)(D3DVALUE v, DWORD a) { Count(C_LSetDoppler); if (Detail(C_LSetDoppler)) Log("listener SetDopplerFactor %.3f apply %lu", v, a); return r->SetDopplerFactor(v, a); }
    STDMETHOD(SetOrientation)(D3DVALUE x, D3DVALUE y, D3DVALUE z, D3DVALUE ux, D3DVALUE uy, D3DVALUE uz, DWORD a) {
        Count(C_LSetOrientation);
        if (Detail(C_LSetOrientation, 20)) Log("listener SetOrientation front %.2f %.2f %.2f top %.2f %.2f %.2f apply %lu", x, y, z, ux, uy, uz, a);
        return r->SetOrientation(x, y, z, ux, uy, uz, a);
    }
    STDMETHOD(SetPosition)(D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD a) { Count(C_LSetPosition); if (Detail(C_LSetPosition, 20)) Log("listener SetPosition %.2f %.2f %.2f apply %lu", x, y, z, a); return r->SetPosition(x, y, z, a); }
    STDMETHOD(SetRolloffFactor)(D3DVALUE v, DWORD a) { Count(C_LSetRolloff); if (Detail(C_LSetRolloff)) Log("listener SetRolloffFactor %.3f apply %lu", v, a); return r->SetRolloffFactor(v, a); }
    STDMETHOD(SetVelocity)(D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD a) { Count(C_LSetVelocity); if (Detail(C_LSetVelocity)) Log("listener SetVelocity %.2f %.2f %.2f apply %lu", x, y, z, a); return r->SetVelocity(x, y, z, a); }
    STDMETHOD(CommitDeferredSettings)() { Count(C_LCommit); return r->CommitDeferredSettings(); }
};

struct PKs : IKsPropertySet {
    IKsPropertySet* r; int id;  // r may be null (FakeEAX on a buffer without a real property set)
    PKs(IKsPropertySet* real, int i) : r(real), id(i), ref(1) {}
    LONG ref;
    STDMETHOD(QueryInterface)(REFIID iid, void** o) {
        if (r) return r->QueryInterface(iid, o);
        if (IsEqualGUID(iid, IID_IUnknown) || IsEqualGUID(iid, IID_IKsPropertySet)) { AddRef(); *o = this; return S_OK; }
        *o = nullptr; return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() { if (r) return r->AddRef(); return InterlockedIncrement(&ref); }
    STDMETHOD_(ULONG, Release)() {
        ULONG n = r ? r->Release() : InterlockedDecrement(&ref);
        if (!n) delete this;
        return n;
    }
    STDMETHOD(Get)(REFGUID g, ULONG pid, LPVOID inst, ULONG instLen, LPVOID data, ULONG len, PULONG ret) {
        Count(C_KsGet);
        HRESULT hr;
        if (g_fakeEax && IsEax(g)) { if (data) FakeEaxGet(g, pid, data, len); if (ret) *ret = len; hr = S_OK; }
        else hr = r ? r->Get(g, pid, inst, instLen, data, len, ret) : E_NOTIMPL;
        char b[64], v[400];
        HexFloats(data, SUCCEEDED(hr) ? len : 0, v, sizeof v);
        if (Detail(C_KsGet, 300)) Log("buf#%d Ks Get %s id %lu len %lu -> 0x%08lx:%s", id, GuidName(g, b, sizeof b), pid, len, (unsigned long)hr, v);
        return hr;
    }
    STDMETHOD(Set)(REFGUID g, ULONG pid, LPVOID inst, ULONG instLen, LPVOID data, ULONG len) {
        Count(C_KsSet);
        HRESULT hr;
        if (g_fakeEax && IsEax(g)) { g_eaxRefused = false; if (data || !len) FakeEaxSet(g, pid, data, len); hr = g_eaxRefused ? E_FAIL : S_OK; }
        else hr = r ? r->Set(g, pid, inst, instLen, data, len) : E_NOTIMPL;
        // commits (property 0, no data) are only counted
        if ((pid & ~EAX_DEFERRED) == 0 && !len) return hr;
        if (Detail(C_KsSet, 400) && g_fakeEax && IsEqualGUID(g, GUID{})) {  // see what the game passes there
            char raw[160] = "";
            for (ULONG i = 0; inst && i < instLen && i < 32; i++) { char s[4]; sprintf_s(s, "%02x", ((BYTE*)inst)[i]); strcat_s(raw, s); }
            Log("buf#%d Ks Set GUID_NULL instance data (%lu bytes) %s", id, instLen, raw);
        }
        char b[64], v[400];
        HexFloats(data, len, v, sizeof v);
        if (Detail(C_KsSet, 3000)) Log("buf#%d Ks Set %s id %lu len %lu:%s -> 0x%08lx", id, GuidName(g, b, sizeof b), pid, len, v, (unsigned long)hr);
        return hr;
    }
    STDMETHOD(QuerySupport)(REFGUID g, ULONG pid, PULONG support) {
        Count(C_KsQuery);
        HRESULT hr;
        if (g_fakeEax && IsEax(g)) { if (support) *support = KSPROPERTY_SUPPORT_GET | KSPROPERTY_SUPPORT_SET; hr = S_OK; }
        else hr = r ? r->QuerySupport(g, pid, support) : E_NOTIMPL;
        char b[64];
        if (Detail(C_KsQuery, 100)) Log("buf#%d Ks QuerySupport %s id %lu -> 0x%08lx support %lu", id, GuidName(g, b, sizeof b), pid, (unsigned long)hr, SUCCEEDED(hr) && support ? *support : 0);
        return hr;
    }
};

struct PNotify : IDirectSoundNotify {
    IDirectSoundNotify* r; int id;
    PNotify(IDirectSoundNotify* real, int i) : r(real), id(i) {}
    STDMETHOD(QueryInterface)(REFIID iid, void** o) { return r->QueryInterface(iid, o); }
    STDMETHOD_(ULONG, AddRef)() { return r->AddRef(); }
    STDMETHOD_(ULONG, Release)() { ULONG n = r->Release(); if (!n) delete this; return n; }
    STDMETHOD(SetNotificationPositions)(DWORD n, LPCDSBPOSITIONNOTIFY p) {
        Count(C_Notify);
        if (Detail(C_Notify, 30)) Log("buf#%d SetNotificationPositions %lu (first offset %ld)", id, n, n && p ? (long)p[0].dwOffset : -1);
        return r->SetNotificationPositions(n, p);
    }
};

struct PBuf : IDirectSoundBuffer8 {
    GUID magic = kMagic;
    IDirectSoundBuffer8* r;
    int id;
    DWORD flags, bytes;
    WAVEFORMATEX fmt = {};
    bool primary;
    PBuf(IDirectSoundBuffer8* real, DWORD f, DWORD b, const WAVEFORMATEX* w) : r(real), flags(f), bytes(b), primary((f & DSBCAPS_PRIMARYBUFFER) != 0) {
        id = InterlockedIncrement(&g_bufNo);
        if (w) fmt = *w;
        EnterCriticalSection(&g_cs); g_bufs.insert(this); LeaveCriticalSection(&g_cs);
    }
    ~PBuf() { EnterCriticalSection(&g_cs); g_bufs.erase(this); LeaveCriticalSection(&g_cs); }
    STDMETHOD(QueryInterface)(REFIID iid, void** o) {
        char b[64];
        if (IsEqualGUID(iid, kMagic)) { *o = this; return S_OK; }
        if (IsEqualGUID(iid, IID_IUnknown) || IsEqualGUID(iid, IID_IDirectSoundBuffer) || IsEqualGUID(iid, IID_IDirectSoundBuffer8)) {
            if (IsEqualGUID(iid, IID_IDirectSoundBuffer8)) {
                void* t = nullptr;
                HRESULT hr = r->QueryInterface(iid, &t);
                if (FAILED(hr)) { *o = nullptr; return hr; }
                ((IUnknown*)t)->Release();
            }
            AddRef(); *o = this; return S_OK;
        }
        void* inner = nullptr;
        HRESULT hr = r->QueryInterface(iid, &inner);
        bool fake = false;
        if (FAILED(hr) && g_fakeEax && IsEqualGUID(iid, IID_IKsPropertySet)) { hr = S_OK; fake = true; }
        if (Detail(C_Count, 300)) Log("buf#%d QueryInterface %s -> 0x%08lx%s", id, GuidName(iid, b, sizeof b), (unsigned long)hr, fake ? " (FakeEAX)" : "");
        if (FAILED(hr)) { *o = nullptr; return hr; }
        if (IsEqualGUID(iid, IID_IDirectSound3DBuffer)) *o = static_cast<IDirectSound3DBuffer*>(new P3D((IDirectSound3DBuffer*)inner, id, this));
        else if (IsEqualGUID(iid, IID_IDirectSound3DListener)) *o = static_cast<IDirectSound3DListener*>(new PListener((IDirectSound3DListener*)inner, this));
        else if (IsEqualGUID(iid, IID_IKsPropertySet)) *o = static_cast<IKsPropertySet*>(new PKs((IKsPropertySet*)inner, id));
        else if (IsEqualGUID(iid, IID_IDirectSoundNotify)) *o = static_cast<IDirectSoundNotify*>(new PNotify((IDirectSoundNotify*)inner, id));
        else *o = inner;
        return hr;
    }
    STDMETHOD_(ULONG, AddRef)() { return r->AddRef(); }
    STDMETHOD_(ULONG, Release)() {
        ULONG n = r->Release();
        if (!n) { Count(C_Release); delete this; }
        return n;
    }
    STDMETHOD(GetCaps)(LPDSBCAPS c) { return r->GetCaps(c); }
    STDMETHOD(GetCurrentPosition)(LPDWORD p, LPDWORD w) { Count(C_GetPos); return r->GetCurrentPosition(p, w); }
    STDMETHOD(GetFormat)(LPWAVEFORMATEX f, DWORD n, LPDWORD w) { return r->GetFormat(f, n, w); }
    STDMETHOD(GetVolume)(LPLONG v) { return r->GetVolume(v); }
    STDMETHOD(GetPan)(LPLONG v) { return r->GetPan(v); }
    STDMETHOD(GetFrequency)(LPDWORD v) { return r->GetFrequency(v); }
    STDMETHOD(GetStatus)(LPDWORD v) { Count(C_GetStatus); return r->GetStatus(v); }
    STDMETHOD(Initialize)(LPDIRECTSOUND d, LPCDSBUFFERDESC b) { return r->Initialize(d, b); }
    STDMETHOD(Lock)(DWORD off, DWORD n, LPVOID* p1, LPDWORD n1, LPVOID* p2, LPDWORD n2, DWORD f) {
        Count(C_Lock);
        HRESULT hr = r->Lock(off, n, p1, n1, p2, n2, f);
        if (Detail(C_Lock, 40)) Log("buf#%d Lock off %lu bytes %lu flags 0x%lx -> 0x%08lx", id, off, n, f, (unsigned long)hr);
        return hr;
    }
    STDMETHOD(Play)(DWORD res, DWORD prio, DWORD f) {
        Count((f & DSBPLAY_LOOPING) ? C_PlayLoop : C_Play);
        if (Detail(C_Play, 60)) Log("buf#%d Play prio %lu flags 0x%lx", id, prio, f);
        return r->Play(res, prio, f);
    }
    STDMETHOD(SetCurrentPosition)(DWORD p) { Count(C_SetPos); return r->SetCurrentPosition(p); }
    STDMETHOD(SetFormat)(LPCWAVEFORMATEX f) {
        Count(C_SetFormat);
        char w[96]; FmtWave(f, w, sizeof w);
        HRESULT hr = r->SetFormat(f);
        Log("buf#%d SetFormat %s -> 0x%08lx", id, w, (unsigned long)hr);
        return hr;
    }
    STDMETHOD(SetVolume)(LONG v) { Count(C_SetVolume); if (Detail(C_SetVolume, 30)) Log("buf#%d SetVolume %ld", id, v); return r->SetVolume(v); }
    STDMETHOD(SetPan)(LONG v) { Count(C_SetPan); if (Detail(C_SetPan, 20)) Log("buf#%d SetPan %ld", id, v); return r->SetPan(v); }
    STDMETHOD(SetFrequency)(DWORD v) { Count(C_SetFrequency); if (Detail(C_SetFrequency, 20)) Log("buf#%d SetFrequency %lu", id, v); return r->SetFrequency(v); }
    STDMETHOD(Stop)() { Count(C_Stop); return r->Stop(); }
    STDMETHOD(Unlock)(LPVOID p1, DWORD n1, LPVOID p2, DWORD n2) { Count(C_Unlock); return r->Unlock(p1, n1, p2, n2); }
    STDMETHOD(Restore)() { Count(C_Restore); Log("buf#%d Restore", id); return r->Restore(); }
    STDMETHOD(SetFX)(DWORD n, LPDSEFFECTDESC d, LPDWORD res) {
        Count(C_SetFX);
        char b[64];
        Log("buf#%d SetFX %lu effect(s)%s%s", id, n, n && d ? " first " : "", n && d ? GuidName(d[0].guidDSFXClass, b, sizeof b) : "");
        return r->SetFX(n, d, res);
    }
    STDMETHOD(AcquireResources)(DWORD f, DWORD n, LPDWORD res) { return r->AcquireResources(f, n, res); }
    STDMETHOD(GetObjectInPath)(REFGUID g, DWORD i, REFGUID iid, LPVOID* o) { return r->GetObjectInPath(g, i, iid, o); }
};

static HRESULT OwnerQI(PBuf* owner, REFIID iid, void** o) { return owner->QueryInterface(iid, o); }

static PBuf* AsPBuf(IUnknown* p) {
    void* o = nullptr;
    if (p && SUCCEEDED(p->QueryInterface(kMagic, &o))) return (PBuf*)o;
    return nullptr;
}

static HRESULT WrapBuffer(IDirectSoundBuffer* raw, DWORD flags, DWORD bytes, const WAVEFORMATEX* w, IDirectSoundBuffer** out) {
    IDirectSoundBuffer8* b8 = nullptr;
    // Wrap the IDirectSoundBuffer8 view when there is one (secondary buffers), else the plain one.
    if (FAILED(raw->QueryInterface(IID_IDirectSoundBuffer8, (void**)&b8)) || !b8) { b8 = (IDirectSoundBuffer8*)raw; raw->AddRef(); }
    raw->Release();
    *out = new PBuf(b8, flags, bytes, w);
    return S_OK;
}

struct PDS : IDirectSound8 {
    IDirectSound8* r; bool ds8; int no;
    PDS(IDirectSound8* real, bool is8, int n) : r(real), ds8(is8), no(n) {}
    STDMETHOD(QueryInterface)(REFIID iid, void** o) {
        char b[64];
        HRESULT hr = r->QueryInterface(iid, o);
        Log("DirectSound#%d QueryInterface %s -> 0x%08lx", no, GuidName(iid, b, sizeof b), (unsigned long)hr);
        if (SUCCEEDED(hr) && (IsEqualGUID(iid, IID_IDirectSound) || IsEqualGUID(iid, IID_IDirectSound8) || IsEqualGUID(iid, IID_IUnknown))) {
            ((IUnknown*)*o)->Release();
            AddRef(); *o = this;
        }
        return hr;
    }
    STDMETHOD_(ULONG, AddRef)() { return r->AddRef(); }
    STDMETHOD_(ULONG, Release)() {
        ULONG n = r->Release();
        if (!n) { Log("DirectSound#%d released", no); delete this; }
        return n;
    }
    STDMETHOD(CreateSoundBuffer)(LPCDSBUFFERDESC d, LPDIRECTSOUNDBUFFER* out, LPUNKNOWN u) {
        Count(C_CreateBuffer);
        IDirectSoundBuffer* raw = nullptr;
        HRESULT hr = r->CreateSoundBuffer(d, &raw, u);
        // FakeEAX: the game probes EAX with a small LOCHARDWARE|CTRL3D buffer; Windows has no
        // hardware buffers (E_NOTIMPL), so make it a software one.
        if (FAILED(hr) && g_fakeEax && d && (d->dwFlags & DSBCAPS_LOCHARDWARE)) {
            DSBUFFERDESC sw = *d;
            sw.dwFlags = (sw.dwFlags & ~DSBCAPS_LOCHARDWARE) | DSBCAPS_LOCSOFTWARE;
            HRESULT hr2 = r->CreateSoundBuffer(&sw, &raw, u);
            Log("DirectSound#%d LOCHARDWARE buffer refused (0x%08lx), FakeEAX: created in software -> 0x%08lx", no, (unsigned long)hr, (unsigned long)hr2);
            hr = hr2;
        }
        char f[200], w[96], b[64];
        FmtFlags(d ? d->dwFlags : 0, f, sizeof f);
        FmtWave(d ? d->lpwfxFormat : nullptr, w, sizeof w);
        if (SUCCEEDED(hr) && raw) WrapBuffer(raw, d->dwFlags, d->dwBufferBytes, d->lpwfxFormat, out);
        else if (out) *out = nullptr;
        if (Detail(C_CreateBuffer, 400))
            Log("DirectSound#%d CreateSoundBuffer flags %s bytes %lu %s alg %s -> 0x%08lx buf#%d", no, f, d ? d->dwBufferBytes : 0, w,
                d && d->dwSize >= sizeof(DSBUFFERDESC) ? GuidName(d->guid3DAlgorithm, b, sizeof b) : "-", (unsigned long)hr,
                SUCCEEDED(hr) && out && *out ? ((PBuf*)*out)->id : 0);
        return hr;
    }
    STDMETHOD(GetCaps)(LPDSCAPS c) {
        HRESULT hr = r->GetCaps(c);
        if (SUCCEEDED(hr) && c && g_fakeEax) {  // FakeEAX: report hardware 3D voices, as an EAX card did
            c->dwMaxHwMixingAllBuffers = c->dwMaxHwMixingStaticBuffers = c->dwMaxHwMixingStreamingBuffers = 64;
            c->dwFreeHwMixingAllBuffers = c->dwFreeHwMixingStaticBuffers = c->dwFreeHwMixingStreamingBuffers = 64;
            c->dwMaxHw3DAllBuffers = c->dwMaxHw3DStaticBuffers = c->dwMaxHw3DStreamingBuffers = 64;
            c->dwFreeHw3DAllBuffers = c->dwFreeHw3DStaticBuffers = c->dwFreeHw3DStreamingBuffers = 64;
        }
        static int capsLogged;
        if (SUCCEEDED(hr) && c && capsLogged++ < 3) Log("DirectSound#%d GetCaps flags 0x%lx hw buffers %lu (3D %lu) free 3D %lu", no, c->dwFlags, c->dwMaxHwMixingAllBuffers, c->dwMaxHw3DAllBuffers, c->dwFreeHw3DAllBuffers);
        return hr;
    }
    STDMETHOD(DuplicateSoundBuffer)(LPDIRECTSOUNDBUFFER src, LPDIRECTSOUNDBUFFER* out) {
        Count(C_Duplicate);
        PBuf* p = AsPBuf(src);
        IDirectSoundBuffer* raw = nullptr;
        HRESULT hr = r->DuplicateSoundBuffer(p ? (IDirectSoundBuffer*)p->r : src, &raw);
        if (SUCCEEDED(hr) && raw) WrapBuffer(raw, p ? p->flags : 0, p ? p->bytes : 0, p ? &p->fmt : nullptr, out);
        else if (out) *out = nullptr;
        if (Detail(C_Duplicate, 60)) Log("DirectSound#%d DuplicateSoundBuffer buf#%d -> 0x%08lx buf#%d", no, p ? p->id : 0, (unsigned long)hr, SUCCEEDED(hr) && out && *out ? ((PBuf*)*out)->id : 0);
        return hr;
    }
    STDMETHOD(SetCooperativeLevel)(HWND w, DWORD l) { HRESULT hr = r->SetCooperativeLevel(w, l); Log("DirectSound#%d SetCooperativeLevel %p %lu -> 0x%08lx", no, (void*)w, l, (unsigned long)hr); return hr; }
    STDMETHOD(Compact)() { return r->Compact(); }
    STDMETHOD(GetSpeakerConfig)(LPDWORD c) { HRESULT hr = r->GetSpeakerConfig(c); Log("DirectSound#%d GetSpeakerConfig 0x%lx", no, c ? *c : 0); return hr; }
    STDMETHOD(SetSpeakerConfig)(DWORD c) { Log("DirectSound#%d SetSpeakerConfig 0x%lx", no, c); return r->SetSpeakerConfig(c); }
    STDMETHOD(Initialize)(LPCGUID g) { return r->Initialize(g); }
    STDMETHOD(VerifyCertification)(LPDWORD c) { return ds8 ? r->VerifyCertification(c) : E_NOTIMPL; }
};

#include "emu.inl"

// ---- 5 s summary (own thread; the DLL is pinned)
static DWORD WINAPI StatsThread(LPVOID) {
    for (;;) {
        Sleep(5000);
        EmuStats();
        char line[2048] = "";
        for (int i = 0; i < C_Count; i++) {
            LONG n = InterlockedExchange(&g_cnt[i], 0);
            if (n) { char s[64]; sprintf_s(s, " %s %ld,", kCntName[i], n); strcat_s(line, s); }
        }
        int alive = 0, b3d = 0, playing = 0, looping = 0, playing3d = 0;
        EnterCriticalSection(&g_cs);
        for (PBuf* b : g_bufs) {
            if (b->primary) continue;
            alive++;
            if (b->flags & DSBCAPS_CTRL3D) b3d++;
            DWORD st = 0;
            if (SUCCEEDED(b->r->GetStatus(&st)) && (st & DSBSTATUS_PLAYING)) {
                playing++;
                if (st & DSBSTATUS_LOOPING) looping++;
                if (b->flags & DSBCAPS_CTRL3D) playing3d++;
            }
        }
        LeaveCriticalSection(&g_cs);
        if (line[0] || alive)
            Log("5s: buffers %d (3D %d), playing %d (3D %d, looping %d) |%s", alive, b3d, playing, playing3d, looping, line);
    }
}

// ---- real DirectSound
static const CLSID CLSID_DirectSound_ = { 0x47D4D946, 0x62E8, 0x11CF, { 0x93, 0xBC, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } };
static const CLSID CLSID_DirectSound8_ = { 0x3901CC3F, 0x84B5, 0x4FA4, { 0xBA, 0x35, 0xAA, 0x81, 0x72, 0xB8, 0xA0, 0x9B } };
typedef HRESULT(WINAPI* PFN_GetClassObject)(REFCLSID, REFIID, LPVOID*);
extern "C" HRESULT WINAPI Proxy_DirectSoundCreate(LPCGUID g, LPDIRECTSOUND* out, LPUNKNOWN u);
extern "C" HRESULT WINAPI Proxy_DirectSoundCreate8(LPCGUID g, LPDIRECTSOUND8* out, LPUNKNOWN u);

static void Redirect(const char* name, void* to) {
    BYTE* t = (BYTE*)GetProcAddress(g_real, name);
    DWORD old;
    if (t && VirtualProtect(t, 5, PAGE_EXECUTE_READWRITE, &old)) {
        t[0] = 0xE9;
        *(DWORD*)(t + 1) = (DWORD)((BYTE*)to - (t + 5));
        VirtualProtect(t, 5, old, &old);
        FlushInstructionCache(GetCurrentProcess(), t, 5);
    }
}

// Like dinput8: FSW.DLL is unloaded and loaded again between menu and mission, and a reloaded
// FSW.DLL may bind to the system dsound.dll already in memory. So this DLL is pinned, never calls
// the system DirectSoundCreate/8 (objects come from the class factory) and redirects them here.
static void LoadReal() {
    if (g_real) return;
    char path[MAX_PATH];
    GetSystemDirectoryA(path, MAX_PATH);
    strcat_s(path, "\\dsound.dll");
    g_real = LoadLibraryA(path);
    Log("real dsound: %s -> %p", path, (void*)g_real);
    if (!g_real) return;
    Redirect("DirectSoundCreate", (void*)&Proxy_DirectSoundCreate);
    Redirect("DirectSoundCreate8", (void*)&Proxy_DirectSoundCreate8);
    CloseHandle(CreateThread(nullptr, 0, StatsThread, nullptr, 0, nullptr));
}

static FARPROC Real(const char* name) { LoadReal(); return g_real ? GetProcAddress(g_real, name) : nullptr; }

static const char* Caller(void* ret, char* buf) {
    HMODULE m = nullptr;
    strcpy_s(buf, MAX_PATH, "?");
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)ret, &m);
    if (m) GetModuleFileNameA(m, buf, MAX_PATH);
    const char* s = strrchr(buf, '\\');
    return s ? s + 1 : buf;
}

static HRESULT CreateDS(LPCGUID g, bool ds8, void** out, void* ret) {
    static int no;
    LoadReal();
    if (!out) return E_INVALIDARG;
    *out = nullptr;
    char mod[MAX_PATH], b[64];
    if (ds8 && g_engine == 1) {  // the game's sound (DirectSound 7 is only its voice chat)
        int n = ++no;
        HRESULT hr = CreateEmuDS(out, n);
        Log("DirectSoundCreate8 #%d device %s (caller %s) -> XAudio2 0x%08lx", n, g ? GuidName(*g, b, sizeof b) : "default",
            Caller(ret, mod), (unsigned long)hr);
        if (SUCCEEDED(hr)) return hr;
        Log("XAudio2 not available, using DirectSound");
    }
    auto gco = (PFN_GetClassObject)GetProcAddress(g_real, "DllGetClassObject");
    if (!gco) return E_FAIL;
    IClassFactory* cf = nullptr;
    HRESULT hr = gco(ds8 ? CLSID_DirectSound8_ : CLSID_DirectSound_, IID_IClassFactory, (void**)&cf);
    IDirectSound8* ds = nullptr;
    if (SUCCEEDED(hr)) {
        hr = cf->CreateInstance(nullptr, ds8 ? IID_IDirectSound8 : IID_IDirectSound, (void**)&ds);
        cf->Release();
    }
    if (SUCCEEDED(hr) && ds) {
        hr = ds->Initialize(g);
        if (FAILED(hr)) { ds->Release(); ds = nullptr; }
    }
    Log("DirectSoundCreate%s #%d device %s (caller %s) -> 0x%08lx", ds8 ? "8" : "", ++no, g ? GuidName(*g, b, sizeof b) : "default",
        Caller(ret, mod), (unsigned long)hr);
    if (SUCCEEDED(hr) && ds) *out = static_cast<IDirectSound8*>(new PDS(ds, ds8, no));
    return hr;
}

extern "C" HRESULT WINAPI Proxy_DirectSoundCreate(LPCGUID g, LPDIRECTSOUND* out, LPUNKNOWN) { return CreateDS(g, false, (void**)out, _ReturnAddress()); }
extern "C" HRESULT WINAPI Proxy_DirectSoundCreate8(LPCGUID g, LPDIRECTSOUND8* out, LPUNKNOWN) { return CreateDS(g, true, (void**)out, _ReturnAddress()); }

struct EnumCtx { LPDSENUMCALLBACKA cb; LPVOID ctx; };
static BOOL CALLBACK EnumLogA(LPGUID g, LPCSTR desc, LPCSTR mod, LPVOID c) {
    Log("  device \"%s\" (%s)%s", desc ? desc : "", mod ? mod : "", g ? "" : " [primary]");
    EnumCtx* e = (EnumCtx*)c;
    return e->cb(g, desc, mod, e->ctx);
}
extern "C" HRESULT WINAPI Proxy_DirectSoundEnumerateA(LPDSENUMCALLBACKA cb, LPVOID ctx) {
    Log("DirectSoundEnumerateA");
    auto f = (HRESULT(WINAPI*)(LPDSENUMCALLBACKA, LPVOID))Real("DirectSoundEnumerateA");
    EnumCtx e = { cb, ctx };
    return f ? f(EnumLogA, &e) : E_FAIL;
}
extern "C" HRESULT WINAPI Proxy_DirectSoundEnumerateW(LPDSENUMCALLBACKW cb, LPVOID ctx) {
    auto f = (HRESULT(WINAPI*)(LPDSENUMCALLBACKW, LPVOID))Real("DirectSoundEnumerateW");
    return f ? f(cb, ctx) : E_FAIL;
}
extern "C" HRESULT WINAPI Proxy_DllCanUnloadNow() { return S_FALSE; }
extern "C" HRESULT WINAPI Proxy_DllGetClassObject(REFCLSID c, REFIID i, LPVOID* o) {
    auto f = (PFN_GetClassObject)Real("DllGetClassObject");
    return f ? f(c, i, o) : E_FAIL;
}
extern "C" HRESULT WINAPI Proxy_DirectSoundCaptureCreate(LPCGUID g, LPDIRECTSOUNDCAPTURE* o, LPUNKNOWN u) {
    auto f = (HRESULT(WINAPI*)(LPCGUID, LPDIRECTSOUNDCAPTURE*, LPUNKNOWN))Real("DirectSoundCaptureCreate");
    HRESULT hr = f ? f(g, o, u) : E_FAIL;
    Log("DirectSoundCaptureCreate -> 0x%08lx (passed through)", (unsigned long)hr);
    return hr;
}
extern "C" HRESULT WINAPI Proxy_DirectSoundCaptureCreate8(LPCGUID g, LPDIRECTSOUNDCAPTURE8* o, LPUNKNOWN u) {
    auto f = (HRESULT(WINAPI*)(LPCGUID, LPDIRECTSOUNDCAPTURE8*, LPUNKNOWN))Real("DirectSoundCaptureCreate8");
    HRESULT hr = f ? f(g, o, u) : E_FAIL;
    Log("DirectSoundCaptureCreate8 -> 0x%08lx (passed through)", (unsigned long)hr);
    return hr;
}
extern "C" HRESULT WINAPI Proxy_DirectSoundCaptureEnumerateA(LPDSENUMCALLBACKA cb, LPVOID ctx) {
    Log("DirectSoundCaptureEnumerateA");
    auto f = (HRESULT(WINAPI*)(LPDSENUMCALLBACKA, LPVOID))Real("DirectSoundCaptureEnumerateA");
    EnumCtx e = { cb, ctx };
    return f ? f(EnumLogA, &e) : E_FAIL;
}
extern "C" HRESULT WINAPI Proxy_DirectSoundCaptureEnumerateW(LPDSENUMCALLBACKW cb, LPVOID ctx) {
    auto f = (HRESULT(WINAPI*)(LPDSENUMCALLBACKW, LPVOID))Real("DirectSoundCaptureEnumerateW");
    return f ? f(cb, ctx) : E_FAIL;
}
extern "C" HRESULT WINAPI Proxy_GetDeviceID(LPCGUID src, LPGUID dst) {
    auto f = (HRESULT(WINAPI*)(LPCGUID, LPGUID))Real("GetDeviceID");
    return f ? f(src, dst) : E_FAIL;
}
extern "C" HRESULT WINAPI Proxy_DirectSoundFullDuplexCreate(LPCGUID a, LPCGUID b, LPCDSCBUFFERDESC c, LPCDSBUFFERDESC d, HWND w, DWORD l,
                                                            LPDIRECTSOUNDFULLDUPLEX* fd, LPDIRECTSOUNDCAPTUREBUFFER8* cb, LPDIRECTSOUNDBUFFER8* sb, LPUNKNOWN u) {
    auto f = (HRESULT(WINAPI*)(LPCGUID, LPCGUID, LPCDSCBUFFERDESC, LPCDSBUFFERDESC, HWND, DWORD, LPDIRECTSOUNDFULLDUPLEX*, LPDIRECTSOUNDCAPTUREBUFFER8*, LPDIRECTSOUNDBUFFER8*, LPUNKNOWN))Real("DirectSoundFullDuplexCreate");
    return f ? f(a, b, c, d, w, l, fd, cb, sb, u) : E_FAIL;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        InitializeCriticalSection(&g_cs);
        HMODULE pinned;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&DllMain, &pinned);
        GetModuleFileNameA(h, g_dir, MAX_PATH);
        char* s = strrchr(g_dir, '\\');
        if (s) s[1] = 0;
        char ini[MAX_PATH];
        sprintf_s(ini, "%sfsw_fix.ini", g_dir);
        g_logOn = GetPrivateProfileIntA("General", "Log", 1, ini);
        g_fakeEax = GetPrivateProfileIntA("Audio", "FakeEAX", 0, ini);
        EmuInit(ini);
        if (g_logOn) {
            char lp[MAX_PATH];
            sprintf_s(lp, "%sfsw_dsound.log", g_dir);
            fopen_s(&g_log, lp, "w");
        }
        Log("FSW fix dsound proxy loaded. Engine=%d (%s) EAX=%d ReverbGain=%.2f FakeEAX=%d", g_engine,
            g_engine == 1 ? "XAudio2" : "DirectSound", g_emuEax, g_reverbGain, g_fakeEax);
    }
    return TRUE;
}
