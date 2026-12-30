// Direct3D 7 test: a 3D game as D7VK sees it. Renders a triangle with D3D7,
// draws 2D on top with DirectDraw (Blt and GDI), and flips.
//   d3d7test [<w> <h> [<bpp>]]     default 640x480x32
// Results are appended to d3d7test.txt next to the executable.
// (Here: the setup, the order of the checks, drawing and depth buffers, the frames. Textures
// are in d3d7test_texture.cpp, lights and vertex buffers in d3d7test_vertex.cpp.)
#include "d3d7test.h"

#include <vector>

static bool g_gamma = false;
static bool g_hud = true;

// A Direct3D 9 object, or null (its vtable is called below: d3d9.h and d3d.h don't go together).
static void* MakeD3d9() {
    HMODULE m = LoadLibraryA("d3d9.dll");
    using Create = void*(WINAPI*)(UINT);
    const auto create = m ? reinterpret_cast<Create>(reinterpret_cast<void*>(GetProcAddress(m, "Direct3DCreate9"))) : nullptr;
    return create ? create(32) : nullptr;  // (D3D_SDK_VERSION)
}

// Whether the GPU reads antialiased Z buffers as dd2d9 does (INTZ textures it resolves a
// multisampled one into with RESZ), asked of Direct3D 9 through its vtable (d3d9.h and d3d.h
// don't go together; IDirect3D9::CheckDeviceFormat is its 11th entry).
static bool GpuResolvesDepth() {
    void* d3d = MakeD3d9();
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
    void* d3d = MakeD3d9();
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

bool SettingOn(const char* name) {
    char v[16] = "";
    GetPrivateProfileStringA("dd2d9", name, "on", v, sizeof(v), ".\\dd2d9.ini");
    return !(!_stricmp(v, "off") || !strcmp(v, "0") || !_stricmp(v, "false") || !_stricmp(v, "no"));
}

DDSURFACEDESC2 TargetDesc() {
    DDSURFACEDESC2 t = {};
    t.dwSize = sizeof(t);
    t.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    t.dwWidth = t.dwHeight = 64;
    t.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
    return t;
}

DDSURFACEDESC2 TextureDesc(int w, int h, int bpp, bool alpha) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d.dwWidth = DWORD(w);
    d.dwHeight = DWORD(h);
    d.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
    SetFormat(&d.ddpfPixelFormat, bpp, alpha);
    return d;
}

DWORD D3d7Test::PixelOf(IDirectDrawSurface7* s, int x, int y) {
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
}

void D3d7Test::DrawInto(IDirectDrawSurface7* target) {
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
}

void D3d7Test::DrawWith(IDirectDrawSurface7* texture) {
    dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
    dev->SetTexture(0, texture);
    dev->BeginScene();
    TV quad[4] = {{0, 0, 0.5f, 1, 0xFFFFFFFF, 0, 0}, {128, 0, 0.5f, 1, 0xFFFFFFFF, 1, 0},
                  {0, 128, 0.5f, 1, 0xFFFFFFFF, 0, 1}, {128, 128, 0.5f, 1, 0xFFFFFFFF, 1, 1}};
    dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, quad, 4, 0);
    dev->EndScene();
    dev->SetTexture(0, nullptr);
}

void D3d7Test::Square(float x0, float y0, float x1, float y1, float z, float rhw, DWORD c) {
    Vertex q[4] = {{x0, y0, z, rhw, c}, {x1, y0, z, rhw, c}, {x0, y1, z, rhw, c}, {x1, y1, z, rhw, c}};
    dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, q, 4, 0);
}

// (By the settings, not by what a lock reads: the CPU copy holds what the depth fills wrote.)
bool D3d7Test::DepthReadable() {
    const bool antialiased = GetPrivateProfileIntA("dd2d9", "antialiasing", 0, ".\\dd2d9.ini") >= 2;
    return GpuReadsDepth16() && (!antialiased || GpuResolvesDepth()) && SettingOn("zaccess");
}

bool D3d7Test::Open() {
    hwnd = CreateTestWindow("d3d7test", "D3D7 test", QuitWndProc, nullptr, WS_POPUP, 0, 0, GetSystemMetrics(SM_CXSCREEN),
                            GetSystemMetrics(SM_CYSCREEN));
    CHECK(hwnd != nullptr, "window");
    if (!hwnd) return false;
    ShowWindow(hwnd, SW_SHOW);

    HRESULT hr = DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    CHECK(SUCCEEDED(hr), "DirectDrawCreateEx -> 0x%08lx", hr);
    if (!dd) return false;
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
    hr = dd->CreateSurface(&d, &front, nullptr);
    CHECK(SUCCEEDED(hr), "3D flip chain -> 0x%08lx", hr);
    if (!front) return false;
    DDSCAPS2 caps = {DDSCAPS_BACKBUFFER, 0, 0, {0}};
    hr = front->GetAttachedSurface(&caps, &back);
    CHECK(SUCCEEDED(hr) && back, "back buffer -> 0x%08lx", hr);
    if (!back) return false;

    hr = dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
    CHECK(SUCCEEDED(hr) && d3d, "QueryInterface(IDirect3D7) -> 0x%08lx", hr);
    if (!d3d) return false;
    hr = d3d->CreateDevice(IID_IDirect3DHALDevice, back, &dev);
    CHECK(SUCCEEDED(hr) && dev, "CreateDevice(HAL) -> 0x%08lx", hr);
    if (!dev) return false;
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
    vp = {0, 0, DWORD(w), DWORD(h), 0.0f, 1.0f};
    dev->SetViewport(&vp);
    dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
    dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    return true;
}

void D3d7Test::Close() {
    dev->Release();
    d3d->Release();
    back->Release();
    front->Release();
    dd->Release();
    DestroyWindow(hwnd);
}

int D3d7Test::Run() {
    if (!Open()) return 1;
    RenderToTexture();
    LargerViewport();
    TargetBlitted();
    MipmappedTarget();
    CheckerTexture();
    SquashedStripes();
    AlphaPalette();
    AdditivePasses();
    SlantedEdge();
    Drawn2dKept();
    ZeroRhw();
    UnusedVertex();
    DepthPastOne();
    Edge2d();
    CutOutSprite();
    NineLights();
    TenLights();
    ValidateDevice();
    DepthBuffer();
    ClipStatus();
    PalettizedFormat();
    BumpMaps();
    TextureFormats();
    CubeMap();
    LockedAfterFlip();
    VertexBuffers();
    LitVariants();
    Frames();
    Close();
    return 0;
}

// Eight additive passes of a faint blue (3 of 255): a 16-bit render target rounds
// each one back to nothing; drawn in 32 bits (render32=on) they add up (24). (Wine's
// OpenGL renderer keeps 16-bit targets at higher precision: they add up there too.)
void D3d7Test::AdditivePasses() {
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
    const DWORD acc = Pixel(8, 8) & 0xFF;
    CHECK(true, "eight faint additive passes: blue %lu, %s", acc,
          acc >= 0x10 ? "accumulated (the target keeps more than 16 bits)" : "rounded away (16-bit precision)");
}

// A white triangle with a slanted edge on black: without antialiasing every pixel on
// the edge is black or white; with it (antialiasing=N) some are in between. Depth
// tested, so 3D (antialias2d=off leaves 2D draws single-sampled).
void D3d7Test::SlantedEdge() {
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
            const DWORD g = (Pixel(x, y) >> 8) & 0xFF;
            if (g > 0x10 && g < 0xF0) between++;
        }
    CHECK(true, "a slanted triangle edge: %d pixels in between, %s", between,
          between ? "antialiased" : "not antialiased");
}

// 2D written into the back buffer between 3D draws, with no clear: the drawing after
// it keeps it (with antialiasing, it is copied into the multisampled surface).
// (The triangle SlantedEdge drew is still there, and must stay too.)
void D3d7Test::Drawn2dKept() {
    DDBLTFX fill = {};
    fill.dwSize = sizeof(fill);
    fill.dwFillColor = 0xFFFFFFFF;  // white in any RGB layout
    RECT block = {100, 100, 108, 108};
    back->Blt(&block, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fill);
    dev->BeginScene();
    Vertex red[3] = {{200, 100, 0.5f, 1, 0xFFFF0000}, {240, 100, 0.5f, 1, 0xFFFF0000}, {200, 140, 0.5f, 1, 0xFFFF0000}};
    dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, red, 3, 0);
    dev->EndScene();
    const DWORD kept = Pixel(104, 104), drawn = Pixel(205, 105), triangle = Pixel(8, 4);
    CHECK(kept == 0xFFFFFF && drawn == 0xFF0000 && triangle == 0xFFFFFF,
          "2D between 3D draws kept: block 0x%06lx, new triangle 0x%06lx, earlier triangle 0x%06lx", kept, drawn, triangle);
}

// Transformed vertices with rhw 0 in a draw that also has valid ones (Moto Racer's menu
// letters): hardware of the era drew them coloured; Direct3D 9 alone makes 0/0 of the
// colour of a triangle whose rhw are all 0.
void D3d7Test::ZeroRhw() {
    dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
    dev->BeginScene();
    Vertex mixed[6] = {{300, 100, 0.5f, 0, 0xFFFFFFFF}, {340, 100, 0.5f, 0, 0xFFFFFFFF}, {300, 140, 0.5f, 0, 0xFFFFFFFF},
                       {360, 100, 0.5f, 1, 0xFFFFFFFF}, {400, 100, 0.5f, 1, 0xFFFFFFFF}, {360, 140, 0.5f, 1, 0xFFFFFFFF}};
    dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, mixed, 6, 0);
    dev->EndScene();
    const DWORD zeroTri = Pixel(305, 105), validTri = Pixel(365, 105);
    CHECK(zeroTri == 0xFFFFFF && validTri == 0xFFFFFF, "rhw 0 beside valid rhw in one draw: 0x%06lx, valid 0x%06lx", zeroTri, validTri);
}

// An indexed draw from vertices of which one it doesn't use has a negative rhw (behind
// the eye: NFS Porsche Unleashed's sky, 2 triangles of a buffer of 100). The vertex
// isn't drawn and changes nothing: the triangle's colours run as drawn from its own
// vertices alone (dd2d9 flattened every rhw of the draw for it, losing the
// perspective, and the depth table fog takes).
void D3d7Test::UnusedVertex() {
    dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
    dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
    Vertex withBad[4] = {{0, 0, 0.5f, -0.01f, 0xFFFFFFFF},
                         {300, 300, 0.5f, 1.0f, 0xFFFF0000}, {600, 300, 0.5f, 0.05f, 0xFF0000FF}, {300, 420, 0.5f, 0.05f, 0xFF0000FF}};
    Vertex own[3] = {withBad[1], withBad[2], withBad[3]};
    WORD used[3] = {1, 2, 3}, all[3] = {0, 1, 2};
    dev->BeginScene();
    dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, withBad, 4, used, 3, 0);
    dev->EndScene();
    const DWORD a1 = Pixel(400, 305), a2 = Pixel(330, 380);
    dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
    dev->BeginScene();
    dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, own, 3, all, 3, 0);
    dev->EndScene();
    const DWORD b1 = Pixel(400, 305), b2 = Pixel(330, 380);
    CHECK(NearRgb(a1, b1, 8) && NearRgb(a2, b2, 8) && a1 != 0,
          "an indexed draw's unused vertex with a negative rhw changes nothing: 0x%06lx 0x%06lx, drawn without it 0x%06lx 0x%06lx",
          a1, a2, b1, b2);
    // From the middle of a big buffer, its other vertices junk; the triangle's own need fixing up
    // (an rhw of 0, a depth past 1): with the depth test off in a copy or a shader, on by the cut.
    std::vector<Vertex> big(1000, Vertex{-9, 7, 5.0f, -3.0f, 0xFF00FF00});
    own[1].rhw = 0, own[2].z = 1.5f;
    WORD middle[3] = {500, 501, 502};
    std::copy(own, own + 3, big.begin() + 500);
    for (const DWORD zOn : {FALSE, TRUE}) {
        DWORD px[2][2];
        for (int k = 0; k < 2; k++) {
            dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
            dev->SetRenderState(D3DRENDERSTATE_ZENABLE, zOn);
            dev->BeginScene();
            dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, k ? own : big.data(), k ? 3 : 1000,
                                      k ? all : middle, 3, 0);
            dev->EndScene();
            px[k][0] = Pixel(400, 305), px[k][1] = Pixel(330, 380);
        }
        CHECK(NearRgb(px[0][0], px[1][0], 8) && NearRgb(px[0][1], px[1][1], 8) && px[0][0] != 0 && px[0][1] != 0,
              "an indexed draw from the middle of a big buffer (depth test %s): 0x%06lx 0x%06lx, from its own vertices 0x%06lx 0x%06lx",
              zOn ? "on" : "off", px[0][0], px[0][1], px[1][0], px[1][1]);
    }
    dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
}

// Transformed vertices past depth 1 with the depth test on (NFS Porsche Unleashed's
// sky haze, z up to 11): the hardware of the era clamped the depth per pixel and drew
// the whole triangle; Direct3D 9 with clipping cut it where z passed 1.
void D3d7Test::DepthPastOne() {
    dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
    dev->SetRenderState(D3DRENDERSTATE_ZENABLE, TRUE);
    dev->SetRenderState(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
    dev->BeginScene();
    Vertex deep[3] = {{420, 100, 0.5f, 1, 0xFFFFFFFF}, {520, 100, 3.0f, 1, 0xFFFFFFFF}, {420, 140, 0.5f, 1, 0xFFFFFFFF}};
    dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, deep, 3, 0);
    dev->EndScene();
    const DWORD nearPart = Pixel(425, 104), farPart = Pixel(500, 102);
    CHECK(nearPart == 0xFFFFFF && farPart == 0xFFFFFF, "depth past 1 clamped, not clipped: near 0x%06lx, far 0x%06lx", nearPart, farPart);
}

// A 2D triangle (transformed, one depth, the depth test off): with antialiasing and
// antialias2d off, its edge is drawn as without antialiasing (a HUD stays sharp).
void D3d7Test::Edge2d() {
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
            const DWORD g = (Pixel(x, y) >> 8) & 0xFF;
            if (g > 0x10 && g < 0xF0) between2d++;
        }
    CHECK(true, "a 2D triangle's edge: %d pixels in between, %s", between2d, between2d ? "antialiased" : "sharp");
}

// What is drawn with a 16-bit Z buffer attached to the back buffer: W buffering first, where the
// device has it, then Z buffering.
void D3d7Test::DepthBuffer() {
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
    HRESULT hr = dd->CreateSurface(&zd, &zbuf, nullptr);
    if (SUCCEEDED(hr) && zbuf && SUCCEEDED(back->AddAttachedSurface(zbuf))) {
        dev->SetRenderTarget(back, 0);
        D3DDEVICEDESC7 dc = {};
        dev->GetCaps(&dc);
        const bool wcap = (dc.dpcTriCaps.dwRasterCaps & D3DPRASTERCAPS_WBUFFER) != 0;
        FloorCutTwoWays(wcap);
        if (wcap) {
            HugeRhw();
            DepthFill(zbuf);
            TwoDepthBuffers(zd);
            WeaponAndHud();
            WeaponAndHudProjected();
            BothVertexKinds();
        }
        LightsOnFloor();
        LockedDepth(zbuf);
        PastDepthRange(zbuf);
        LabelDepth();
        dev->SetRenderState(D3DRENDERSTATE_ZENABLE, D3DZB_FALSE);
        back->DeleteAttachedSurface(0, zbuf);
        dev->SetRenderTarget(back, 0);
    } else {
        CHECK(false, "a 16-bit Z buffer made (0x%08lx) and attached to the back buffer", hr);
    }
    if (zbuf) zbuf->Release();
}

// W buffering (D3DZB_USEW): a slanted floor drawn twice, first cut into an 8x8 grid
// (red), then as two triangles (green, less-or-equal depth test), its depth linear in
// w as games computed it. A Z buffer interpolates that differently for the two cuts
// (they fight: red shows through); W buffering, the GPU's or dd2d9's emulation, takes
// the depth from 1/w and the green, laid on top without writing depth, covers it all.
void D3d7Test::FloorCutTwoWays(bool wcap) {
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
            if (Pixel(x, y) & 0xFF0000) red++;
    CHECK(true, "coplanar floor cut two ways (%s): %d of 4704 sampled pixels lost to z-fighting",
          wcap ? "W buffering" : "Z buffering", red);
}

// A vertex with a huge rhw (KOF 99 Evolution's low-life warning lines, drawn
// first in the frame with an rhw of 13131952) is the nearest there can be and
// nothing more: what is drawn after keeps its order. A near square (green,
// w 50), then a far one over it (red, w 200): green stays, and the blue one
// with the huge rhw, drawn first, stays in front of both.
void D3d7Test::HugeRhw() {
    dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
    dev->BeginScene();
    Square(400, 200, 420, 220, 0.0f, 13131952.0f, 0xFF0000FF);
    Square(300, 150, 500, 250, 0.98f, 0.02f, 0xFF00FF00);
    Square(300, 150, 500, 250, 0.995f, 0.005f, 0xFFFF0000);
    dev->EndScene();
    const DWORD nearPx = Pixel(350, 180), hugePx = Pixel(410, 210);
    CHECK((nearPx & 0x00FF00) && !(nearPx & 0xFF0000) && (hugePx & 0x0000FF) && !(hugePx & 0xFFFF00),
          "W buffering after a vertex with a huge rhw: the near square 0x%06lx (green), the huge one 0x%06lx (blue)",
          nearPx & 0xFFFFFF, hugePx & 0xFFFFFF);
}

// A depth fill of the Z buffer (DDBLT_DEPTHFILL) starts the depths over as a
// Clear does: a square at w 0.125 (green) drawn after it, though one at w 2 was
// drawn before it, stays in front of one at w 0.25 (red) drawn over it. Also
// with the Z buffer locked after the fill (the fill reaches the GPU another way).
void D3d7Test::DepthFill(IDirectDrawSurface7* zbuf) {
    for (int locked = 0; locked < 2; locked++) {
        dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
        dev->BeginScene();
        Square(300, 150, 340, 190, 0.5f, 0.5f, 0xFF808080);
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
        Square(360, 150, 400, 190, 0.5f, 8.0f, 0xFF00FF00);
        Square(360, 150, 400, 190, 0.5f, 4.0f, 0xFFFF0000);
        dev->EndScene();
        const DWORD px = Pixel(380, 170);
        CHECK(SUCCEEDED(fr) && (px & 0x00FF00) && !(px & 0xFF0000),
              "W buffering after a depth fill%s (0x%08lx): the nearer square stays in front, 0x%06lx (green)",
              locked ? " and a lock of the Z buffer" : "", fr, px & 0xFFFFFF);
    }
}

// Each Z buffer keeps its own depths: a square at w 0.125 (green) on the back
// buffer, a scene on another target with its own Z buffer, then a square at
// w 0.25 (red) over the first: behind it.
void D3d7Test::TwoDepthBuffers(const DDSURFACEDESC2& zd) {
    DDSURFACEDESC2 td = TargetDesc();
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
        Square(300, 150, 340, 190, 0.5f, 8.0f, 0xFF00FF00);
        dev->EndScene();
        sr = dev->SetRenderTarget(rt2, 0);
        if (SUCCEEDED(sr)) {
            D3DVIEWPORT7 small = {0, 0, 64, 64, 0.0f, 1.0f};
            dev->SetViewport(&small);
            dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
            dev->BeginScene();
            Square(0, 0, 64, 64, 0.5f, 0.5f, 0xFF0000FF);
            dev->EndScene();
            dev->SetRenderTarget(back, 0);
            dev->SetViewport(&vp);
            dev->BeginScene();
            Square(300, 150, 340, 190, 0.5f, 4.0f, 0xFFFF0000);
            dev->EndScene();
            px = Pixel(320, 170);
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
void D3d7Test::WeaponAndHud() {
    dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
    dev->BeginScene();
    Square(100, 100, 140, 140, 0.16f, 0.84f, 0xFFFFFF00);
    Square(200, 100, 240, 140, 0.4f, 0.6f, 0xFFFF0000);
    Square(300, 100, 340, 140, 0.0f, 1.2f, 0xFF00FF00);
    Square(200, 100, 240, 140, 0.0f, 1.0f, 0xFF0000FF);
    dev->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, FALSE);
    Square(90, 90, 140, 150, 0.0f, 1.0f, 0xFFFFFFFF);
    Square(300, 90, 350, 150, 0.0f, 1.0f, 0xFFFFFFFF);
    dev->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
    dev->EndScene();
    const DWORD hudFar = Pixel(120, 120), nearer = Pixel(220, 120), hudNear = Pixel(320, 120);
    CHECK((nearer & 0xFFFFFF) == 0x0000FF && (hudFar & 0xFFFFFF) == 0xFFFFFF && (hudNear & 0xFFFFFF) == 0xFFFFFF,
          "W buffering, a weapon nearer than w 1 and a HUD at w 1 after it: a nearer part 0x%06lx (blue), "
          "the HUD over a part drawn first 0x%06lx and over the nearest 0x%06lx (white)",
          nearer & 0xFFFFFF, hudFar & 0xFFFFFF, hudNear & 0xFFFFFF);
}

// WeaponAndHud with a perspective projection set (near plane 1, far 1000), the
// weapon's nearest part (green, w 0.83) drawn first: the projection's near
// plane is the W buffer's near end, so the HUD at w 1 is in front of it, and
// the far part (red, w 1.67) behind the nearer one drawn after it (blue, w 1).
// From the vertices alone the scale would hold the green, and the HUD would
// be behind it.
void D3d7Test::WeaponAndHudProjected() {
    D3DMATRIX keepP, nearOne = {};
    dev->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &keepP);
    nearOne._11 = nearOne._22 = 1.0f;
    nearOne._33 = 1000.0f / 999.0f;
    nearOne._34 = 1.0f;
    nearOne._43 = -1000.0f / 999.0f;
    dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &nearOne);
    dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
    dev->BeginScene();
    Square(300, 100, 340, 140, 0.0f, 1.2f, 0xFF00FF00);
    Square(200, 100, 240, 140, 0.4f, 0.6f, 0xFFFF0000);
    Square(200, 100, 240, 140, 0.0f, 1.0f, 0xFF0000FF);
    dev->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, FALSE);
    Square(300, 90, 350, 150, 0.0f, 1.0f, 0xFFFFFFFF);
    dev->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
    dev->EndScene();
    dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &keepP);
    const DWORD nearer2 = Pixel(220, 120), hudNear2 = Pixel(320, 120);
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
void D3d7Test::BothVertexKinds() {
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
    Square(cx - 60, cy - 20, cx - 20, cy + 20, 0.5f, 1.0f / 50, 0xFF00FF00);
    Square(cx + 20, cy - 20, cx + 60, cy + 20, 0.5f, 1.0f / 200, 0xFFFF0000);
    Square(cx - 10, cy + 40, cx + 10, cy + 60, 0.0f, 13131952.0f, 0xFFFFFFFF);
    dev->EndScene();
    const DWORD wallPx = Pixel(int(cx), int(cy)), frontPx = Pixel(int(cx) - 40, int(cy)),
                behindPx = Pixel(int(cx) + 40, int(cy)), hugePx2 = Pixel(int(cx), int(cy) + 50);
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
void D3d7Test::LightsOnFloor() {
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
            if ((Pixel(x, y) & 0xFFFF) != 0xFFFF) red2++;
    CHECK(true, "two lights added on a floor cut differently (Z buffering): %d of 4704 sampled pixels lost to z-fighting", red2);
}

// The Z buffer read and written through DirectDraw in small locks (a lens flare's
// occlusion test; dd2d9 reads back only the rectangle then) and in a whole one,
// and drawing against what was written. Where DirectDraw can't reach the GPU's Z
// buffer (zaccess=off; antialiasing on a GPU without RESZ, where the first lock
// turns it off and the depth drawn before is lost) the CPU copy is what DirectDraw
// itself wrote: noted only.
void D3d7Test::LockedDepth(IDirectDrawSurface7* zbuf) {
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
    const bool readable = DepthReadable();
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
    const DWORD blocked = Pixel(504, 304), passed = Pixel(520, 320);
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
void D3d7Test::PastDepthRange(IDirectDrawSurface7* zbuf) {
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
    const bool readable = DepthReadable();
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
void D3d7Test::LabelDepth() {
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
    const DWORD onLabel = Pixel(560, 120), beside = Pixel(530, 120);
    CHECK(onLabel == 0xFFFFFF && (beside >> 16) >= 0x70 && (beside & 0xFFFF) == 0,
          "2D label writing depth, translucent panel behind: label 0x%06lx (white), panel 0x%06lx", onLabel, beside);
}

// 2D over 3D every frame (NFS Porsche Unleashed's loading screen): drawn, flipped, the
// back buffer locked. The lock finds the frame drawn into that buffer, and a clear
// between the Flip and the lock.
void D3d7Test::LockedAfterFlip() {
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
        const DWORD p = Pixel(50, 50);
        sprintf(seen + strlen(seen), "%06lx ", p);
        if (f && p != want) wrong++;
    }
    CHECK(wrong == 0, "back buffer locked after every flip: %d of 5 frames wrong (%s)", wrong, seen);
}

// The game's own frames: a triangle turning, 2D on top of it (g_hud), flipped.
void D3d7Test::Frames() {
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
}

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR cmd, int) {
    g_out = OpenResults("d3d7test.txt", "a");
    int w = 640, h = 480, bpp = 32;
    sscanf(cmd, "%d %d %d", &w, &h, &bpp);
    g_hud = !strstr(cmd, "3d");  // "3d": no 2D on top (the frames are presented from the GPU)
    g_gamma = strstr(cmd, "gamma") != nullptr;
    fprintf(g_out, "== d3d7test %dx%dx%d\n", w, h, bpp);
    D3d7Test test = {w, h, bpp};
    int r = test.Run();
    CloseResults(g_out, g_fail);
    return r | (g_fail ? 2 : 0);
}
