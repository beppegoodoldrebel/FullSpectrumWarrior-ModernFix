// dinput8.dll proxy for Full Spectrum Warrior (PC, 2004).
//
// The bug (see docs/input_bug.md): FSW.dll enumerates game controllers with
// EnumDevices(DI8DEVCLASS_GAMECTRL) and its callback (FSW.dll 0x10453c00) stores every
// device it can open into a 2-slot array at 0x10a24270 with no bound check. The counter
// lives right after the array (0x10a24278), so the 3rd controller overwrites the counter
// with a pointer and the 4th write lands anywhere. Modern PCs expose many HID "game
// controller" collections (wheels, throttles, RGB keyboards, VR emulators...), so in-game
// keyboard and mouse buttons stop working. Unplugging USB devices "fixed" it.
//
// This proxy loads the real dinput8.dll, wraps IDirectInput8A and filters the game-controller
// enumeration: never more than 2 devices, and by default none at all (fsw_fix.ini).

#define DIRECTINPUT_VERSION 0x0800
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dinput.h>
#include <stdio.h>
#include <stdarg.h>
#include <vector>
#include <string>
#include <intrin.h>

#pragma comment(linker, "/EXPORT:DirectInput8Create=_Proxy_DirectInput8Create@20")

static HMODULE g_self, g_real;
static FILE* g_log;
static char g_dir[MAX_PATH];

// [Input] Controllers: 0 = hide all game controllers (keyboard + mouse only, default: the PC game never binds pad buttons to commands)
//                      1 = gamepads only (DI8DEVTYPE_GAMEPAD), at most MaxControllers
//                      2 = any game controller, at most MaxControllers (original behaviour, capped)
static int g_controllers = 0;
static int g_maxControllers = 1;
static int g_logOn = 1;
// [Input] CoopFix: 1 = keyboard/mouse cooperative level forced to NONEXCLUSIVE|BACKGROUND
static int g_coopFix = 0;
// [General] InputLog: log DirectInput device activity (state changes, errors, 5 s summaries)
static int g_inputLog = 1;
// [General] FileLog: log the files the game opens on disk (fsw_files.log)
static int g_fileLog = 0;
// [Graphics] CameraDistance: the main camera's default distance from the squad (camera.ini _DefaultRadius,
// first value; the game ships 2.0). 0 = as the game, else 2.0 .. 4.0 (farther makes no sense).
static float g_camDist = 0.0f;

static void Log(const char* fmt, ...) {
    if (!g_log) return;
    va_list a; va_start(a, fmt); vfprintf(g_log, fmt, a); va_end(a);
    fputc('\n', g_log); fflush(g_log);
}

static void LoadConfig() {
    char ini[MAX_PATH];
    sprintf_s(ini, "%sfsw_fix.ini", g_dir);
    g_controllers = GetPrivateProfileIntA("Input", "Controllers", 0, ini);
    g_maxControllers = GetPrivateProfileIntA("Input", "MaxControllers", 1, ini);
    g_logOn = GetPrivateProfileIntA("General", "Log", 1, ini);
    g_inputLog = GetPrivateProfileIntA("General", "InputLog", 1, ini);
    g_coopFix = GetPrivateProfileIntA("Input", "CoopFix", 0, ini);
    g_fileLog = GetPrivateProfileIntA("General", "FileLog", 0, ini);
    char buf[32];
    GetPrivateProfileStringA("Graphics", "CameraDistance", "0", buf, sizeof buf, ini);
    g_camDist = (float)atof(buf);
    if (g_camDist <= 0.0f) g_camDist = 0.0f;
    else if (g_camDist < 2.0f) g_camDist = 2.0f;
    else if (g_camDist > 4.0f) g_camDist = 4.0f;
    if (g_maxControllers < 0) g_maxControllers = 0;
    if (g_maxControllers > 2) g_maxControllers = 2;  // the game's array has 2 slots
    if (g_controllers < 0 || g_controllers > 2) g_controllers = 0;
}

static const char* TypeName(DWORD t) {
    switch (GET_DIDEVICE_TYPE(t)) {
    case DI8DEVTYPE_DEVICE: return "device";
    case DI8DEVTYPE_MOUSE: return "mouse";
    case DI8DEVTYPE_KEYBOARD: return "keyboard";
    case DI8DEVTYPE_JOYSTICK: return "joystick";
    case DI8DEVTYPE_GAMEPAD: return "gamepad";
    case DI8DEVTYPE_DRIVING: return "driving";
    case DI8DEVTYPE_FLIGHT: return "flight";
    case DI8DEVTYPE_1STPERSON: return "1stperson";
    case DI8DEVTYPE_DEVICECTRL: return "devicectrl";
    case DI8DEVTYPE_SCREENPOINTER: return "screenpointer";
    case DI8DEVTYPE_REMOTE: return "remote";
    case DI8DEVTYPE_SUPPLEMENTAL: return "supplemental";
    }
    return "?";
}

static bool IsGameCtrl(DWORD t) {
    DWORD k = GET_DIDEVICE_TYPE(t);
    return k != DI8DEVTYPE_MOUSE && k != DI8DEVTYPE_KEYBOARD && k != DI8DEVTYPE_SCREENPOINTER;
}

static void DescribeWnd(HWND h, char* out, size_t n) {
    char cls[64] = "", title[64] = "";
    if (h) { GetClassNameA(h, cls, sizeof cls); GetWindowTextA(h, title, sizeof title); }
    DWORD pid = 0;
    if (h) GetWindowThreadProcessId(h, &pid);
    sprintf_s(out, n, "%p [%s] \"%s\" pid=%lu%s", (void*)h, cls, title, pid, pid == GetCurrentProcessId() ? " (game)" : "");
}

// Wraps the keyboard / mouse devices to log what DirectInput returns to the game.
class ProxyDev : public IDirectInputDevice8A {
    IDirectInputDevice8A* r;
    LONG refs = 1;
    const char* name;
    bool isKbd, isPad;
    unsigned polls = 0;
    DIJOYSTATE prevJoy = {};
    HRESULT lastAcq = 1, lastState = 1, lastData = 1;
    unsigned calls = 0, fails = 0, dataCalls = 0, dataEvents = 0, acqCalls = 0, moves = 0;
    unsigned changes = 0;
    DWORD lastSummary = 0;
    BYTE prevKeys[256] = {};
    BYTE prevBtn[8] = {};

    void Summary() {
        DWORD now = GetTickCount();
        if (now - lastSummary < 5000) return;
        lastSummary = now;
        char fg[200];
        DescribeWnd(GetForegroundWindow(), fg, sizeof fg);
        Log("[%s] 5s: GetDeviceState %u (fail %u) GetDeviceData %u (events %u) Acquire %u Poll %u moves %u | fg %s",
            name, calls, fails, dataCalls, dataEvents, acqCalls, polls, moves, fg);
        calls = fails = dataCalls = dataEvents = acqCalls = polls = moves = 0;
    }
public:
    ProxyDev(IDirectInputDevice8A* real, const char* n, bool kbd, bool pad = false) : r(real), name(n), isKbd(kbd), isPad(pad) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        HRESULT hr = r->QueryInterface(riid, ppv);
        if (SUCCEEDED(hr) && *ppv == (void*)r) { *ppv = this; AddRef(); r->Release(); }
        return hr;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG n = InterlockedDecrement(&refs);
        if (n == 0) { Log("[%s] released", name); r->Release(); delete this; }
        return n;
    }
    HRESULT STDMETHODCALLTYPE GetCapabilities(LPDIDEVCAPS c) override { return r->GetCapabilities(c); }
    HRESULT STDMETHODCALLTYPE EnumObjects(LPDIENUMDEVICEOBJECTSCALLBACKA cb, LPVOID p, DWORD f) override { return r->EnumObjects(cb, p, f); }
    HRESULT STDMETHODCALLTYPE GetProperty(REFGUID g, LPDIPROPHEADER h) override { return r->GetProperty(g, h); }
    HRESULT STDMETHODCALLTYPE SetProperty(REFGUID g, LPCDIPROPHEADER h) override {
        HRESULT hr = r->SetProperty(g, h);
        Log("[%s] SetProperty(%u) -> 0x%08lx", name, (unsigned)(UINT_PTR)&g, (unsigned long)hr);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE Acquire() override {
        HRESULT hr = r->Acquire();
        acqCalls++;
        if (hr != lastAcq) {
            char fg[200];
            DescribeWnd(GetForegroundWindow(), fg, sizeof fg);
            Log("[%s] Acquire -> 0x%08lx (fg %s)", name, (unsigned long)hr, fg);
            lastAcq = hr;
        }
        return hr;
    }
    HRESULT STDMETHODCALLTYPE Unacquire() override { return r->Unacquire(); }
    HRESULT STDMETHODCALLTYPE GetDeviceState(DWORD sz, LPVOID data) override {
        HRESULT hr = r->GetDeviceState(sz, data);
        calls++;
        if (FAILED(hr)) fails++;
        if (hr != lastState) { Log("[%s] GetDeviceState(%lu) -> 0x%08lx", name, sz, (unsigned long)hr); lastState = hr; }
        if (SUCCEEDED(hr) && g_inputLog && changes < 400) {
            if (isKbd && sz >= 256) {
                BYTE* k = (BYTE*)data;
                for (int i = 0; i < 256; i++)
                    if ((k[i] & 0x80) != (prevKeys[i] & 0x80)) {
                        Log("[%s] key 0x%02x %s", name, i, (k[i] & 0x80) ? "down" : "up");
                        changes++;
                    }
                memcpy(prevKeys, k, 256);
            } else if (isPad && sz >= sizeof(DIJOYSTATE)) {
                DIJOYSTATE* j = (DIJOYSTATE*)data;
                for (int i = 0; i < 32; i++)
                    if ((j->rgbButtons[i] & 0x80) != (prevJoy.rgbButtons[i] & 0x80)) {
                        Log("[%s] button %d %s", name, i, (j->rgbButtons[i] & 0x80) ? "down" : "up");
                        changes++;
                    }
                if (j->rgdwPOV[0] != prevJoy.rgdwPOV[0]) { Log("[%s] POV %ld", name, (long)j->rgdwPOV[0]); changes++; }
                LONG ax[6] = { j->lX, j->lY, j->lZ, j->lRx, j->lRy, j->lRz }, pv[6] = { prevJoy.lX, prevJoy.lY, prevJoy.lZ, prevJoy.lRx, prevJoy.lRy, prevJoy.lRz };
                bool axMoved = false;  // log the axes only on large moves (range is +-0x4000)
                for (int i = 0; i < 6; i++) if (labs(ax[i] - pv[i]) > 4000) axMoved = true;
                if (axMoved) {
                    Log("[%s] axes X %ld Y %ld Z %ld Rx %ld Ry %ld Rz %ld", name, ax[0], ax[1], ax[2], ax[3], ax[4], ax[5]);
                    changes++;
                }
                DIJOYSTATE keep = prevJoy;
                prevJoy = *j;
                if (!axMoved) { prevJoy.lX = keep.lX; prevJoy.lY = keep.lY; prevJoy.lZ = keep.lZ; prevJoy.lRx = keep.lRx; prevJoy.lRy = keep.lRy; prevJoy.lRz = keep.lRz; }
            } else if (!isKbd && !isPad && sz >= sizeof(DIMOUSESTATE)) {
                DIMOUSESTATE* m = (DIMOUSESTATE*)data;
                if (m->lX || m->lY) moves++;
                int nb = sz >= sizeof(DIMOUSESTATE2) ? 8 : 4;
                for (int i = 0; i < nb; i++)
                    if ((m->rgbButtons[i] & 0x80) != (prevBtn[i] & 0x80)) {
                        Log("[%s] button %d %s", name, i, (m->rgbButtons[i] & 0x80) ? "down" : "up");
                        prevBtn[i] = m->rgbButtons[i];
                        changes++;
                    }
                if (m->lZ) { Log("[%s] wheel %ld", name, m->lZ); changes++; }
            }
        }
        if (g_inputLog) Summary();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetDeviceData(DWORD cb, LPDIDEVICEOBJECTDATA d, LPDWORD n, DWORD f) override {
        HRESULT hr = r->GetDeviceData(cb, d, n, f);
        dataCalls++;
        if (SUCCEEDED(hr) && d && n) dataEvents += *n;
        if (hr != lastData) { Log("[%s] GetDeviceData -> 0x%08lx", name, (unsigned long)hr); lastData = hr; }
        if (g_inputLog) Summary();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SetDataFormat(LPCDIDATAFORMAT df) override {
        HRESULT hr = r->SetDataFormat(df);
        Log("[%s] SetDataFormat(size %lu, objs %lu) -> 0x%08lx", name, df ? df->dwDataSize : 0, df ? df->dwNumObjs : 0, (unsigned long)hr);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SetEventNotification(HANDLE h) override { return r->SetEventNotification(h); }
    HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND h, DWORD f) override {
        DWORD use = f;
        if (g_coopFix) use = (f & ~(DISCL_EXCLUSIVE | DISCL_FOREGROUND)) | DISCL_NONEXCLUSIVE | DISCL_BACKGROUND;
        HRESULT hr = r->SetCooperativeLevel(h, use);
        char w[200], fg[200];
        DescribeWnd(h, w, sizeof w);
        DescribeWnd(GetForegroundWindow(), fg, sizeof fg);
        Log("[%s] SetCooperativeLevel(hwnd %s, 0x%lx -> 0x%lx) -> 0x%08lx | fg %s", name, w, f, use, (unsigned long)hr, fg);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetObjectInfo(LPDIDEVICEOBJECTINSTANCEA o, DWORD a, DWORD b) override { return r->GetObjectInfo(o, a, b); }
    HRESULT STDMETHODCALLTYPE GetDeviceInfo(LPDIDEVICEINSTANCEA i) override { return r->GetDeviceInfo(i); }
    HRESULT STDMETHODCALLTYPE RunControlPanel(HWND h, DWORD f) override { return r->RunControlPanel(h, f); }
    HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE h, DWORD v, REFGUID g) override { return r->Initialize(h, v, g); }
    HRESULT STDMETHODCALLTYPE CreateEffect(REFGUID g, LPCDIEFFECT e, LPDIRECTINPUTEFFECT* o, LPUNKNOWN u) override { return r->CreateEffect(g, e, o, u); }
    HRESULT STDMETHODCALLTYPE EnumEffects(LPDIENUMEFFECTSCALLBACKA cb, LPVOID p, DWORD f) override { return r->EnumEffects(cb, p, f); }
    HRESULT STDMETHODCALLTYPE GetEffectInfo(LPDIEFFECTINFOA i, REFGUID g) override { return r->GetEffectInfo(i, g); }
    HRESULT STDMETHODCALLTYPE GetForceFeedbackState(LPDWORD s) override { return r->GetForceFeedbackState(s); }
    HRESULT STDMETHODCALLTYPE SendForceFeedbackCommand(DWORD c) override { return r->SendForceFeedbackCommand(c); }
    HRESULT STDMETHODCALLTYPE EnumCreatedEffectObjects(LPDIENUMCREATEDEFFECTOBJECTSCALLBACK cb, LPVOID p, DWORD f) override { return r->EnumCreatedEffectObjects(cb, p, f); }
    HRESULT STDMETHODCALLTYPE Escape(LPDIEFFESCAPE e) override { return r->Escape(e); }
    HRESULT STDMETHODCALLTYPE Poll() override { polls++; return r->Poll(); }
    HRESULT STDMETHODCALLTYPE SendDeviceData(DWORD cb, LPCDIDEVICEOBJECTDATA d, LPDWORD n, DWORD f) override { return r->SendDeviceData(cb, d, n, f); }
    HRESULT STDMETHODCALLTYPE EnumEffectsInFile(LPCSTR fn, LPDIENUMEFFECTSINFILECALLBACK cb, LPVOID p, DWORD f) override { return r->EnumEffectsInFile(fn, cb, p, f); }
    HRESULT STDMETHODCALLTYPE WriteEffectToFile(LPCSTR fn, DWORD n, LPDIFILEEFFECT e, DWORD f) override { return r->WriteEffectToFile(fn, n, e, f); }
    HRESULT STDMETHODCALLTYPE BuildActionMap(LPDIACTIONFORMATA a, LPCSTR u, DWORD f) override { return r->BuildActionMap(a, u, f); }
    HRESULT STDMETHODCALLTYPE SetActionMap(LPDIACTIONFORMATA a, LPCSTR u, DWORD f) override { return r->SetActionMap(a, u, f); }
    HRESULT STDMETHODCALLTYPE GetImageInfo(LPDIDEVICEIMAGEINFOHEADERA i) override { return r->GetImageInfo(i); }
};

struct EnumCollect {
    std::vector<DIDEVICEINSTANCEA> devs;
};

static BOOL CALLBACK CollectCb(LPCDIDEVICEINSTANCEA d, LPVOID ctx) {
    ((EnumCollect*)ctx)->devs.push_back(*d);
    return DIENUM_CONTINUE;
}

class ProxyDI8 : public IDirectInput8A {
    IDirectInput8A* r;
    LONG refs = 1;
public:
    explicit ProxyDI8(IDirectInput8A* real) : r(real) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        HRESULT hr = r->QueryInterface(riid, ppv);
        if (SUCCEEDED(hr) && *ppv == (void*)r) { *ppv = this; AddRef(); r->Release(); }
        return hr;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG n = InterlockedDecrement(&refs);
        if (n == 0) { r->Release(); delete this; }
        return n;
    }
    HRESULT STDMETHODCALLTYPE CreateDevice(REFGUID g, LPDIRECTINPUTDEVICE8A* dev, LPUNKNOWN outer) override {
        HRESULT hr = r->CreateDevice(g, dev, outer);
        bool kbd = IsEqualGUID(g, GUID_SysKeyboard), mouse = IsEqualGUID(g, GUID_SysMouse);
        Log("CreateDevice(%s) -> 0x%08lx", kbd ? "SysKeyboard" : mouse ? "SysMouse" : "other", (unsigned long)hr);
        if (SUCCEEDED(hr) && dev && *dev)
            *dev = new ProxyDev(*dev, kbd ? "kbd" : mouse ? "mouse" : "pad", kbd, !kbd && !mouse);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE EnumDevices(DWORD devType, LPDIENUMDEVICESCALLBACKA cb, LPVOID ref, DWORD flags) override {
        EnumCollect c;
        HRESULT hr = r->EnumDevices(devType, CollectCb, &c, flags);
        Log("EnumDevices(type=%lu, flags=0x%lx) -> 0x%08lx, %u device(s)", devType, flags, (unsigned long)hr, (unsigned)c.devs.size());
        if (FAILED(hr)) return hr;
        int passed = 0;
        for (auto& d : c.devs) {
            bool ctrl = IsGameCtrl(d.dwDevType);
            bool pass = true;
            if (ctrl) {
                if (g_controllers == 0) pass = false;
                else if (g_controllers == 1 && GET_DIDEVICE_TYPE(d.dwDevType) != DI8DEVTYPE_GAMEPAD) pass = false;
                if (pass && passed >= g_maxControllers) pass = false;
            }
            Log("  %s  [%s] \"%s\" / \"%s\"", pass ? "PASS" : "HIDE", TypeName(d.dwDevType), d.tszInstanceName, d.tszProductName);
            if (!pass) continue;
            if (ctrl) passed++;
            if (cb(&d, ref) == DIENUM_STOP) break;
        }
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetDeviceStatus(REFGUID g) override { return r->GetDeviceStatus(g); }
    HRESULT STDMETHODCALLTYPE RunControlPanel(HWND h, DWORD f) override { return r->RunControlPanel(h, f); }
    HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE h, DWORD v) override { return r->Initialize(h, v); }
    HRESULT STDMETHODCALLTYPE FindDevice(REFGUID g, LPCSTR n, LPGUID out) override { return r->FindDevice(g, n, out); }
    HRESULT STDMETHODCALLTYPE EnumDevicesBySemantics(LPCSTR u, LPDIACTIONFORMATA a, LPDIENUMDEVICESBYSEMANTICSCBA cb, LPVOID ref, DWORD f) override {
        return r->EnumDevicesBySemantics(u, a, cb, ref, f);
    }
    HRESULT STDMETHODCALLTYPE ConfigureDevices(LPDICONFIGUREDEVICESCALLBACK cb, LPDICONFIGUREDEVICESPARAMSA p, DWORD f, LPVOID ref) override {
        return r->ConfigureDevices(cb, p, f, ref);
    }
};

// Watches FSW.dll globals tied to input (see docs/input_bug.md) and logs their changes:
//   [[0x10737ec8]+0x19]  set to 1 by the render loop on D3DERR_DEVICENOTRESET (0x10458e73);
//                        the game calls SetInputEnabled(!flag) each frame
//   [[0x10737ec8]+0x04]  set together with +0x19
//   0x10a24260           input enabled (SetInputEnabled / OnActivate, 0x10454610)
static bool ReadByte(DWORD addr, BYTE* out) {
    __try { *out = *(volatile BYTE*)addr; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool ReadDword(DWORD addr, DWORD* out) {
    __try { *out = *(volatile DWORD*)addr; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// FSW.DLL is unloaded and reloaded by the Launcher (menu <-> mission) and is not always at its
// preferred base 0x10000000: addresses are rebased on its current load address each tick.
static DWORD WatchThread_Rebase(HMODULE fsw, DWORD va) { return (DWORD)(UINT_PTR)fsw + (va - 0x10000000); }

static DWORD WINAPI WatchThread(LPVOID) {
    int last19 = -1, last04 = -1, lastEn = -1;
    HMODULE lastFsw = nullptr;
    for (;;) {
        Sleep(50);
        HMODULE fsw = GetModuleHandleA("FSW.dll");
        if (fsw != lastFsw) {
            Log("[watch] t=%lu FSW.DLL base %p", GetTickCount(), (void*)fsw);
            lastFsw = fsw;
        }
        if (!fsw) continue;
        DWORD obj = 0;
        BYTE f19 = 0xff, f04 = 0xff, en = 0xff;
        if (ReadDword(WatchThread_Rebase(fsw, 0x10737ec8), &obj) && obj) { ReadByte(obj + 0x19, &f19); ReadByte(obj + 4, &f04); }
        ReadByte(WatchThread_Rebase(fsw, 0x10a24260), &en);
        if (f19 != last19 || f04 != last04 || en != lastEn) {
            Log("[watch] t=%lu obj=%08lx deviceNeedsReset(+0x19)=%d (+0x04)=%d inputEnabled=%d",
                GetTickCount(), obj, f19, f04, en);
            last19 = f19; last04 = f04; lastEn = en;
        }
    }
}

// The Launcher frees FSW.DLL (and with it this proxy) between menu and mission, then loads it
// again; the second time the loader binds FSW.DLL's import to the system dinput8.dll that is
// already in memory. So: this DLL pins itself, never calls the system DirectInput8Create, and
// patches the system one with a jump here, so every FSW.DLL instance gets the proxy.
extern "C" HRESULT WINAPI Proxy_DirectInput8Create(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);

static void LoadReal() {
    if (g_real) return;
    char path[MAX_PATH];
    GetSystemDirectoryA(path, MAX_PATH);  // SysWOW64 for this 32-bit process
    strcat_s(path, "\\dinput8.dll");
    g_real = LoadLibraryA(path);
    Log("real dinput8: %s -> %p", path, (void*)g_real);
    if (!g_real) return;
    BYTE* target = (BYTE*)GetProcAddress(g_real, "DirectInput8Create");
    DWORD old;
    if (target && VirtualProtect(target, 5, PAGE_EXECUTE_READWRITE, &old)) {
        target[0] = 0xE9;
        *(DWORD*)(target + 1) = (DWORD)((BYTE*)&Proxy_DirectInput8Create - (target + 5));
        VirtualProtect(target, 5, old, &old);
        FlushInstructionCache(GetCurrentProcess(), target, 5);
        Log("system DirectInput8Create at %p redirected to the proxy", (void*)target);
    } else {
        Log("could not patch system DirectInput8Create (%p)", (void*)target);
    }
    if (g_inputLog) CloseHandle(CreateThread(nullptr, 0, WatchThread, nullptr, 0, nullptr));
}

// ---- FileLog: names FSW.DLL asks its own file system for (PAK contents included)
// FSW.DLL's file open (0x103edde0, thiscall(name, mode)) looks a name up in its indexes and
// the loaded PAKs. With FileLog=1 the proxy hooks its entry, on each FSW.DLL instance (the
// Launcher reloads FSW.DLL between menu and mission), and logs every name without a path.
static FILE* g_flog;  // FileLog output (see below)
static void FileLogNote(const char* what, const char* path, DWORD access, bool ok, DWORD err, void* ret);
static HMODULE g_vfsPatched;   // the FSW.DLL instance currently patched
static BYTE* g_vfsResume;      // FSW 0x103edde6 (after the moved instruction)

static void __cdecl OnVfsOpen(const char* name, const char* mode) {
    if (g_flog && name && !strchr(name, '\\') && !strchr(name, '/')) FileLogNote("FSW open", name, mode && strchr(mode, 'w') ? GENERIC_WRITE : 0, true, 0, _ReturnAddress());
}

__declspec(naked) static void VfsOpenStub() {
    __asm {
        pushad
        push dword ptr [esp + 40]  // mode (pushad = 32 bytes, + return address)
        push dword ptr [esp + 40]  // name
        call OnVfsOpen
        add esp, 8
        popad
        sub esp, 0x108             // the instruction replaced by the jump
        jmp dword ptr [g_vfsResume]
    }
}

static void PatchVfs(HMODULE fsw) {
    if (!fsw || !g_flog) return;
    BYTE* open = (BYTE*)fsw + (0x103edde0 - 0x10000000);
    if (open[0] == 0xE9 && open + 5 + *(int*)(open + 1) == (BYTE*)&VfsOpenStub) return;  // this instance is done
    static const BYTE kOpen[] = { 0x81, 0xEC, 0x08, 0x01, 0x00, 0x00, 0x53, 0x57, 0x8B, 0xF9 };
    if (memcmp(open, kOpen, sizeof kOpen)) {
        if (g_vfsPatched != fsw) Log("FileLog: FSW.DLL at %p is not the known build, file open not hooked", (void*)fsw);
        g_vfsPatched = fsw;
        return;
    }
    g_vfsResume = open + 6;
    DWORD old;
    if (VirtualProtect(open, 6, PAGE_EXECUTE_READWRITE, &old)) {
        open[0] = 0xE9;
        *(DWORD*)(open + 1) = (DWORD)((BYTE*)&VfsOpenStub - (open + 5));
        open[5] = 0x90;
        VirtualProtect(open, 6, old, &old);
        FlushInstructionCache(GetCurrentProcess(), open, 6);
        Log("FileLog: file open of FSW.DLL at %p hooked", (void*)fsw);
    }
    g_vfsPatched = fsw;
}

// ---- Gamepad key names for KeyMap.txt
// FSW.DLL already turns gamepad buttons into virtual keys (0x10a + button, D-pad 0x12a..0x12d,
// controller processing 0x10453e70) and feeds them to the same key handler as the keyboard and
// mouse, but its key-name table (0x106de6d0, 0x67 entries of {name, code}, sorted once with qsort
// by 0x10321110 and searched with bsearch) has no names for them, so KeyMap.txt cannot bind them.
// The proxy appends PAD1..PAD16 and PADUP/PADRIGHT/PADDOWN/PADLEFT in the unused zero bytes after
// the table, raises the four "push 0x67" counts and clears the "sorted" flag (0x1078dc3c).
struct FswKeyName { const char* name; DWORD code; };
static const FswKeyName kPadNames[] = {
    { "PAD1", 0x10a }, { "PAD2", 0x10b }, { "PAD3", 0x10c }, { "PAD4", 0x10d }, { "PAD5", 0x10e }, { "PAD6", 0x10f },
    { "PAD7", 0x110 }, { "PAD8", 0x111 }, { "PAD9", 0x112 }, { "PAD10", 0x113 }, { "PAD11", 0x114 }, { "PAD12", 0x115 },
    { "PAD13", 0x116 }, { "PAD14", 0x117 }, { "PAD15", 0x118 }, { "PAD16", 0x119 },
    { "PADUP", 0x12a }, { "PADRIGHT", 0x12b }, { "PADDOWN", 0x12c }, { "PADLEFT", 0x12d },
};
static void PatchKeyNames(HMODULE fsw) {
    if (!fsw) return;
    BYTE* base = (BYTE*)fsw;
    auto at = [&](DWORD va) { return base + (va - 0x10000000); };
    const int oldN = 0x67, addN = sizeof kPadNames / sizeof kPadNames[0];
    // The Launcher reloads FSW.DLL for each mission, often at the same address: check the code,
    // not the module handle, to know whether this instance is patched.
    if (at(0x103210de)[0] == 0x6A && at(0x103210de)[1] == oldN + addN) return;
    FswKeyName* table = (FswKeyName*)at(0x106de6d0);
    const DWORD pushes[] = { 0x103210de, 0x10321133, 0x10321769, 0x103218b0 };
    bool ok = !IsBadReadPtr(table, (oldN + addN) * sizeof(FswKeyName)) &&
              table[0].name && !strcmp(table[0].name, "F1") && table[oldN - 1].code == 0x109 &&
              table[oldN - 1].name && !strcmp(table[oldN - 1].name, "WHEELDOWN");
    for (DWORD p : pushes) ok = ok && at(p)[0] == 0x6A && at(p)[1] == oldN;
    for (int i = 0; ok && i < addN; i++) ok = !table[oldN + i].name && !table[oldN + i].code;  // still free
    if (!ok) { Log("PadKeys: FSW.DLL at %p does not match, key names not added", (void*)fsw); return; }
    for (int i = 0; i < addN; i++) table[oldN + i] = kPadNames[i];
    for (DWORD p : pushes) {
        DWORD old;
        BYTE* q = at(p) + 1;
        if (VirtualProtect(q, 1, PAGE_EXECUTE_READWRITE, &old)) { *q = (BYTE)(oldN + addN); VirtualProtect(q, 1, old, &old); }
    }
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    *(BYTE*)at(0x1078dc3c) = 0;  // sort again (with the new entries) before the next lookup
    Log("PadKeys: PAD1..PAD16, PADUP/RIGHT/DOWN/LEFT added to the key names of FSW.DLL at %p", (void*)fsw);
}

// ---- Menu slider marker with wide aspect ratios
// When the renderer's aspect (0x106e6460, which the d3d9 proxy's Widescreen option sets to the
// real screen ratio) is >= 1.5 (0x106db548), the menu draw (0x10192a3d) sets 0x10736780 and the
// image draw (0x101af90a) squeezes every menu image to 75 % of its width around its own centre.
// The slider (CUISliderControl, 0x10186xxx) places its marker along the full, unsqueezed width,
// so the marker drifts off the squeezed bar towards the ends, and the mouse hit test and drag
// use the same unsqueezed positions. The proxy maps the marker images into the squeezed bar
// (around the slider's centre) and maps the mouse back the other way, only while aspect >= 1.5.
static DWORD* g_slAspect;     // FSW 0x106e6460 (float, compared as int: both positive)
static DWORD* g_slAspectMin;  // FSW 0x106db548
static BYTE* g_slDraw;        // FSW 0x10011bf3, image draw (thiscall, 1 arg)
static BYTE* g_slHitResume;   // FSW 0x10186763
static BYTE* g_slDragResume;  // FSW 0x1018686f
static const float kSlHalf = 0.5f, kSlS = 0.75f, kSl1mS = 0.25f, kSlInvS = 1.0f / 0.75f;

// Replaces "call image draw" for the marker images: esi = slider (+0x138 X, +0x140 width),
// ecx = image (+4 x, +0xc width, +0x18 flags, bit 1 = x is the centre).
__declspec(naked) static void SliderMarkerDraw() {
    __asm {
        push eax
        push edx
        mov eax, g_slAspect
        mov eax, [eax]
        mov edx, g_slAspectMin
        cmp eax, [edx]
        jl plain
        sub esp, 32
        movups xmmword ptr [esp], xmm6
        movups xmmword ptr [esp + 16], xmm7
        movss xmm7, dword ptr [esi + 0x140]
        mulss xmm7, dword ptr [kSlHalf]
        addss xmm7, dword ptr [esi + 0x138]      // slider centre
        test byte ptr [ecx + 0x18], 2
        jnz centred
        movss xmm6, dword ptr [ecx + 0xc]
        mulss xmm6, dword ptr [kSlHalf]
        subss xmm7, xmm6                         // centre - w/2
    centred:
        mulss xmm7, dword ptr [kSl1mS]
        movss xmm6, dword ptr [ecx + 4]
        mulss xmm6, dword ptr [kSlS]
        addss xmm6, xmm7                         // x' = s*x + (1-s)*(centre - w/2)
        movss dword ptr [ecx + 4], xmm6
        movups xmm6, xmmword ptr [esp]
        movups xmm7, xmmword ptr [esp + 16]
        add esp, 32
    plain:
        pop edx
        pop eax
        jmp dword ptr [g_slDraw]
    }
}

// Hit test (0x10186720): xmm4 = mouse x in pixels, xmm2 = screen width in pixels.
__declspec(naked) static void SliderHitStub() {
    __asm {
        cvtsi2ss xmm4, dword ptr [eax]           // moved instruction
        push eax
        push edx
        mov eax, g_slAspect
        mov eax, [eax]
        mov edx, g_slAspectMin
        cmp eax, [edx]
        jl plain
        sub esp, 16
        movups xmmword ptr [esp], xmm7
        movss xmm7, dword ptr [esi + 0x140]
        mulss xmm7, dword ptr [kSlHalf]
        addss xmm7, dword ptr [esi + 0x138]
        mulss xmm7, xmm2                         // slider centre in pixels
        subss xmm4, xmm7
        mulss xmm4, dword ptr [kSlInvS]
        addss xmm4, xmm7                         // mouse back to unsqueezed
        movups xmm7, xmmword ptr [esp]
        add esp, 16
    plain:
        pop edx
        pop eax
        subss xmm0, xmm1                         // moved instruction
        jmp dword ptr [g_slHitResume]
    }
}

// Drag (0x10186820): xmm2 = mouse x / screen width; xmm0 is reloaded right after.
__declspec(naked) static void SliderDragStub() {
    __asm {
        divss xmm2, xmm0                         // moved instruction
        push eax
        push edx
        mov eax, g_slAspect
        mov eax, [eax]
        mov edx, g_slAspectMin
        cmp eax, [edx]
        jl plain
        movss xmm0, dword ptr [esi + 0x140]
        mulss xmm0, dword ptr [kSlHalf]
        addss xmm0, dword ptr [esi + 0x138]      // slider centre
        subss xmm2, xmm0
        mulss xmm2, dword ptr [kSlInvS]
        addss xmm2, xmm0
    plain:
        pop edx
        pop eax
        cvtsi2ss xmm0, dword ptr [esi + 0x1b8]   // moved instruction
        jmp dword ptr [g_slDragResume]
    }
}

static void WriteCode(BYTE* p, const BYTE* code, size_t n) {
    DWORD old;
    if (VirtualProtect(p, n, PAGE_EXECUTE_READWRITE, &old)) {
        memcpy(p, code, n);
        VirtualProtect(p, n, old, &old);
        FlushInstructionCache(GetCurrentProcess(), p, n);
    }
}
static void JumpTo(BYTE* at, void* to, size_t len, bool call = false) {
    BYTE code[16];
    memset(code, 0x90, sizeof code);
    code[0] = call ? 0xE8 : 0xE9;
    *(DWORD*)(code + 1) = (DWORD)((BYTE*)to - (at + 5));
    WriteCode(at, code, len);
}

static void PatchSliderMarker(HMODULE fsw) {
    if (!fsw) return;
    BYTE* base = (BYTE*)fsw;
    auto at = [&](DWORD va) { return base + (va - 0x10000000); };
    static const BYTE kHit[] = { 0xF3, 0x0F, 0x2A, 0x20, 0xF3, 0x0F, 0x5C, 0xC1 };
    static const BYTE kDrag[] = { 0xF3, 0x0F, 0x5E, 0xD0, 0xF3, 0x0F, 0x2A, 0x86, 0xB8, 0x01, 0x00, 0x00 };
    BYTE* hit = at(0x1018675b);
    BYTE* drag = at(0x10186863);
    BYTE* call1 = at(0x10186c66);
    BYTE* call2 = at(0x10186cbe);
    BYTE* draw = at(0x10011bf3);
    if (hit[0] == 0xE9 && hit + 5 + *(int*)(hit + 1) == (BYTE*)&SliderHitStub) return;  // this instance is done
    bool ok = !memcmp(hit, kHit, sizeof kHit) && !memcmp(drag, kDrag, sizeof kDrag) &&
              call1[0] == 0xE8 && call1 + 5 + *(int*)(call1 + 1) == draw &&
              call2[0] == 0xE8 && call2 + 5 + *(int*)(call2 + 1) == draw &&
              *(float*)at(0x106db548) == 1.5f;
    if (!ok) { Log("SliderFix: FSW.DLL at %p does not match, not applied", (void*)fsw); return; }
    g_slAspect = (DWORD*)at(0x106e6460);
    g_slAspectMin = (DWORD*)at(0x106db548);
    g_slDraw = draw;
    g_slHitResume = hit + sizeof kHit;
    g_slDragResume = drag + sizeof kDrag;
    JumpTo(hit, (void*)&SliderHitStub, sizeof kHit);
    JumpTo(drag, (void*)&SliderDragStub, sizeof kDrag);
    JumpTo(call1, (void*)&SliderMarkerDraw, 5, true);
    JumpTo(call2, (void*)&SliderMarkerDraw, 5, true);
    Log("SliderFix: menu slider marker follows the squeezed bar (FSW.DLL at %p)", (void*)fsw);
}

// ---- CameraDistance: the main camera's settings are read from camera.ini (inside the chapter PAK)
// by 0x101ff100; _DefaultRadius goes through the ini reader 0x103edce0 (cdecl, varargs:
// ini, key, " = %f, %f", &radius, &second; -1 when the key is missing) into camera +0x1dc/+0x1e0.
// That one call (0x101ff13f) is redirected here: the game's reader runs, then the radius is ours.
typedef int(__cdecl* PFN_IniRead)(void*, const char*, const char*, float*, float*);
static PFN_IniRead g_iniRead;
static int __cdecl CamRadiusRead(void* ini, const char* key, const char* fmt, float* radius, float* second) {
    int r = g_iniRead(ini, key, fmt, radius, second);
    static int logged;
    if (logged++ < 3) Log("CameraDistance: camera.ini _DefaultRadius %.2f (read %d) -> %.2f", *radius, r, g_camDist);
    *radius = g_camDist;
    return r;
}
static void PatchCameraDistance(HMODULE fsw) {
    if (!fsw || g_camDist <= 0.0f) return;
    BYTE* base = (BYTE*)fsw;
    auto at = [&](DWORD va) { return base + (va - 0x10000000); };
    BYTE* call = at(0x101ff13f);
    BYTE* key = at(0x101ff139);
    if (call[0] == 0xE8 && call + 5 + *(int*)(call + 1) == (BYTE*)&CamRadiusRead) return;  // this instance is done
    bool ok = call[0] == 0xE8 && call + 5 + *(int*)(call + 1) == at(0x103edce0) &&
              key[0] == 0x68 && *(DWORD*)(key + 1) == (DWORD)(ULONG_PTR)at(0x10619e7c) &&
              !strcmp((const char*)at(0x10619e7c), "_DefaultRadius");
    if (!ok) { Log("CameraDistance: FSW.DLL at %p does not match, not applied", (void*)fsw); return; }
    g_iniRead = (PFN_IniRead)at(0x103edce0);
    JumpTo(call, (void*)&CamRadiusRead, 5, true);
    Log("CameraDistance: %.2f (FSW.DLL at %p)", g_camDist, (void*)fsw);
}

static const CLSID CLSID_DirectInput8_ = { 0x25E609E4, 0xB259, 0x11CF, { 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } };
typedef HRESULT(WINAPI* PFN_GetClassObject)(REFCLSID, REFIID, LPVOID*);

extern "C" HRESULT WINAPI Proxy_DirectInput8Create(HINSTANCE inst, DWORD ver, REFIID riid, LPVOID* out, LPUNKNOWN outer) {
    static int instanceNo = 0;
    LoadReal();
    if (!g_real || !out) return E_FAIL;
    *out = nullptr;
    // Same object DirectInput8Create builds, made through the class factory (no recursion
    // into the patched export).
    auto gco = (PFN_GetClassObject)GetProcAddress(g_real, "DllGetClassObject");
    if (!gco) return E_FAIL;
    IClassFactory* cf = nullptr;
    HRESULT hr = gco(CLSID_DirectInput8_, IID_IClassFactory, (void**)&cf);
    if (SUCCEEDED(hr)) {
        hr = cf->CreateInstance(outer, riid, out);
        cf->Release();
    }
    if (SUCCEEDED(hr) && *out) {
        hr = ((IDirectInput8A*)*out)->Initialize(inst, ver);  // A and W share this slot
        if (FAILED(hr)) { ((IUnknown*)*out)->Release(); *out = nullptr; }
    }
    char mod[MAX_PATH] = "?";
    HMODULE caller = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)_ReturnAddress(), &caller);
    if (caller) GetModuleFileNameA(caller, mod, MAX_PATH);
    Log("DirectInput8Create #%d (ver=0x%lx, caller %s at %p) -> 0x%08lx",
        ++instanceNo, ver, strrchr(mod, '\\') ? strrchr(mod, '\\') + 1 : mod, (void*)caller, (unsigned long)hr);
    PatchVfs(GetModuleHandleA("FSW.DLL"));  // the caller can be the Steam overlay's hook, not FSW.DLL
    PatchKeyNames(GetModuleHandleA("FSW.DLL"));
    PatchSliderMarker(GetModuleHandleA("FSW.DLL"));
    PatchCameraDistance(GetModuleHandleA("FSW.DLL"));
    if (SUCCEEDED(hr) && *out && IsEqualGUID(riid, IID_IDirectInput8A))
        *out = static_cast<IDirectInput8A*>(new ProxyDI8((IDirectInput8A*)*out));
    return hr;
}

// ---- [General] FileLog: which files the game tries to open on disk (fsw_files.log)
// kernel32's CreateFileA/W, GetFileAttributesA and FindFirstFileA are stubs that jump through
// a pointer slot (jmp [kernelbase!X]); the slot is redirected here, so every module that
// imports them from kernel32 (each FSW.DLL instance too) is seen. Each path + result is
// logged once, with the calling module and its offset.
static CRITICAL_SECTION g_flCs;
static std::vector<std::string>* g_flSeen;
static __declspec(thread) bool t_inFileLog;

typedef HANDLE(WINAPI* PFN_CreateFileA)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef HANDLE(WINAPI* PFN_CreateFileW)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef DWORD(WINAPI* PFN_GetFileAttributesA)(LPCSTR);
typedef HANDLE(WINAPI* PFN_FindFirstFileA)(LPCSTR, LPWIN32_FIND_DATAA);
static PFN_CreateFileA o_CreateFileA;
static PFN_CreateFileW o_CreateFileW;
static PFN_GetFileAttributesA o_GetFileAttributesA;
static PFN_FindFirstFileA o_FindFirstFileA;

static void FileLogNote(const char* what, const char* path, DWORD access, bool ok, DWORD err, void* ret) {
    if (!g_flog || !path || t_inFileLog) return;
    t_inFileLog = true;
    char key[MAX_PATH + 48];
    sprintf_s(key, "%s|%s|%c|%s", what, path, access & GENERIC_WRITE ? 'w' : 'r', ok ? "ok" : "missing");
    for (char* c = key; *c; c++) *c = (char)tolower((unsigned char)*c);
    // Only the seen-list is under g_flCs. The module lookup below takes the loader lock: doing it
    // inside g_flCs deadlocked the game when another thread (Steam Input) opened a file while
    // holding the loader lock (2026-12-08).
    EnterCriticalSection(&g_flCs);
    bool fresh = g_flSeen->size() < 20000;
    for (auto& s : *g_flSeen) if (s == key) { fresh = false; break; }
    if (fresh) g_flSeen->push_back(key);
    LeaveCriticalSection(&g_flCs);
    if (fresh) {
        HMODULE m = nullptr;
        char mod[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)ret, &m) && m) {
            GetModuleFileNameA(m, mod, MAX_PATH);
        }
        const char* mn = strrchr(mod, '\\') ? strrchr(mod, '\\') + 1 : mod;
        SYSTEMTIME st;
        GetLocalTime(&st);
        fprintf(g_flog, "%02d:%02d:%02d %-16s %-5s %-8s %s  (%s+0x%lx%s)\n", st.wHour, st.wMinute, st.wSecond, what,
                access & GENERIC_WRITE ? "write" : "read", ok ? "ok" : "MISSING", path, mn,
                (unsigned long)((UINT_PTR)ret - (UINT_PTR)m), ok ? "" : err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND ? "" : ", other error");
        fflush(g_flog);
    }
    t_inFileLog = false;
}

static HANDLE WINAPI H_CreateFileA(LPCSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t) {
    void* ret = _ReturnAddress();
    HANDLE h = o_CreateFileA(p, a, s, sa, c, f, t);
    DWORD e = GetLastError();
    FileLogNote("CreateFileA", p, a, h != INVALID_HANDLE_VALUE, e, ret);
    SetLastError(e);
    return h;
}
static HANDLE WINAPI H_CreateFileW(LPCWSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t) {
    void* ret = _ReturnAddress();
    HANDLE h = o_CreateFileW(p, a, s, sa, c, f, t);
    DWORD e = GetLastError();
    if (p && !t_inFileLog) {
        char n[MAX_PATH * 2];
        WideCharToMultiByte(CP_ACP, 0, p, -1, n, sizeof n, nullptr, nullptr);
        FileLogNote("CreateFileW", n, a, h != INVALID_HANDLE_VALUE, e, ret);
    }
    SetLastError(e);
    return h;
}
static DWORD WINAPI H_GetFileAttributesA(LPCSTR p) {
    void* ret = _ReturnAddress();
    DWORD r = o_GetFileAttributesA(p);
    DWORD e = GetLastError();
    FileLogNote("GetFileAttributes", p, 0, r != INVALID_FILE_ATTRIBUTES, e, ret);
    SetLastError(e);
    return r;
}
static HANDLE WINAPI H_FindFirstFileA(LPCSTR p, LPWIN32_FIND_DATAA d) {
    void* ret = _ReturnAddress();
    HANDLE h = o_FindFirstFileA(p, d);
    DWORD e = GetLastError();
    FileLogNote("FindFirstFile", p, 0, h != INVALID_HANDLE_VALUE, e, ret);
    SetLastError(e);
    return h;
}

// Finds the "jmp dword ptr [slot]" (FF 25) in the first bytes of a kernel32 export and points
// the slot at `hook`. Returns the previous target, or null if the export has another shape.
static void* HookKernelStub(const char* name, void* hook) {
    BYTE* p = (BYTE*)GetProcAddress(GetModuleHandleA("kernel32.dll"), name);
    if (!p) return nullptr;
    for (int i = 0; i < 16; i++) {
        if (p[i] == 0xFF && p[i + 1] == 0x25) {
            void** slot = *(void***)(p + i + 2);
            DWORD old;
            if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return nullptr;
            void* prev = *slot;
            *slot = hook;
            VirtualProtect(slot, sizeof(void*), old, &old);
            return prev;
        }
        if (p[i] == 0xC3 || p[i] == 0xC2) break;
    }
    return nullptr;
}

static void FileLogStart() {
    if (!g_fileLog) return;
    char lp[MAX_PATH];
    sprintf_s(lp, "%sfsw_files.log", g_dir);
    if (fopen_s(&g_flog, lp, "w") || !g_flog) return;
    InitializeCriticalSection(&g_flCs);
    g_flSeen = new std::vector<std::string>();
    o_CreateFileA = (PFN_CreateFileA)HookKernelStub("CreateFileA", (void*)H_CreateFileA);
    o_CreateFileW = (PFN_CreateFileW)HookKernelStub("CreateFileW", (void*)H_CreateFileW);
    o_GetFileAttributesA = (PFN_GetFileAttributesA)HookKernelStub("GetFileAttributesA", (void*)H_GetFileAttributesA);
    o_FindFirstFileA = (PFN_FindFirstFileA)HookKernelStub("FindFirstFileA", (void*)H_FindFirstFileA);
    fprintf(g_flog, "FSW fix: files opened through kernel32 (each path/result once). Hooks: CreateFileA %s, CreateFileW %s, GetFileAttributesA %s, FindFirstFileA %s\n",
            o_CreateFileA ? "on" : "FAILED", o_CreateFileW ? "on" : "FAILED", o_GetFileAttributesA ? "on" : "FAILED", o_FindFirstFileA ? "on" : "FAILED");
    fflush(g_flog);
    Log("FileLog: writing fsw_files.log (CreateFileA %s)", o_CreateFileA ? "hooked" : "NOT hooked");
}

// KeyMap.txt is read before DirectInput is created, and one unknown key name makes the game drop
// the whole file and use its built-in bindings. So the pad key names are added as soon as each
// FSW.DLL instance is mapped: now (the first instance imports this DLL) and through the loader's
// DLL notifications for the instances the Launcher loads later.
struct LDR_UNICODE { USHORT Length, MaximumLength; PWSTR Buffer; };
struct LDR_DLL_NOTIFICATION { ULONG Flags; const LDR_UNICODE* FullDllName; const LDR_UNICODE* BaseDllName; PVOID DllBase; ULONG SizeOfImage; };
typedef VOID(CALLBACK* PLDR_NOTIFY)(ULONG reason, const LDR_DLL_NOTIFICATION* data, PVOID ctx);
typedef LONG(NTAPI* PFN_LdrRegisterDllNotification)(ULONG flags, PLDR_NOTIFY cb, PVOID ctx, PVOID* cookie);

static VOID CALLBACK OnDllNotification(ULONG reason, const LDR_DLL_NOTIFICATION* d, PVOID) {
    if (reason != 1 || !d || !d->BaseDllName || !d->BaseDllName->Buffer) return;  // 1 = loaded
    if (d->BaseDllName->Length == 7 * sizeof(WCHAR) && !_wcsnicmp(d->BaseDllName->Buffer, L"FSW.dll", 7))
    {
        PatchKeyNames((HMODULE)d->DllBase);
        PatchSliderMarker((HMODULE)d->DllBase);
        PatchCameraDistance((HMODULE)d->DllBase);
    }
}

static void WatchFswLoads() {
    PatchKeyNames(GetModuleHandleA("FSW.dll"));
    PatchSliderMarker(GetModuleHandleA("FSW.dll"));
    PatchCameraDistance(GetModuleHandleA("FSW.dll"));
    auto reg = (PFN_LdrRegisterDllNotification)GetProcAddress(GetModuleHandleA("ntdll.dll"), "LdrRegisterDllNotification");
    PVOID cookie = nullptr;
    LONG st = reg ? reg(0, OnDllNotification, nullptr, &cookie) : -1;
    if (st != 0) Log("PadKeys: LdrRegisterDllNotification failed (0x%08lx)", (unsigned long)st);
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = h;
        DisableThreadLibraryCalls(h);
        HMODULE pinned;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&DllMain, &pinned);
        GetModuleFileNameA(h, g_dir, MAX_PATH);
        char* s = strrchr(g_dir, '\\');
        if (s) s[1] = 0;
        LoadConfig();
        if (g_logOn) {
            char lp[MAX_PATH];
            sprintf_s(lp, "%sfsw_fix.log", g_dir);
            fopen_s(&g_log, lp, "w");
        }
        Log("FSW fix dinput8 proxy loaded. Controllers=%d MaxControllers=%d CoopFix=%d InputLog=%d FileLog=%d CameraDistance=%.2f",
            g_controllers, g_maxControllers, g_coopFix, g_inputLog, g_fileLog, g_camDist);
        FileLogStart();
        WatchFswLoads();
    } else if (reason == DLL_PROCESS_DETACH) {
        if (g_log) fclose(g_log);
    }
    return TRUE;
}
