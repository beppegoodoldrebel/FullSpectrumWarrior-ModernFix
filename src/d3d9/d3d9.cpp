// d3d9.dll proxy for Full Spectrum Warrior (PC, 2004).
//
// Launcher.exe creates the Direct3D 9 device (0x401760): size from Resolution.cfg, A8R8G8B8 back
// buffer, D24S8 auto depth, SwapEffect DISCARD, Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER,
// fullscreen at the desktop refresh rate with PresentationInterval DEFAULT (vsync); FSW.DLL draws
// with that device. Launcher.exe loads this proxy at start-up and never frees it.
//
// Instead of wrapping every interface, the proxy patches entries of the IDirect3D9 /
// IDirect3DDevice9 vtables of the system d3d9.dll (shared by every object of the class), so the
// options apply whoever made the object. Every option lives in fsw_fix.ini [Graphics] and the
// defaults leave the game exactly as it was.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <stdarg.h>
#include <math.h>
#include <intrin.h>
#include <d3dcommon.h>
#include <unordered_map>
#include "fxaa.h"

#pragma comment(linker, "/EXPORT:Direct3DCreate9=_Proxy_Direct3DCreate9@4")
#pragma comment(linker, "/EXPORT:Direct3DCreate9Ex=_Proxy_Direct3DCreate9Ex@8")
#pragma comment(linker, "/EXPORT:D3DPERF_BeginEvent=_Proxy_D3DPERF_BeginEvent@8")
#pragma comment(linker, "/EXPORT:D3DPERF_EndEvent=_Proxy_D3DPERF_EndEvent@0")
#pragma comment(linker, "/EXPORT:D3DPERF_SetMarker=_Proxy_D3DPERF_SetMarker@8")
#pragma comment(linker, "/EXPORT:D3DPERF_SetRegion=_Proxy_D3DPERF_SetRegion@8")
#pragma comment(linker, "/EXPORT:D3DPERF_QueryRepeatFrame=_Proxy_D3DPERF_QueryRepeatFrame@0")
#pragma comment(linker, "/EXPORT:D3DPERF_SetOptions=_Proxy_D3DPERF_SetOptions@4")
#pragma comment(linker, "/EXPORT:D3DPERF_GetStatus=_Proxy_D3DPERF_GetStatus@0")

static HMODULE g_real;
static FILE* g_log;
static char g_dir[MAX_PATH];

// ---- settings ([Graphics] in fsw_fix.ini)
static int g_vsync = -1;        // -1 = game's choice, 0 = off, 1 = on
static int g_frameLimit = 0;    // max fps, 0 = no limit
static int g_aniso = 0;         // anisotropic filtering level (0 = off, 2..16)
static int g_msaa = 0;          // MSAA samples (0 = off, 2/4/8)
static int g_logResources = 1;  // log render targets / depth surfaces / viewports (first ones)
static int g_widescreen = 0;    // 1 = tell the engine the real aspect ratio instead of 4:3
static UINT g_bbW, g_bbH;       // back buffer size of the game's device
static int g_fxaa = 0;          // 1 = FXAA post-process on the final image
static float g_fxaaSub = 0.75f; // FXAA sub-pixel amount (0 = sharper .. 1 = softer)
static float g_sharpen = 0.0f;  // contrast-adaptive sharpening strength (0 = off .. 1)
static int g_hud43 = 0;         // 1 = 2D (menus, HUD) drawn in a centred 4:3 box
static int g_borderless = 0;    // 1 = fullscreen becomes a borderless window covering the monitor
static int g_heatHaze = 1;      // heat distortion: 0 = off, 1 = as the game draws it, 2 = sharp (full-res copy)
static int g_flipModel = 1;      // 1 = D3D9Ex flip-model presentation (borderless only)
static float g_bloom = 1.0f;    // the game's bloom strength (1 = as the game draws it, 0 = off)
static float g_lodBias = 0.0f;  // added to the mip LOD bias of every sampler (< 0 = sharper distant textures)
static int g_bloomRes = 2;      // bloom targets at 1 (game: 0.33 of the screen), 2 or 3 times that resolution
static int g_gamma = 1;         // 1 = the game's gamma ramp drawn into the image when Borderless made the device windowed
static bool g_madeWindowed;     // Borderless turned the game's fullscreen device into a window
static HWND g_gameWnd;

static void Log(const char* fmt, ...) {
    if (!g_log) return;
    va_list a; va_start(a, fmt); vfprintf(g_log, fmt, a); va_end(a);
    fputc('\n', g_log); fflush(g_log);
}

static void LoadConfig() {
    char ini[MAX_PATH];
    sprintf_s(ini, "%sfsw_fix.ini", g_dir);
    g_vsync = GetPrivateProfileIntA("Graphics", "VSync", -1, ini);
    g_frameLimit = GetPrivateProfileIntA("Graphics", "FrameLimit", 0, ini);
    g_aniso = GetPrivateProfileIntA("Graphics", "Anisotropy", 0, ini);
    g_msaa = GetPrivateProfileIntA("Graphics", "MSAA", 0, ini);
    g_logResources = GetPrivateProfileIntA("General", "GraphicsLog", 1, ini);
    g_widescreen = GetPrivateProfileIntA("Graphics", "Widescreen", 0, ini);
    g_fxaa = GetPrivateProfileIntA("Graphics", "FXAA", 0, ini);
    char buf[32];
    GetPrivateProfileStringA("Graphics", "FXAASubpixel", "0.75", buf, sizeof buf, ini);
    g_fxaaSub = (float)atof(buf);
    if (g_fxaaSub < 0) g_fxaaSub = 0;
    if (g_fxaaSub > 1) g_fxaaSub = 1;
    GetPrivateProfileStringA("Graphics", "Sharpen", "0", buf, sizeof buf, ini);
    g_sharpen = (float)atof(buf);
    if (g_sharpen < 0) g_sharpen = 0;
    if (g_sharpen > 1) g_sharpen = 1;
    g_borderless = GetPrivateProfileIntA("Graphics", "Borderless", 0, ini);
    g_hud43 = GetPrivateProfileIntA("Graphics", "HUD43", 0, ini);
    GetPrivateProfileStringA("Graphics", "Bloom", "1", buf, sizeof buf, ini);
    g_bloom = (float)atof(buf);
    if (g_bloom < 0) g_bloom = 0;
    if (g_bloom > 1) g_bloom = 1;
    g_heatHaze = GetPrivateProfileIntA("Graphics", "HeatHaze", 1, ini);
    if (g_heatHaze < 0 || g_heatHaze > 2) g_heatHaze = 1;
    g_flipModel = GetPrivateProfileIntA("Graphics", "FlipModel", 1, ini);
    g_gamma = GetPrivateProfileIntA("Graphics", "Gamma", 1, ini);
    g_bloomRes = GetPrivateProfileIntA("Graphics", "BloomResolution", 2, ini);
    if (g_bloomRes < 1) g_bloomRes = 1;
    if (g_bloomRes > 3) g_bloomRes = 3;
    GetPrivateProfileStringA("Graphics", "LodBias", "0", buf, sizeof buf, ini);
    g_lodBias = (float)atof(buf);
    if (g_lodBias < -3) g_lodBias = -3;
    if (g_lodBias > 3) g_lodBias = 3;
    if (g_frameLimit < 0) g_frameLimit = 0;
    if (g_aniso < 0) g_aniso = 0;
    if (g_aniso > 16) g_aniso = 16;
    if (g_msaa == 1 || g_msaa < 0) g_msaa = 0;
    if (g_msaa > 16) g_msaa = 16;
}

static const char* FmtName(D3DFORMAT f) {
    switch (f) {
    case D3DFMT_UNKNOWN: return "UNKNOWN";
    case D3DFMT_A8R8G8B8: return "A8R8G8B8";
    case D3DFMT_X8R8G8B8: return "X8R8G8B8";
    case D3DFMT_R5G6B5: return "R5G6B5";
    case D3DFMT_A16B16G16R16F: return "A16B16G16R16F";
    case D3DFMT_R32F: return "R32F";
    case D3DFMT_D24S8: return "D24S8";
    case D3DFMT_D24X8: return "D24X8";
    case D3DFMT_D16: return "D16";
    case D3DFMT_D32: return "D32";
    case D3DFMT_DXT1: return "DXT1";
    case D3DFMT_DXT3: return "DXT3";
    case D3DFMT_DXT5: return "DXT5";
    }
    static char buf[16];
    sprintf_s(buf, "fmt%u", (unsigned)f);
    return buf;
}

static void LogPP(const char* what, const D3DPRESENT_PARAMETERS* p) {
    Log("%s: %ux%u %s x%u ms=%u/%lu swap=%u hwnd=%p windowed=%d autoDS=%d %s flags=0x%lx refresh=%u interval=0x%x",
        what, p->BackBufferWidth, p->BackBufferHeight, FmtName(p->BackBufferFormat), p->BackBufferCount,
        p->MultiSampleType, p->MultiSampleQuality, p->SwapEffect, (void*)p->hDeviceWindow, p->Windowed,
        p->EnableAutoDepthStencil, FmtName(p->AutoDepthStencilFormat), p->Flags,
        p->FullScreen_RefreshRateInHz, p->PresentationInterval);
}

// Borderless: the game's window becomes a WS_POPUP covering its monitor; the device is windowed
// (the back buffer keeps the game's size and is scaled to the window if they differ).
static void MakeBorderless(HWND w) {
    if (!w) return;
    HMONITOR mon = MonitorFromWindow(w, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoA(mon, &mi);
    RECT r = mi.rcMonitor;
    LONG style = GetWindowLongA(w, GWL_STYLE);
    LONG want = (style & ~(WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_BORDER | WS_DLGFRAME)) | WS_POPUP | WS_VISIBLE;
    LONG ex = GetWindowLongA(w, GWL_EXSTYLE) & ~(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_DLGMODALFRAME | WS_EX_TOPMOST);
    SetWindowLongA(w, GWL_STYLE, want);
    SetWindowLongA(w, GWL_EXSTYLE, ex);
    SetWindowPos(w, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    static RECT last;
    if (memcmp(&last, &r, sizeof r)) {
        Log("borderless: window %p -> %ld,%ld %ldx%ld (style 0x%lx -> 0x%lx)", (void*)w, r.left, r.top, r.right - r.left, r.bottom - r.top, style, want);
        last = r;
    }
}

// Keeps the cursor on the game's monitor while it is in the foreground (exclusive fullscreen did
// that by itself); released when the player switches away.
static void ClipCursorToGame() {
    if (!g_borderless || !g_gameWnd) return;
    static bool clipped;
    bool fg = GetForegroundWindow() == g_gameWnd && !IsIconic(g_gameWnd);
    if (fg) {
        RECT r;
        GetWindowRect(g_gameWnd, &r);
        ClipCursor(&r);
        clipped = true;
    } else if (clipped) {
        ClipCursor(nullptr);
        clipped = false;
    }
}

static bool g_exDevice;   // the device is a D3D9Ex device: MANAGED resources are converted
static bool g_exFactory;  // Direct3DCreate9 handed out a D3D9Ex object (FlipModel=1 with Borderless=1)

// Changes the game's present parameters according to the options (in place).
static void ApplyPP(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, D3DPRESENT_PARAMETERS* p) {
    if (g_borderless && !p->Windowed) {
        p->Windowed = TRUE;
        g_madeWindowed = true;
        p->FullScreen_RefreshRateInHz = 0;
        if (p->hDeviceWindow) g_gameWnd = p->hDeviceWindow;
        MakeBorderless(g_gameWnd);
    }
    if (g_vsync == 0) p->PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    else if (g_vsync == 1) p->PresentationInterval = D3DPRESENT_INTERVAL_ONE;
    // MSAA is not set here: it goes on multisampled twins of the game's render targets (see MsBind)
    if (g_exFactory && p->Windowed) {  // D3D9Ex flip model: at least 2 buffers, no lockable back buffer
        p->SwapEffect = D3DSWAPEFFECT_FLIPEX;
        if (p->BackBufferCount < 2) p->BackBufferCount = 2;
        p->Flags &= ~(DWORD)D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;
        p->FullScreen_RefreshRateInHz = 0;
    }
    (void)d3d; (void)adapter; (void)type;
}

// ---- vtable patching
static void* Patch(void** vtbl, int index, void* fn) {
    void* old = vtbl[index];
    if (old == fn) return nullptr;
    DWORD prot;
    VirtualProtect(&vtbl[index], sizeof(void*), PAGE_EXECUTE_READWRITE, &prot);
    vtbl[index] = fn;
    VirtualProtect(&vtbl[index], sizeof(void*), prot, &prot);
    return old;
}

typedef HRESULT(STDMETHODCALLTYPE* PFN_CreateDevice)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
typedef HRESULT(STDMETHODCALLTYPE* PFN_Reset)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
typedef HRESULT(STDMETHODCALLTYPE* PFN_Present)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
typedef HRESULT(STDMETHODCALLTYPE* PFN_SetSamplerState)(IDirect3DDevice9*, DWORD, D3DSAMPLERSTATETYPE, DWORD);
typedef HRESULT(STDMETHODCALLTYPE* PFN_CreateTexture)(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*);
typedef HRESULT(STDMETHODCALLTYPE* PFN_CreateRenderTarget)(IDirect3DDevice9*, UINT, UINT, D3DFORMAT, D3DMULTISAMPLE_TYPE, DWORD, BOOL, IDirect3DSurface9**, HANDLE*);
typedef HRESULT(STDMETHODCALLTYPE* PFN_CreateDepthStencilSurface)(IDirect3DDevice9*, UINT, UINT, D3DFORMAT, D3DMULTISAMPLE_TYPE, DWORD, BOOL, IDirect3DSurface9**, HANDLE*);
typedef HRESULT(STDMETHODCALLTYPE* PFN_SetViewport)(IDirect3DDevice9*, const D3DVIEWPORT9*);

static PFN_CreateDevice o_CreateDevice;
static PFN_Reset o_Reset;
static PFN_Present o_Present;
static PFN_SetSamplerState o_SetSamplerState;
static PFN_CreateTexture o_CreateTexture;
static PFN_CreateRenderTarget o_CreateRenderTarget;
static PFN_CreateDepthStencilSurface o_CreateDepthStencilSurface;
static PFN_SetViewport o_SetViewport;

// ---- frame limiter / fps counter
static LARGE_INTEGER g_freq, g_next;
static HANDLE g_timer;
static unsigned g_frames;
static LARGE_INTEGER g_fpsStart;
static double g_worstMs, g_lastPresent;

static void FrameLimit() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (g_frameLimit <= 0) return;
    LONGLONG period = g_freq.QuadPart / g_frameLimit;
    if (g_next.QuadPart == 0 || now.QuadPart - g_next.QuadPart > period * 4) g_next.QuadPart = now.QuadPart;
    g_next.QuadPart += period;
    for (;;) {
        QueryPerformanceCounter(&now);
        LONGLONG left = g_next.QuadPart - now.QuadPart;
        if (left <= 0) break;
        double ms = left * 1000.0 / g_freq.QuadPart;
        if (ms > 1.5 && g_timer) {
            LARGE_INTEGER due;
            due.QuadPart = -(LONGLONG)((ms - 1.0) * 10000.0);  // 100 ns units, relative
            SetWaitableTimer(g_timer, &due, 0, nullptr, nullptr, FALSE);
            WaitForSingleObject(g_timer, 50);
        } else if (ms > 0.2) {
            Sleep(0);
        } else {
            YieldProcessor();
        }
    }
}

// "\\.\DISPLAY1 2560x1440 180 Hz primary" for a monitor
static void DescribeMonitor(HMONITOR m, char* out, size_t n) {
    MONITORINFOEXA mi = {};
    mi.cbSize = sizeof mi;
    if (!m || !GetMonitorInfoA(m, &mi)) { sprintf_s(out, n, "?"); return; }
    DEVMODEA dm = {};
    dm.dmSize = sizeof dm;
    EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm);
    sprintf_s(out, n, "%s %lux%lu %lu Hz%s", mi.szDevice, dm.dmPelsWidth, dm.dmPelsHeight, dm.dmDisplayFrequency,
              (mi.dwFlags & MONITORINFOF_PRIMARY) ? " primary" : "");
}

static BOOL CALLBACK LogMonitorCb(HMONITOR m, HDC, LPRECT, LPARAM) {
    char d[160];
    DescribeMonitor(m, d, sizeof d);
    Log("  monitor %s", d);
    return TRUE;
}

static unsigned g_fgFrames;

// ---- frame timing (GraphicsLog=1): where a frame's time goes, summed over the 5 s fps period.
// game = from the end of one Present to the start of the next (the game's CPU work, our hooks
// and the driver included); driver = inside the real draw calls; proxy = our draw hooks around
// them; atPresent = our work in Present (MSAA resolve, post-processing); present = the real Present.
static struct { LONGLONG game, driver, proxy, atPresent, present; unsigned draws; } g_perf;
static LONGLONG g_presentOut;
static inline LONGLONG Qpc() { LARGE_INTEGER n; QueryPerformanceCounter(&n); return n.QuadPart; }
struct PerfDraw {  // first local of a draw hook: the whole hook; d = time inside the real call
    LONGLONG t0 = 0, d = 0;
    bool on;
    PerfDraw() : on(g_logResources != 0) { if (on) t0 = Qpc(); }
    ~PerfDraw() { if (on) { LONGLONG all = Qpc() - t0; g_perf.proxy += all - d; g_perf.driver += d; g_perf.draws++; } }
};
template <class F> static HRESULT PerfCall(PerfDraw& pf, F call) {
    if (!pf.on) return call();
    LONGLONG s = Qpc();
    HRESULT hr = call();
    pf.d += Qpc() - s;
    return hr;
}

// ---- resource census (GraphicsLog=1): what the game creates, by kind and pool, and texture locks.
static const char* kKinds[] = { "texture", "cube", "volume", "vertex buffer", "index buffer", "offscreen" };
static struct { unsigned n[6][4], dyn[6][4]; unsigned locks[4]; bool changed; } g_census;
static void Census(int kind, D3DPOOL pool, DWORD usage) {
    if (!g_logResources || (unsigned)pool > 3) return;
    g_census.n[kind][pool]++;
    if (usage & D3DUSAGE_DYNAMIC) g_census.dyn[kind][pool]++;
    g_census.changed = true;
}
static void CensusLog() {
    if (!g_census.changed) return;
    g_census.changed = false;
    static const char* pools[] = { "DEFAULT", "MANAGED", "SYSTEMMEM", "SCRATCH" };
    char line[1024];
    int n = sprintf_s(line, "resources created so far:");
    for (int k = 0; k < 6; k++)
        for (int p = 0; p < 4; p++)
            if (g_census.n[k][p]) n += sprintf_s(line + n, sizeof line - n, " | %s %s %u (dynamic %u)", kKinds[k], pools[p], g_census.n[k][p], g_census.dyn[k][p]);
    n += sprintf_s(line + n, sizeof line - n, " || texture LockRect: DEFAULT %u MANAGED %u SYSTEMMEM %u", g_census.locks[0], g_census.locks[1], g_census.locks[2]);
    Log("%s", line);
}

static void CountFrame() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    double t = now.QuadPart * 1000.0 / g_freq.QuadPart;
    if (g_lastPresent > 0 && t - g_lastPresent > g_worstMs) g_worstMs = t - g_lastPresent;
    g_lastPresent = t;
    if (g_fpsStart.QuadPart == 0) g_fpsStart = now;
    g_frames++;
    if (g_gameWnd && GetForegroundWindow() == g_gameWnd) g_fgFrames++;
    double el = (now.QuadPart - g_fpsStart.QuadPart) / (double)g_freq.QuadPart;
    if (el >= 5.0) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        char mon[160];
        DescribeMonitor(g_gameWnd ? MonitorFromWindow(g_gameWnd, MONITOR_DEFAULTTONEAREST) : nullptr, mon, sizeof mon);
        Log("%02u:%02u:%02u fps %.1f (worst frame %.1f ms) foreground %u%% | %s", st.wHour, st.wMinute, st.wSecond,
            g_frames / el, g_worstMs, g_frames ? g_fgFrames * 100 / g_frames : 0, mon);
        if (g_logResources && g_frames) {
            double k = 1000.0 / g_freq.QuadPart / g_frames;
            Log("  per frame: game+hooks %.2f ms (draws %u: in driver %.2f ms, proxy hooks %.2f ms) | proxy at Present %.2f ms | real Present %.2f ms",
                g_perf.game * k, g_perf.draws / g_frames, g_perf.driver * k, g_perf.proxy * k, g_perf.atPresent * k, g_perf.present * k);
        }
        g_perf = {};
        CensusLog();
        g_frames = 0; g_fgFrames = 0; g_fpsStart = now; g_worstMs = 0;
    }
}

// ---- widescreen
// FSW.DLL's DX9 renderer answers "aspect ratio" (virtual 0x48, 0x10465990) with a global float
// that is 4/3 and never written (FSW.DLL VA 0x106e6460, .data). The engine already scales some
// things by (4/3)/aspect (0x1030b231). Widescreen=1 writes width/height there; FSW.DLL is
// reloaded between menu and mission (its .data is reset), so this is checked every Present.
static const DWORD VA_ASPECT = 0x106e6460;
static void ApplyAspect() {
    if (!g_widescreen || !g_bbW || !g_bbH) return;
    HMODULE fsw = GetModuleHandleA("FSW.dll");
    if (!fsw) return;
    float* aspect = (float*)((BYTE*)fsw + (VA_ASPECT - 0x10000000));
    float want = (float)g_bbW / (float)g_bbH;
    static HMODULE lastFsw;
    static int warned;
    if (*aspect == want) return;
    if (fabsf(*aspect - 4.0f / 3.0f) > 1e-6f && fsw != lastFsw) {
        // not the value we expect there: a different FSW.DLL build, leave it alone
        if (!warned++) Log("widescreen: unexpected value %f at FSW.DLL+0x%lx, not patched", *aspect, VA_ASPECT - 0x10000000);
        return;
    }
    *aspect = want;
    if (fsw != lastFsw) Log("widescreen: aspect %f written (FSW.DLL at %p)", want, (void*)fsw);
    lastFsw = fsw;
}

// ---- post-processing (FXAA, sharpening)
// Before each Present, for every enabled pass: back buffer -> texture (StretchRect), then a
// full-screen quad with the pass's pixel shader back into the back buffer. Game state is saved in
// a D3DSBT_ALL state block (so the device is created without D3DCREATE_PUREDEVICE when a pass is
// on) plus render target / depth surface.
static IDirect3DTexture9* g_fxTex;
static IDirect3DSurface9* g_fxSurf;
static IDirect3DPixelShader9* g_fxaaPS;
static IDirect3DPixelShader9* g_sharpPS;
static IDirect3DStateBlock9* g_fxSB;
static IDirect3DDevice9* g_fxDev;
static bool g_fxBroken;

// Gamma: the game sets the display's gamma ramp (SetGammaRamp, its Gamma/brightness option, also
// at start). D3D9 applies a ramp only to a fullscreen (exclusive) device; Borderless makes the
// device windowed, the ramp is ignored and the image looks brighter / flatter than the game's.
// With Gamma=1 the ramp the game set is applied by a last post pass instead (256-entry lookup per
// channel, linear between entries), skipped while the ramp is the identity.
static D3DGAMMARAMP g_ramp;
static bool g_rampSet, g_rampIdentity = true, g_rampDirty;
static IDirect3DTexture9* g_rampTex;
static IDirect3DPixelShader9* g_gammaPS;
static bool GammaWanted() { return g_gamma && g_borderless; }
static bool GammaActive() { return GammaWanted() && g_madeWindowed && g_rampSet && !g_rampIdentity; }
static const char kGammaHlsl[] =
    "sampler s0 : register(s0);\n"
    "sampler s1 : register(s1);\n"
    "float4 main(float2 uv : TEXCOORD0) : COLOR {\n"
    "  float3 c = tex2D(s0, uv).rgb * (255.0 / 256.0) + 0.5 / 256.0;\n"
    "  return float4(tex2D(s1, float2(c.r, 0.5)).r, tex2D(s1, float2(c.g, 0.5)).g, tex2D(s1, float2(c.b, 0.5)).b, 1);\n"
    "}\n";

static bool PostEnabled() { return g_fxaa || g_sharpen > 0.0f || GammaWanted(); }

static void FxaaRelease() {
    if (g_rampTex) { g_rampTex->Release(); g_rampTex = nullptr; }
    if (g_fxSurf) { g_fxSurf->Release(); g_fxSurf = nullptr; }
    if (g_fxTex) { g_fxTex->Release(); g_fxTex = nullptr; }
    if (g_fxSB) { g_fxSB->Release(); g_fxSB = nullptr; }
}

typedef HRESULT(WINAPI* PFN_D3DCompile)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

static ID3DBlob* CompileHlsl(const char* src, const char* name, const char* profile) {
    static PFN_D3DCompile compile;
    if (!compile) {
        HMODULE dc = LoadLibraryA("d3dcompiler_47.dll");
        compile = dc ? (PFN_D3DCompile)GetProcAddress(dc, "D3DCompile") : nullptr;
        if (!compile) { Log("d3dcompiler_47.dll not available"); return nullptr; }
    }
    ID3DBlob *code = nullptr, *err = nullptr;
    HRESULT hr = compile(src, strlen(src), name, nullptr, nullptr, "main", profile, 1 << 15 /*OPTIMIZATION_LEVEL3*/, 0, &code, &err);
    if (err) {
        if (FAILED(hr)) Log("%s compile failed 0x%08lx: %s", name, (unsigned long)hr, (const char*)err->GetBufferPointer());
        err->Release();
    }
    return SUCCEEDED(hr) ? code : nullptr;
}

static IDirect3DPixelShader9* CompilePS(IDirect3DDevice9* d, const char* src, const char* name) {
    ID3DBlob* code = CompileHlsl(src, name, "ps_3_0");
    if (!code) return nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    HRESULT hr = d->CreatePixelShader((const DWORD*)code->GetBufferPointer(), &ps);
    code->Release();
    if (FAILED(hr)) { Log("post: %s CreatePixelShader 0x%08lx", name, (unsigned long)hr); return nullptr; }
    Log("post: %s shader ready", name);
    return ps;
}

static bool PostCreate(IDirect3DDevice9* d) {
    if (g_fxDev != d) {
        FxaaRelease();
        if (g_fxaaPS) { g_fxaaPS->Release(); g_fxaaPS = nullptr; }
        if (g_sharpPS) { g_sharpPS->Release(); g_sharpPS = nullptr; }
        if (g_gammaPS) { g_gammaPS->Release(); g_gammaPS = nullptr; }
        g_fxDev = d;
    }
    if (g_fxaa && !g_fxaaPS && !(g_fxaaPS = CompilePS(d, kFxaaHlsl, "fxaa"))) return false;
    if (g_sharpen > 0 && !g_sharpPS && !(g_sharpPS = CompilePS(d, kSharpenHlsl, "sharpen"))) return false;
    if (GammaActive() && !g_gammaPS && !(g_gammaPS = CompilePS(d, kGammaHlsl, "gamma"))) return false;
    if (GammaActive() && !g_rampTex) {
        HRESULT hr = d->CreateTexture(256, 1, 1, D3DUSAGE_DYNAMIC, D3DFMT_A16B16G16R16, D3DPOOL_DEFAULT, &g_rampTex, nullptr);
        if (FAILED(hr)) { Log("gamma: CreateTexture 0x%08lx", (unsigned long)hr); return false; }
        g_rampDirty = true;
    }
    if (g_rampTex && g_rampDirty) {
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(g_rampTex->LockRect(0, &lr, nullptr, D3DLOCK_DISCARD))) {
            WORD* p = (WORD*)lr.pBits;  // A16B16G16R16: R, G, B, A
            for (int i = 0; i < 256; i++) p[i * 4] = g_ramp.red[i], p[i * 4 + 1] = g_ramp.green[i], p[i * 4 + 2] = g_ramp.blue[i], p[i * 4 + 3] = 0xffff;
            g_rampTex->UnlockRect(0);
            g_rampDirty = false;
        }
    }
    if (!g_fxTex) {
        D3DSURFACE_DESC bd;
        IDirect3DSurface9* bb = nullptr;
        if (FAILED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return false;
        bb->GetDesc(&bd);
        bb->Release();
        HRESULT hr = d->CreateTexture(bd.Width, bd.Height, 1, D3DUSAGE_RENDERTARGET, bd.Format, D3DPOOL_DEFAULT, &g_fxTex, nullptr);
        if (FAILED(hr)) { Log("post: CreateTexture %ux%u 0x%08lx", bd.Width, bd.Height, (unsigned long)hr); return false; }
        g_fxTex->GetSurfaceLevel(0, &g_fxSurf);
        Log("post: copy texture %ux%u %s", bd.Width, bd.Height, FmtName(bd.Format));
    }
    if (!g_fxSB) {
        HRESULT hr = d->CreateStateBlock(D3DSBT_ALL, &g_fxSB);
        if (FAILED(hr)) { Log("post: CreateStateBlock 0x%08lx", (unsigned long)hr); return false; }
    }
    return true;
}

// One pass: copy the back buffer, draw it back through `ps` (constants c0 = 1/size, c1 = consts).
static void PostPass(IDirect3DDevice9* d, IDirect3DSurface9* bb, const D3DSURFACE_DESC& bd, IDirect3DPixelShader9* ps, const float* c1) {
    if (FAILED(d->StretchRect(bb, nullptr, g_fxSurf, nullptr, D3DTEXF_NONE))) return;
    d->SetPixelShader(ps);
    float c[8] = { 1.0f / bd.Width, 1.0f / bd.Height, (float)bd.Width, (float)bd.Height, c1[0], c1[1], c1[2], c1[3] };
    d->SetPixelShaderConstantF(0, c, 2);
    float w = (float)bd.Width - 0.5f, h = (float)bd.Height - 0.5f;
    struct V { float x, y, z, rhw, u, v; } q[4] = {
        { -0.5f, -0.5f, 0, 1, 0, 0 }, { w, -0.5f, 0, 1, 1, 0 }, { -0.5f, h, 0, 1, 0, 1 }, { w, h, 0, 1, 1, 1 } };
    if (SUCCEEDED(d->BeginScene())) {
        d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
        d->EndScene();
    }
}

static bool g_inPost;  // our own full-screen passes: never touched by HUD43 or MSAA

static void PostApply(IDirect3DDevice9* d) {
    if (!(g_fxaa || g_sharpen > 0.0f || GammaActive()) || g_fxBroken) return;
    struct Guard { Guard() { g_inPost = true; } ~Guard() { g_inPost = false; } } guard;
    if (!PostCreate(d)) { g_fxBroken = true; Log("post-processing disabled"); return; }
    IDirect3DSurface9 *bb = nullptr, *rt = nullptr, *ds = nullptr;
    if (FAILED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return;
    D3DSURFACE_DESC bd;
    bb->GetDesc(&bd);
    g_fxSB->Capture();
    d->GetRenderTarget(0, &rt);
    d->GetDepthStencilSurface(&ds);

    d->SetRenderTarget(0, bb);
    d->SetDepthStencilSurface(nullptr);
    D3DVIEWPORT9 vp = { 0, 0, bd.Width, bd.Height, 0.0f, 1.0f };
    o_SetViewport(d, &vp);
    d->SetRenderState(D3DRS_ZENABLE, FALSE);
    d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    d->SetRenderState(D3DRS_FOGENABLE, FALSE);
    d->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    d->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    d->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    d->SetVertexShader(nullptr);
    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    d->SetTexture(0, g_fxTex);
    o_SetSamplerState(d, 0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    o_SetSamplerState(d, 0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    o_SetSamplerState(d, 0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    o_SetSamplerState(d, 0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    o_SetSamplerState(d, 0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    o_SetSamplerState(d, 0, D3DSAMP_SRGBTEXTURE, FALSE);

    if (g_fxaa) { float k[4] = { g_fxaaSub, 0.125f, 0.0312f, 0 }; PostPass(d, bb, bd, g_fxaaPS, k); }
    if (g_sharpen > 0) { float k[4] = { g_sharpen, 0, 0, 0 }; PostPass(d, bb, bd, g_sharpPS, k); }
    if (GammaActive() && g_gammaPS && g_rampTex) {  // last, as the display would apply it
        d->SetTexture(1, g_rampTex);
        o_SetSamplerState(d, 1, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        o_SetSamplerState(d, 1, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        o_SetSamplerState(d, 1, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        o_SetSamplerState(d, 1, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        o_SetSamplerState(d, 1, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        o_SetSamplerState(d, 1, D3DSAMP_SRGBTEXTURE, FALSE);
        float k[4] = {};
        PostPass(d, bb, bd, g_gammaPS, k);
        d->SetTexture(1, nullptr);
    }

    d->SetTexture(0, nullptr);
    g_fxSB->Apply();
    d->SetRenderTarget(0, rt);
    d->SetDepthStencilSurface(ds);
    if (rt) rt->Release();
    if (ds) ds->Release();
    bb->Release();
}

// ---- MSAA on the game's render targets
// FSW draws its scene into its own screen-sized render-target textures (and composites them
// into the back buffer) with the device's auto depth buffer, so a multisampled back buffer is
// not enough and broke the menus (multisampled depth with plain targets). Instead every
// screen-sized render target (the game's 3 textures and the back buffer) gets a multisampled
// twin: when the game binds one, the twin is bound, with a multisampled twin of its depth buffer.
// The game keeps seeing its own surfaces (GetRenderTarget / GetDepthStencilSurface return them).
// A twin is resolved into the game's surface when the game reads it: SetTexture, StretchRect,
// GetRenderTargetData, and the back buffer before post-processing and Present. Plain (smaller)
// targets keep the real depth buffer. Depth clears are carried over to the other depth twin.
typedef HRESULT(STDMETHODCALLTYPE* PFN_SetRenderTarget)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*);
typedef HRESULT(STDMETHODCALLTYPE* PFN_GetRenderTarget)(IDirect3DDevice9*, DWORD, IDirect3DSurface9**);
typedef HRESULT(STDMETHODCALLTYPE* PFN_SetDepthStencilSurface)(IDirect3DDevice9*, IDirect3DSurface9*);
typedef HRESULT(STDMETHODCALLTYPE* PFN_GetDepthStencilSurface)(IDirect3DDevice9*, IDirect3DSurface9**);
typedef HRESULT(STDMETHODCALLTYPE* PFN_StretchRect)(IDirect3DDevice9*, IDirect3DSurface9*, const RECT*, IDirect3DSurface9*, const RECT*, D3DTEXTUREFILTERTYPE);
typedef HRESULT(STDMETHODCALLTYPE* PFN_GetRenderTargetData)(IDirect3DDevice9*, IDirect3DSurface9*, IDirect3DSurface9*);
typedef HRESULT(STDMETHODCALLTYPE* PFN_Clear)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD);
typedef HRESULT(STDMETHODCALLTYPE* PFN_SetTexture)(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9*);
static PFN_SetRenderTarget o_SetRenderTarget;
static PFN_GetRenderTarget o_GetRenderTarget;
static PFN_SetDepthStencilSurface o_SetDepthStencilSurface;
static PFN_GetDepthStencilSurface o_GetDepthStencilSurface;
static PFN_StretchRect o_StretchRect;
static PFN_GetRenderTargetData o_GetRenderTargetData;
static PFN_Clear o_Clear;
static PFN_SetTexture o_SetTexture;

static D3DMULTISAMPLE_TYPE g_msType = D3DMULTISAMPLE_NONE;  // in use (supported), or NONE
struct MsRT { IDirect3DSurface9* orig; IDirect3DBaseTexture9* tex; IDirect3DSurface9* ms; UINT w, h; D3DFORMAT f; bool dirty, stale; };
struct MsDS { IDirect3DSurface9* orig; IDirect3DSurface9* ms; UINT w, h; D3DFORMAT f; DWORD pend[2]; float pendZ[2]; DWORD pendS[2]; };  // pend[0]: real, [1]: twin
static MsRT g_msRT[16];
static int g_nMsRT;
static MsDS g_msDS[4];
static int g_nMsDS;
static IDirect3DSurface9* g_gameRT;  // what the game bound as render target 0 (AddRef'd)
static IDirect3DSurface9* g_gameDS;  // the game's depth buffer (AddRef'd)
static bool g_msBound;               // a multisampled twin is bound now
static struct { unsigned resolves, binds, fails, staleCopies; } g_msStats;
static bool MsOn() { return g_msType != D3DMULTISAMPLE_NONE && !g_inPost; }

static MsRT* MsFindRT(IDirect3DSurface9* s) {
    for (int i = 0; s && i < g_nMsRT; i++) if (g_msRT[i].orig == s) return &g_msRT[i];
    return nullptr;
}

// The twin of a screen-sized render target (created on first use); null if s does not qualify.
static MsRT* MsForRT(IDirect3DDevice9* d, IDirect3DSurface9* s) {
    if (!s) return nullptr;
    D3DSURFACE_DESC sd;
    if (FAILED(s->GetDesc(&sd)) || sd.MultiSampleType != D3DMULTISAMPLE_NONE || !(sd.Usage & D3DUSAGE_RENDERTARGET) ||
        sd.Width != g_bbW || sd.Height != g_bbH)
        return nullptr;
    MsRT* e = MsFindRT(s);
    if (e && e->w == sd.Width && e->h == sd.Height && e->f == sd.Format) return e;
    if (!e) {  // an address reused by a new surface also lands here (size/format changed)
        if (g_nMsRT == 16) { if (g_msRT[0].ms) g_msRT[0].ms->Release(); memmove(g_msRT, g_msRT + 1, 15 * sizeof *g_msRT); g_nMsRT--; }
        e = &g_msRT[g_nMsRT++];
    } else if (e->ms) e->ms->Release();
    *e = {};
    e->orig = s; e->w = sd.Width; e->h = sd.Height; e->f = sd.Format;
    IDirect3DTexture9* t = nullptr;
    if (SUCCEEDED(s->GetContainer(__uuidof(IDirect3DTexture9), (void**)&t)) && t) { e->tex = t; t->Release(); }
    HRESULT hr = o_CreateRenderTarget(d, sd.Width, sd.Height, sd.Format, g_msType, 0, FALSE, &e->ms, nullptr);
    if (FAILED(hr)) e->ms = nullptr;
    // the game's content goes into the twin (a texture may already hold something)
    HRESULT cp = e->ms ? o_StretchRect(d, s, nullptr, e->ms, nullptr, D3DTEXF_NONE) : E_FAIL;
    Log("MSAA x%d twin for %s %ux%u %s -> 0x%08lx (initial copy 0x%08lx)", g_msType, e->tex ? "texture" : "surface", sd.Width, sd.Height,
        FmtName(sd.Format), (unsigned long)hr, (unsigned long)cp);
    return e;
}

static MsDS* MsForDS(IDirect3DDevice9* d, IDirect3DSurface9* s) {
    if (!s) return nullptr;
    D3DSURFACE_DESC sd;
    if (FAILED(s->GetDesc(&sd)) || sd.MultiSampleType != D3DMULTISAMPLE_NONE) return nullptr;
    for (int i = 0; i < g_nMsDS; i++)
        if (g_msDS[i].orig == s && g_msDS[i].w == sd.Width && g_msDS[i].h == sd.Height && g_msDS[i].f == sd.Format) return &g_msDS[i];
    MsDS* e = nullptr;
    for (int i = 0; i < g_nMsDS; i++) if (g_msDS[i].orig == s) e = &g_msDS[i];
    if (!e) {
        if (g_nMsDS == 4) { if (g_msDS[0].ms) g_msDS[0].ms->Release(); memmove(g_msDS, g_msDS + 1, 3 * sizeof *g_msDS); g_nMsDS--; }
        e = &g_msDS[g_nMsDS++];
    } else if (e->ms) e->ms->Release();
    *e = {};
    e->orig = s; e->w = sd.Width; e->h = sd.Height; e->f = sd.Format;
    HRESULT hr = o_CreateDepthStencilSurface(d, sd.Width, sd.Height, sd.Format, g_msType, 0, FALSE, &e->ms, nullptr);
    if (FAILED(hr)) e->ms = nullptr;
    Log("MSAA x%d depth twin %ux%u %s -> 0x%08lx", g_msType, sd.Width, sd.Height, FmtName(sd.Format), (unsigned long)hr);
    return e;
}

static void MsResolve(IDirect3DDevice9* d, MsRT* e) {
    if (!e || !e->ms || !e->dirty) return;
    HRESULT hr = o_StretchRect(d, e->ms, nullptr, e->orig, nullptr, D3DTEXF_NONE);
    if (FAILED(hr) && g_msStats.fails++ < 10) Log("MSAA resolve failed 0x%08lx", (unsigned long)hr);
    g_msStats.resolves++;
    e->dirty = false;  // draws after this mark it again (MsTouch)
}

// A draw or clear into the bound twin: it needs a resolve before the game reads its surface.
static void MsTouch() {
    if (!g_msBound || !MsOn()) return;
    if (MsRT* e = MsFindRT(g_gameRT)) e->dirty = true;
}

// A depth clear done on one twin, owed to the other one (applied when that one gets bound).
static void MsPendingClear(IDirect3DDevice9* d, MsDS* z, int which) {
    if (!z || !z->pend[which]) return;
    D3DVIEWPORT9 vp, full = { 0, 0, z->w, z->h, 0.0f, 1.0f };
    IDirect3DSurface9* rt = nullptr;
    if (SUCCEEDED(o_GetRenderTarget(d, 0, &rt)) && rt) {
        D3DSURFACE_DESC rd;
        rt->GetDesc(&rd);
        rt->Release();
        full.Width = rd.Width < z->w ? rd.Width : z->w;
        full.Height = rd.Height < z->h ? rd.Height : z->h;
    }
    bool gotVp = SUCCEEDED(d->GetViewport(&vp));
    o_SetViewport(d, &full);
    o_Clear(d, 0, nullptr, z->pend[which], 0, z->pendZ[which], z->pendS[which]);
    if (gotVp) o_SetViewport(d, &vp);
    z->pend[which] = 0;
}

// Binds the depth buffer that goes with what is bound now (the twin with a multisampled target).
static HRESULT MsBindDepth(IDirect3DDevice9* d) {
    MsDS* z = g_gameDS ? MsForDS(d, g_gameDS) : nullptr;
    IDirect3DSurface9* ds = g_gameDS;
    if (g_msBound && g_gameDS) ds = z ? z->ms : nullptr;
    HRESULT hr = o_SetDepthStencilSurface(d, ds);
    MsPendingClear(d, z, g_msBound ? 1 : 0);
    return hr;
}

static HRESULT MsBind(IDirect3DDevice9* d) {
    MsRT* e = MsForRT(d, g_gameRT);
    bool ms = e && e->ms;
    if (ms && g_gameDS) { MsDS* z = MsForDS(d, g_gameDS); ms = z && z->ms; }  // no depth twin: stay plain
    if (ms && e->stale) {  // the game copied into its surface: bring the twin up to date
        HRESULT hr = o_StretchRect(d, e->orig, nullptr, e->ms, nullptr, D3DTEXF_NONE);
        if (FAILED(hr) && g_msStats.fails++ < 10) Log("MSAA twin update failed 0x%08lx", (unsigned long)hr);
        g_msStats.staleCopies++;
        e->stale = false;
    }
    HRESULT hr = o_SetRenderTarget(d, 0, ms ? e->ms : g_gameRT);
    if (FAILED(hr)) return hr;
    if (ms) { e->dirty = true; g_msStats.binds++; }
    g_msBound = ms;
    MsBindDepth(d);
    return hr;
}

static void MsReleaseAll() {
    for (int i = 0; i < g_nMsRT; i++) if (g_msRT[i].ms) g_msRT[i].ms->Release();
    for (int i = 0; i < g_nMsDS; i++) if (g_msDS[i].ms) g_msDS[i].ms->Release();
    g_nMsRT = g_nMsDS = 0;
    if (g_gameRT) g_gameRT->Release();
    if (g_gameDS) g_gameDS->Release();
    g_gameRT = g_gameDS = nullptr;
    g_msBound = false;
}

// After CreateDevice / Reset: the device has the back buffer and the auto depth buffer bound.
static void MsStart(IDirect3DDevice9* d) {
    if (g_msType == D3DMULTISAMPLE_NONE) return;
    MsReleaseAll();
    o_GetRenderTarget(d, 0, &g_gameRT);
    if (FAILED(o_GetDepthStencilSurface(d, &g_gameDS))) g_gameDS = nullptr;
    MsBind(d);
}

static void MsPickType(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, const D3DPRESENT_PARAMETERS* p) {
    g_msType = D3DMULTISAMPLE_NONE;
    if (g_msaa < 2) return;
    D3DMULTISAMPLE_TYPE ms = (D3DMULTISAMPLE_TYPE)g_msaa;
    DWORD q = 0;
    D3DFORMAT cf = p->BackBufferFormat == D3DFMT_UNKNOWN ? D3DFMT_X8R8G8B8 : p->BackBufferFormat;
    HRESULT a = d3d->CheckDeviceMultiSampleType(adapter, type, cf, p->Windowed, ms, &q);
    HRESULT b = p->EnableAutoDepthStencil ? d3d->CheckDeviceMultiSampleType(adapter, type, p->AutoDepthStencilFormat, p->Windowed, ms, &q) : S_OK;
    if (SUCCEEDED(a) && SUCCEEDED(b)) g_msType = ms;
    Log("MSAA x%d on the game's screen-sized render targets: %s (0x%08lx / 0x%08lx)", g_msaa, g_msType ? "on" : "not supported, off", (unsigned long)a, (unsigned long)b);
}

static void TraceSurf(const char* what, IDirect3DSurface9* s);
static bool g_trace;

static HRESULT STDMETHODCALLTYPE H_SetRenderTarget(IDirect3DDevice9* d, DWORD i, IDirect3DSurface9* s) {
    if (g_trace) TraceSurf(i ? "SetRenderTarget(>0)" : "SetRenderTarget", s);
    if (i || !MsOn() || !s) return o_SetRenderTarget(d, i, s);
    if (g_gameRT != s) {  // leaving a target: its content goes into the game's surface now
        MsRT* prev = MsFindRT(g_gameRT);
        if (prev && g_msBound) { g_msBound = false; MsResolve(d, prev); }
    }
    s->AddRef();
    if (g_gameRT) g_gameRT->Release();
    g_gameRT = s;
    return MsBind(d);
}
static HRESULT STDMETHODCALLTYPE H_GetRenderTarget(IDirect3DDevice9* d, DWORD i, IDirect3DSurface9** out) {
    if (i || !MsOn() || !g_gameRT || !out) return o_GetRenderTarget(d, i, out);
    g_gameRT->AddRef();
    *out = g_gameRT;
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE H_SetDepthStencilSurface(IDirect3DDevice9* d, IDirect3DSurface9* s) {
    if (g_trace) TraceSurf("SetDepthStencil", s);
    if (!MsOn()) return o_SetDepthStencilSurface(d, s);
    if (s) s->AddRef();
    if (g_gameDS) g_gameDS->Release();
    g_gameDS = s;
    if (g_msBound && s) {
        MsDS* z = MsForDS(d, s);
        if (!z || !z->ms) {  // no twin for this depth buffer: go back to the plain target
            D3DVIEWPORT9 vp;
            bool gotVp = SUCCEEDED(d->GetViewport(&vp));
            o_SetRenderTarget(d, 0, g_gameRT);
            if (gotVp) o_SetViewport(d, &vp);
            g_msBound = false;
        }
    }
    return MsBindDepth(d);
}
static HRESULT STDMETHODCALLTYPE H_GetDepthStencilSurface(IDirect3DDevice9* d, IDirect3DSurface9** out) {
    if (!MsOn() || !out) return o_GetDepthStencilSurface(d, out);
    *out = g_gameDS;
    if (!g_gameDS) return D3DERR_NOTFOUND;
    g_gameDS->AddRef();
    return D3D_OK;
}
static HRESULT STDMETHODCALLTYPE H_StretchRect(IDirect3DDevice9* d, IDirect3DSurface9* src, const RECT* sr, IDirect3DSurface9* dst, const RECT* dr, D3DTEXTUREFILTERTYPE f) {
    if (g_trace) { TraceSurf("StretchRect from", src); TraceSurf("  to", dst); }
    if (!MsOn()) return o_StretchRect(d, src, sr, dst, dr, f);
    MsResolve(d, MsFindRT(src));
    HRESULT hr = o_StretchRect(d, src, sr, dst, dr, f);
    MsRT* e = MsFindRT(dst);
    if (SUCCEEDED(hr) && e && e->ms) {
        e->stale = true;  // the twin no longer has the latest content
        if (g_msBound && e->orig == g_gameRT) MsBind(d);  // bound now: update it at once
    }
    return hr;
}
static HRESULT STDMETHODCALLTYPE H_GetRenderTargetData(IDirect3DDevice9* d, IDirect3DSurface9* src, IDirect3DSurface9* dst) {
    if (MsOn()) MsResolve(d, MsFindRT(src));
    return o_GetRenderTargetData(d, src, dst);
}
static HRESULT STDMETHODCALLTYPE H_Clear(IDirect3DDevice9* d, DWORD n, const D3DRECT* r, DWORD flags, D3DCOLOR c, float z, DWORD s) {
    if (g_trace) { TraceSurf("Clear on", g_gameRT); Log("  flags 0x%lx rects %lu", flags, n); }
    HRESULT hr = o_Clear(d, n, r, flags, c, z, s);
    if (flags & D3DCLEAR_TARGET) MsTouch();
    DWORD zs = flags & (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL);
    if (MsOn() && zs && !n && g_gameDS) {
        for (int i = 0; i < g_nMsDS; i++)
            if (g_msDS[i].orig == g_gameDS) {
                int other = g_msBound ? 0 : 1;
                g_msDS[i].pend[other] |= zs;
                g_msDS[i].pendZ[other] = z;
                g_msDS[i].pendS[other] = s;
                g_msDS[i].pend[1 - other] = 0;  // just cleared
            }
    }
    return hr;
}
static void TwinFlush(IDirect3DBaseTexture9* real);  // flip model: pending twin -> texture copies
static void ApplyLodBias(IDirect3DDevice9* d);

// Mip filter: the game's MIPFILTER per sampler (NONE after CreateDevice / Reset) and the textures
// bound to stages 0..15 (not referenced: only compared and asked for their level count while bound).
// With GraphicsLog=1 every draw counts, per stage 0..3 with a texture, which mip filter the game
// asked for and whether the texture has mip levels (logged every 30 s). Measured 2026-12-08: the game
// uses LINEAR (trilinear) on every mipmapped texture, never POINT, so a Trilinear option was dropped.
static DWORD g_gameMip[16];
static IDirect3DBaseTexture9* g_boundTex[16];
static unsigned g_mipStats[3][2];  // [NONE, POINT, LINEAR][texture without / with mip levels]
static void MipReset() {
    for (int i = 0; i < 16; i++) g_gameMip[i] = D3DTEXF_NONE, g_boundTex[i] = nullptr;
}
static void MipCount() {
    if (!g_logResources || g_inPost) return;
    for (int i = 0; i < 4; i++) {
        IDirect3DBaseTexture9* t = g_boundTex[i];
        if (!t) continue;
        DWORD f = g_gameMip[i] > 2 ? 2 : g_gameMip[i];
        g_mipStats[f][t->GetLevelCount() > 1]++;
    }
}
static void MipStats() {
    if (!g_logResources) return;
    static DWORD last;
    DWORD now = GetTickCount();
    if (now - last < 30000) return;
    last = now;
    Log("mip filter 30s (game's choice, stage 0..3 textures without / with mip levels): NONE %u / %u, POINT %u / %u, LINEAR %u / %u",
        g_mipStats[0][0], g_mipStats[0][1], g_mipStats[1][0], g_mipStats[1][1], g_mipStats[2][0], g_mipStats[2][1]);
    memset(g_mipStats, 0, sizeof g_mipStats);
}

static HRESULT STDMETHODCALLTYPE H_SetTexture(IDirect3DDevice9* d, DWORD st, IDirect3DBaseTexture9* t) {
    if (st < 16 && !g_inPost) g_boundTex[st] = t;
    if (t && g_exDevice) TwinFlush(t);
    if (t && MsOn())
        for (int i = 0; i < g_nMsRT; i++)
            if (g_msRT[i].tex == t) { MsResolve(d, &g_msRT[i]); break; }
    return o_SetTexture(d, st, t);
}

// Present: the back buffer's twin goes into the real back buffer first.
static void MsBeforePresent(IDirect3DDevice9* d) {
    if (g_msType == D3DMULTISAMPLE_NONE) return;
    IDirect3DSurface9* bb = nullptr;
    if (SUCCEEDED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb) {
        MsResolve(d, MsFindRT(bb));
        bb->Release();
    }
    static unsigned frames;
    if (++frames % 2000 == 0)
        Log("MSAA: %u twins, %u depth twins; last 2000 frames: %u binds, %u resolves, %u twin updates, %u failures", g_nMsRT, g_nMsDS,
            g_msStats.binds, g_msStats.resolves, g_msStats.staleCopies, g_msStats.fails),
        g_msStats = {};
}

// ---- hooks
static void HookDevice(IDirect3DDevice9* dev);
static void RefreshBackBuffer(IDirect3DDevice9* d);
static void TrackTexture(IDirect3DBaseTexture9* t, bool renderTarget);
static void Hud43Stats();
static void BloomStats();
static void DiagStats();
static void HeatStats();
static void HeatRelease();
static void BloomRelease();
static void TraceEndFrame(IDirect3DDevice9* d);
static void TraceHotkey();
static int g_logCount;
static bool CanLog() { return g_logResources && g_logCount < 300; }

static HRESULT STDMETHODCALLTYPE H_Present(IDirect3DDevice9* d, const RECT* s, const RECT* r, HWND w, const RGNDATA* g) {
    if (g_exDevice) TwinFlush(nullptr);
    LONGLONG tIn = Qpc();
    if (g_presentOut) g_perf.game += tIn - g_presentOut;
    MsBeforePresent(d);
    TraceEndFrame(d);
    PostApply(d);
    ClipCursorToGame();
    FrameLimit();
    LONGLONG tPre = Qpc();
    g_perf.atPresent += tPre - tIn;
    HRESULT hr = o_Present(d, s, r, w, g);
    g_perf.present += Qpc() - tPre;
    if (g_exDevice && (hr == S_PRESENT_OCCLUDED || hr == S_PRESENT_MODE_CHANGED)) hr = D3D_OK;  // Ex status codes the game never knew
    HookDevice(d);
    RefreshBackBuffer(d);
    ApplyAspect();
    CountFrame();
    Hud43Stats();
    BloomStats();
    DiagStats();
    HeatStats();
    MipStats();
    TraceHotkey();
    static HRESULT last = S_OK;
    if (hr != last) { Log("Present -> 0x%08lx", (unsigned long)hr); last = hr; }
    g_presentOut = Qpc();
    return hr;
}

static HRESULT STDMETHODCALLTYPE H_Reset(IDirect3DDevice9* d, D3DPRESENT_PARAMETERS* p) {
    if (g_exDevice) TwinFlush(nullptr);
    LogPP("Reset (game)", p);
    D3DPRESENT_PARAMETERS mine = *p;
    IDirect3D9* d3d = nullptr;
    d->GetDirect3D(&d3d);
    D3DDEVICE_CREATION_PARAMETERS cp = {};
    d->GetCreationParameters(&cp);
    ApplyPP(d3d, cp.AdapterOrdinal, cp.DeviceType, &mine);
    if (d3d) MsPickType(d3d, cp.AdapterOrdinal, cp.DeviceType, &mine);
    if (d3d) d3d->Release();
    LogPP("Reset (used)", &mine);
    FxaaRelease();  // D3DPOOL_DEFAULT resources must be gone before Reset
    HeatRelease();
    BloomRelease();
    MsReleaseAll();  // the twins too, and our references to the game's surfaces
    HRESULT hr = o_Reset(d, &mine);
    Log("Reset -> 0x%08lx", (unsigned long)hr);
    if (SUCCEEDED(hr)) { g_bbW = mine.BackBufferWidth; g_bbH = mine.BackBufferHeight; }
    HookDevice(d);
    RefreshBackBuffer(d);
    if (SUCCEEDED(hr)) MsStart(d), MipReset(), ApplyLodBias(d);
    return hr;
}

// The game turns D3DRS_MULTISAMPLEANTIALIAS off (it never expected multisampling), which makes
// every sample of a pixel take the same value: the MSAA twins then give no anti-aliasing at all
// (measured with the frame trace: 0 on every pass). With MSAA on it is kept on; on targets that
// are not multisampled it has no effect.
typedef HRESULT(STDMETHODCALLTYPE* PFN_SetRenderState)(IDirect3DDevice9*, D3DRENDERSTATETYPE, DWORD);
static PFN_SetRenderState o_SetRenderState;
static HRESULT STDMETHODCALLTYPE H_SetRenderState(IDirect3DDevice9* d, D3DRENDERSTATETYPE s, DWORD v) {
    if (s == D3DRS_MULTISAMPLEANTIALIAS && g_msType != D3DMULTISAMPLE_NONE && !v) {
        static bool logged;
        if (!logged) { logged = true; Log("MSAA: the game turns MULTISAMPLEANTIALIAS off, kept on"); }
        v = TRUE;
    }
    return o_SetRenderState(d, s, v);
}

// LodBias: D3DSAMP_MIPMAPLODBIAS (a float in a DWORD) is the game's value plus ours. The game's
// value is remembered per sampler (0 until it sets one); ours is applied to all samplers after
// CreateDevice and Reset (which put sampler states back to their defaults).
static float g_gameLodBias[16];
static DWORD LodBiasValue(DWORD s) {
    float b = (s < 16 ? g_gameLodBias[s] : 0.0f) + g_lodBias;
    return *(DWORD*)&b;
}
static void ApplyLodBias(IDirect3DDevice9* d) {
    if (g_lodBias == 0.0f) return;
    for (DWORD s = 0; s < 16; s++) g_gameLodBias[s] = 0.0f, o_SetSamplerState(d, s, D3DSAMP_MIPMAPLODBIAS, LodBiasValue(s));
    Log("LodBias %.2f applied to samplers 0..15", g_lodBias);
}
typedef void(STDMETHODCALLTYPE* PFN_SetGammaRamp)(IDirect3DDevice9*, UINT, DWORD, const D3DGAMMARAMP*);
static PFN_SetGammaRamp o_SetGammaRamp;
static void STDMETHODCALLTYPE H_SetGammaRamp(IDirect3DDevice9* d, UINT sc, DWORD fl, const D3DGAMMARAMP* r) {
    if (r && sc == 0) {
        bool same = g_rampSet && !memcmp(&g_ramp, r, sizeof g_ramp);
        g_ramp = *r;
        g_rampSet = true;
        g_rampDirty = true;
        g_rampIdentity = true;
        for (int i = 0; i < 256 && g_rampIdentity; i++) {
            int v = i * 257;
            if (abs(r->red[i] - v) > 64 || abs(r->green[i] - v) > 64 || abs(r->blue[i] - v) > 64) g_rampIdentity = false;
        }
        static int logged;
        if (!same && logged++ < 20)
            Log("gamma: the game sets the ramp (flags %lu): R at 0/32/64/128/192/255 = %u %u %u %u %u %u, G128 %u B128 %u%s%s", (unsigned long)fl,
                r->red[0], r->red[32], r->red[64], r->red[128], r->red[192], r->red[255], r->green[128], r->blue[128],
                g_rampIdentity ? " (identity)" : "", GammaActive() ? ", drawn by the proxy (windowed device)" : "");
    }
    o_SetGammaRamp(d, sc, fl, r);
}

static HRESULT STDMETHODCALLTYPE H_SetSamplerState(IDirect3DDevice9* d, DWORD s, D3DSAMPLERSTATETYPE t, DWORD v) {
    if (t == D3DSAMP_MIPFILTER) {
        if (s < 16) g_gameMip[s] = v;

    }
    if (t == D3DSAMP_MIPMAPLODBIAS && g_lodBias != 0.0f) {
        static int logged;
        if (logged++ < 5) Log("LodBias: the game sets sampler %lu bias %.2f", (unsigned long)s, *(float*)&v);
        if (s < 16) g_gameLodBias[s] = *(float*)&v;
        v = LodBiasValue(s);
    }
    if (g_aniso >= 2) {
        if (t == D3DSAMP_MINFILTER && v == D3DTEXF_LINEAR) {
            o_SetSamplerState(d, s, D3DSAMP_MAXANISOTROPY, (DWORD)g_aniso);
            v = D3DTEXF_ANISOTROPIC;
        } else if (t == D3DSAMP_MAXANISOTROPY) {
            v = (DWORD)g_aniso;
        }
    }
    return o_SetSamplerState(d, s, t, v);
}

// ---- D3D9Ex resources (FlipModel=1): no MANAGED pool on an Ex device.
// A MANAGED texture (2D, cube, volume) becomes a DEFAULT one plus a SYSTEMMEM twin of the same
// shape, kept as private data of the real texture (the runtime releases it with the texture).
// The game's locks go to the twin; each unlock copies the dirty part into the real texture with
// UpdateTexture. GetSurfaceLevel of such a texture hands out the twin's surface, whose unlock
// does the same. MANAGED vertex/index buffers simply become DEFAULT (still lockable).
// {5F3A2C61-8C1B-4E0E-9B7A-2D4E6F8A1C01}: the twin, on the real texture (IUnknown, ref held)
static const GUID kTwinGuid = { 0x5f3a2c61, 0x8c1b, 0x4e0e, { 0x9b, 0x7a, 0x2d, 0x4e, 0x6f, 0x8a, 0x1c, 0x01 } };
// {5F3A2C61-8C1B-4E0E-9B7A-2D4E6F8A1C02}: the real texture, on the twin (raw pointer, no ref)
static const GUID kRealGuid = { 0x5f3a2c61, 0x8c1b, 0x4e0e, { 0x9b, 0x7a, 0x2d, 0x4e, 0x6f, 0x8a, 0x1c, 0x02 } };
static struct { unsigned textures, updates, fails; } g_exStats;

template <class T> static T* TwinOf(IDirect3DResource9* r) {
    T* tw = nullptr;
    DWORD n = sizeof tw;
    if (FAILED(r->GetPrivateData(kTwinGuid, &tw, &n)) || n != sizeof tw) return nullptr;
    return tw;  // GetPrivateData AddRefs an IUnknown: the caller releases it
}
static void TwinAttach(IDirect3DResource9* real, IDirect3DBaseTexture9* twin) {
    real->SetPrivateData(kTwinGuid, twin, sizeof(IUnknown*), D3DSPD_IUNKNOWN);  // AddRefs the twin
    twin->SetPrivateData(kRealGuid, &real, sizeof real, 0);
    twin->Release();  // the real texture's private data keeps it alive
    g_exStats.textures++;
}
// Dirty regions are recorded for level 0 only, and UpdateTexture copies the matching part of every
// level: the game fills level 0, then each mip level. So a twin is marked wholly dirty when a mip
// level (or a surface, a cube face, a volume) is unlocked, and the copy into the real texture waits
// until the texture is bound (SetTexture) or the frame ends: one UpdateTexture per filled texture,
// after all its levels are in. Pending entries hold a reference on both textures.
static std::unordered_map<IDirect3DBaseTexture9*, IDirect3DBaseTexture9*> g_twinPending;  // real -> twin

static void TwinFlushOne(std::unordered_map<IDirect3DBaseTexture9*, IDirect3DBaseTexture9*>::iterator it) {
    IDirect3DBaseTexture9 *real = it->first, *twin = it->second;
    g_twinPending.erase(it);
    IDirect3DDevice9* d = nullptr;
    if (SUCCEEDED(real->GetDevice(&d)) && d) {
        HRESULT hr = d->UpdateTexture(twin, real);
        d->Release();
        g_exStats.updates++;
        if (FAILED(hr) && g_exStats.fails++ < 10) Log("flip model: UpdateTexture failed 0x%08lx", (unsigned long)hr);
    }
    twin->Release();
    real->Release();
}
static void TwinFlush(IDirect3DBaseTexture9* real) {
    if (g_twinPending.empty()) return;
    if (!real) { while (!g_twinPending.empty()) TwinFlushOne(g_twinPending.begin()); return; }
    auto it = g_twinPending.find(real);
    if (it != g_twinPending.end()) TwinFlushOne(it);
}
static void TwinUpdate(IDirect3DBaseTexture9* twin, IDirect3DBaseTexture9* real) {
    if (g_twinPending.count(real)) return;
    real->AddRef();
    twin->AddRef();
    g_twinPending[real] = twin;
}

typedef HRESULT(STDMETHODCALLTYPE* PFN_TexLockRect)(IDirect3DTexture9*, UINT, D3DLOCKED_RECT*, const RECT*, DWORD);
typedef HRESULT(STDMETHODCALLTYPE* PFN_TexUnlockRect)(IDirect3DTexture9*, UINT);
typedef HRESULT(STDMETHODCALLTYPE* PFN_TexGetSurfaceLevel)(IDirect3DTexture9*, UINT, IDirect3DSurface9**);
typedef HRESULT(STDMETHODCALLTYPE* PFN_TexAddDirtyRect)(IDirect3DTexture9*, const RECT*);
typedef HRESULT(STDMETHODCALLTYPE* PFN_CubeLockRect)(IDirect3DCubeTexture9*, D3DCUBEMAP_FACES, UINT, D3DLOCKED_RECT*, const RECT*, DWORD);
typedef HRESULT(STDMETHODCALLTYPE* PFN_CubeUnlockRect)(IDirect3DCubeTexture9*, D3DCUBEMAP_FACES, UINT);
typedef HRESULT(STDMETHODCALLTYPE* PFN_VolLockBox)(IDirect3DVolumeTexture9*, UINT, D3DLOCKED_BOX*, const D3DBOX*, DWORD);
typedef HRESULT(STDMETHODCALLTYPE* PFN_VolUnlockBox)(IDirect3DVolumeTexture9*, UINT);
typedef HRESULT(STDMETHODCALLTYPE* PFN_SurfUnlockRect)(IDirect3DSurface9*);
static PFN_TexLockRect o_TexLockRect;
static PFN_TexUnlockRect o_TexUnlockRect;
static PFN_TexGetSurfaceLevel o_TexGetSurfaceLevel;
static PFN_TexAddDirtyRect o_TexAddDirtyRect;
static PFN_CubeLockRect o_CubeLockRect;
static PFN_CubeUnlockRect o_CubeUnlockRect;
static PFN_VolLockBox o_VolLockBox;
static PFN_VolUnlockBox o_VolUnlockBox;
static PFN_SurfUnlockRect o_SurfUnlockRect;

static HRESULT STDMETHODCALLTYPE H_TexLockRect(IDirect3DTexture9* t, UINT lv, D3DLOCKED_RECT* lr, const RECT* r, DWORD fl) {
    D3DSURFACE_DESC sd;
    if (g_logResources && SUCCEEDED(t->GetLevelDesc(lv, &sd)) && (unsigned)sd.Pool < 4) g_census.locks[sd.Pool]++;
    if (g_exDevice)
        if (IDirect3DTexture9* tw = TwinOf<IDirect3DTexture9>(t)) {
            HRESULT hr = o_TexLockRect(tw, lv, lr, r, fl & ~D3DLOCK_NO_DIRTY_UPDATE);
            tw->Release();
            return hr;
        }
    return o_TexLockRect(t, lv, lr, r, fl);
}
static HRESULT STDMETHODCALLTYPE H_TexUnlockRect(IDirect3DTexture9* t, UINT lv) {
    if (g_exDevice)
        if (IDirect3DTexture9* tw = TwinOf<IDirect3DTexture9>(t)) {
            HRESULT hr = o_TexUnlockRect(tw, lv);
            o_TexAddDirtyRect(tw, nullptr);  // mip levels: dirty regions are tracked on level 0 only
            TwinUpdate(tw, t);
            tw->Release();
            return hr;
        }
    return o_TexUnlockRect(t, lv);
}
static HRESULT STDMETHODCALLTYPE H_TexAddDirtyRect(IDirect3DTexture9* t, const RECT* r) {
    if (g_exDevice)
        if (IDirect3DTexture9* tw = TwinOf<IDirect3DTexture9>(t)) {
            HRESULT hr = o_TexAddDirtyRect(tw, r);
            TwinUpdate(tw, t);
            tw->Release();
            return hr;
        }
    return o_TexAddDirtyRect(t, r);
}
static HRESULT STDMETHODCALLTYPE H_SurfUnlockRect(IDirect3DSurface9* s) {
    HRESULT hr = o_SurfUnlockRect(s);
    if (!g_exDevice) return hr;
    IDirect3DTexture9* tw = nullptr;
    if (SUCCEEDED(s->GetContainer(__uuidof(IDirect3DTexture9), (void**)&tw)) && tw) {
        IDirect3DTexture9* real = nullptr;
        DWORD n = sizeof real;
        if (SUCCEEDED(tw->GetPrivateData(kRealGuid, &real, &n)) && n == sizeof real && real) { o_TexAddDirtyRect(tw, nullptr); TwinUpdate(tw, real); }
        tw->Release();
    }
    return hr;
}
static HRESULT STDMETHODCALLTYPE H_TexGetSurfaceLevel(IDirect3DTexture9* t, UINT lv, IDirect3DSurface9** s) {
    if (g_exDevice)
        if (IDirect3DTexture9* tw = TwinOf<IDirect3DTexture9>(t)) {
            HRESULT hr = o_TexGetSurfaceLevel(tw, lv, s);
            tw->Release();
            if (SUCCEEDED(hr) && s && *s) {
                void** vt = *(void***)*s;
                if (vt[14] != (void*)H_SurfUnlockRect) o_SurfUnlockRect = (PFN_SurfUnlockRect)Patch(vt, 14, (void*)H_SurfUnlockRect);
                static bool logged;
                if (!logged) { logged = true; Log("flip model: the game asks for surfaces of its textures (twin surfaces handed out)"); }
            }
            return hr;
        }
    return o_TexGetSurfaceLevel(t, lv, s);
}
static HRESULT STDMETHODCALLTYPE H_CubeLockRect(IDirect3DCubeTexture9* t, D3DCUBEMAP_FACES f, UINT lv, D3DLOCKED_RECT* lr, const RECT* r, DWORD fl) {
    if (g_exDevice)
        if (IDirect3DCubeTexture9* tw = TwinOf<IDirect3DCubeTexture9>(t)) {
            HRESULT hr = o_CubeLockRect(tw, f, lv, lr, r, fl & ~D3DLOCK_NO_DIRTY_UPDATE);
            tw->Release();
            return hr;
        }
    return o_CubeLockRect(t, f, lv, lr, r, fl);
}
static HRESULT STDMETHODCALLTYPE H_CubeUnlockRect(IDirect3DCubeTexture9* t, D3DCUBEMAP_FACES f, UINT lv) {
    if (g_exDevice)
        if (IDirect3DCubeTexture9* tw = TwinOf<IDirect3DCubeTexture9>(t)) {
            HRESULT hr = o_CubeUnlockRect(tw, f, lv);
            tw->AddDirtyRect(f, nullptr);
            TwinUpdate(tw, t);
            tw->Release();
            return hr;
        }
    return o_CubeUnlockRect(t, f, lv);
}
static HRESULT STDMETHODCALLTYPE H_VolLockBox(IDirect3DVolumeTexture9* t, UINT lv, D3DLOCKED_BOX* lb, const D3DBOX* b, DWORD fl) {
    if (g_exDevice)
        if (IDirect3DVolumeTexture9* tw = TwinOf<IDirect3DVolumeTexture9>(t)) {
            HRESULT hr = o_VolLockBox(tw, lv, lb, b, fl & ~D3DLOCK_NO_DIRTY_UPDATE);
            tw->Release();
            return hr;
        }
    return o_VolLockBox(t, lv, lb, b, fl);
}
static HRESULT STDMETHODCALLTYPE H_VolUnlockBox(IDirect3DVolumeTexture9* t, UINT lv) {
    if (g_exDevice)
        if (IDirect3DVolumeTexture9* tw = TwinOf<IDirect3DVolumeTexture9>(t)) {
            HRESULT hr = o_VolUnlockBox(tw, lv);
            tw->AddDirtyBox(nullptr);
            TwinUpdate(tw, t);
            tw->Release();
            return hr;
        }
    return o_VolUnlockBox(t, lv);
}
static void HookTextureVt(IDirect3DTexture9* t) {
    void** vt = *(void***)t;
    if (vt[19] == (void*)H_TexLockRect) return;
    o_TexGetSurfaceLevel = (PFN_TexGetSurfaceLevel)Patch(vt, 18, (void*)H_TexGetSurfaceLevel);
    o_TexLockRect = (PFN_TexLockRect)Patch(vt, 19, (void*)H_TexLockRect);
    o_TexUnlockRect = (PFN_TexUnlockRect)Patch(vt, 20, (void*)H_TexUnlockRect);
    o_TexAddDirtyRect = (PFN_TexAddDirtyRect)Patch(vt, 21, (void*)H_TexAddDirtyRect);
}
typedef HRESULT(STDMETHODCALLTYPE* PFN_CreateVolumeTexture)(IDirect3DDevice9*, UINT, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DVolumeTexture9**, HANDLE*);
typedef HRESULT(STDMETHODCALLTYPE* PFN_CreateCubeTexture)(IDirect3DDevice9*, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DCubeTexture9**, HANDLE*);
typedef HRESULT(STDMETHODCALLTYPE* PFN_CreateIndexBuffer)(IDirect3DDevice9*, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DIndexBuffer9**, HANDLE*);
typedef HRESULT(STDMETHODCALLTYPE* PFN_CreateOffscreenPlainSurface)(IDirect3DDevice9*, UINT, UINT, D3DFORMAT, D3DPOOL, IDirect3DSurface9**, HANDLE*);
static PFN_CreateVolumeTexture o_CreateVolumeTexture;
static PFN_CreateCubeTexture o_CreateCubeTexture;
static PFN_CreateIndexBuffer o_CreateIndexBuffer;
static PFN_CreateOffscreenPlainSurface o_CreateOffscreenPlainSurface;
static HRESULT STDMETHODCALLTYPE H_CreateVolumeTexture(IDirect3DDevice9* d, UINT w, UINT h, UINT dp, UINT lv, DWORD usage, D3DFORMAT f, D3DPOOL pool, IDirect3DVolumeTexture9** t, HANDLE* sh) {
    Census(2, pool, usage);
    if (!g_exDevice || pool != D3DPOOL_MANAGED) return o_CreateVolumeTexture(d, w, h, dp, lv, usage, f, pool, t, sh);
    HRESULT hr = o_CreateVolumeTexture(d, w, h, dp, lv, usage, f, D3DPOOL_DEFAULT, t, sh);
    if (FAILED(hr) || !t || !*t) return hr;
    IDirect3DVolumeTexture9* tw = nullptr;
    if (FAILED(o_CreateVolumeTexture(d, w, h, dp, (*t)->GetLevelCount(), 0, f, D3DPOOL_SYSTEMMEM, &tw, nullptr))) { (*t)->Release(); *t = nullptr; return E_OUTOFMEMORY; }
    TwinAttach(*t, tw);
    void** vt = *(void***)*t;
    if (vt[19] != (void*)H_VolLockBox) {
        o_VolLockBox = (PFN_VolLockBox)Patch(vt, 19, (void*)H_VolLockBox);
        o_VolUnlockBox = (PFN_VolUnlockBox)Patch(vt, 20, (void*)H_VolUnlockBox);
    }
    return hr;
}
static HRESULT STDMETHODCALLTYPE H_CreateCubeTexture(IDirect3DDevice9* d, UINT e, UINT lv, DWORD usage, D3DFORMAT f, D3DPOOL pool, IDirect3DCubeTexture9** t, HANDLE* sh) {
    Census(1, pool, usage);
    if (!g_exDevice || pool != D3DPOOL_MANAGED) return o_CreateCubeTexture(d, e, lv, usage, f, pool, t, sh);
    HRESULT hr = o_CreateCubeTexture(d, e, lv, usage, f, D3DPOOL_DEFAULT, t, sh);
    if (FAILED(hr) || !t || !*t) return hr;
    IDirect3DCubeTexture9* tw = nullptr;
    UINT twLv = (usage & D3DUSAGE_AUTOGENMIPMAP) ? 1 : (*t)->GetLevelCount();
    if (FAILED(o_CreateCubeTexture(d, e, twLv, 0, f, D3DPOOL_SYSTEMMEM, &tw, nullptr))) { (*t)->Release(); *t = nullptr; return E_OUTOFMEMORY; }
    TwinAttach(*t, tw);
    void** vt = *(void***)*t;
    if (vt[19] != (void*)H_CubeLockRect) {
        o_CubeLockRect = (PFN_CubeLockRect)Patch(vt, 19, (void*)H_CubeLockRect);
        o_CubeUnlockRect = (PFN_CubeUnlockRect)Patch(vt, 20, (void*)H_CubeUnlockRect);
    }
    return hr;
}
static HRESULT STDMETHODCALLTYPE H_CreateIndexBuffer(IDirect3DDevice9* d, UINT len, DWORD usage, D3DFORMAT f, D3DPOOL pool, IDirect3DIndexBuffer9** ib, HANDLE* sh) {
    Census(4, pool, usage);
    if (g_exDevice && pool == D3DPOOL_MANAGED) pool = D3DPOOL_DEFAULT;
    return o_CreateIndexBuffer(d, len, usage, f, pool, ib, sh);
}
static HRESULT STDMETHODCALLTYPE H_CreateOffscreenPlainSurface(IDirect3DDevice9* d, UINT w, UINT h, D3DFORMAT f, D3DPOOL pool, IDirect3DSurface9** s, HANDLE* sh) {
    if (!g_trace) Census(5, pool, 0);
    return o_CreateOffscreenPlainSurface(d, w, h, f, pool, s, sh);
}

// ---- Bloom resolution (BloomResolution=2/3)
// The game's bloom works on two render-target textures of 0.33 x the screen (844x475 at 2560x1440):
// BloomBlt (one bilinear tap of the scene), 8 x BloomBlur (4 diagonal taps at +-1 texel, offsets in
// vertex shader c0..c3 = +-1/844, +-1/475, weight 0.26 each), BloomFinal (stretched over the scene).
// Its quads are in clip space, so only the two textures, the viewport (the game sets 844x475) and
// the blur depend on the size. With factor k the textures are created k times larger, the viewport
// follows, and each blur pass becomes k*k passes of +-1 new texel (same spread: variance k*k new
// texels = 1 old texel squared, same total gain 1.04 per game pass) through our ps_2_0, ping-ponging
// in two own textures and ending in the game's target.
struct BloomRT { IDirect3DTexture9* tex; UINT w, h; };  // w, h: the size the game asked for
static BloomRT g_bloomRT[4];
static int g_nBloomRT;
static bool IsBloomSize(UINT w, UINT h) {
    return g_bbW && g_bbH && fabsf(w - g_bbW * 0.33f) <= 1.5f && fabsf(h - g_bbH * 0.33f) <= 1.5f;
}
static BloomRT* BloomOfTex(IDirect3DBaseTexture9* t) {
    for (int i = 0; t && i < g_nBloomRT; i++) if (g_bloomRT[i].tex == t) return &g_bloomRT[i];
    return nullptr;
}
static BloomRT* BloomOfSurf(IDirect3DSurface9* s) {
    if (!s || !g_nBloomRT) return nullptr;
    IDirect3DTexture9* t = nullptr;
    if (FAILED(s->GetContainer(__uuidof(IDirect3DTexture9), (void**)&t)) || !t) return nullptr;
    BloomRT* b = BloomOfTex(t);
    t->Release();
    return b;
}

static HRESULT STDMETHODCALLTYPE H_CreateTexture(IDirect3DDevice9* d, UINT w, UINT h, UINT lv, DWORD usage, D3DFORMAT f, D3DPOOL pool, IDirect3DTexture9** t, HANDLE* sh) {
    Census(0, pool, usage);
    if (g_bloomRes > 1 && (usage & D3DUSAGE_RENDERTARGET) && lv == 1 && pool == D3DPOOL_DEFAULT && IsBloomSize(w, h) && t) {
        HRESULT hr = o_CreateTexture(d, w * g_bloomRes, h * g_bloomRes, lv, usage, f, pool, t, sh);
        if (SUCCEEDED(hr) && *t) {
            if (g_nBloomRT == 4) memmove(g_bloomRT, g_bloomRT + 1, 3 * sizeof *g_bloomRT), g_nBloomRT--;
            g_bloomRT[g_nBloomRT++] = { *t, w, h };
            Log("bloom: target %ux%u created as %ux%u (BloomResolution=%d)", w, h, w * g_bloomRes, h * g_bloomRes, g_bloomRes);
            return hr;
        }
        Log("bloom: %ux%u target failed 0x%08lx, the game's size used", w * g_bloomRes, h * g_bloomRes, (unsigned long)hr);
    }
    if (g_exDevice && pool == D3DPOOL_MANAGED) {
        HRESULT hr = o_CreateTexture(d, w, h, lv, usage, f, D3DPOOL_DEFAULT, t, sh);
        if (FAILED(hr) || !t || !*t) return hr;
        IDirect3DTexture9* tw = nullptr;
        UINT twLv = (usage & D3DUSAGE_AUTOGENMIPMAP) ? 1 : (*t)->GetLevelCount();
        HRESULT h2 = o_CreateTexture(d, w, h, twLv, 0, f, D3DPOOL_SYSTEMMEM, &tw, nullptr);
        if (FAILED(h2) || !tw) {
            Log("flip model: SYSTEMMEM twin %ux%u %s failed 0x%08lx", w, h, FmtName(f), (unsigned long)h2);
            (*t)->Release(); *t = nullptr;
            return E_OUTOFMEMORY;
        }
        HookTextureVt(*t);
        TwinAttach(*t, tw);
        return hr;
    }
    HRESULT hr = o_CreateTexture(d, w, h, lv, usage, f, pool, t, sh);
    if (SUCCEEDED(hr) && t && *t && (g_logResources || g_exDevice)) HookTextureVt(*t);
    if (SUCCEEDED(hr) && t && *t) TrackTexture(*t, (usage & D3DUSAGE_RENDERTARGET) != 0);
    if ((usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)) && CanLog()) {
        g_logCount++;
        Log("CreateTexture %ux%u %s usage=0x%lx pool=%u -> 0x%08lx", w, h, FmtName(f), usage, pool, (unsigned long)hr);
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE H_CreateRenderTarget(IDirect3DDevice9* d, UINT w, UINT h, D3DFORMAT f, D3DMULTISAMPLE_TYPE ms, DWORD q, BOOL lock, IDirect3DSurface9** s, HANDLE* sh) {
    HRESULT hr = o_CreateRenderTarget(d, w, h, f, ms, q, lock, s, sh);
    if (CanLog()) { g_logCount++; Log("CreateRenderTarget %ux%u %s ms=%u lockable=%d -> 0x%08lx", w, h, FmtName(f), ms, lock, (unsigned long)hr); }
    return hr;
}

static HRESULT STDMETHODCALLTYPE H_CreateDepthStencilSurface(IDirect3DDevice9* d, UINT w, UINT h, D3DFORMAT f, D3DMULTISAMPLE_TYPE ms, DWORD q, BOOL disc, IDirect3DSurface9** s, HANDLE* sh) {
    HRESULT hr = o_CreateDepthStencilSurface(d, w, h, f, ms, q, disc, s, sh);
    if (CanLog()) { g_logCount++; Log("CreateDepthStencilSurface %ux%u %s ms=%u -> 0x%08lx", w, h, FmtName(f), ms, (unsigned long)hr); }
    return hr;
}

// ---- HUD43: 2D (menus, HUD) in a centred 4:3 box
// FSW.DLL embeds its shaders as vs_1_1 bytecode with the source path in a comment, so the 2D
// vertex shaders are recognised at creation ("...\Shaders\Vsh\2d\VSH2D_T0..T4.vsh"). A draw with
// one of them, into the back buffer, not sampling one of the game's render-target textures
// (full-screen composites such as the glow), gets its viewport squeezed into the centred 4:3 box;
// the game's viewport is restored right after. Needs Get* calls, so no PUREDEVICE.
typedef HRESULT(STDMETHODCALLTYPE* PFN_CreateVertexShader)(IDirect3DDevice9*, const DWORD*, IDirect3DVertexShader9**);
typedef HRESULT(STDMETHODCALLTYPE* PFN_DrawPrimitive)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
typedef HRESULT(STDMETHODCALLTYPE* PFN_DrawIndexedPrimitive)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
typedef HRESULT(STDMETHODCALLTYPE* PFN_DrawPrimitiveUP)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
typedef HRESULT(STDMETHODCALLTYPE* PFN_DrawIndexedPrimitiveUP)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);
static PFN_CreateVertexShader o_CreateVertexShader;
static PFN_DrawPrimitive o_DrawPrimitive;
static PFN_DrawIndexedPrimitive o_DrawIndexedPrimitive;
static PFN_DrawPrimitiveUP o_DrawPrimitiveUP;
static PFN_DrawIndexedPrimitiveUP o_DrawIndexedPrimitiveUP;

static IDirect3DVertexShader9* g_2dVS[32];
static int g_n2dVS;
static IDirect3DBaseTexture9* g_rtTex[64];
static int g_nRtTex;
static IDirect3DSurface9* g_bbSurf;  // not AddRef'd: identity only, refreshed every Present / Reset
static struct { unsigned squeezed, offscreen, rtTex, rhw, scissor, menu, frames3d; } g_hudStats;
static unsigned g_3dDraws;  // non-2D draws in the current frame
static bool g_scene3d;      // the previous frame had a 3D scene (mission)

// Render-target textures by address; an address reused by a plain texture drops out.
static void TrackTexture(IDirect3DBaseTexture9* t, bool renderTarget) {
    for (int i = 0; i < g_nRtTex; i++)
        if (g_rtTex[i] == t) {
            if (!renderTarget) g_rtTex[i] = g_rtTex[--g_nRtTex];
            return;
        }
    if (renderTarget) {
        if (g_nRtTex == 64) memmove(g_rtTex, g_rtTex + 1, 63 * sizeof *g_rtTex), g_nRtTex--;
        g_rtTex[g_nRtTex++] = t;
    }
}

static void RefreshBackBuffer(IDirect3DDevice9* d) {
    IDirect3DSurface9* bb = nullptr;
    if (SUCCEEDED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb) { g_bbSurf = bb; bb->Release(); }
}

// Shader bytecode from FSW.DLL keeps its source path in a comment block: finds `tag` there and
// copies the name (up to the extension) into `name`.
static bool ShaderNamed(const DWORD* code, const char* tag, char* name, size_t n) {
    size_t tl = strlen(tag);
    // walk the token stream up to the end token, looking for the path in comment blocks
    for (int i = 1; i < 8192 && code[i] != 0x0000FFFF; i++) {
        if ((code[i] & 0xFFFF) == 0xFFFE) {  // comment: length in the high word
            DWORD len = code[i] >> 16;
            const char* s = (const char*)&code[i + 1];
            for (DWORD k = 0; k + tl < len * 4; k++)
                if (!memcmp(s + k, tag, tl)) {
                    size_t j = 0;
                    while (j + 1 < n && k + j < len * 4 && s[k + j] && s[k + j] != '.') { name[j] = s[k + j]; j++; }
                    name[j] = 0;
                    return true;
                }
            i += len;
        }
    }
    return false;
}

static HRESULT STDMETHODCALLTYPE H_CreateVertexShader(IDirect3DDevice9* d, const DWORD* code, IDirect3DVertexShader9** vs) {
    HRESULT hr = o_CreateVertexShader(d, code, vs);
    char name[32];
    if (SUCCEEDED(hr) && vs && *vs && code && ShaderNamed(code, "VSH2D_", name, sizeof name)) {
        if (g_n2dVS < 32) g_2dVS[g_n2dVS++] = *vs;
        Log("HUD43: 2D vertex shader %s -> %p", name, (void*)*vs);
    }
    return hr;
}

// ---- Bloom strength
// The game's bloom: PSH_BloomBltDX9 keeps the pixels whose alpha marks them as bright,
// PSH_BloomBlurDX9 blurs them on 844x475 targets, PSH_BloomFinalDX9 adds the result over the
// scene (colour = blurred colour, alpha = saturate(16 * blurred alpha)). Bloom < 1 swaps the final
// pass's pixel shader for one that scales its contribution; Bloom = 0 skips the pass.
typedef HRESULT(STDMETHODCALLTYPE* PFN_CreatePixelShader)(IDirect3DDevice9*, const DWORD*, IDirect3DPixelShader9**);
typedef HRESULT(STDMETHODCALLTYPE* PFN_SetPixelShader)(IDirect3DDevice9*, IDirect3DPixelShader9*);
static PFN_CreatePixelShader o_CreatePixelShader;
static PFN_SetPixelShader o_SetPixelShader;
static IDirect3DPixelShader9* g_bloomFinal[8];  // the game's final bloom shaders (identity only)
static int g_nBloomFinal;
static IDirect3DPixelShader9* g_bloomBlur[8];   // the game's blur shaders (identity only)
static int g_nBloomBlur;
static IDirect3DPixelShader9* g_curPS;          // the game's current pixel shader (identity only)
static IDirect3DPixelShader9* g_bloomPS;        // ours
static IDirect3DDevice9* g_bloomDev;
static bool g_bloomBroken;
static struct { unsigned scaled, skipped; } g_bloomStats;
static unsigned g_blurPasses;  // BloomResolution blur passes drawn (30 s)

static const char kBloomHlsl[] =
    "sampler s0 : register(s0);\n"
    "float4 k : register(c0);\n"  // x: colour scale, y: alpha scale
    "float4 main(float2 uv : TEXCOORD0) : COLOR {\n"
    "  float4 t = tex2D(s0, uv);\n"
    "  return float4(t.rgb * k.x, saturate(t.a * 16) * k.y);\n"
    "}\n";

static bool BloomActive() { return g_bloom < 1.0f; }

// the game's named pixel shaders (diagnostics)
static struct NamedPS { IDirect3DPixelShader9* ps; char name[32]; int logged; unsigned draws; } g_namedPS[64];
static int g_nNamedPS;

// ---- Heat haze
// PSH_DX9_Heat1 draws a distortion map (256x64); PSH_DX9_Heat2 then redraws the screen through it
// (texm3x2tex) from a 512x512 copy of the scene (stage 2), so the area around fires shows the scene
// magnified ~5x: blurred. HeatHaze=2 gives that draw a full-resolution copy of the render target
// taken just before it; HeatHaze=0 skips the draw.
static IDirect3DPixelShader9* g_heat2[8];
static int g_nHeat2;
static IDirect3DTexture9* g_heatTex;
static IDirect3DSurface9* g_heatSurf;
static IDirect3DDevice9* g_heatDev;
static bool g_heatBroken;
static struct { unsigned sharp, skipped, fails; } g_heatStats;

static bool HeatActive() { return g_heatHaze != 1; }

// ---- Frame trace (Ctrl+F12, GraphicsLog=1): every render target switch, copy, clear and the
// draws in between of one frame go to the log; the screen-sized targets (resolved) and the back
// buffer are saved as fsw_dump_*.bmp next to the game.
static unsigned g_traceDraws;
static char g_tracePS[512];

static void TraceFlush() {
    if (!g_trace || !g_traceDraws) return;
    Log("  %u draws: %s", g_traceDraws, g_tracePS[0] ? g_tracePS : "-");
    g_traceDraws = 0;
    g_tracePS[0] = 0;
}

static const char* PsName(IDirect3DPixelShader9* ps) {
    if (!ps) return "FFP";
    for (int i = 0; i < g_nNamedPS; i++) if (g_namedPS[i].ps == ps) return g_namedPS[i].name;
    return "own/unnamed";
}

static void TraceDraw(IDirect3DDevice9* d) {
    if (!g_trace) return;
    if (!g_traceDraws) {
        DWORD msaa = 0, z = 0;
        d->GetRenderState(D3DRS_MULTISAMPLEANTIALIAS, &msaa);
        d->GetRenderState(D3DRS_ZENABLE, &z);
        sprintf_s(g_tracePS, "[MULTISAMPLEANTIALIAS %lu Z %lu] ", msaa, z);
    }
    g_traceDraws++;
    const char* n = PsName(g_curPS);
    if (!strstr(g_tracePS, n) && strlen(g_tracePS) + strlen(n) + 2 < sizeof g_tracePS) { strcat_s(g_tracePS, n); strcat_s(g_tracePS, " "); }
}

static void TraceSurf(const char* what, IDirect3DSurface9* s) {
    if (!g_trace) return;
    TraceFlush();
    D3DSURFACE_DESC sd = {};
    if (s) s->GetDesc(&sd);
    Log(" %s %p %ux%u %s ms=%u%s | twin bound %d", what, (void*)s, sd.Width, sd.Height, FmtName(sd.Format), sd.MultiSampleType,
        s && s == g_bbSurf ? " (back buffer)" : "", (int)g_msBound);
}

static void SaveBmp(IDirect3DDevice9* d, IDirect3DSurface9* src, const char* name) {
    D3DSURFACE_DESC sd;
    if (!src || FAILED(src->GetDesc(&sd))) return;
    IDirect3DSurface9* off = nullptr;
    if (FAILED(d->CreateOffscreenPlainSurface(sd.Width, sd.Height, sd.Format, D3DPOOL_SYSTEMMEM, &off, nullptr))) return;
    HRESULT hr = o_GetRenderTargetData(d, src, off);
    D3DLOCKED_RECT lr;
    if (SUCCEEDED(hr) && SUCCEEDED(off->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
        char path[MAX_PATH];
        sprintf_s(path, "%sfsw_dump_%s.bmp", g_dir, name);
        FILE* f = nullptr;
        if (!fopen_s(&f, path, "wb") && f) {
            DWORD row = sd.Width * 4, size = row * sd.Height;
            BITMAPFILEHEADER fh = { 0x4D42, 54 + size, 0, 0, 54 };
            BITMAPINFOHEADER ih = { 40, (LONG)sd.Width, -(LONG)sd.Height, 1, 32, BI_RGB, size };
            fwrite(&fh, sizeof fh, 1, f);
            fwrite(&ih, sizeof ih, 1, f);
            for (UINT y = 0; y < sd.Height; y++) fwrite((BYTE*)lr.pBits + y * lr.Pitch, row, 1, f);
            fclose(f);
            Log(" saved %s (%ux%u)", path, sd.Width, sd.Height);
        }
        off->UnlockRect();
    } else Log(" dump %s failed 0x%08lx", name, (unsigned long)hr);
    off->Release();
}

// Present, before the proxy's own post-processing: end of the traced frame.
static void TraceEndFrame(IDirect3DDevice9* d) {
    if (!g_trace) return;
    TraceFlush();
    for (int i = 0; i < g_nMsRT; i++) {
        MsResolve(d, &g_msRT[i]);
        char n[32];
        sprintf_s(n, "%s%d", g_msRT[i].orig == g_bbSurf ? "backbuffer" : "rt", i);
        SaveBmp(d, g_msRT[i].orig, n);
    }
    if (!g_nMsRT && g_bbSurf) SaveBmp(d, g_bbSurf, "backbuffer");
    Log("frame trace end");
    g_trace = false;
}

static void TraceHotkey() {
    if (!g_logResources || g_trace) return;
    static DWORD last;
    if ((GetAsyncKeyState(VK_F12) & 0x8000) && (GetAsyncKeyState(VK_CONTROL) & 0x8000) && GetTickCount() - last > 3000) {
        last = GetTickCount();
        g_trace = true;
        g_traceDraws = 0;
        Log("frame trace start (MSAA x%d, %d twins)", g_msType, g_nMsRT);
    }
}

static void HeatRelease() {
    if (g_heatSurf) { g_heatSurf->Release(); g_heatSurf = nullptr; }
    if (g_heatTex) { g_heatTex->Release(); g_heatTex = nullptr; }
}

struct HeatScope {
    IDirect3DDevice9* d;
    bool skip = false;
    IDirect3DBaseTexture9* saved = nullptr;
    bool swapped = false;
    HeatScope(IDirect3DDevice9* dev) : d(dev) {
        if (!HeatActive() || !g_curPS || g_inPost) return;
        bool heat = false;
        for (int i = 0; i < g_nHeat2; i++) if (g_heat2[i] == g_curPS) { heat = true; break; }
        if (!heat) return;
        if (g_heatHaze == 0) { skip = true; g_heatStats.skipped++; return; }
        if (g_heatBroken) return;
        IDirect3DSurface9* rt = nullptr;  // what is really bound (the MSAA twin when there is one)
        if (FAILED(o_GetRenderTarget(d, 0, &rt)) || !rt) return;
        D3DSURFACE_DESC sd;
        rt->GetDesc(&sd);
        if (g_heatDev != d) { HeatRelease(); g_heatDev = d; }
        if (g_heatTex) {
            D3DSURFACE_DESC hd;
            g_heatTex->GetLevelDesc(0, &hd);
            if (hd.Width != sd.Width || hd.Height != sd.Height) HeatRelease();
        }
        if (!g_heatTex) {
            HRESULT hr = d->CreateTexture(sd.Width, sd.Height, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_heatTex, nullptr);
            if (FAILED(hr)) { Log("heat haze: CreateTexture %ux%u 0x%08lx, left to the game", sd.Width, sd.Height, (unsigned long)hr); g_heatBroken = true; rt->Release(); return; }
            g_heatTex->GetSurfaceLevel(0, &g_heatSurf);
            Log("heat haze: full-resolution scene copy %ux%u", sd.Width, sd.Height);
        }
        HRESULT hr = o_StretchRect(d, rt, nullptr, g_heatSurf, nullptr, D3DTEXF_NONE);
        rt->Release();
        if (FAILED(hr)) { if (g_heatStats.fails++ < 5) Log("heat haze: copy failed 0x%08lx", (unsigned long)hr); return; }
        d->GetTexture(2, &saved);
        o_SetTexture(d, 2, g_heatTex);
        swapped = true;
        g_heatStats.sharp++;
    }
    ~HeatScope() {
        if (!swapped) return;
        o_SetTexture(d, 2, saved);
        if (saved) saved->Release();
    }
};

static void HeatStats() {
    if (!HeatActive()) return;
    static DWORD last;
    DWORD now = GetTickCount();
    if (now - last < 30000) return;
    last = now;
    if (g_heatStats.sharp || g_heatStats.skipped || g_heatStats.fails)
        Log("heat haze 30s: sharp %u, skipped %u, copy failures %u (HeatHaze=%d)", g_heatStats.sharp, g_heatStats.skipped, g_heatStats.fails, g_heatHaze);
    g_heatStats = {};
}

// Diagnostics: the game's named pixel shaders; the first draws with each are described in the log
// (target, textures, filters, blend), and draws per shader are counted for a while.

static void DescribeDraw(IDirect3DDevice9* d, const char* name, const void* up, UINT stride) {
    char line[1024];
    int n = sprintf_s(line, "draw %s:", name);
    IDirect3DSurface9* rt = nullptr;
    D3DSURFACE_DESC sd = {};
    if (SUCCEEDED(d->GetRenderTarget(0, &rt)) && rt) { rt->GetDesc(&sd); rt->Release(); }
    n += sprintf_s(line + n, sizeof line - n, " rt %ux%u%s", sd.Width, sd.Height, rt == g_bbSurf ? " (back buffer)" : "");
    D3DVIEWPORT9 vp = {};
    d->GetViewport(&vp);
    n += sprintf_s(line + n, sizeof line - n, " vp %lu,%lu %lux%lu", vp.X, vp.Y, vp.Width, vp.Height);
    for (DWORD s = 0; s < 4; s++) {
        IDirect3DBaseTexture9* t = nullptr;
        d->GetTexture(s, &t);
        if (!t) continue;
        D3DSURFACE_DESC td = {};
        bool rtTex = false;
        for (int i = 0; i < g_nRtTex; i++) if (g_rtTex[i] == t) { rtTex = true; break; }
        if (t->GetType() == D3DRTYPE_TEXTURE) ((IDirect3DTexture9*)t)->GetLevelDesc(0, &td);
        DWORD mn = 0, mg = 0;
        d->GetSamplerState(s, D3DSAMP_MINFILTER, &mn);
        d->GetSamplerState(s, D3DSAMP_MAGFILTER, &mg);
        n += sprintf_s(line + n, sizeof line - n, " | t%lu %ux%u %s%s f%lu/%lu", s, td.Width, td.Height, FmtName(td.Format), rtTex ? " RT" : "", mn, mg);
        t->Release();
    }
    DWORD on = 0, src = 0, dst = 0;
    d->GetRenderState(D3DRS_ALPHABLENDENABLE, &on);
    d->GetRenderState(D3DRS_SRCBLEND, &src);
    d->GetRenderState(D3DRS_DESTBLEND, &dst);
    n += sprintf_s(line + n, sizeof line - n, " | blend %lu %lu/%lu", on, src, dst);
    if (up && stride >= 16) {
        const float* f = (const float*)up;
        n += sprintf_s(line + n, sizeof line - n, " | v0 %.2f %.2f %.2f %.2f", f[0], f[1], f[2], f[3]);
        if (stride >= 24) n += sprintf_s(line + n, sizeof line - n, " uv %.4f %.4f", f[4], f[5]);
    }
    Log("%s", line);
}

// Bloom probe (GraphicsLog=1): the first 40 draws with a PSH_Bloom* shader are logged with their
// render target, viewport, vertex shader constants c0..c3 (the blur's texture offsets), the size of
// the texture on stage 0 and, for user-pointer draws, the first vertices. For a higher-resolution
// bloom: are the offsets texels of the 844x475 targets?
static void BloomProbe(IDirect3DDevice9* d, const void* up, UINT stride) {
    static int n;
    if (n >= 40) return;
    const char* name = nullptr;
    for (int i = 0; i < g_nNamedPS; i++) if (g_namedPS[i].ps == g_curPS) { name = g_namedPS[i].name; break; }
    if (!name || strncmp(name, "PSH_Bloom", 9)) return;
    n++;
    D3DSURFACE_DESC rd = {}, td = {};
    IDirect3DSurface9* rt = nullptr;
    if (SUCCEEDED(d->GetRenderTarget(0, &rt)) && rt) { rt->GetDesc(&rd); rt->Release(); }
    IDirect3DBaseTexture9* t = nullptr;
    d->GetTexture(0, &t);
    if (t) { if (t->GetType() == D3DRTYPE_TEXTURE) ((IDirect3DTexture9*)t)->GetLevelDesc(0, &td); t->Release(); }
    D3DVIEWPORT9 vp = {};
    d->GetViewport(&vp);
    float k[16] = {};
    d->GetVertexShaderConstantF(0, k, 4);
    DWORD minf = 0, magf = 0;
    d->GetSamplerState(0, D3DSAMP_MINFILTER, &minf);
    d->GetSamplerState(0, D3DSAMP_MAGFILTER, &magf);
    Log("bloom probe %s: rt %ux%u vp %lu,%lu %lux%lu tex0 %ux%u filter %lu/%lu c0 %g %g c1 %g %g c2 %g %g c3 %g %g", name, rd.Width, rd.Height,
        vp.X, vp.Y, vp.Width, vp.Height, td.Width, td.Height, minf, magf, k[0], k[1], k[4], k[5], k[8], k[9], k[12], k[13]);
    if (up && stride >= 8) {
        const float* v = (const float*)up;
        UINT nf = stride / 4 > 12 ? 12 : stride / 4;
        char line[400]; int p = 0;
        for (int j = 0; j < 2; j++) {
            p += sprintf_s(line + p, sizeof line - p, " | v%d:", j);
            for (UINT q = 0; q < nf; q++) p += sprintf_s(line + p, sizeof line - p, " %g", v[j * stride / 4 + q]);
        }
        Log("  vertices (stride %u)%s", stride, line);
    } else Log("  vertex buffer draw (not read)");
}

static void DiagDraw(IDirect3DDevice9* d, const void* up, UINT stride) {
    if (!g_logResources || g_inPost || !g_curPS) return;
    BloomProbe(d, up, stride);
    for (int i = 0; i < g_nNamedPS; i++)
        if (g_namedPS[i].ps == g_curPS) {
            g_namedPS[i].draws++;
            if (g_namedPS[i].logged < 3) { g_namedPS[i].logged++; DescribeDraw(d, g_namedPS[i].name, up, stride); }
            return;
        }
}

static void DiagStats() {
    if (!g_logResources) return;
    static DWORD last;
    static int reports;
    DWORD now = GetTickCount();
    if (now - last < 30000 || reports >= 20) return;
    last = now;
    char line[2048];
    int n = sprintf_s(line, "pixel shader draws 30s:");
    for (int i = 0; i < g_nNamedPS; i++) {
        if (g_namedPS[i].draws && n < 1900) n += sprintf_s(line + n, sizeof line - n, " %s %u", g_namedPS[i].name, g_namedPS[i].draws);
        g_namedPS[i].draws = 0;
    }
    if (n > 25) { Log("%s", line); reports++; }
}

static HRESULT STDMETHODCALLTYPE H_CreatePixelShader(IDirect3DDevice9* d, const DWORD* code, IDirect3DPixelShader9** ps) {
    HRESULT hr = o_CreatePixelShader(d, code, ps);
    char name[32];
    if (SUCCEEDED(hr) && ps && *ps && code && !g_inPost && ShaderNamed(code, "PSH_", name, sizeof name)) {
        // every named game pixel shader, for the post-effect diagnostics
        int slot = -1;
        for (int i = 0; i < g_nNamedPS; i++) if (g_namedPS[i].ps == *ps) { slot = i; break; }
        if (slot < 0) slot = g_nNamedPS < 64 ? g_nNamedPS++ : 63;
        g_namedPS[slot].ps = *ps;
        strcpy_s(g_namedPS[slot].name, name);
        g_namedPS[slot].logged = 0;
    }
    if (SUCCEEDED(hr) && ps && *ps && code && !g_inPost && ShaderNamed(code, "PSH_DX9_Heat2", name, sizeof name)) {
        if (g_nHeat2 == 8) memmove(g_heat2, g_heat2 + 1, 7 * sizeof *g_heat2), g_nHeat2--;
        g_heat2[g_nHeat2++] = *ps;
        Log("heat haze: shader %s -> %p (HeatHaze=%d)", name, (void*)*ps, g_heatHaze);
    }
    if (SUCCEEDED(hr) && ps && *ps && code && !g_inPost && ShaderNamed(code, "PSH_BloomBlur", name, sizeof name)) {
        if (g_nBloomBlur == 8) memmove(g_bloomBlur, g_bloomBlur + 1, 7 * sizeof *g_bloomBlur), g_nBloomBlur--;
        g_bloomBlur[g_nBloomBlur++] = *ps;
    }
    if (SUCCEEDED(hr) && ps && *ps && code && !g_inPost && ShaderNamed(code, "PSH_BloomFinal", name, sizeof name)) {
        if (g_nBloomFinal == 8) memmove(g_bloomFinal, g_bloomFinal + 1, 7 * sizeof *g_bloomFinal), g_nBloomFinal--;
        g_bloomFinal[g_nBloomFinal++] = *ps;
        Log("bloom: final pass shader %s -> %p (Bloom=%.2f)", name, (void*)*ps, g_bloom);
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE H_SetPixelShader(IDirect3DDevice9* d, IDirect3DPixelShader9* ps) {
    if (!g_inPost) g_curPS = ps;
    return o_SetPixelShader(d, ps);
}

static IDirect3DPixelShader9* BloomShader(IDirect3DDevice9* d) {
    if (g_bloomDev != d) {
        if (g_bloomPS) { g_bloomPS->Release(); g_bloomPS = nullptr; }
        g_bloomDev = d;
        g_bloomBroken = false;
    }
    if (g_bloomPS || g_bloomBroken) return g_bloomPS;
    ID3DBlob* code = CompileHlsl(kBloomHlsl, "bloom", "ps_2_0");  // goes with the game's vs_1_1
    if (code) {
        HRESULT hr = o_CreatePixelShader(d, (const DWORD*)code->GetBufferPointer(), &g_bloomPS);
        code->Release();
        if (FAILED(hr)) { g_bloomPS = nullptr; Log("bloom: CreatePixelShader 0x%08lx", (unsigned long)hr); }
    }
    if (!g_bloomPS) { g_bloomBroken = true; Log("bloom: own shader not available, Bloom left to the game"); }
    else Log("bloom: strength shader ready");
    return g_bloomPS;
}

// Around a draw: is it the final bloom pass? Then skip it or draw it through our shader.
struct BloomScope {
    IDirect3DDevice9* d;
    bool skip = false, swapped = false;
    float savedC[4];
    BloomScope(IDirect3DDevice9* dev) : d(dev) {
        if (!BloomActive() || !g_curPS || g_inPost) return;
        bool final = false;
        for (int i = 0; i < g_nBloomFinal; i++) if (g_bloomFinal[i] == g_curPS) { final = true; break; }
        if (!final) return;
        if (g_bloom <= 0.0f) { skip = true; g_bloomStats.skipped++; return; }
        IDirect3DPixelShader9* ps = BloomShader(d);
        if (!ps) return;
        DWORD src = 0, dst = 0, on = 0;
        d->GetRenderState(D3DRS_ALPHABLENDENABLE, &on);
        d->GetRenderState(D3DRS_SRCBLEND, &src);
        d->GetRenderState(D3DRS_DESTBLEND, &dst);
        static bool logged;
        if (!logged) { logged = true; Log("bloom: final pass blend enable=%lu src=%lu dest=%lu", on, src, dst); }
        // the alpha weights the bloom when the blend reads it; otherwise the colour carries it
        bool alphaWeighted = src == D3DBLEND_SRCALPHA || src == D3DBLEND_INVSRCALPHA;
        float k[4] = { alphaWeighted ? 1.0f : g_bloom, g_bloom, 0, 0 };
        d->GetPixelShaderConstantF(0, savedC, 1);
        d->SetPixelShaderConstantF(0, k, 1);
        o_SetPixelShader(d, ps);
        swapped = true;
        g_bloomStats.scaled++;
    }
    ~BloomScope() {
        if (!swapped) return;
        o_SetPixelShader(d, g_curPS);
        d->SetPixelShaderConstantF(0, savedC, 1);
    }
};

static void BloomStats() {
    if (!BloomActive() && g_bloomRes < 2) return;
    static DWORD last;
    DWORD now = GetTickCount();
    if (now - last < 30000) return;
    last = now;
    if (g_blurPasses) Log("bloom 30s: %u blur passes at BloomResolution=%d", g_blurPasses, g_bloomRes);
    g_blurPasses = 0;
    if (g_bloomStats.scaled || g_bloomStats.skipped)
        Log("bloom 30s: final passes scaled %u, skipped %u (Bloom=%.2f)", g_bloomStats.scaled, g_bloomStats.skipped, g_bloom);
    g_bloomStats = {};
}

static IDirect3DTexture9* g_bloomTmp[2];
static IDirect3DSurface9* g_bloomTmpS[2];
static IDirect3DPixelShader9* g_blurPS;
static IDirect3DDevice9* g_blurDev;
static bool g_blurBroken;
static const char kBlurHlsl[] =
    "sampler s0 : register(s0);\n"
    "float4 k : register(c0);\n"  // x: weight of each tap
    "float4 main(float2 a : TEXCOORD0, float2 b : TEXCOORD1, float2 c : TEXCOORD2, float2 e : TEXCOORD3) : COLOR {\n"
    "  return (tex2D(s0, a) + tex2D(s0, b) + tex2D(s0, c) + tex2D(s0, e)) * k.x;\n"
    "}\n";
static void BloomTmpRelease() {
    for (int i = 0; i < 2; i++) {
        if (g_bloomTmpS[i]) { g_bloomTmpS[i]->Release(); g_bloomTmpS[i] = nullptr; }
        if (g_bloomTmp[i]) { g_bloomTmp[i]->Release(); g_bloomTmp[i] = nullptr; }
    }
}
static void BloomRelease() {
    BloomTmpRelease();
    g_nBloomRT = 0;  // the game recreates its targets after Reset
}
static bool BlurReady(IDirect3DDevice9* d, UINT w, UINT h) {
    if (g_blurDev != d) {
        if (g_blurPS) { g_blurPS->Release(); g_blurPS = nullptr; }
        BloomTmpRelease();
        g_blurDev = d;
        g_blurBroken = false;
    }
    if (g_blurBroken) return false;
    if (!g_blurPS) {
        ID3DBlob* code = CompileHlsl(kBlurHlsl, "bloom_blur", "ps_2_0");
        if (code) {
            if (FAILED(o_CreatePixelShader(d, (const DWORD*)code->GetBufferPointer(), &g_blurPS))) g_blurPS = nullptr;
            code->Release();
        }
        if (!g_blurPS) { g_blurBroken = true; Log("bloom: own blur shader not available, game's blur kept"); return false; }
    }
    if (g_bloomTmp[0]) {
        D3DSURFACE_DESC td;
        g_bloomTmp[0]->GetLevelDesc(0, &td);
        if (td.Width != w || td.Height != h) BloomTmpRelease();
    }
    for (int i = 0; i < 2 && !g_bloomTmp[i]; i++) {
        HRESULT hr = d->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_bloomTmp[i], nullptr);
        if (FAILED(hr)) { Log("bloom: blur texture %ux%u failed 0x%08lx", w, h, (unsigned long)hr); g_blurBroken = true; return false; }
        g_bloomTmp[i]->GetSurfaceLevel(0, &g_bloomTmpS[i]);
        if (i) Log("bloom: blur ready, %ux%u, %d passes per game pass", w, h, g_bloomRes * g_bloomRes);
    }
    return true;
}

// A game blur pass on an enlarged target: replaced by k*k passes (see "Bloom resolution").
template <class F> static bool BloomBlurReplace(IDirect3DDevice9* d, F draw) {
    if (g_bloomRes < 2 || !g_nBloomRT || g_inPost || !g_curPS) return false;
    bool blur = false;
    for (int i = 0; i < g_nBloomBlur; i++) if (g_bloomBlur[i] == g_curPS) { blur = true; break; }
    if (!blur) return false;
    IDirect3DSurface9* dst = nullptr;
    if (FAILED(o_GetRenderTarget(d, 0, &dst)) || !dst) return false;
    BloomRT* b = BloomOfSurf(dst);
    IDirect3DBaseTexture9* src = nullptr;
    d->GetTexture(0, &src);
    bool ok = b && src && BloomOfTex(src) && BlurReady(d, b->w * g_bloomRes, b->h * g_bloomRes);
    if (ok) {
        float W = (float)(b->w * g_bloomRes), H = (float)(b->h * g_bloomRes);
        float vs[16], psc[4];
        d->GetVertexShaderConstantF(0, vs, 4);
        d->GetPixelShaderConstantF(0, psc, 1);
        float k[16];
        memcpy(k, vs, sizeof k);
        const float sx[4] = { -1, 1, 1, -1 }, sy[4] = { -1, -1, 1, 1 };  // the game's tap pattern
        for (int i = 0; i < 4; i++) k[i * 4] = sx[i] / W, k[i * 4 + 1] = sy[i] / H;
        d->SetVertexShaderConstantF(0, k, 4);
        int n = g_bloomRes * g_bloomRes;
        float wgt[4] = { powf(1.04f, 1.0f / n) * 0.25f, 0, 0, 0 };
        d->SetPixelShaderConstantF(0, wgt, 1);
        o_SetPixelShader(d, g_blurPS);
        for (int i = 0; i < n; i++) {
            IDirect3DBaseTexture9* from = i == 0 ? src : g_bloomTmp[(i - 1) & 1];
            IDirect3DSurface9* to = i == n - 1 ? dst : g_bloomTmpS[i & 1];
            o_SetRenderTarget(d, 0, to);  // the viewport becomes the whole target
            o_SetTexture(d, 0, from);
            draw();
        }
        g_blurPasses += n;
        o_SetTexture(d, 0, src);
        o_SetPixelShader(d, g_curPS);
        d->SetVertexShaderConstantF(0, vs, 4);
        d->SetPixelShaderConstantF(0, psc, 1);
    }
    if (src) src->Release();
    dst->Release();
    return ok;
}

// Pre-transformed (XYZRHW / POSITIONT) draws: the game's menus and HUD. Their positions are
// already in pixels, so the viewport does not move them. Instead the draw goes through a vertex
// shader built for its vertex layout: the same data read as POSITION, x mapped into the 4:3 box
// (x * w43/W + x0), then pixels -> clip space for the current viewport (w = 1/rhw, as the fixed
// pipeline would). Colours and texture coordinates pass through; the fixed-function pixel
// pipeline (texture stages) is untouched.
struct PtEntry {
    IDirect3DVertexDeclaration9* src;
    D3DVERTEXELEMENT9 el[16];
    UINT n;
    IDirect3DVertexDeclaration9* decl;
    IDirect3DVertexShader9* vs;
};
static PtEntry g_pt[48];
static int g_nPt;
static const UINT kHudReg = 250;  // vertex shader constants used (saved and restored): c250-c252

static bool BuildPt(IDirect3DDevice9* d, PtEntry& e) {
    D3DVERTEXELEMENT9 el[16];
    memcpy(el, e.el, sizeof el);
    char in[1024] = "", out[1024] = "", body[1024] = "";
    bool c0 = false, c1 = false;
    for (UINT i = 0; i + 1 < e.n; i++) {
        D3DVERTEXELEMENT9& x = el[i];
        char line[96];
        if (x.Usage == D3DDECLUSAGE_POSITIONT && x.UsageIndex == 0) {
            x.Usage = D3DDECLUSAGE_POSITION;
            strcat_s(in, "float4 p : POSITION;");
        } else if (x.Usage == D3DDECLUSAGE_COLOR && x.UsageIndex < 2) {
            sprintf_s(line, "float4 c%u : COLOR%u;", x.UsageIndex, x.UsageIndex);
            strcat_s(in, line);
            (x.UsageIndex ? c1 : c0) = true;
        } else if (x.Usage == D3DDECLUSAGE_TEXCOORD && x.UsageIndex < 8) {
            sprintf_s(line, "float4 t%u : TEXCOORD%u;", x.UsageIndex, x.UsageIndex);
            strcat_s(in, line);
            strcat_s(out, line);
            sprintf_s(line, "o.t%u = i.t%u;", x.UsageIndex, x.UsageIndex);
            strcat_s(body, line);
        }
    }
    char src[4096];
    sprintf_s(src,
        "float4 k : register(c250);\n"   // x scale, x offset, min z, 1 / (max z - min z)
        "float4 vp : register(c251);\n"  // viewport x, y, 2 / width, 2 / height
        "float4 ed : register(c252);\n"  // left edge, right edge: vertices there stay (full-screen layers)
        "struct VI { %s };\n"
        "struct VO { float4 p : POSITION; float4 c0 : COLOR0; float4 c1 : COLOR1; float f : FOG; %s };\n"
        "VO main(VI i) {\n"
        "  VO o;\n"
        "  float w = i.p.w > 0 ? 1 / i.p.w : 1;\n"
        "  float x = (i.p.x <= ed.x || i.p.x >= ed.y) ? i.p.x : i.p.x * k.x + k.y;\n"
        "  o.p = float4((x - vp.x) * vp.z - 1, 1 - (i.p.y - vp.y) * vp.w, (i.p.z - k.z) * k.w, 1) * w;\n"
        "  o.c0 = %s; o.c1 = %s; o.f = %s;\n"
        "  %s\n"
        "  return o;\n"
        "}\n",
        in, out, c0 ? "i.c0" : "1", c1 ? "i.c1" : "0", c1 ? "i.c1.a" : "1", body);
    ID3DBlob* code = CompileHlsl(src, "hud43_vs", "vs_2_0");
    if (!code) { Log("%s", src); return false; }
    HRESULT hr = d->CreateVertexShader((const DWORD*)code->GetBufferPointer(), &e.vs);
    code->Release();
    if (FAILED(hr)) { Log("HUD43: CreateVertexShader 0x%08lx", (unsigned long)hr); return false; }
    hr = d->CreateVertexDeclaration(el, &e.decl);
    if (FAILED(hr)) { Log("HUD43: CreateVertexDeclaration 0x%08lx", (unsigned long)hr); e.vs->Release(); e.vs = nullptr; return false; }
    return true;
}

// The replacement for the current (pre-transformed) layout, or null if it is not pre-transformed.
static PtEntry* GetPt(IDirect3DDevice9* d, IDirect3DVertexDeclaration9* src) {
    D3DVERTEXELEMENT9 el[MAXD3DDECLLENGTH + 1];
    UINT n = MAXD3DDECLLENGTH + 1;
    if (FAILED(src->GetDeclaration(el, &n)) || n > 16) return nullptr;
    for (int i = 0; i < g_nPt; i++)
        if (g_pt[i].src == src && g_pt[i].n == n && !memcmp(g_pt[i].el, el, n * sizeof *el))
            return g_pt[i].vs ? &g_pt[i] : nullptr;
    bool pt = false;
    for (UINT i = 0; i + 1 < n; i++) if (el[i].Usage == D3DDECLUSAGE_POSITIONT) pt = true;
    PtEntry e = {};
    e.src = src; e.n = n;
    memcpy(e.el, el, n * sizeof *el);
    if (pt) {
        if (BuildPt(d, e)) {
            char desc[256] = "";
            for (UINT i = 0; i + 1 < n; i++) {
                char s[32];
                sprintf_s(s, " %u:%u.%u@%u", el[i].Usage, el[i].UsageIndex, el[i].Type, el[i].Offset);
                strcat_s(desc, s);
            }
            Log("HUD43: shader for pre-transformed layout %p (usage:index.type@offset%s)", (void*)src, desc);
        }
    }
    if (g_nPt == 48) {  // full: drop the oldest
        if (g_pt[0].vs) g_pt[0].vs->Release();
        if (g_pt[0].decl) g_pt[0].decl->Release();
        memmove(g_pt, g_pt + 1, 47 * sizeof *g_pt);
        g_nPt--;
    }
    g_pt[g_nPt] = e;
    return g_pt[g_nPt++].vs ? &g_pt[g_nPt - 1] : nullptr;
}

// ---- readable copies of dynamic vertex buffers
// The game's 2D vertices live in DEFAULT-pool DYNAMIC|WRITEONLY buffers, which cannot be read
// back. Lock hands the game a system-memory shadow instead; Unlock copies the written range into
// the real buffer (locked with the game's flags at Lock time). Only with HUD43.
typedef HRESULT(STDMETHODCALLTYPE* PFN_CreateVertexBuffer)(IDirect3DDevice9*, UINT, DWORD, DWORD, D3DPOOL, IDirect3DVertexBuffer9**, HANDLE*);
typedef HRESULT(STDMETHODCALLTYPE* PFN_VBLock)(IDirect3DVertexBuffer9*, UINT, UINT, void**, DWORD);
typedef HRESULT(STDMETHODCALLTYPE* PFN_VBUnlock)(IDirect3DVertexBuffer9*);
static PFN_CreateVertexBuffer o_CreateVertexBuffer;
static PFN_VBLock o_VBLock;
static PFN_VBUnlock o_VBUnlock;
struct VbShadow { BYTE* mem; UINT size; BYTE* real; UINT lockOff, lockSize; };
static std::unordered_map<IDirect3DVertexBuffer9*, VbShadow> g_vbShadow;

static HRESULT STDMETHODCALLTYPE H_VBLock(IDirect3DVertexBuffer9* vb, UINT off, UINT size, void** p, DWORD flags) {
    auto it = g_vbShadow.find(vb);
    if (it == g_vbShadow.end() || (flags & D3DLOCK_READONLY) || it->second.real)
        return o_VBLock(vb, off, size, p, flags);
    VbShadow& s = it->second;
    if (off >= s.size) return o_VBLock(vb, off, size, p, flags);
    if (size == 0 || off + size > s.size) size = s.size - off;
    void* real = nullptr;
    HRESULT hr = o_VBLock(vb, off, size, &real, flags);
    if (FAILED(hr) || !real) return hr;
    s.real = (BYTE*)real; s.lockOff = off; s.lockSize = size;
    *p = s.mem + off;
    return hr;
}

static HRESULT STDMETHODCALLTYPE H_VBUnlock(IDirect3DVertexBuffer9* vb) {
    auto it = g_vbShadow.find(vb);
    if (it != g_vbShadow.end() && it->second.real) {
        VbShadow& s = it->second;
        memcpy(s.real, s.mem + s.lockOff, s.lockSize);
        s.real = nullptr;
    }
    return o_VBUnlock(vb);
}

static HRESULT STDMETHODCALLTYPE H_CreateVertexBuffer(IDirect3DDevice9* d, UINT len, DWORD usage, DWORD fvf, D3DPOOL pool, IDirect3DVertexBuffer9** vb, HANDLE* sh) {
    Census(3, pool, usage);
    if (g_exDevice && pool == D3DPOOL_MANAGED) pool = D3DPOOL_DEFAULT;
    HRESULT hr = o_CreateVertexBuffer(d, len, usage, fvf, pool, vb, sh);
    if (FAILED(hr) || !vb || !*vb) return hr;
    auto it = g_vbShadow.find(*vb);  // an address reused after a Release
    if (it != g_vbShadow.end()) { free(it->second.mem); g_vbShadow.erase(it); }
    if (g_hud43 && (usage & D3DUSAGE_DYNAMIC) && pool == D3DPOOL_DEFAULT && len <= (8u << 20)) {
        BYTE* mem = (BYTE*)calloc(1, len);
        if (mem) g_vbShadow[*vb] = VbShadow{ mem, len, nullptr, 0, 0 };
        void** vt = *(void***)*vb;
        if (vt[11] != (void*)H_VBLock) {
            o_VBLock = (PFN_VBLock)Patch(vt, 11, (void*)H_VBLock);
            o_VBUnlock = (PFN_VBUnlock)Patch(vt, 12, (void*)H_VBUnlock);
            Log("HUD43: dynamic vertex buffers shadowed (vtable %p)", (void*)vt);
        }
    }
    return hr;
}

// What a draw reads, for the log (bounding box of the positions when they can be read).
struct DrawInfo {
    const void* up;  // user-pointer vertices, or null (stream 0)
    UINT stride, first, count;
};

// Pointer to the draw's first vertex (user pointer, shadow copy or a readable buffer), or null.
static const BYTE* DrawVertices(IDirect3DDevice9* d, const DrawInfo& di, UINT* strideOut) {
    if (di.up) { *strideOut = di.stride; return (const BYTE*)di.up + di.first * di.stride; }
    IDirect3DVertexBuffer9* vb = nullptr;
    UINT off = 0, stride = 0;
    if (FAILED(d->GetStreamSource(0, &vb, &off, &stride)) || !vb) return nullptr;
    vb->Release();  // the device keeps its reference
    auto it = g_vbShadow.find(vb);
    if (it == g_vbShadow.end() || !stride) return nullptr;
    UINT start = off + di.first * stride;
    if (start + di.count * stride > it->second.size) return nullptr;
    *strideOut = stride;
    return it->second.mem + start;
}

// One full frame of pre-transformed draws in the log every 20 s of mission, 5 times.
static bool g_dumpFrame;
static int g_dumpSeq;

static void DumpPtDraw(IDirect3DDevice9* d, const DrawInfo& di, bool squeezed) {
    UINT stride = 0;
    const BYTE* p = DrawVertices(d, di, &stride);
    IDirect3DBaseTexture9* t = nullptr;
    d->GetTexture(0, &t);
    if (t) t->Release();
    DWORD z = 0, zw = 0, ab = 0, fvf = 0;
    d->GetRenderState(D3DRS_ZENABLE, &z);
    d->GetRenderState(D3DRS_ZWRITEENABLE, &zw);
    d->GetRenderState(D3DRS_ALPHABLENDENABLE, &ab);
    d->GetFVF(&fvf);
    char box[160] = "vertices not readable";
    if (p) {
        float mn[4] = { 1e9f, 1e9f, 1e9f, 1e9f }, mx[4] = { -1e9f, -1e9f, -1e9f, -1e9f };
        for (UINT i = 0; i < di.count && i < 4096; i++) {
            const float* v = (const float*)(p + i * stride);
            for (int k = 0; k < 4; k++) { if (v[k] < mn[k]) mn[k] = v[k]; if (v[k] > mx[k]) mx[k] = v[k]; }
        }
        sprintf_s(box, "x %.1f..%.1f y %.1f..%.1f z %.4f..%.4f rhw %.4f..%.4f", mn[0], mx[0], mn[1], mx[1], mn[2], mx[2], mn[3], mx[3]);
    }
    Log("  #%d fvf 0x%lx v %u tex %p z %lu/%lu blend %lu | %s -> %s", g_dumpSeq++, fvf, di.count, (void*)t, z, zw, ab, box, squeezed ? "4:3" : "left");
}

static void LogPtDraw(IDirect3DDevice9* d, const DrawInfo& di, DWORD fvf, bool rtTex, bool tex, bool squeezed) {
    if (g_dumpFrame) DumpPtDraw(d, di, squeezed);
    static int logged;
    static DWORD seen[80][4];
    if (!g_logResources || logged >= 80) return;
    UINT stride = di.stride;
    IDirect3DVertexBuffer9* vb = nullptr;
    UINT off = 0;
    D3DVERTEXBUFFER_DESC vd = {};
    if (!di.up) {
        d->GetStreamSource(0, &vb, &off, &stride);
        if (vb) vb->GetDesc(&vd);
    }
    DWORD key[4] = { fvf, stride | (rtTex << 16) | (tex << 17) | (squeezed << 18) | ((di.up != nullptr) << 19), vd.Pool | (vd.Usage << 4), di.count > 6 ? 7u : di.count };
    for (int i = 0; i < logged; i++) if (!memcmp(seen[i], key, sizeof key)) { if (vb) vb->Release(); return; }
    memcpy(seen[logged++], key, sizeof key);
    float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
    const BYTE* p = DrawVertices(d, di, &stride);
    void* locked = nullptr;
    if (!p && vb && stride && (vd.Pool != D3DPOOL_DEFAULT || !(vd.Usage & D3DUSAGE_WRITEONLY)) &&
        SUCCEEDED(vb->Lock(off + di.first * stride, di.count * stride, &locked, D3DLOCK_READONLY)))
        p = (const BYTE*)locked;
    if (p)
        for (UINT i = 0; i < di.count && i < 4096; i++) {
            const float* v = (const float*)(p + i * stride);
            if (v[0] < minX) minX = v[0];
            if (v[0] > maxX) maxX = v[0];
            if (v[1] < minY) minY = v[1];
            if (v[1] > maxY) maxY = v[1];
        }
    if (locked) vb->Unlock();
    char box[96] = "positions not readable";
    if (p) sprintf_s(box, "x %.0f..%.0f y %.0f..%.0f", minX, maxX, minY, maxY);
    Log("HUD43 draw: fvf 0x%lx stride %u %s vertices %u%s%s | vb pool %u usage 0x%lx | %s -> %s", fvf, stride,
        di.up ? "UP" : "VB", di.count, tex ? " textured" : "", rtTex ? " (render-target texture)" : "",
        vd.Pool, vd.Usage, box, squeezed ? "4:3" : "left");
    if (vb) vb->Release();
}

struct Hud43Scope {
    IDirect3DDevice9* d;
    bool active = false, scissor = false;
    D3DVIEWPORT9 saved;
    RECT savedSc;
    // pre-transformed path
    bool pt = false;
    DWORD ptFvf = 0;
    IDirect3DVertexDeclaration9* ptDecl = nullptr;
    float savedC[12];
    Hud43Scope(IDirect3DDevice9* dev, const DrawInfo& di) : d(dev) {
        if (!g_hud43 || g_inPost || !g_bbW || !g_bbH) return;
        float w43 = g_bbH * 4.0f / 3.0f;
        if (w43 + 2 >= g_bbW) return;  // not wider than 4:3
        float x0 = (g_bbW - w43) / 2;
        IDirect3DVertexShader9* vs = nullptr;
        d->GetVertexShader(&vs);
        bool is2d = false;
        for (int i = 0; i < g_n2dVS; i++) if (g_2dVS[i] == vs) { is2d = true; break; }
        if (vs) vs->Release();
        IDirect3DVertexDeclaration9* decl = nullptr;
        PtEntry* e = nullptr;
        if (!vs) {
            // our vs_2_0 cannot feed a ps_3_0 pixel shader
            IDirect3DPixelShader9* ps = nullptr;
            bool ps3 = false;
            d->GetPixelShader(&ps);
            if (ps) {
                UINT sz = 0;
                if (ps->GetFunction(nullptr, &sz) == D3D_OK && sz >= 4) {
                    DWORD* code = (DWORD*)malloc(sz);
                    if (code && ps->GetFunction(code, &sz) == D3D_OK) ps3 = (code[0] & 0xFFFF) >= 0x0300;
                    free(code);
                }
                ps->Release();
            }
            if (!ps3) d->GetVertexDeclaration(&decl);
            if (decl) e = GetPt(d, decl);
        }
        if (!is2d && !e) { g_3dDraws++; if (decl) decl->Release(); return; }
        // HUD43=1: missions only (a 3D scene in the previous frame); menus are laid out by the game
        // in screen pixels and must not be squeezed. HUD43=2: everywhere.
        if (g_hud43 == 1 && !g_scene3d) { if (decl) decl->Release(); g_hudStats.menu++; return; }
        IDirect3DSurface9* rt = nullptr;
        d->GetRenderTarget(0, &rt);
        bool onBB = rt && rt == g_bbSurf;
        if (rt && !onBB) {  // a screen-sized render target counts as the screen (composited later)
            D3DSURFACE_DESC sd;
            if (SUCCEEDED(rt->GetDesc(&sd)) && sd.Width == g_bbW && sd.Height == g_bbH) onBB = true;
        }
        if (rt) rt->Release();
        IDirect3DBaseTexture9* t = nullptr;
        d->GetTexture(0, &t);
        bool rtTex = false;
        for (int i = 0; i < g_nRtTex && t; i++) if (g_rtTex[i] == t) { rtTex = true; break; }
        bool tex = t != nullptr;
        if (t) t->Release();
        bool go = onBB && !rtTex;
        if (e) {
            DWORD fvf = 0;
            d->GetFVF(&fvf);
            LogPtDraw(d, di, fvf, rtTex, tex, go);
            if (!go) { decl->Release(); if (!onBB) g_hudStats.offscreen++; else g_hudStats.rtTex++; return; }
            ptFvf = fvf;
            ptDecl = decl;  // keeps the reference until the destructor
        } else if (decl) decl->Release();
        if (!go) { if (!onBB) g_hudStats.offscreen++; else g_hudStats.rtTex++; return; }
        auto sx = [&](LONG x) { return (LONG)(x0 + x * w43 / g_bbW + 0.5f); };
        DWORD sc = 0;
        d->GetRenderState(D3DRS_SCISSORTESTENABLE, &sc);
        if (sc && SUCCEEDED(d->GetScissorRect(&savedSc))) {
            RECT r = savedSc;
            r.left = sx(r.left); r.right = sx(r.right);
            d->SetScissorRect(&r);
            scissor = true;
            g_hudStats.scissor++;
        }
        if (e) {
            D3DVIEWPORT9 v;
            d->GetViewport(&v);
            float zr = v.MaxZ - v.MinZ;
            const float c[12] = { w43 / g_bbW, x0, v.MinZ, zr > 0 ? 1 / zr : 0,
                                  (float)v.X, (float)v.Y, 2.0f / v.Width, 2.0f / v.Height,
                                  0.5f, g_bbW - 1.5f, 0, 0 };
            d->GetVertexShaderConstantF(kHudReg, savedC, 3);
            d->SetVertexShaderConstantF(kHudReg, c, 3);
            d->SetVertexDeclaration(e->decl);
            d->SetVertexShader(e->vs);
            pt = true;
            g_hudStats.rhw++;
            return;
        }
        d->GetViewport(&saved);
        D3DVIEWPORT9 vp = saved;
        vp.X = (DWORD)sx((LONG)saved.X);
        vp.Width = (DWORD)(saved.Width * w43 / g_bbW + 0.5f);
        o_SetViewport(d, &vp);
        active = true;
        g_hudStats.squeezed++;
    }
    ~Hud43Scope() {
        if (active) o_SetViewport(d, &saved);
        if (scissor) d->SetScissorRect(&savedSc);
        if (pt) {
            d->SetVertexShader(nullptr);
            if (ptFvf) d->SetFVF(ptFvf); else d->SetVertexDeclaration(ptDecl);
            d->SetVertexShaderConstantF(kHudReg, savedC, 3);
        }
        if (ptDecl) ptDecl->Release();
    }
};

static void Hud43Stats() {
    if (!g_hud43) return;
    g_scene3d = g_3dDraws >= 20;
    if (g_scene3d) g_hudStats.frames3d++;
    g_3dDraws = 0;
    static unsigned missionFrames;
    static int dumps;
    g_dumpFrame = false;
    if (g_scene3d && g_logResources && dumps < 5 && ++missionFrames % 2000 == 0) {
        g_dumpFrame = true;
        g_dumpSeq = 0;
        Log("HUD43 frame dump %d (pre-transformed draws of the next frame, back buffer %ux%u):", ++dumps, g_bbW, g_bbH);
    }
    static DWORD last;
    DWORD now = GetTickCount();
    if (now - last < 5000) return;
    last = now;
    Log("HUD43 5s: 3D frames %u | pre-transformed 2D draws moved to 4:3 %u, 2D-shader draws squeezed %u | left alone: menu %u, off-screen %u, sampling render targets %u | scissored %u",
        g_hudStats.frames3d, g_hudStats.rhw, g_hudStats.squeezed, g_hudStats.menu, g_hudStats.offscreen, g_hudStats.rtTex, g_hudStats.scissor);
    memset(&g_hudStats, 0, sizeof g_hudStats);
}

static HRESULT STDMETHODCALLTYPE H_DrawPrimitive(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT s, UINT c) {
    PerfDraw pf;
    UINT nv = t == D3DPT_TRIANGLELIST ? c * 3 : t == D3DPT_TRIANGLESTRIP || t == D3DPT_TRIANGLEFAN ? c + 2 : t == D3DPT_LINELIST ? c * 2 : t == D3DPT_LINESTRIP ? c + 1 : c;
    BloomScope bl(d);
    if (bl.skip) return D3D_OK;
    if (BloomBlurReplace(d, [&] { o_DrawPrimitive(d, t, s, c); })) return D3D_OK;
    HeatScope hs(d);
    if (hs.skip) return D3D_OK;
    DiagDraw(d, nullptr, 0);
    MipCount();
    TraceDraw(d);
    Hud43Scope h(d, DrawInfo{ nullptr, 0, s, nv });
    MsTouch();
    return PerfCall(pf, [&] { return o_DrawPrimitive(d, t, s, c); });
}
static HRESULT STDMETHODCALLTYPE H_DrawIndexedPrimitive(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, INT b, UINT mi, UINT nv, UINT si, UINT pc) {
    PerfDraw pf;
    BloomScope bl(d);
    if (bl.skip) return D3D_OK;
    if (BloomBlurReplace(d, [&] { o_DrawIndexedPrimitive(d, t, b, mi, nv, si, pc); })) return D3D_OK;
    HeatScope hs(d);
    if (hs.skip) return D3D_OK;
    DiagDraw(d, nullptr, 0);
    MipCount();
    TraceDraw(d);
    Hud43Scope h(d, DrawInfo{ nullptr, 0, (UINT)(b + (INT)mi), nv });
    MsTouch();
    return PerfCall(pf, [&] { return o_DrawIndexedPrimitive(d, t, b, mi, nv, si, pc); });
}
static HRESULT STDMETHODCALLTYPE H_DrawPrimitiveUP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT c, const void* v, UINT st) {
    PerfDraw pf;
    UINT nv = t == D3DPT_TRIANGLELIST ? c * 3 : t == D3DPT_TRIANGLESTRIP || t == D3DPT_TRIANGLEFAN ? c + 2 : t == D3DPT_LINELIST ? c * 2 : t == D3DPT_LINESTRIP ? c + 1 : c;
    BloomScope bl(d);
    if (bl.skip) return D3D_OK;
    if (BloomBlurReplace(d, [&] { o_DrawPrimitiveUP(d, t, c, v, st); })) return D3D_OK;
    HeatScope hs(d);
    if (hs.skip) return D3D_OK;
    DiagDraw(d, v, st);
    MipCount();
    TraceDraw(d);
    Hud43Scope h(d, DrawInfo{ v, st, 0, nv });
    MsTouch();
    return PerfCall(pf, [&] { return o_DrawPrimitiveUP(d, t, c, v, st); });
}
static HRESULT STDMETHODCALLTYPE H_DrawIndexedPrimitiveUP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT mi, UINT nv, UINT pc, const void* i, D3DFORMAT f, const void* v, UINT st) {
    PerfDraw pf;
    BloomScope bl(d);
    if (bl.skip) return D3D_OK;
    if (BloomBlurReplace(d, [&] { o_DrawIndexedPrimitiveUP(d, t, mi, nv, pc, i, f, v, st); })) return D3D_OK;
    HeatScope hs(d);
    if (hs.skip) return D3D_OK;
    DiagDraw(d, v, st);
    MipCount();
    TraceDraw(d);
    Hud43Scope h(d, DrawInfo{ v, st, mi, nv });
    MsTouch();
    return PerfCall(pf, [&] { return o_DrawIndexedPrimitiveUP(d, t, mi, nv, pc, i, f, v, st); });
}

static HRESULT STDMETHODCALLTYPE H_SetViewport(IDirect3DDevice9* d, const D3DVIEWPORT9* v) {
    static D3DVIEWPORT9 seen[32];
    static int nseen;
    if (v && CanLog()) {
        bool known = false;
        for (int i = 0; i < nseen; i++)
            if (!memcmp(&seen[i], v, sizeof *v)) { known = true; break; }
        if (!known && nseen < 32) {
            seen[nseen++] = *v;
            g_logCount++;
            Log("SetViewport %lu,%lu %lux%lu z %.2f-%.2f", v->X, v->Y, v->Width, v->Height, v->MinZ, v->MaxZ);
        }
    }
    if (v && g_nBloomRT && !v->X && !v->Y) {
        IDirect3DSurface9* rt = nullptr;
        if (SUCCEEDED(o_GetRenderTarget(d, 0, &rt)) && rt) {
            BloomRT* b = BloomOfSurf(rt);
            rt->Release();
            if (b && v->Width == b->w && v->Height == b->h) {
                D3DVIEWPORT9 m = *v;
                m.Width = b->w * g_bloomRes;
                m.Height = b->h * g_bloomRes;
                return o_SetViewport(d, &m);
            }
        }
    }
    return o_SetViewport(d, v);
}

// The device vtable lives on the heap and d3d9 rewrites some of its entries (e.g. SetSamplerState
// during Reset) to switch fast paths, so the hooks are re-applied after Reset and on every Present;
// whatever d3d9 put there becomes the new "original".
static void HookDevice(IDirect3DDevice9* dev) {
    void** vt = *(void***)dev;
    static void** lastVt;
    struct { int i; void* hook; void** orig; } h[] = {
        { 16, (void*)H_Reset, (void**)&o_Reset },
        { 17, (void*)H_Present, (void**)&o_Present },
        { 21, (void*)H_SetGammaRamp, (void**)&o_SetGammaRamp },
        { 23, (void*)H_CreateTexture, (void**)&o_CreateTexture },
        { 24, (void*)H_CreateVolumeTexture, (void**)&o_CreateVolumeTexture },
        { 25, (void*)H_CreateCubeTexture, (void**)&o_CreateCubeTexture },
        { 26, (void*)H_CreateVertexBuffer, (void**)&o_CreateVertexBuffer },
        { 27, (void*)H_CreateIndexBuffer, (void**)&o_CreateIndexBuffer },
        { 28, (void*)H_CreateRenderTarget, (void**)&o_CreateRenderTarget },
        { 29, (void*)H_CreateDepthStencilSurface, (void**)&o_CreateDepthStencilSurface },
        { 32, (void*)H_GetRenderTargetData, (void**)&o_GetRenderTargetData },
        { 34, (void*)H_StretchRect, (void**)&o_StretchRect },
        { 36, (void*)H_CreateOffscreenPlainSurface, (void**)&o_CreateOffscreenPlainSurface },
        { 37, (void*)H_SetRenderTarget, (void**)&o_SetRenderTarget },
        { 38, (void*)H_GetRenderTarget, (void**)&o_GetRenderTarget },
        { 39, (void*)H_SetDepthStencilSurface, (void**)&o_SetDepthStencilSurface },
        { 40, (void*)H_GetDepthStencilSurface, (void**)&o_GetDepthStencilSurface },
        { 43, (void*)H_Clear, (void**)&o_Clear },
        { 47, (void*)H_SetViewport, (void**)&o_SetViewport },
        { 57, (void*)H_SetRenderState, (void**)&o_SetRenderState },
        { 65, (void*)H_SetTexture, (void**)&o_SetTexture },
        { 69, (void*)H_SetSamplerState, (void**)&o_SetSamplerState },
        { 81, (void*)H_DrawPrimitive, (void**)&o_DrawPrimitive },
        { 82, (void*)H_DrawIndexedPrimitive, (void**)&o_DrawIndexedPrimitive },
        { 83, (void*)H_DrawPrimitiveUP, (void**)&o_DrawPrimitiveUP },
        { 84, (void*)H_DrawIndexedPrimitiveUP, (void**)&o_DrawIndexedPrimitiveUP },
        { 91, (void*)H_CreateVertexShader, (void**)&o_CreateVertexShader },
        { 106, (void*)H_CreatePixelShader, (void**)&o_CreatePixelShader },
        { 107, (void*)H_SetPixelShader, (void**)&o_SetPixelShader },
    };
    int changed = 0;
    for (auto& e : h) {
        if (vt[e.i] == e.hook) continue;
        *e.orig = vt[e.i];
        Patch(vt, e.i, e.hook);
        changed++;
    }
    if (changed && (vt != lastVt || changed > 1)) Log("device vtable %p: %d hook(s) (re)applied", (void*)vt, changed);
    lastVt = vt;
}

static HRESULT STDMETHODCALLTYPE H_CreateDevice(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD behavior, D3DPRESENT_PARAMETERS* p, IDirect3DDevice9** out) {
    D3DADAPTER_IDENTIFIER9 id = {};
    d3d->GetAdapterIdentifier(adapter, 0, &id);
    Log("CreateDevice adapter %u \"%s\" type %u behavior 0x%lx focus %p", adapter, id.Description, type, behavior, (void*)focus);
    if (!g_gameWnd) g_gameWnd = p->hDeviceWindow ? p->hDeviceWindow : focus;
    EnumDisplayMonitors(nullptr, nullptr, LogMonitorCb, 0);
    LogPP("  params (game)", p);
    D3DPRESENT_PARAMETERS mine = *p;
    ApplyPP(d3d, adapter, type, &mine);
    MsPickType(d3d, adapter, type, &mine);
    LogPP("  params (used)", &mine);
    if ((PostEnabled() || g_hud43 || g_msType || BloomActive() || HeatActive() || g_bloomRes > 1) && (behavior & D3DCREATE_PUREDEVICE)) {
        behavior &= ~D3DCREATE_PUREDEVICE;  // state blocks (post-processing) and Get* calls (HUD43, MSAA)
        Log("  behavior 0x%lx (PUREDEVICE removed for post-processing / HUD43 / MSAA / Bloom / HeatHaze)", behavior);
    }
    HRESULT hr = E_FAIL;
    if (g_exFactory && mine.Windowed) {
        IDirect3DDevice9Ex* dx = nullptr;
        hr = ((IDirect3D9Ex*)d3d)->CreateDeviceEx(adapter, type, focus, behavior, &mine, nullptr, &dx);
        Log("  CreateDeviceEx (flip model, %u back buffers) -> 0x%08lx", mine.BackBufferCount, (unsigned long)hr);
        if (SUCCEEDED(hr) && dx) {
            g_exDevice = true;
            dx->SetMaximumFrameLatency(1);
            *out = dx;
        } else {  // back to the classic swap chain
            mine.SwapEffect = p->SwapEffect;
            mine.BackBufferCount = p->BackBufferCount;
            mine.Flags = p->Flags;
            g_exFactory = false;
        }
    }
    if (!g_exDevice) hr = o_CreateDevice(d3d, adapter, type, focus, behavior, &mine, out);
    if (FAILED(hr) && memcmp(&mine, p, sizeof mine)) {
        Log("  CreateDevice failed (0x%08lx) with the options: retrying with the game's parameters", (unsigned long)hr);
        hr = o_CreateDevice(d3d, adapter, type, focus, behavior, p, out);
    }
    Log("  -> 0x%08lx device %p", (unsigned long)hr, out ? (void*)*out : nullptr);
    if (SUCCEEDED(hr) && out && *out) {
        g_bbW = mine.BackBufferWidth; g_bbH = mine.BackBufferHeight;
        HookDevice(*out);
        RefreshBackBuffer(*out);
        MsStart(*out);
        MipReset();
        ApplyLodBias(*out);
    }
    return hr;
}

static void HookD3D(IDirect3D9* d3d) {
    void** vt = *(void***)d3d;
    if (vt[16] == (void*)H_CreateDevice) return;
    o_CreateDevice = (PFN_CreateDevice)Patch(vt, 16, (void*)H_CreateDevice);
}

static bool LoadReal() {
    if (g_real) return true;
    char path[MAX_PATH];
    GetSystemDirectoryA(path, MAX_PATH);
    strcat_s(path, "\\d3d9.dll");
    g_real = LoadLibraryA(path);
    Log("real d3d9: %s -> %p", path, (void*)g_real);
    return g_real != nullptr;
}

template <class T> static T Real(const char* name) { return LoadReal() ? (T)GetProcAddress(g_real, name) : nullptr; }

extern "C" IDirect3D9* WINAPI Proxy_Direct3DCreate9(UINT sdk) {
    IDirect3D9* d3d = nullptr;
    if (g_flipModel && g_borderless) {  // the flip model needs a windowed swap chain: Borderless=1
        auto fx = Real<HRESULT(WINAPI*)(UINT, IDirect3D9Ex**)>("Direct3DCreate9Ex");
        IDirect3D9Ex* ex = nullptr;
        HRESULT hr = fx ? fx(sdk, &ex) : E_NOTIMPL;
        Log("flip model: Direct3DCreate9Ex -> 0x%08lx", (unsigned long)hr);
        if (SUCCEEDED(hr) && ex) { d3d = ex; g_exFactory = true; }
    } else if (g_flipModel) Log("flip model: needs Borderless=1, off");
    if (!d3d) {
        auto fn = Real<IDirect3D9*(WINAPI*)(UINT)>("Direct3DCreate9");
        d3d = fn ? fn(sdk) : nullptr;
    }
    char mod[MAX_PATH] = "?";
    HMODULE caller = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)_ReturnAddress(), &caller);
    if (caller) GetModuleFileNameA(caller, mod, MAX_PATH);
    Log("Direct3DCreate9(%u) from %s -> %p", sdk, strrchr(mod, '\\') ? strrchr(mod, '\\') + 1 : mod, (void*)d3d);
    if (d3d) HookD3D(d3d);
    return d3d;
}
extern "C" HRESULT WINAPI Proxy_Direct3DCreate9Ex(UINT sdk, IDirect3D9Ex** out) {
    auto fn = Real<HRESULT(WINAPI*)(UINT, IDirect3D9Ex**)>("Direct3DCreate9Ex");
    return fn ? fn(sdk, out) : E_NOTIMPL;
}
extern "C" int WINAPI Proxy_D3DPERF_BeginEvent(D3DCOLOR c, LPCWSTR n) { auto f = Real<int(WINAPI*)(D3DCOLOR, LPCWSTR)>("D3DPERF_BeginEvent"); return f ? f(c, n) : 0; }
extern "C" int WINAPI Proxy_D3DPERF_EndEvent() { auto f = Real<int(WINAPI*)()>("D3DPERF_EndEvent"); return f ? f() : 0; }
extern "C" void WINAPI Proxy_D3DPERF_SetMarker(D3DCOLOR c, LPCWSTR n) { auto f = Real<void(WINAPI*)(D3DCOLOR, LPCWSTR)>("D3DPERF_SetMarker"); if (f) f(c, n); }
extern "C" void WINAPI Proxy_D3DPERF_SetRegion(D3DCOLOR c, LPCWSTR n) { auto f = Real<void(WINAPI*)(D3DCOLOR, LPCWSTR)>("D3DPERF_SetRegion"); if (f) f(c, n); }
extern "C" BOOL WINAPI Proxy_D3DPERF_QueryRepeatFrame() { auto f = Real<BOOL(WINAPI*)()>("D3DPERF_QueryRepeatFrame"); return f ? f() : FALSE; }
extern "C" void WINAPI Proxy_D3DPERF_SetOptions(DWORD o) { auto f = Real<void(WINAPI*)(DWORD)>("D3DPERF_SetOptions"); if (f) f(o); }
extern "C" DWORD WINAPI Proxy_D3DPERF_GetStatus() { auto f = Real<DWORD(WINAPI*)()>("D3DPERF_GetStatus"); return f ? f() : 0; }

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        HMODULE pinned;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&DllMain, &pinned);
        GetModuleFileNameA(h, g_dir, MAX_PATH);
        char* s = strrchr(g_dir, '\\');
        if (s) s[1] = 0;
        LoadConfig();
        char ini[MAX_PATH];
        sprintf_s(ini, "%sfsw_fix.ini", g_dir);
        if (GetPrivateProfileIntA("General", "Log", 1, ini)) {
            char lp[MAX_PATH];
            sprintf_s(lp, "%sfsw_d3d9.log", g_dir);
            fopen_s(&g_log, lp, "w");
        }
        QueryPerformanceFrequency(&g_freq);
        g_timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!g_timer) g_timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
        Log("FSW fix d3d9 proxy loaded. VSync=%d FrameLimit=%d Anisotropy=%d MSAA=%d Widescreen=%d FXAA=%d Sharpen=%.2f Borderless=%d HUD43=%d Bloom=%.2f HeatHaze=%d FlipModel=%d LodBias=%.2f Gamma=%d BloomResolution=%d", g_vsync, g_frameLimit, g_aniso, g_msaa, g_widescreen, g_fxaa, g_sharpen, g_borderless, g_hud43, g_bloom, g_heatHaze, g_flipModel, g_lodBias, g_gamma, g_bloomRes);
    }
    return TRUE;
}
