// fmtprobe: exclusive mode (the window's messages, lost surfaces, attachments) and the
// devices' default states.
#include "fmtprobe2.h"

char g_messages[256][96];
int g_messageCount;
bool g_logMessages;

LRESULT CALLBACK ProbeProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_logMessages) {
        struct Name {
            UINT msg;
            const char* name;
        };
        static const Name kNames[] = {{WM_ACTIVATEAPP, "WM_ACTIVATEAPP"}, {WM_ACTIVATE, "WM_ACTIVATE"},
                                      {WM_NCACTIVATE, "WM_NCACTIVATE"},   {WM_SIZE, "WM_SIZE"},
                                      {WM_MOVE, "WM_MOVE"},               {WM_DISPLAYCHANGE, "WM_DISPLAYCHANGE"},
                                      {WM_SETFOCUS, "WM_SETFOCUS"},       {WM_KILLFOCUS, "WM_KILLFOCUS"},
                                      {WM_SHOWWINDOW, "WM_SHOWWINDOW"},   {WM_SYSCOMMAND, "WM_SYSCOMMAND"},
                                      {WM_WINDOWPOSCHANGING, "WM_WINDOWPOSCHANGING"},
                                      {WM_WINDOWPOSCHANGED, "WM_WINDOWPOSCHANGED"},
                                      {WM_STYLECHANGED, "WM_STYLECHANGED"}, {WM_QUERYNEWPALETTE, "WM_QUERYNEWPALETTE"},
                                      {WM_PALETTECHANGED, "WM_PALETTECHANGED"}, {WM_PALETTEISCHANGING, "WM_PALETTEISCHANGING"},
                                      {WM_SYSCOLORCHANGE, "WM_SYSCOLORCHANGE"}, {WM_SETTINGCHANGE, "WM_SETTINGCHANGE"},
                                      {WM_CAPTURECHANGED, "WM_CAPTURECHANGED"}, {WM_ENTERSIZEMOVE, "WM_ENTERSIZEMOVE"},
                                      {WM_EXITSIZEMOVE, "WM_EXITSIZEMOVE"}, {WM_QUERYOPEN, "WM_QUERYOPEN"},
                                      {WM_POWER, "WM_POWER"}, {WM_POWERBROADCAST, "WM_POWERBROADCAST"}};
        for (const Name& n : kNames)
            if (n.msg == msg) {
                if (g_messageCount >= 256) break;
                char* t = g_messages[g_messageCount++];
                if (msg == WM_WINDOWPOSCHANGING || msg == WM_WINDOWPOSCHANGED) {
                    const WINDOWPOS* p = reinterpret_cast<const WINDOWPOS*>(lp);
                    snprintf(t, 96, "%s(%d,%d %dx%d flags 0x%x)", n.name, p->x, p->y, p->cx, p->cy, p->flags);
                } else {
                    snprintf(t, 96, "%s(0x%lx, 0x%lx)", n.name, DWORD(wp), DWORD(lp));
                }
            }
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

// The window's rectangle, through the program's import each time it is asked: a wrapper
// that points the import at its own function while the program runs (dd2d9 did, up to
// 1.8.3, at the first SetDisplayMode) is then asked every time. Called inline, the compiler
// loads the import's address once for several calls, and those after the first went on to
// Windows' GetWindowRect: which ones depended on the build.
[[gnu::noinline]] RECT WindowRect(HWND hwnd) {
    RECT r = {};
    GetWindowRect(hwnd, &r);
    return r;
}

void Pump(int ms) {
    const DWORD until = GetTickCount() + DWORD(ms);
    do {
        MSG m;
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageA(&m);
        }
        Sleep(10);
    } while (GetTickCount() < until);
}

static void AttachedOf(IDirectDrawSurface7* s, const char* name);
static HRESULT WINAPI AttachedCb(IDirectDrawSurface7* s, DDSURFACEDESC2* d, void*) {
    P(" [caps 0x%lx caps2 0x%lx, %lux%lu]", d->ddsCaps.dwCaps, d->ddsCaps.dwCaps2, d->dwWidth, d->dwHeight);
    if (s) s->Release();
    return DDENUMRET_OK;
}
static void AttachedOf(IDirectDrawSurface7* s, const char* name) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    s->GetSurfaceDesc(&d);
    P("    %s (caps 0x%lx caps2 0x%lx, %lux%lu) has attached:", name, d.ddsCaps.dwCaps, d.ddsCaps.dwCaps2, d.dwWidth, d.dwHeight);
    const HRESULT hr = s->EnumAttachedSurfaces(nullptr, AttachedCb);
    P(" (0x%08lx)\n", hr);
}

void Exclusive(IDirectDraw7* dd) {
    P("\nExclusive mode, step by step (TestCooperativeLevel; IsLost of a primary made before, of a system-memory surface, a "
      "video-memory one and a managed texture; the window's messages):\n");
    WNDCLASSA wc = {};
    wc.lpfnWndProc = ProbeProc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "fmtprobe window";
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "fmtprobe", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, nullptr, nullptr, wc.hInstance, nullptr);
    Pump(200);
    HRESULT hr = dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    P("  SetCooperativeLevel(window, NORMAL): 0x%08lx\n", hr);
    DDSURFACEDESC2 pd = {};
    pd.dwSize = sizeof(pd);
    pd.dwFlags = DDSD_CAPS;
    pd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7* prim = nullptr;
    dd->CreateSurface(&pd, &prim, nullptr);
    IDirectDrawSurface7* sys = Make(dd, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 32, 32);
    IDirectDrawSurface7* vid = Make(dd, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY, 32, 32);
    IDirectDrawSurface7* man = Make(dd, DDSCAPS_TEXTURE, 32, 32, nullptr, nullptr, DDSCAPS2_TEXTUREMANAGE);
    auto state = [&](const char* step, HRESULT result) {
        Pump(400);
        P("  %s: 0x%08lx; TestCooperativeLevel 0x%08lx; lost: primary 0x%08lx, system 0x%08lx, video 0x%08lx, managed 0x%08lx\n", step,
          result, dd->TestCooperativeLevel(), prim ? prim->IsLost() : E_FAIL, sys ? sys->IsLost() : E_FAIL, vid ? vid->IsLost() : E_FAIL,
          man ? man->IsLost() : E_FAIL);
        DDSURFACEDESC2 m = {};
        m.dwSize = sizeof(m);
        dd->GetDisplayMode(&m);
        const RECT wr = WindowRect(hwnd);
        P("    mode %lux%lu, %lu bits; window at %ld,%ld %ldx%ld, style 0x%lx, ex style 0x%lx, %s%s\n", m.dwWidth, m.dwHeight,
          m.ddpfPixelFormat.dwRGBBitCount, wr.left, wr.top, wr.right - wr.left, wr.bottom - wr.top, DWORD(GetWindowLongA(hwnd, GWL_STYLE)),
          DWORD(GetWindowLongA(hwnd, GWL_EXSTYLE)), IsIconic(hwnd) ? "minimized" : "not minimized",
          GetForegroundWindow() == hwnd ? ", foreground" : ", not foreground");
        P("    messages:");
        for (int i = 0; i < g_messageCount; i++) P(" %s", g_messages[i]);
        P("\n");
        g_messageCount = 0;
    };
    g_logMessages = true;
    state("at the start", S_OK);
    state("SetCooperativeLevel(EXCLUSIVE | FULLSCREEN)", dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN));
    state("SetDisplayMode(640, 480, 16)", dd->SetDisplayMode(640, 480, 16, 0, 0));
    if (prim) state("Restore of the primary", prim->Restore());
    if (vid) state("Restore of the video-memory surface", vid->Restore());
    state("SetDisplayMode(640, 480, 16) again", dd->SetDisplayMode(640, 480, 16, 0, 0));
    state("SetDisplayMode(800, 600, 16)", dd->SetDisplayMode(800, 600, 16, 0, 0));
    state("RestoreAllSurfaces", dd->RestoreAllSurfaces());
    state("SetDisplayMode(640, 480, 32)", dd->SetDisplayMode(640, 480, 32, 0, 0));
    state("SetDisplayMode(640, 480, 16)", dd->SetDisplayMode(640, 480, 16, 0, 0));
    dd->RestoreAllSurfaces();

    {  // Attachment order.
        P("  Attachments, in the order EnumAttachedSurfaces gives them:\n");
        DDSURFACEDESC2 fd = {};
        fd.dwSize = sizeof(fd);
        fd.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
        fd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX | DDSCAPS_3DDEVICE;
        fd.dwBackBufferCount = 2;
        if (prim) {
            prim->Release();
            prim = nullptr;
        }
        IDirectDrawSurface7* front = nullptr;
        hr = dd->CreateSurface(&fd, &front, nullptr);
        P("    a flipping primary with two back buffers: 0x%08lx\n", hr);
        if (front) {
            AttachedOf(front, "the front buffer");
            DDSCAPS2 back = {DDSCAPS_BACKBUFFER, 0, 0, {0}};
            IDirectDrawSurface7 *b1 = nullptr, *b2 = nullptr, *b3 = nullptr;
            front->GetAttachedSurface(&back, &b1);
            if (b1) {
                AttachedOf(b1, "its back buffer");
                DDSCAPS2 any = {DDSCAPS_FLIP, 0, 0, {0}};
                const HRESULT gh = b1->GetAttachedSurface(&any, &b2);
                P("    GetAttachedSurface(FLIP) from the back buffer: 0x%08lx\n", gh);
                if (b2) {
                    AttachedOf(b2, "that one");
                    const HRESULT g3 = b2->GetAttachedSurface(&any, &b3);
                    P("    GetAttachedSurface(FLIP) from that one: 0x%08lx, %s\n", g3, b3 == front ? "the front buffer" : "another surface");
                }
                // A Z buffer attached to the back buffer.
                DDSURFACEDESC2 zd = {};
                zd.dwSize = sizeof(zd);
                zd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
                zd.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | DDSCAPS_VIDEOMEMORY;
                zd.dwWidth = 640;
                zd.dwHeight = 480;
                zd.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
                zd.ddpfPixelFormat.dwFlags = DDPF_ZBUFFER;
                zd.ddpfPixelFormat.dwZBufferBitDepth = 16;
                zd.ddpfPixelFormat.dwZBitMask = 0xFFFF;
                IDirectDrawSurface7* z = nullptr;
                HRESULT zh = dd->CreateSurface(&zd, &z, nullptr);
                if (!z) {
                    zd.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | DDSCAPS_SYSTEMMEMORY;
                    zh = dd->CreateSurface(&zd, &z, nullptr);
                }
                if (z) {
                    const HRESULT ah = b1->AddAttachedSurface(z);
                    P("    a Z buffer (0x%08lx) attached to the back buffer: 0x%08lx\n", zh, ah);
                    AttachedOf(b1, "the back buffer");
                    AttachedOf(z, "the Z buffer");
                    AttachedOf(front, "the front buffer");
                    const HRESULT fh = front->Flip(nullptr, DDFLIP_WAIT);
                    P("    after a Flip (0x%08lx):\n", fh);
                    AttachedOf(front, "the front buffer");
                    AttachedOf(b1, "the back buffer");
                    const HRESULT dh = b1->DeleteAttachedSurface(0, z);
                    P("    DeleteAttachedSurface of the Z buffer: 0x%08lx\n", dh);
                    z->Release();
                }
            }
            if (b3) b3->Release();
            if (b2) b2->Release();
            if (b1) b1->Release();
            front->Release();
        }
        DDSURFACEDESC2 md = {};
        md.dwSize = sizeof(md);
        md.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
        md.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_MIPMAP | DDSCAPS_COMPLEX | DDSCAPS_SYSTEMMEMORY;
        md.dwWidth = 16;
        md.dwHeight = 8;
        IDirectDrawSurface7* mip = nullptr;
        hr = dd->CreateSurface(&md, &mip, nullptr);
        P("    a 16x8 mipmapped texture, no count given: 0x%08lx\n", hr);
        IDirectDrawSurface7* level = mip;
        if (level) level->AddRef();
        for (int i = 0; level && i < 8; i++) {
            char name[32];
            snprintf(name, sizeof(name), "level %d", i);
            AttachedOf(level, name);
            DDSCAPS2 next = {DDSCAPS_TEXTURE | DDSCAPS_MIPMAP, 0, 0, {0}};
            IDirectDrawSurface7* n = nullptr;
            level->GetAttachedSurface(&next, &n);
            level->Release();
            level = n;
        }
        if (mip) mip->Release();
        prim = nullptr;
        pd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
        dd->CreateSurface(&pd, &prim, nullptr);
    }

    {  // Gamma.
        P("  Gamma ramps:\n");
        DDCAPS drv = {}, hel = {};
        drv.dwSize = hel.dwSize = sizeof(DDCAPS);
        dd->GetCaps(&drv, &hel);
        P("    DDCAPS2_PRIMARYGAMMA: driver %s, emulation %s; DDCAPS2_CANCALIBRATEGAMMA: driver %s\n",
          (drv.dwCaps2 & DDCAPS2_PRIMARYGAMMA) ? "yes" : "no", (hel.dwCaps2 & DDCAPS2_PRIMARYGAMMA) ? "yes" : "no",
          (drv.dwCaps2 & DDCAPS2_CANCALIBRATEGAMMA) ? "yes" : "no");
        IDirectDrawGammaControl* gamma = nullptr;
        hr = prim ? prim->QueryInterface(IID_IDirectDrawGammaControl, reinterpret_cast<void**>(&gamma)) : E_FAIL;
        P("    IDirectDrawGammaControl from the primary: 0x%08lx\n", hr);
        if (gamma) {
            static DDGAMMARAMP saved, ramp, got;
            const HRESULT gh = gamma->GetGammaRamp(0, &saved);
            P("    GetGammaRamp: 0x%08lx, red[0] 0x%04x, red[128] 0x%04x, red[255] 0x%04x\n", gh, saved.red[0], saved.red[128], saved.red[255]);
            struct Ramp {
                const char* name;
                int kind;
            };
            static const Ramp kRamps[] = {{"all zero", 0}, {"half brightness", 1}, {"inverted", 2}, {"all 0xffff", 3}, {"a step at 128", 4}};
            for (const Ramp& k : kRamps) {
                for (int i = 0; i < 256; i++) {
                    const WORD v = k.kind == 0 ? 0 : k.kind == 1 ? WORD(i * 128) : k.kind == 2 ? WORD((255 - i) * 257) : k.kind == 3 ? 0xFFFF
                                                                                                                  : i < 128 ? 0 : 0xFFFF;
                    ramp.red[i] = ramp.green[i] = ramp.blue[i] = v;
                }
                const HRESULT sh = gamma->SetGammaRamp(0, &ramp);
                memset(&got, 0xEE, sizeof(got));
                const HRESULT rh = gamma->GetGammaRamp(0, &got);
                P("    SetGammaRamp, %s: 0x%08lx; GetGammaRamp then 0x%08lx, red[0] 0x%04x, red[128] 0x%04x, red[255] 0x%04x\n", k.name, sh,
                  rh, got.red[0], got.red[128], got.red[255]);
                if (SUCCEEDED(gh)) gamma->SetGammaRamp(0, &saved);
            }
            const HRESULT nh = gamma->SetGammaRamp(0, nullptr);
            const HRESULT ch = SUCCEEDED(gh) ? gamma->SetGammaRamp(1 /* DDSGR_CALIBRATE */, &saved) : E_FAIL;
            P("    SetGammaRamp with a null ramp: 0x%08lx; with DDSGR_CALIBRATE: 0x%08lx\n", nh, ch);
            if (SUCCEEDED(gh)) gamma->SetGammaRamp(0, &saved);
            gamma->Release();
        }
        IDirectDrawSurface7* off = Make(dd, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 16, 16);
        if (off) {
            gamma = nullptr;
            hr = off->QueryInterface(IID_IDirectDrawGammaControl, reinterpret_cast<void**>(&gamma));
            static DDGAMMARAMP r2;
            P("    IDirectDrawGammaControl from a plain surface: 0x%08lx; its GetGammaRamp: 0x%08lx\n", hr,
              gamma ? gamma->GetGammaRamp(0, &r2) : E_FAIL);
            if (gamma) gamma->Release();
            off->Release();
        }
    }

    // The window left and come back to.
    g_messageCount = 0;
    ShowWindow(hwnd, SW_MINIMIZE);
    state("ShowWindow(SW_MINIMIZE)", S_OK);
    ShowWindow(hwnd, SW_RESTORE);
    SetForegroundWindow(hwnd);
    state("ShowWindow(SW_RESTORE) and SetForegroundWindow", S_OK);
    if (prim) state("Restore of the primary", prim->Restore());
    state("RestoreAllSurfaces", dd->RestoreAllSurfaces());

    {  // 256 colours: a palette on the primary.
        state("SetDisplayMode(640, 480, 8)", dd->SetDisplayMode(640, 480, 8, 0, 0));
        dd->RestoreAllSurfaces();
        PALETTEENTRY e[256];
        FillEntries(e);
        for (DWORD extra : {DWORD(0), DWORD(DDPCAPS_ALLOW256)}) {
            IDirectDrawPalette* pal = nullptr;
            hr = dd->CreatePalette(DDPCAPS_8BIT | extra, e, &pal, nullptr);
            if (!pal) continue;
            const HRESULT sh = prim ? prim->SetPalette(pal) : E_FAIL;
            Pump(200);
            P("  a palette (%s) set on the 8-bit primary: 0x%08lx\n", extra ? "ALLOW256" : "plain", sh);
            Entries("  it then", pal);
            PALETTEENTRY sysPal[256] = {};
            HDC dc = GetDC(nullptr);
            const UINT n = GetSystemPaletteEntries(dc, 0, 256, sysPal);
            P("    the system palette (%u entries, SYSPAL use %u):", n, GetSystemPaletteUse(dc));
            for (int i : {0, 1, 2, 9, 10, 245, 246, 254, 255})
                P(" [%d] %02x %02x %02x flags %02x", i, sysPal[i].peRed, sysPal[i].peGreen, sysPal[i].peBlue, sysPal[i].peFlags);
            P("\n");
            ReleaseDC(nullptr, dc);
            PALETTEENTRY one = {1, 2, 3, 0};
            const HRESULT a = pal->SetEntries(0, 0, 1, &one), b = pal->SetEntries(0, 255, 1, &one), c = pal->SetEntries(0, 100, 1, &one);
            P("    SetEntries of [0] 0x%08lx, of [255] 0x%08lx, of [100] 0x%08lx\n", a, b, c);
            Entries("    then", pal);
            IDirectDrawPalette* back = nullptr;
            const HRESULT gh = prim ? prim->GetPalette(&back) : E_FAIL;
            P("    GetPalette from the primary: 0x%08lx, %s; palette references %lu\n", gh, back == pal ? "the same" : "another", Refs(pal));
            if (back) back->Release();
            if (prim) prim->SetPalette(nullptr);
            P("    after SetPalette(null): references %lu\n", Refs(pal));
            pal->Release();
        }
        g_messageCount = 0;
    }

    state("RestoreDisplayMode", dd->RestoreDisplayMode());
    state("SetCooperativeLevel(NORMAL)", dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL));
    if (prim) state("Restore of the primary", prim->Restore());
    state("RestoreAllSurfaces", dd->RestoreAllSurfaces());
    g_logMessages = false;
    if (man) man->Release();
    if (vid) vid->Release();
    if (sys) sys->Release();
    if (prim) prim->Release();
    dd->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    DestroyWindow(hwnd);
    Pump(100);
}

// ---------------------------------------------------------------- default states

void States(IDirectDraw7* dd7) {
    P("\nDefault states (number=value; a failing Get as number:result):\n");
    IDirect3D7* d3d7 = nullptr;
    dd7->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d7));
    static char all[400][48], rgb[400][48];  // (a device's states as text; the RGB device's kept to compare)
    int count = 0, rgbCount = 0;
    for (int hard = 0; hard < 2 && d3d7; hard++) {
        IDirectDrawSurface7* rt =
            Make(dd7, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | (hard ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY), 64, 64);
        IDirect3DDevice7* dev = nullptr;
        if (rt) d3d7->CreateDevice(hard ? IID_IDirect3DHALDevice : IID_IDirect3DRGBDevice, rt, &dev);
        if (dev) {
            count = 0;
            for (int i = 1; i <= 152; i++) {
                DWORD v = 0xBADBAD;
                const HRESULT hr = dev->GetRenderState(D3DRENDERSTATETYPE(i), &v);
                char* t = all[count++];
                if (SUCCEEDED(hr)) snprintf(t, 48, "%d=0x%lx", i, v);
                else snprintf(t, 48, "%d:0x%08lx", i, hr);
            }
            for (int stage = 0; stage < 8; stage++)
                for (int i = 1; i <= 24; i++) {
                    DWORD v = 0xBADBAD;
                    const HRESULT hr = dev->GetTextureStageState(DWORD(stage), D3DTEXTURESTAGESTATETYPE(i), &v);
                    char* t = all[count++];
                    if (SUCCEEDED(hr)) snprintf(t, 48, "s%d.%d=0x%lx", stage, i, v);
                    else snprintf(t, 48, "s%d.%d:0x%08lx", stage, i, hr);
                }
            if (!hard) {
                memcpy(rgb, all, sizeof(all));
                rgbCount = count;
                P("  Direct3D 7 RGB device, render states 1-152, then texture-stage states (stage.number):\n   ");
                for (int i = 0; i < count; i++) P(" %s%s", all[i], i % 10 == 9 ? "\n   " : "");
                P("\n");
            } else {
                P("  Direct3D 7 hardware device, where it differs from the RGB device:");
                for (int i = 0; i < count && i < rgbCount; i++)
                    if (strcmp(all[i], rgb[i])) P(" %s", all[i]);
                P("\n");
            }
            D3DVIEWPORT7 vp = {};
            D3DMATERIAL7 m = {};
            D3DCLIPSTATUS cs = {};
            BOOL on = 7;
            D3DLIGHT7 light = {};
            const HRESULT a = dev->GetViewport(&vp), b = dev->GetMaterial(&m), c = dev->GetClipStatus(&cs), e = dev->GetLightEnable(0, &on),
                          f = dev->GetLight(0, &light);
            P("    viewport 0x%08lx: %lu,%lu %lux%lu z %g-%g; material 0x%08lx: diffuse %g %g %g %g, power %g; clip status 0x%08lx: "
              "flags 0x%lx status 0x%lx; light 0 enabled 0x%08lx (%d), GetLight 0x%08lx\n",
              a, vp.dwX, vp.dwY, vp.dwWidth, vp.dwHeight, double(vp.dvMinZ), double(vp.dvMaxZ), b, double(m.diffuse.r), double(m.diffuse.g),
              double(m.diffuse.b), double(m.diffuse.a), double(m.power), c, cs.dwFlags, cs.dwStatus, e, int(on), f);
            for (D3DTRANSFORMSTATETYPE t : {D3DTRANSFORMSTATE_WORLD, D3DTRANSFORMSTATE_VIEW, D3DTRANSFORMSTATE_PROJECTION,
                                            D3DTRANSFORMSTATE_TEXTURE0, D3DTRANSFORMSTATE_WORLD1}) {
                D3DMATRIX mx = {};
                const HRESULT th = dev->GetTransform(t, &mx);
                P("    transform %d: 0x%08lx, diagonal %g %g %g %g, sum of the rest %g\n", int(t), th, double(mx._11), double(mx._22),
                  double(mx._33), double(mx._44),
                  double(mx._12 + mx._13 + mx._14 + mx._21 + mx._23 + mx._24 + mx._31 + mx._32 + mx._34 + mx._41 + mx._42 + mx._43));
            }
            dev->Release();
        }
        if (rt) rt->Release();
    }
    if (d3d7) d3d7->Release();

    IDirectDraw* dd1 = nullptr;
    DirectDrawCreate(nullptr, &dd1, nullptr);
    if (!dd1) return;
    dd1->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    IDirect3D3* d3d3 = nullptr;
    IDirect3D2* d3d2 = nullptr;
    dd1->QueryInterface(IID_IDirect3D3, reinterpret_cast<void**>(&d3d3));
    dd1->QueryInterface(IID_IDirect3D2, reinterpret_cast<void**>(&d3d2));
    rgbCount = 0;
    for (int hard = 0; hard < 2; hard++) {
        DDSURFACEDESC sd = {};
        sd.dwSize = sizeof(sd);
        sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
        sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | (hard ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
        sd.dwWidth = sd.dwHeight = 64;
        IDirectDrawSurface* rt = nullptr;
        IDirectDrawSurface4* rt4 = nullptr;
        if (FAILED(dd1->CreateSurface(&sd, &rt, nullptr))) continue;
        rt->QueryInterface(IID_IDirectDrawSurface4, reinterpret_cast<void**>(&rt4));
        const GUID& guid = hard ? IID_IDirect3DHALDevice : IID_IDirect3DRGBDevice;
        IDirect3DDevice3* dev3 = nullptr;
        if (d3d3 && rt4) d3d3->CreateDevice(guid, rt4, &dev3, nullptr);
        if (dev3) {
            count = 0;
            for (int i = 1; i <= 135; i++) {
                DWORD v = 0xBADBAD;
                const HRESULT hr = dev3->GetRenderState(D3DRENDERSTATETYPE(i), &v);
                char* t = all[count++];
                if (SUCCEEDED(hr)) snprintf(t, 48, "%d=0x%lx", i, v);
                else snprintf(t, 48, "%d:0x%08lx", i, hr);
            }
            for (int i = 1; i <= 8; i++) {
                DWORD v = 0xBADBAD;
                const HRESULT hr = dev3->GetLightState(D3DLIGHTSTATETYPE(i), &v);
                char* t = all[count++];
                if (SUCCEEDED(hr)) snprintf(t, 48, "L%d=0x%lx", i, v);
                else snprintf(t, 48, "L%d:0x%08lx", i, hr);
            }
            for (int stage = 0; stage < 8; stage++)
                for (int i = 1; i <= 23; i++) {
                    DWORD v = 0xBADBAD;
                    const HRESULT hr = dev3->GetTextureStageState(DWORD(stage), D3DTEXTURESTAGESTATETYPE(i), &v);
                    char* t = all[count++];
                    if (SUCCEEDED(hr)) snprintf(t, 48, "s%d.%d=0x%lx", stage, i, v);
                    else snprintf(t, 48, "s%d.%d:0x%08lx", stage, i, hr);
                }
            if (!hard) {
                memcpy(rgb, all, sizeof(all));
                rgbCount = count;
                P("  Direct3D 3 RGB device, render states 1-135, light states L1-L8, texture-stage states:\n   ");
                for (int i = 0; i < count; i++) P(" %s%s", all[i], i % 10 == 9 ? "\n   " : "");
                P("\n");
            } else {
                P("  Direct3D 3 hardware device, where it differs from the RGB device:");
                for (int i = 0; i < count && i < rgbCount; i++)
                    if (strcmp(all[i], rgb[i])) P(" %s", all[i]);
                P("\n");
            }
            IDirect3DViewport3* cur = nullptr;
            D3DCLIPSTATUS cs = {};
            const HRESULT a = dev3->GetCurrentViewport(&cur), b = dev3->GetClipStatus(&cs);
            P("    GetCurrentViewport without one 0x%08lx; clip status 0x%08lx: flags 0x%lx status 0x%lx\n", a, b, cs.dwFlags, cs.dwStatus);
            if (cur) cur->Release();
            dev3->Release();
        }
        IDirect3DDevice2* dev2 = nullptr;
        if (d3d2) d3d2->CreateDevice(guid, rt, &dev2);
        if (dev2) {
            P("  Direct3D 2 %s device, render states 1-95 and light states L1-L8:\n   ", hard ? "hardware" : "RGB");
            for (int i = 1; i <= 95; i++) {
                DWORD v = 0xBADBAD;
                const HRESULT hr = dev2->GetRenderState(D3DRENDERSTATETYPE(i), &v);
                if (SUCCEEDED(hr)) P(" %d=0x%lx", i, v);
                else P(" %d:0x%08lx", i, hr);
                if (i % 10 == 0) P("\n   ");
            }
            for (int i = 1; i <= 8; i++) {
                DWORD v = 0xBADBAD;
                const HRESULT hr = dev2->GetLightState(D3DLIGHTSTATETYPE(i), &v);
                if (SUCCEEDED(hr)) P(" L%d=0x%lx", i, v);
                else P(" L%d:0x%08lx", i, hr);
            }
            P("\n");
            dev2->Release();
        }
        if (rt4) rt4->Release();
        rt->Release();
    }
    if (d3d2) d3d2->Release();
    if (d3d3) d3d3->Release();
    dd1->Release();
}

// ---------------------------------------------------------------- calls with bad arguments
