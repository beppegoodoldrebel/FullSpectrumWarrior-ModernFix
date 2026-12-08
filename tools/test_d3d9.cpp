#include <math.h>
// Test for the d3d9 proxy: creates a device the way Launcher.exe does (windowed here), draws a few
// frames, resets once. With "shot out.bmp" it draws a white triangle on black with a COPY swap
// chain and saves the back buffer after Present (to see FXAA).
// Usage: test_d3d9.exe path\to\d3d9.dll [shot out.bmp]   (log: fsw_d3d9.log next to the dll)
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <string.h>

typedef IDirect3D9*(WINAPI* PFN)(UINT);

static void SaveBmp(IDirect3DDevice9* dev, const char* path) {
    IDirect3DSurface9 *bb = nullptr, *sys = nullptr;
    dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
    D3DSURFACE_DESC d;
    bb->GetDesc(&d);
    dev->CreateOffscreenPlainSurface(d.Width, d.Height, d.Format, D3DPOOL_SYSTEMMEM, &sys, nullptr);
    HRESULT hr = dev->GetRenderTargetData(bb, sys);
    D3DLOCKED_RECT lr;
    sys->LockRect(&lr, nullptr, D3DLOCK_READONLY);
    FILE* f = fopen(path, "wb");
    BITMAPFILEHEADER fh = { 0x4D42, (DWORD)(54 + d.Width * d.Height * 4), 0, 0, 54 };
    BITMAPINFOHEADER ih = { 40, (LONG)d.Width, -(LONG)d.Height, 1, 32, BI_RGB };
    fwrite(&fh, sizeof fh, 1, f); fwrite(&ih, sizeof ih, 1, f);
    for (UINT y = 0; y < d.Height; y++) fwrite((BYTE*)lr.pBits + y * lr.Pitch, 4, d.Width, f);
    fclose(f);
    sys->UnlockRect();
    printf("saved %s (%08lx)\n", path, (unsigned long)hr);
    sys->Release(); bb->Release();
}

int main(int argc, char** argv) {
    bool shot = argc > 3 && !strcmp(argv[2], "shot");
    bool fs = argc > 2 && !strcmp(argv[argc - 1], "fs");  // ask for exclusive fullscreen (Borderless=1 turns it into a window)
    HMODULE proxy = LoadLibraryA(argv[1]);
    PFN create = (PFN)GetProcAddress(proxy, "Direct3DCreate9");
    HWND w = CreateWindowA("STATIC", "test", WS_POPUP | WS_VISIBLE, 0, 0, 320, 200, 0, 0, 0, 0);
    IDirect3D9* d3d = create(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp = {};
    pp.BackBufferWidth = fs ? GetSystemMetrics(SM_CXSCREEN) : 320; pp.BackBufferHeight = fs ? GetSystemMetrics(SM_CYSCREEN) : 200; pp.BackBufferFormat = D3DFMT_A8R8G8B8;
    pp.BackBufferCount = 1; pp.SwapEffect = shot ? D3DSWAPEFFECT_COPY : D3DSWAPEFFECT_DISCARD; pp.hDeviceWindow = w; pp.Windowed = !fs;
    pp.EnableAutoDepthStencil = TRUE; pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    pp.Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER; pp.PresentationInterval = fs ? D3DPRESENT_INTERVAL_DEFAULT : D3DPRESENT_INTERVAL_IMMEDIATE;
    IDirect3DDevice9* dev = nullptr;
    HRESULT hr = d3d->CreateDevice(0, D3DDEVTYPE_HAL, w, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_PUREDEVICE, &pp, &dev);
    printf("CreateDevice %08lx\n", (unsigned long)hr);
    if (dev) {  // a darker gamma ramp, as the game sets one (drawn by the proxy when Borderless makes the device windowed)
        D3DGAMMARAMP gr;
        for (int i = 0; i < 256; i++) gr.red[i] = gr.green[i] = gr.blue[i] = (WORD)(65535.0 * pow(i / 255.0, 1.4));
        dev->SetGammaRamp(0, D3DSGR_NO_CALIBRATION, &gr);
    }
    if (!dev) return 1;
    struct V { float x, y, z, rhw; DWORD c; } tri[3] = {
        { 20, 180, 0.5f, 1, 0xffffffff }, { 300, 30, 0.5f, 1, 0xffffffff }, { 290, 190, 0.5f, 1, 0xffffffff } };
    // a small mid-grey noise texture stretched over the right half (blurry detail to sharpen)
    IDirect3DTexture9* tex = nullptr;
    dev->CreateTexture(40, 25, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr);
    D3DLOCKED_RECT lr;
    tex->LockRect(0, &lr, nullptr, 0);
    unsigned seed = 12345;
    for (int y = 0; y < 25; y++)
        for (int x = 0; x < 40; x++) {
            seed = seed * 1103515245 + 12345;
            BYTE v = (BYTE)(80 + (seed >> 16) % 100);
            ((DWORD*)((BYTE*)lr.pBits + y * lr.Pitch))[x] = 0xff000000 | (v << 16) | ((v / 2 + 40) << 8) | (BYTE)(v * 3 / 4);
        }
    tex->UnlockRect(0);
    struct TV { float x, y, z, rhw, u, v; } quad[4] = {
        { 159.5f, -0.5f, 0.4f, 1, 0, 0 }, { 319.5f, -0.5f, 0.4f, 1, 1, 0 }, { 159.5f, 199.5f, 0.4f, 1, 0, 1 }, { 319.5f, 199.5f, 0.4f, 1, 1, 1 } };
    // a vs_1_1 shader named like the game's 2D shaders (path in a comment, as FSW.DLL's bytecode):
    // dcl_position v0; mov oPos, v0; mov oD0, c0. Draws a red strip over the top quarter of the
    // viewport: full width normally, the centred 4:3 box with HUD43=1.
    const DWORD vsCode[] = { 0xFFFE0101, (4u << 16) | 0xFFFE, 0x32485356, 0x30545F44, 0x6873762E, 0,
        0x0000001F, 0x80000000, 0x900F0000, 0x00000001, 0xC00F0000, 0x90E40000,
        0x00000001, 0xD00F0000, 0xA0E40000, 0x0000FFFF };
    IDirect3DVertexShader9* vs2d = nullptr;
    hr = dev->CreateVertexShader(vsCode, &vs2d);
    printf("CreateVertexShader (VSH2D_T0) %08lx\n", (unsigned long)hr);
    struct CV { float x, y, z; } strip[4] = { { -1, 1, 0.3f }, { 1, 1, 0.3f }, { -1, 0.5f, 0.3f }, { 1, 0.5f, 0.3f } };
    const float red[4] = { 1, 0, 0, 1 };
    // a pre-transformed green strip across the bottom, drawn from a vertex buffer (as FSW.DLL does)
    struct GV { float x, y, z, rhw; DWORD c; } green[4] = {
        { -0.5f, 169.5f, 0.2f, 1, 0xff00ff00 }, { 319.5f, 169.5f, 0.2f, 1, 0xff00ff00 },
        { -0.5f, 199.5f, 0.2f, 1, 0xff00ff00 }, { 319.5f, 199.5f, 0.2f, 1, 0xff00ff00 } };
    IDirect3DVertexBuffer9* vb = nullptr;
    dev->CreateVertexBuffer(sizeof green, D3DUSAGE_WRITEONLY, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, D3DPOOL_MANAGED, &vb, nullptr);
    void* vbp;
    vb->Lock(0, 0, &vbp, 0); memcpy(vbp, green, sizeof green); vb->Unlock();
    DWORD t0 = GetTickCount();
    int frames = 0;
    while (GetTickCount() - t0 < 1500) {
        dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        dev->Clear(0, 0, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff000000, 1, 0);
        dev->BeginScene();
        dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
        dev->SetRenderState(D3DRS_LIGHTING, FALSE);
        dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri, sizeof(V));
        dev->SetTexture(0, tex);
        dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(TV));
        dev->SetTexture(0, nullptr);
        if (vs2d) {
            dev->SetVertexShader(vs2d);
            dev->SetVertexShaderConstantF(0, red, 1);
            dev->SetFVF(D3DFVF_XYZ);
            dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, strip, sizeof(CV));
            dev->SetVertexShader(nullptr);
        }
        dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
        dev->SetStreamSource(0, vb, 0, sizeof(GV));
        dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, 0, 2);
        if (frames > 50) {  // a dynamic DEFAULT-pool buffer like the game's (after the Reset): small yellow quad
            static IDirect3DVertexBuffer9* dyn;
            if (!dyn) dev->CreateVertexBuffer(64 * sizeof(GV), D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &dyn, nullptr);
            GV y[4] = { { 100, 100, 0.1f, 1, 0xffffff00 }, { 140, 100, 0.1f, 1, 0xffffff00 },
                        { 100, 120, 0.1f, 1, 0xffffff00 }, { 140, 120, 0.1f, 1, 0xffffff00 } };
            UINT slot = (frames % 16) * 4;
            void* q;
            if (dyn && SUCCEEDED(dyn->Lock(slot * sizeof(GV), sizeof y, &q, slot ? D3DLOCK_NOOVERWRITE : D3DLOCK_DISCARD))) {
                memcpy(q, y, sizeof y);
                dyn->Unlock();
                dev->SetStreamSource(0, dyn, 0, sizeof(GV));
                dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, slot, 2);
            }
        }
        dev->EndScene();
        dev->Present(0, 0, 0, 0);
        frames++;
        if (frames == 50) { hr = dev->Reset(&pp); printf("Reset %08lx\n", (unsigned long)hr); }
    }
    printf("frames %d\n", frames);
    // MANAGED texture content check (FlipModel converts MANAGED to DEFAULT + SYSTEMMEM twin):
    // draw the noise texture and a second one filled through GetSurfaceLevel into a 40x25 render
    // target with point sampling and compare the pixels.
    {
        IDirect3DTexture9* tex2 = nullptr;
        dev->CreateTexture(40, 25, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex2, nullptr);
        IDirect3DSurface9* s2 = nullptr;
        tex2->GetSurfaceLevel(0, &s2);
        D3DLOCKED_RECT l2;
        if (SUCCEEDED(s2->LockRect(&l2, nullptr, 0))) {
            for (int y = 0; y < 25; y++) for (int x = 0; x < 40; x++) ((DWORD*)((BYTE*)l2.pBits + y * l2.Pitch))[x] = 0xff123456;
            s2->UnlockRect();
        } else printf("surface LockRect failed\n");
        s2->Release();
        // Two-level textures filled level by level (level 0 red, level 1 green), through LockRect and
        // through GetSurfaceLevel; drawn with mip level 1 forced, so they must come out green.
        IDirect3DTexture9* mip[2] = {};
        for (int m = 0; m < 2; m++) {
            dev->CreateTexture(80, 50, 2, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &mip[m], nullptr);
            for (UINT lv = 0; lv < 2; lv++) {
                DWORD col = lv ? 0xff00ff00 : 0xffff0000;
                UINT mw = 80 >> lv, mh = 50 >> lv;
                D3DLOCKED_RECT lm;
                IDirect3DSurface9* ms = nullptr;
                if (m) mip[m]->GetSurfaceLevel(lv, &ms);
                if (FAILED(m ? ms->LockRect(&lm, nullptr, 0) : mip[m]->LockRect(lv, &lm, nullptr, 0))) { printf("mip LockRect failed\n"); continue; }
                for (UINT y = 0; y < mh; y++) for (UINT x = 0; x < mw; x++) ((DWORD*)((BYTE*)lm.pBits + y * lm.Pitch))[x] = col;
                if (m) { ms->UnlockRect(); ms->Release(); } else mip[m]->UnlockRect(lv);
            }
        }
        IDirect3DTexture9* rt = nullptr;
        IDirect3DSurface9 *rs = nullptr, *sys = nullptr, *oldRt = nullptr;
        dev->CreateTexture(40, 25, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rt, nullptr);
        rt->GetSurfaceLevel(0, &rs);
        dev->CreateOffscreenPlainSurface(40, 25, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, nullptr);
        dev->GetRenderTarget(0, &oldRt);
        TV q2[4] = { { -0.5f, -0.5f, 0, 1, 0, 0 }, { 39.5f, -0.5f, 0, 1, 1, 0 }, { -0.5f, 24.5f, 0, 1, 0, 1 }, { 39.5f, 24.5f, 0, 1, 1, 1 } };
        int bad[4] = {};
        for (int k = 0; k < 4; k++) {
            dev->SetRenderTarget(0, rs);
            dev->SetDepthStencilSurface(nullptr);
            dev->SetRenderState(D3DRS_ZENABLE, FALSE);
            dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
            dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
            dev->SetSamplerState(0, D3DSAMP_MIPFILTER, k >= 2 ? D3DTEXF_POINT : D3DTEXF_NONE);
            dev->SetSamplerState(0, D3DSAMP_MAXMIPLEVEL, k >= 2 ? 1 : 0);
            dev->SetTexture(0, k >= 2 ? mip[k - 2] : k ? tex2 : tex);
            dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
            dev->BeginScene();
            dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q2, sizeof(TV));
            dev->EndScene();
            dev->GetRenderTargetData(rs, sys);
            D3DLOCKED_RECT ls, lt;
            sys->LockRect(&ls, nullptr, D3DLOCK_READONLY);
            bool haveSrc = !k && SUCCEEDED(tex->LockRect(0, &lt, nullptr, D3DLOCK_READONLY));
            for (int y = 0; y < 25; y++)
                for (int x = 0; x < 40; x++) {
                    DWORD got = ((DWORD*)((BYTE*)ls.pBits + y * ls.Pitch))[x];
                    DWORD want = k >= 2 ? 0xff00ff00 : k ? 0xff123456 : haveSrc ? ((DWORD*)((BYTE*)lt.pBits + y * lt.Pitch))[x] : 0;
                    if (got != want) bad[k]++;
                }
            if (haveSrc) tex->UnlockRect(0);
            sys->UnlockRect();
        }
        printf("MANAGED texture via LockRect: %d wrong pixels; via GetSurfaceLevel: %d wrong pixels (of 1000)\n", bad[0], bad[1]);
        printf("MANAGED mip level 1 via LockRect: %d wrong pixels; via GetSurfaceLevel: %d wrong pixels (of 1000)\n", bad[2], bad[3]);
        dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        dev->SetSamplerState(0, D3DSAMP_MAXMIPLEVEL, 0);
        mip[0]->Release(); mip[1]->Release();
        dev->SetRenderTarget(0, oldRt);
        oldRt->Release(); sys->Release(); rs->Release(); rt->Release(); tex2->Release();
    }
    {   // BloomResolution: a 0.33-of-the-screen render target is created larger, its 0.33 viewport follows
        UINT bw = (UINT)(pp.BackBufferWidth * 0.33f), bh = (UINT)(pp.BackBufferHeight * 0.33f);
        IDirect3DTexture9* bt = nullptr;
        IDirect3DSurface9 *bs = nullptr, *old = nullptr;
        if (SUCCEEDED(dev->CreateTexture(bw, bh, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &bt, nullptr))) {
            D3DSURFACE_DESC bd; bt->GetLevelDesc(0, &bd);
            bt->GetSurfaceLevel(0, &bs);
            dev->GetRenderTarget(0, &old);
            dev->SetRenderTarget(0, bs);
            D3DVIEWPORT9 vp = { 0, 0, bw, bh, 0, 1 }, got = {};
            dev->SetViewport(&vp);
            dev->GetViewport(&got);
            printf("bloom target asked %ux%u, created %ux%u, viewport %lux%lu\n", bw, bh, bd.Width, bd.Height, got.Width, got.Height);
            dev->SetRenderTarget(0, old);
            old->Release(); bs->Release(); bt->Release();
        }
    }    RECT wr; GetWindowRect(w, &wr);
    printf("window %ld,%ld %ldx%ld style 0x%lx\n", wr.left, wr.top, wr.right - wr.left, wr.bottom - wr.top, GetWindowLongA(w, GWL_STYLE));
    if (shot) {  // grey bands 0, 64, 128, 192, 255 left to right, presented (post passes run), then saved
        D3DSURFACE_DESC bd; IDirect3DSurface9* bb = nullptr;
        dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb); bb->GetDesc(&bd); bb->Release();
        for (int i = 0; i < 5; i++) {
            D3DRECT r = { (LONG)(bd.Width * i / 5), 0, (LONG)(bd.Width * (i + 1) / 5), (LONG)bd.Height };
            int g = i * 64 > 255 ? 255 : i * 64;
            dev->Clear(1, &r, D3DCLEAR_TARGET, D3DCOLOR_XRGB(g, g, g), 1, 0);
        }
        dev->Present(nullptr, nullptr, nullptr, nullptr);
        SaveBmp(dev, argv[3]);
    }
    dev->Release(); d3d->Release();
    return 0;
}
