// EAX 4.0 definitions used by the dsound proxy (layouts and values as in Creative's EAX 4 SDK
// headers; the reverb environment presets as in OpenAL Soft al/eax/presets.hpp).
#pragma once
#include <windows.h>

struct EAXVECTOR { float x, y, z; };

struct EAXREVERBPROPERTIES {  // 112 bytes
    unsigned long ulEnvironment;
    float flEnvironmentSize, flEnvironmentDiffusion;
    long lRoom, lRoomHF, lRoomLF;
    float flDecayTime, flDecayHFRatio, flDecayLFRatio;
    long lReflections;
    float flReflectionsDelay;
    EAXVECTOR vReflectionsPan;
    long lReverb;
    float flReverbDelay;
    EAXVECTOR vReverbPan;
    float flEchoTime, flEchoDepth, flModulationTime, flModulationDepth;
    float flAirAbsorptionHF, flHFReference, flLFReference, flRoomRolloffFactor;
    unsigned long ulFlags;
};
static_assert(sizeof(EAXREVERBPROPERTIES) == 112, "EAX reverb layout");

// EAX 4 property ids
enum { EAXCONTEXT_NONE, EAXCONTEXT_ALLPARAMETERS, EAXCONTEXT_PRIMARYFXSLOTID, EAXCONTEXT_DISTANCEFACTOR,
       EAXCONTEXT_AIRABSORPTIONHF, EAXCONTEXT_HFREFERENCE, EAXCONTEXT_LASTERROR };
enum { EAXFXSLOT_NONE = 0x10000, EAXFXSLOT_ALLPARAMETERS, EAXFXSLOT_LOADEFFECT, EAXFXSLOT_VOLUME, EAXFXSLOT_LOCK, EAXFXSLOT_FLAGS };
enum { EAXREVERB_NONE, EAXREVERB_ALLPARAMETERS, EAXREVERB_ENVIRONMENT };
static const unsigned long EAX_DEFERRED = 0x80000000;

static const GUID EAX_REVERB_EFFECT = { 0x0CF95C8F, 0xA3CC, 0x4849, { 0xB0, 0xB6, 0x83, 0x2E, 0xCC, 0x18, 0x22, 0xDF } };
static const GUID EAX_CHORUS_EFFECT = { 0xDE6D6FE0, 0xAC79, 0x11D2, { 0x88, 0xDD, 0x00, 0xA0, 0x24, 0xD1, 0x3C, 0xE1 } };
static const GUID EAX_DISTORTION_EFFECT = { 0x975A4CE0, 0xAC7E, 0x11D2, { 0x88, 0xDD, 0x00, 0xA0, 0x24, 0xD1, 0x3C, 0xE1 } };
static const GUID EAX_ECHO_EFFECT = { 0x0E9F1BC0, 0xAC82, 0x11D2, { 0x88, 0xDD, 0x00, 0xA0, 0x24, 0xD1, 0x3C, 0xE1 } };

#define EAXP(env, size, diff, room, roomhf, decay, hfr, refl, rdel, rev, vdel, echot, echod, modt, modd, flags) \
    { env, size, diff, -1000, roomhf, 0, decay, hfr, 1.0f, refl, rdel, { 0, 0, 0 }, rev, vdel, { 0, 0, 0 }, echot, echod, modt, modd, -5.0f, 5000.0f, 250.0f, 0.0f, flags }

// 0 GENERIC .. 25 PSYCHOTIC
static const EAXREVERBPROPERTIES kEaxPresets[26] = {
    EAXP(0, 7.5f, 1.0f, -1000, -100, 1.49f, 0.83f, -2602, 0.007f, 200, 0.011f, 0.25f, 0.0f, 0.25f, 0.0f, 0x3F),
    EAXP(1, 1.4f, 1.0f, -1000, -6000, 0.17f, 0.10f, -1204, 0.001f, 207, 0.002f, 0.25f, 0.0f, 0.25f, 0.0f, 0x3F),
    EAXP(2, 1.9f, 1.0f, -1000, -454, 0.40f, 0.83f, -1646, 0.002f, 53, 0.003f, 0.25f, 0.0f, 0.25f, 0.0f, 0x3F),
    EAXP(3, 1.4f, 1.0f, -1000, -1200, 1.49f, 0.54f, -370, 0.007f, 1030, 0.011f, 0.25f, 0.0f, 0.25f, 0.0f, 0x3F),
    EAXP(4, 2.5f, 1.0f, -1000, -6000, 0.50f, 0.10f, -1376, 0.003f, -1104, 0.004f, 0.25f, 0.0f, 0.25f, 0.0f, 0x3F),
    EAXP(5, 11.6f, 1.0f, -1000, -300, 2.31f, 0.64f, -711, 0.012f, 83, 0.017f, 0.25f, 0.0f, 0.25f, 0.0f, 0x3F),
    EAXP(6, 21.6f, 1.0f, -1000, -476, 4.32f, 0.59f, -789, 0.020f, -289, 0.030f, 0.25f, 0.0f, 0.25f, 0.0f, 0x3F),
    EAXP(7, 19.6f, 1.0f, -1000, -500, 3.92f, 0.70f, -1230, 0.020f, -2, 0.029f, 0.25f, 0.0f, 0.25f, 0.0f, 0x3F),
    EAXP(8, 14.6f, 1.0f, -1000, 0, 2.91f, 1.30f, -602, 0.015f, -302, 0.022f, 0.25f, 0.0f, 0.25f, 0.0f, 0x1F),
    EAXP(9, 36.2f, 1.0f, -1000, -698, 7.24f, 0.33f, -1166, 0.020f, 16, 0.030f, 0.25f, 0.0f, 0.25f, 0.0f, 0x3F),
    EAXP(10, 50.3f, 1.0f, -1000, -1000, 10.05f, 0.23f, -602, 0.020f, 198, 0.030f, 0.25f, 0.0f, 0.25f, 0.0f, 0x3F),
    EAXP(11, 1.9f, 1.0f, -1000, -4000, 0.30f, 0.10f, -1831, 0.002f, -1630, 0.030f, 0.25f, 0.0f, 0.25f, 0.0f, 0x3F),
    EAXP(12, 1.8f, 1.0f, -1000, -300, 1.49f, 0.59f, -1219, 0.007f, 441, 0.011f, 0.25f, 0.0f, 0.25f, 0.0f, 0x3F),
    EAXP(13, 13.5f, 1.0f, -1000, -237, 2.70f, 0.79f, -1214, 0.013f, 395, 0.020f, 0.25f, 0.0f, 0.25f, 0.0f, 0x3F),
    EAXP(14, 7.5f, 0.3f, -1000, -270, 1.49f, 0.86f, -1204, 0.007f, -4, 0.011f, 0.125f, 0.95f, 0.25f, 0.0f, 0x3F),
    EAXP(15, 38.0f, 0.3f, -1000, -3300, 1.49f, 0.54f, -2560, 0.162f, -229, 0.088f, 0.125f, 1.0f, 0.25f, 0.0f, 0x3F),
    EAXP(16, 7.5f, 0.5f, -1000, -800, 1.49f, 0.67f, -2273, 0.007f, -1691, 0.011f, 0.25f, 0.0f, 0.25f, 0.0f, 0x3F),
    EAXP(17, 100.0f, 0.27f, -1000, -2500, 1.49f, 0.21f, -2780, 0.300f, -1434, 0.100f, 0.25f, 1.0f, 0.25f, 0.0f, 0x1F),
    EAXP(18, 17.5f, 1.0f, -1000, -1000, 1.49f, 0.83f, -10000, 0.061f, 500, 0.025f, 0.125f, 0.70f, 0.25f, 0.0f, 0x3F),
    EAXP(19, 42.5f, 0.21f, -1000, -2000, 1.49f, 0.50f, -2466, 0.179f, -1926, 0.100f, 0.25f, 1.0f, 0.25f, 0.0f, 0x3F),
    EAXP(20, 8.3f, 1.0f, -1000, 0, 1.65f, 1.50f, -1363, 0.008f, -1153, 0.012f, 0.25f, 0.0f, 0.25f, 0.0f, 0x1F),
    EAXP(21, 1.7f, 0.8f, -1000, -1000, 2.81f, 0.14f, 429, 0.014f, 1023, 0.021f, 0.25f, 0.0f, 0.25f, 0.0f, 0x3F),
    EAXP(22, 1.8f, 1.0f, -1000, -4000, 1.49f, 0.10f, -449, 0.007f, 1700, 0.011f, 0.25f, 0.0f, 1.18f, 0.348f, 0x3F),
    EAXP(23, 1.9f, 0.5f, -1000, 0, 8.39f, 1.39f, -115, 0.002f, 985, 0.030f, 0.25f, 0.0f, 0.25f, 1.0f, 0x1F),
    EAXP(24, 1.8f, 0.6f, -1000, -400, 17.23f, 0.56f, -1713, 0.020f, -613, 0.030f, 0.25f, 1.0f, 0.81f, 0.31f, 0x1F),
    EAXP(25, 1.0f, 0.5f, -1000, -151, 7.56f, 0.91f, -626, 0.020f, 774, 0.030f, 0.25f, 0.0f, 4.0f, 1.0f, 0x1F),
};
#undef EAXP
