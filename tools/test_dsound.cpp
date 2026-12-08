// Test for the dsound proxy, shaped like FSW.DLL's use of DirectSound 8 (by ordinal): the EAX 4
// probe, a primary buffer with the 3D listener (deferred + commit), looping ring buffers refilled
// from the play cursor, a 3D voice moving around the listener, the EAX 4 reverb on FX slot 0,
// one-shots, SetCurrentPosition, a 5.1 buffer and DuplicateSoundBuffer; then the system
// DirectSoundCreate8 (redirected to the proxy). Prints PASS/FAIL lines; audible on the speakers.
// Log: fsw_dsound.log next to the dll.
// Usage: test_dsound.exe path\to\dsound.dll
#define INITGUID
#include <windows.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <dsound.h>
#include <stdio.h>
#include <math.h>
#include "../src/dsound/eax4.h"

typedef HRESULT(WINAPI* PFN_Create8)(LPCGUID, LPDIRECTSOUND8*, LPUNKNOWN);
static const GUID kCtx = { 0x1D4870AD, 0x0DEF, 0x43C0, { 0xA4, 0x0C, 0x52, 0x36, 0x32, 0x29, 0x63, 0x42 } };
static const GUID kSlot0 = { 0xC4D79F1E, 0xF1AC, 0x436B, { 0xA8, 0x1D, 0xA7, 0x38, 0xE7, 0x04, 0x54, 0x69 } };
static int g_fail;
static void Check(bool ok, const char* what) { printf("%s %s\n", ok ? "PASS" : "FAIL", what); if (!ok) g_fail++; }

// A looping ring buffer refilled behind the play cursor, as the game does.
struct Stream {
    IDirectSoundBuffer* b = nullptr;
    DWORD size = 0, written = 0, rate = 0, ch = 1;
    double t = 0;
    double (*gen)(double t) = nullptr;
    void Fill(DWORD from, DWORD bytes) {
        void *p1, *p2; DWORD n1, n2;
        if (FAILED(b->Lock(from, bytes, &p1, &n1, &p2, &n2, 0))) return;
        for (int part = 0; part < 2; part++) {
            short* s = (short*)(part ? p2 : p1);
            DWORD n = (part ? n2 : n1) / 2;
            for (DWORD i = 0; s && i < n; i += ch) {
                short v = (short)(gen(t) * 12000);
                for (DWORD c = 0; c < ch; c++) s[i + c] = v;
                t += 1.0 / rate;
            }
        }
        b->Unlock(p1, n1, p2, n2);
    }
    // Like FSW: refill up to the play cursor, overshooting it by 5 ms (the game estimates the
    // cursor with its own timer). Must stay behind what the mixer has read.
    void Pump() {
        DWORD play, wr;
        b->GetCurrentPosition(&play, &wr);
        DWORD end = (play + rate * ch * 2 * 5 / 1000) % size;
        DWORD n = (end + size - written) % size;
        if (n && n < size / 2 * 2) { Fill(written, n); written = end; }
    }
};
static double Tone440(double t) { return sin(t * 440 * 6.2832) * 0.5; }
static double Clicks(double t) {  // a short noise burst every 0.5 s: makes the reverb tail audible
    double ph = fmod(t, 0.5);
    return ph < 0.03 ? ((rand() / (double)RAND_MAX) * 2 - 1) * (1 - ph / 0.03) : 0;
}

static IDirectSoundBuffer* Make(IDirectSound8* ds, DWORD flags, WORD ch, DWORD rate, DWORD bytes, GUID alg = GUID{}) {
    WAVEFORMATEX wf = { WAVE_FORMAT_PCM, ch, rate, rate * ch * 2, (WORD)(ch * 2), 16, 0 };
    DSBUFFERDESC d = { sizeof d, flags, bytes, 0, &wf, alg };
    IDirectSoundBuffer* b = nullptr;
    HRESULT hr = ds->CreateSoundBuffer(&d, &b, nullptr);
    if (FAILED(hr)) printf("  CreateSoundBuffer flags 0x%lx -> %08lx\n", flags, (unsigned long)hr);
    return b;
}

int main(int argc, char** argv) {
    HMODULE proxy = LoadLibraryA(argv[1]);
    PFN_Create8 create = (PFN_Create8)GetProcAddress(proxy, MAKEINTRESOURCEA(11));
    IDirectSound8* ds = nullptr;
    HRESULT hr = create(nullptr, &ds, nullptr);
    Check(SUCCEEDED(hr) && ds, "DirectSoundCreate8");
    if (!ds) return 1;
    ds->SetCooperativeLevel(GetDesktopWindow(), DSSCL_PRIORITY);
    DSCAPS caps = { sizeof caps };
    ds->GetCaps(&caps);
    DWORD spk = 0;
    ds->GetSpeakerConfig(&spk);
    printf("  caps hw 3D buffers %lu, speaker config 0x%lx\n", caps.dwMaxHw3DAllBuffers, spk);

    // EAX probe, as FSW does it
    IDirectSoundBuffer* probe = Make(ds, DSBCAPS_LOCHARDWARE | DSBCAPS_CTRL3D, 1, 22050, 64);
    IKsPropertySet* ks = nullptr;
    if (probe) probe->QueryInterface(IID_IKsPropertySet, (void**)&ks);
    ULONG sup = 0;
    hr = ks ? ks->QuerySupport(kCtx, 1, &sup) : E_FAIL;
    Check(SUCCEEDED(hr) && sup == 3, "EAX 4 context supported on a LOCHARDWARE probe buffer");
    if (ks) ks->Set(kCtx, EAXCONTEXT_PRIMARYFXSLOTID, nullptr, 0, (void*)&kSlot0, 16);

    DSBUFFERDESC pd = { sizeof pd, DSBCAPS_PRIMARYBUFFER | DSBCAPS_CTRL3D };
    IDirectSoundBuffer* prim = nullptr;
    ds->CreateSoundBuffer(&pd, &prim, nullptr);
    IDirectSound3DListener* lis = nullptr;
    if (prim) prim->QueryInterface(IID_IDirectSound3DListener, (void**)&lis);
    Check(prim && lis, "primary buffer + listener");
    if (prim) prim->Play(0, 0, DSBPLAY_LOOPING);
    lis->SetPosition(0, 0, 0, DS3D_DEFERRED);
    lis->SetOrientation(0, 0, 1, 0, 1, 0, DS3D_DEFERRED);
    lis->CommitDeferredSettings();

    // 1) 2D ring buffer: play-cursor speed and wrap
    Stream s2;
    s2.rate = 44100; s2.size = 13228; s2.gen = Tone440;
    s2.b = Make(ds, DSBCAPS_CTRLVOLUME | DSBCAPS_GETCURRENTPOSITION2 | DSBCAPS_LOCHARDWARE, 1, 44100, s2.size);
    Check(s2.b != nullptr, "2D LOCHARDWARE mono buffer");
    s2.Fill(0, s2.size);
    s2.b->SetVolume(-600);
    s2.b->Play(0, 0, DSBPLAY_LOOPING);
    DWORD t0 = GetTickCount(), last = 0, total = 0;
    while (GetTickCount() - t0 < 1500) {
        DWORD p, w;
        s2.b->GetCurrentPosition(&p, &w);
        total += (p + s2.size - last) % s2.size;
        last = p;
        s2.Pump();
        Sleep(10);
    }
    double secs = (GetTickCount() - t0) / 1000.0, rate = total / 2 / secs;
    printf("  2D: %.0f frames/s over %.2f s (expect ~44100)\n", rate, secs);
    Check(rate > 41000 && rate < 47000, "play cursor advances at the buffer rate and wraps");
    DWORD st = 0;
    s2.b->GetStatus(&st);
    Check(st == (DSBSTATUS_PLAYING | DSBSTATUS_LOOPING), "GetStatus playing|looping");
    s2.b->Stop();
    DWORD pa, pb, w;
    s2.b->GetCurrentPosition(&pa, &w);
    Sleep(100);
    s2.b->GetCurrentPosition(&pb, &w);
    Check(pa == pb, "position frozen after Stop");

    // 2) 3D voice (FSW's 3D voice format) circling the listener, then far away
    Stream s3;
    s3.rate = 44100; s3.size = 13228; s3.gen = Clicks;
    s3.b = Make(ds, DSBCAPS_LOCHARDWARE | DSBCAPS_CTRL3D | DSBCAPS_MUTE3DATMAXDISTANCE | DSBCAPS_GETCURRENTPOSITION2, 1, 44100, s3.size, DS3DALG_HRTF_FULL);
    IDirectSound3DBuffer* b3 = nullptr;
    if (s3.b) s3.b->QueryInterface(IID_IDirectSound3DBuffer, (void**)&b3);
    Check(b3 != nullptr, "3D buffer + IDirectSound3DBuffer");
    if (!b3) return 1;
    b3->SetMinDistance(2, DS3D_DEFERRED);
    b3->SetMaxDistance(1e9f, DS3D_DEFERRED);
    b3->SetPosition(-5, 0, 0, DS3D_DEFERRED);
    lis->CommitDeferredSettings();
    s3.Fill(0, s3.size);
    s3.b->Play(0, 0, DSBPLAY_LOOPING);
    printf("  3D: clicks circling left -> front -> right -> behind (3 s), no reverb\n");
    t0 = GetTickCount();
    while (GetTickCount() - t0 < 3000) {
        double a = (GetTickCount() - t0) / 3000.0 * 6.2832;
        b3->SetPosition((float)(-5 * cos(a)), 0, (float)(5 * sin(a)), DS3D_DEFERRED);
        b3->SetVelocity(0, 0, 0, DS3D_DEFERRED);
        lis->SetPosition(0, 0, 0, DS3D_DEFERRED);
        lis->CommitDeferredSettings();
        s3.Pump();
        Sleep(10);
    }
    // 3) EAX 4 reverb on slot 0 (a large hall), clicks in front at 5 m
    IKsPropertySet* ks3 = nullptr;
    b3->QueryInterface(IID_IKsPropertySet, (void**)&ks3);
    EAXREVERBPROPERTIES rev = kEaxPresets[9];  // ARENA-like: 7.2 s decay
    hr = ks3 ? ks3->Set(kSlot0, EAXREVERB_ALLPARAMETERS, nullptr, 0, &rev, sizeof rev) : E_FAIL;
    Check(SUCCEEDED(hr), "EAX 4 reverb ALLPARAMETERS on slot 0");
    printf("  3D: same clicks in front with the EAX reverb (3 s), then 60 m away (2 s)\n");
    b3->SetPosition(0, 0, 5, DS3D_IMMEDIATE);
    t0 = GetTickCount();
    while (GetTickCount() - t0 < 5000) {
        if (GetTickCount() - t0 > 3000) b3->SetPosition(0, 0, 60, DS3D_IMMEDIATE);
        s3.Pump();
        Sleep(10);
    }
    // EAX 4 source obstruction, as FSW sends it (property 2: level, LF ratio)
    static const GUID kSrc = { 0x1B86B823, 0x22DF, 0x4EAE, { 0x8B, 0x3C, 0x12, 0x78, 0xCE, 0x54, 0x42, 0x27 } };
    printf("  3D: in front at 5 m: free 1.5 s, obstructed (-2500 mB, muffled) 2 s, free again 1.5 s\n");
    b3->SetPosition(0, 0, 5, DS3D_IMMEDIATE);
    struct { long lvl; float lf; } obs = { 0, 0 };
    t0 = GetTickCount();
    int phase = 0;
    while (GetTickCount() - t0 < 5000) {
        DWORD el = GetTickCount() - t0;
        int ph = el < 1500 ? 0 : el < 3500 ? 1 : 2;
        if (ph != phase || el < 20) {
            phase = ph;
            obs.lvl = ph == 1 ? -2500 : 0;
            obs.lf = ph == 1 ? 0.2f : 0;
            hr = ks3 ? ks3->Set(kSrc, 2, nullptr, 0, &obs, sizeof obs) : E_FAIL;
            if (ph == 1) Check(SUCCEEDED(hr), "EAX 4 source obstruction");
        }
        s3.Pump();
        Sleep(10);
    }
    b3->SetMaxDistance(30, DS3D_IMMEDIATE);  // beyond max distance: muted
    Sleep(300);
    s3.b->Stop();
    rev = kEaxPresets[0];
    rev.lRoom = -10000;  // reverb off again
    if (ks3) ks3->Set(kSlot0, EAXREVERB_ALLPARAMETERS, nullptr, 0, &rev, sizeof rev);

    // 4) one-shot: stops by itself, replays from the start; SetCurrentPosition
    IDirectSoundBuffer* one = Make(ds, DSBCAPS_CTRLVOLUME, 1, 22050, 22050);  // 0.5 s
    if (one) {
        void *p1, *p2; DWORD n1, n2;
        one->Lock(0, 0, &p1, &n1, &p2, &n2, DSBLOCK_ENTIREBUFFER);
        for (DWORD i = 0; i < n1 / 2; i++) ((short*)p1)[i] = (short)(8000 * sin(i * 660.0 * 6.2832 / 22050) * (1.0 - i / (n1 / 2.0)));
        one->Unlock(p1, n1, p2, n2);
        one->Play(0, 0, 0);
        Sleep(200);
        one->GetStatus(&st);
        Check(st == DSBSTATUS_PLAYING, "one-shot playing");
        Sleep(500);
        one->GetStatus(&st);
        DWORD p;
        one->GetCurrentPosition(&p, &w);
        Check(st == 0 && p == 0, "one-shot stopped at its end, position back to 0");
        one->SetCurrentPosition(11024);
        one->Play(0, 0, 0);
        Sleep(100);
        one->GetCurrentPosition(&p, &w);
        Check(p > 11024 && p < 22050, "SetCurrentPosition + Play continues from there");
        Sleep(400);
        one->Play(0, 0, 0);  // replays from the start
        Sleep(100);
        one->GetCurrentPosition(&p, &w);
        Check(p > 0 && p < 11024, "replay from the start");
        Sleep(500);
    }

    // 5) 5.1 extensible buffer (EAX mode) and DuplicateSoundBuffer
    WAVEFORMATEXTENSIBLE x = {};
    x.Format = { WAVE_FORMAT_EXTENSIBLE, 6, 44100, 44100 * 12, 12, 16, 22 };
    x.Samples.wValidBitsPerSample = 16;
    x.dwChannelMask = 0x3F;
    x.SubFormat = { 0x00000001, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };  // KSDATAFORMAT_SUBTYPE_PCM
    DSBUFFERDESC xd = { sizeof xd, DSBCAPS_LOCHARDWARE | DSBCAPS_CTRLVOLUME, 79368, 0, &x.Format, {} };
    IDirectSoundBuffer* b6 = nullptr;
    hr = ds->CreateSoundBuffer(&xd, &b6, nullptr);
    Check(SUCCEEDED(hr) && b6, "6-channel WAVE_FORMAT_EXTENSIBLE buffer");
    IDirectSoundBuffer* dup = nullptr;
    hr = ds->DuplicateSoundBuffer(one, &dup);
    Check(SUCCEEDED(hr) && dup, "DuplicateSoundBuffer");
    if (dup) { dup->Play(0, 0, 0); Sleep(600); dup->Release(); }
    if (b6) b6->Release();
    if (one) one->Release();
    if (ks3) ks3->Release();
    b3->Release();
    s3.b->Release();
    s2.b->Release();
    if (ks) ks->Release();
    if (probe) probe->Release();
    lis->Release();
    prim->Release();
    ds->Release();
    Sleep(500);  // the voice reaper runs

    // the system export, redirected to the proxy
    HMODULE sys = GetModuleHandleA("C:\\Windows\\SysWOW64\\dsound.dll");
    PFN_Create8 sysCreate = sys ? (PFN_Create8)GetProcAddress(sys, "DirectSoundCreate8") : nullptr;
    hr = sysCreate ? sysCreate(nullptr, &ds, nullptr) : E_FAIL;
    Check(SUCCEEDED(hr), "system DirectSoundCreate8 (redirected)");
    if (SUCCEEDED(hr)) ds->Release();
    printf("%d failure(s)\n", g_fail);
    return g_fail;
}
