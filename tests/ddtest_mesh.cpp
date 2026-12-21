// ddtest mesh: Direct3D 3-6 untransformed vertices lit, fogged and clipped, for the vertex
// shader (gpumesh=on) and the CPU's front end (gpumesh=off) alike. The expected colours are
// dd2d9's own: XP's lighting models (Direct3D 3/5 and 6) worked through by hand for each case,
// not measured on XP.
#include "ddtest.h"

#include <cmath>

int RunMesh() {
    IDirectDraw* dd = nullptr;
    if (FAILED(DirectDrawCreate(nullptr, &dd, nullptr))) return 1;
    HWND hwnd = MakeWindow(WS_OVERLAPPEDWINDOW, 320, 240);
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    DDSURFACEDESC sd = {};
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
    sd.dwWidth = sd.dwHeight = 64;
    sd.ddpfPixelFormat.dwSize = sizeof(sd.ddpfPixelFormat);
    sd.ddpfPixelFormat.dwFlags = DDPF_RGB;
    sd.ddpfPixelFormat.dwRGBBitCount = 32;
    sd.ddpfPixelFormat.dwRBitMask = 0xFF0000;
    sd.ddpfPixelFormat.dwGBitMask = 0xFF00;
    sd.ddpfPixelFormat.dwBBitMask = 0xFF;
    IDirectDrawSurface* rt = nullptr;
    IDirect3D2* d3d = nullptr;
    IDirect3DDevice2* dev = nullptr;
    IDirect3DViewport2* vp = nullptr;
    IDirect3DMaterial2* mat = nullptr;
    IDirect3DLight* light = nullptr;
    D3DMATERIALHANDLE hm = 0;
    HRESULT hr = dd->CreateSurface(&sd, &rt, nullptr);
    if (SUCCEEDED(hr)) hr = dd->QueryInterface(IID_IDirect3D2, reinterpret_cast<void**>(&d3d));
    if (SUCCEEDED(hr)) hr = d3d->CreateDevice(IID_IDirect3DHALDevice, rt, &dev);
    if (SUCCEEDED(hr)) hr = d3d->CreateViewport(&vp, nullptr);
    if (SUCCEEDED(hr)) hr = dev->AddViewport(vp);
    D3DVIEWPORT2 vd = {};
    vd.dwSize = sizeof(vd);
    vd.dwWidth = vd.dwHeight = 64;
    vd.dvClipX = -1.0f, vd.dvClipY = 1.0f, vd.dvClipWidth = vd.dvClipHeight = 2.0f;
    vd.dvMaxZ = 1.0f;
    if (SUCCEEDED(hr)) hr = vp->SetViewport2(&vd);
    if (SUCCEEDED(hr)) hr = dev->SetCurrentViewport(vp);
    // A white material (diffuse only), the background black.
    D3DMATERIAL m = {};
    m.dwSize = sizeof(m);
    m.diffuse.r = m.diffuse.g = m.diffuse.b = m.diffuse.a = 1.0f;
    if (SUCCEEDED(hr)) hr = d3d->CreateMaterial(&mat, nullptr);
    if (SUCCEEDED(hr)) hr = mat->SetMaterial(&m);
    if (SUCCEEDED(hr)) hr = mat->GetHandle(dev, &hm);
    if (SUCCEEDED(hr)) hr = d3d->CreateLight(&light, nullptr);
    if (SUCCEEDED(hr)) hr = vp->AddLight(light);
    CHECK(SUCCEEDED(hr), "mesh: a Direct3D 2 device, viewport, material and light (0x%08lx)", hr);
    if (FAILED(hr)) {
        if (light) light->Release();
        if (mat) mat->Release();
        if (vp) vp->Release();
        if (dev) dev->Release();
        if (d3d) d3d->Release();
        if (rt) rt->Release();
        dd->Release();
        DestroyWindow(hwnd);
        return 1;
    }
    D3DMATRIX id = {};
    id._11 = id._22 = id._33 = id._44 = 1.0f;
    dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &id);
    dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &id);
    dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &id);
    dev->SetLightState(D3DLIGHTSTATE_MATERIAL, hm);
    dev->SetLightState(D3DLIGHTSTATE_AMBIENT, 0);
    dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
    dev->SetRenderState(D3DRENDERSTATE_SPECULARENABLE, FALSE);
    // The quad over the whole view at z 0.5, facing the eye: every corner as far from a light
    // on the axis, so the colour is the same all over (Gouraud between equal corners).
    const D3DVERTEX quad[4] = {{{-1.0f}, {1.0f}, {0.5f}, {0}, {0}, {-1.0f}, {0}, {0}},
                               {{1.0f}, {1.0f}, {0.5f}, {0}, {0}, {-1.0f}, {0}, {0}},
                               {{-1.0f}, {-1.0f}, {0.5f}, {0}, {0}, {-1.0f}, {0}, {0}},
                               {{1.0f}, {-1.0f}, {0.5f}, {0}, {0}, {-1.0f}, {0}, {0}}};
    D3DRECT all = {0, 0, 64, 64};
    auto centre = [&] {
        DWORD c = 0xBAD;
        DDSURFACEDESC ld = {};
        ld.dwSize = sizeof(ld);
        if (SUCCEEDED(rt->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
            c = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(ld.lpSurface) + 32 * ld.lPitch)[32] & 0xFFFFFF;
            rt->Unlock(nullptr);
        }
        return c;
    };
    auto draw = [&](DWORD vt, const void* v, DWORD n) {
        vp->Clear(1, &all, D3DCLEAR_TARGET);
        HRESULT r = dev->BeginScene();
        if (SUCCEEDED(r)) r = dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DVERTEXTYPE(vt), const_cast<void*>(v), n, 0);
        if (SUCCEEDED(r)) r = dev->EndScene();
        return r;
    };
    auto q = [](double v) { return DWORD(std::min(std::max(v, 0.0), 1.0) * 255.0 + 0.5); };
    auto rgb = [&](double r, double g, double b) { return q(r) << 16 | q(g) << 8 | q(b); };
    auto near2 = [](DWORD a, DWORD b) {
        for (int s = 0; s < 24; s += 8)
            if (std::abs(int((a >> s) & 0xFF) - int((b >> s) & 0xFF)) > 2) return false;
        return true;
    };
    // The corners: 2 behind the light along z, 1 and 1 off the axis.
    const double dist = std::sqrt(6.0), nl = 2.0 / dist;
    const double cr = 1.0, cg = 0.5, cb = 0.25;  // the light's colour
    auto setLight = [&](DWORD size, D3DLIGHTTYPE type, float a0, float a1, float a2, float range, float theta, float phi) {
        D3DLIGHT2 l = {};
        l.dwSize = size;
        l.dltType = type;
        l.dcvColor.r = float(cr), l.dcvColor.g = float(cg), l.dcvColor.b = float(cb), l.dcvColor.a = 1.0f;
        l.dvPosition.z = -1.5f;
        l.dvDirection.z = 1.0f;
        l.dvAttenuation0 = a0, l.dvAttenuation1 = a1, l.dvAttenuation2 = a2;
        l.dvRange = range;
        l.dvTheta = theta, l.dvPhi = phi;
        l.dvFalloff = 1.0f;
        if (size == sizeof(D3DLIGHT2)) l.dwFlags = D3DLIGHT_ACTIVE;
        return light->SetLight(reinterpret_cast<D3DLIGHT*>(&l));
    };

    // Direct3D 3/5's point light: 1 / max(a0 + a1 d + a2 d^2, 1).
    {
        HRESULT r = setLight(sizeof(D3DLIGHT), D3DLIGHT_POINT, 0.0f, 0.5f, 0.0f, 0.0f, 0, 0);
        if (SUCCEEDED(r)) r = draw(D3DVT_VERTEX, quad, 4);
        const double f = 1.0 / std::max(0.5 * dist, 1.0), k = nl * f;
        const DWORD want = rgb(cr * k, cg * k, cb * k), got = centre();
        CHECK(SUCCEEDED(r) && near2(got, want),
              "mesh: a Direct3D 3/5 point light (attenuation 0, 0.5, 0) at distance %.3f: 0x%06lx (dd2d9's own: 0x%06lx, "
              "within 2)", dist, got, want);
    }
    // Direct3D 3/5's spot light between its cones: 1 - (cos theta - cos a) / (cos theta - cos phi).
    {
        const float theta = float(60.0 * 3.14159265358979 / 180.0), phi = float(100.0 * 3.14159265358979 / 180.0);
        HRESULT r = setLight(sizeof(D3DLIGHT), D3DLIGHT_SPOT, 1.0f, 0.0f, 0.0f, 0.0f, theta, phi);
        if (SUCCEEDED(r)) r = draw(D3DVT_VERTEX, quad, 4);
        const double ct = std::cos(theta * 0.5), cp = std::cos(phi * 0.5), ca = nl;
        const double g = 1.0 - (ct - ca) / (ct - cp), k = nl * g;
        const DWORD want = rgb(cr * k, cg * k, cb * k), got = centre();
        CHECK(SUCCEEDED(r) && ca < ct && ca > cp && near2(got, want),
              "mesh: a Direct3D 3/5 spot light, the quad between its cones (cos %.3f between %.3f and %.3f): 0x%06lx "
              "(dd2d9's own: 0x%06lx, within 2)", ca, cp, ct, got, want);
    }
    // Direct3D 6's point light: a0 + a1 t + a2 t^2, t = (range - d) / range.
    {
        HRESULT r = setLight(sizeof(D3DLIGHT2), D3DLIGHT_POINT, 0.0f, 1.0f, 0.0f, 10.0f, 0, 0);
        if (SUCCEEDED(r)) r = draw(D3DVT_VERTEX, quad, 4);
        const double t = (10.0 - dist) / 10.0, k = nl * t;
        const DWORD want = rgb(cr * k, cg * k, cb * k), got = centre();
        CHECK(SUCCEEDED(r) && near2(got, want),
              "mesh: a Direct3D 6 point light (attenuation 0, 1, 0, range 10) at distance %.3f: 0x%06lx (dd2d9's own: "
              "0x%06lx, within 2)", dist, got, want);
        // Out of its range: unlit (black).
        r = setLight(sizeof(D3DLIGHT2), D3DLIGHT_POINT, 1.0f, 0.0f, 0.0f, 2.0f, 0, 0);
        if (SUCCEEDED(r)) r = draw(D3DVT_VERTEX, quad, 4);
        const DWORD out = centre();
        CHECK(SUCCEEDED(r) && out == 0, "mesh: a Direct3D 6 point light of range 2 at distance %.3f: 0x%06lx (black)",
              dist, out);
    }
    // Linear table fog on unlit vertices: depth 0.5 between start 0 and end 1, half the fog's red.
    {
        auto lv = [](float x, float y) { return D3DLVERTEX{{x}, {y}, {0.5f}, 0, {0xFFFFFFFF}, {0}, {0}, {0}}; };
        const D3DLVERTEX lq[4] = {lv(-1, 1), lv(1, 1), lv(-1, -1), lv(1, -1)};
        float st = 0.0f, en = 1.0f;
        DWORD sw, ew;
        memcpy(&sw, &st, 4);
        memcpy(&ew, &en, 4);
        dev->SetRenderState(D3DRENDERSTATE_FOGENABLE, TRUE);
        dev->SetRenderState(D3DRENDERSTATE_FOGCOLOR, 0xFF0000);
        dev->SetRenderState(D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_LINEAR);
        dev->SetRenderState(D3DRENDERSTATE_FOGTABLESTART, sw);
        dev->SetRenderState(D3DRENDERSTATE_FOGTABLEEND, ew);
        const HRESULT r = draw(D3DVT_LVERTEX, lq, 4);
        const DWORD got = centre();
        // Through a perspective projection (w = z) the fog takes w, as Direct3D does with a
        // device that has WFOG (dd2d9's caps) and such a projection: the quad at z 2, depth
        // (2 - 1) / 2 = 0.5, w 2; fog from 1 to 3, half the fog's red again (from the depth:
        // none).
        D3DMATRIX pr = {};
        pr._11 = pr._22 = pr._33 = pr._34 = 1.0f;
        pr._43 = -1.0f;
        dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &pr);
        st = 1.0f, en = 3.0f;
        memcpy(&sw, &st, 4);
        memcpy(&ew, &en, 4);
        dev->SetRenderState(D3DRENDERSTATE_FOGTABLESTART, sw);
        dev->SetRenderState(D3DRENDERSTATE_FOGTABLEEND, ew);
        auto lv2 = [](float x, float y) { return D3DLVERTEX{{x}, {y}, {2.0f}, 0, {0xFFFFFFFF}, {0}, {0}, {0}}; };
        const D3DLVERTEX lp[4] = {lv2(-1, 1), lv2(1, 1), lv2(-1, -1), lv2(1, -1)};
        const HRESULT r2 = draw(D3DVT_LVERTEX, lp, 4);
        const DWORD got2 = centre();
        dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &id);
        dev->SetRenderState(D3DRENDERSTATE_FOGENABLE, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_NONE);
        const DWORD want = rgb(1.0, 0.5, 0.5);
        CHECK(SUCCEEDED(r) && near2(got, want),
              "mesh: linear table fog (0 to 1) on untransformed white vertices at depth 0.5: 0x%06lx (dd2d9's own: "
              "0x%06lx, within 2)", got, want);
        CHECK(SUCCEEDED(r2) && near2(got2, want),
              "mesh: linear table fog (1 to 3) through a perspective projection, w 2 (depth 0.5): 0x%06lx "
              "(dd2d9's own: 0x%06lx, within 2)", got2, want);
    }
    // The clip status once the game reads it: a triangle reaching past the right edge.
    {
        D3DCLIPSTATUS cs = {};
        cs.dwFlags = D3DCLIPSTATUS_STATUS | D3DCLIPSTATUS_EXTENTS2;
        cs.dwStatus = 0;
        cs.minx = cs.miny = 2048.0f;
        dev->SetClipStatus(&cs);
        const D3DVERTEX tri[3] = {{{-0.5f}, {0.5f}, {0.5f}, {0}, {0}, {-1.0f}, {0}, {0}},
                                  {{2.0f}, {0.5f}, {0.5f}, {0}, {0}, {-1.0f}, {0}, {0}},
                                  {{-0.5f}, {-0.5f}, {0.5f}, {0}, {0}, {-1.0f}, {0}, {0}}};
        HRESULT r = dev->BeginScene();
        if (SUCCEEDED(r)) r = dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DVT_VERTEX, const_cast<D3DVERTEX*>(tri), 3, 0);
        if (SUCCEEDED(r)) r = dev->EndScene();
        D3DCLIPSTATUS got = {};
        got.dwFlags = D3DCLIPSTATUS_STATUS | D3DCLIPSTATUS_EXTENTS2;
        dev->GetClipStatus(&got);
        // (Inside vertices' screen positions: x 16, y 16 and 48; the one past the right edge
        // isn't in the extents.)
        CHECK(SUCCEEDED(r) && (got.dwStatus & D3DSTATUS_CLIPUNIONRIGHT) && !(got.dwStatus & D3DSTATUS_CLIPUNIONLEFT) &&
                  got.minx == 16.0f && got.maxx == 16.0f && got.miny == 16.0f && got.maxy == 48.0f,
              "mesh: the clip status after a triangle past the right edge: 0x%08lx (union right, not left), extents "
              "%g,%g-%g,%g (16,16-16,48)", got.dwStatus, got.minx, got.miny, got.maxx, got.maxy);
    }
    // DX6 IDirect3DDevice3: optimized VBuf through gpumesh, stage 1 TEXCOORDINDEX=0, and D3DZB_USEW
    // with a perspective projection.
    {
        IDirectDraw4* dd4 = nullptr;
        IDirect3D3* d3d3 = nullptr;
        IDirectDrawSurface4* rt4 = nullptr;
        IDirect3DDevice3* dev3 = nullptr;
        IDirect3DViewport3* vp3 = nullptr;
        HRESULT hr3 = dd->QueryInterface(IID_IDirectDraw4, reinterpret_cast<void**>(&dd4));
        if (SUCCEEDED(hr3)) hr3 = dd4->QueryInterface(IID_IDirect3D3, reinterpret_cast<void**>(&d3d3));
        DDSURFACEDESC2 sd4 = {};
        sd4.dwSize = sizeof(sd4);
        sd4.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        sd4.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
        sd4.dwWidth = sd4.dwHeight = 64;
        sd4.ddpfPixelFormat.dwSize = sizeof(sd4.ddpfPixelFormat);
        sd4.ddpfPixelFormat.dwFlags = DDPF_RGB;
        sd4.ddpfPixelFormat.dwRGBBitCount = 32;
        sd4.ddpfPixelFormat.dwRBitMask = 0xFF0000;
        sd4.ddpfPixelFormat.dwGBitMask = 0xFF00;
        sd4.ddpfPixelFormat.dwBBitMask = 0xFF;
        if (SUCCEEDED(hr3)) hr3 = dd4->CreateSurface(&sd4, &rt4, nullptr);
        if (SUCCEEDED(hr3)) hr3 = d3d3->CreateDevice(IID_IDirect3DHALDevice, rt4, &dev3, nullptr);
        if (SUCCEEDED(hr3)) hr3 = d3d3->CreateViewport(&vp3, nullptr);
        if (SUCCEEDED(hr3)) hr3 = dev3->AddViewport(vp3);
        if (SUCCEEDED(hr3)) hr3 = vp3->SetViewport2(&vd);
        if (SUCCEEDED(hr3)) hr3 = dev3->SetCurrentViewport(vp3);
        if (SUCCEEDED(hr3)) {
            auto centre4 = [&] {
                DWORD c = 0xBAD;
                DDSURFACEDESC2 ld = {};
                ld.dwSize = sizeof(ld);
                if (SUCCEEDED(rt4->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                    c = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(ld.lpSurface) + 32 * ld.lPitch)[32] & 0xFFFFFF;
                    rt4->Unlock(nullptr);
                }
                return c;
            };
            dev3->SetTransform(D3DTRANSFORMSTATE_WORLD, &id);
            dev3->SetTransform(D3DTRANSFORMSTATE_VIEW, &id);
            dev3->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &id);
            dev3->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
            dev3->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
            dev3->SetRenderState(D3DRENDERSTATE_SPECULARENABLE, FALSE);
            D3DVERTEXBUFFERDESC vbd = {};
            vbd.dwSize = sizeof(vbd);
            vbd.dwFVF = D3DFVF_XYZ | D3DFVF_DIFFUSE;
            vbd.dwNumVertices = 4;
            IDirect3DVertexBuffer* vb = nullptr;
            struct LV {
                float x, y, z;
                DWORD c;
            };
            const LV qv[4] = {{-1, 1, 0.5f, 0xFF00FF00}, {1, 1, 0.5f, 0xFF00FF00}, {-1, -1, 0.5f, 0xFF00FF00},
                              {1, -1, 0.5f, 0xFF00FF00}};
            if (SUCCEEDED(d3d3->CreateVertexBuffer(&vbd, &vb, 0, nullptr)) && vb) {
                void* ptr = nullptr;
                if (SUCCEEDED(vb->Lock(DDLOCK_WAIT, &ptr, nullptr))) {
                    memcpy(ptr, qv, sizeof(qv));
                    vb->Unlock();
                }
                const HRESULT optHr = vb->Optimize(dev3, 0);
                vp3->Clear(1, &all, D3DCLEAR_TARGET);
                dev3->BeginScene();
                dev3->DrawPrimitiveVB(D3DPT_TRIANGLESTRIP, vb, 0, 4, 0);
                dev3->EndScene();
                const DWORD c1 = centre4();
                WORD idx[6] = {0, 1, 2, 2, 1, 3};
                vp3->Clear(1, &all, D3DCLEAR_TARGET);
                dev3->BeginScene();
                dev3->DrawIndexedPrimitiveVB(D3DPT_TRIANGLELIST, vb, idx, 6, 0);
                dev3->EndScene();
                const DWORD c2 = centre4();
                CHECK(SUCCEEDED(optHr) && near2(c1, 0x00FF00) && near2(c2, 0x00FF00),
                      "mesh: DX6 VBuf::Optimize DrawPrimitiveVB/DrawIndexedPrimitiveVB: 0x%06lx / 0x%06lx (00ff00)",
                      c1, c2);
                vb->Release();
            } else {
                CHECK(false, "mesh: DX6 VBuf::Optimize creation");
            }
            // Stage 1 TEXCOORDINDEX = 0 under gpumesh (UV0=0.25 red, UV1=0.75 blue).
            DDSURFACEDESC2 td = {};
            td.dwSize = sizeof(td);
            td.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
            td.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY;
            td.dwWidth = 2;
            td.dwHeight = 1;
            td.ddpfPixelFormat.dwSize = sizeof(td.ddpfPixelFormat);
            td.ddpfPixelFormat.dwFlags = DDPF_RGB;
            td.ddpfPixelFormat.dwRGBBitCount = 32;
            td.ddpfPixelFormat.dwRBitMask = 0xFF0000;
            td.ddpfPixelFormat.dwGBitMask = 0x00FF00;
            td.ddpfPixelFormat.dwBBitMask = 0x0000FF;
            IDirectDrawSurface4* tsurf = nullptr;
            IDirect3DTexture2* tex2 = nullptr;
            if (SUCCEEDED(dd4->CreateSurface(&td, &tsurf, nullptr)) && tsurf &&
                SUCCEEDED(tsurf->QueryInterface(IID_IDirect3DTexture2, reinterpret_cast<void**>(&tex2))) && tex2) {
                DDSURFACEDESC2 tld = {};
                tld.dwSize = sizeof(tld);
                if (SUCCEEDED(tsurf->Lock(nullptr, &tld, DDLOCK_WAIT, nullptr))) {
                    DWORD* px = static_cast<DWORD*>(tld.lpSurface);
                    px[0] = 0x00FF0000;
                    px[1] = 0x000000FF;
                    tsurf->Unlock(nullptr);
                }
                struct LVT2 {
                    float x, y, z;
                    DWORD c;
                    float u0, v0, u1, v1;
                };
                const LVT2 qt[4] = {{-1, 1, 0.5f, 0xFFFFFFFF, 0.25f, 0.5f, 0.75f, 0.5f},
                                    {1, 1, 0.5f, 0xFFFFFFFF, 0.25f, 0.5f, 0.75f, 0.5f},
                                    {-1, -1, 0.5f, 0xFFFFFFFF, 0.25f, 0.5f, 0.75f, 0.5f},
                                    {1, -1, 0.5f, 0xFFFFFFFF, 0.25f, 0.5f, 0.75f, 0.5f}};
                dev3->SetTexture(0, tex2);
                dev3->SetTexture(1, tex2);
                dev3->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
                dev3->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
                dev3->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
                dev3->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
                dev3->SetTextureStageState(1, D3DTSS_COLORARG1, D3DTA_TEXTURE);
                dev3->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 0);
                dev3->SetTextureStageState(2, D3DTSS_COLOROP, D3DTOP_DISABLE);
                dev3->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTFG_POINT);
                dev3->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTFN_POINT);
                dev3->SetTextureStageState(1, D3DTSS_MAGFILTER, D3DTFG_POINT);
                dev3->SetTextureStageState(1, D3DTSS_MINFILTER, D3DTFN_POINT);
                vp3->Clear(1, &all, D3DCLEAR_TARGET);
                dev3->BeginScene();
                dev3->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX2,
                                    const_cast<LVT2*>(qt), 4, 0);
                dev3->EndScene();
                const DWORD tc = centre4();
                CHECK(near2(tc, 0xFF0000), "mesh: DX6 multi-stage TEXCOORDINDEX=0 on stage 1 (gpumesh): 0x%06lx (ff0000)",
                      tc);
                dev3->SetTexture(0, nullptr);
                dev3->SetTexture(1, nullptr);
                tex2->Release();
            } else {
                CHECK(false, "mesh: DX6 multi-stage TEXCOORDINDEX setup");
            }
            if (tsurf) tsurf->Release();
            // Perspective projection with D3DZB_USEW through gpumesh (no Z buffer needed for colour check,
            // exercises wEmulate + wProj gate).
            D3DMATRIX pr = {};
            pr._11 = pr._22 = pr._33 = pr._34 = 1.0f;
            pr._43 = -1.0f;
            dev3->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &pr);
            dev3->SetRenderState(D3DRENDERSTATE_ZENABLE, D3DZB_USEW);
            const LV qw[4] = {{-2, 2, 2.0f, 0xFF00FFFF}, {2, 2, 2.0f, 0xFF00FFFF}, {-2, -2, 2.0f, 0xFF00FFFF},
                              {2, -2, 2.0f, 0xFF00FFFF}};
            vp3->Clear(1, &all, D3DCLEAR_TARGET);
            dev3->BeginScene();
            dev3->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_DIFFUSE, const_cast<LV*>(qw), 4, 0);
            dev3->EndScene();
            const DWORD wc = centre4();
            dev3->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
            dev3->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &id);
            CHECK(near2(wc, 0x00FFFF), "mesh: DX6 perspective projection under D3DZB_USEW (gpumesh): 0x%06lx (00ffff)",
                  wc);
        } else {
            CHECK(false, "mesh: DX6 IDirect3DDevice3 setup (0x%08lx)", hr3);
        }
        if (vp3) vp3->Release();
        if (dev3) dev3->Release();
        if (rt4) rt4->Release();
        if (d3d3) d3d3->Release();
        if (dd4) dd4->Release();
    }
    light->Release();
    mat->Release();
    vp->Release();
    dev->Release();
    d3d->Release();
    rt->Release();
    dd->Release();
    DestroyWindow(hwnd);
    return 0;
}
