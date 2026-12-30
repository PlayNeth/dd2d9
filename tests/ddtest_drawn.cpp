// ddtest: what Direct3D draws, held against Windows XP SP3's own RGB device (fmtprobe's sections
// 40 to 44, in VirtualBox; Windows 98 with DirectX 8.1 gave the same but where said).
#include "ddtest.h"

#include <string>

namespace {

DWORD PixelOf(IDirectDrawSurface7* s, int x, int y) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    DWORD c = 0xBAD00BAD;
    if (SUCCEEDED(s->Lock(nullptr, &d, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
        c = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(d.lpSurface) + y * d.lPitch)[x];
        s->Unlock(nullptr);
    }
    return c;
}

// A 128x128 target of 8-8-8 in 32 bits, without a Z buffer, and a Direct3D 7 device on it.
struct Drawing {
    HWND hwnd = nullptr;
    IDirectDraw7* dd = nullptr;
    IDirectDrawSurface7* rt = nullptr;
    IDirect3D7* d3d = nullptr;
    IDirect3DDevice7* dev = nullptr;

    bool Open(const char* what) {
        hwnd = MakeWindow(WS_OVERLAPPEDWINDOW, 320, 240);
        HRESULT hr = DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
        if (SUCCEEDED(hr)) hr = dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
        d.dwWidth = d.dwHeight = 128;
        SetFormat(&d.ddpfPixelFormat, 32);
        if (SUCCEEDED(hr)) hr = dd->CreateSurface(&d, &rt, nullptr);
        if (SUCCEEDED(hr)) hr = dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
        if (SUCCEEDED(hr)) hr = d3d->CreateDevice(IID_IDirect3DHALDevice, rt, &dev);
        CHECK(SUCCEEDED(hr), "%s: a 128x128 target and a Direct3D 7 device (0x%08lx)", what, hr);
        if (FAILED(hr)) return false;
        D3DMATRIX id = {};
        id._11 = id._22 = id._33 = id._44 = 1.0f;
        for (D3DTRANSFORMSTATETYPE t : {D3DTRANSFORMSTATE_WORLD, D3DTRANSFORMSTATE_VIEW, D3DTRANSFORMSTATE_PROJECTION}) dev->SetTransform(t, &id);
        Viewport(0, 0, 128);
        dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        dev->SetRenderState(D3DRENDERSTATE_DITHERENABLE, FALSE);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
        dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        return true;
    }
    void Viewport(int x, int y, int w) const {
        D3DVIEWPORT7 vp = {DWORD(x), DWORD(y), DWORD(w), DWORD(w), 0.0f, 1.0f};
        dev->SetViewport(&vp);
    }
    ~Drawing() {
        if (dev) dev->Release();
        if (d3d) d3d->Release();
        if (rt) rt->Release();
        if (dd) dd->Release();
        if (hwnd) DestroyWindow(hwnd);
    }
};

const float kDeg60 = 1.04719755f, kDeg100 = 1.74532925f;

// Direct3D 7's lights: a quad facing the eye at z 0.5 filling its viewport, the light on its
// axis at z -1.5 (a directional one at an angle), so every corner is lit alike.
void Lights7() {
    Drawing g;
    if (!g.Open("drawn: lights")) return;
    enum { kShine = 1, kLocal = 2, kVertexColor = 4, kTwice = 8, kNormalize = 16, kFromVertex = 32 };
    const struct {
        const char* name;
        D3DLIGHTTYPE type;
        float a0, a1, a2, range, falloff, theta, phi;
        DWORD ambient;
        int how;
        DWORD xp;
    } kWays[] = {{"no light, ambient", D3DLIGHTTYPE(0), 0, 0, 0, 0, 0, 0, 0, 0x404040, 0, 0x502010},
                 {"directional", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x764C33},
                 {"directional and ambient", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0, 0, 0x404040, 0, 0xB66C43},
                 {"directional, the world scaled by 2", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0, 0, 0, kTwice, 0x43261A},
                 {"the same, NORMALIZENORMALS", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0, 0, 0, kTwice | kNormalize, 0x764C33},
                 {"directional, specular of power 8", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0, 0, 0, kShine, 0xCA7648},
                 {"the same, LOCALVIEWER", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0, 0, 0, kShine | kLocal, 0x8A5538},
                 {"point, attenuation 1, 0, 0", D3DLIGHT_POINT, 1, 0, 0, 10, 0, 0, 0, 0, 0, 0x784E34},
                 {"point, attenuation 0, 0.5, 0", D3DLIGHT_POINT, 0, 0.5f, 0, 10, 0, 0, 0, 0, 0, 0x65402A},
                 {"point, attenuation 0, 0.25, 0 (brighter than the light)", D3DLIGHT_POINT, 0, 0.25f, 0, 10, 0, 0, 0, 0, 0, 0xBA7F55},
                 {"point, attenuation 0.5, 0, 0.25", D3DLIGHT_POINT, 0.5f, 0, 0.25f, 10, 0, 0, 0, 0, 0, 0x44271A},
                 {"point, out of its range", D3DLIGHT_POINT, 1, 0, 0, 2, 0, 0, 0, 0, 0, 0x100000},
                 {"spot, falloff 1", D3DLIGHT_SPOT, 1, 0, 0, 10, 1, kDeg60, kDeg100, 0, 0, 0x613D29},
                 {"spot, falloff 2", D3DLIGHT_SPOT, 1, 0, 0, 10, 2, kDeg60, kDeg100, 0, 0, 0x4F2F20},
                 {"directional, the vertex's diffuse", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0, 0, 0, kVertexColor | kFromVertex, 0x90200A},
                 {"directional, COLORVERTEX off", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0, 0, 0, kFromVertex, 0x764C33}};
    D3DMATERIAL7 m = {};
    m.diffuse.r = 0.5f, m.diffuse.g = 0.75f, m.diffuse.b = 1.0f, m.diffuse.a = 0.5f;
    m.ambient.r = 1.0f, m.ambient.g = 0.5f, m.ambient.b = 0.25f, m.ambient.a = 1.0f;
    m.emissive.r = 0.0625f;
    D3DMATERIAL7 shiny = m;
    shiny.specular.r = shiny.specular.g = shiny.specular.b = 0.5f;
    shiny.power = 8.0f;
    g.dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
    g.dev->SetRenderState(D3DRENDERSTATE_SPECULARENABLE, TRUE);
    g.dev->BeginScene();
    int cell = 0;
    for (const auto& w : kWays) {
        g.Viewport(cell % 8 * 16, cell / 8 * 16, 16);
        cell++;
        const bool twice = w.how & kTwice;
        D3DMATRIX world = {};
        world._11 = world._22 = world._33 = twice ? 2.0f : 1.0f;
        world._44 = 1.0f;
        g.dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &world);
        g.dev->SetMaterial(w.how & kShine ? &shiny : &m);
        g.dev->SetRenderState(D3DRENDERSTATE_AMBIENT, w.ambient);
        g.dev->SetRenderState(D3DRENDERSTATE_LOCALVIEWER, (w.how & kLocal) != 0);
        g.dev->SetRenderState(D3DRENDERSTATE_COLORVERTEX, (w.how & kVertexColor) != 0);
        g.dev->SetRenderState(D3DRENDERSTATE_NORMALIZENORMALS, (w.how & kNormalize) != 0);
        g.dev->SetRenderState(D3DRENDERSTATE_DIFFUSEMATERIALSOURCE, w.how & kFromVertex ? D3DMCS_COLOR1 : D3DMCS_MATERIAL);
        g.dev->SetRenderState(D3DRENDERSTATE_SPECULARMATERIALSOURCE, D3DMCS_MATERIAL);
        D3DLIGHT7 l = {};
        l.dltType = w.type;
        l.dcvDiffuse.r = 1.0f, l.dcvDiffuse.g = 0.5f, l.dcvDiffuse.b = 0.25f;
        l.dcvSpecular = l.dcvDiffuse;
        l.dvPosition.z = -1.5f;
        l.dvDirection.x = w.type == D3DLIGHT_DIRECTIONAL ? 0.6f : 0.0f;
        l.dvDirection.z = w.type == D3DLIGHT_DIRECTIONAL ? 0.8f : 1.0f;
        l.dvRange = w.range, l.dvFalloff = w.falloff;
        l.dvAttenuation0 = w.a0, l.dvAttenuation1 = w.a1, l.dvAttenuation2 = w.a2;
        l.dvTheta = w.theta, l.dvPhi = w.phi;
        if (w.type) g.dev->SetLight(0, &l);
        g.dev->LightEnable(0, w.type != 0);
        const float e = twice ? 0.5f : 1.0f, z = twice ? 0.25f : 0.5f;
        struct {
            float x, y, z, nx, ny, nz;
            DWORD diffuse;
        } q[4];
        for (int i = 0; i < 4; i++) q[i] = {i & 1 ? e : -e, i & 2 ? -e : e, z, 0, 0, -1, 0x60A05030};
        g.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE, q, 4, 0);
    }
    g.dev->EndScene();
    cell = 0;
    for (const auto& w : kWays) {
        const DWORD got = PixelOf(g.rt, cell % 8 * 16 + 8, cell / 8 * 16 + 8) & 0xFFFFFF;
        cell++;
        CHECK(NearRgb(got, w.xp, 2), "drawn: a Direct3D 7 light, %s: 0x%06lx (XP: 0x%06lx, within 2)", w.name, got, w.xp);
    }
}

// Direct3D 2's lights, in the two models SetLight chooses by the structure it is given: D3DLIGHT
// (DirectX 5's: 1 / attenuation, no range, no falloff) and D3DLIGHT2 (DirectX 6's: by the part
// of the range left).
void Lights2() {
    HWND hwnd = MakeWindow(WS_OVERLAPPEDWINDOW, 320, 240);
    IDirectDraw* dd = nullptr;
    IDirectDrawSurface* rt = nullptr;
    IDirect3D2* d3d = nullptr;
    IDirect3DDevice2* dev = nullptr;
    IDirect3DViewport2* vp = nullptr;
    IDirect3DMaterial2* mat = nullptr;
    IDirect3DLight* light = nullptr;
    D3DMATERIALHANDLE hm = 0;
    DDSURFACEDESC sd = {};
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
    sd.dwWidth = sd.dwHeight = 64;
    SetFormat(&sd.ddpfPixelFormat, 32);
    D3DVIEWPORT2 vd = {};
    vd.dwSize = sizeof(vd);
    vd.dwWidth = vd.dwHeight = 64;
    vd.dvClipX = -1.0f, vd.dvClipY = 1.0f, vd.dvClipWidth = vd.dvClipHeight = 2.0f, vd.dvMaxZ = 1.0f;
    D3DMATERIAL m = {};
    m.dwSize = sizeof(m);
    m.diffuse.r = 0.5f, m.diffuse.g = 0.75f, m.diffuse.b = m.diffuse.a = 1.0f;
    m.ambient.r = 1.0f, m.ambient.g = 0.5f, m.ambient.b = 0.25f;
    HRESULT hr = DirectDrawCreate(nullptr, &dd, nullptr);
    if (SUCCEEDED(hr)) hr = dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    if (SUCCEEDED(hr)) hr = dd->CreateSurface(&sd, &rt, nullptr);
    if (SUCCEEDED(hr)) hr = dd->QueryInterface(IID_IDirect3D2, reinterpret_cast<void**>(&d3d));
    if (SUCCEEDED(hr)) hr = d3d->CreateDevice(IID_IDirect3DHALDevice, rt, &dev);
    if (SUCCEEDED(hr)) hr = d3d->CreateViewport(&vp, nullptr);
    if (SUCCEEDED(hr)) hr = dev->AddViewport(vp);
    if (SUCCEEDED(hr)) hr = vp->SetViewport2(&vd);
    if (SUCCEEDED(hr)) hr = dev->SetCurrentViewport(vp);
    if (SUCCEEDED(hr)) hr = d3d->CreateMaterial(&mat, nullptr);
    if (SUCCEEDED(hr)) hr = mat->SetMaterial(&m);
    if (SUCCEEDED(hr)) hr = mat->GetHandle(dev, &hm);
    if (SUCCEEDED(hr)) hr = d3d->CreateLight(&light, nullptr);
    CHECK(SUCCEEDED(hr), "drawn: a Direct3D 2 device, viewport, material and light (0x%08lx)", hr);
    const struct {
        const char* name;
        D3DLIGHTTYPE type;
        float a0, a1, a2, range, falloff;
        DWORD ambient, xp, xp2;  // given as D3DLIGHT, as D3DLIGHT2
    } kWays[] = {{"none, ambient", D3DLIGHTTYPE(0), 0, 0, 0, 0, 0, 0x404040, 0x402010, 0x402010},
                 {"directional and ambient", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0x404040, 0xA66C43, 0xA66C43},
                 {"point, attenuation 1, 0, 0, range 10", D3DLIGHT_POINT, 1, 0, 0, 10, 0, 0, 0x684E34, 0x684E34},
                 {"point, attenuation 0, 0.5, 0, range 0", D3DLIGHT_POINT, 0, 0.5f, 0, 0, 0, 0, 0x55402A, 0x000000},
                 {"point, attenuation 0, 0.5, 0, range 10", D3DLIGHT_POINT, 0, 0.5f, 0, 10, 0, 0, 0x55402A, 0x271D14},
                 {"point, attenuation 0, 1, 0, range 10", D3DLIGHT_POINT, 0, 1, 0, 10, 0, 0, 0x2A2015, 0x4F3B27},
                 {"point, attenuation 0.25, 0.5, 0.5, range 10", D3DLIGHT_POINT, 0.25f, 0.5f, 0.5f, 10, 0, 0, 0x17110C, 0x5F4730},
                 {"point, attenuation 1, 0, 0, range 2 (short of the quad)", D3DLIGHT_POINT, 1, 0, 0, 2, 0, 0, 0x684E34, 0x000000},
                 {"parallel point", D3DLIGHT_PARALLELPOINT, 1, 0, 0, 10, 0, 0, 0x806040, 0x806040},
                 {"spot, falloff 1", D3DLIGHT_SPOT, 1, 0, 0, 10, 1, 0, 0x513D29, 0x513D29},
                 {"spot, falloff 2", D3DLIGHT_SPOT, 1, 0, 0, 10, 2, 0, 0x513D29, 0x3F2F20}};
    if (SUCCEEDED(hr)) {
        D3DMATRIX id = {};
        id._11 = id._22 = id._33 = id._44 = 1.0f;
        for (D3DTRANSFORMSTATETYPE t : {D3DTRANSFORMSTATE_WORLD, D3DTRANSFORMSTATE_VIEW, D3DTRANSFORMSTATE_PROJECTION}) dev->SetTransform(t, &id);
        dev->SetLightState(D3DLIGHTSTATE_MATERIAL, hm);
        dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_DITHERENABLE, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_SPECULARENABLE, FALSE);
        D3DVERTEX q[4] = {};
        for (int i = 0; i < 4; i++) q[i].x = i & 1 ? 1.0f : -1.0f, q[i].y = i & 2 ? -1.0f : 1.0f, q[i].z = 0.5f, q[i].nz = -1.0f;
        D3DRECT all = {{0}, {0}, {64}, {64}};
        for (int two = 0; two < 2; two++)
            for (const auto& w : kWays) {
                D3DLIGHT2 l = {};
                l.dwSize = two ? sizeof(D3DLIGHT2) : sizeof(D3DLIGHT);
                l.dltType = w.type;
                l.dcvColor.r = 1.0f, l.dcvColor.g = 0.5f, l.dcvColor.b = 0.25f, l.dcvColor.a = 1.0f;
                l.dvPosition.z = -1.5f;
                l.dvDirection.x = w.type == D3DLIGHT_DIRECTIONAL ? 0.6f : 0.0f;
                l.dvDirection.z = w.type == D3DLIGHT_DIRECTIONAL ? 0.8f : 1.0f;
                l.dvRange = w.range, l.dvFalloff = w.falloff;
                l.dvAttenuation0 = w.a0, l.dvAttenuation1 = w.a1, l.dvAttenuation2 = w.a2;
                l.dvTheta = kDeg60, l.dvPhi = kDeg100;
                if (two) l.dwFlags = D3DLIGHT_ACTIVE;
                if (w.type) light->SetLight(reinterpret_cast<D3DLIGHT*>(&l)), vp->AddLight(light);
                dev->SetLightState(D3DLIGHTSTATE_AMBIENT, w.ambient);
                vp->Clear(1, &all, D3DCLEAR_TARGET);
                dev->BeginScene();
                dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DVT_VERTEX, q, 4, 0);
                dev->EndScene();
                if (w.type) vp->DeleteLight(light);
                DWORD got = 0xBAD00BAD;
                DDSURFACEDESC ld = {};
                ld.dwSize = sizeof(ld);
                if (SUCCEEDED(rt->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                    got = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(ld.lpSurface) + 32 * ld.lPitch)[32] & 0xFFFFFF;
                    rt->Unlock(nullptr);
                }
                const DWORD xp = two ? w.xp2 : w.xp;
                CHECK(NearRgb(got, xp, 2), "drawn: a Direct3D 2 light given as %s, %s: 0x%06lx (XP: 0x%06lx, within 2)",
                      two ? "D3DLIGHT2" : "D3DLIGHT", w.name, got, xp);
            }
    }
    if (light) light->Release();
    if (mat) mat->Release();
    if (vp) vp->Release();
    if (dev) dev->Release();
    if (d3d) d3d->Release();
    if (rt) rt->Release();
    if (dd) dd->Release();
    DestroyWindow(hwnd);
}

// The pixels of transformed triangles at fractions of a pixel: each row from the first drawn, its
// leftmost pixel and how many.
void Coverage() {
    Drawing g;
    if (!g.Open("drawn: pixels")) return;
    g.dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
    const struct {
        const char* name;
        D3DPRIMITIVETYPE type;
        int n;
        float xy[12];
        const char* xp;  // "first row: left+count left+count ..."
    } kShapes[] = {
        {"a rectangle 4-10", D3DPT_TRIANGLESTRIP, 4, {4, 4, 10, 4, 4, 10, 10, 10}, "4: 4+6 4+6 4+6 4+6 4+6 4+6"},
        {"a rectangle 4.05-10.05", D3DPT_TRIANGLESTRIP, 4, {4.05f, 4.05f, 10.05f, 4.05f, 4.05f, 10.05f, 10.05f, 10.05f},
         "5: 5+6 5+6 5+6 5+6 5+6 5+6"},
        {"a rectangle 4.5-10.5", D3DPT_TRIANGLESTRIP, 4, {4.5f, 4.5f, 10.5f, 4.5f, 4.5f, 10.5f, 10.5f, 10.5f}, "5: 5+6 5+6 5+6 5+6 5+6 5+6"},
        {"a rectangle 4.95-10.95", D3DPT_TRIANGLESTRIP, 4, {4.95f, 4.95f, 10.95f, 4.95f, 4.95f, 10.95f, 10.95f, 10.95f},
         "5: 5+6 5+6 5+6 5+6 5+6 5+6"},
        {"a triangle 2,2 14,2 2,14", D3DPT_TRIANGLELIST, 3, {2, 2, 14, 2, 2, 14},
         "2: 2+12 2+11 2+10 2+9 2+8 2+7 2+6 2+5 2+4 2+3 2+2 2+1"},
        {"its other half 14,2 14,14 2,14", D3DPT_TRIANGLELIST, 3, {14, 2, 14, 14, 2, 14},
         "3: 13+1 12+2 11+3 10+4 9+5 8+6 7+7 6+8 5+9 4+10 3+11"},
        {"a triangle 2,2 20,6 7,19", D3DPT_TRIANGLELIST, 3, {2, 2, 20, 6, 7, 19},
         "3: 3+4 3+8 3+13 4+16 4+15 4+14 5+12 5+11 5+10 5+9 6+7 6+6 6+5 7+3 7+2 7+1"},
        {"a sliver 2,2 21,7 2,2.75", D3DPT_TRIANGLELIST, 3, {2, 2, 21, 7, 2, 2.75f}, "3: 4+2 8+2 13+1 17+1"},
        {"a triangle between pixels", D3DPT_TRIANGLELIST, 3, {5.75f, 5.75f, 6.25f, 5.75f, 5.75f, 6.25f}, ""},
        {"four triangles around 10.3,9.6", D3DPT_TRIANGLEFAN, 6, {10.3f, 9.6f, 2.2f, 2.7f, 18.6f, 3.1f, 17.4f, 18.5f, 3.3f, 16.8f, 2.2f, 2.7f},
         "3: 3+12 3+16 3+16 3+16 3+16 3+16 3+16 3+16 3+15 3+15 4+14 4+14 4+14 4+14 5+13 14+4"}};
    for (const auto& s : kShapes) {
        Vertex v[6];
        for (int i = 0; i < s.n; i++) v[i] = {s.xy[2 * i], s.xy[2 * i + 1], 0.5f, 1.0f, 0xFFFFFFFF};
        g.dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
        g.dev->BeginScene();
        g.dev->DrawPrimitive(s.type, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, v, DWORD(s.n), 0);
        g.dev->EndScene();
        std::string got;
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        if (FAILED(g.rt->Lock(nullptr, &d, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) got = "(no lock)";
        else {
            for (int y = 0; y < 32; y++) {
                const DWORD* row = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(d.lpSurface) + y * d.lPitch);
                int left = -1, count = 0;
                for (int x = 0; x < 32; x++)
                    if (row[x] & 0xFFFFFF) left = left < 0 ? x : left, count++;
                if (!count) continue;
                if (got.empty()) got = std::to_string(y) + ":";
                got += " " + std::to_string(left) + "+" + std::to_string(count);
            }
            g.rt->Unlock(nullptr);
        }
        CHECK(got == s.xp, "drawn: the pixels of %s: \"%s\" (XP: \"%s\")", s.name, got.c_str(), s.xp);
    }
}

// ---- the extents and the clip status

float Clip(float screen) { return (screen - 32.0f) / 32.0f; }  // a 64x64 viewport's
// A quad from (a, a) to (b, b) on the screen.
void LitQuad(D3DLVERTEX* v, float a, float b) {
    memset(v, 0, 4 * sizeof(*v));
    for (int i = 0; i < 4; i++) v[i].x = Clip(i & 1 ? b : a), v[i].y = -Clip(i & 2 ? b : a), v[i].z = 0.5f, v[i].color = 0xFFFFFFFF;
}
void TlQuad(D3DTLVERTEX* v, float a, float b) {
    memset(v, 0, 4 * sizeof(*v));
    for (int i = 0; i < 4; i++) v[i].sx = i & 1 ? b : a, v[i].sy = i & 2 ? b : a, v[i].sz = 0.5f, v[i].rhw = 1.0f, v[i].color = 0xFFFFFFFF;
}
D3DCLIPSTATUS NoClipStatus() {
    D3DCLIPSTATUS c = {};
    c.dwFlags = D3DCLIPSTATUS_STATUS | D3DCLIPSTATUS_EXTENTS2;
    c.minx = c.miny = 2048.0f;
    return c;
}
void CheckClip(const char* what, const char* name, const D3DCLIPSTATUS& c, DWORD status, float from, float to) {
    CHECK(c.dwStatus == status && c.minx == from && c.miny == from && c.maxx == to && c.maxy == to,
          "drawn: %s's clip status, %s: 0x%lx, %g,%g-%g,%g (XP: 0x%lx, %g,%g-%g,%g)", what, name, c.dwStatus, c.minx, c.miny, c.maxx,
          c.maxy, status, from, from, to, to);
}

// An execute buffer that sets the extents (`given`: 10,10-50,50; `reset`: empty; else as they
// were), processes a quad `times` over, draws it or not, and what is in its dsStatus after.
struct ExecuteCase {
    const char* name;
    bool reset, given;
    int times;
    bool copy, draw;
    float a, b;
    LONG from, to;
    DWORD status;
};
void ExecuteExtents(IDirect3DDevice* dev, IDirect3DViewport* vp) {
    D3DEXECUTEBUFFERDESC e = {};
    e.dwSize = sizeof(e);
    e.dwFlags = D3DDEB_BUFSIZE;
    e.dwBufferSize = 1024;
    IDirect3DExecuteBuffer* eb = nullptr;
    if (FAILED(dev->CreateExecuteBuffer(&e, &eb, nullptr))) {
        CHECK(false, "drawn: an execute buffer for the extents");
        return;
    }
    static const ExecuteCase kCases[] = {{"a quad 20-40", true, false, 1, false, false, 20, 40, 18, 42, 0},
                                         {"the same without SETSTATUS", false, false, 1, false, false, 20, 40, 17, 43, 0},
                                         {"processed twice", true, false, 2, false, false, 20, 40, 17, 43, 0},
                                         {"a quad 20.25-40.25", true, false, 1, false, false, 20.25f, 40.25f, 18, 42, 0},
                                         {"a quad 20.75-40.75", true, false, 1, false, false, 20.75f, 40.75f, 19, 43, 0},
                                         {"SETSTATUS of 10-50 alone", true, true, 0, false, false, 20, 40, 9, 51, 0},
                                         {"nothing", false, false, 0, false, false, 20, 40, 9, 51, 0},
                                         {"a quad 20-90 drawn", true, false, 1, false, true, 20, 90, 18, 64, D3DCLIP_RIGHT | D3DCLIP_BOTTOM},
                                         {"20-40 copied", true, false, 1, true, false, 20, 40, 19, 41, 0},
                                         {"20.75-40.75 copied and drawn", true, false, 1, true, true, 20.75f, 40.75f, 20, 42, 0}};
    for (const ExecuteCase& c : kCases) {
        D3DEXECUTEBUFFERDESC l = {};
        l.dwSize = sizeof(l);
        if (FAILED(eb->Lock(&l))) break;
        BYTE* const base = static_cast<BYTE*>(l.lpData);
        BYTE* p = base;
        const auto put = [&p](const void* what, size_t n) { memcpy(p, what, n), p += n; };
        const auto op = [&put](BYTE code, size_t size, WORD count) {
            const D3DINSTRUCTION i = {code, BYTE(size), count};
            put(&i, sizeof(i));
        };
        D3DLVERTEX lit[4];
        D3DTLVERTEX tl[4];
        LitQuad(lit, c.a, c.b);
        TlQuad(tl, c.a, c.b);
        put(c.copy ? static_cast<const void*>(tl) : lit, sizeof(lit));
        if (c.reset) {
            D3DSTATUS st = {};
            st.dwFlags = D3DSETSTATUS_ALL;
            st.drExtent = {{c.given ? 10 : 2048}, {c.given ? 10 : 2048}, {c.given ? 50 : 0}, {c.given ? 50 : 0}};
            op(D3DOP_SETSTATUS, sizeof(st), 1);
            put(&st, sizeof(st));
        }
        for (int i = 0; i < c.times; i++) {
            const D3DPROCESSVERTICES v = {DWORD(c.copy ? D3DPROCESSVERTICES_COPY : D3DPROCESSVERTICES_TRANSFORM), 0, 0, 4, 0};
            op(D3DOP_PROCESSVERTICES, sizeof(v), 1);
            put(&v, sizeof(v));
        }
        if (c.draw) {
            D3DTRIANGLE t[2] = {};
            for (WORD i = 0; i < 2; i++) t[i].v1 = i, t[i].v2 = WORD(i + 1), t[i].v3 = WORD(i + 2);
            op(D3DOP_TRIANGLE, sizeof(t[0]), 2);
            put(t, sizeof(t));
        }
        op(D3DOP_EXIT, 0, 0);
        eb->Unlock();
        D3DEXECUTEDATA x = {};
        x.dwSize = sizeof(x);
        x.dwVertexCount = 4;
        x.dwInstructionOffset = sizeof(lit);
        x.dwInstructionLength = DWORD(p - base) - DWORD(sizeof(lit));
        eb->SetExecuteData(&x);
        dev->BeginScene();
        const HRESULT hr = dev->Execute(eb, vp, D3DEXECUTE_CLIPPED);
        dev->EndScene();
        D3DEXECUTEDATA got = {};
        got.dwSize = sizeof(got);
        eb->GetExecuteData(&got);
        const D3DRECT& r = got.dsStatus.drExtent;
        CHECK(SUCCEEDED(hr) && r.x1 == c.from && r.y1 == c.from && r.x2 == c.to && r.y2 == c.to && got.dsStatus.dwStatus == c.status,
              "drawn: an execute buffer's extents, %s: 0x%lx, %ld,%ld-%ld,%ld (XP: 0x%lx, %ld,%ld-%ld,%ld)", c.name, got.dsStatus.dwStatus,
              r.x1, r.y1, r.x2, r.y2, c.status, c.from, c.from, c.to, c.to);
    }
    eb->Release();
}

void DrawExtents2(IDirect3DDevice2* dev) {
    static const struct {
        const char* name;
        bool set, transformed;
        DWORD flags;
        float a, b;
        DWORD status;
        float from, to;
    } kCases[] = {{"untransformed 20-40", true, false, 0, 20, 40, 0, 19, 41},
                  {"the same again", false, false, 0, 20, 40, 0, 18, 42},
                  {"D3DDP_DONOTCLIP", true, false, D3DDP_DONOTCLIP, 20, 40, 0, 19, 41},
                  {"D3DDP_DONOTUPDATEEXTENTS", true, false, D3DDP_DONOTUPDATEEXTENTS, 20, 40, 0, 2048, 0},
                  {"transformed 20-40", true, true, 0, 20, 40, 0, 20, 40},
                  {"untransformed 20-90", true, false, 0, 20, 90, D3DCLIP_RIGHT | D3DCLIP_BOTTOM, 19, 64},
                  {"transformed 20-90", true, true, 0, 20, 90, D3DCLIP_RIGHT | D3DCLIP_BOTTOM, 20, 90}};
    for (const auto& c : kCases) {
        D3DLVERTEX lit[4];
        D3DTLVERTEX tl[4];
        LitQuad(lit, c.a, c.b);
        TlQuad(tl, c.a, c.b);
        D3DCLIPSTATUS cs = NoClipStatus();
        if (c.set) dev->SetClipStatus(&cs);
        dev->BeginScene();
        dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, c.transformed ? D3DVT_TLVERTEX : D3DVT_LVERTEX, c.transformed ? static_cast<void*>(tl) : lit, 4,
                           c.flags);
        dev->EndScene();
        cs = {};
        dev->GetClipStatus(&cs);
        CheckClip("Direct3D 2", c.name, cs, c.status, c.from, c.to);
    }
}

void OldExtents() {
    IDirectDraw* dd = nullptr;
    IDirectDrawSurface* rt = nullptr;
    IDirect3D* d3d = nullptr;
    IDirect3D2* d3d2 = nullptr;
    IDirect3DDevice* dev = nullptr;
    IDirect3DDevice2* dev2 = nullptr;
    IDirect3DViewport* vp = nullptr;
    IDirect3DViewport2* vp2 = nullptr;
    DDSURFACEDESC sd = {};
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_SYSTEMMEMORY;
    sd.dwWidth = sd.dwHeight = 64;
    SetFormat(&sd.ddpfPixelFormat, 32);
    D3DVIEWPORT vd = {};
    vd.dwSize = sizeof(vd);
    vd.dwWidth = vd.dwHeight = 64;
    vd.dvScaleX = vd.dvScaleY = 32.0f;
    vd.dvMaxX = vd.dvMaxY = vd.dvMaxZ = 1.0f;
    HRESULT hr = DirectDrawCreate(nullptr, &dd, nullptr);
    if (SUCCEEDED(hr)) hr = dd->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    if (SUCCEEDED(hr)) hr = dd->CreateSurface(&sd, &rt, nullptr);
    if (SUCCEEDED(hr)) hr = dd->QueryInterface(IID_IDirect3D, reinterpret_cast<void**>(&d3d));
    if (SUCCEEDED(hr)) hr = dd->QueryInterface(IID_IDirect3D2, reinterpret_cast<void**>(&d3d2));
    if (SUCCEEDED(hr)) hr = d3d2->CreateDevice(IID_IDirect3DRGBDevice, rt, &dev2);
    if (SUCCEEDED(hr)) hr = dev2->QueryInterface(IID_IDirect3DDevice, reinterpret_cast<void**>(&dev));
    if (SUCCEEDED(hr)) hr = d3d->CreateViewport(&vp, nullptr);
    if (SUCCEEDED(hr)) hr = vp->QueryInterface(IID_IDirect3DViewport2, reinterpret_cast<void**>(&vp2));
    if (SUCCEEDED(hr)) hr = dev2->AddViewport(vp2);
    if (SUCCEEDED(hr)) hr = vp->SetViewport(&vd);
    if (SUCCEEDED(hr)) hr = dev2->SetCurrentViewport(vp2);
    CHECK(SUCCEEDED(hr), "drawn: extents: a Direct3D 2 RGB device and viewport (0x%08lx)", hr);
    if (SUCCEEDED(hr)) {
        dev2->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        dev2->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
        for (DWORD flags : {D3DTRANSFORM_CLIPPED, D3DTRANSFORM_UNCLIPPED}) {
            D3DLVERTEX in[4];
            D3DTLVERTEX out[4] = {};
            D3DHVERTEX h[4] = {};
            LitQuad(in, 20, 40);
            D3DTRANSFORMDATA d = {};
            d.dwSize = sizeof(d);
            d.lpIn = in, d.dwInSize = sizeof(in[0]);
            d.lpOut = out, d.dwOutSize = sizeof(out[0]);
            d.lpHOut = h;
            d.drExtent = {{2048}, {2048}, {0}, {0}};
            DWORD off = 0;
            hr = vp->TransformVertices(4, &d, flags, &off);
            CHECK(SUCCEEDED(hr) && d.drExtent.x1 == 18 && d.drExtent.y1 == 18 && d.drExtent.x2 == 42 && d.drExtent.y2 == 42,
                  "drawn: TransformVertices' extent, %s: %ld,%ld-%ld,%ld (XP: 18,18-42,42)", flags == D3DTRANSFORM_CLIPPED ? "clipped" : "unclipped",
                  d.drExtent.x1, d.drExtent.y1, d.drExtent.x2, d.drExtent.y2);
        }
        DrawExtents2(dev2);
        ExecuteExtents(dev, vp);
    }
    if (vp2) vp2->Release();
    if (vp) vp->Release();
    if (dev) dev->Release();
    if (dev2) dev2->Release();
    if (d3d2) d3d2->Release();
    if (d3d) d3d->Release();
    if (rt) rt->Release();
    if (dd) dd->Release();
}

void Extents7() {
    IDirectDraw7* dd = nullptr;
    IDirectDrawSurface7* rt = nullptr;
    IDirect3D7* d3d = nullptr;
    IDirect3DDevice7* dev = nullptr;
    DDSURFACEDESC2 sd = {};
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_SYSTEMMEMORY;
    sd.dwWidth = sd.dwHeight = 64;
    SetFormat(&sd.ddpfPixelFormat, 32);
    HRESULT hr = DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    if (SUCCEEDED(hr)) hr = dd->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    if (SUCCEEDED(hr)) hr = dd->CreateSurface(&sd, &rt, nullptr);
    if (SUCCEEDED(hr)) hr = dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
    if (SUCCEEDED(hr)) hr = d3d->CreateDevice(IID_IDirect3DRGBDevice, rt, &dev);
    CHECK(SUCCEEDED(hr), "drawn: extents: a Direct3D 7 RGB device (0x%08lx)", hr);
    if (SUCCEEDED(hr)) {
        D3DMATRIX id = {};
        id._11 = id._22 = id._33 = id._44 = 1.0f;
        for (D3DTRANSFORMSTATETYPE t : {D3DTRANSFORMSTATE_WORLD, D3DTRANSFORMSTATE_VIEW, D3DTRANSFORMSTATE_PROJECTION}) dev->SetTransform(t, &id);
        dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_EXTENTS, TRUE);
        static const struct {
            const char* name;
            bool set, transformed;
            float a, b;
            DWORD status;
            float from, to;
        } kCases[] = {{"untransformed 20-40, the first draw", true, false, 20, 40, 0, 19, 41},
                      {"the same again", false, false, 20, 40, 0, 18, 42},
                      {"transformed 20-40", true, true, 20, 40, 0, 20, 40},
                      {"untransformed 20-90", true, false, 20, 90, D3DCLIP_RIGHT | D3DCLIP_BOTTOM, 19, 64},
                      {"transformed 20-90", true, true, 20, 90, D3DCLIP_RIGHT | D3DCLIP_BOTTOM, 20, 90}};
        for (const auto& c : kCases) {
            D3DLVERTEX lit[4];
            D3DTLVERTEX tl[4];
            LitQuad(lit, c.a, c.b);
            TlQuad(tl, c.a, c.b);
            D3DCLIPSTATUS cs = NoClipStatus();
            if (c.set) dev->SetClipStatus(&cs);
            dev->BeginScene();
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, c.transformed ? D3DFVF_TLVERTEX : D3DFVF_LVERTEX,
                               c.transformed ? static_cast<void*>(tl) : lit, 4, 0);
            dev->EndScene();
            cs = {};
            dev->GetClipStatus(&cs);
            CheckClip("Direct3D 7", c.name, cs, c.status, c.from, c.to);
        }
    }
    if (dev) dev->Release();
    if (d3d) d3d->Release();
    if (rt) rt->Release();
    if (dd) dd->Release();
}

}  // namespace

int RunDrawnLights() {
    Lights7();
    Lights2();
    OldExtents();
    Extents7();
    return 0;
}

int RunDrawnPixels() {
    Coverage();
    return 0;
}
