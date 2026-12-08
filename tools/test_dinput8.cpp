// Test for the dinput8 proxy: loads it like FSW.DLL, calls its export, then calls the SYSTEM
// DirectInput8Create (what the reloaded FSW.DLL ends up using) and checks both go through the
// proxy (see fsw_fix.log next to the proxy DLL). Usage: test_dinput8.exe path\to\dinput8.dll
#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <dinput.h>
#include <stdio.h>

typedef HRESULT(WINAPI* PFN)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);

static BOOL CALLBACK Cb(LPCDIDEVICEINSTANCEA d, LPVOID) { printf("    game sees: %s\n", d->tszProductName); return DIENUM_CONTINUE; }

static void Use(PFN fn, const char* what) {
    IDirectInput8A* di = nullptr;
    HRESULT hr = fn(GetModuleHandleA(nullptr), 0x800, IID_IDirectInput8A, (void**)&di, nullptr);
    printf("%s: hr=%08lx di=%p\n", what, (unsigned long)hr, (void*)di);
    if (!di) return;
    IDirectInputDevice8A* kb = nullptr;
    hr = di->CreateDevice(GUID_SysKeyboard, &kb, nullptr);
    printf("  CreateDevice(kbd) hr=%08lx\n", (unsigned long)hr);
    if (kb) { kb->SetDataFormat(&c_dfDIKeyboard); kb->Release(); }
    di->EnumDevices(DI8DEVCLASS_GAMECTRL, Cb, nullptr, DIEDFL_ATTACHEDONLY);
    di->Release();
}

int main(int argc, char** argv) {
    HMODULE proxy = LoadLibraryA(argv[1]);
    printf("proxy %p\n", (void*)proxy);
    Use((PFN)GetProcAddress(proxy, "DirectInput8Create"), "via proxy export");
    FreeLibrary(proxy);  // like the Launcher freeing FSW.DLL: the proxy must stay (pinned)
    char sys[MAX_PATH];
    GetSystemDirectoryA(sys, MAX_PATH);
    strcat_s(sys, "\\dinput8.dll");
    HMODULE real = LoadLibraryA(sys);
    Use((PFN)GetProcAddress(real, "DirectInput8Create"), "via SYSTEM export");
    printf("proxy still loaded: %s\n", GetModuleHandleA(argv[1]) ? "yes" : "no");
    return 0;
}
