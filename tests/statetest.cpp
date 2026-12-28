// statetest: state that outlives what set it, or is dropped too soon: small sequences of calls,
// each read back from a render target or asked of DirectDraw.
//
// - Direct3D 7: a device's lights and the next device; TEXTUREFACTOR changed before a draw
//   without a pixel shader; table fog from w, then from z; a Z buffer larger than a target
//   cleared with it.
// - Direct3D 7: a texture's smaller level written again, and not its first.
// - Direct3D 6: ProcessVertices again into an optimized vertex buffer.
// - Direct3D 1: one TRIANGLE instruction over the vertices of two PROCESSVERTICES, the world
//   matrix changed between them.
// - DirectDraw: GetClipList in a display mode shown scaled (run with display=borderless), a Blt
//   onto a YUV surface clipped away, a back buffer count past reason.
//
// The colours expected are worked out from Direct3D's formulas, not measured on XP.
#define INITGUID
#include "testutil_dd.h"

#include <d3d.h>

#include <vector>

namespace {

HWND g_hwnd;

D3DMATRIX Moved(float x) {
    D3DMATRIX m = {};
    m._11 = m._22 = m._33 = m._44 = 1.0f;
    m._41 = x;
    return m;
}

IDirectDrawSurface7* Target(IDirectDraw7* dd, int size, DWORD caps = DDSCAPS_OFFSCREENPLAIN, int zBits = 0) {
    DDSURFACEDESC2 sd = {};
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    sd.ddsCaps.dwCaps = caps | (zBits ? 0 : DDSCAPS_3DDEVICE) | DDSCAPS_VIDEOMEMORY;
    sd.dwWidth = sd.dwHeight = DWORD(size);
    SetFormat(&sd.ddpfPixelFormat, 32);
    if (zBits) {
        sd.ddpfPixelFormat = {};
        sd.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
        sd.ddpfPixelFormat.dwFlags = DDPF_ZBUFFER;
        sd.ddpfPixelFormat.dwZBufferBitDepth = DWORD(zBits);
        sd.ddpfPixelFormat.dwZBitMask = 0xFFFF;
    }
    IDirectDrawSurface7* s = nullptr;
    dd->CreateSurface(&sd, &s, nullptr);
    return s;
}

template <class S, class D> DWORD PixelOf(S* s, D d, int x, int y) {
    d.dwSize = sizeof(d);
    if (!s || FAILED(s->Lock(nullptr, &d, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) return 0xBAD0BAD;
    const DWORD c = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(d.lpSurface) + y * d.lPitch)[x] & 0xFFFFFF;
    s->Unlock(nullptr);
    return c;
}
DWORD Pixel(IDirectDrawSurface7* s, int x, int y) { return PixelOf(s, DDSURFACEDESC2{}, x, y); }

// A transformed quad over x0..x1 and the target's height.
void Quad(IDirect3DDevice7* dev, float x0, float x1, float h, float z, float rhw, DWORD color) {
    const Vertex v[4] = {{x0, 0, z, rhw, color}, {x1, 0, z, rhw, color}, {x0, h, z, rhw, color}, {x1, h, z, rhw, color}};
    dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, const_cast<Vertex*>(v), 4, 0);
}

IDirect3DDevice7* Device(IDirect3D7* d3d, IDirectDrawSurface7* rt, DWORD size) {
    IDirect3DDevice7* dev = nullptr;
    if (FAILED(d3d->CreateDevice(IID_IDirect3DTnLHalDevice, rt, &dev))) d3d->CreateDevice(IID_IDirect3DHALDevice, rt, &dev);
    if (!dev) return nullptr;
    D3DVIEWPORT7 vp = {0, 0, size, size, 0.0f, 1.0f};
    dev->SetViewport(&vp);
    dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    return dev;
}

DWORD F(float f) {
    DWORD d;
    memcpy(&d, &f, 4);
    return d;
}

void Lights(IDirect3D7* d3d, IDirectDrawSurface7* rt) {
    auto light = [](IDirect3DDevice7* dev, DWORD i, float r, float b) {
        D3DLIGHT7 l = {};
        l.dltType = D3DLIGHT_DIRECTIONAL;
        l.dcvDiffuse = {{r}, {0}, {b}, {1}};
        l.dvDirection = {{0}, {0}, {1}};
        dev->SetLight(i, &l);
        dev->LightEnable(i, TRUE);
    };
    auto draw = [&](IDirect3DDevice7* dev) {
        D3DMATERIAL7 m = {};
        m.dcvDiffuse = {{1}, {1}, {1}, {1}};
        dev->SetMaterial(&m);
        const D3DVERTEX v[4] = {{{-1}, {1}, {0.5f}, {0}, {0}, {-1}, {0}, {0}},
                                {{1}, {1}, {0.5f}, {0}, {0}, {-1}, {0}, {0}},
                                {{-1}, {-1}, {0.5f}, {0}, {0}, {-1}, {0}, {0}},
                                {{1}, {-1}, {0.5f}, {0}, {0}, {-1}, {0}, {0}}};
        dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
        dev->BeginScene();
        dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_VERTEX, const_cast<D3DVERTEX*>(v), 4, 0);
        dev->EndScene();
    };
    IDirect3DDevice7* a = Device(d3d, rt, 64);
    if (!a) return;
    light(a, 0, 0, 1);
    light(a, 1, 1, 0);
    draw(a);
    const DWORD both = Pixel(rt, 32, 32);
    a->Release();
    IDirect3DDevice7* b = Device(d3d, rt, 64);
    light(b, 0, 0, 1);
    draw(b);
    const DWORD one = Pixel(rt, 32, 32);
    b->Release();
    CHECK(both == 0xFF00FF && one == 0x0000FF,
          "lights: a device with a blue and a red one 0x%06lx, the next with the blue one alone 0x%06lx", both, one);
}

void Constants(IDirect3D7* d3d, IDirectDrawSurface7* rt) {
    IDirect3DDevice7* dev = Device(d3d, rt, 64);
    if (!dev) return;
    dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
    dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
    dev->SetRenderState(D3DRENDERSTATE_FOGENABLE, TRUE);
    dev->SetRenderState(D3DRENDERSTATE_FOGVERTEXMODE, D3DFOG_LINEAR);
    dev->SetRenderState(D3DRENDERSTATE_FOGSTART, F(1000.0f));
    dev->SetRenderState(D3DRENDERSTATE_FOGEND, F(2000.0f));
    // Transformed, its depth past 1 (put right by dd2d9's vertex shader), no fog in its specular.
    struct Fogless {
        float x, y, z, rhw;
        DWORD color, specular;
    };
    auto transformed = [&] {
        const Fogless v[4] = {{0, 0, 2, 1, 0, 0xFF000000}, {32, 0, 2, 1, 0, 0xFF000000}, {0, 64, 2, 1, 0, 0xFF000000}, {32, 64, 2, 1, 0, 0xFF000000}};
        dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR, const_cast<Fogless*>(v), 4, 0);
    };
    const D3DLVERTEX u[4] = {{{0.0f}, {1}, {0.5f}, 0, {0}, {0}, {0}, {0}},
                             {{1.0f}, {1}, {0.5f}, 0, {0}, {0}, {0}, {0}},
                             {{0.0f}, {-1}, {0.5f}, 0, {0}, {0}, {0}, {0}},
                             {{1.0f}, {-1}, {0.5f}, 0, {0}, {0}, {0}, {0}}};
    dev->BeginScene();
    dev->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFF0000);
    transformed();
    dev->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFF00FF00);
    dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_LVERTEX, const_cast<D3DLVERTEX*>(u), 4, 0);  // (vertex fog: the fixed pipeline)
    transformed();
    dev->EndScene();
    const DWORD left = Pixel(rt, 10, 32), right = Pixel(rt, 50, 32);
    dev->Release();
    CHECK(left == 0x00FF00 && right == 0x00FF00,
          "TEXTUREFACTOR made green before a draw with vertex fog: that draw 0x%06lx, a transformed one after it 0x%06lx", right, left);
}

// Linear table fog from 0.2 to 0.9 over a transformed quad of z 0.5 (4/7) and w 100 (all fog).
void LinearFogQuad(IDirect3DDevice7* dev) {
    dev->SetRenderState(D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_LINEAR);
    dev->SetRenderState(D3DRENDERSTATE_FOGTABLESTART, F(0.2f));
    dev->SetRenderState(D3DRENDERSTATE_FOGTABLEEND, F(0.9f));
    Quad(dev, 32, 64, 64, 0.5f, 0.01f, 0xFFFFFFFF);
}

void Fog(IDirect3D7* d3d, IDirectDrawSurface7* rt) {
    auto device = [&] {
        IDirect3DDevice7* dev = Device(d3d, rt, 64);
        if (!dev) return dev;
        dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_FOGENABLE, TRUE);
        dev->SetRenderState(D3DRENDERSTATE_FOGCOLOR, 0);
        return dev;
    };
    // (With gpups=off the fog is Direct3D 9's own, and DXVK's takes it from w on transformed
    // vertices, whatever the projection: seen on a device that has drawn nothing else.)
    char ps[8];
    GetPrivateProfileStringA("dd2d9", "gpups", "on", ps, sizeof(ps), ".\\dd2d9.ini");
    IDirect3DDevice7* dev = device();
    if (!dev) return;
    dev->BeginScene();
    LinearFogQuad(dev);
    dev->EndScene();
    const bool fromW = !strcmp(ps, "off") && Pixel(rt, 50, 32) == 0;
    dev->Release();
    if (fromW) fprintf(g_out, "SKIP table fog from z on transformed vertices: this Direct3D 9 takes it from w (gpups=off)\n");
    dev = device();
    dev->SetRenderState(D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_EXP);
    dev->SetRenderState(D3DRENDERSTATE_FOGTABLEDENSITY, F(0.005f));
    dev->BeginScene();
    Quad(dev, 0, 32, 64, 0.5f, 0.01f, 0xFFFFFFFF);  // (w 100: e^-0.5)
    LinearFogQuad(dev);
    dev->EndScene();
    const DWORD w = Pixel(rt, 10, 32), z = Pixel(rt, 50, 32);
    dev->Release();
    // (Intel's Windows driver the other way round: from z for both, e^-0.0025 here.)
    if (!strcmp(ps, "off") && NearRgb(w, 0xFEFEFE, 1))
        fprintf(g_out, "SKIP table fog from w on transformed vertices: this Direct3D 9 takes it from z (gpups=off)\n");
    CHECK((NearRgb(w, 0x9B9B9B, 2) || (!strcmp(ps, "off") && NearRgb(w, 0xFEFEFE, 1))) && NearRgb(z, fromW ? 0 : 0x929292, 2),
          "table fog, transformed vertices: EXP of density 0.005 at w 100 0x%06lx (0x9b9b9b), then linear 0.2 to 0.9 at z 0.5 0x%06lx (0x%06x)", w, z,
          fromW ? 0 : 0x929292);
}

void LargeZ(IDirectDraw7* dd, IDirect3D7* d3d) {
    IDirectDrawSurface7 *big = Target(dd, 128), *small = Target(dd, 64, DDSCAPS_TEXTURE), *z = Target(dd, 128, DDSCAPS_ZBUFFER, 16);
    HRESULT hr = big && small && z ? big->AddAttachedSurface(z) : E_FAIL;
    IDirect3DDevice7* dev = SUCCEEDED(hr) ? Device(d3d, big, 128) : nullptr;
    if (!dev) {
        CHECK(false, "a target of 128x128 with its Z buffer (0x%08lx)", hr);
    } else {
        dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
        dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dwFillDepth = 0x4000;
        z->Blt(nullptr, nullptr, nullptr, DDBLT_DEPTHFILL | DDBLT_WAIT, &fx);
        hr = small->AddAttachedSurface(z);
        const HRESULT set = dev->SetRenderTarget(small, 0);
        D3DVIEWPORT7 vp = {0, 0, 64, 64, 0.0f, 1.0f};
        dev->SetViewport(&vp);
        dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
        dev->SetRenderTarget(big, 0);
        vp.dwWidth = vp.dwHeight = 128;
        dev->SetViewport(&vp);
        dev->BeginScene();
        Quad(dev, 0, 128, 128, 0.5f, 1.0f, 0xFFFFFFFF);
        dev->EndScene();
        const DWORD in = Pixel(big, 20, 20), out = Pixel(big, 100, 100);
        if (FAILED(hr) || FAILED(set)) fprintf(g_out, "SKIP the Z buffer on a smaller texture (0x%08lx, 0x%08lx)\n", hr, set);
        else CHECK(in == 0xFFFFFF && out == 0, "a Z buffer filled with 0.25, cleared to 1 through a smaller target: a quad at 0.5 "
                   "within that 0x%06lx (shown), outside it 0x%06lx (hidden)", in, out);
        dev->Release();
    }
    if (small && z) small->DeleteAttachedSurface(0, z);
    for (auto* s : {big, small, z})
        if (s) s->Release();
}

// Two levels, 64x64 and 32x32, drawn at the second's size: that level written again alone.
void SmallerLevel(IDirectDraw7* dd, IDirect3D7* d3d, IDirectDrawSurface7* rt) {
    DDSURFACEDESC2 sd = {};
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | DDSD_MIPMAPCOUNT;
    sd.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_COMPLEX | DDSCAPS_MIPMAP;
    sd.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
    sd.dwWidth = sd.dwHeight = 64;
    sd.dwMipMapCount = 2;
    SetFormat(&sd.ddpfPixelFormat, 32);
    IDirectDrawSurface7 *top = nullptr, *small = nullptr;
    HRESULT hr = dd->CreateSurface(&sd, &top, nullptr);
    DDSCAPS2 caps = {};
    caps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_MIPMAP;
    if (SUCCEEDED(hr)) hr = top->GetAttachedSurface(&caps, &small);
    IDirect3DDevice7* dev = SUCCEEDED(hr) ? Device(d3d, rt, 64) : nullptr;
    DWORD seen[2] = {0xBAD, 0xBAD};
    if (dev) {
        auto fill = [](IDirectDrawSurface7* s, DWORD color) {
            DDBLTFX fx = {};
            fx.dwSize = sizeof(fx);
            fx.dwFillColor = color;
            s->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        };
        struct Textured {
            float x, y, z, rhw;
            DWORD color;
            float u, v;
        };
        const Textured v[4] = {{0, 0, 0.5f, 1, 0xFFFFFFFF, 0, 0}, {32, 0, 0.5f, 1, 0xFFFFFFFF, 1, 0},
                               {0, 32, 0.5f, 1, 0xFFFFFFFF, 0, 1}, {32, 32, 0.5f, 1, 0xFFFFFFFF, 1, 1}};
        fill(top, 0x000000FF);
        dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
        dev->SetTexture(0, top);
        dev->SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTFP_POINT);
        for (int k = 0; k < 2; k++) {
            fill(small, k ? 0x0000FF00 : 0x00FF0000);
            dev->BeginScene();
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, const_cast<Textured*>(v), 4, 0);
            dev->EndScene();
            seen[k] = Pixel(rt, 16, 16);
        }
        dev->SetTexture(0, nullptr);
        dev->Release();
    }
    CHECK(seen[0] == 0xFF0000 && seen[1] == 0x00FF00,
          "a texture's second level drawn (0x%08lx): 0x%06lx (red), written again alone 0x%06lx (green)", hr, seen[0], seen[1]);
    if (small) small->Release();
    if (top) top->Release();
}

void VertexBuffer(IDirectDraw* dd1) {
    IDirectDraw4* dd = nullptr;
    IDirect3D3* d3d = nullptr;
    IDirect3DDevice3* dev = nullptr;
    IDirect3DViewport3* vp = nullptr;
    IDirect3DVertexBuffer *src = nullptr, *dst = nullptr;
    IDirectDrawSurface4* rt = nullptr;
    DDSURFACEDESC2 sd = {};
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
    sd.dwWidth = sd.dwHeight = 64;
    SetFormat(&sd.ddpfPixelFormat, 32);
    HRESULT hr = dd1->QueryInterface(IID_IDirectDraw4, reinterpret_cast<void**>(&dd));
    if (SUCCEEDED(hr)) hr = dd->CreateSurface(&sd, &rt, nullptr);
    if (SUCCEEDED(hr)) hr = dd->QueryInterface(IID_IDirect3D3, reinterpret_cast<void**>(&d3d));
    if (SUCCEEDED(hr)) hr = d3d->CreateDevice(IID_IDirect3DHALDevice, rt, &dev, nullptr);
    if (SUCCEEDED(hr)) hr = d3d->CreateViewport(&vp, nullptr);
    if (SUCCEEDED(hr)) hr = dev->AddViewport(vp);
    D3DVIEWPORT2 v2 = {sizeof(v2), 0, 0, 64, 64, -1, 1, 2, 2, 0, 1};
    if (SUCCEEDED(hr)) hr = vp->SetViewport2(&v2);
    if (SUCCEEDED(hr)) hr = dev->SetCurrentViewport(vp);
    D3DVERTEXBUFFERDESC in = {sizeof(in), 0, D3DFVF_LVERTEX, 4}, out = {sizeof(out), 0, D3DFVF_TLVERTEX, 4};
    if (SUCCEEDED(hr)) hr = d3d->CreateVertexBuffer(&in, &src, 0, nullptr);
    if (SUCCEEDED(hr)) hr = d3d->CreateVertexBuffer(&out, &dst, 0, nullptr);
    void* p = nullptr;
    if (SUCCEEDED(hr)) hr = src->Lock(DDLOCK_WAIT, &p, nullptr);
    DWORD seen[2] = {0xBAD, 0xBAD};
    if (SUCCEEDED(hr)) {
        auto at = [](float x, float y) { return D3DLVERTEX{{x}, {y}, {0.5f}, 0, {0xFFFFFFFF}, {0}, {0}, {0}}; };
        const D3DLVERTEX v[4] = {at(-1, 1), at(0, 1), at(-1, -1), at(0, -1)};  // the left half
        memcpy(p, v, sizeof(v));
        src->Unlock();
        hr = dst->Optimize(dev, 0);
        dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
        for (int k = 0; k < 2; k++) {
            D3DMATRIX w = Moved(float(k));  // (then the right one)
            D3DRECT all = {{0}, {0}, {64}, {64}};
            vp->Clear2(1, &all, D3DCLEAR_TARGET, 0, 1.0f, 0);
            dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &w);
            dev->BeginScene();
            dst->ProcessVertices(D3DVOP_TRANSFORM, 0, 4, src, 0, dev, 0);
            dev->DrawPrimitiveVB(D3DPT_TRIANGLESTRIP, dst, 0, 4, 0);
            dev->EndScene();
            seen[k] = PixelOf(rt, DDSURFACEDESC2{}, k ? 48 : 16, 32);
        }
    }
    CHECK(SUCCEEDED(hr) && seen[0] == 0xFFFFFF && seen[1] == 0xFFFFFF,
          "ProcessVertices into an optimized vertex buffer (0x%08lx): drawn 0x%06lx, processed again with another world and drawn 0x%06lx",
          hr, seen[0], seen[1]);
    if (dst) dst->Release();
    if (src) src->Release();
    if (vp) vp->Release();
    if (dev) dev->Release();
    if (d3d) d3d->Release();
    if (rt) rt->Release();
    if (dd) dd->Release();
}

void Execute(IDirectDraw* dd) {
    IDirect3D* d3d = nullptr;
    IDirect3DDevice* dev = nullptr;
    IDirect3DViewport* vp = nullptr;
    IDirect3DExecuteBuffer* eb = nullptr;
    IDirectDrawSurface* rt = nullptr;
    DDSURFACEDESC sd = {};
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
    sd.dwWidth = sd.dwHeight = 64;
    SetFormat(&sd.ddpfPixelFormat, 32);
    HRESULT hr = dd->CreateSurface(&sd, &rt, nullptr);
    if (SUCCEEDED(hr)) hr = dd->QueryInterface(IID_IDirect3D, reinterpret_cast<void**>(&d3d));
    if (SUCCEEDED(hr)) hr = rt->QueryInterface(IID_IDirect3DHALDevice, reinterpret_cast<void**>(&dev));
    if (SUCCEEDED(hr)) hr = d3d->CreateViewport(&vp, nullptr);
    if (SUCCEEDED(hr)) hr = dev->AddViewport(vp);
    D3DVIEWPORT v1 = {sizeof(v1), 0, 0, 64, 64, 32, 32, 1, 1, 0, 1};
    if (SUCCEEDED(hr)) hr = vp->SetViewport(&v1);
    D3DMATRIXHANDLE world = 0, moved = 0, id = 0;
    D3DMATRIX still = Moved(0), move = Moved(1);
    if (SUCCEEDED(hr)) {
        dev->CreateMatrix(&world), dev->CreateMatrix(&moved), dev->CreateMatrix(&id);
        dev->SetMatrix(world, &still), dev->SetMatrix(moved, &move), dev->SetMatrix(id, &still);
    }
    D3DEXECUTEBUFFERDESC ed = {sizeof(ed), D3DDEB_BUFSIZE, 0, 2048, nullptr};
    if (SUCCEEDED(hr)) hr = dev->CreateExecuteBuffer(&ed, &eb, nullptr);
    if (SUCCEEDED(hr)) hr = eb->Lock(&ed);
    DWORD left = 0xBAD, right = 0xBAD;
    if (SUCCEEDED(hr)) {
        BYTE* const base = static_cast<BYTE*>(ed.lpData);
        auto at = [](float x, float y, DWORD c) { return D3DLVERTEX{{x}, {y}, {0.5f}, 0, {c}, {0}, {0}, {0}}; };
        // Two quads at the left half: a green one, and a blue one the moved world puts at the right.
        const D3DLVERTEX v[8] = {at(-1, 1, 0xFF00FF00), at(0, 1, 0xFF00FF00), at(-1, -1, 0xFF00FF00), at(0, -1, 0xFF00FF00),
                                 at(-1, 1, 0xFF0000FF), at(0, 1, 0xFF0000FF), at(-1, -1, 0xFF0000FF), at(0, -1, 0xFF0000FF)};
        memcpy(base, v, sizeof(v));
        BYTE* p = base + sizeof(v);
        auto put = [&](const void* rec, size_t n) {
            memcpy(p, rec, n);
            p += n;
        };
        auto ins = [&](BYTE op, BYTE size, WORD count) {
            const D3DINSTRUCTION i = {op, size, count};
            put(&i, sizeof(i));
        };
        auto state = [&](DWORD type, DWORD arg) {
            D3DSTATE s = {};
            s.drstRenderStateType = D3DRENDERSTATETYPE(type);
            s.dwArg[0] = arg;
            put(&s, sizeof(s));
        };
        auto process = [&](WORD first) {
            const D3DPROCESSVERTICES pv = {D3DPROCESSVERTICES_TRANSFORM, first, first, 4, 0};
            ins(D3DOP_PROCESSVERTICES, sizeof(pv), 1);
            put(&pv, sizeof(pv));
        };
        ins(D3DOP_STATERENDER, sizeof(D3DSTATE), 3);
        state(D3DRENDERSTATE_ZENABLE, FALSE);
        state(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        state(D3DRENDERSTATE_SHADEMODE, D3DSHADE_GOURAUD);
        ins(D3DOP_STATETRANSFORM, sizeof(D3DSTATE), 3);
        state(D3DTRANSFORMSTATE_WORLD, world);
        state(D3DTRANSFORMSTATE_VIEW, id);
        state(D3DTRANSFORMSTATE_PROJECTION, id);
        process(0);
        ins(D3DOP_STATETRANSFORM, sizeof(D3DSTATE), 1);
        state(D3DTRANSFORMSTATE_WORLD, moved);
        process(4);
        ins(D3DOP_TRIANGLE, sizeof(D3DTRIANGLE), 4);
        for (WORD f : {WORD(0), WORD(4)})
            for (WORD k = 0; k < 2; k++) {
                D3DTRIANGLE t = {};
                t.v1 = WORD(f + 2 * k), t.v2 = WORD(f + 1), t.v3 = WORD(f + 2 + k), t.wFlags = D3DTRIFLAG_EDGEENABLETRIANGLE;
                put(&t, sizeof(t));
            }
        ins(D3DOP_EXIT, 0, 0);
        eb->Unlock();
        D3DEXECUTEDATA xd = {};
        xd.dwSize = sizeof(xd);
        xd.dwVertexCount = 8;
        xd.dwInstructionOffset = sizeof(v);
        xd.dwInstructionLength = DWORD(p - base) - DWORD(sizeof(v));
        eb->SetExecuteData(&xd);
        DDBLTFX black = {};
        black.dwSize = sizeof(black);
        rt->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &black);
        dev->BeginScene();
        hr = dev->Execute(eb, vp, D3DEXECUTE_CLIPPED);
        dev->EndScene();
        left = PixelOf(rt, DDSURFACEDESC{}, 16, 32), right = PixelOf(rt, DDSURFACEDESC{}, 48, 32);
    }
    CHECK(SUCCEEDED(hr) && left == 0x00FF00 && right == 0x0000FF,
          "one TRIANGLE instruction over two objects, each with its world matrix (0x%08lx): the first 0x%06lx (green, left), the "
          "second 0x%06lx (blue, right)", hr, left, right);
    if (eb) eb->Release();
    if (vp) vp->Release();
    if (dev) dev->Release();
    if (d3d) d3d->Release();
    if (rt) rt->Release();
}

void ClippedAway(IDirectDraw7* dd) {
    auto surface = [&](bool yuv) {
        DDSURFACEDESC2 sd = {};
        sd.dwSize = sizeof(sd);
        sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | (yuv ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
        sd.dwWidth = 16, sd.dwHeight = 4;
        SetFormat(&sd.ddpfPixelFormat, 32);
        if (yuv) {
            sd.ddpfPixelFormat = {};
            sd.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
            sd.ddpfPixelFormat.dwFlags = DDPF_FOURCC;
            sd.ddpfPixelFormat.dwFourCC = MAKEFOURCC('U', 'Y', 'V', 'Y');
        }
        IDirectDrawSurface7* s = nullptr;
        dd->CreateSurface(&sd, &s, nullptr);
        return s;
    };
    IDirectDrawSurface7 *dst = surface(true), *src = surface(false);
    IDirectDrawClipper* clip = nullptr;
    dd->CreateClipper(0, &clip, nullptr);
    BYTE before[128], after[128] = {};
    unsigned seed = 1;
    for (BYTE& b : before) b = BYTE((seed = seed * 1103515245u + 12345u) >> 16);
    auto bytes = [&](BYTE* m, bool write) {
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        if (FAILED(dst->Lock(nullptr, &d, DDLOCK_WAIT, nullptr))) return;
        for (int y = 0; y < 4; y++) {
            BYTE* const row = static_cast<BYTE*>(d.lpSurface) + y * d.lPitch;
            if (write) memcpy(row, m + y * 32, 32);
            else memcpy(m + y * 32, row, 32);
        }
        dst->Unlock(nullptr);
    };
    // (Left of the surface: nothing. Then its first four pixels, on every row.)
    for (int part = 0; part < 2 && dst && src && clip; part++) {
        struct {
            RGNDATAHEADER h;
            RECT r;
        } list = {{sizeof(RGNDATAHEADER), RDH_RECTANGLES, 1, sizeof(RECT), {}}, {-8, 0, part ? 4 : -4, 4}};
        list.h.rcBound = list.r;
        clip->SetClipList(reinterpret_cast<RGNDATA*>(&list), 0);
        dst->SetClipper(clip);
        bytes(before, true);
        const HRESULT hr = dst->Blt(nullptr, src, nullptr, DDBLT_WAIT, nullptr);
        bytes(after, false);
        bool kept = true, drawn = true;
        for (int i = 0; i < 128; i++) {
            if (part && i % 32 < 8) drawn &= after[i] == (i & 1 ? 16 : 128);  // (the source: black)
            else kept &= before[i] == after[i];
        }
        CHECK(SUCCEEDED(hr) && kept && drawn, "a Blt onto a UYVY surface, clipped to %s (0x%08lx): the other pixels as they were",
              part ? "its first four columns" : "nothing", hr);
    }
    if (dst) dst->Release();
    if (src) src->Release();
    if (clip) clip->Release();
}

void Exclusive() {
    IDirectDraw* dd = nullptr;
    if (FAILED(DirectDrawCreate(nullptr, &dd, nullptr))) return;
    dd->SetCooperativeLevel(g_hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    HRESULT hr = dd->SetDisplayMode(640, 480, 8);
    DDSURFACEDESC sd = {};
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
    sd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX;
    IDirectDrawSurface* s = nullptr;
    sd.dwBackBufferCount = 1;
    if (SUCCEEDED(hr)) hr = dd->CreateSurface(&sd, &s, nullptr);
    Pump();

    IDirectDrawClipper* clip = nullptr;
    dd->CreateClipper(0, &clip, nullptr);
    struct {
        RGNDATAHEADER h;
        RECT r[16];
    } list = {};
    DWORD size = sizeof(list);
    HRESULT cr = E_FAIL;
    if (clip && SUCCEEDED(clip->SetHWnd(0, g_hwnd))) cr = clip->GetClipList(nullptr, reinterpret_cast<RGNDATA*>(&list), &size);
    const RECT& b = list.h.rcBound;
    CHECK(SUCCEEDED(cr) && !b.left && !b.top && b.right == 640 && b.bottom == 480,
          "GetClipList of the window in a mode of 640x480 on a screen of another size (0x%08lx): %ld,%ld to %ld,%ld", cr, b.left, b.top, b.right, b.bottom);
    if (clip) clip->Release();

    if (s) s->Release();
    dd->Release();
}

void ManyBackBuffers() {
    IDirectDraw* dd = nullptr;
    if (FAILED(DirectDrawCreate(nullptr, &dd, nullptr))) return;
    dd->SetCooperativeLevel(g_hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    HRESULT hr[2];
    for (int k = 0; k < 2; k++) {
        DDSURFACEDESC sd = {};
        sd.dwSize = sizeof(sd);
        sd.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
        sd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX;
        sd.dwBackBufferCount = k ? 0xFFFFFFFF : 0x7FFFFFFF;
        IDirectDrawSurface* s = nullptr;
        hr[k] = dd->CreateSurface(&sd, &s, nullptr);
        if (s) s->Release();
    }
    CHECK(FAILED(hr[0]) && FAILED(hr[1]), "0x7fffffff and 0xffffffff back buffers refused (0x%08lx, 0x%08lx)", hr[0], hr[1]);
    dd->Release();
}

}  // namespace

int main() {
    g_out = OpenResults("statetest.txt", "w");
    if (!g_out) return 1;
    g_hwnd = CreateTestWindow("statetest", "statetest", PlainWndProc, nullptr, WS_POPUP | WS_VISIBLE, 0, 0, 320, 240);
    IDirectDraw7* dd = nullptr;
    IDirectDraw* dd1 = nullptr;
    IDirect3D7* d3d = nullptr;
    HRESULT hr = DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    if (SUCCEEDED(hr)) hr = dd->SetCooperativeLevel(g_hwnd, DDSCL_NORMAL);
    if (SUCCEEDED(hr)) hr = dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
    IDirectDrawSurface7* rt = dd ? Target(dd, 64) : nullptr;
    CHECK(SUCCEEDED(hr) && rt, "DirectDraw 7, Direct3D 7 and a target (0x%08lx)", hr);
    if (SUCCEEDED(hr) && rt) {
        Lights(d3d, rt);
        Constants(d3d, rt);
        Fog(d3d, rt);
        LargeZ(dd, d3d);
        SmallerLevel(dd, d3d, rt);
        ClippedAway(dd);
    }
    if (rt) rt->Release();
    if (d3d) d3d->Release();
    if (dd) dd->Release();
    if (SUCCEEDED(DirectDrawCreate(nullptr, &dd1, nullptr))) {
        dd1->SetCooperativeLevel(g_hwnd, DDSCL_NORMAL);
        VertexBuffer(dd1);
        Execute(dd1);
        dd1->Release();
    }
    Exclusive();
    ManyBackBuffers();
    DestroyWindow(g_hwnd);
    CloseResults(g_out, g_fail);
    return g_fail ? 1 : 0;
}
