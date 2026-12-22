// Direct3D 7 test: a 3D game as D7VK sees it. Renders a triangle with D3D7,
// draws 2D on top with DirectDraw (Blt and GDI), and flips.
//   d3d7test [<w> <h> [<bpp>]]     default 640x480x32
// Results are appended to d3d7test.txt next to the executable.
#define WIN32_LEAN_AND_MEAN
#include <algorithm>
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

static FILE* g_out;
static int g_fail;

#define CHECK(cond, ...)                                    \
    do {                                                    \
        fprintf(g_out, (cond) ? "PASS " : "FAIL ");         \
        if (!(cond)) g_fail++;                              \
        fprintf(g_out, __VA_ARGS__);                        \
        fputc('\n', g_out);                                 \
        fflush(g_out);                                      \
    } while (0)

// Whether the GPU reads antialiased Z buffers as dd2d9 does (INTZ textures it resolves a
// multisampled one into with RESZ), asked of Direct3D 9 through its vtable (d3d9.h and d3d.h
// don't go together; IDirect3D9::CheckDeviceFormat is its 11th entry).
static bool GpuResolvesDepth() {
    HMODULE m = LoadLibraryA("d3d9.dll");
    using Create = void*(WINAPI*)(UINT);
    const auto create = m ? reinterpret_cast<Create>(reinterpret_cast<void*>(GetProcAddress(m, "Direct3DCreate9"))) : nullptr;
    void* d3d = create ? create(32) : nullptr;  // (D3D_SDK_VERSION)
    if (!d3d) return false;
    void** vt = *static_cast<void***>(d3d);
    using Check = HRESULT(WINAPI*)(void*, UINT, DWORD, DWORD, DWORD, DWORD, DWORD);
    const auto check = reinterpret_cast<Check>(vt[10]);
    // (Adapter 0, HAL, X8R8G8B8: INTZ as a depth-stencil texture, RESZ as a render target surface.)
    const bool has = SUCCEEDED(check(d3d, 0, 1, 22, 2, 3, MAKEFOURCC('I', 'N', 'T', 'Z'))) &&
                     SUCCEEDED(check(d3d, 0, 1, 22, 1, 1, MAKEFOURCC('R', 'E', 'S', 'Z')));
    reinterpret_cast<ULONG(WINAPI*)(void*)>(vt[2])(d3d);
    return has;
}

// Whether dd2d9 can read a 16-bit Z buffer back from this GPU, asked of Direct3D 9 the same
// way: a depth texture to make it as (INTZ, or DF16) and pixel shaders 2.0 to read it with.
// Not so with dfshim.dll's "nodepth" and "nops" in front (and on a GPU that old).
static bool GpuReadsDepth16() {
    HMODULE m = LoadLibraryA("d3d9.dll");
    using Create = void*(WINAPI*)(UINT);
    const auto create = m ? reinterpret_cast<Create>(reinterpret_cast<void*>(GetProcAddress(m, "Direct3DCreate9"))) : nullptr;
    void* d3d = create ? create(32) : nullptr;  // (D3D_SDK_VERSION)
    if (!d3d) return false;
    void** vt = *static_cast<void***>(d3d);
    using Check = HRESULT(WINAPI*)(void*, UINT, DWORD, DWORD, DWORD, DWORD, DWORD);
    using Caps = HRESULT(WINAPI*)(void*, UINT, DWORD, void*);
    const auto check = reinterpret_cast<Check>(vt[10]);
    // (Adapter 0, HAL, X8R8G8B8, as depth-stencil textures.)
    const bool texture = SUCCEEDED(check(d3d, 0, 1, 22, 2, 3, MAKEFOURCC('I', 'N', 'T', 'Z'))) ||
                         SUCCEEDED(check(d3d, 0, 1, 22, 2, 3, MAKEFOURCC('D', 'F', '1', '6')));
    DWORD caps[76] = {};  // D3DCAPS9: 304 bytes, PixelShaderVersion at 204
    const bool shaders = SUCCEEDED(reinterpret_cast<Caps>(vt[14])(d3d, 0, 1, caps)) && (caps[51] & 0xFFFF) >= 0x0200;
    reinterpret_cast<ULONG(WINAPI*)(void*)>(vt[2])(d3d);
    return texture && shaders;
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DESTROY) PostQuitMessage(0);
    return DefWindowProcA(h, m, w, l);
}

static void Pump() {
    MSG msg;
    while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
}

struct Vertex {
    float x, y, z, rhw;
    DWORD color;
};

static bool g_gamma = false;
static bool g_hud = true;

// Draws dd2d9's lighting vertex shader takes in place of D3D9's own pipeline (more lights than
// the GPU lights at once, table fog) look as D3D9's: each scene drawn by D3D9 (three lights;
// or no fog), then with seven black lights more (or fog that starts beyond everything), with
// texture coordinates generated or transformed, vertex blending and a user clip plane.
static void LitVariants(IDirectDraw7* dd, IDirect3DDevice7* dev, IDirectDrawSurface7* back, int bpp) {
    const int kSize = 160;
    struct BV {
        float x, y, z, b[3], nx, ny, nz, u, v;
    };
    struct PV {
        float x, y, z, nx, ny, nz, u, v;
    };
    static BV blended[17 * 17];
    static PV plain[17 * 17];
    static WORD idx[16 * 16 * 6];
    for (int j = 0, k = 0; j < 17; j++) {
        for (int i = 0; i < 17; i++, k++) {
            const float x = float(i) / 8 - 1, y = 1 - float(j) / 8, z = 0.4f * (x * x + y * y);
            const float len = sqrtf(0.64f * x * x + 0.64f * y * y + 1);
            plain[k] = {x, y, z, 0.8f * x / len, 0.8f * y / len, -1 / len, float(i) / 16, float(j) / 16};
            blended[k] = {x, y, z, {0.5f + x * 0.4f, 0.25f - x * 0.2f, 0.1f}, plain[k].nx, plain[k].ny, plain[k].nz,
                          plain[k].u, plain[k].v};
        }
    }
    int ni = 0;
    for (int j = 0; j < 16; j++)
        for (int i = 0; i < 16; i++) {
            const WORD a = WORD(j * 17 + i), q[6] = {a, WORD(a + 1), WORD(a + 17), WORD(a + 17), WORD(a + 1), WORD(a + 18)};
            for (WORD v : q) idx[ni++] = v;
        }
    DDSURFACEDESC2 td = {};
    td.dwSize = sizeof(td);
    td.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    td.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
    td.dwWidth = td.dwHeight = 32;
    td.ddpfPixelFormat.dwSize = sizeof(td.ddpfPixelFormat);
    td.ddpfPixelFormat.dwFlags = DDPF_RGB;
    td.ddpfPixelFormat.dwRGBBitCount = 32;
    td.ddpfPixelFormat.dwRBitMask = 0xFF0000;
    td.ddpfPixelFormat.dwGBitMask = 0x00FF00;
    td.ddpfPixelFormat.dwBBitMask = 0x0000FF;
    IDirectDrawSurface7* tex = nullptr;
    dd->CreateSurface(&td, &tex, nullptr);
    DWORD block = 0;
    if (!tex || FAILED(dev->CreateStateBlock(D3DSBT_ALL, &block))) {
        CHECK(false, "lighting shader's variants: a texture and a state block");
        return;
    }
    DDSURFACEDESC2 l = {};
    l.dwSize = sizeof(l);
    if (SUCCEEDED(tex->Lock(nullptr, &l, DDLOCK_WAIT, nullptr))) {
        for (int y = 0; y < 32; y++)
            for (int x = 0; x < 32; x++)  // (smooth, and wrapping without an edge)
                reinterpret_cast<DWORD*>(static_cast<BYTE*>(l.lpSurface) + y * l.lPitch)[x] =
                    DWORD(abs(16 - x) * 15 + 15) << 16 | DWORD(abs(16 - y) * 15 + 15) << 8 | 0x80;
        tex->Unlock(nullptr);
    }
    const auto turned = [](float a, float x, float y, float z, float scale) {
        D3DMATRIX m = {};
        m._11 = m._33 = cosf(a) * scale, m._13 = -sinf(a) * scale, m._31 = sinf(a) * scale, m._22 = scale, m._44 = 1;
        m._41 = x, m._42 = y, m._43 = z;
        return m;
    };
    D3DMATRIX world[4] = {turned(0.3f, 0, 0, 0, 1), turned(-0.5f, 0.3f, 0.1f, 0.2f, 1), turned(0.1f, -0.2f, 0.2f, 0, 0.9f),
                          turned(0.9f, 0, -0.3f, 0.1f, 1.1f)};
    D3DMATRIX view = turned(0.1f, 0.05f, -0.05f, 2.5f, 1), proj = {};
    proj._11 = proj._22 = 1.6f, proj._33 = 1.1f, proj._34 = 1, proj._43 = -1.1f;
    D3DMATRIX move = {}, project = {};
    move._11 = 0.8f, move._12 = 0.3f, move._21 = -0.3f, move._22 = 0.8f, move._31 = 0.25f, move._32 = 0.4f, move._33 = 1,
    move._41 = 0.1f, move._44 = 1;
    project._11 = 0.5f, project._22 = 0.5f, project._13 = 0.3f, project._31 = 0.5f, project._32 = 0.6f, project._33 = 1.2f, project._44 = 1;
    static const D3DTRANSFORMSTATETYPE kWorld[4] = {D3DTRANSFORMSTATE_WORLD, D3DTRANSFORMSTATE_WORLD1,
                                                    D3DTRANSFORMSTATE_WORLD2, D3DTRANSFORMSTATE_WORLD3};
    struct Case {
        const char* what;
        DWORD tci, transform;
        const D3DMATRIX* m;
        int blend;
        bool plane, normalize, unlit;
    };
    const Case cases[] = {
        {"the vertex's texture coordinates moved and turned", 0, D3DTTFF_COUNT2, &move},
        {"the vertex's texture coordinates projected", 0, D3DTTFF_COUNT3 | D3DTTFF_PROJECTED, &project},
        {"coordinates from the normal", D3DTSS_TCI_CAMERASPACENORMAL, D3DTTFF_COUNT2, &move, 0, false, true},
        {"coordinates from the normal as they are", D3DTSS_TCI_CAMERASPACENORMAL, D3DTTFF_DISABLE, &move},
        {"coordinates from the position", D3DTSS_TCI_CAMERASPACEPOSITION, D3DTTFF_COUNT2, &move},
        {"coordinates from the position projected", D3DTSS_TCI_CAMERASPACEPOSITION, D3DTTFF_COUNT3 | D3DTTFF_PROJECTED, &project},
        {"coordinates from the reflection", D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR, D3DTTFF_COUNT2, &move, 0, false, true},
        {"two matrices blended", 0, D3DTTFF_DISABLE, &move, 1, false, true},
        {"three matrices blended", 0, D3DTTFF_DISABLE, &move, 2, false, true},
        {"four matrices blended", 0, D3DTTFF_DISABLE, &move, 3},
        {"a user clip plane", 0, D3DTTFF_DISABLE, &move, 0, true},
        {"two matrices, a clip plane, the reflection", D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR, D3DTTFF_COUNT2, &move, 1, true, true},
        {"unlit in table fog: coordinates from the position", D3DTSS_TCI_CAMERASPACEPOSITION, D3DTTFF_COUNT2, &move, 0, false, false, true},
        {"unlit in table fog: two matrices, a clip plane, coordinates from the normal", D3DTSS_TCI_CAMERASPACENORMAL,
         D3DTTFF_COUNT2, &move, 1, true, true, true},
    };
    D3DVIEWPORT7 vp = {8, 8, DWORD(kSize), DWORD(kSize), 0.0f, 1.0f};
    dev->SetViewport(&vp);
    static const D3DRENDERSTATETYPE kOff[] = {D3DRENDERSTATE_ZENABLE, D3DRENDERSTATE_ALPHABLENDENABLE,
                                              D3DRENDERSTATE_ALPHATESTENABLE, D3DRENDERSTATE_FOGENABLE,
                                              D3DRENDERSTATE_COLORKEYENABLE, D3DRENDERSTATE_DITHERENABLE};
    for (D3DRENDERSTATETYPE s : kOff) dev->SetRenderState(s, FALSE);
    dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRENDERSTATE_AMBIENT, 0x202020);
    dev->SetRenderState(D3DRENDERSTATE_SPECULARENABLE, TRUE);
    dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &view);
    dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &proj);
    D3DMATERIAL7 mat = {};
    mat.diffuse.r = mat.diffuse.g = mat.diffuse.b = mat.diffuse.a = 0.8f;
    mat.ambient = mat.diffuse;
    mat.specular.r = mat.specular.g = mat.specular.b = 0.3f;
    mat.power = 8;
    dev->SetMaterial(&mat);
    for (DWORD i = 0; i < 10; i++) {
        D3DLIGHT7 lt = {};
        lt.dltType = i ? D3DLIGHT_POINT : D3DLIGHT_DIRECTIONAL;
        lt.dvDirection.x = 0.4f, lt.dvDirection.z = 1.0f;
        lt.dvPosition.x = i == 1 ? 1.5f : -1.5f, lt.dvPosition.y = 1, lt.dvPosition.z = -1.5f;
        lt.dvRange = 100, lt.dvAttenuation1 = 0.5f;
        if (i < 3) lt.dcvDiffuse.r = 0.5f, lt.dcvDiffuse.g = i == 1 ? 0.2f : 0.5f, lt.dcvDiffuse.b = i == 2 ? 0.2f : 0.5f;
        lt.dcvSpecular = lt.dcvDiffuse;
        dev->SetLight(i, &lt);
        dev->LightEnable(i, FALSE);
    }
    dev->SetTexture(0, tex);
    dev->SetTexture(1, nullptr);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTFG_LINEAR);
    dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTFN_LINEAR);
    dev->SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTFP_NONE);
    dev->SetTextureStageState(0, D3DTSS_ADDRESS, D3DTADDRESS_WRAP);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    static DWORD shot[2][kSize * kSize];
    for (const Case& c : cases) {
        for (int k = 0; k < 4; k++) dev->SetTransform(kWorld[k], &world[k]);
        dev->SetRenderState(D3DRENDERSTATE_LIGHTING, !c.unlit);
        dev->SetRenderState(D3DRENDERSTATE_NORMALIZENORMALS, c.normalize);
        dev->SetRenderState(D3DRENDERSTATE_VERTEXBLEND, DWORD(c.blend));
        dev->SetTransform(D3DTRANSFORMSTATE_TEXTURE0, const_cast<D3DMATRIX*>(c.m));
        dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, c.tci);
        dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, c.transform);
        float plane[4] = {0.8f, 0.6f, 0.1f, 0.2f};
        dev->SetClipPlane(1, plane);
        dev->SetRenderState(D3DRENDERSTATE_CLIPPLANEENABLE, c.plane ? 2 : 0);
        for (int shader = 0; shader < 2; shader++) {
            for (DWORD i = 0; i < 10; i++) dev->LightEnable(i, i < 3 || (shader && !c.unlit));
            const float start = 500, end = 900;
            DWORD st, en;
            memcpy(&st, &start, 4);
            memcpy(&en, &end, 4);
            dev->SetRenderState(D3DRENDERSTATE_FOGENABLE, c.unlit && shader);
            dev->SetRenderState(D3DRENDERSTATE_FOGTABLEMODE, c.unlit && shader ? D3DFOG_LINEAR : D3DFOG_NONE);
            dev->SetRenderState(D3DRENDERSTATE_FOGSTART, st);
            dev->SetRenderState(D3DRENDERSTATE_FOGEND, en);
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF203050, 1.0f, 0);
            dev->BeginScene();
            if (c.blend) {
                static const DWORD kPos[4] = {0, D3DFVF_XYZB1, D3DFVF_XYZB2, D3DFVF_XYZB3};
                // (The weights after the FVF's own: the vertices repacked.)
                static BYTE packed[17 * 17 * sizeof(BV)];
                const size_t head = 12 + 4 * size_t(c.blend), stride = head + 20;
                for (int k = 0; k < 17 * 17; k++) {
                    memcpy(packed + k * stride, &blended[k], head);
                    memcpy(packed + k * stride + head, &blended[k].nx, 20);
                }
                dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, kPos[c.blend] | D3DFVF_NORMAL | D3DFVF_TEX1, packed, 17 * 17,
                                          idx, DWORD(ni), 0);
            } else {
                dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1, plain, 17 * 17, idx,
                                          DWORD(ni), 0);
            }
            dev->EndScene();
            DDSURFACEDESC2 b = {};
            b.dwSize = sizeof(b);
            if (FAILED(back->Lock(nullptr, &b, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) continue;
            for (int y = 0; y < kSize; y++) {
                const BYTE* row = static_cast<BYTE*>(b.lpSurface) + (y + 8) * b.lPitch;
                for (int x = 0; x < kSize; x++) {
                    if (b.ddpfPixelFormat.dwRGBBitCount == 16) {
                        const DWORD v = reinterpret_cast<const WORD*>(row)[x + 8];
                        shot[shader][y * kSize + x] = (v >> 11) << 19 | ((v >> 5) & 63) << 10 | (v & 31) << 3;
                    } else {
                        shot[shader][y * kSize + x] = reinterpret_cast<const DWORD*>(row)[x + 8] & 0xFFFFFF;
                    }
                }
            }
            back->Unlock(nullptr);
        }
        int off = 0, drawn = 0, worst = 0;
        const int close = bpp == 16 ? 16 : 10;  // (two steps of 16 bits' red or blue)
        for (int i = 0; i < kSize * kSize; i++) {
            int d = 0;
            for (int s = 0; s < 24; s += 8)
                d = std::max(d, abs(int((shot[0][i] >> s) & 0xFF) - int((shot[1][i] >> s) & 0xFF)));
            off += d > close;
            worst = std::max(worst, d);
            drawn += shot[0][i] != shot[0][0];
        }
        // (A clip plane's and the outline's edge: a pixel's rounding either way.)
        CHECK(drawn > 2000 && off <= (c.plane ? 24 : 12),
              "the lighting shader and D3D9 draw the same, %s: %d of %d pixels differ, by up to %d", c.what, off, drawn, worst);
    }
    for (DWORD i = 0; i < 10; i++) dev->LightEnable(i, FALSE);
    dev->ApplyStateBlock(block);
    dev->DeleteStateBlock(block);
    dev->SetTexture(0, nullptr);
    tex->Release();
}

static int Run(int w, int h, int bpp) {
    WNDCLASSA wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "d3d7test";
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowExA(0, "d3d7test", "D3D7 test", WS_POPUP, 0, 0, GetSystemMetrics(SM_CXSCREEN),
                                GetSystemMetrics(SM_CYSCREEN), nullptr, nullptr, wc.hInstance, nullptr);
    CHECK(hwnd != nullptr, "window");
    if (!hwnd) return 1;
    ShowWindow(hwnd, SW_SHOW);

    IDirectDraw7* dd = nullptr;
    HRESULT hr = DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    CHECK(SUCCEEDED(hr), "DirectDrawCreateEx -> 0x%08lx", hr);
    if (!dd) return 1;
    DDCAPS caps7 = {};
    caps7.dwSize = sizeof(caps7);
    hr = dd->GetCaps(&caps7, nullptr);
    CHECK(SUCCEEDED(hr) && (caps7.dwCaps & DDCAPS_3D) && (caps7.ddsCaps.dwCaps & DDSCAPS_3DDEVICE),
          "GetCaps reports a 3D accelerator (dwCaps 0x%08lx, ddsCaps 0x%08lx)", caps7.dwCaps, caps7.ddsCaps.dwCaps);
    hr = dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN | DDSCL_FPUSETUP);
    CHECK(SUCCEEDED(hr), "SetCooperativeLevel -> 0x%08lx", hr);
    hr = dd->SetDisplayMode(w, h, bpp, 0, 0);
    CHECK(SUCCEEDED(hr), "SetDisplayMode %dx%dx%d -> 0x%08lx", w, h, bpp, hr);

    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX | DDSCAPS_3DDEVICE;
    d.dwBackBufferCount = 1;
    IDirectDrawSurface7* front = nullptr;
    hr = dd->CreateSurface(&d, &front, nullptr);
    CHECK(SUCCEEDED(hr), "3D flip chain -> 0x%08lx", hr);
    if (!front) return 1;
    DDSCAPS2 caps = {DDSCAPS_BACKBUFFER, 0, 0, {0}};
    IDirectDrawSurface7* back = nullptr;
    hr = front->GetAttachedSurface(&caps, &back);
    CHECK(SUCCEEDED(hr) && back, "back buffer -> 0x%08lx", hr);
    if (!back) return 1;

    IDirect3D7* d3d = nullptr;
    hr = dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
    CHECK(SUCCEEDED(hr) && d3d, "QueryInterface(IDirect3D7) -> 0x%08lx", hr);
    if (!d3d) return 1;
    IDirect3DDevice7* dev = nullptr;
    hr = d3d->CreateDevice(IID_IDirect3DHALDevice, back, &dev);
    CHECK(SUCCEEDED(hr) && dev, "CreateDevice(HAL) -> 0x%08lx", hr);
    if (!dev) return 1;
    if (g_gamma) {  // "gamma": an inverting ramp on the primary (Direct3D frames shown through it)
        IDirectDrawGammaControl* gc = nullptr;
        if (SUCCEEDED(front->QueryInterface(IID_IDirectDrawGammaControl, reinterpret_cast<void**>(&gc)))) {
            DDGAMMARAMP ramp;
            for (int i = 0; i < 256; i++) ramp.red[i] = ramp.green[i] = ramp.blue[i] = WORD((255 - i) * 257);
            hr = gc->SetGammaRamp(0, &ramp);
            CHECK(SUCCEEDED(hr), "SetGammaRamp -> 0x%08lx", hr);
            gc->Release();
        }
    }
    D3DVIEWPORT7 vp = {0, 0, DWORD(w), DWORD(h), 0.0f, 1.0f};
    dev->SetViewport(&vp);
    dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
    dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);

    // Render to texture: a red clear and a green quad into a texture surface, then that
    // texture drawn onto the back buffer (twice, the second time after drawing into it
    // again: the GPU copy must follow).
    {
        DDSURFACEDESC2 t = {};
        t.dwSize = sizeof(t);
        t.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
        t.dwWidth = t.dwHeight = 64;
        t.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
        IDirectDrawSurface7* tex = nullptr;
        hr = dd->CreateSurface(&t, &tex, nullptr);
        CHECK(SUCCEEDED(hr) && tex, "render-target texture -> 0x%08lx", hr);
        auto pixelOf = [&](IDirectDrawSurface7* s, int x, int y) {
            DDSURFACEDESC2 l = {};
            l.dwSize = sizeof(l);
            DWORD c = 0;
            if (SUCCEEDED(s->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                const BYTE* row = static_cast<BYTE*>(l.lpSurface) + y * l.lPitch;
                if (l.ddpfPixelFormat.dwRGBBitCount == 16) {  // 565 to 888 (bits replicated)
                    const DWORD v = reinterpret_cast<const WORD*>(row)[x];
                    const DWORD r = v >> 11, g = (v >> 5) & 63, b = v & 31;
                    c = (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
                } else {
                    c = reinterpret_cast<const DWORD*>(row)[x] & 0xFFFFFF;
                }
                s->Unlock(nullptr);
            }
            return c;
        };
        auto pixel = [&](int x, int y) { return pixelOf(back, x, y); };
        struct TV { float x, y, z, rhw; DWORD c; float u, v; };
        for (int pass = 0; tex && pass < 2; pass++) {
            const DWORD col = pass ? 0x0000FF : 0x00FF00;
            dev->SetRenderTarget(tex, 0);
            D3DVIEWPORT7 tv = {0, 0, 64, 64, 0.0f, 1.0f};
            dev->SetViewport(&tv);
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFFFF0000, 1.0f, 0);
            dev->BeginScene();
            Vertex q[4] = {{0, 0, 0.5f, 1, col | 0xFF000000}, {32, 0, 0.5f, 1, col | 0xFF000000},
                           {0, 64, 0.5f, 1, col | 0xFF000000}, {32, 64, 0.5f, 1, col | 0xFF000000}};
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, q, 4, 0);
            dev->EndScene();
            dev->SetRenderTarget(back, 0);
            D3DVIEWPORT7 bv = {0, 0, DWORD(w), DWORD(h), 0.0f, 1.0f};
            dev->SetViewport(&bv);
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
            dev->SetTexture(0, tex);
            dev->BeginScene();
            TV quad[4] = {{0, 0, 0.5f, 1, 0xFFFFFFFF, 0, 0}, {128, 0, 0.5f, 1, 0xFFFFFFFF, 1, 0},
                          {0, 128, 0.5f, 1, 0xFFFFFFFF, 0, 1}, {128, 128, 0.5f, 1, 0xFFFFFFFF, 1, 1}};
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, quad, 4, 0);
            dev->EndScene();
            dev->SetTexture(0, nullptr);
            const DWORD l = pixel(16, 64), r = pixel(112, 64);
            CHECK(l == col && r == 0xFF0000, "render to texture, pass %d: left 0x%06lx, right 0x%06lx", pass + 1, l, r);
        }
        // Drawn into, then used colour-keyed (its red the key): the red half transparent. And a
        // mipmapped one drawn into at its top level. (Both copied on the GPU.)
        auto drawInto = [&](IDirectDrawSurface7* target) {
            dev->SetRenderTarget(target, 0);
            D3DVIEWPORT7 tv = {0, 0, 64, 64, 0.0f, 1.0f};
            dev->SetViewport(&tv);
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFFFF0000, 1.0f, 0);
            dev->BeginScene();
            Vertex q[4] = {{0, 0, 0.5f, 1, 0xFF00FF00}, {32, 0, 0.5f, 1, 0xFF00FF00}, {0, 64, 0.5f, 1, 0xFF00FF00},
                           {32, 64, 0.5f, 1, 0xFF00FF00}};
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, q, 4, 0);
            dev->EndScene();
            dev->SetRenderTarget(back, 0);
            D3DVIEWPORT7 bv = {0, 0, DWORD(w), DWORD(h), 0.0f, 1.0f};
            dev->SetViewport(&bv);
        };
        auto drawWith = [&](IDirectDrawSurface7* texture) {
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
            dev->SetTexture(0, texture);
            dev->BeginScene();
            TV quad[4] = {{0, 0, 0.5f, 1, 0xFFFFFFFF, 0, 0}, {128, 0, 0.5f, 1, 0xFFFFFFFF, 1, 0},
                          {0, 128, 0.5f, 1, 0xFFFFFFFF, 0, 1}, {128, 128, 0.5f, 1, 0xFFFFFFFF, 1, 1}};
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, quad, 4, 0);
            dev->EndScene();
            dev->SetTexture(0, nullptr);
        };
        if (tex) {
            DDPIXELFORMAT pf = {};
            pf.dwSize = sizeof(pf);
            tex->GetPixelFormat(&pf);
            DDCOLORKEY red = {pf.dwRBitMask, pf.dwRBitMask};
            tex->SetColorKey(DDCKEY_SRCBLT, &red);
            drawInto(tex);
            dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, TRUE);
            drawWith(tex);
            dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, FALSE);
            tex->SetColorKey(DDCKEY_SRCBLT, nullptr);
            const DWORD l = pixel(16, 64), r = pixel(112, 64);
            CHECK(l == 0x00FF00 && r == 0, "colour-keyed render-target texture: left 0x%06lx, right 0x%06lx (keyed out)", l, r);
            // The key works on the texel alone (Wine's test_colorkey_precision): with the
            // stage's alpha from a vertex alpha of 0 and no blending, the rest is still drawn.
            tex->SetColorKey(DDCKEY_SRCBLT, &red);
            dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, TRUE);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
            dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
            dev->SetTexture(0, tex);
            dev->BeginScene();
            TV clear[4] = {{0, 0, 0.5f, 1, 0x00FFFFFF, 0, 0}, {128, 0, 0.5f, 1, 0x00FFFFFF, 1, 0},
                           {0, 128, 0.5f, 1, 0x00FFFFFF, 0, 1}, {128, 128, 0.5f, 1, 0x00FFFFFF, 1, 1}};
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, clear, 4, 0);
            dev->EndScene();
            dev->SetTexture(0, nullptr);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_CURRENT);
            dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, FALSE);
            tex->SetColorKey(DDCKEY_SRCBLT, nullptr);
            const DWORD l2 = pixel(16, 64), r2 = pixel(112, 64);
            CHECK(l2 == 0x00FF00 && r2 == 0, "colour key with a vertex alpha of 0: left 0x%06lx, right 0x%06lx (keyed out)", l2, r2);
            // Stage 0's alpha from the vertices read by stage 1 (BLENDCURRENTALPHA: a splat's
            // blend weight) stays the vertices' with the key on: a weight of 1/255 shows stage
            // 1's blue, not the texture's green.
            tex->SetColorKey(DDCKEY_SRCBLT, &red);
            dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, TRUE);
            dev->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFF0000FF);
            dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
            dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_BLENDCURRENTALPHA);
            dev->SetTextureStageState(1, D3DTSS_COLORARG1, D3DTA_CURRENT);
            dev->SetTextureStageState(1, D3DTSS_COLORARG2, D3DTA_TFACTOR);
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
            dev->SetTexture(0, tex);
            dev->BeginScene();
            TV weight[4] = {{0, 0, 0.5f, 1, 0x01FFFFFF, 0, 0}, {128, 0, 0.5f, 1, 0x01FFFFFF, 1, 0},
                            {0, 128, 0.5f, 1, 0x01FFFFFF, 0, 1}, {128, 128, 0.5f, 1, 0x01FFFFFF, 1, 1}};
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, weight, 4, 0);
            dev->EndScene();
            dev->SetTexture(0, nullptr);
            dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
            dev->SetTextureStageState(1, D3DTSS_COLORARG1, D3DTA_TEXTURE);
            dev->SetTextureStageState(1, D3DTSS_COLORARG2, D3DTA_CURRENT);
            dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
            dev->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFFFFFF);
            dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, FALSE);
            tex->SetColorKey(DDCKEY_SRCBLT, nullptr);
            const DWORD l3 = pixel(16, 64);
            CHECK((l3 & 0xFF) >= 0xF0 && ((l3 >> 8) & 0xFF) < 0x10,
                  "colour key with stage 0's vertex alpha read by stage 1: left 0x%06lx (stage 1's blue)", l3);
        }
        if (tex) tex->Release();
        // A viewport larger than the render target (kept from the back buffer, S
        // §SetRenderTarget): untransformed vertices mapped by it, the target cutting what is
        // outside. A quad over the viewport's top-left quarter covers all of the 64x64 target.
        {
            IDirectDrawSurface7* small = nullptr;
            if (SUCCEEDED(dd->CreateSurface(&t, &small, nullptr))) {
                struct V { float x, y, z; DWORD c; };
                const V q[4] = {{-1.0f, 1.0f, 0.5f, 0xFF00FF00}, {-0.5f, 1.0f, 0.5f, 0xFF00FF00},
                                {-1.0f, 0.5f, 0.5f, 0xFF00FF00}, {-0.5f, 0.5f, 0.5f, 0xFF00FF00}};
                dev->SetRenderTarget(small, 0);
                dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
                dev->BeginScene();
                dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_DIFFUSE, const_cast<V*>(q), 4, 0);
                dev->EndScene();
                dev->SetRenderTarget(back, 0);
                const DWORD a = pixelOf(small, 8, 8), b = pixelOf(small, 56, 56);
                CHECK(a == 0x00FF00 && b == 0x00FF00, "viewport larger than the render target: %06lx %06lx (all drawn)", a, b);
                small->Release();
            }
        }
        // A render target drawn into, blitted to the back buffer (copied on the GPU): as is, and
        // stretched 2x.
        {
            IDirectDrawSurface7* rt = nullptr;
            if (SUCCEEDED(dd->CreateSurface(&t, &rt, nullptr))) {
                drawInto(rt);
                dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
                RECT at = {100, 10, 164, 74}, big = {200, 10, 328, 138};
                const HRESULT h1 = back->Blt(&at, rt, nullptr, DDBLT_WAIT, nullptr);
                const HRESULT h2 = back->Blt(&big, rt, nullptr, DDBLT_WAIT, nullptr);
                const DWORD a = pixel(110, 40), b = pixel(160, 40), c = pixel(220, 70), e = pixel(320, 70), o = pixel(90, 40);
                CHECK(SUCCEEDED(h1) && SUCCEEDED(h2) && a == 0x00FF00 && b == 0xFF0000 && c == 0x00FF00 && e == 0xFF0000 && o == 0,
                      "render target blitted to the back buffer: %06lx %06lx, stretched %06lx %06lx, outside %06lx", a, b, c, e, o);
                rt->Release();
            }
        }
        {
            DDSURFACEDESC2 m = t;
            m.dwFlags |= DDSD_MIPMAPCOUNT;
            m.dwMipMapCount = 2;
            m.ddsCaps.dwCaps |= DDSCAPS_MIPMAP | DDSCAPS_COMPLEX;
            IDirectDrawSurface7* mip = nullptr;
            hr = dd->CreateSurface(&m, &mip, nullptr);
            if (mip) {
                drawInto(mip);
                drawWith(mip);
                const DWORD l = pixel(16, 64), r = pixel(112, 64);
                CHECK(l == 0x00FF00 && r == 0xFF0000, "mipmapped render-target texture: left 0x%06lx, right 0x%06lx", l, r);
                mip->Release();
            } else {
                CHECK(false, "mipmapped render-target texture -> 0x%08lx", hr);
            }
        }

        // A 64x64 texture of one-pixel black and white squares drawn 8x8, point-filtered and
        // with no mip filter: black or white without mipmaps; grey with mipmaps=on (the GPU's
        // smaller levels average it).
        DDSURFACEDESC2 c = {};
        c.dwSize = sizeof(c);
        c.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        c.dwWidth = c.dwHeight = 64;
        c.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
        c.ddpfPixelFormat.dwSize = sizeof(c.ddpfPixelFormat);
        c.ddpfPixelFormat.dwFlags = DDPF_RGB;
        c.ddpfPixelFormat.dwRGBBitCount = 32;
        c.ddpfPixelFormat.dwRBitMask = 0xFF0000;
        c.ddpfPixelFormat.dwGBitMask = 0xFF00;
        c.ddpfPixelFormat.dwBBitMask = 0xFF;
        IDirectDrawSurface7* checker = nullptr;
        hr = dd->CreateSurface(&c, &checker, nullptr);
        CHECK(SUCCEEDED(hr) && checker, "checker texture -> 0x%08lx", hr);
        DDSURFACEDESC2 l = {};
        l.dwSize = sizeof(l);
        if (checker && SUCCEEDED(checker->Lock(nullptr, &l, DDLOCK_WAIT, nullptr))) {
            for (int y = 0; y < 64; y++)
                for (int x = 0; x < 64; x++)
                    reinterpret_cast<DWORD*>(static_cast<BYTE*>(l.lpSurface) + y * l.lPitch)[x] = ((x + y) & 1) ? 0xFFFFFF : 0;
            checker->Unlock(nullptr);
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFFFF0000, 1.0f, 0);
            dev->SetTexture(0, checker);
            dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTFN_POINT);
            dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTFG_POINT);
            dev->SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTFP_NONE);
            dev->BeginScene();
            TV small[4] = {{0, 0, 0.5f, 1, 0xFFFFFFFF, 0, 0}, {8, 0, 0.5f, 1, 0xFFFFFFFF, 1, 0},
                           {0, 8, 0.5f, 1, 0xFFFFFFFF, 0, 1}, {8, 8, 0.5f, 1, 0xFFFFFFFF, 1, 1}};
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, small, 4, 0);
            dev->EndScene();
            dev->SetTexture(0, nullptr);
            const DWORD p = pixel(4, 4), g = (p >> 8) & 0xFF;
            const char* what = p == 0 || p == 0xFFFFFF ? "no mipmaps" : (g > 0x40 && g < 0xC0) ? "mipmapped (mipmaps=on)" : "?";
            CHECK(what[0] != '?', "checker texture drawn 8x smaller: 0x%06lx, %s", p, what);
            // Drawn 1:1 at whole coordinates with bilinear filtering: Direct3D's pixel centres
            // fall on texel edges (each pixel blends two texels: grey); alternatepixelcenter=on
            // puts them on texel centres (exact black and white).
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFFFF0000, 1.0f, 0);
            dev->SetTexture(0, checker);
            dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTFN_LINEAR);
            dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTFG_LINEAR);
            dev->BeginScene();
            TV one[4] = {{0, 0, 0.5f, 1, 0xFFFFFFFF, 0, 0}, {64, 0, 0.5f, 1, 0xFFFFFFFF, 1, 0},
                         {0, 64, 0.5f, 1, 0xFFFFFFFF, 0, 1}, {64, 64, 0.5f, 1, 0xFFFFFFFF, 1, 1}};
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, one, 4, 0);
            dev->EndScene();
            dev->SetTexture(0, nullptr);
            dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTFN_POINT);
            dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTFG_POINT);
            const DWORD q = pixel(10, 10), qg = (q >> 8) & 0xFF;
            const char* centre = q == 0 || q == 0xFFFFFF ? "texel centres (alternatepixelcenter=on)"
                                 : (qg > 0x40 && qg < 0xC0) ? "texel edges (Direct3D's)" : "?";
            CHECK(centre[0] != '?', "checker texture drawn 1:1, bilinear: 0x%06lx, pixel centres on %s", q, centre);
        }
        if (checker) checker->Release();
        checker = nullptr;
        // One-pixel vertical stripes drawn 64x8, squashed only vertically, with linear and mip
        // filtering: mipmapped (the game's levels or mipmaps=on), an isotropic filter picks a
        // level small enough for the vertical squash and blurs the stripes grey; anisotropy=8
        // and up keeps them.
        c.dwFlags |= DDSD_MIPMAPCOUNT;
        c.dwMipMapCount = 7;
        c.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_MIPMAP | DDSCAPS_COMPLEX;
        hr = dd->CreateSurface(&c, &checker, nullptr);
        CHECK(SUCCEEDED(hr) && checker, "mipmapped stripes texture -> 0x%08lx", hr);
        IDirectDrawSurface7* level = checker;
        if (level) level->AddRef();
        for (int n = 64; level && n >= 1; n /= 2) {  // every level: stripes, the small ones grey
            DDSURFACEDESC2 m = {};
            m.dwSize = sizeof(m);
            if (SUCCEEDED(level->Lock(nullptr, &m, DDLOCK_WAIT, nullptr))) {
                for (int y = 0; y < n; y++)
                    for (int x = 0; x < n; x++)
                        reinterpret_cast<DWORD*>(static_cast<BYTE*>(m.lpSurface) + y * m.lPitch)[x] =
                            n == 64 ? ((x & 1) ? 0xFFFFFF : 0) : 0x808080;
                level->Unlock(nullptr);
            }
            DDSCAPS2 mc = {DDSCAPS_TEXTURE | DDSCAPS_MIPMAP, 0, 0, {0}};
            IDirectDrawSurface7* next = nullptr;
            level->GetAttachedSurface(&mc, &next);
            level->Release();
            level = next;
        }
        if (level) level->Release();
        if (checker) {
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFFFF0000, 1.0f, 0);
            dev->SetTexture(0, checker);
            dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTFN_LINEAR);
            dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTFG_LINEAR);
            dev->SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTFP_LINEAR);
            dev->BeginScene();
            // Half a pixel left: 1:1 across, each pixel on a texel's centre (not between two).
            TV flat[4] = {{-0.5f, 0, 0.5f, 1, 0xFFFFFFFF, 0, 0}, {63.5f, 0, 0.5f, 1, 0xFFFFFFFF, 1, 0},
                          {-0.5f, 8, 0.5f, 1, 0xFFFFFFFF, 0, 1}, {63.5f, 8, 0.5f, 1, 0xFFFFFFFF, 1, 1}};
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, flat, 4, 0);
            dev->EndScene();
            dev->SetTexture(0, nullptr);
            dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTFN_POINT);
            dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTFG_POINT);
            dev->SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTFP_NONE);
            int lo = 255, hi = 0;
            for (int x = 20; x < 28; x++) {
                const int g = int((pixel(x, 4) >> 8) & 0xFF);
                lo = std::min(lo, g);
                hi = std::max(hi, g);
            }
            CHECK(true, "stripes squashed 8x vertically: green %d..%d, %s", lo, hi,
                  hi - lo > 0x60 ? "stripes kept (anisotropic)" : "blurred (isotropic)");
        }
        if (checker) checker->Release();

        // An 8-bit palettized texture whose palette has DDPCAPS_ALPHA (each entry's peFlags is
        // its alpha, as PopCap's SexyApp games use them: Bejeweled 2's menu). Drawn
        // alpha-blended on black, its left half (alpha 0x40) must come out dark grey and its
        // right half (alpha 0xFF) white.
        {
            D3DDEVICEDESC7 caps3d = {};
            const bool alphaPalCaps = SUCCEEDED(dev->GetCaps(&caps3d)) &&
                                      (caps3d.dpcTriCaps.dwTextureCaps & D3DPTEXTURECAPS_ALPHAPALETTE);
            DDSURFACEDESC2 pd = {};
            pd.dwSize = sizeof(pd);
            pd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
            pd.dwWidth = pd.dwHeight = 64;
            pd.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
            pd.ddpfPixelFormat.dwSize = sizeof(pd.ddpfPixelFormat);
            pd.ddpfPixelFormat.dwFlags = DDPF_RGB | DDPF_PALETTEINDEXED8;
            pd.ddpfPixelFormat.dwRGBBitCount = 8;
            IDirectDrawSurface7* ptex = nullptr;
            IDirectDrawPalette* apal = nullptr;
            PALETTEENTRY ents[256] = {};
            ents[1] = {0xFF, 0xFF, 0xFF, 0x40};
            ents[2] = {0xFF, 0xFF, 0xFF, 0xFF};
            hr = dd->CreateSurface(&pd, &ptex, nullptr);
            const HRESULT hp = dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256 | DDPCAPS_ALPHA, ents, &apal, nullptr);
            CHECK(SUCCEEDED(hr) && ptex && SUCCEEDED(hp) && apal, "alpha-palette texture -> 0x%08lx, palette -> 0x%08lx", hr, hp);
            DDSURFACEDESC2 pl = {};
            pl.dwSize = sizeof(pl);
            HRESULT hs = E_FAIL, hl = E_FAIL;
            if (ptex && apal && SUCCEEDED(hs = ptex->SetPalette(apal))) hl = ptex->Lock(nullptr, &pl, DDLOCK_WAIT, nullptr);
            if (ptex && apal)
                CHECK(SUCCEEDED(hs) && SUCCEEDED(hl), "alpha-palette texture: SetPalette 0x%08lx, Lock 0x%08lx", hs, hl);
            if (SUCCEEDED(hl)) {
                for (int y = 0; y < 64; y++) {
                    memset(static_cast<BYTE*>(pl.lpSurface) + y * pl.lPitch, 1, 32);
                    memset(static_cast<BYTE*>(pl.lpSurface) + y * pl.lPitch + 32, 2, 32);
                }
                ptex->Unlock(nullptr);
                dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
                dev->SetTexture(0, ptex);
                dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
                dev->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
                dev->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
                dev->BeginScene();
                TV aq[4] = {{0, 0, 0.5f, 1, 0xFFFFFFFF, 0, 0}, {128, 0, 0.5f, 1, 0xFFFFFFFF, 1, 0},
                            {0, 128, 0.5f, 1, 0xFFFFFFFF, 0, 1}, {128, 128, 0.5f, 1, 0xFFFFFFFF, 1, 1}};
                dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, aq, 4, 0);
                dev->EndScene();
                dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
                dev->SetTexture(0, nullptr);
                const DWORD dark = pixel(16, 64), light = pixel(112, 64), dg = (dark >> 8) & 0xFF;
                CHECK(!alphaPalCaps || (dg > 0x30 && dg < 0x50 && light == 0xFFFFFF),
                      "alpha-palette texture blended%s: alpha 0x40 half 0x%06lx (want about 0x404040), alpha 0xFF half 0x%06lx",
                      alphaPalCaps ? "" : " (no D3DPTEXTURECAPS_ALPHAPALETTE: not checked)", dark, light);
            }
            if (ptex) ptex->Release();
            if (apal) apal->Release();
        }

        // Eight additive passes of a faint blue (3 of 255): a 16-bit render target rounds
        // each one back to nothing; drawn in 32 bits (render32=on) they add up (24). (Wine's
        // OpenGL renderer keeps 16-bit targets at higher precision: they add up there too.)
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
        dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
        dev->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_ONE);
        dev->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ONE);
        dev->BeginScene();
        for (int i = 0; i < 8; i++) {
            Vertex f[4] = {{0, 0, 0.5f, 1, 0xFF000003}, {16, 0, 0.5f, 1, 0xFF000003},
                           {0, 16, 0.5f, 1, 0xFF000003}, {16, 16, 0.5f, 1, 0xFF000003}};
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, f, 4, 0);
        }
        dev->EndScene();
        dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
        const DWORD acc = pixel(8, 8) & 0xFF;
        CHECK(true, "eight faint additive passes: blue %lu, %s", acc,
              acc >= 0x10 ? "accumulated (the target keeps more than 16 bits)" : "rounded away (16-bit precision)");

        // A white triangle with a slanted edge on black: without antialiasing every pixel on
        // the edge is black or white; with it (antialiasing=N) some are in between. Depth
        // tested, so 3D (antialias2d=off leaves 2D draws single-sampled).
        dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
        dev->SetRenderState(D3DRENDERSTATE_ZENABLE, TRUE);
        dev->SetRenderState(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
        dev->BeginScene();
        Vertex tri[3] = {{0, 0, 0.5f, 1, 0xFFFFFFFF}, {40, 0, 0.5f, 1, 0xFFFFFFFF}, {0, 31, 0.5f, 1, 0xFFFFFFFF}};
        dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, tri, 3, 0);
        dev->EndScene();
        int between = 0;
        for (int y = 0; y < 30; y++)
            for (int x = 0; x < 40; x++) {
                const DWORD g = (pixel(x, y) >> 8) & 0xFF;
                if (g > 0x10 && g < 0xF0) between++;
            }
        CHECK(true, "a slanted triangle edge: %d pixels in between, %s", between,
              between ? "antialiased" : "not antialiased");

        // 2D written into the back buffer between 3D draws, with no clear: the drawing after
        // it keeps it (with antialiasing, it is copied into the multisampled surface).
        DDBLTFX fill = {};
        fill.dwSize = sizeof(fill);
        fill.dwFillColor = 0xFFFFFFFF;  // white in any RGB layout
        RECT block = {100, 100, 108, 108};
        back->Blt(&block, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fill);
        dev->BeginScene();
        Vertex red[3] = {{200, 100, 0.5f, 1, 0xFFFF0000}, {240, 100, 0.5f, 1, 0xFFFF0000}, {200, 140, 0.5f, 1, 0xFFFF0000}};
        dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, red, 3, 0);
        dev->EndScene();
        const DWORD kept = pixel(104, 104), drawn = pixel(205, 105), triangle = pixel(8, 4);
        CHECK(kept == 0xFFFFFF && drawn == 0xFF0000 && triangle == 0xFFFFFF,
              "2D between 3D draws kept: block 0x%06lx, new triangle 0x%06lx, earlier triangle 0x%06lx", kept, drawn, triangle);

        // Transformed vertices with rhw 0 in a draw that also has valid ones (Moto Racer's menu
        // letters): hardware of the era drew them coloured; Direct3D 9 alone makes 0/0 of the
        // colour of a triangle whose rhw are all 0.
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
        dev->BeginScene();
        Vertex mixed[6] = {{300, 100, 0.5f, 0, 0xFFFFFFFF}, {340, 100, 0.5f, 0, 0xFFFFFFFF}, {300, 140, 0.5f, 0, 0xFFFFFFFF},
                           {360, 100, 0.5f, 1, 0xFFFFFFFF}, {400, 100, 0.5f, 1, 0xFFFFFFFF}, {360, 140, 0.5f, 1, 0xFFFFFFFF}};
        dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, mixed, 6, 0);
        dev->EndScene();
        const DWORD zeroTri = pixel(305, 105), validTri = pixel(365, 105);
        CHECK(zeroTri == 0xFFFFFF && validTri == 0xFFFFFF, "rhw 0 beside valid rhw in one draw: 0x%06lx, valid 0x%06lx", zeroTri, validTri);

        // An indexed draw from vertices of which one it doesn't use has a negative rhw (behind
        // the eye: NFS Porsche Unleashed's sky, 2 triangles of a buffer of 100). The vertex
        // isn't drawn and changes nothing: the triangle's colours run as drawn from its own
        // vertices alone (dd2d9 flattened every rhw of the draw for it, losing the
        // perspective, and the depth table fog takes).
        {
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
            dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
            Vertex withBad[4] = {{0, 0, 0.5f, -0.01f, 0xFFFFFFFF},
                                 {300, 300, 0.5f, 1.0f, 0xFFFF0000}, {600, 300, 0.5f, 0.05f, 0xFF0000FF}, {300, 420, 0.5f, 0.05f, 0xFF0000FF}};
            Vertex own[3] = {withBad[1], withBad[2], withBad[3]};
            WORD used[3] = {1, 2, 3}, all[3] = {0, 1, 2};
            dev->BeginScene();
            dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, withBad, 4, used, 3, 0);
            dev->EndScene();
            const DWORD a1 = pixel(400, 305), a2 = pixel(330, 380);
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
            dev->BeginScene();
            dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, own, 3, all, 3, 0);
            dev->EndScene();
            const DWORD b1 = pixel(400, 305), b2 = pixel(330, 380);
            const auto alike = [](DWORD x, DWORD y) {
                for (int sh = 0; sh < 24; sh += 8)
                    if (std::abs(int((x >> sh) & 0xFF) - int((y >> sh) & 0xFF)) > 8) return false;
                return true;
            };
            CHECK(alike(a1, b1) && alike(a2, b2) && a1 != 0,
                  "an indexed draw's unused vertex with a negative rhw changes nothing: 0x%06lx 0x%06lx, drawn without it 0x%06lx 0x%06lx",
                  a1, a2, b1, b2);
        }

        // Transformed vertices past depth 1 with the depth test on (NFS Porsche Unleashed's
        // sky haze, z up to 11): the hardware of the era clamped the depth per pixel and drew
        // the whole triangle; Direct3D 9 with clipping cut it where z passed 1.
        dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
        dev->SetRenderState(D3DRENDERSTATE_ZENABLE, TRUE);
        dev->SetRenderState(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
        dev->BeginScene();
        Vertex deep[3] = {{420, 100, 0.5f, 1, 0xFFFFFFFF}, {520, 100, 3.0f, 1, 0xFFFFFFFF}, {420, 140, 0.5f, 1, 0xFFFFFFFF}};
        dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, deep, 3, 0);
        dev->EndScene();
        const DWORD nearPart = pixel(425, 104), farPart = pixel(500, 102);
        CHECK(nearPart == 0xFFFFFF && farPart == 0xFFFFFF, "depth past 1 clamped, not clipped: near 0x%06lx, far 0x%06lx", nearPart, farPart);

        // A 2D triangle (transformed, one depth, the depth test off): with antialiasing and
        // antialias2d off, its edge is drawn as without antialiasing (a HUD stays sharp).
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
        dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
        dev->BeginScene();
        Vertex flat2d[3] = {{0, 200, 0.5f, 1, 0xFFFFFFFF}, {40, 200, 0.5f, 1, 0xFFFFFFFF}, {0, 231, 0.5f, 1, 0xFFFFFFFF}};
        dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, flat2d, 3, 0);
        dev->EndScene();
        dev->SetRenderState(D3DRENDERSTATE_ZENABLE, TRUE);
        int between2d = 0;
        for (int y = 200; y < 230; y++)
            for (int x = 0; x < 40; x++) {
                const DWORD g = (pixel(x, y) >> 8) & 0xFF;
                if (g > 0x10 && g < 0xF0) between2d++;
            }
        CHECK(true, "a 2D triangle's edge: %d pixels in between, %s", between2d, between2d ? "antialiased" : "sharp");

        // A cut-out sprite (alpha tested) whose texture is transparent except a white column
        // at its left edge, drawn with its right edge at a fractional position: nothing may
        // show past that edge. (With antialiasing, the edge pixels' texture coordinate falls
        // just past 1, and wrapping reads the white column there unless dd2d9 clamps.)
        DDSURFACEDESC2 a = {};
        a.dwSize = sizeof(a);
        a.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        a.dwWidth = a.dwHeight = 16;
        a.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
        a.ddpfPixelFormat.dwSize = sizeof(a.ddpfPixelFormat);
        a.ddpfPixelFormat.dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS;
        a.ddpfPixelFormat.dwRGBBitCount = 32;
        a.ddpfPixelFormat.dwRBitMask = 0xFF0000;
        a.ddpfPixelFormat.dwGBitMask = 0xFF00;
        a.ddpfPixelFormat.dwBBitMask = 0xFF;
        a.ddpfPixelFormat.dwRGBAlphaBitMask = 0xFF000000;
        IDirectDrawSurface7* sprite = nullptr;
        hr = dd->CreateSurface(&a, &sprite, nullptr);
        DDSURFACEDESC2 sl = {};
        sl.dwSize = sizeof(sl);
        if (SUCCEEDED(hr) && sprite && SUCCEEDED(sprite->Lock(nullptr, &sl, DDLOCK_WAIT, nullptr))) {
            for (int y = 0; y < 16; y++)
                for (int x = 0; x < 16; x++)
                    reinterpret_cast<DWORD*>(static_cast<BYTE*>(sl.lpSurface) + y * sl.lPitch)[x] = x == 0 ? 0xFFFFFFFF : 0;
            sprite->Unlock(nullptr);
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
            dev->SetTexture(0, sprite);
            dev->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, TRUE);
            dev->SetRenderState(D3DRENDERSTATE_ALPHAREF, 0x80);
            dev->SetRenderState(D3DRENDERSTATE_ALPHAFUNC, D3DCMP_GREATER);
            dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            dev->SetTextureStageState(0, D3DTSS_ADDRESS, D3DTADDRESS_WRAP);
            dev->BeginScene();
            TV spr[4] = {{300.3f, 100, 0.5f, 1, 0xFFFFFFFF, 0, 0}, {364.3f, 100, 0.5f, 1, 0xFFFFFFFF, 1, 0},
                         {300.3f, 164, 0.5f, 1, 0xFFFFFFFF, 0, 1}, {364.3f, 164, 0.5f, 1, 0xFFFFFFFF, 1, 1}};
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, spr, 4, 0);
            dev->EndScene();
            dev->SetTexture(0, nullptr);
            dev->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, FALSE);
            dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            int lit = 0;
            for (int y = 104; y < 160; y++)
                for (int x = 362; x < 368; x++)
                    if (pixel(x, y)) lit++;
            CHECK(lit == 0, "cut-out sprite's right edge: %d pixels lit past it (a line wrapped from the other side)", lit);
        }
        if (sprite) sprite->Release();

        {
            // More lights enabled than the GPU lights at once (8 as a rule; a HAL device
            // reports no limit, as XP lit its vertices itself): the ones that light the object
            // most are used. Eight dim green lights enabled first, then a bright red one: the
            // red one must show (D3D9 refused the ninth, whichever it was).
            struct LitVertex {
                float x, y, z, nx, ny, nz;
            };
            const LitVertex quad[4] = {{-0.5f, 0.5f, 0.5f, 0, 0, -1}, {0.5f, 0.5f, 0.5f, 0, 0, -1},
                                       {-0.5f, -0.5f, 0.5f, 0, 0, -1}, {0.5f, -0.5f, 0.5f, 0, 0, -1}};
            D3DMATRIX id = {};
            id._11 = id._22 = id._33 = id._44 = 1;
            D3DMATRIX oldW, oldV, oldP;
            dev->GetTransform(D3DTRANSFORMSTATE_WORLD, &oldW);
            dev->GetTransform(D3DTRANSFORMSTATE_VIEW, &oldV);
            dev->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &oldP);
            dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &id);
            dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &id);
            dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &id);
            const D3DRENDERSTATETYPE states[] = {D3DRENDERSTATE_LIGHTING, D3DRENDERSTATE_AMBIENT, D3DRENDERSTATE_CULLMODE,
                                                 D3DRENDERSTATE_ZENABLE, D3DRENDERSTATE_SPECULARENABLE,
                                                 D3DRENDERSTATE_ALPHABLENDENABLE};
            const DWORD values[] = {TRUE, 0, D3DCULL_NONE, D3DZB_FALSE, FALSE, FALSE};
            DWORD old[6] = {}, oldOp = 0;
            for (int k = 0; k < 6; k++) {
                dev->GetRenderState(states[k], &old[k]);
                dev->SetRenderState(states[k], values[k]);
            }
            dev->GetTextureStageState(0, D3DTSS_COLOROP, &oldOp);
            dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
            D3DMATERIAL7 white = {}, oldMat = {};
            white.diffuse.r = white.diffuse.g = white.diffuse.b = white.diffuse.a = 1.0f;
            dev->GetMaterial(&oldMat);
            dev->SetMaterial(&white);
            for (DWORD i = 0; i < 9; i++) {
                D3DLIGHT7 lt = {};
                lt.dltType = D3DLIGHT_DIRECTIONAL;
                lt.dvDirection.z = 1.0f;
                if (i < 8) lt.dcvDiffuse.g = 0.02f;
                else lt.dcvDiffuse.r = 0.9f;
                dev->SetLight(i, &lt);
                dev->LightEnable(i, TRUE);
            }
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
            dev->BeginScene();
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_NORMAL, const_cast<LitVertex*>(quad), 4, 0);
            dev->EndScene();
            const DWORD lit = pixel(w / 2, h / 2);
            for (DWORD i = 0; i < 9; i++) dev->LightEnable(i, FALSE);
            dev->SetMaterial(&oldMat);
            dev->SetTextureStageState(0, D3DTSS_COLOROP, oldOp);
            for (int k = 0; k < 6; k++) dev->SetRenderState(states[k], old[k]);
            dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &oldW);
            dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &oldV);
            dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &oldP);
            CHECK(abs(int((lit >> 16) & 0xFF) - 230) <= 6 && abs(int((lit >> 8) & 0xFF) - 41) <= 4,
                  "nine lights enabled: the quad is 0x%06lx (0xe62900: red 0.9 from the ninth, green 8 x 0.02 from the others)",
                  lit & 0xFFFFFF);
        }

        {
            // The same scene lit by three lights (the GPU's own lighting) and with seven black
            // lights more (past the GPU's eight: dd2d9's lighting): a point light with
            // attenuation, a spotlight and a directional one, with ambient and specular, look
            // the same either way.
            struct LitVertex {
                float x, y, z, nx, ny, nz;
            };
            // (Indexed, the first two vertices reached by no index: only the others are lit.)
            const LitVertex quad[6] = {{9, 9, 9, 9, 9, 9}, {-9, -9, -9, -9, -9, -9},
                                       {-0.5f, 0.5f, 0.5f, 0.3f, 0.1f, -0.948f}, {0.5f, 0.5f, 0.5f, -0.2f, 0.2f, -0.959f},
                                       {-0.5f, -0.5f, 0.5f, 0.1f, -0.3f, -0.948f}, {0.5f, -0.5f, 0.5f, 0, 0, -1}};
            WORD corners[6] = {2, 3, 4, 4, 3, 5};
            D3DMATRIX id = {};
            id._11 = id._22 = id._33 = id._44 = 1;
            D3DMATRIX world = id, oldW, oldV, oldP;
            world._11 = 1.2f, world._41 = 0.05f, world._42 = -0.03f;  // (a scale: normals renormalized or not, as the state says)
            dev->GetTransform(D3DTRANSFORMSTATE_WORLD, &oldW);
            dev->GetTransform(D3DTRANSFORMSTATE_VIEW, &oldV);
            dev->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &oldP);
            dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &world);
            dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &id);
            dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &id);
            const D3DRENDERSTATETYPE states[] = {D3DRENDERSTATE_LIGHTING, D3DRENDERSTATE_AMBIENT, D3DRENDERSTATE_CULLMODE,
                                                 D3DRENDERSTATE_ZENABLE, D3DRENDERSTATE_SPECULARENABLE,
                                                 D3DRENDERSTATE_ALPHABLENDENABLE, D3DRENDERSTATE_NORMALIZENORMALS};
            const DWORD values[] = {TRUE, 0x00101820, D3DCULL_NONE, D3DZB_FALSE, TRUE, FALSE, TRUE};
            DWORD old[7] = {}, oldOp = 0;
            for (int k = 0; k < 7; k++) {
                dev->GetRenderState(states[k], &old[k]);
                dev->SetRenderState(states[k], values[k]);
            }
            dev->GetTextureStageState(0, D3DTSS_COLOROP, &oldOp);
            dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
            D3DMATERIAL7 mat = {}, oldMat = {};
            mat.diffuse = {{0.9f}, {0.8f}, {1.0f}, {1.0f}};
            mat.ambient = {{1.0f}, {0.5f}, {0.25f}, {1.0f}};
            mat.specular = {{0.5f}, {0.6f}, {0.4f}, {1.0f}};
            mat.emissive = {{0.02f}, {0.0f}, {0.04f}, {0.0f}};
            mat.power = 6.0f;
            dev->GetMaterial(&oldMat);
            dev->SetMaterial(&mat);
            D3DLIGHT7 lt[3] = {};
            lt[0].dltType = D3DLIGHT_POINT;
            lt[0].dcvDiffuse = {{0.8f}, {0.3f}, {0.1f}, {1.0f}};
            lt[0].dcvSpecular = {{0.6f}, {0.6f}, {0.6f}, {1.0f}};
            lt[0].dvPosition = {{0.4f}, {0.3f}, {-0.6f}};
            lt[0].dvRange = 10.0f;
            lt[0].dvAttenuation0 = 0.4f, lt[0].dvAttenuation1 = 0.5f, lt[0].dvAttenuation2 = 0.2f;
            lt[1].dltType = D3DLIGHT_SPOT;
            lt[1].dcvDiffuse = {{0.1f}, {0.4f}, {0.9f}, {1.0f}};
            lt[1].dcvAmbient = {{0.1f}, {0.1f}, {0.0f}, {1.0f}};
            lt[1].dvPosition = {{-0.3f}, {0.0f}, {-1.0f}};
            lt[1].dvDirection = {{0.196f}, {0.0f}, {0.981f}};
            lt[1].dvRange = 10.0f;
            lt[1].dvAttenuation0 = 1.0f;
            lt[1].dvFalloff = 1.0f, lt[1].dvTheta = 0.3f, lt[1].dvPhi = 0.9f;
            lt[2].dltType = D3DLIGHT_DIRECTIONAL;
            lt[2].dcvDiffuse = {{0.15f}, {0.2f}, {0.1f}, {1.0f}};
            lt[2].dcvSpecular = {{0.3f}, {0.2f}, {0.5f}, {1.0f}};
            lt[2].dvDirection = {{0.3f}, {-0.2f}, {0.933f}};
            for (DWORD i = 0; i < 10; i++) {
                D3DLIGHT7 black = {};
                black.dltType = D3DLIGHT_DIRECTIONAL;
                black.dvDirection.z = 1.0f;
                dev->SetLight(i, i < 3 ? &lt[i] : &black);
                dev->LightEnable(i, i < 3);
            }
            // The same quad three ways: as it is; with its own colours as the material's
            // (COLORVERTEX: the diffuse and ambient from the vertex's diffuse, the specular from
            // its specular); and blended between two world matrices by a weight per vertex.
            struct ColourVertex {
                float x, y, z, nx, ny, nz;
                DWORD diffuse, specular;
            };
            struct BlendVertex {
                float x, y, z, weight, nx, ny, nz;
            };
            static const DWORD kDiffuse[4] = {0xFFFF8040, 0xFF40FF80, 0xFF8040FF, 0xFFFFFFFF};
            static const DWORD kSpecular[4] = {0xFF808080, 0xFFFF4040, 0xFF40FF40, 0xFF4040FF};
            static const float kWeight[4] = {1.0f, 0.7f, 0.4f, 0.0f};
            ColourVertex colour[6] = {};
            BlendVertex blend[6] = {};
            for (int k = 0; k < 6; k++) {
                const LitVertex& q = quad[k];
                colour[k] = {q.x, q.y, q.z, q.nx, q.ny, q.nz, k >= 2 ? kDiffuse[k - 2] : 0, k >= 2 ? kSpecular[k - 2] : 0};
                blend[k] = {q.x, q.y, q.z, k >= 2 ? kWeight[k - 2] : 0.0f, q.nx, q.ny, q.nz};
            }
            D3DMATRIX world1 = id, oldW1;
            world1._11 = 0.8f, world1._22 = 1.1f, world1._41 = -0.1f, world1._42 = 0.08f, world1._43 = 0.2f;
            dev->GetTransform(D3DTRANSFORMSTATE_WORLD1, &oldW1);
            dev->SetTransform(D3DTRANSFORMSTATE_WORLD1, &world1);
            D3DDEVICEDESC7 lc = {};
            dev->GetCaps(&lc);
            struct Variant {
                const char* name;
                DWORD fvf;
                void* verts;
                bool usable;
            };
            const Variant variants[3] = {
                {"", D3DFVF_XYZ | D3DFVF_NORMAL, const_cast<LitVertex*>(quad), true},
                {", the vertices' colours as the material's", D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_SPECULAR, colour, true},
                {", blended between two world matrices", D3DFVF_XYZB1 | D3DFVF_NORMAL, blend, lc.wMaxVertexBlendMatrices >= 2},
            };
            static const D3DRENDERSTATETYPE kSources[5] = {D3DRENDERSTATE_COLORVERTEX, D3DRENDERSTATE_DIFFUSEMATERIALSOURCE,
                                                           D3DRENDERSTATE_AMBIENTMATERIALSOURCE, D3DRENDERSTATE_SPECULARMATERIALSOURCE,
                                                           D3DRENDERSTATE_VERTEXBLEND};
            DWORD oldSources[5] = {};
            for (int k = 0; k < 5; k++) dev->GetRenderState(kSources[k], &oldSources[k]);
            static const int kAt[4][2] = {{0, 0}, {-90, -70}, {100, 60}, {-60, 90}};
            DWORD seen[3][2][4] = {};
            for (int v = 0; v < 3; v++) {
                if (!variants[v].usable) continue;
                dev->SetRenderState(D3DRENDERSTATE_COLORVERTEX, v == 1);
                dev->SetRenderState(D3DRENDERSTATE_DIFFUSEMATERIALSOURCE, v == 1 ? D3DMCS_COLOR1 : D3DMCS_MATERIAL);
                dev->SetRenderState(D3DRENDERSTATE_AMBIENTMATERIALSOURCE, v == 1 ? D3DMCS_COLOR1 : D3DMCS_MATERIAL);
                dev->SetRenderState(D3DRENDERSTATE_SPECULARMATERIALSOURCE, v == 1 ? D3DMCS_COLOR2 : D3DMCS_MATERIAL);
                dev->SetRenderState(D3DRENDERSTATE_VERTEXBLEND, v == 2 ? D3DVBLEND_1WEIGHT : D3DVBLEND_DISABLE);
                for (int pass = 0; pass < 2; pass++) {
                    for (DWORD i = 3; i < 10; i++) dev->LightEnable(i, pass == 1);
                    dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
                    dev->BeginScene();
                    dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, variants[v].fvf, variants[v].verts, 6, corners, 6, 0);
                    dev->EndScene();
                    for (int k = 0; k < 4; k++) seen[v][pass][k] = pixel(w / 2 + kAt[k][0], h / 2 + kAt[k][1]) & 0xFFFFFF;
                }
            }
            for (int k = 0; k < 5; k++) dev->SetRenderState(kSources[k], oldSources[k]);
            dev->SetTransform(D3DTRANSFORMSTATE_WORLD1, &oldW1);
            for (DWORD i = 0; i < 10; i++) dev->LightEnable(i, FALSE);
            dev->SetMaterial(&oldMat);
            dev->SetTextureStageState(0, D3DTSS_COLOROP, oldOp);
            for (int k = 0; k < 7; k++) dev->SetRenderState(states[k], old[k]);
            dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &oldW);
            dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &oldV);
            dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &oldP);
            for (int v = 0; v < 3; v++) {
                const DWORD (*sv)[4] = seen[v];
                int worst = 0;
                bool drawn = true;
                for (int k = 0; k < 4; k++) {
                    drawn = drawn && sv[0][k] != 0;
                    for (int sh = 0; sh < 24; sh += 8)
                        worst = std::max(worst, abs(int((sv[0][k] >> sh) & 0xFF) - int((sv[1][k] >> sh) & 0xFF)));
                }
                // (Each variant draws something else than the plain one: it is what it says.)
                const bool own = v == 0 || memcmp(sv[0], seen[0][0], sizeof(seen[0][0])) != 0;
                // (Blended: a little more room. dd2d9 weighs each matrix's normal as Windows'
                // own lighting does, which Direct3D 9 implementations need not do to the bit.)
                const int room = (bpp == 16 ? 9 : 3) + (v == 2 ? 5 : 0);
                CHECK(!variants[v].usable || (drawn && own && worst <= room),
                      "ten lights (seven of them black) light as the same three do alone%s%s: 0x%06lx 0x%06lx 0x%06lx 0x%06lx "
                      "against 0x%06lx 0x%06lx 0x%06lx 0x%06lx (largest difference %d)",
                      variants[v].name, variants[v].usable ? "" : " (not on this GPU)", sv[1][0], sv[1][1], sv[1][2], sv[1][3],
                      sv[0][0], sv[0][1], sv[0][2], sv[0][3], worst);
            }
        }

        {
            // ValidateDevice: one pass for what the device can draw; an operation or an
            // argument that names nothing, or more stages than the device reports, is refused
            // with the stage setup's error and no passes.
            D3DDEVICEDESC7 vc = {};
            dev->GetCaps(&vc);
            DWORD saved[8][7] = {};
            for (DWORD s = 0; s < 8; s++)
                for (DWORD t = 1; t <= 6; t++) dev->GetTextureStageState(s, D3DTEXTURESTAGESTATETYPE(t), &saved[s][t]);
            DWORD p0 = 77, p1 = 77, p2 = 77, p3 = 77, p4 = 77;
            const HRESULT ok = dev->ValidateDevice(&p0);
            dev->SetTextureStageState(0, D3DTSS_COLOROP, 99);
            const HRESULT badOp = dev->ValidateDevice(&p1);
            dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
            dev->SetTextureStageState(0, D3DTSS_COLORARG2, 9);
            const HRESULT badArg = dev->ValidateDevice(&p2);
            dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, 99);
            const HRESULT badAlpha = dev->ValidateDevice(&p3);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            HRESULT tooMany = D3DERR_TOOMANYOPERATIONS;  // (a device with all 8 stages: nothing to try)
            if (vc.wMaxTextureBlendStages < 8) {
                for (DWORD s = 0; s <= vc.wMaxTextureBlendStages; s++) dev->SetTextureStageState(s, D3DTSS_COLOROP, D3DTOP_MODULATE);
                tooMany = dev->ValidateDevice(&p4);
            } else {
                p4 = 0;
            }
            for (DWORD s = 0; s < 8; s++)
                for (DWORD t = 1; t <= 6; t++) dev->SetTextureStageState(s, D3DTEXTURESTAGESTATETYPE(t), saved[s][t]);
            CHECK(ok == D3D_OK && p0 == 1 && badOp == D3DERR_UNSUPPORTEDCOLOROPERATION && p1 == 0 &&
                      badArg == D3DERR_UNSUPPORTEDCOLORARG && p2 == 0 && badAlpha == D3DERR_UNSUPPORTEDALPHAOPERATION && p3 == 0 &&
                      tooMany == D3DERR_TOOMANYOPERATIONS && p4 == 0,
                  "ValidateDevice: 0x%08lx/%lu, an unknown colour operation 0x%08lx/%lu, argument 0x%08lx/%lu, alpha "
                  "operation 0x%08lx/%lu, a stage too many 0x%08lx/%lu (%u stages)",
                  ok, p0, badOp, p1, badArg, p2, badAlpha, p3, tooMany, p4, vc.wMaxTextureBlendStages);
        }

        // W buffering (D3DZB_USEW): a slanted floor drawn twice, first cut into an 8x8 grid
        // (red), then as two triangles (green, less-or-equal depth test), its depth linear in
        // w as games computed it. A Z buffer interpolates that differently for the two cuts
        // (they fight: red shows through); W buffering, the GPU's or dd2d9's emulation, takes
        // the depth from 1/w and the green, laid on top without writing depth, covers it all.
        DDSURFACEDESC2 zd = {};
        zd.dwSize = sizeof(zd);
        zd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        zd.dwWidth = DWORD(w);
        zd.dwHeight = DWORD(h);
        zd.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | DDSCAPS_VIDEOMEMORY;
        zd.ddpfPixelFormat.dwSize = sizeof(zd.ddpfPixelFormat);
        zd.ddpfPixelFormat.dwFlags = DDPF_ZBUFFER;
        zd.ddpfPixelFormat.dwZBufferBitDepth = 16;
        zd.ddpfPixelFormat.dwZBitMask = 0xFFFF;
        IDirectDrawSurface7* zbuf = nullptr;
        hr = dd->CreateSurface(&zd, &zbuf, nullptr);
        if (SUCCEEDED(hr) && zbuf && SUCCEEDED(back->AddAttachedSurface(zbuf))) {
            dev->SetRenderTarget(back, 0);
            D3DDEVICEDESC7 dc = {};
            dev->GetCaps(&dc);
            const bool wcap = (dc.dpcTriCaps.dwRasterCaps & D3DPRASTERCAPS_WBUFFER) != 0;
            dev->SetRenderState(D3DRENDERSTATE_ZENABLE, wcap ? D3DZB_USEW : D3DZB_TRUE);
            dev->SetRenderState(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
            dev->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
            dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
            // The floor: screen rows 200 (far, w 100) to 300 (near, w 2), 1/w linear in y.
            auto vtx = [](float fx, float fy, DWORD c) {
                const float x = 100 + 200 * fx, y = 200 + 100 * fy;
                const float rhw = 1.0f / 100 + fy * (1.0f / 2 - 1.0f / 100);
                return Vertex{x, y, (1.0f / rhw) / 200.0f, rhw, c};
            };
            dev->BeginScene();
            for (int gy = 0; gy < 8; gy++)
                for (int gx = 0; gx < 8; gx++) {
                    const float x0 = gx / 8.0f, x1 = (gx + 1) / 8.0f, y0 = gy / 8.0f, y1 = (gy + 1) / 8.0f;
                    Vertex q[4] = {vtx(x0, y0, 0xFFFF0000), vtx(x1, y0, 0xFFFF0000), vtx(x0, y1, 0xFFFF0000), vtx(x1, y1, 0xFFFF0000)};
                    dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, q, 4, 0);
                }
            // The second pass as the game's light maps: laid on top without writing depth.
            dev->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, FALSE);
            Vertex big[4] = {vtx(0, 0, 0xFF00FF00), vtx(1, 0, 0xFF00FF00), vtx(0, 1, 0xFF00FF00), vtx(1, 1, 0xFF00FF00)};
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, big, 4, 0);
            dev->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
            dev->EndScene();
            int red = 0;
            for (int y = 202; y < 298; y += 2)
                for (int x = 102; x < 298; x += 2)
                    if (pixel(x, y) & 0xFF0000) red++;
            CHECK(true, "coplanar floor cut two ways (%s): %d of 4802 sampled pixels lost to z-fighting",
                  wcap ? "W buffering" : "Z buffering", red);
            if (wcap) {
                // A vertex with a huge rhw (KOF 99 Evolution's low-life warning lines, drawn
                // first in the frame with an rhw of 13131952) is the nearest there can be and
                // nothing more: what is drawn after keeps its order. A near square (green,
                // w 50), then a far one over it (red, w 200): green stays, and the blue one
                // with the huge rhw, drawn first, stays in front of both.
                dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
                auto square = [&](float x0, float y0, float x1, float y1, float z, float rhw, DWORD c) {
                    Vertex q[4] = {{x0, y0, z, rhw, c}, {x1, y0, z, rhw, c}, {x0, y1, z, rhw, c}, {x1, y1, z, rhw, c}};
                    dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, q, 4, 0);
                };
                dev->BeginScene();
                square(400, 200, 420, 220, 0.0f, 13131952.0f, 0xFF0000FF);
                square(300, 150, 500, 250, 0.98f, 0.02f, 0xFF00FF00);
                square(300, 150, 500, 250, 0.995f, 0.005f, 0xFFFF0000);
                dev->EndScene();
                const DWORD nearPx = pixel(350, 180), hugePx = pixel(410, 210);
                CHECK((nearPx & 0x00FF00) && !(nearPx & 0xFF0000) && (hugePx & 0x0000FF) && !(hugePx & 0xFFFF00),
                      "W buffering after a vertex with a huge rhw: the near square 0x%06lx (green), the huge one 0x%06lx (blue)",
                      nearPx & 0xFFFFFF, hugePx & 0xFFFFFF);
                // A depth fill of the Z buffer (DDBLT_DEPTHFILL) starts the depths over as a
                // Clear does: a square at w 0.125 (green) drawn after it, though one at w 2 was
                // drawn before it, stays in front of one at w 0.25 (red) drawn over it. Also
                // with the Z buffer locked after the fill (the fill reaches the GPU another way).
                for (int locked = 0; locked < 2; locked++) {
                    dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
                    dev->BeginScene();
                    square(300, 150, 340, 190, 0.5f, 0.5f, 0xFF808080);
                    dev->EndScene();
                    DDBLTFX zfx = {};
                    zfx.dwSize = sizeof(zfx);
                    zfx.dwFillDepth = 0xFFFF;
                    const HRESULT fr = zbuf->Blt(nullptr, nullptr, nullptr, DDBLT_DEPTHFILL | DDBLT_WAIT, &zfx);
                    if (locked) {
                        DDSURFACEDESC2 zl = {};
                        zl.dwSize = sizeof(zl);
                        if (SUCCEEDED(zbuf->Lock(nullptr, &zl, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) zbuf->Unlock(nullptr);
                    }
                    dev->BeginScene();
                    square(360, 150, 400, 190, 0.5f, 8.0f, 0xFF00FF00);
                    square(360, 150, 400, 190, 0.5f, 4.0f, 0xFFFF0000);
                    dev->EndScene();
                    const DWORD px = pixel(380, 170);
                    CHECK(SUCCEEDED(fr) && (px & 0x00FF00) && !(px & 0xFF0000),
                          "W buffering after a depth fill%s (0x%08lx): the nearer square stays in front, 0x%06lx (green)",
                          locked ? " and a lock of the Z buffer" : "", fr, px & 0xFFFFFF);
                }
                // Each Z buffer keeps its own depths: a square at w 0.125 (green) on the back
                // buffer, a scene on another target with its own Z buffer, then a square at
                // w 0.25 (red) over the first: behind it.
                {
                    DDSURFACEDESC2 td = {};
                    td.dwSize = sizeof(td);
                    td.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
                    td.dwWidth = td.dwHeight = 64;
                    td.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
                    DDSURFACEDESC2 zd2 = zd;
                    zd2.dwWidth = zd2.dwHeight = 64;
                    IDirectDrawSurface7 *rt2 = nullptr, *z2 = nullptr;
                    dd->CreateSurface(&td, &rt2, nullptr);
                    dd->CreateSurface(&zd2, &z2, nullptr);
                    DWORD px = 0xBAD;
                    HRESULT sr = E_FAIL;
                    if (rt2 && z2 && SUCCEEDED(rt2->AddAttachedSurface(z2))) {
                        dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
                        dev->BeginScene();
                        square(300, 150, 340, 190, 0.5f, 8.0f, 0xFF00FF00);
                        dev->EndScene();
                        sr = dev->SetRenderTarget(rt2, 0);
                        if (SUCCEEDED(sr)) {
                            D3DVIEWPORT7 small = {0, 0, 64, 64, 0.0f, 1.0f};
                            dev->SetViewport(&small);
                            dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
                            dev->BeginScene();
                            square(0, 0, 64, 64, 0.5f, 0.5f, 0xFF0000FF);
                            dev->EndScene();
                            dev->SetRenderTarget(back, 0);
                            dev->SetViewport(&vp);
                            dev->BeginScene();
                            square(300, 150, 340, 190, 0.5f, 4.0f, 0xFFFF0000);
                            dev->EndScene();
                            px = pixel(320, 170);
                        }
                        rt2->DeleteAttachedSurface(0, z2);
                    }
                    if (z2) z2->Release();
                    if (rt2) rt2->Release();
                    CHECK(SUCCEEDED(sr) && (px & 0x00FF00) && !(px & 0xFF0000),
                          "W buffering, a scene on another target and Z buffer in between (0x%08lx): the nearer square stays in "
                          "front, 0x%06lx (green)", sr, px & 0xFFFFFF);
                }
                // Unreal Tournament's weapon, drawn after a depth clear, part of it nearer than
                // w 1, and its HUD after it at w 1 (depth test, no depth written). Parts of the
                // weapon at w 1.19 (yellow) and 1.67 (red), one nearer than w 1 (green, w 0.83),
                // then one over the red at w 1 (blue): blue in front of red, and the HUD (white)
                // over the yellow and the green. The emulation's scale shrank for the green, and
                // the yellow and red, drawn before it, came out in front of the blue and the HUD.
                dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
                dev->BeginScene();
                square(100, 100, 140, 140, 0.16f, 0.84f, 0xFFFFFF00);
                square(200, 100, 240, 140, 0.4f, 0.6f, 0xFFFF0000);
                square(300, 100, 340, 140, 0.0f, 1.2f, 0xFF00FF00);
                square(200, 100, 240, 140, 0.0f, 1.0f, 0xFF0000FF);
                dev->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, FALSE);
                square(90, 90, 140, 150, 0.0f, 1.0f, 0xFFFFFFFF);
                square(300, 90, 350, 150, 0.0f, 1.0f, 0xFFFFFFFF);
                dev->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
                dev->EndScene();
                const DWORD hudFar = pixel(120, 120), nearer = pixel(220, 120), hudNear = pixel(320, 120);
                CHECK((nearer & 0xFFFFFF) == 0x0000FF && (hudFar & 0xFFFFFF) == 0xFFFFFF && (hudNear & 0xFFFFFF) == 0xFFFFFF,
                      "W buffering, a weapon nearer than w 1 and a HUD at w 1 after it: a nearer part 0x%06lx (blue), "
                      "the HUD over a part drawn first 0x%06lx and over the nearest 0x%06lx (white)",
                      nearer & 0xFFFFFF, hudFar & 0xFFFFFF, hudNear & 0xFFFFFF);
                // The same with a perspective projection set (near plane 1, far 1000), the
                // weapon's nearest part (green, w 0.83) drawn first: the projection's near
                // plane is the W buffer's near end, so the HUD at w 1 is in front of it, and
                // the far part (red, w 1.67) behind the nearer one drawn after it (blue, w 1).
                // From the vertices alone the scale would hold the green, and the HUD would
                // be behind it.
                {
                    D3DMATRIX keepP, nearOne = {};
                    dev->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &keepP);
                    nearOne._11 = nearOne._22 = 1.0f;
                    nearOne._33 = 1000.0f / 999.0f;
                    nearOne._34 = 1.0f;
                    nearOne._43 = -1000.0f / 999.0f;
                    dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &nearOne);
                    dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
                    dev->BeginScene();
                    square(300, 100, 340, 140, 0.0f, 1.2f, 0xFF00FF00);
                    square(200, 100, 240, 140, 0.4f, 0.6f, 0xFFFF0000);
                    square(200, 100, 240, 140, 0.0f, 1.0f, 0xFF0000FF);
                    dev->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, FALSE);
                    square(300, 90, 350, 150, 0.0f, 1.0f, 0xFFFFFFFF);
                    dev->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
                    dev->EndScene();
                    dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &keepP);
                    const DWORD nearer2 = pixel(220, 120), hudNear2 = pixel(320, 120);
                    CHECK((nearer2 & 0xFFFFFF) == 0x0000FF && (hudNear2 & 0xFFFFFF) == 0xFFFFFF,
                          "W buffering with a projection (near plane 1), the weapon's nearest part first: a nearer "
                          "part 0x%06lx (blue), the HUD over the nearest 0x%06lx (white)",
                          nearer2 & 0xFFFFFF, hudNear2 & 0xFFFFFF);
                }
                // Transformed and untransformed vertices in one scene (a game's own
                // transformed models over a world Direct3D transforms): both are ordered by
                // w, the range from the projection matrix (near plane 10, far 1000). A wall
                // from untransformed vertices at w 100 (blue), then a transformed square
                // nearer than it (green, w 50) and one farther (red, w 200).
                D3DMATRIX id = {}, oldW, oldV, oldP, persp = {};
                id._11 = id._22 = id._33 = id._44 = 1.0f;
                dev->GetTransform(D3DTRANSFORMSTATE_WORLD, &oldW);
                dev->GetTransform(D3DTRANSFORMSTATE_VIEW, &oldV);
                dev->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &oldP);
                persp._11 = persp._22 = 1.0f;
                persp._33 = 1000.0f / 990.0f;
                persp._34 = 1.0f;
                persp._43 = -10.0f * 1000.0f / 990.0f;
                dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &id);
                dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &id);
                dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &persp);
                dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
                struct WallVertex {
                    float x, y, z;
                    DWORD c;
                };
                const WallVertex wall[4] = {{-50, 50, 100, 0xFF0000FF}, {50, 50, 100, 0xFF0000FF},
                                            {-50, -50, 100, 0xFF0000FF}, {50, -50, 100, 0xFF0000FF}};
                const float cx = w / 2.0f, cy = h / 2.0f;
                dev->BeginScene();
                dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_DIFFUSE, const_cast<WallVertex*>(wall), 4, 0);
                square(cx - 60, cy - 20, cx - 20, cy + 20, 0.5f, 1.0f / 50, 0xFF00FF00);
                square(cx + 20, cy - 20, cx + 60, cy + 20, 0.5f, 1.0f / 200, 0xFFFF0000);
                square(cx - 10, cy + 40, cx + 10, cy + 60, 0.0f, 13131952.0f, 0xFFFFFFFF);
                dev->EndScene();
                const DWORD wallPx = pixel(int(cx), int(cy)), frontPx = pixel(int(cx) - 40, int(cy)),
                            behindPx = pixel(int(cx) + 40, int(cy)), hugePx2 = pixel(int(cx), int(cy) + 50);
                CHECK((wallPx & 0xFFFFFF) == (behindPx & 0xFFFFFF) && (wallPx & 0x0000FF) && !(wallPx & 0xFFFF00) &&
                          (frontPx & 0x00FF00) && !(frontPx & 0xFF00FF) && (hugePx2 & 0x00FF00) && (hugePx2 & 0xFF0000) && (hugePx2 & 0x0000FF),
                      "W buffering, transformed vertices over untransformed ones: the wall 0x%06lx (blue), a square nearer "
                      "0x%06lx (green), one farther 0x%06lx (blue), one with a huge rhw 0x%06lx (white)",
                      wallPx & 0xFFFFFF, frontPx & 0xFFFFFF, behindPx & 0xFFFFFF, hugePx2 & 0xFFFFFF);
                dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &oldW);
                dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &oldV);
                dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &oldP);
            }
            // NFS III's light maps: everything alpha blended with depth writes on, the road a
            // grid (red), then two lights added on top (green, blue), each cut differently and
            // writing depth too. Their depths differ from the road's only by rounding (affine
            // in 1/w, as a Z buffer interpolates), which a 16-bit buffer hid and a deeper one
            // shows as a fine hatch, unless overlays get slack (overlaybias=on): all white then.
            dev->SetRenderState(D3DRENDERSTATE_ZENABLE, D3DZB_TRUE);
            dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
            auto vtx2 = [](float fx, float fy, DWORD c) {
                const float x = 100 + 200 * fx, y = 200 + 100 * fy;
                const float rhw = 1.0f / 100 + fy * (1.0f / 2 - 1.0f / 100);
                return Vertex{x, y, 1.0f - rhw, rhw, c};
            };
            auto grid = [&](int n, DWORD c) {
                for (int gy = 0; gy < n; gy++)
                    for (int gx = 0; gx < n; gx++) {
                        const float x0 = float(gx) / n, x1 = float(gx + 1) / n, y0 = float(gy) / n, y1 = float(gy + 1) / n;
                        Vertex q[4] = {vtx2(x0, y0, c), vtx2(x1, y0, c), vtx2(x0, y1, c), vtx2(x1, y1, c)};
                        dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, q, 4, 0);
                    }
            };
            dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
            dev->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
            dev->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
            dev->BeginScene();
            grid(8, 0xFFFF0000);
            dev->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ONE);
            grid(1, 0xFF00FF00);
            grid(3, 0xFF0000FF);
            dev->EndScene();
            dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
            dev->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ZERO);
            dev->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_ONE);
            int red2 = 0;
            for (int y = 202; y < 298; y += 2)
                for (int x = 102; x < 298; x += 2)
                    if ((pixel(x, y) & 0xFFFF) != 0xFFFF) red2++;
            CHECK(true, "two lights added on a floor cut differently (Z buffering): %d of 4802 sampled pixels lost to z-fighting", red2);
            // The Z buffer read and written through DirectDraw in small locks (a lens flare's
            // occlusion test; dd2d9 reads back only the rectangle then) and in a whole one,
            // and drawing against what was written. Where DirectDraw can't reach the GPU's Z
            // buffer (zaccess=off; antialiasing on a GPU without RESZ, where the first lock
            // turns it off and the depth drawn before is lost) the CPU copy is what DirectDraw
            // itself wrote: noted only.
            {
                dev->SetRenderState(D3DRENDERSTATE_ZENABLE, D3DZB_TRUE);
                dev->SetRenderState(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
                dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
                dev->BeginScene();
                Vertex nearQ[4] = {{300, 100, 0.25f, 1, 0xFFFFFFFF}, {340, 100, 0.25f, 1, 0xFFFFFFFF},
                                   {300, 140, 0.25f, 1, 0xFFFFFFFF}, {340, 140, 0.25f, 1, 0xFFFFFFFF}};
                dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, nearQ, 4, 0);
                dev->EndScene();
                auto zat = [&](RECT* r, int x, int y, DWORD flags) -> int {
                    DDSURFACEDESC2 l = {};
                    l.dwSize = sizeof(l);
                    if (FAILED(zbuf->Lock(r, &l, DDLOCK_WAIT | flags, nullptr))) return -1;
                    const int ox = r ? r->left : 0, oy = r ? r->top : 0;
                    const int v = reinterpret_cast<const WORD*>(static_cast<const BYTE*>(l.lpSurface) + (y - oy) * l.lPitch)[x - ox];
                    zbuf->Unlock(r);
                    return v;
                };
                RECT inQuad = {316, 116, 324, 124}, corner = {500, 300, 508, 308};
                const int zq = zat(&inQuad, 320, 120, DDLOCK_READONLY), zc = zat(&corner, 504, 304, DDLOCK_READONLY);
                // (By the settings, not by what the lock reads: the CPU copy holds what the
                // depth fills above wrote.)
                char za[16] = "";
                GetPrivateProfileStringA("dd2d9", "zaccess", "on", za, sizeof(za), ".\\dd2d9.ini");
                const bool antialiased = GetPrivateProfileIntA("dd2d9", "antialiasing", 0, ".\\dd2d9.ini") >= 2;
                const bool readable = GpuReadsDepth16() && (!antialiased || GpuResolvesDepth()) &&
                                      !(!_stricmp(za, "off") || !strcmp(za, "0") || !_stricmp(za, "false") || !_stricmp(za, "no"));
                DDSURFACEDESC2 l = {};
                l.dwSize = sizeof(l);
                if (SUCCEEDED(zbuf->Lock(&corner, &l, DDLOCK_WAIT, nullptr))) {
                    for (int y = 0; y < 8; y++) memset(static_cast<BYTE*>(l.lpSurface) + y * l.lPitch, 0, 16);
                    zbuf->Unlock(&corner);
                }
                dev->BeginScene();
                Vertex farQ[4] = {{480, 280, 0.5f, 1, 0xFFFF0000}, {540, 280, 0.5f, 1, 0xFFFF0000},
                                  {480, 340, 0.5f, 1, 0xFFFF0000}, {540, 340, 0.5f, 1, 0xFFFF0000}};
                dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, farQ, 4, 0);
                dev->EndScene();
                const DWORD blocked = pixel(504, 304), passed = pixel(520, 320);
                const int wq = zat(nullptr, 320, 120, DDLOCK_READONLY), wf = zat(nullptr, 520, 320, DDLOCK_READONLY),
                          wz = zat(nullptr, 504, 304, DDLOCK_READONLY);
                const bool ok = std::abs(zq - 16384) <= 2 && zc == 0xFFFF && blocked == 0 && passed == 0xFF0000 &&
                                std::abs(wq - 16384) <= 2 && std::abs(wf - 32768) <= 2 && wz == 0;
                CHECK(ok || !readable,
                      "Z buffer through DirectDraw%s: 8x8 locks read %d and %d, written 0 blocks 0x%06lx (beside 0x%06lx), whole "
                      "lock reads %d, %d, %d",
                      readable ? "" : " (not readable here: no depth texture or pixel shaders, antialiasing without RESZ, or zaccess=off)", zq, zc, blocked, passed, wq,
                      wf, wz);
            }
            // Transformed vertices past depth 0 to 1 with the depth test on, as NFS Porsche
            // Unleashed's sky (z up to 11, the dome from -100 to 700): the whole shape drawn,
            // its depth clamped pixel by pixel. DXVK has Direct3D 9 clip them whatever
            // D3DRS_CLIPPING says (wedges of sky missing on RADV), so dd2d9 cuts them at depth
            // 0 and 1 itself: the pieces must give the picture the shape gives drawn within the
            // range (colours across the cuts as the GPU interpolates them, with the rhw), and the
            // depth the clamp gives. (dfshim.dll's "clip" leaves out any draw that reaches
            // Direct3D 9 with a depth outside the range.) A triangle list, an indexed strip and
            // an indexed fan, each drawn once within the range and once past both ends.
            {
                dev->SetRenderState(D3DRENDERSTATE_ZENABLE, D3DZB_TRUE);
                dev->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
                dev->SetRenderState(D3DRENDERSTATE_ZFUNC, D3DCMP_ALWAYS);
                // (x, y, rhw, colour; z given per drawing.)
                struct Corner { float x, y, rhw; DWORD c; };
                const Corner shape[5] = {{20, 300, 1.0f, 0xFFFF0000}, {300, 290, 0.25f, 0xFF00FF00}, {40, 470, 0.5f, 0xFF0000FF},
                                         {280, 460, 2.0f, 0xFFFFFFFF}, {160, 380, 1.0f, 0xFF808080}};
                const float inside[5] = {0.2f, 0.8f, 0.4f, 0.6f, 0.5f}, past[5] = {-1.0f, 2.2f, 0.4f, 1.6f, 0.5f};
                const WORD strip[4] = {0, 1, 2, 3}, fan[5] = {4, 0, 1, 3, 2};
                auto draw = [&](int how, const float* z, float dx) {
                    Vertex v[5];
                    for (int i = 0; i < 5; i++) v[i] = {shape[i].x + dx, shape[i].y, z[i], shape[i].rhw, shape[i].c};
                    dev->BeginScene();
                    if (how == 0) dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, v, 3, 0);
                    else if (how == 1) dev->DrawIndexedPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, v, 5, const_cast<WORD*>(strip), 4, 0);
                    else dev->DrawIndexedPrimitive(D3DPT_TRIANGLEFAN, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, v, 5, const_cast<WORD*>(fan), 5, 0);
                    dev->EndScene();
                };
                // The back buffer's pixels in [x0, x0 + 300) x [280, 480), as 888.
                std::vector<DWORD> left(300 * 200), right(300 * 200);
                auto grab = [&](int x0, std::vector<DWORD>& to) {
                    DDSURFACEDESC2 l = {};
                    l.dwSize = sizeof(l);
                    if (FAILED(back->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) return;
                    for (int y = 0; y < 200; y++)
                        for (int x = 0; x < 300; x++) {
                            const BYTE* row = static_cast<BYTE*>(l.lpSurface) + (280 + y) * l.lPitch;
                            DWORD c;
                            if (l.ddpfPixelFormat.dwRGBBitCount == 16) {
                                const DWORD p = reinterpret_cast<const WORD*>(row)[x0 + x];
                                c = ((p >> 11) << 19) | (((p >> 5) & 63) << 10) | ((p & 31) << 3);
                            } else {
                                c = reinterpret_cast<const DWORD*>(row)[x0 + x] & 0xFFFFFF;
                            }
                            to[size_t(y) * 300 + x] = c;
                        }
                    back->Unlock(nullptr);
                };
                // (16 bits: dithering may differ a step between the two.)
                const int tolerance = bpp == 16 ? 9 : 2;
                static const char* const kHow[3] = {"triangle", "indexed strip", "indexed fan"};
                for (int how = 0; how < 3; how++) {
                    dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
                    draw(how, inside, 0.0f);
                    draw(how, past, 320.0f);
                    grab(0, left);
                    grab(320, right);
                    // (A pixel whose centre lies on the shape's outline may go either way: the
                    // pieces' corners on it are rounded. Inside, every pixel must agree.)
                    int differ = 0, onEdge = 0, covered = 0, worst = 0;
                    for (int y = 0; y < 200; y++)
                        for (int x = 0; x < 300; x++) {
                            const size_t i = size_t(y) * 300 + x;
                            covered += left[i] != 0 || right[i] != 0;
                            int d = 0;
                            for (int sh = 0; sh < 24; sh += 8) d = std::max(d, std::abs(int((left[i] >> sh) & 0xFF) - int((right[i] >> sh) & 0xFF)));
                            if (d <= tolerance) continue;
                            bool edge = false;
                            for (int ny = std::max(0, y - 1); ny <= std::min(199, y + 1); ny++)
                                for (int nx = std::max(0, x - 1); nx <= std::min(299, x + 1); nx++) edge |= left[size_t(ny) * 300 + nx] == 0;
                            if (edge) onEdge++;
                            else differ++, worst = std::max(worst, d);
                        }
                    CHECK(covered > 1000 && differ == 0 && onEdge * 100 <= covered,
                          "%s past depth 0 and 1 (depth test on): as drawn within the range but for %d of %d pixels inside (by %d at most) "
                          "and %d on its outline",
                          kHow[how], differ, covered, worst, onEdge);
                }
                // The depth written: the clamp of what the corners' depths give the pixel, read
                // through DirectDraw (where it can be: as the check before).
                char za[16] = "";
                GetPrivateProfileStringA("dd2d9", "zaccess", "on", za, sizeof(za), ".\\dd2d9.ini");
                const bool antialiased = GetPrivateProfileIntA("dd2d9", "antialiasing", 0, ".\\dd2d9.ini") >= 2;
                const bool readable = GpuReadsDepth16() && (!antialiased || GpuResolvesDepth()) &&
                                      !(!_stricmp(za, "off") || !strcmp(za, "0") || !_stricmp(za, "false") || !_stricmp(za, "no"));
                dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 0.5f, 0);
                draw(0, past, 0.0f);
                // The plane through the triangle's corners: z = a x + b y + c.
                const double x0 = shape[0].x, y0 = shape[0].y, x1 = shape[1].x, y1 = shape[1].y, x2 = shape[2].x, y2 = shape[2].y;
                const double det = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
                const double pa = ((past[1] - past[0]) * (y2 - y0) - (past[2] - past[0]) * (y1 - y0)) / det;
                const double pb = ((x1 - x0) * (past[2] - past[0]) - (x2 - x0) * (past[1] - past[0])) / det;
                const double pc = past[0] - pa * x0 - pb * y0;
                // (Half a pixel either way: where a centre falls on that slope.)
                const double slack = (std::fabs(pa) + std::fabs(pb)) * 0.5 * 65535.0 + 3.0;
                const int at[4][2] = {{30, 305}, {120, 330}, {200, 300}, {60, 420}};
                int bad = 0;
                char seen[200] = "";
                DDSURFACEDESC2 l = {};
                l.dwSize = sizeof(l);
                if (SUCCEEDED(zbuf->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                    for (const auto& q : at) {
                        const double want = std::clamp(pa * q[0] + pb * q[1] + pc, 0.0, 1.0) * 65535.0;
                        const int got = reinterpret_cast<const WORD*>(static_cast<const BYTE*>(l.lpSurface) + q[1] * l.lPitch)[q[0]];
                        bad += std::fabs(got - want) > slack;
                        snprintf(seen + strlen(seen), sizeof(seen) - strlen(seen), "%s%d (%.0f)", seen[0] ? ", " : "", got, want);
                    }
                    zbuf->Unlock(nullptr);
                } else {
                    bad = 4;
                }
                CHECK(bad == 0 || !readable, "triangle past depth 0 and 1: its depth clamped pixel by pixel%s: %s",
                      readable ? "" : " (not readable here)", seen);
                dev->SetRenderState(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
            }
            // A 2D label drawn with the depth test passing always but writing depth, then a
            // translucent panel behind it (NFS Porsche Unleashed's menu): the label's depth keeps
            // the panel off it. antialias2d=off draws such 2D without antialiasing, so it must
            // still write the depth (the labels came out dim under the panel).
            {
                dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
                dev->SetRenderState(D3DRENDERSTATE_ZENABLE, TRUE);
                dev->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
                dev->SetRenderState(D3DRENDERSTATE_ZFUNC, D3DCMP_ALWAYS);
                dev->BeginScene();
                Vertex label[4] = {{540, 100, 0.1f, 1, 0xFFFFFFFF}, {580, 100, 0.1f, 1, 0xFFFFFFFF},
                                   {540, 140, 0.1f, 1, 0xFFFFFFFF}, {580, 140, 0.1f, 1, 0xFFFFFFFF}};
                dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, label, 4, 0);
                dev->SetRenderState(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
                dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
                dev->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
                dev->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
                // (Farther in w too: wbuffer=force takes transformed vertices' depth from it.)
                Vertex panel[4] = {{520, 90, 0.5f, 0.5f, 0x80FF0000}, {600, 90, 0.5f, 0.5f, 0x80FF0000},
                                   {520, 150, 0.5f, 0.5f, 0x80FF0000}, {600, 150, 0.5f, 0.5f, 0x80FF0000}};
                dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, panel, 4, 0);
                dev->EndScene();
                dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
                dev->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_ONE);
                dev->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ZERO);
                const DWORD onLabel = pixel(560, 120), beside = pixel(530, 120);
                CHECK(onLabel == 0xFFFFFF && (beside >> 16) >= 0x70 && (beside & 0xFFFF) == 0,
                      "2D label writing depth, translucent panel behind: label 0x%06lx (white), panel 0x%06lx", onLabel, beside);
            }
            dev->SetRenderState(D3DRENDERSTATE_ZENABLE, D3DZB_FALSE);
            back->DeleteAttachedSurface(0, zbuf);
            dev->SetRenderTarget(back, 0);
        }
        if (zbuf) zbuf->Release();

        // The clip status a draw leaves (GetClipStatus once first: dd2d9 tracks it from then
        // on): a triangle with one corner past the left edge, the others inside.
        {
            D3DMATRIX id = {};
            id._11 = id._22 = id._33 = id._44 = 1.0f;
            dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &id);
            dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &id);
            dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &id);
            dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
            dev->SetRenderState(D3DRENDERSTATE_EXTENTS, TRUE);
            D3DCLIPSTATUS cs = {};
            dev->GetClipStatus(&cs);
            cs.dwFlags = D3DCLIPSTATUS_STATUS | D3DCLIPSTATUS_EXTENTS2;
            cs.dwStatus = D3DSTATUS_DEFAULT;  // (intersection bits all set, union none)
            cs.minx = cs.miny = 1e9f;
            cs.maxx = cs.maxy = -1e9f;
            dev->SetClipStatus(&cs);
            struct UV { float x, y, z; DWORD c; };
            UV tri[3] = {{-2.0f, 0.0f, 0.5f, 0xFFFFFFFF}, {0.5f, 0.5f, 0.5f, 0xFFFFFFFF}, {0.5f, -0.5f, 0.5f, 0xFFFFFFFF}};
            dev->BeginScene();
            dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZ | D3DFVF_DIFFUSE, tri, 3, 0);
            dev->EndScene();
            dev->SetRenderState(D3DRENDERSTATE_EXTENTS, FALSE);
            D3DCLIPSTATUS got = {};
            dev->GetClipStatus(&got);
            const float hw = w * 0.5f, hh = h * 0.5f;  // (0.5, ±0.5) on the screen
            const bool ext = std::fabs(got.minx - (hw + 0.5f * hw)) < 1 && std::fabs(got.maxx - got.minx) < 1 &&
                             std::fabs(got.miny - (hh - 0.5f * hh)) < 1 && std::fabs(got.maxy - (hh + 0.5f * hh)) < 1;
            CHECK((got.dwStatus & 0xFFF) == D3DCLIP_LEFT && !((got.dwStatus >> 12) & 0xFFF) && ext,
                  "clip status of a draw: 0x%08lx (union LEFT, no intersection), extents %.1f..%.1f x %.1f..%.1f",
                  got.dwStatus, got.minx, got.maxx, got.miny, got.maxy);
            // Vertex blending and a user clip plane: one weight of 0, so the second world matrix
            // (10 to the left) places every vertex, all past the left edge and behind the plane
            // x >= 0 (in world space): union and intersection both LEFT | GEN0.
            D3DMATRIX left = id;
            left._41 = -10.0f;
            dev->SetTransform(D3DTRANSFORMSTATE_WORLD1, &left);
            dev->SetRenderState(D3DRENDERSTATE_VERTEXBLEND, D3DVBLEND_1WEIGHT);
            D3DVALUE plane[4] = {1.0f, 0.0f, 0.0f, 0.0f};
            dev->SetClipPlane(0, plane);
            dev->SetRenderState(D3DRENDERSTATE_CLIPPLANEENABLE, 1);
            cs.dwStatus = D3DSTATUS_DEFAULT;
            dev->SetClipStatus(&cs);
            struct BV { float x, y, z, b; DWORD c; };
            BV btri[3] = {{0.1f, 0.0f, 0.5f, 0.0f, 0xFFFFFFFF}, {0.5f, 0.5f, 0.5f, 0.0f, 0xFFFFFFFF},
                          {0.5f, -0.5f, 0.5f, 0.0f, 0xFFFFFFFF}};
            dev->BeginScene();
            dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZB1 | D3DFVF_DIFFUSE, btri, 3, 0);
            dev->EndScene();
            dev->SetRenderState(D3DRENDERSTATE_CLIPPLANEENABLE, 0);
            dev->SetRenderState(D3DRENDERSTATE_VERTEXBLEND, D3DVBLEND_DISABLE);
            got = {};
            dev->GetClipStatus(&got);
            const DWORD both = D3DCLIP_LEFT | D3DCLIP_GEN0;
            CHECK((got.dwStatus & 0xFFF) == both && ((got.dwStatus >> 12) & 0xFFF) == both,
                  "clip status with vertex blending and a clip plane: 0x%08lx (LEFT | GEN0 in both)", got.dwStatus);
        }

        // The 8-bit palettized texture format: listed, with D3DPTEXTURECAPS_ALPHAPALETTE, unless
        // palettizedtextures=off (N.I.C.E. 2 then loads its 16-bit textures).
        {
            char v[16] = "";
            GetPrivateProfileStringA("dd2d9", "palettizedtextures", "on", v, sizeof(v), ".\\dd2d9.ini");
            const bool want = !(!_stricmp(v, "off") || !strcmp(v, "0") || !_stricmp(v, "false") || !_stricmp(v, "no"));
            int pal8 = 0;
            struct Cb {
                static HRESULT WINAPI Fn(DDPIXELFORMAT* f, void* c) {
                    if ((f->dwFlags & DDPF_PALETTEINDEXED8) && f->dwRGBBitCount == 8) ++*static_cast<int*>(c);
                    return D3DENUMRET_OK;
                }
            };
            dev->EnumTextureFormats(Cb::Fn, &pal8);
            D3DDEVICEDESC7 dc = {};
            dev->GetCaps(&dc);
            const bool alphaPal = (dc.dpcTriCaps.dwTextureCaps & D3DPTEXTURECAPS_ALPHAPALETTE) != 0;
            CHECK(want ? pal8 == 1 : pal8 == 0 && !alphaPal,
                  "palettized textures %s: 8-bit palettized formats listed %d (want %d), ALPHAPALETTE %d", want ? "on" : "off",
                  pal8, want ? 1 : 0, alphaPal);
        }

        // Bump maps (environment-mapped bump mapping): listed with the bump-mapping operations,
        // made as textures, their format kept.
        {
            D3DDEVICEDESC7 dc = {};
            dev->GetCaps(&dc);
            struct Found { bool u8v8 = false; } found;
            struct Cb {
                static HRESULT WINAPI Fn(DDPIXELFORMAT* f, void* c) {
                    if ((f->dwFlags & DDPF_BUMPDUDV) && f->dwBumpBitCount == 16 && f->dwBumpDuBitMask == 0xFF &&
                        f->dwBumpDvBitMask == 0xFF00)
                        static_cast<Found*>(c)->u8v8 = true;
                    return D3DENUMRET_OK;
                }
            };
            dev->EnumTextureFormats(Cb::Fn, &found);
            const bool ops = (dc.dwTextureOpCaps & D3DTEXOPCAPS_BUMPENVMAP) != 0;
            bool made = false;
            if (found.u8v8) {
                DDSURFACEDESC2 b = {};
                b.dwSize = sizeof(b);
                b.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
                b.dwWidth = b.dwHeight = 16;
                b.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
                b.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
                b.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
                b.ddpfPixelFormat.dwFlags = DDPF_BUMPDUDV;
                b.ddpfPixelFormat.dwBumpBitCount = 16;
                b.ddpfPixelFormat.dwBumpDuBitMask = 0xFF;
                b.ddpfPixelFormat.dwBumpDvBitMask = 0xFF00;
                IDirectDrawSurface7* bm = nullptr;
                if (SUCCEEDED(dd->CreateSurface(&b, &bm, nullptr))) {
                    DDPIXELFORMAT pf = {};
                    pf.dwSize = sizeof(pf);
                    bm->GetPixelFormat(&pf);
                    made = (pf.dwFlags & DDPF_BUMPDUDV) && pf.dwBumpBitCount == 16 && pf.dwBumpDvBitMask == 0xFF00;
                    dev->SetTexture(1, bm);  // (uploaded at the next draw: nothing drawn here)
                    dev->SetTexture(1, nullptr);
                    bm->Release();
                }
            }
            CHECK(found.u8v8 == ops && (!found.u8v8 || made), "bump maps: listed %d (bump-mapping caps %d), made %d", found.u8v8,
                  ops, made);
        }

        // Luminance and alpha-only textures (where the device lists them) and 1-, 2- and 4-bit
        // palettized ones: made, filled through Lock and drawn. A texture Load between two
        // palettized textures copies the pixels and the palette, also onto a texture drawn before.
        {
            struct Listed { bool l8 = false, a8l8 = false, a8 = false; } listed;
            struct Cb {
                static HRESULT WINAPI Fn(DDPIXELFORMAT* f, void* c) {
                    auto* l = static_cast<Listed*>(c);
                    if (f->dwFlags == DDPF_LUMINANCE && f->dwLuminanceBitCount == 8) l->l8 = true;
                    if (f->dwFlags == (DDPF_LUMINANCE | DDPF_ALPHAPIXELS) && f->dwLuminanceBitCount == 16) l->a8l8 = true;
                    if (f->dwFlags == DDPF_ALPHA && f->dwAlphaBitDepth == 8) l->a8 = true;
                    return D3DENUMRET_OK;
                }
            };
            dev->EnumTextureFormats(Cb::Fn, &listed);
            auto makeTex = [&](const DDPIXELFORMAT& pf, DWORD caps, DWORD caps2) {
                DDSURFACEDESC2 t = {};
                t.dwSize = sizeof(t);
                t.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
                t.dwWidth = t.dwHeight = 8;
                t.ddsCaps.dwCaps = DDSCAPS_TEXTURE | caps;
                t.ddsCaps.dwCaps2 = caps2;
                t.ddpfPixelFormat = pf;
                t.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
                IDirectDrawSurface7* tex = nullptr;
                dd->CreateSurface(&t, &tex, nullptr);
                return tex;
            };
            auto fill = [](IDirectDrawSurface7* tex, int rowBytes, BYTE even, BYTE odd) {
                DDSURFACEDESC2 l = {};
                l.dwSize = sizeof(l);
                if (!tex || FAILED(tex->Lock(nullptr, &l, DDLOCK_WAIT, nullptr))) return false;
                for (int y = 0; y < 8; y++)
                    for (int x = 0; x < rowBytes; x++) (static_cast<BYTE*>(l.lpSurface) + y * l.lPitch)[x] = (x & 1) ? odd : even;
                tex->Unlock(nullptr);
                return true;
            };
            DWORD oldStates[8] = {};
            const D3DRENDERSTATETYPE rsN[3] = {D3DRENDERSTATE_ALPHABLENDENABLE, D3DRENDERSTATE_SRCBLEND, D3DRENDERSTATE_DESTBLEND};
            const D3DTEXTURESTAGESTATETYPE tsN[5] = {D3DTSS_COLOROP, D3DTSS_ALPHAOP, D3DTSS_COLORARG1, D3DTSS_COLORARG2,
                                                     D3DTSS_ALPHAARG1};
            for (int k = 0; k < 3; k++) dev->GetRenderState(rsN[k], &oldStates[k]);
            for (int k = 0; k < 5; k++) dev->GetTextureStageState(0, tsN[k], &oldStates[3 + k]);
            dev->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
            dev->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
            dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
            dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
            dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            // The texture over black: its colour (or, colourOp SELECTARG2, white) through its alpha.
            auto shown = [&](IDirectDrawSurface7* tex, bool blend, DWORD colourOp) {
                struct V { float x, y, z, rhw; DWORD c; float u, v; };
                const V q[4] = {{200, 200, 0.5f, 1, 0xFFFFFFFF, 0, 0}, {232, 200, 0.5f, 1, 0xFFFFFFFF, 1, 0},
                                {200, 232, 0.5f, 1, 0xFFFFFFFF, 0, 1}, {232, 232, 0.5f, 1, 0xFFFFFFFF, 1, 1}};
                dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, blend);
                dev->SetTextureStageState(0, D3DTSS_COLOROP, colourOp);
                dev->SetTexture(0, tex);
                dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
                dev->BeginScene();
                dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, const_cast<V*>(q), 4, 0);
                dev->EndScene();
                dev->SetTexture(0, nullptr);
                return pixel(216, 216);
            };
            auto about = [](DWORD c, DWORD want) {
                for (int sh = 0; sh < 24; sh += 8)
                    if (abs(int((c >> sh) & 0xFF) - int((want >> sh) & 0xFF)) > 10) return false;
                return true;
            };
            if (listed.l8) {
                DDPIXELFORMAT pf = {};
                pf.dwFlags = DDPF_LUMINANCE;
                pf.dwLuminanceBitCount = 8;
                pf.dwLuminanceBitMask = 0xFF;
                IDirectDrawSurface7* tex = makeTex(pf, 0, DDSCAPS2_TEXTUREMANAGE);
                const DWORD c = fill(tex, 8, 0x80, 0x80) ? shown(tex, false, D3DTOP_SELECTARG1) : 0xBAD;
                CHECK(about(c, 0x808080), "an 8-bit luminance texture of 0x80 shows 0x%06lx (grey 0x80)", c);
                // Colour keyed on a luminance: those texels are left out, the others drawn.
                DDCOLORKEY ck = {0x80, 0x80};
                DWORD keyedPx = 0xBAD, otherPx = 0xBAD;
                if (tex && SUCCEEDED(tex->SetColorKey(DDCKEY_SRCBLT, &ck))) {
                    dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, TRUE);
                    keyedPx = shown(tex, false, D3DTOP_SELECTARG1);
                    fill(tex, 8, 0x40, 0x40);
                    otherPx = shown(tex, false, D3DTOP_SELECTARG1);
                    dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, FALSE);
                }
                CHECK(about(keyedPx, 0) && about(otherPx, 0x404040),
                      "colour keyed on luminance 0x80: its texels show 0x%06lx (nothing drawn), texels of 0x40 0x%06lx (grey 0x40)",
                      keyedPx, otherPx);
                if (tex) tex->Release();
                // As a render target: a new device refuses an 8-bit one for having no palette
                // (the rule for every target below 16 bits), an existing hardware device
                // because it renders to no 8-bit surface.
                IDirectDrawSurface7* target = makeTex(pf, DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY, 0);
                IDirect3DDevice7* onIt = nullptr;
                const HRESULT dr = target ? d3d->CreateDevice(IID_IDirect3DHALDevice, target, &onIt) : E_FAIL;
                const HRESULT sr = target ? dev->SetRenderTarget(target, 0) : E_FAIL;
                if (SUCCEEDED(sr)) dev->SetRenderTarget(back, 0);
                CHECK(dr == DDERR_NOPALETTEATTACHED && !onIt && sr == DDERR_INVALIDCAPS,
                      "an 8-bit luminance surface as a render target: CreateDevice 0x%08lx (DDERR_NOPALETTEATTACHED), "
                      "SetRenderTarget 0x%08lx (DDERR_INVALIDCAPS)", dr, sr);
                if (onIt) onIt->Release();
                if (target) target->Release();
            }
            if (listed.a8l8) {
                DDPIXELFORMAT pf = {};
                pf.dwFlags = DDPF_LUMINANCE | DDPF_ALPHAPIXELS;
                pf.dwLuminanceBitCount = 16;
                pf.dwLuminanceBitMask = 0xFF;
                pf.dwLuminanceAlphaBitMask = 0xFF00;
                IDirectDrawSurface7* tex = makeTex(pf, 0, DDSCAPS2_TEXTUREMANAGE);
                const DWORD c = fill(tex, 16, 0xFF, 0x80) ? shown(tex, true, D3DTOP_SELECTARG1) : 0xBAD;
                CHECK(about(c, 0x808080), "a luminance texture with alpha (white, half opaque) shows 0x%06lx over black (grey 0x80)", c);
                // With a colour key no texel has (the texture goes to the GPU converted): the same.
                DDCOLORKEY ck = {0x1234, 0x1234};
                DWORD keyedPx = 0xBAD;
                if (tex && SUCCEEDED(tex->SetColorKey(DDCKEY_SRCBLT, &ck))) {
                    dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, TRUE);
                    keyedPx = shown(tex, true, D3DTOP_SELECTARG1);
                    dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, FALSE);
                }
                CHECK(about(keyedPx, 0x808080), "the same texture colour keyed on another value shows 0x%06lx (grey 0x80)", keyedPx);
                // As a render target: not a colour format, DDERR_INVALIDPIXELFORMAT from a new
                // device and from an existing one, which has switched to it all the same
                // (as to a Z buffer) and draws nothing until given another.
                IDirectDrawSurface7* target = makeTex(pf, DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY, 0);
                IDirect3DDevice7* onIt = nullptr;
                const HRESULT dr = target ? d3d->CreateDevice(IID_IDirect3DHALDevice, target, &onIt) : E_FAIL;
                const HRESULT sr = target ? dev->SetRenderTarget(target, 0) : E_FAIL;
                IDirectDrawSurface7* now = nullptr;
                dev->GetRenderTarget(&now);
                const HRESULT cr = dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0x40C02010, 1.0f, 0);
                const HRESULT br = dev->SetRenderTarget(back, 0);
                CHECK(dr == DDERR_INVALIDPIXELFORMAT && !onIt && sr == DDERR_INVALIDPIXELFORMAT && target && now == target &&
                          SUCCEEDED(br),
                      "a 16-bit luminance surface with alpha as a render target: CreateDevice 0x%08lx, SetRenderTarget 0x%08lx "
                      "(both DDERR_INVALIDPIXELFORMAT), the device's target then is it %d, a clear 0x%08lx, the back buffer "
                      "again 0x%08lx", dr, sr, now == target, cr, br);
                if (now) now->Release();
                if (onIt) onIt->Release();
                if (target) target->Release();
                if (tex) tex->Release();
            }
            {  // (listed by no device, made for a game that asks: Direct3D 9's own format or converted)
                DDPIXELFORMAT pf = {};
                pf.dwFlags = DDPF_LUMINANCE | DDPF_ALPHAPIXELS;
                pf.dwLuminanceBitCount = 8;
                pf.dwLuminanceBitMask = 0x0F;
                pf.dwLuminanceAlphaBitMask = 0xF0;
                IDirectDrawSurface7* tex = makeTex(pf, 0, DDSCAPS2_TEXTUREMANAGE);
                const DWORD c = fill(tex, 8, 0x8F, 0x8F) ? shown(tex, true, D3DTOP_SELECTARG1) : 0xBAD;
                CHECK(about(c, 0x888888), "an 8-bit luminance texture with alpha (white, 8/15 opaque) shows 0x%06lx over black (grey 0x88)", c);
                if (tex) tex->Release();
            }
            if (listed.a8) {
                DDPIXELFORMAT pf = {};
                pf.dwFlags = DDPF_ALPHA;
                pf.dwAlphaBitDepth = 8;
                IDirectDrawSurface7* tex = makeTex(pf, 0, DDSCAPS2_TEXTUREMANAGE);
                const bool filled = fill(tex, 8, 0x40, 0x40);
                const DWORD own = filled ? shown(tex, false, D3DTOP_SELECTARG1) : 0xBAD;
                const DWORD c = filled ? shown(tex, true, D3DTOP_SELECTARG2) : 0xBAD;
                CHECK(about(c, 0x404040) && about(own, 0),
                      "an alpha-only texture of 0x40: white through it shows 0x%06lx over black (grey 0x40), its own colour 0x%06lx (black)",
                      c, own);
                if (tex) tex->Release();
            }
            // A target cleared by the hardware device, as drivers on XP SP3 leave it: a 16-bit
            // format without alpha keeps each channel's high bits (not rounded) and the bit no
            // channel has clear; one with alpha is rounded; 32 bits without alpha has the byte
            // no channel has set.
            {
                struct Cleared {
                    const char* name;
                    DWORD bits, r, g, b, a, first, second;  // held after 0x40c02010 and 0xc0c0c0c0
                };
                static const Cleared kCleared[] = {
                    {"5-6-5", 16, 0xF800, 0x07E0, 0x001F, 0, 0xC102, 0xC618},
                    {"5-5-5", 16, 0x7C00, 0x03E0, 0x001F, 0, 0x6082, 0x6318},
                    {"1-5-5-5", 16, 0x7C00, 0x03E0, 0x001F, 0x8000, 0x5C82, 0xDEF7},
                    {"4-4-4-4", 16, 0x0F00, 0x00F0, 0x000F, 0xF000, 0x4B21, 0xBBBB},
                    {"8-8-8 in 32 bits", 32, 0xFF0000, 0xFF00, 0xFF, 0, 0xFFC02010, 0xFFC0C0C0},
                    {"8-8-8-8", 32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000, 0x40C02010, 0xC0C0C0C0},
                };
                for (const Cleared& k : kCleared) {
                    DDPIXELFORMAT pf = {};
                    pf.dwFlags = DDPF_RGB | (k.a ? DDPF_ALPHAPIXELS : 0);
                    pf.dwRGBBitCount = k.bits;
                    pf.dwRBitMask = k.r;
                    pf.dwGBitMask = k.g;
                    pf.dwBBitMask = k.b;
                    pf.dwRGBAlphaBitMask = k.a;
                    IDirectDrawSurface7* target = makeTex(pf, DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY, 0);
                    const HRESULT sr = target ? dev->SetRenderTarget(target, 0) : E_FAIL;
                    DWORD held[2] = {0xBAD, 0xBAD};
                    if (SUCCEEDED(sr)) {
                        D3DVIEWPORT7 small = {0, 0, 8, 8, 0.0f, 1.0f};
                        dev->SetViewport(&small);
                        for (int i = 0; i < 2; i++) {
                            dev->Clear(0, nullptr, D3DCLEAR_TARGET, i ? 0xC0C0C0C0 : 0x40C02010, 1.0f, 0);
                            DDSURFACEDESC2 tl = {};
                            tl.dwSize = sizeof(tl);
                            if (FAILED(target->Lock(nullptr, &tl, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) continue;
                            held[i] = k.bits == 16 ? *static_cast<const WORD*>(tl.lpSurface) : *static_cast<const DWORD*>(tl.lpSurface);
                            target->Unlock(nullptr);
                        }
                        dev->SetRenderTarget(back, 0);
                        dev->SetViewport(&vp);
                    }
                    CHECK(held[0] == k.first && held[1] == k.second,
                          "a %s render target (0x%08lx) cleared to 0x40c02010 holds 0x%lx (0x%lx), to 0xc0c0c0c0 0x%lx (0x%lx)", k.name,
                          sr, held[0], k.first, held[1], k.second);
                    if (target) target->Release();
                }
            }
            // Palettized, 4, 2 and 1 bits: index 3 of sixteen, 3 of four, 1 of two.
            for (int bits : {4, 2, 1}) {
                DDPIXELFORMAT pf = {};
                pf.dwFlags = DDPF_RGB | (bits == 4 ? DDPF_PALETTEINDEXED4 : bits == 2 ? DDPF_PALETTEINDEXED2 : DDPF_PALETTEINDEXED1);
                pf.dwRGBBitCount = DWORD(bits);
                PALETTEENTRY pe[16] = {};
                pe[bits == 1 ? 1 : 3] = {200, 40, 90, 0};
                IDirectDrawPalette* pal = nullptr;
                dd->CreatePalette(bits == 4 ? DDPCAPS_4BIT : bits == 2 ? DDPCAPS_2BIT : DDPCAPS_1BIT, pe, &pal, nullptr);
                IDirectDrawSurface7* tex = makeTex(pf, 0, DDSCAPS2_TEXTUREMANAGE);
                const HRESULT sp = tex && pal ? tex->SetPalette(pal) : E_FAIL;
                const BYTE v = bits == 4 ? 0x33 : 0xFF;
                const DWORD c = SUCCEEDED(sp) && fill(tex, bits, v, v) ? shown(tex, false, D3DTOP_SELECTARG1) : 0xBAD;
                CHECK(about(c, 0xC8285A), "a %d-bit palettized texture shows 0x%06lx (its palette's 0xc8285a; SetPalette 0x%08lx)", bits, c, sp);
                if (tex) tex->Release();
                if (pal) pal->Release();
            }
            // Load: pixels and palette, 8-bit (a blit) and 4-bit (rows copied, as ddraw.dll's
            // blitter takes no 4-bit surface), onto a texture already drawn with its own palette.
            for (int bits : {8, 4}) {
                DDPIXELFORMAT pf = {};
                pf.dwFlags = DDPF_RGB | (bits == 8 ? DDPF_PALETTEINDEXED8 : DDPF_PALETTEINDEXED4);
                pf.dwRGBBitCount = DWORD(bits);
                PALETTEENTRY blue[256] = {}, red[256] = {};
                for (PALETTEENTRY& e : blue) e = {0, 0, 255, 0};
                red[2] = {255, 0, 0, 0};
                const DWORD pc = bits == 8 ? DDPCAPS_8BIT | DDPCAPS_ALLOW256 : DDPCAPS_4BIT;
                IDirectDrawPalette *dp = nullptr, *sp = nullptr;
                dd->CreatePalette(pc, blue, &dp, nullptr);
                dd->CreatePalette(pc, red, &sp, nullptr);
                IDirectDrawSurface7* dst = makeTex(pf, 0, 0);
                IDirectDrawSurface7* src = makeTex(pf, DDSCAPS_SYSTEMMEMORY, 0);
                DWORD before = 0xBAD, after = 0xBAD;
                HRESULT lr = E_FAIL;
                if (dst && src && dp && sp && SUCCEEDED(dst->SetPalette(dp)) && SUCCEEDED(src->SetPalette(sp)) &&
                    fill(dst, bits == 8 ? 8 : 4, 0x11, 0x11) && fill(src, bits == 8 ? 8 : 4, bits == 8 ? 2 : 0x22, bits == 8 ? 2 : 0x22)) {
                    before = shown(dst, false, D3DTOP_SELECTARG1);
                    lr = dev->Load(dst, nullptr, src, nullptr, 0);
                    after = shown(dst, false, D3DTOP_SELECTARG1);
                }
                CHECK(about(before, 0x0000FF) && SUCCEEDED(lr) && about(after, 0xFF0000),
                      "Load between %d-bit palettized textures (0x%08lx): 0x%06lx before (blue), 0x%06lx after (the source's red)",
                      bits, lr, before, after);
                if (src) src->Release();
                if (dst) dst->Release();
                if (sp) sp->Release();
                if (dp) dp->Release();
            }
            for (int k = 0; k < 3; k++) dev->SetRenderState(rsN[k], oldStates[k]);
            for (int k = 0; k < 5; k++) dev->SetTextureStageState(0, tsN[k], oldStates[3 + k]);
        }

        // A cube map: six faces in six colours, sampled with 3-component coordinates pointing
        // at +X (red) and -Z (magenta). Where the caps offer cube maps.
        {
            D3DDEVICEDESC7 dc = {};
            dev->GetCaps(&dc);
            if (dc.dpcTriCaps.dwTextureCaps & D3DPTEXTURECAPS_CUBEMAP) {
                DDSURFACEDESC2 cd = {};
                cd.dwSize = sizeof(cd);
                cd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
                cd.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_COMPLEX;
                cd.ddsCaps.dwCaps2 = DDSCAPS2_CUBEMAP | DDSCAPS2_CUBEMAP_ALLFACES | DDSCAPS2_TEXTUREMANAGE;
                cd.dwWidth = cd.dwHeight = 8;
                cd.ddpfPixelFormat.dwSize = sizeof(cd.ddpfPixelFormat);
                cd.ddpfPixelFormat.dwFlags = DDPF_RGB;
                cd.ddpfPixelFormat.dwRGBBitCount = 32;
                cd.ddpfPixelFormat.dwRBitMask = 0xFF0000;
                cd.ddpfPixelFormat.dwGBitMask = 0xFF00;
                cd.ddpfPixelFormat.dwBBitMask = 0xFF;
                IDirectDrawSurface7* cube = nullptr;
                hr = dd->CreateSurface(&cd, &cube, nullptr);
                static const DWORD kCol[6] = {0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0x00FFFF, 0xFF00FF};
                bool filled = SUCCEEDED(hr) && cube;
                for (int f = 0; filled && f < 6; f++) {
                    IDirectDrawSurface7* face = cube;
                    if (f) {
                        DDSCAPS2 fc = {0, DWORD(DDSCAPS2_CUBEMAP | (DDSCAPS2_CUBEMAP_POSITIVEX << f)), 0, {0}};
                        filled = SUCCEEDED(cube->GetAttachedSurface(&fc, &face));
                        if (!filled) break;
                    }
                    DDBLTFX ffx = {};
                    ffx.dwSize = sizeof(ffx);
                    ffx.dwFillColor = kCol[f];
                    face->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &ffx);
                    if (f) face->Release();
                }
                DWORD px = 0, nz = 0;
                if (filled) {
                    dev->SetTexture(0, cube);
                    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
                    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
                    dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
                    dev->SetRenderState(D3DRENDERSTATE_ZENABLE, D3DZB_FALSE);
                    struct TV { float x, y, z, rhw; float u, v, w; };
                    const DWORD fvf = D3DFVF_XYZRHW | D3DFVF_TEX1 | D3DFVF_TEXCOORDSIZE3(0);
                    dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
                    dev->BeginScene();
                    TV a[4] = {{20, 200, 0.5f, 1, 1, 0, 0}, {60, 200, 0.5f, 1, 1, 0, 0}, {20, 240, 0.5f, 1, 1, 0, 0},
                               {60, 240, 0.5f, 1, 1, 0, 0}};
                    dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, fvf, a, 4, 0);
                    TV b[4] = {{80, 200, 0.5f, 1, 0, 0, -1}, {120, 200, 0.5f, 1, 0, 0, -1}, {80, 240, 0.5f, 1, 0, 0, -1},
                               {120, 240, 0.5f, 1, 0, 0, -1}};
                    dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, fvf, b, 4, 0);
                    dev->EndScene();
                    dev->SetTexture(0, nullptr);
                    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
                    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
                    px = pixel(40, 220);
                    nz = pixel(100, 220);
                }
                CHECK(filled && px == 0xFF0000 && nz == 0xFF00FF,
                      "cube map sampled: +X 0x%06lx (red), -Z 0x%06lx (magenta) (0x%08lx)", px, nz, hr);
                if (cube) cube->Release();
            }
        }

        // 2D over 3D every frame (NFS Porsche Unleashed's loading screen): drawn, flipped, the
        // back buffer locked. The lock finds the frame drawn into that buffer, and a clear
        // between the Flip and the lock.
        {
            dev->SetRenderState(D3DRENDERSTATE_ZENABLE, D3DZB_FALSE);
            static const DWORD cols[6] = {0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0x00FFFF, 0xFF00FF};
            int wrong = 0;
            char seen[96] = "";
            for (int f = 0; f < 6; f++) {
                dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000 | cols[f], 1.0f, 0);
                front->Flip(nullptr, DDFLIP_WAIT);
                DWORD want = f ? cols[f - 1] : 0xFFFFFFFF;  // (the first: whatever was there)
                if (f == 4) {
                    dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
                    want = 0;
                }
                const DWORD p = pixel(50, 50);
                sprintf(seen + strlen(seen), "%06lx ", p);
                if (f && p != want) wrong++;
            }
            CHECK(wrong == 0, "back buffer locked after every flip: %d of 5 frames wrong (%s)", wrong, seen);
        }

        // ProcessVertices(TRANSFORM | CLIP) into a transformed buffer, then DrawPrimitiveVB:
        // the vertices outside the frustum are kept in clip space (XP's format), and the draw
        // must clip them as XP's does. A floor triangle reaching off the screen's edges and
        // behind the camera, drawn so and drawn directly: the same picture.
        {
            D3DMATRIX id = {}, proj = {};
            id._11 = id._22 = id._33 = id._44 = 1;
            const float zn = 1, zf = 100;
            proj._11 = 1;
            proj._22 = 1;
            proj._33 = zf / (zf - zn);
            proj._34 = 1;
            proj._43 = -zn * zf / (zf - zn);
            dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &id);
            dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &id);
            dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &proj);
            struct V3 { float x, y, z; DWORD c; };
            const V3 tri[3] = {{-50, -1, 0.5f, 0xFFFFFFFF}, {0, -1, 50, 0xFF00FF00}, {50, -1, 0.5f, 0xFFFF0000}};
            DWORD ref[24], got[24];
            auto sample = [&](DWORD* outPx) {
                for (int i = 0; i < 24; i++) outPx[i] = pixel(40 + (i % 6) * 110, 250 + (i / 6) * 50);
            };
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
            dev->BeginScene();
            dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZ | D3DFVF_DIFFUSE, const_cast<V3*>(tri), 3, 0);
            dev->EndScene();
            sample(ref);
            D3DVERTEXBUFFERDESC vd = {};
            vd.dwSize = sizeof(vd);
            vd.dwCaps = D3DVBCAPS_SYSTEMMEMORY;
            vd.dwFVF = D3DFVF_XYZ | D3DFVF_DIFFUSE;
            vd.dwNumVertices = 3;
            IDirect3DVertexBuffer7 *src = nullptr, *dst = nullptr;
            d3d->CreateVertexBuffer(&vd, &src, 0);
            vd.dwFVF = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;
            d3d->CreateVertexBuffer(&vd, &dst, 0);
            void* pv = nullptr;
            if (src && dst && SUCCEEDED(src->Lock(DDLOCK_WAIT, &pv, nullptr))) {
                memcpy(pv, tri, sizeof(tri));
                src->Unlock();
                hr = dst->ProcessVertices(D3DVOP_TRANSFORM | D3DVOP_CLIP, 0, 3, src, 0, dev, 0);
                dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
                dev->BeginScene();
                dev->DrawPrimitiveVB(D3DPT_TRIANGLELIST, dst, 0, 3, 0);
                dev->EndScene();
                sample(got);
                int differ = 0;
                for (int i = 0; i < 24; i++) {
                    const DWORD a = ref[i], b = got[i];
                    for (int sh = 0; sh < 24; sh += 8)
                        if (abs(int((a >> sh) & 0xFF) - int((b >> sh) & 0xFF)) > 24) {
                            differ++;
                            break;
                        }
                }
                CHECK(SUCCEEDED(hr) && differ == 0, "ProcessVertices(CLIP) then DrawPrimitiveVB: %d of 24 samples differ from the direct draw (hr 0x%08lx)",
                      differ, hr);
                // With a user clip plane (world space, x >= 0): the left half cut off.
                D3DVALUE plane[4] = {1.0f, 0.0f, 0.0f, 0.0f};
                dev->SetClipPlane(0, plane);
                dev->SetRenderState(D3DRENDERSTATE_CLIPPLANEENABLE, 1);
                hr = dst->ProcessVertices(D3DVOP_TRANSFORM | D3DVOP_CLIP, 0, 3, src, 0, dev, 0);
                dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
                dev->BeginScene();
                dev->DrawPrimitiveVB(D3DPT_TRIANGLELIST, dst, 0, 3, 0);
                dev->EndScene();
                dev->SetRenderState(D3DRENDERSTATE_CLIPPLANEENABLE, 0);
                const DWORD left = pixel(w / 2 - 40, h - 80), right = pixel(w / 2 + 40, h - 80);
                CHECK(SUCCEEDED(hr) && left == 0 && right != 0,
                      "ProcessVertices(CLIP) with a clip plane, then DrawPrimitiveVB: left 0x%06lx (cut), right 0x%06lx", left, right);
            }
            if (src) src->Release();
            if (dst) dst->Release();

            // A vertex buffer drawn from again and again (1.6.0 drew it from a Direct3D 9 copy,
            // which was slower than sending the vertices and is gone; the checks stay). Every
            // draw must show what the buffer holds then: unchanged, drawn from an
            // offset with indices, after the game wrote it again (Lock), written through the
            // pointer an earlier Lock gave (as XP allows), and rewritten before every draw (a
            // dynamic buffer).
            D3DMATRIX one = {};
            one._11 = one._22 = one._33 = one._44 = 1;
            dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &one);
            DWORD lighting = TRUE;
            dev->GetRenderState(D3DRENDERSTATE_LIGHTING, &lighting);
            dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
            DWORD zenable = FALSE;
            dev->GetRenderState(D3DRENDERSTATE_ZENABLE, &zenable);
            dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
            vd.dwCaps = 0;
            vd.dwFVF = D3DFVF_XYZ | D3DFVF_DIFFUSE;
            vd.dwNumVertices = 6;
            IDirect3DVertexBuffer7* vb = nullptr;
            d3d->CreateVertexBuffer(&vd, &vb, 0);
            // Two triangles: the first over the left of the screen, the second over the right.
            void* kept = nullptr;  // the pointer the last Lock gave
            auto fill = [&](DWORD left, DWORD right, bool lock = true) {
                const V3 v[6] = {{-1, -1, 0.5f, left}, {-1, 1, 0.5f, left}, {-0.1f, 0, 0.5f, left},
                                 {1, 1, 0.5f, right}, {1, -1, 0.5f, right}, {0.1f, 0, 0.5f, right}};
                if (lock && FAILED(vb->Lock(DDLOCK_WAIT, &kept, nullptr))) return false;
                memcpy(kept, v, sizeof(v));
                if (lock) vb->Unlock();
                return true;
            };
            auto frame = [&](bool indexed) {
                static WORD idx[3] = {0, 1, 2};
                dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
                dev->BeginScene();
                dev->DrawPrimitiveVB(D3DPT_TRIANGLELIST, vb, 0, 3, 0);
                if (indexed) dev->DrawIndexedPrimitiveVB(D3DPT_TRIANGLELIST, vb, 3, 3, idx, 3, 0);
                dev->EndScene();
                return std::make_pair(pixel(w / 8, h / 2), pixel(w - w / 8, h / 2));
            };
            if (vb && fill(0xFF00FF00, 0xFF0000FF)) {
                int wrong = 0;
                char seen[256] = "";
                auto expect = [&](std::pair<DWORD, DWORD> got, DWORD l, DWORD r) {
                    sprintf(seen + strlen(seen), "%06lx/%06lx ", got.first, got.second);
                    if (got.first != l || got.second != r) wrong++;
                };
                for (int i = 0; i < 3; i++) expect(frame(i == 2), 0x00FF00, i == 2 ? 0x0000FF : 0);
                CHECK(wrong == 0, "video-memory vertex buffer drawn 3 times, then with indices from vertex 3: %d wrong (%s)",
                      wrong, seen);
                wrong = 0;
                seen[0] = 0;
                fill(0xFFFF0000, 0xFFFFFF00);
                for (int i = 0; i < 2; i++) expect(frame(true), 0xFF0000, 0xFFFF00);
                CHECK(wrong == 0, "the vertex buffer written again (Lock), drawn twice: %d wrong (%s)", wrong, seen);
                wrong = 0;
                seen[0] = 0;
                fill(0xFF0000FF, 0xFF00FF00, false);
                for (int i = 0; i < 2; i++) expect(frame(true), 0x0000FF, 0x00FF00);
                CHECK(wrong == 0, "the vertex buffer written through an earlier Lock's pointer, drawn twice: %d wrong (%s)",
                      wrong, seen);
                wrong = 0;
                seen[0] = 0;
                for (int i = 0; i < 8; i++) {
                    const DWORD c = i & 1 ? 0xFF00FFFF : 0xFFFF00FF;
                    fill(c, c);
                    expect(frame(true), c & 0xFFFFFF, c & 0xFFFFFF);
                    expect(frame(true), c & 0xFFFFFF, c & 0xFFFFFF);
                }
                CHECK(wrong == 0, "the vertex buffer rewritten before every other draw, 8 times: %d wrong", wrong);
            } else {
                CHECK(false, "video-memory vertex buffer");
            }
            if (vb) vb->Release();

            // Optimized vertex buffer drawn through LitOnGpu (linear table fog enabled): both
            // non-indexed and indexed draws must produce half-fogged white (0xFF8080).
            {
                D3DVERTEXBUFFERDESC ovd = {};
                ovd.dwSize = sizeof(ovd);
                ovd.dwFVF = D3DFVF_XYZ | D3DFVF_DIFFUSE;
                ovd.dwNumVertices = 6;
                IDirect3DVertexBuffer7* ovb = nullptr;
                if (SUCCEEDED(d3d->CreateVertexBuffer(&ovd, &ovb, 0)) && ovb) {
                    void* ptr = nullptr;
                    const V3 v[6] = {{-1, -1, 0.5f, 0xFFFFFFFF}, {-1, 1, 0.5f, 0xFFFFFFFF}, {-0.1f, 0, 0.5f, 0xFFFFFFFF},
                                     {1, 1, 0.5f, 0xFFFFFFFF}, {1, -1, 0.5f, 0xFFFFFFFF}, {0.1f, 0, 0.5f, 0xFFFFFFFF}};
                    if (SUCCEEDED(ovb->Lock(DDLOCK_WAIT, &ptr, nullptr))) {
                        memcpy(ptr, v, sizeof(v));
                        ovb->Unlock();
                    }
                    const HRESULT optHr = ovb->Optimize(dev, 0);
                    float f0 = 0.0f, f1 = 1.0f;
                    DWORD dw0, dw1;
                    memcpy(&dw0, &f0, 4);
                    memcpy(&dw1, &f1, 4);
                    dev->SetRenderState(D3DRENDERSTATE_FOGENABLE, TRUE);
                    dev->SetRenderState(D3DRENDERSTATE_FOGCOLOR, 0x00FF0000);
                    dev->SetRenderState(D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_LINEAR);
                    dev->SetRenderState(D3DRENDERSTATE_FOGSTART, dw0);
                    dev->SetRenderState(D3DRENDERSTATE_FOGEND, dw1);
                    static WORD idx[3] = {0, 1, 2};
                    dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
                    dev->BeginScene();
                    dev->DrawPrimitiveVB(D3DPT_TRIANGLELIST, ovb, 0, 3, 0);
                    dev->DrawIndexedPrimitiveVB(D3DPT_TRIANGLELIST, ovb, 3, 3, idx, 3, 0);
                    dev->EndScene();
                    const DWORD pl = pixel(w / 8, h / 2), pr = pixel(w - w / 8, h / 2);
                    auto closeTo = [](DWORD a, DWORD b) {
                        for (int s = 0; s < 24; s += 8)
                            if (abs(int((a >> s) & 0xFF) - int((b >> s) & 0xFF)) > 16) return false;
                        return true;
                    };
                    CHECK(SUCCEEDED(optHr) && closeTo(pl, 0xFF8080) && closeTo(pr, 0xFF8080),
                          "optimized VB with table fog (LitOnGpu + VbRef): left 0x%06lx, right 0x%06lx (expected ~ff8080)",
                          pl, pr);
                    // Multi-stage draw with stage 1 TEXCOORDINDEX = 0 under LitOnGpu (table fog on):
                    // texture is red at u=0 and blue at u=1; UV0=(0,0), UV1=(1,0), so stage 1 must
                    // sample red, not blue.
                    DDSURFACEDESC2 td = {};
                    td.dwSize = sizeof(td);
                    td.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
                    td.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
                    td.dwWidth = 2;
                    td.dwHeight = 1;
                    td.ddpfPixelFormat.dwSize = sizeof(td.ddpfPixelFormat);
                    td.ddpfPixelFormat.dwFlags = DDPF_RGB;
                    td.ddpfPixelFormat.dwRGBBitCount = 32;
                    td.ddpfPixelFormat.dwRBitMask = 0xFF0000;
                    td.ddpfPixelFormat.dwGBitMask = 0x00FF00;
                    td.ddpfPixelFormat.dwBBitMask = 0x0000FF;
                    IDirectDrawSurface7* tsurf = nullptr;
                    if (SUCCEEDED(dd->CreateSurface(&td, &tsurf, nullptr)) && tsurf) {
                        DDSURFACEDESC2 tld = {};
                        tld.dwSize = sizeof(tld);
                        if (SUCCEEDED(tsurf->Lock(nullptr, &tld, DDLOCK_WAIT, nullptr))) {
                            DWORD* px = static_cast<DWORD*>(tld.lpSurface);
                            px[0] = 0x00FF0000;  // red at u = 0
                            px[1] = 0x000000FF;  // blue at u = 1
                            tsurf->Unlock(nullptr);
                        }
                        struct V3T2 {
                            float x, y, z;
                            DWORD c;
                            float u0, v0, u1, v1;
                        };
                        const V3T2 q[4] = {{-1, 1, 0.5f, 0xFFFFFFFF, 0.25f, 0.5f, 0.75f, 0.5f},
                                           {1, 1, 0.5f, 0xFFFFFFFF, 0.25f, 0.5f, 0.75f, 0.5f},
                                           {-1, -1, 0.5f, 0xFFFFFFFF, 0.25f, 0.5f, 0.75f, 0.5f},
                                           {1, -1, 0.5f, 0xFFFFFFFF, 0.25f, 0.5f, 0.75f, 0.5f}};
                        dev->SetTexture(0, tsurf);
                        dev->SetTexture(1, tsurf);
                        dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
                        dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
                        dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
                        dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
                        dev->SetTextureStageState(1, D3DTSS_COLORARG1, D3DTA_TEXTURE);
                        dev->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 0);
                        dev->SetTextureStageState(2, D3DTSS_COLOROP, D3DTOP_DISABLE);
                        dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTFG_POINT);
                        dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTFN_POINT);
                        dev->SetTextureStageState(1, D3DTSS_MAGFILTER, D3DTFG_POINT);
                        dev->SetTextureStageState(1, D3DTSS_MINFILTER, D3DTFN_POINT);
                        dev->SetRenderState(D3DRENDERSTATE_FOGENABLE, TRUE);
                        dev->SetRenderState(D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_LINEAR);
                        dev->SetRenderState(D3DRENDERSTATE_FOGCOLOR, 0x00000000);
                        dev->SetRenderState(D3DRENDERSTATE_FOGSTART, dw0);
                        dev->SetRenderState(D3DRENDERSTATE_FOGEND, dw1);
                        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
                        dev->BeginScene();
                        dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX2,
                                           const_cast<V3T2*>(q), 4, 0);
                        dev->EndScene();
                        const DWORD pc = pixel(w / 2, h / 2);
                        CHECK(closeTo(pc, 0x800000),
                              "LitOnGpu multi-stage TEXCOORDINDEX=0 on stage 1 (table fog on): 0x%06lx (expected ~800000)",
                              pc);
                        dev->SetTexture(0, nullptr);
                        dev->SetTexture(1, nullptr);
                        dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
                        dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
                        dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
                        dev->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 1);
                        tsurf->Release();
                    }
                    dev->SetRenderState(D3DRENDERSTATE_FOGENABLE, FALSE);
                    dev->SetRenderState(D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_NONE);
                    ovb->Release();
                } else {
                    CHECK(false, "optimized VB for table fog");
                }
            }
            dev->SetRenderState(D3DRENDERSTATE_LIGHTING, lighting);
            dev->SetRenderState(D3DRENDERSTATE_ZENABLE, zenable);
            dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &proj);
        }
    }

    LitVariants(dd, dev, back, bpp);

    int flipErrors = 0, sceneErrors = 0, gdiErrors = 0;
    const int frames = 150;
    for (int i = 0; i < frames; i++) {
        Pump();
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF102040, 1.0f, 0);
        if (SUCCEEDED(dev->BeginScene())) {
            const float cx = w * (0.3f + 0.4f * (i % 60) / 60.0f), cy = h * 0.55f, r = h * 0.3f;
            Vertex v[3] = {{cx, cy - r, 0.5f, 1.0f, 0xFFFF4040},
                           {cx + r, cy + r, 0.5f, 1.0f, 0xFF40FF40},
                           {cx - r, cy + r, 0.5f, 1.0f, 0xFF4040FF}};
            if (FAILED(dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, v, 3, 0))) sceneErrors++;
            dev->EndScene();
        } else {
            sceneErrors++;
        }
        if (!g_hud) {
            if (FAILED(front->Flip(nullptr, DDFLIP_WAIT))) flipErrors++;
            continue;
        }
        // 2D on top of the 3D frame: a DirectDraw fill and GDI text, as HUDs and menus do.
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dwFillColor = 0xFFFF00;
        RECT bar = {20, h - 40, 20 + (w - 40) * (i + 1) / frames, h - 20};
        back->Blt(&bar, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        HDC dc;
        if (SUCCEEDED(back->GetDC(&dc))) {
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(255, 255, 255));
            char text[64];
            sprintf(text, "D3D7 + DirectDraw  frame %d", i);
            TextOutA(dc, 20, 20, text, int(strlen(text)));
            back->ReleaseDC(dc);
        } else {
            gdiErrors++;
        }
        if (FAILED(front->Flip(nullptr, DDFLIP_WAIT))) flipErrors++;
    }
    CHECK(sceneErrors == 0, "3D rendering (%d errors)", sceneErrors);
    CHECK(gdiErrors == 0, "GetDC on the 3D back buffer (%d errors)", gdiErrors);
    CHECK(flipErrors == 0, "Flip (%d errors)", flipErrors);

    for (int i = 0; i < 200; i++) {  // hold the last frame for screenshots
        Pump();
        Sleep(10);
    }
    dev->Release();
    d3d->Release();
    back->Release();
    front->Release();
    dd->Release();
    DestroyWindow(hwnd);
    return 0;
}

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR cmd, int) {
    char path[MAX_PATH];
    GetModuleFileNameA(nullptr, path, MAX_PATH);
    strcpy(strrchr(path, '\\') + 1, "d3d7test.txt");
    g_out = fopen(path, "a");
    int w = 640, h = 480, bpp = 32;
    sscanf(cmd, "%d %d %d", &w, &h, &bpp);
    g_hud = !strstr(cmd, "3d");
    g_gamma = strstr(cmd, "gamma") != nullptr;  // "3d": no 2D on top (the frames are presented from the GPU)
    fprintf(g_out, "== d3d7test %dx%dx%d\n", w, h, bpp);
    int r = Run(w, h, bpp);
    fprintf(g_out, "== %d failure(s)\n", g_fail);
    fclose(g_out);
    return r | (g_fail ? 2 : 0);
}
