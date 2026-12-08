// MSAA test for the d3d9 proxy, shaped like FSW: the scene is drawn into a back-buffer-sized
// render-target texture with the auto depth buffer, then composited 1:1 into the back buffer;
// a green triangle is drawn straight into the back buffer. The back buffer is read back with
// GetRenderTargetData before Present and the edge pixels with in-between values are counted
// (0 without MSAA). Also checks depth testing, that GetRenderTarget / GetDepthStencilSurface
// give back the game's own surfaces, and a Reset in the middle.
// Usage: test_msaa.exe path\to\d3d9.dll [out.bmp]
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>

typedef IDirect3D9*(WINAPI* PFN)(UINT);
static const UINT W = 320, H = 200;
static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); g_fail++; } } while (0)

struct V { float x, y, z, rhw; DWORD c; };
struct TV { float x, y, z, rhw, u, v; };

int main(int argc, char** argv) {
    HMODULE proxy = LoadLibraryA(argv[1]);
    PFN create = (PFN)GetProcAddress(proxy, "Direct3DCreate9");
    HWND w = CreateWindowA("STATIC", "test", WS_POPUP | WS_VISIBLE, 0, 0, W, H, 0, 0, 0, 0);
    IDirect3D9* d3d = create(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp = {};
    pp.BackBufferWidth = W; pp.BackBufferHeight = H; pp.BackBufferFormat = D3DFMT_A8R8G8B8;
    pp.BackBufferCount = 1; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.hDeviceWindow = w; pp.Windowed = TRUE;
    pp.EnableAutoDepthStencil = TRUE; pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    pp.Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER; pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    IDirect3DDevice9* dev = nullptr;
    HRESULT hr = d3d->CreateDevice(0, D3DDEVTYPE_HAL, w, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_PUREDEVICE, &pp, &dev);
    printf("CreateDevice %08lx\n", (unsigned long)hr);
    if (!dev) return 1;

    V white[3] = { { 20, 180, 0.5f, 1, 0xffffffff }, { 300, 30, 0.5f, 1, 0xffffffff }, { 290, 190, 0.5f, 1, 0xffffffff } };
    // red quad behind the white triangle (z 0.7, drawn after it): hidden where they overlap
    V red[4] = { { 20, 100, 0.7f, 1, 0xffff0000 }, { 120, 100, 0.7f, 1, 0xffff0000 }, { 20, 170, 0.7f, 1, 0xffff0000 }, { 120, 170, 0.7f, 1, 0xffff0000 } };
    V green[3] = { { 10, 10, 0.1f, 1, 0xff00ff00 }, { 150, 20, 0.1f, 1, 0xff00ff00 }, { 30, 90, 0.1f, 1, 0xff00ff00 } };
    TV quad[4] = { { -0.5f, -0.5f, 0.9f, 1, 0, 0 }, { W - 0.5f, -0.5f, 0.9f, 1, 1, 0 }, { -0.5f, H - 0.5f, 0.9f, 1, 0, 1 }, { W - 0.5f, H - 0.5f, 0.9f, 1, 1, 1 } };

    IDirect3DTexture9* rtTex = nullptr;
    IDirect3DSurface9 *rt = nullptr, *bb = nullptr, *ds = nullptr, *sys = nullptr;
    auto makeRes = [&]() {
        dev->CreateTexture(W, H, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rtTex, nullptr);
        rtTex->GetSurfaceLevel(0, &rt);
        dev->GetRenderTarget(0, &bb);
        dev->GetDepthStencilSurface(&ds);
    };
    auto freeRes = [&]() { rt->Release(); rtTex->Release(); bb->Release(); ds->Release(); rt = bb = ds = nullptr; rtTex = nullptr; };
    makeRes();
    dev->CreateOffscreenPlainSurface(W, H, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, nullptr);

    int edgeGrey = 0, edgeGreen = 0;
    DWORD px[3] = {};
    for (int frame = 0; frame < 100; frame++) {
        if (frame == 50) {
            freeRes();
            hr = dev->Reset(&pp);
            printf("Reset %08lx\n", (unsigned long)hr);
            makeRes();
        }
        // scene into the render-target texture
        dev->SetRenderTarget(0, rt);
        IDirect3DSurface9* got = nullptr;
        dev->GetRenderTarget(0, &got);
        if (frame == 0 || frame == 60) CHECK(got == rt, "GetRenderTarget gives %p, the game bound %p", (void*)got, (void*)rt);
        if (got) got->Release();
        dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff000000, 1, 0);
        dev->BeginScene();
        dev->SetRenderState(D3DRS_ZENABLE, TRUE);
        dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
        dev->SetRenderState(D3DRS_LIGHTING, FALSE);
        dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
        dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, white, sizeof(V));
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, red, sizeof(V));
        dev->EndScene();
        // composite into the back buffer, 1:1 with point sampling, then a triangle drawn there directly
        dev->SetRenderTarget(0, bb);
        dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff000000, 1, 0);
        dev->BeginScene();
        dev->SetTexture(0, rtTex);
        dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(TV));
        dev->SetTexture(0, nullptr);
        dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
        dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, green, sizeof(V));
        dev->EndScene();
        IDirect3DSurface9* gds = nullptr;
        dev->GetDepthStencilSurface(&gds);
        if (frame == 0 || frame == 60) CHECK(gds == ds, "GetDepthStencilSurface gives %p, the game's is %p", (void*)gds, (void*)ds);
        if (gds) gds->Release();
        if (frame == 99) {
            hr = dev->GetRenderTargetData(bb, sys);
            CHECK(SUCCEEDED(hr), "GetRenderTargetData %08lx", (unsigned long)hr);
            D3DLOCKED_RECT lr;
            sys->LockRect(&lr, nullptr, D3DLOCK_READONLY);
            auto at = [&](UINT x, UINT y) { return ((DWORD*)((BYTE*)lr.pBits + y * lr.Pitch))[x] & 0xffffff; };
            for (UINT y = 0; y < H; y++)
                for (UINT x = 0; x < W; x++) {
                    DWORD c = at(x, y);
                    BYTE r = (BYTE)(c >> 16), g = (BYTE)(c >> 8), b = (BYTE)c;
                    if (r == g && g == b && r > 20 && r < 235) edgeGrey++;
                    if (!r && !b && g > 20 && g < 235) edgeGreen++;
                }
            px[0] = at(100, 160); px[1] = at(40, 110); px[2] = at(203, 133);
            if (argc > 2) {
                FILE* f = fopen(argv[2], "wb");
                BITMAPFILEHEADER fh = { 0x4D42, (DWORD)(54 + W * H * 4), 0, 0, 54 };
                BITMAPINFOHEADER ih = { 40, (LONG)W, -(LONG)H, 1, 32, BI_RGB };
                fwrite(&fh, sizeof fh, 1, f); fwrite(&ih, sizeof ih, 1, f);
                for (UINT y = 0; y < H; y++) fwrite((BYTE*)lr.pBits + y * lr.Pitch, 4, W, f);
                fclose(f);
            }
            sys->UnlockRect();
        }
        dev->Present(0, 0, 0, 0);
    }
    printf("edge pixels with in-between values: %d grey (render-target texture), %d green (back buffer)\n", edgeGrey, edgeGreen);
    printf("pixels: white over red %06lx, red alone %06lx, white %06lx\n", px[0], px[1], px[2]);
    CHECK(px[0] == 0xffffff, "depth: the red quad behind the triangle shows through");
    CHECK(px[1] == 0xff0000, "red quad missing");
    CHECK(px[2] == 0xffffff, "white triangle missing");
    if (argc > 3) {  // expected: "aa" or "noaa"
        bool aa = !strcmp(argv[3], "aa");
        CHECK(aa ? edgeGrey > 100 && edgeGreen > 50 : !edgeGrey && !edgeGreen, "antialiasing %s expected", aa ? "" : "not");
    }
    freeRes();
    sys->Release();
    ULONG left = dev->Release();
    d3d->Release();
    printf("device refs left %lu\n%s\n", left, g_fail ? "SOME CHECKS FAILED" : "all checks passed");
    return g_fail ? 1 : 0;
}
