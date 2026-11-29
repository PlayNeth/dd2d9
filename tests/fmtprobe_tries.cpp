// fmtprobe: calls with NULL or invalid arguments, each in a process of its own.
#include "fmtprobe2.h"

struct Devices {
    IDirectDraw7* dd7 = nullptr;
    IDirect3D7* d3d7 = nullptr;
    IDirectDrawSurface7* rt7 = nullptr;
    IDirect3DDevice7* dev7 = nullptr;
    IDirectDraw* dd1 = nullptr;
    IDirectDraw4* dd4 = nullptr;
    IDirect3D3* d3d3 = nullptr;
    IDirectDrawSurface4* rt4 = nullptr;
    IDirect3DDevice3* dev3 = nullptr;
    IDirect3DViewport3* vp3 = nullptr;
};

static bool MakeDevices(Devices* d) {
    d->dd7 = NewDD7();
    if (!d->dd7) return false;
    d->dd7->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    d->dd7->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d->d3d7));
    d->rt7 = Make(d->dd7, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_SYSTEMMEMORY, 64, 64);
    if (d->d3d7 && d->rt7) d->d3d7->CreateDevice(IID_IDirect3DRGBDevice, d->rt7, &d->dev7);
    DirectDrawCreate(nullptr, &d->dd1, nullptr);
    if (!d->dd1) return false;
    d->dd1->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    d->dd1->QueryInterface(IID_IDirectDraw4, reinterpret_cast<void**>(&d->dd4));
    d->dd1->QueryInterface(IID_IDirect3D3, reinterpret_cast<void**>(&d->d3d3));
    if (d->dd4 && d->d3d3) {
        DDSURFACEDESC2 sd = {};
        sd.dwSize = sizeof(sd);
        sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
        sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_SYSTEMMEMORY;
        sd.dwWidth = sd.dwHeight = 64;
        d->dd4->CreateSurface(&sd, &d->rt4, nullptr);
        if (d->rt4) d->d3d3->CreateDevice(IID_IDirect3DRGBDevice, d->rt4, &d->dev3, nullptr);
        if (d->dev3 && SUCCEEDED(d->d3d3->CreateViewport(&d->vp3, nullptr))) {
            d->dev3->AddViewport(d->vp3);
            D3DVIEWPORT2 vd = {};
            vd.dwSize = sizeof(vd);
            vd.dwWidth = vd.dwHeight = 64;
            vd.dvClipX = -1.0f, vd.dvClipY = 1.0f, vd.dvClipWidth = vd.dvClipHeight = 2.0f;
            vd.dvMaxZ = 1.0f;
            d->vp3->SetViewport2(&vd);
            d->dev3->SetCurrentViewport(d->vp3);
        }
    }
    return d->dev7 && d->dev3;
}

struct Try {
    const char* name;
    HRESULT (*run)(Devices&);
};

static IDirect3DVertexBuffer7* Vb(Devices& d, DWORD fvf, DWORD caps = D3DVBCAPS_SYSTEMMEMORY) {
    D3DVERTEXBUFFERDESC vd = {};
    vd.dwSize = sizeof(vd);
    vd.dwCaps = caps;
    vd.dwFVF = fvf;
    vd.dwNumVertices = 8;
    IDirect3DVertexBuffer7* vb = nullptr;
    d.d3d7->CreateVertexBuffer(&vd, &vb, 0);
    return vb;
}

// A 64x64 system-memory 3D surface of the DirectDrawCreate object with no device on it, asked
// for a software device through one of its interfaces (`iid`); its IDirectDrawSurface4 is kept.
static IDirectDrawSurface4* g_deviceSurface4;
static HRESULT DeviceThroughSurface(Devices& d, REFIID iid) {
    DDSURFACEDESC sd = {};
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_SYSTEMMEMORY;
    sd.dwWidth = sd.dwHeight = 64;
    IDirectDrawSurface* s = nullptr;
    if (FAILED(d.dd1->CreateSurface(&sd, &s, nullptr))) return HRESULT(0xDEAD0002);
    s->QueryInterface(IID_IDirectDrawSurface4, reinterpret_cast<void**>(&g_deviceSurface4));
    IUnknown* through = nullptr;
    if (FAILED(s->QueryInterface(iid, reinterpret_cast<void**>(&through)))) return HRESULT(0xDEAD0003);
    void* dev = nullptr;
    return through->QueryInterface(IID_IDirect3DRGBDevice, &dev);
}

static const Try kTries[] = {
    // Direct3D 7, the RGB device.
    {"Device7::GetRenderState(ZENABLE, null)", [](Devices& d) { return d.dev7->GetRenderState(D3DRENDERSTATE_ZENABLE, nullptr); }},
    {"Device7::GetTransform(WORLD, null)", [](Devices& d) { return d.dev7->GetTransform(D3DTRANSFORMSTATE_WORLD, nullptr); }},
    {"Device7::SetTransform(WORLD, null)", [](Devices& d) { return d.dev7->SetTransform(D3DTRANSFORMSTATE_WORLD, nullptr); }},
    {"Device7::GetViewport(null)", [](Devices& d) { return d.dev7->GetViewport(nullptr); }},
    {"Device7::SetViewport(null)", [](Devices& d) { return d.dev7->SetViewport(nullptr); }},
    {"Device7::GetMaterial(null)", [](Devices& d) { return d.dev7->GetMaterial(nullptr); }},
    {"Device7::SetMaterial(null)", [](Devices& d) { return d.dev7->SetMaterial(nullptr); }},
    {"Device7::GetLight(0, null)", [](Devices& d) { return d.dev7->GetLight(0, nullptr); }},
    {"Device7::SetLight(0, null)", [](Devices& d) { return d.dev7->SetLight(0, nullptr); }},
    {"Device7::GetLightEnable(0, null)", [](Devices& d) { return d.dev7->GetLightEnable(0, nullptr); }},
    {"Device7::GetTexture(0, null)", [](Devices& d) { return d.dev7->GetTexture(0, nullptr); }},
    {"Device7::GetTextureStageState(0, COLOROP, null)",
     [](Devices& d) { return d.dev7->GetTextureStageState(0, D3DTSS_COLOROP, nullptr); }},
    {"Device7::GetCaps(null)", [](Devices& d) { return d.dev7->GetCaps(nullptr); }},
    {"Device7::GetClipStatus(null)", [](Devices& d) { return d.dev7->GetClipStatus(nullptr); }},
    {"Device7::GetClipPlane(0, null)", [](Devices& d) { return d.dev7->GetClipPlane(0, nullptr); }},
    {"Device7::GetRenderTarget(null)", [](Devices& d) { return d.dev7->GetRenderTarget(nullptr); }},
    {"Device7::GetDirect3D(null)", [](Devices& d) { return d.dev7->GetDirect3D(nullptr); }},
    {"Device7::EnumTextureFormats(null, null)", [](Devices& d) { return d.dev7->EnumTextureFormats(nullptr, nullptr); }},
    {"Device7::Clear(1, null, TARGET)", [](Devices& d) { return d.dev7->Clear(1, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0); }},
    {"Device7::Clear(0, null, 0)", [](Devices& d) { return d.dev7->Clear(0, nullptr, 0, 0, 1.0f, 0); }},
    {"Device7::Clear(0, null, ZBUFFER) with no Z buffer", [](Devices& d) { return d.dev7->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 1.0f, 0); }},
    {"Device7::Clear(0, null, STENCIL) with no Z buffer", [](Devices& d) { return d.dev7->Clear(0, nullptr, D3DCLEAR_STENCIL, 0, 1.0f, 0); }},
    {"Device7::SetRenderState(0, 1)", [](Devices& d) { return d.dev7->SetRenderState(D3DRENDERSTATETYPE(0), 1); }},
    {"Device7::GetRenderState(0)",
     [](Devices& d) {
         DWORD v = 0;
         return d.dev7->GetRenderState(D3DRENDERSTATETYPE(0), &v);
     }},
    {"Device7::SetRenderState(153, 1)", [](Devices& d) { return d.dev7->SetRenderState(D3DRENDERSTATETYPE(153), 1); }},
    {"Device7::GetRenderState(153)",
     [](Devices& d) {
         DWORD v = 0;
         return d.dev7->GetRenderState(D3DRENDERSTATETYPE(153), &v);
     }},
    {"Device7::SetRenderState(300, 1)", [](Devices& d) { return d.dev7->SetRenderState(D3DRENDERSTATETYPE(300), 1); }},
    {"Device7::GetRenderState(300)",
     [](Devices& d) {
         DWORD v = 0;
         return d.dev7->GetRenderState(D3DRENDERSTATETYPE(300), &v);
     }},
    {"Device7::SetTextureStageState(8, COLOROP, 1)", [](Devices& d) { return d.dev7->SetTextureStageState(8, D3DTSS_COLOROP, 1); }},
    {"Device7::SetTextureStageState(0, 0, 1)", [](Devices& d) { return d.dev7->SetTextureStageState(0, D3DTEXTURESTAGESTATETYPE(0), 1); }},
    {"Device7::SetTextureStageState(0, 30, 1)", [](Devices& d) { return d.dev7->SetTextureStageState(0, D3DTEXTURESTAGESTATETYPE(30), 1); }},
    {"Device7::SetTexture(8, null)", [](Devices& d) { return d.dev7->SetTexture(8, nullptr); }},
    {"Device7::SetTexture(0, a plain surface)",
     [](Devices& d) {
         IDirectDrawSurface7* s = Make(d.dd7, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 16, 16);
         return s ? d.dev7->SetTexture(0, s) : HRESULT(0xDEAD0002);
     }},
    {"Device7::SetTexture(0, the render target)", [](Devices& d) { return d.dev7->SetTexture(0, d.rt7); }},
    {"Device7::SetLight(0, type 0)",
     [](Devices& d) {
         D3DLIGHT7 l = {};
         l.dltType = D3DLIGHTTYPE(0);
         return d.dev7->SetLight(0, &l);
     }},
    {"Device7::SetLight(0, type 4)",
     [](Devices& d) {
         D3DLIGHT7 l = {};
         l.dltType = D3DLIGHTTYPE(4);
         return d.dev7->SetLight(0, &l);
     }},
    {"Device7::SetLight(0, type 5)",
     [](Devices& d) {
         D3DLIGHT7 l = {};
         l.dltType = D3DLIGHTTYPE(5);
         return d.dev7->SetLight(0, &l);
     }},
    {"Device7::SetLight(0, a point light with range 0 and no attenuation)",
     [](Devices& d) {
         D3DLIGHT7 l = {};
         l.dltType = D3DLIGHT_POINT;
         return d.dev7->SetLight(0, &l);
     }},
    {"Device7::LightEnable(5, TRUE) with no light 5 set", [](Devices& d) { return d.dev7->LightEnable(5, TRUE); }},
    {"Device7::GetLight(5) with no light 5 set",
     [](Devices& d) {
         D3DLIGHT7 l = {};
         return d.dev7->GetLight(5, &l);
     }},
    {"Device7::GetInfo(1, 40 bytes)",
     [](Devices& d) {
         BYTE b[64] = {};
         return d.dev7->GetInfo(1, b, 40);
     }},
    {"Device7::GetInfo(2, 40 bytes)",
     [](Devices& d) {
         BYTE b[64] = {};
         return d.dev7->GetInfo(2, b, 40);
     }},
    {"Device7::GetInfo(3, 20 bytes)",
     [](Devices& d) {
         BYTE b[64] = {};
         return d.dev7->GetInfo(3, b, 20);
     }},
    {"Device7::GetInfo(9, 16 bytes)",
     [](Devices& d) {
         BYTE b[64] = {};
         return d.dev7->GetInfo(9, b, 16);
     }},
    {"Device7::GetInfo(1, null, 0)", [](Devices& d) { return d.dev7->GetInfo(1, nullptr, 0); }},
    {"Device7::ApplyStateBlock(12345)", [](Devices& d) { return d.dev7->ApplyStateBlock(12345); }},
    {"Device7::CaptureStateBlock(12345)", [](Devices& d) { return d.dev7->CaptureStateBlock(12345); }},
    {"Device7::DeleteStateBlock(12345)", [](Devices& d) { return d.dev7->DeleteStateBlock(12345); }},
    {"Device7::ApplyStateBlock(0)", [](Devices& d) { return d.dev7->ApplyStateBlock(0); }},
    {"Device7::EndStateBlock without a Begin",
     [](Devices& d) {
         DWORD h = 0;
         return d.dev7->EndStateBlock(&h);
     }},
    {"Device7::CreateStateBlock(0)",
     [](Devices& d) {
         DWORD h = 0;
         return d.dev7->CreateStateBlock(D3DSTATEBLOCKTYPE(0), &h);
     }},
    {"Device7::EndScene without a BeginScene", [](Devices& d) { return d.dev7->EndScene(); }},
    {"Device7::BeginScene twice",
     [](Devices& d) {
         d.dev7->BeginScene();
         return d.dev7->BeginScene();
     }},
    {"Device7::DrawPrimitive outside a scene",
     [](Devices& d) {
         static D3DTLVERTEX v[3] = {};
         return d.dev7->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_TLVERTEX, v, 3, 0);
     }},
    {"Device7::DrawPrimitive with 0 vertices",
     [](Devices& d) {
         static D3DTLVERTEX v[3] = {};
         d.dev7->BeginScene();
         return d.dev7->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_TLVERTEX, v, 0, 0);
     }},
    {"Device7::DrawPrimitive with null vertices",
     [](Devices& d) {
         d.dev7->BeginScene();
         return d.dev7->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_TLVERTEX, nullptr, 3, 0);
     }},
    {"Device7::DrawPrimitive with primitive type 0",
     [](Devices& d) {
         static D3DTLVERTEX v[3] = {};
         d.dev7->BeginScene();
         return d.dev7->DrawPrimitive(D3DPRIMITIVETYPE(0), D3DFVF_TLVERTEX, v, 3, 0);
     }},
    {"Device7::DrawPrimitive with primitive type 7",
     [](Devices& d) {
         static D3DTLVERTEX v[3] = {};
         d.dev7->BeginScene();
         return d.dev7->DrawPrimitive(D3DPRIMITIVETYPE(7), D3DFVF_TLVERTEX, v, 3, 0);
     }},
    {"Device7::DrawPrimitive, a triangle list of 4 vertices",
     [](Devices& d) {
         static D3DTLVERTEX v[4] = {};
         d.dev7->BeginScene();
         return d.dev7->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_TLVERTEX, v, 4, 0);
     }},
    {"Device7::DrawPrimitive with FVF 0",
     [](Devices& d) {
         static D3DTLVERTEX v[3] = {};
         d.dev7->BeginScene();
         return d.dev7->DrawPrimitive(D3DPT_TRIANGLELIST, 0, v, 3, 0);
     }},
    {"Device7::DrawPrimitive with FVF XYZ | XYZRHW",
     [](Devices& d) {
         static float v[64] = {};
         d.dev7->BeginScene();
         return d.dev7->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZ | D3DFVF_XYZRHW, v, 3, 0);
     }},
    {"Device7::DrawPrimitive with 9 texture coordinate sets",
     [](Devices& d) {
         static float v[3 * 32] = {};
         d.dev7->BeginScene();
         return d.dev7->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | (9 << D3DFVF_TEXCOUNT_SHIFT), v, 3, 0);
     }},
    {"Device7::DrawPrimitive with FVF reserved bit 0x2000",
     [](Devices& d) {
         static float v[64] = {};
         d.dev7->BeginScene();
         return d.dev7->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | 0x2000, v, 3, 0);
     }},
    {"Device7::DrawIndexedPrimitive with an index past the vertices",
     [](Devices& d) {
         static D3DTLVERTEX v[3] = {};
         static WORD idx[3] = {0, 1, 9};
         d.dev7->BeginScene();
         return d.dev7->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, D3DFVF_TLVERTEX, v, 3, idx, 3, 0);
     }},
    {"Device7::DrawPrimitiveVB with a null buffer",
     [](Devices& d) {
         d.dev7->BeginScene();
         return d.dev7->DrawPrimitiveVB(D3DPT_TRIANGLELIST, nullptr, 0, 3, 0);
     }},
    {"Device7::DrawPrimitiveVB past the buffer's end",
     [](Devices& d) {
         IDirect3DVertexBuffer7* vb = Vb(d, D3DFVF_TLVERTEX);
         if (!vb) return HRESULT(0xDEAD0002);
         d.dev7->BeginScene();
         return d.dev7->DrawPrimitiveVB(D3DPT_TRIANGLELIST, vb, 6, 6, 0);
     }},
    {"Device7::DrawPrimitiveVB with the buffer locked",
     [](Devices& d) {
         IDirect3DVertexBuffer7* vb = Vb(d, D3DFVF_TLVERTEX);
         if (!vb) return HRESULT(0xDEAD0002);
         void* p = nullptr;
         vb->Lock(0, &p, nullptr);
         d.dev7->BeginScene();
         return d.dev7->DrawPrimitiveVB(D3DPT_TRIANGLELIST, vb, 0, 3, 0);
     }},
    {"Device7::Load(null, null, null, null, 0)", [](Devices& d) { return d.dev7->Load(nullptr, nullptr, nullptr, nullptr, 0); }},
    {"Device7::SetRenderTarget(null)", [](Devices& d) { return d.dev7->SetRenderTarget(nullptr, 0); }},
    {"Device7::SetClipPlane(40, plane)",
     [](Devices& d) {
         float p[4] = {0, 0, 1, 0};
         return d.dev7->SetClipPlane(40, p);
     }},
    {"Device7::ComputeSphereVisibility with null arrays", [](Devices& d) { return d.dev7->ComputeSphereVisibility(nullptr, nullptr, 1, 0, nullptr); }},
    {"Device7::ValidateDevice(null)", [](Devices& d) { return d.dev7->ValidateDevice(nullptr); }},
    {"Device7::PreLoad(null)", [](Devices& d) { return d.dev7->PreLoad(nullptr); }},
    {"Device7::PreLoad(a plain surface)",
     [](Devices& d) {
         IDirectDrawSurface7* s = Make(d.dd7, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 16, 16);
         return s ? d.dev7->PreLoad(s) : HRESULT(0xDEAD0002);
     }},
    {"Direct3D7::CreateVertexBuffer(null desc)",
     [](Devices& d) {
         IDirect3DVertexBuffer7* vb = nullptr;
         return d.d3d7->CreateVertexBuffer(nullptr, &vb, 0);
     }},
    {"Direct3D7::CreateVertexBuffer(null out)",
     [](Devices& d) {
         D3DVERTEXBUFFERDESC vd = {};
         vd.dwSize = sizeof(vd);
         vd.dwFVF = D3DFVF_XYZ;
         vd.dwNumVertices = 4;
         return d.d3d7->CreateVertexBuffer(&vd, nullptr, 0);
     }},
    {"Direct3D7::CreateVertexBuffer with size 0 in the desc",
     [](Devices& d) {
         D3DVERTEXBUFFERDESC vd = {};
         vd.dwFVF = D3DFVF_XYZ;
         vd.dwNumVertices = 4;
         IDirect3DVertexBuffer7* vb = nullptr;
         return d.d3d7->CreateVertexBuffer(&vd, &vb, 0);
     }},
    {"Direct3D7::CreateVertexBuffer with 0 vertices",
     [](Devices& d) {
         D3DVERTEXBUFFERDESC vd = {};
         vd.dwSize = sizeof(vd);
         vd.dwFVF = D3DFVF_XYZ;
         IDirect3DVertexBuffer7* vb = nullptr;
         return d.d3d7->CreateVertexBuffer(&vd, &vb, 0);
     }},
    {"Direct3D7::CreateVertexBuffer with 70000 vertices",
     [](Devices& d) {
         D3DVERTEXBUFFERDESC vd = {};
         vd.dwSize = sizeof(vd);
         vd.dwFVF = D3DFVF_XYZ;
         vd.dwNumVertices = 70000;
         IDirect3DVertexBuffer7* vb = nullptr;
         return d.d3d7->CreateVertexBuffer(&vd, &vb, 0);
     }},
    {"Direct3D7::CreateVertexBuffer with FVF 0",
     [](Devices& d) {
         D3DVERTEXBUFFERDESC vd = {};
         vd.dwSize = sizeof(vd);
         vd.dwNumVertices = 4;
         IDirect3DVertexBuffer7* vb = nullptr;
         return d.d3d7->CreateVertexBuffer(&vd, &vb, 0);
     }},
    {"Direct3D7::CreateVertexBuffer with flags 1",
     [](Devices& d) {
         D3DVERTEXBUFFERDESC vd = {};
         vd.dwSize = sizeof(vd);
         vd.dwFVF = D3DFVF_XYZ;
         vd.dwNumVertices = 4;
         IDirect3DVertexBuffer7* vb = nullptr;
         return d.d3d7->CreateVertexBuffer(&vd, &vb, 1);
     }},
    {"Direct3D7::EnumDevices(null)", [](Devices& d) { return d.d3d7->EnumDevices(nullptr, nullptr); }},
    {"Direct3D7::EnumZBufferFormats(RGB, null)", [](Devices& d) { return d.d3d7->EnumZBufferFormats(IID_IDirect3DRGBDevice, nullptr, nullptr); }},
    {"Direct3D7::EnumZBufferFormats(an unknown GUID)", [](Devices& d) { return d.d3d7->EnumZBufferFormats(IID_IDirectDraw, ZCb, nullptr); }},
    {"Direct3D7::CreateDevice(RGB, target, null)", [](Devices& d) { return d.d3d7->CreateDevice(IID_IDirect3DRGBDevice, d.rt7, nullptr); }},
    {"Direct3D7::CreateDevice(RGB, null surface)",
     [](Devices& d) {
         IDirect3DDevice7* dev = nullptr;
         return d.d3d7->CreateDevice(IID_IDirect3DRGBDevice, nullptr, &dev);
     }},
    {"Direct3D7::CreateDevice(an unknown GUID)",
     [](Devices& d) {
         IDirect3DDevice7* dev = nullptr;
         return d.d3d7->CreateDevice(IID_IDirectDraw, d.rt7, &dev);
     }},
    {"Direct3D7::CreateDevice(MMX)",
     [](Devices& d) {
         IDirect3DDevice7* dev = nullptr;
         return d.d3d7->CreateDevice(IID_IDirect3DMMXDevice, d.rt7, &dev);
     }},
    {"Direct3D7::CreateDevice(Ramp)",
     [](Devices& d) {
         IDirect3DDevice7* dev = nullptr;
         return d.d3d7->CreateDevice(IID_IDirect3DRampDevice, d.rt7, &dev);
     }},
    {"Direct3D7::CreateDevice(Reference)",
     [](Devices& d) {
         IDirect3DDevice7* dev = nullptr;
         return d.d3d7->CreateDevice(IID_IDirect3DRefDevice, d.rt7, &dev);
     }},
    {"Direct3D7::CreateDevice(HAL) on a system-memory target",
     [](Devices& d) {
         IDirect3DDevice7* dev = nullptr;
         return d.d3d7->CreateDevice(IID_IDirect3DHALDevice, d.rt7, &dev);
     }},
    {"Direct3D7::CreateDevice(RGB) on a video-memory target",
     [](Devices& d) {
         IDirectDrawSurface7* s = Make(d.dd7, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY, 64, 64);
         IDirect3DDevice7* dev = nullptr;
         return s ? d.d3d7->CreateDevice(IID_IDirect3DRGBDevice, s, &dev) : HRESULT(0xDEAD0002);
     }},
    {"Direct3D7::CreateDevice(RGB) on a target without DDSCAPS_3DDEVICE",
     [](Devices& d) {
         IDirectDrawSurface7* s = Make(d.dd7, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 64, 64);
         IDirect3DDevice7* dev = nullptr;
         return s ? d.d3d7->CreateDevice(IID_IDirect3DRGBDevice, s, &dev) : HRESULT(0xDEAD0002);
     }},
    {"Direct3D7::CreateDevice(RGB) a second time on the same target",
     [](Devices& d) {
         IDirect3DDevice7* dev = nullptr;
         return d.d3d7->CreateDevice(IID_IDirect3DRGBDevice, d.rt7, &dev);
     }},
    {"Direct3D7::EvictManagedTextures", [](Devices& d) { return d.d3d7->EvictManagedTextures(); }},
    {"VertexBuffer7::ProcessVertices from a transformed (XYZRHW) source",
     [](Devices& d) {
         IDirect3DVertexBuffer7 *dst = Vb(d, D3DFVF_TLVERTEX), *src = Vb(d, D3DFVF_TLVERTEX);
         return dst && src ? dst->ProcessVertices(D3DVOP_TRANSFORM, 0, 3, src, 0, d.dev7, 0) : HRESULT(0xDEAD0002);
     }},
    {"VertexBuffer7::ProcessVertices with CLIP into a DONOTCLIP buffer",
     [](Devices& d) {
         IDirect3DVertexBuffer7 *dst = Vb(d, D3DFVF_TLVERTEX, D3DVBCAPS_SYSTEMMEMORY | D3DVBCAPS_DONOTCLIP), *src = Vb(d, D3DFVF_XYZ);
         return dst && src ? dst->ProcessVertices(D3DVOP_TRANSFORM | D3DVOP_CLIP, 0, 3, src, 0, d.dev7, 0) : HRESULT(0xDEAD0002);
     }},
    {"VertexBuffer7::ProcessVertices into an untransformed buffer",
     [](Devices& d) {
         IDirect3DVertexBuffer7 *dst = Vb(d, D3DFVF_XYZ), *src = Vb(d, D3DFVF_XYZ);
         return dst && src ? dst->ProcessVertices(D3DVOP_TRANSFORM, 0, 3, src, 0, d.dev7, 0) : HRESULT(0xDEAD0002);
     }},
    {"VertexBuffer7::ProcessVertices with no operation flags",
     [](Devices& d) {
         IDirect3DVertexBuffer7 *dst = Vb(d, D3DFVF_TLVERTEX), *src = Vb(d, D3DFVF_XYZ);
         return dst && src ? dst->ProcessVertices(0, 0, 3, src, 0, d.dev7, 0) : HRESULT(0xDEAD0002);
     }},
    {"VertexBuffer7::ProcessVertices past the source's end",
     [](Devices& d) {
         IDirect3DVertexBuffer7 *dst = Vb(d, D3DFVF_TLVERTEX), *src = Vb(d, D3DFVF_XYZ);
         return dst && src ? dst->ProcessVertices(D3DVOP_TRANSFORM, 0, 6, src, 6, d.dev7, 0) : HRESULT(0xDEAD0002);
     }},
    {"VertexBuffer7::ProcessVertices with a null device",
     [](Devices& d) {
         IDirect3DVertexBuffer7 *dst = Vb(d, D3DFVF_TLVERTEX), *src = Vb(d, D3DFVF_XYZ);
         return dst && src ? dst->ProcessVertices(D3DVOP_TRANSFORM, 0, 3, src, 0, nullptr, 0) : HRESULT(0xDEAD0002);
     }},
    {"VertexBuffer7::ProcessVerticesStrided from transformed vertices",
     [](Devices& d) {
         IDirect3DVertexBuffer7* dst = Vb(d, D3DFVF_TLVERTEX);
         static D3DTLVERTEX v[3] = {};
         D3DDRAWPRIMITIVESTRIDEDDATA s = {};
         s.position.lpvData = v;
         s.position.dwStride = sizeof(D3DTLVERTEX);
         return dst ? dst->ProcessVerticesStrided(D3DVOP_TRANSFORM, 0, 3, &s, D3DFVF_XYZRHW, d.dev7, 0) : HRESULT(0xDEAD0002);
     }},
    {"VertexBuffer7::Lock twice",
     [](Devices& d) {
         IDirect3DVertexBuffer7* vb = Vb(d, D3DFVF_XYZ);
         void* p = nullptr;
         if (!vb) return HRESULT(0xDEAD0002);
         vb->Lock(0, &p, nullptr);
         return vb->Lock(0, &p, nullptr);
     }},
    {"VertexBuffer7::Unlock without a Lock",
     [](Devices& d) {
         IDirect3DVertexBuffer7* vb = Vb(d, D3DFVF_XYZ);
         return vb ? vb->Unlock() : HRESULT(0xDEAD0002);
     }},
    {"VertexBuffer7::Lock(null out)",
     [](Devices& d) {
         IDirect3DVertexBuffer7* vb = Vb(d, D3DFVF_XYZ);
         return vb ? vb->Lock(0, nullptr, nullptr) : HRESULT(0xDEAD0002);
     }},
    {"VertexBuffer7::Optimize, then Lock",
     [](Devices& d) {
         IDirect3DVertexBuffer7* vb = Vb(d, D3DFVF_XYZ);
         void* p = nullptr;
         if (!vb) return HRESULT(0xDEAD0002);
         const HRESULT o = vb->Optimize(d.dev7, 0);
         return FAILED(o) ? o : vb->Lock(0, &p, nullptr);
     }},
    {"VertexBuffer7::GetVertexBufferDesc(null)",
     [](Devices& d) {
         IDirect3DVertexBuffer7* vb = Vb(d, D3DFVF_XYZ);
         return vb ? vb->GetVertexBufferDesc(nullptr) : HRESULT(0xDEAD0002);
     }},
    // Direct3D 3, the RGB device.
    {"Device3::GetRenderState(ZENABLE, null)", [](Devices& d) { return d.dev3->GetRenderState(D3DRENDERSTATE_ZENABLE, nullptr); }},
    {"Device3::GetLightState(AMBIENT, null)", [](Devices& d) { return d.dev3->GetLightState(D3DLIGHTSTATE_AMBIENT, nullptr); }},
    {"Device3::SetLightState(0, 1)", [](Devices& d) { return d.dev3->SetLightState(D3DLIGHTSTATETYPE(0), 1); }},
    {"Device3::GetLightState(0)",
     [](Devices& d) {
         DWORD v = 0;
         return d.dev3->GetLightState(D3DLIGHTSTATETYPE(0), &v);
     }},
    {"Device3::SetLightState(9, 1)", [](Devices& d) { return d.dev3->SetLightState(D3DLIGHTSTATETYPE(9), 1); }},
    {"Device3::SetLightState(MATERIAL, 12345)", [](Devices& d) { return d.dev3->SetLightState(D3DLIGHTSTATE_MATERIAL, 12345); }},
    {"Device3::SetRenderState(0, 1)", [](Devices& d) { return d.dev3->SetRenderState(D3DRENDERSTATETYPE(0), 1); }},
    {"Device3::SetRenderState(136, 1)", [](Devices& d) { return d.dev3->SetRenderState(D3DRENDERSTATETYPE(136), 1); }},
    {"Device3::GetRenderState(136)",
     [](Devices& d) {
         DWORD v = 0;
         return d.dev3->GetRenderState(D3DRENDERSTATETYPE(136), &v);
     }},
    {"Device3::SetRenderState(300, 1)", [](Devices& d) { return d.dev3->SetRenderState(D3DRENDERSTATETYPE(300), 1); }},
    {"Device3::GetRenderState(300)",
     [](Devices& d) {
         DWORD v = 0;
         return d.dev3->GetRenderState(D3DRENDERSTATETYPE(300), &v);
     }},
    {"Device3::SetRenderState(TEXTUREHANDLE, 12345)", [](Devices& d) { return d.dev3->SetRenderState(D3DRENDERSTATE_TEXTUREHANDLE, 12345); }},
    {"Device3::GetTexture(0, null)", [](Devices& d) { return d.dev3->GetTexture(0, nullptr); }},
    {"Device3::SetTexture(8, null)", [](Devices& d) { return d.dev3->SetTexture(8, nullptr); }},
    {"Device3::GetCaps(null, null)", [](Devices& d) { return d.dev3->GetCaps(nullptr, nullptr); }},
    {"Device3::GetCaps with size 0 in both",
     [](Devices& d) {
         static D3DDEVICEDESC a, b;
         return d.dev3->GetCaps(&a, &b);
     }},
    {"Device3::GetCurrentViewport(null)", [](Devices& d) { return d.dev3->GetCurrentViewport(nullptr); }},
    {"Device3::SetCurrentViewport(null)", [](Devices& d) { return d.dev3->SetCurrentViewport(nullptr); }},
    {"Device3::AddViewport(null)", [](Devices& d) { return d.dev3->AddViewport(nullptr); }},
    {"Device3::AddViewport of the viewport it has", [](Devices& d) { return d.dev3->AddViewport(d.vp3); }},
    {"Device3::DeleteViewport(null)", [](Devices& d) { return d.dev3->DeleteViewport(nullptr); }},
    {"Device3::DeleteViewport of the current one", [](Devices& d) { return d.dev3->DeleteViewport(d.vp3); }},
    {"Device3::NextViewport(null, out, FIRST)",
     [](Devices& d) {
         IDirect3DViewport3* v = nullptr;
         return d.dev3->NextViewport(nullptr, &v, D3DNEXT_HEAD);
     }},
    {"Device3::NextViewport(null, out, NEXT)",
     [](Devices& d) {
         IDirect3DViewport3* v = nullptr;
         return d.dev3->NextViewport(nullptr, &v, D3DNEXT_NEXT);
     }},
    {"Device3::GetTransform(WORLD, null)", [](Devices& d) { return d.dev3->GetTransform(D3DTRANSFORMSTATE_WORLD, nullptr); }},
    {"Device3::MultiplyTransform(WORLD, null)", [](Devices& d) { return d.dev3->MultiplyTransform(D3DTRANSFORMSTATE_WORLD, nullptr); }},
    {"Device3::GetRenderTarget(null)", [](Devices& d) { return d.dev3->GetRenderTarget(nullptr); }},
    {"Device3::SetRenderTarget(null)", [](Devices& d) { return d.dev3->SetRenderTarget(nullptr, 0); }},
    {"Device3::GetStats(null)", [](Devices& d) { return d.dev3->GetStats(nullptr); }},
    {"Device3::GetStats",
     [](Devices& d) {
         D3DSTATS s = {};
         s.dwSize = sizeof(s);
         return d.dev3->GetStats(&s);
     }},
    {"Device3::EndScene without a BeginScene", [](Devices& d) { return d.dev3->EndScene(); }},
    {"Device3::BeginScene twice",
     [](Devices& d) {
         d.dev3->BeginScene();
         return d.dev3->BeginScene();
     }},
    {"Device3::Begin, then End with no vertices",
     [](Devices& d) {
         d.dev3->BeginScene();
         const HRESULT b = d.dev3->Begin(D3DPT_TRIANGLELIST, D3DFVF_TLVERTEX, 0);
         return FAILED(b) ? b : d.dev3->End(0);
     }},
    {"Device3::End without a Begin", [](Devices& d) { return d.dev3->End(0); }},
    {"Device3::Vertex without a Begin",
     [](Devices& d) {
         static D3DTLVERTEX v = {};
         return d.dev3->Vertex(&v);
     }},
    {"Device3::DrawPrimitive outside a scene",
     [](Devices& d) {
         static D3DTLVERTEX v[3] = {};
         return d.dev3->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_TLVERTEX, v, 3, 0);
     }},
    {"Device3::DrawPrimitive with no current viewport",
     [](Devices& d) {
         static D3DTLVERTEX v[3] = {};
         d.dev3->DeleteViewport(d.vp3);
         d.dev3->BeginScene();
         return d.dev3->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_TLVERTEX, v, 3, 0);
     }},
    {"Device3::DrawPrimitive with FVF 0",
     [](Devices& d) {
         static D3DTLVERTEX v[3] = {};
         d.dev3->BeginScene();
         return d.dev3->DrawPrimitive(D3DPT_TRIANGLELIST, 0, v, 3, 0);
     }},
    {"Device3::DrawPrimitive with 9 texture coordinate sets",
     [](Devices& d) {
         static float v[3 * 32] = {};
         d.dev3->BeginScene();
         return d.dev3->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | (9 << D3DFVF_TEXCOUNT_SHIFT), v, 3, 0);
     }},
    {"Device3::DrawPrimitive with null vertices",
     [](Devices& d) {
         d.dev3->BeginScene();
         return d.dev3->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_TLVERTEX, nullptr, 3, 0);
     }},
    {"Device3::ComputeSphereVisibility with null arrays", [](Devices& d) { return d.dev3->ComputeSphereVisibility(nullptr, nullptr, 1, 0, nullptr); }},
    {"Device3::ValidateDevice(null)", [](Devices& d) { return d.dev3->ValidateDevice(nullptr); }},
    {"Viewport3::Clear2(1, null, TARGET)", [](Devices& d) { return d.vp3->Clear2(1, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0); }},
    {"Viewport3::Clear2(0, null, TARGET)", [](Devices& d) { return d.vp3->Clear2(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0); }},
    {"Viewport3::Clear2 with ZBUFFER and no Z buffer",
     [](Devices& d) {
         D3DRECT r = {{0}, {0}, {64}, {64}};
         return d.vp3->Clear2(1, &r, D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
     }},
    {"Viewport3::Clear with no background material",
     [](Devices& d) {
         D3DRECT r = {{0}, {0}, {64}, {64}};
         return d.vp3->Clear(1, &r, D3DCLEAR_TARGET);
     }},
    {"Viewport3::Clear2 of a viewport on no device",
     [](Devices& d) {
         IDirect3DViewport3* vp = nullptr;
         d.d3d3->CreateViewport(&vp, nullptr);
         D3DRECT r = {{0}, {0}, {64}, {64}};
         return vp ? vp->Clear2(1, &r, D3DCLEAR_TARGET, 0, 1.0f, 0) : HRESULT(0xDEAD0002);
     }},
    {"Viewport3::GetViewport2 of a new viewport",
     [](Devices& d) {
         IDirect3DViewport3* vp = nullptr;
         d.d3d3->CreateViewport(&vp, nullptr);
         D3DVIEWPORT2 v = {};
         v.dwSize = sizeof(v);
         return vp ? vp->GetViewport2(&v) : HRESULT(0xDEAD0002);
     }},
    {"Viewport3::SetViewport2 of a viewport on no device",
     [](Devices& d) {
         IDirect3DViewport3* vp = nullptr;
         d.d3d3->CreateViewport(&vp, nullptr);
         D3DVIEWPORT2 v = {};
         v.dwSize = sizeof(v);
         v.dwWidth = v.dwHeight = 64;
         return vp ? vp->SetViewport2(&v) : HRESULT(0xDEAD0002);
     }},
    {"Viewport3::SetViewport2(null)", [](Devices& d) { return d.vp3->SetViewport2(nullptr); }},
    {"Viewport3::SetViewport2 with size 0",
     [](Devices& d) {
         D3DVIEWPORT2 v = {};
         return d.vp3->SetViewport2(&v);
     }},
    {"Viewport3::SetViewport2 larger than the target",
     [](Devices& d) {
         D3DVIEWPORT2 v = {};
         v.dwSize = sizeof(v);
         v.dwWidth = v.dwHeight = 200;
         v.dvClipWidth = v.dvClipHeight = 2.0f;
         v.dvMaxZ = 1.0f;
         return d.vp3->SetViewport2(&v);
     }},
    {"Viewport3::SetBackground(12345)", [](Devices& d) { return d.vp3->SetBackground(12345); }},
    {"Viewport3::GetBackground with none set",
     [](Devices& d) {
         D3DMATERIALHANDLE h = 0;
         BOOL valid = 7;
         return d.vp3->GetBackground(&h, &valid);
     }},
    {"Viewport3::AddLight(null)", [](Devices& d) { return d.vp3->AddLight(nullptr); }},
    {"Viewport3::DeleteLight(null)", [](Devices& d) { return d.vp3->DeleteLight(nullptr); }},
    {"Viewport3::TransformVertices with null data",
     [](Devices& d) {
         DWORD off = 0;
         return d.vp3->TransformVertices(1, nullptr, D3DTRANSFORM_UNCLIPPED, &off);
     }},
    {"Direct3D3::CreateMaterial(null)", [](Devices& d) { return d.d3d3->CreateMaterial(nullptr, nullptr); }},
    {"Direct3D3::CreateLight(null)", [](Devices& d) { return d.d3d3->CreateLight(nullptr, nullptr); }},
    {"Direct3D3::CreateViewport(null)", [](Devices& d) { return d.d3d3->CreateViewport(nullptr, nullptr); }},
    {"Direct3D3::FindDevice(null, null)", [](Devices& d) { return d.d3d3->FindDevice(nullptr, nullptr); }},
    {"Direct3D3::FindDevice with nothing asked for",
     [](Devices& d) {
         D3DFINDDEVICESEARCH s = {};
         s.dwSize = sizeof(s);
         D3DFINDDEVICERESULT r = {};
         r.dwSize = sizeof(r);
         return d.d3d3->FindDevice(&s, &r);
     }},
    {"Direct3D3::FindDevice for the Ramp GUID",
     [](Devices& d) {
         D3DFINDDEVICESEARCH s = {};
         s.dwSize = sizeof(s);
         s.dwFlags = D3DFDS_GUID;
         s.guid = IID_IDirect3DRampDevice;
         D3DFINDDEVICERESULT r = {};
         r.dwSize = sizeof(r);
         return d.d3d3->FindDevice(&s, &r);
     }},
    {"Direct3D3::FindDevice for the MMX GUID",
     [](Devices& d) {
         D3DFINDDEVICESEARCH s = {};
         s.dwSize = sizeof(s);
         s.dwFlags = D3DFDS_GUID;
         s.guid = IID_IDirect3DMMXDevice;
         D3DFINDDEVICERESULT r = {};
         r.dwSize = sizeof(r);
         return d.d3d3->FindDevice(&s, &r);
     }},
    {"Direct3D3::EnumDevices(null)", [](Devices& d) { return d.d3d3->EnumDevices(nullptr, nullptr); }},
    {"Direct3D3::CreateVertexBuffer(null desc)",
     [](Devices& d) {
         IDirect3DVertexBuffer* vb = nullptr;
         return d.d3d3->CreateVertexBuffer(nullptr, &vb, 0, nullptr);
     }},
    {"Direct3D3::CreateDevice(RGB, target, null)", [](Devices& d) { return d.d3d3->CreateDevice(IID_IDirect3DRGBDevice, d.rt4, nullptr, nullptr); }},
    {"Direct3D3::CreateDevice(Ramp)",
     [](Devices& d) {
         IDirect3DDevice3* dev = nullptr;
         return d.d3d3->CreateDevice(IID_IDirect3DRampDevice, d.rt4, &dev, nullptr);
     }},
    {"Direct3D3::CreateDevice(T&L HAL)",
     [](Devices& d) {
         IDirect3DDevice3* dev = nullptr;
         return d.d3d3->CreateDevice(IID_IDirect3DTnLHalDevice, d.rt4, &dev, nullptr);
     }},
    {"Direct3D3::CreateDevice(Reference)",
     [](Devices& d) {
         IDirect3DDevice3* dev = nullptr;
         return d.d3d3->CreateDevice(IID_IDirect3DRefDevice, d.rt4, &dev, nullptr);
     }},
    {"Direct3D3::CreateDevice(RGB) a second time on the same target",
     [](Devices& d) {
         IDirect3DDevice3* dev = nullptr;
         return d.d3d3->CreateDevice(IID_IDirect3DRGBDevice, d.rt4, &dev, nullptr);
     }},
    {"Direct3D3::EvictManagedTextures", [](Devices& d) { return d.d3d3->EvictManagedTextures(); }},
    {"Direct3D::Initialize (IDirect3D)",
     [](Devices& d) {
         IDirect3D* d1 = nullptr;
         d.dd1->QueryInterface(IID_IDirect3D, reinterpret_cast<void**>(&d1));
         return d1 ? d1->Initialize(IID_IDirect3D) : HRESULT(0xDEAD0002);
     }},
    // DirectDraw.
    {"DirectDraw7::CreateSurface(null desc)",
     [](Devices& d) {
         IDirectDrawSurface7* s = nullptr;
         return d.dd7->CreateSurface(nullptr, &s, nullptr);
     }},
    {"DirectDraw7::CreateSurface(null out)",
     [](Devices& d) {
         DDSURFACEDESC2 sd = {};
         sd.dwSize = sizeof(sd);
         sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
         sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN;
         sd.dwWidth = sd.dwHeight = 16;
         return d.dd7->CreateSurface(&sd, nullptr, nullptr);
     }},
    {"DirectDraw7::CreateSurface with a DDSURFACEDESC-sized desc",
     [](Devices& d) {
         DDSURFACEDESC2 sd = {};
         sd.dwSize = sizeof(DDSURFACEDESC);
         sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
         sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN;
         sd.dwWidth = sd.dwHeight = 16;
         IDirectDrawSurface7* s = nullptr;
         return d.dd7->CreateSurface(&sd, &s, nullptr);
     }},
    {"DirectDraw7::CreateSurface 0x0",
     [](Devices& d) {
         HRESULT hr = E_FAIL;
         Make(d.dd7, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 0, 0, nullptr, &hr);
         return hr;
     }},
    {"DirectDraw7::CreateSurface 70000x1 in system memory",
     [](Devices& d) {
         HRESULT hr = E_FAIL;
         Make(d.dd7, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 70000, 1, nullptr, &hr);
         return hr;
     }},
    {"DirectDraw7::CreateSurface with no caps",
     [](Devices& d) {
         HRESULT hr = E_FAIL;
         Make(d.dd7, 0, 16, 16, nullptr, &hr);
         return hr;
     }},
    {"DirectDraw7::CreateSurface, a texture of 17x9",
     [](Devices& d) {
         HRESULT hr = E_FAIL;
         Make(d.dd7, DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY, 17, 9, nullptr, &hr);
         return hr;
     }},
    {"DirectDraw7::CreateSurface, a managed texture with SYSTEMMEMORY",
     [](Devices& d) {
         HRESULT hr = E_FAIL;
         Make(d.dd7, DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY, 16, 16, nullptr, &hr, DDSCAPS2_TEXTUREMANAGE);
         return hr;
     }},
    {"DirectDraw7::CreateSurface, TEXTUREMANAGE without TEXTURE",
     [](Devices& d) {
         HRESULT hr = E_FAIL;
         Make(d.dd7, DDSCAPS_OFFSCREENPLAIN, 16, 16, nullptr, &hr, DDSCAPS2_TEXTUREMANAGE);
         return hr;
     }},
    {"DirectDraw7::CreateSurface, a primary in system memory",
     [](Devices& d) {
         DDSURFACEDESC2 sd = {};
         sd.dwSize = sizeof(sd);
         sd.dwFlags = DDSD_CAPS;
         sd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_SYSTEMMEMORY;
         IDirectDrawSurface7* s = nullptr;
         return d.dd7->CreateSurface(&sd, &s, nullptr);
     }},
    {"DirectDraw7::CreateSurface, a flipping primary in normal mode",
     [](Devices& d) {
         DDSURFACEDESC2 sd = {};
         sd.dwSize = sizeof(sd);
         sd.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
         sd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX;
         sd.dwBackBufferCount = 1;
         IDirectDrawSurface7* s = nullptr;
         return d.dd7->CreateSurface(&sd, &s, nullptr);
     }},
    {"DirectDraw7::CreateSurface, a second primary",
     [](Devices& d) {
         DDSURFACEDESC2 sd = {};
         sd.dwSize = sizeof(sd);
         sd.dwFlags = DDSD_CAPS;
         sd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
         IDirectDrawSurface7 *a = nullptr, *b = nullptr;
         d.dd7->CreateSurface(&sd, &a, nullptr);
         return d.dd7->CreateSurface(&sd, &b, nullptr);
     }},
    {"DirectDraw7::SetDisplayMode in normal mode", [](Devices& d) { return d.dd7->SetDisplayMode(640, 480, 16, 0, 0); }},
    {"DirectDraw7::RestoreDisplayMode in normal mode", [](Devices& d) { return d.dd7->RestoreDisplayMode(); }},
    {"DirectDraw7::SetCooperativeLevel(null, EXCLUSIVE | FULLSCREEN)",
     [](Devices& d) { return d.dd7->SetCooperativeLevel(nullptr, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN); }},
    {"DirectDraw7::SetCooperativeLevel(null, 0)", [](Devices& d) { return d.dd7->SetCooperativeLevel(nullptr, 0); }},
    {"DirectDraw7::SetCooperativeLevel(null, NORMAL | EXCLUSIVE)",
     [](Devices& d) { return d.dd7->SetCooperativeLevel(nullptr, DDSCL_NORMAL | DDSCL_EXCLUSIVE); }},
    {"DirectDraw7::SetCooperativeLevel(null, FULLSCREEN)", [](Devices& d) { return d.dd7->SetCooperativeLevel(nullptr, DDSCL_FULLSCREEN); }},
    {"DirectDraw7::SetCooperativeLevel(null, NORMAL | FPUSETUP | MULTITHREADED)",
     [](Devices& d) { return d.dd7->SetCooperativeLevel(nullptr, DDSCL_NORMAL | DDSCL_FPUSETUP | DDSCL_MULTITHREADED); }},
    {"DirectDraw7::SetCooperativeLevel(null, 0x20)", [](Devices& d) { return d.dd7->SetCooperativeLevel(nullptr, 0x20); }},
    {"DirectDraw7::SetCooperativeLevel(null, NORMAL | 0x20)", [](Devices& d) { return d.dd7->SetCooperativeLevel(nullptr, DDSCL_NORMAL | 0x20); }},
    {"DirectDraw7::TestCooperativeLevel before any SetCooperativeLevel",
     [](Devices&) {
         IDirectDraw7* dd = NewDD7();
         return dd ? dd->TestCooperativeLevel() : HRESULT(0xDEAD0002);
     }},
    {"DirectDraw7::CreateSurface before any SetCooperativeLevel",
     [](Devices&) {
         IDirectDraw7* dd = NewDD7();
         HRESULT hr = E_FAIL;
         if (dd) Make(dd, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 16, 16, nullptr, &hr);
         return hr;
     }},
    {"DirectDraw7::GetCaps(null, null)", [](Devices& d) { return d.dd7->GetCaps(nullptr, nullptr); }},
    {"DirectDraw7::GetDisplayMode(null)", [](Devices& d) { return d.dd7->GetDisplayMode(nullptr); }},
    {"DirectDraw7::GetFourCCCodes(null, null)", [](Devices& d) { return d.dd7->GetFourCCCodes(nullptr, nullptr); }},
    {"DirectDraw7::GetAvailableVidMem(null caps)",
     [](Devices& d) {
         DWORD a = 0, b = 0;
         return d.dd7->GetAvailableVidMem(nullptr, &a, &b);
     }},
    {"DirectDraw7::GetAvailableVidMem for SYSTEMMEMORY",
     [](Devices& d) {
         DDSCAPS2 c = {DDSCAPS_SYSTEMMEMORY, 0, 0, {0}};
         DWORD a = 0, b = 0;
         return d.dd7->GetAvailableVidMem(&c, &a, &b);
     }},
    {"DirectDraw7::GetScanLine(null)", [](Devices& d) { return d.dd7->GetScanLine(nullptr); }},
    {"DirectDraw7::GetVerticalBlankStatus(null)", [](Devices& d) { return d.dd7->GetVerticalBlankStatus(nullptr); }},
    {"DirectDraw7::WaitForVerticalBlank(0)", [](Devices& d) { return d.dd7->WaitForVerticalBlank(0, nullptr); }},
    {"DirectDraw7::GetGDISurface with no primary",
     [](Devices& d) {
         IDirectDrawSurface7* s = nullptr;
         return d.dd7->GetGDISurface(&s);
     }},
    {"DirectDraw7::FlipToGDISurface in normal mode", [](Devices& d) { return d.dd7->FlipToGDISurface(); }},
    {"DirectDraw7::Compact", [](Devices& d) { return d.dd7->Compact(); }},
    {"DirectDraw7::Initialize", [](Devices& d) { return d.dd7->Initialize(nullptr); }},
    {"DirectDraw7::DuplicateSurface of a system-memory surface",
     [](Devices& d) {
         IDirectDrawSurface7* s = Make(d.dd7, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 16, 16);
         IDirectDrawSurface7* dup = nullptr;
         return s ? d.dd7->DuplicateSurface(s, &dup) : HRESULT(0xDEAD0002);
     }},
    {"DirectDraw7::GetSurfaceFromDC(null)",
     [](Devices& d) {
         IDirectDrawSurface7* s = nullptr;
         return d.dd7->GetSurfaceFromDC(nullptr, &s);
     }},
    {"DirectDraw7::EvaluateMode(0)",
     [](Devices& d) {
         DWORD secs = 0;
         return d.dd7->EvaluateMode(0, &secs);
     }},
    {"DirectDraw7::StartModeTest(null, 0, 0)", [](Devices& d) { return d.dd7->StartModeTest(nullptr, 0, 0); }},
    {"DirectDraw7::CreateClipper(1)",
     [](Devices& d) {
         IDirectDrawClipper* c = nullptr;
         return d.dd7->CreateClipper(1, &c, nullptr);
     }},
    {"DirectDraw7::CreatePalette(8BIT, null entries)",
     [](Devices& d) {
         IDirectDrawPalette* p = nullptr;
         return d.dd7->CreatePalette(DDPCAPS_8BIT, nullptr, &p, nullptr);
     }},
    // Surfaces.
    {"Surface7::Lock(null desc)", [](Devices& d) { return d.rt7->Lock(nullptr, nullptr, DDLOCK_WAIT, nullptr); }},
    {"Surface7::Lock with size 0 in the desc",
     [](Devices& d) {
         DDSURFACEDESC2 sd = {};
         return d.rt7->Lock(nullptr, &sd, DDLOCK_WAIT, nullptr);
     }},
    {"Surface7::Lock twice",
     [](Devices& d) {
         DDSURFACEDESC2 sd = {};
         sd.dwSize = sizeof(sd);
         d.rt7->Lock(nullptr, &sd, DDLOCK_WAIT, nullptr);
         return d.rt7->Lock(nullptr, &sd, DDLOCK_WAIT, nullptr);
     }},
    {"Surface7::Lock of two different rectangles",
     [](Devices& d) {
         DDSURFACEDESC2 sd = {};
         sd.dwSize = sizeof(sd);
         RECT a = {0, 0, 8, 8}, b = {16, 16, 24, 24};
         d.rt7->Lock(&a, &sd, DDLOCK_WAIT, nullptr);
         return d.rt7->Lock(&b, &sd, DDLOCK_WAIT, nullptr);
     }},
    {"Surface7::Lock of a rectangle past the surface",
     [](Devices& d) {
         DDSURFACEDESC2 sd = {};
         sd.dwSize = sizeof(sd);
         RECT a = {32, 32, 100, 100};
         return d.rt7->Lock(&a, &sd, DDLOCK_WAIT, nullptr);
     }},
    {"Surface7::Lock of an empty rectangle",
     [](Devices& d) {
         DDSURFACEDESC2 sd = {};
         sd.dwSize = sizeof(sd);
         RECT a = {8, 8, 8, 8};
         return d.rt7->Lock(&a, &sd, DDLOCK_WAIT, nullptr);
     }},
    {"Surface7::Unlock without a Lock", [](Devices& d) { return d.rt7->Unlock(nullptr); }},
    {"Surface7::Unlock with another rectangle than was locked",
     [](Devices& d) {
         DDSURFACEDESC2 sd = {};
         sd.dwSize = sizeof(sd);
         RECT a = {0, 0, 8, 8}, b = {16, 16, 24, 24};
         d.rt7->Lock(&a, &sd, DDLOCK_WAIT, nullptr);
         return d.rt7->Unlock(&b);
     }},
    {"Surface7::GetDC twice",
     [](Devices& d) {
         HDC a = nullptr, b = nullptr;
         d.rt7->GetDC(&a);
         return d.rt7->GetDC(&b);
     }},
    {"Surface7::GetDC while locked",
     [](Devices& d) {
         DDSURFACEDESC2 sd = {};
         sd.dwSize = sizeof(sd);
         d.rt7->Lock(nullptr, &sd, DDLOCK_WAIT, nullptr);
         HDC a = nullptr;
         return d.rt7->GetDC(&a);
     }},
    {"Surface7::Lock while a DC is out",
     [](Devices& d) {
         HDC a = nullptr;
         d.rt7->GetDC(&a);
         DDSURFACEDESC2 sd = {};
         sd.dwSize = sizeof(sd);
         return d.rt7->Lock(nullptr, &sd, DDLOCK_WAIT, nullptr);
     }},
    {"Surface7::Blt while the destination is locked",
     [](Devices& d) {
         DDSURFACEDESC2 sd = {};
         sd.dwSize = sizeof(sd);
         d.rt7->Lock(nullptr, &sd, DDLOCK_WAIT, nullptr);
         DDBLTFX fx = {};
         fx.dwSize = sizeof(fx);
         return d.rt7->Blt(nullptr, nullptr, nullptr, DDBLT_WAIT | DDBLT_COLORFILL, &fx);
     }},
    {"Surface7::ReleaseDC(null)", [](Devices& d) { return d.rt7->ReleaseDC(nullptr); }},
    {"Surface7::ReleaseDC of a DC that isn't its own",
     [](Devices& d) {
         HDC dc = GetDC(nullptr);
         return d.rt7->ReleaseDC(dc);
     }},
    {"Surface7::Flip on a surface that doesn't flip", [](Devices& d) { return d.rt7->Flip(nullptr, DDFLIP_WAIT); }},
    {"Surface7::Restore of a surface that isn't lost", [](Devices& d) { return d.rt7->Restore(); }},
    {"Surface7::SetColorKey(SRCBLT, null)", [](Devices& d) { return d.rt7->SetColorKey(DDCKEY_SRCBLT, nullptr); }},
    {"Surface7::SetColorKey(0, key)",
     [](Devices& d) {
         DDCOLORKEY k = {};
         return d.rt7->SetColorKey(0, &k);
     }},
    {"Surface7::SetColorKey(SRCBLT | DESTBLT, key)",
     [](Devices& d) {
         DDCOLORKEY k = {};
         return d.rt7->SetColorKey(DDCKEY_SRCBLT | DDCKEY_DESTBLT, &k);
     }},
    {"Surface7::SetColorKey(SRCBLT | COLORSPACE, a range)",
     [](Devices& d) {
         DDCOLORKEY k = {1, 5};
         return d.rt7->SetColorKey(DDCKEY_SRCBLT | DDCKEY_COLORSPACE, &k);
     }},
    {"Surface7::SetColorKey(SRCOVERLAY, key) on a plain surface",
     [](Devices& d) {
         DDCOLORKEY k = {};
         return d.rt7->SetColorKey(DDCKEY_SRCOVERLAY, &k);
     }},
    {"Surface7::GetColorKey(SRCBLT) with none set",
     [](Devices& d) {
         DDCOLORKEY k = {};
         return d.rt7->GetColorKey(DDCKEY_SRCBLT, &k);
     }},
    {"Surface7::GetPalette with none set",
     [](Devices& d) {
         IDirectDrawPalette* p = nullptr;
         return d.rt7->GetPalette(&p);
     }},
    {"Surface7::GetClipper with none set",
     [](Devices& d) {
         IDirectDrawClipper* c = nullptr;
         return d.rt7->GetClipper(&c);
     }},
    {"Surface7::SetPalette of an 8-bit palette on a surface that isn't palettized",
     [](Devices& d) {
         PALETTEENTRY e[256] = {};
         IDirectDrawPalette* p = nullptr;
         d.dd7->CreatePalette(DDPCAPS_8BIT, e, &p, nullptr);
         return p ? d.rt7->SetPalette(p) : HRESULT(0xDEAD0002);
     }},
    {"Surface7::AddAttachedSurface of itself", [](Devices& d) { return d.rt7->AddAttachedSurface(d.rt7); }},
    {"Surface7::AddAttachedSurface of a plain surface",
     [](Devices& d) {
         IDirectDrawSurface7* s = Make(d.dd7, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 64, 64);
         return s ? d.rt7->AddAttachedSurface(s) : HRESULT(0xDEAD0002);
     }},
    {"Surface7::AddAttachedSurface of a Z buffer of another size",
     [](Devices& d) {
         DDSURFACEDESC2 zd = {};
         zd.dwSize = sizeof(zd);
         zd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
         zd.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | DDSCAPS_SYSTEMMEMORY;
         zd.dwWidth = zd.dwHeight = 32;
         zd.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
         zd.ddpfPixelFormat.dwFlags = DDPF_ZBUFFER;
         zd.ddpfPixelFormat.dwZBufferBitDepth = 16;
         zd.ddpfPixelFormat.dwZBitMask = 0xFFFF;
         IDirectDrawSurface7* z = nullptr;
         d.dd7->CreateSurface(&zd, &z, nullptr);
         return z ? d.rt7->AddAttachedSurface(z) : HRESULT(0xDEAD0002);
     }},
    {"Surface7::AddAttachedSurface of a second Z buffer",
     [](Devices& d) {
         DDSURFACEDESC2 zd = {};
         zd.dwSize = sizeof(zd);
         zd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
         zd.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | DDSCAPS_SYSTEMMEMORY;
         zd.dwWidth = zd.dwHeight = 64;
         zd.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
         zd.ddpfPixelFormat.dwFlags = DDPF_ZBUFFER;
         zd.ddpfPixelFormat.dwZBufferBitDepth = 16;
         zd.ddpfPixelFormat.dwZBitMask = 0xFFFF;
         IDirectDrawSurface7 *a = nullptr, *b = nullptr;
         d.dd7->CreateSurface(&zd, &a, nullptr);
         d.dd7->CreateSurface(&zd, &b, nullptr);
         if (!a || !b) return HRESULT(0xDEAD0002);
         d.rt7->AddAttachedSurface(a);
         return d.rt7->AddAttachedSurface(b);
     }},
    {"Surface7::DeleteAttachedSurface of a surface that isn't attached",
     [](Devices& d) {
         IDirectDrawSurface7* s = Make(d.dd7, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 64, 64);
         return s ? d.rt7->DeleteAttachedSurface(0, s) : HRESULT(0xDEAD0002);
     }},
    {"Surface7::DeleteAttachedSurface(null) with nothing attached", [](Devices& d) { return d.rt7->DeleteAttachedSurface(0, nullptr); }},
    {"Surface7::GetAttachedSurface with nothing attached",
     [](Devices& d) {
         DDSCAPS2 c = {DDSCAPS_ZBUFFER, 0, 0, {0}};
         IDirectDrawSurface7* s = nullptr;
         return d.rt7->GetAttachedSurface(&c, &s);
     }},
    {"Surface7::SetSurfaceDesc on a surface with its own memory",
     [](Devices& d) {
         static DWORD mem[64 * 64];
         DDSURFACEDESC2 sd = {};
         sd.dwSize = sizeof(sd);
         sd.dwFlags = DDSD_LPSURFACE;
         sd.lpSurface = mem;
         return d.rt7->SetSurfaceDesc(&sd, 0);
     }},
    {"Surface7::SetPrivateData, then GetPrivateData with a buffer too small",
     [](Devices& d) {
         DWORD v = 5, out = 0, size = 2;
         d.rt7->SetPrivateData(IID_IDirectDraw, &v, sizeof(v), 0);
         return d.rt7->GetPrivateData(IID_IDirectDraw, &out, &size);
     }},
    {"Surface7::GetPrivateData of a tag never set",
     [](Devices& d) {
         DWORD out = 0, size = sizeof(out);
         return d.rt7->GetPrivateData(IID_IDirectDraw, &out, &size);
     }},
    {"Surface7::FreePrivateData of a tag never set", [](Devices& d) { return d.rt7->FreePrivateData(IID_IDirectDraw); }},
    {"Surface7::ChangeUniquenessValue", [](Devices& d) { return d.rt7->ChangeUniquenessValue(); }},
    {"Surface7::PageLock, then PageUnlock twice",
     [](Devices& d) {
         d.rt7->PageLock(0);
         d.rt7->PageUnlock(0);
         return d.rt7->PageUnlock(0);
     }},
    {"Surface7::GetBltStatus(0)", [](Devices& d) { return d.rt7->GetBltStatus(0); }},
    {"Surface7::GetFlipStatus(DDGFS_CANFLIP) on a surface that doesn't flip", [](Devices& d) { return d.rt7->GetFlipStatus(DDGFS_CANFLIP); }},
    {"Surface7::IsLost", [](Devices& d) { return d.rt7->IsLost(); }},
    {"Surface7::Initialize", [](Devices& d) { return d.rt7->Initialize(nullptr, nullptr); }},
    {"Surface7::UpdateOverlay on a plain surface", [](Devices& d) { return d.rt7->UpdateOverlay(nullptr, d.rt7, nullptr, DDOVER_SHOW, nullptr); }},
    {"Surface7::BltBatch", [](Devices& d) { return d.rt7->BltBatch(nullptr, 0, 0); }},
    {"Surface7::QueryInterface for IDirect3DRGBDevice",
     [](Devices& d) {
         void* p = nullptr;
         return d.rt7->QueryInterface(IID_IDirect3DRGBDevice, &p);
     }},
    {"Surface7::QueryInterface for IDirect3DTexture2",
     [](Devices& d) {
         void* p = nullptr;
         return d.rt7->QueryInterface(IID_IDirect3DTexture2, &p);
     }},
    {"Surface7::QueryInterface for IDirectDrawSurface",
     [](Devices& d) {
         void* p = nullptr;
         return d.rt7->QueryInterface(IID_IDirectDrawSurface, &p);
     }},
    {"Surface4::QueryInterface for IDirect3DRGBDevice",
     [](Devices& d) {
         void* p = nullptr;
         return d.rt4->QueryInterface(IID_IDirect3DRGBDevice, &p);
     }},
    {"Surface4::QueryInterface for IDirect3DHALDevice (system memory)",
     [](Devices& d) {
         void* p = nullptr;
         return d.rt4->QueryInterface(IID_IDirect3DHALDevice, &p);
     }},
    {"Surface4::QueryInterface for IDirect3DTexture2",
     [](Devices& d) {
         void* p = nullptr;
         return d.rt4->QueryInterface(IID_IDirect3DTexture2, &p);
     }},
    {"Surface4::QueryInterface for IDirectDrawSurface7",
     [](Devices& d) {
         void* p = nullptr;
         return d.rt4->QueryInterface(IID_IDirectDrawSurface7, &p);
     }},
    {"Surface4::QueryInterface for IDirect3DDevice2 (the interface, not a device GUID)",
     [](Devices& d) {
         void* p = nullptr;
         return d.rt4->QueryInterface(IID_IDirect3DDevice2, &p);
     }},
    {"DirectDraw (v1)::QueryInterface for IDirectDraw7",
     [](Devices& d) {
         void* p = nullptr;
         return d.dd1->QueryInterface(IID_IDirectDraw7, &p);
     }},
    {"DirectDraw7::QueryInterface for IDirectDraw",
     [](Devices& d) {
         void* p = nullptr;
         return d.dd7->QueryInterface(IID_IDirectDraw, &p);
     }},
    {"DirectDraw7::QueryInterface for IDirect3D",
     [](Devices& d) {
         void* p = nullptr;
         return d.dd7->QueryInterface(IID_IDirect3D, &p);
     }},
    {"DirectDraw7::QueryInterface for IDirect3D2",
     [](Devices& d) {
         void* p = nullptr;
         return d.dd7->QueryInterface(IID_IDirect3D2, &p);
     }},
    {"DirectDraw7::QueryInterface for IDirectDrawGammaControl",
     [](Devices& d) {
         void* p = nullptr;
         return d.dd7->QueryInterface(IID_IDirectDrawGammaControl, &p);
     }},
    {"DirectDraw7::QueryInterface for IDirectDrawColorControl",
     [](Devices& d) {
         void* p = nullptr;
         return d.dd7->QueryInterface(IID_IDirectDrawColorControl, &p);
     }},
    {"Surface7::QueryInterface for IDirectDrawColorControl",
     [](Devices& d) {
         void* p = nullptr;
         return d.rt7->QueryInterface(IID_IDirectDrawColorControl, &p);
     }},
    // Follow-ups to the first runs on Windows XP.
    {"Device3::Index without a Begin", [](Devices& d) { return d.dev3->Index(0); }},
    {"Device3::Vertex after a Begin and its End",
     [](Devices& d) {
         static D3DTLVERTEX v[3] = {};
         d.dev3->BeginScene();
         d.dev3->Begin(D3DPT_TRIANGLELIST, D3DFVF_TLVERTEX, 0);
         for (D3DTLVERTEX& x : v) d.dev3->Vertex(&x);
         d.dev3->End(0);
         return d.dev3->Vertex(&v[0]);
     }},
    {"Device3::Index after a BeginIndexed and its End",
     [](Devices& d) {
         static D3DTLVERTEX v[3] = {};
         d.dev3->BeginScene();
         d.dev3->BeginIndexed(D3DPT_TRIANGLELIST, D3DFVF_TLVERTEX, v, 3, 0);
         for (WORD i = 0; i < 3; i++) d.dev3->Index(i);
         d.dev3->End(0);
         return d.dev3->Index(0);
     }},
    {"Device3::Index after a Begin (not indexed) and its End",
     [](Devices& d) {
         static D3DTLVERTEX v[3] = {};
         d.dev3->BeginScene();
         d.dev3->Begin(D3DPT_TRIANGLELIST, D3DFVF_TLVERTEX, 0);
         for (D3DTLVERTEX& x : v) d.dev3->Vertex(&x);
         d.dev3->End(0);
         return d.dev3->Index(0);
     }},
    {"Device3::Index inside a Begin (not indexed)",
     [](Devices& d) {
         d.dev3->BeginScene();
         d.dev3->Begin(D3DPT_TRIANGLELIST, D3DFVF_TLVERTEX, 0);
         return d.dev3->Index(0);
     }},
    {"Device3::End after a Begin with 2 vertices of a triangle list",
     [](Devices& d) {
         static D3DTLVERTEX v[2] = {};
         d.dev3->BeginScene();
         d.dev3->Begin(D3DPT_TRIANGLELIST, D3DFVF_TLVERTEX, 0);
         for (D3DTLVERTEX& x : v) d.dev3->Vertex(&x);
         return d.dev3->End(0);
     }},
    {"Device7::GetRenderState(255)",
     [](Devices& d) {
         DWORD v = 0;
         return d.dev7->GetRenderState(D3DRENDERSTATETYPE(255), &v);
     }},
    {"Device7::GetRenderState(256)",
     [](Devices& d) {
         DWORD v = 0;
         return d.dev7->GetRenderState(D3DRENDERSTATETYPE(256), &v);
     }},
    {"Device7::GetRenderState(287)",
     [](Devices& d) {
         DWORD v = 0;
         return d.dev7->GetRenderState(D3DRENDERSTATETYPE(287), &v);
     }},
    {"Device7::GetRenderState(288)",
     [](Devices& d) {
         DWORD v = 0;
         return d.dev7->GetRenderState(D3DRENDERSTATETYPE(288), &v);
     }},
    {"Device7::GetRenderState(1000)",
     [](Devices& d) {
         DWORD v = 0;
         return d.dev7->GetRenderState(D3DRENDERSTATETYPE(1000), &v);
     }},
    {"Device7::SetRenderState(256, 1)", [](Devices& d) { return d.dev7->SetRenderState(D3DRENDERSTATETYPE(256), 1); }},
    {"Device7::SetRenderState(1000, 1)", [](Devices& d) { return d.dev7->SetRenderState(D3DRENDERSTATETYPE(1000), 1); }},
    {"Device7::GetInfo(4, 16 bytes)",
     [](Devices& d) {
         BYTE b[64] = {};
         return d.dev7->GetInfo(4, b, 16);
     }},
    {"Device7::GetInfo(0, 16 bytes)",
     [](Devices& d) {
         BYTE b[64] = {};
         return d.dev7->GetInfo(0, b, 16);
     }},
    {"Device7::DrawIndexedPrimitive with primitive type 0",
     [](Devices& d) {
         static D3DTLVERTEX v[3] = {};
         static WORD idx[3] = {0, 1, 2};
         d.dev7->BeginScene();
         return d.dev7->DrawIndexedPrimitive(D3DPRIMITIVETYPE(0), D3DFVF_TLVERTEX, v, 3, idx, 3, 0);
     }},
    {"Device3::DrawPrimitive with primitive type 0",
     [](Devices& d) {
         static D3DTLVERTEX v[3] = {};
         d.dev3->BeginScene();
         return d.dev3->DrawPrimitive(D3DPRIMITIVETYPE(0), D3DFVF_TLVERTEX, v, 3, 0);
     }},
    {"Direct3D3::CreateVertexBuffer with 0 vertices",
     [](Devices& d) {
         D3DVERTEXBUFFERDESC vd = {};
         vd.dwSize = sizeof(vd);
         vd.dwCaps = D3DVBCAPS_SYSTEMMEMORY;
         vd.dwFVF = D3DFVF_XYZ;
         IDirect3DVertexBuffer* vb = nullptr;
         return d.d3d3->CreateVertexBuffer(&vd, &vb, 0, nullptr);
     }},
    {"IDirectDrawSurface (a 3D surface without a device)::QueryInterface for IDirect3DRGBDevice",
     [](Devices& d) { return DeviceThroughSurface(d, IID_IDirectDrawSurface); }},
    {"IDirectDrawSurface2 of such a surface::QueryInterface for IDirect3DRGBDevice",
     [](Devices& d) { return DeviceThroughSurface(d, IID_IDirectDrawSurface2); }},
    {"IDirectDrawSurface3 of such a surface::QueryInterface for IDirect3DRGBDevice",
     [](Devices& d) { return DeviceThroughSurface(d, IID_IDirectDrawSurface3); }},
    {"IDirectDrawSurface4 of such a surface::QueryInterface for IDirect3DRGBDevice",
     [](Devices& d) { return DeviceThroughSurface(d, IID_IDirectDrawSurface4); }},
    {"IDirectDrawSurface7 of such a surface::QueryInterface for IDirect3DRGBDevice",
     [](Devices& d) { return DeviceThroughSurface(d, IID_IDirectDrawSurface7); }},
    {"IDirectDrawSurface4 of such a surface::QueryInterface for IDirect3DRGBDevice, after IDirectDrawSurface gave one",
     [](Devices& d) {
         DeviceThroughSurface(d, IID_IDirectDrawSurface);
         void* dev = nullptr;
         return g_deviceSurface4 ? g_deviceSurface4->QueryInterface(IID_IDirect3DRGBDevice, &dev) : E_FAIL;
     }},
};

int FmtprobeTry(const char* cmd, CreateExFn createEx) {
    g_createEx = createEx;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    const int n = atoi(cmd);
    if (n < 0 || n >= int(sizeof(kTries) / sizeof(kTries[0]))) return int(0xDEAD0000);
    Devices d;
    if (!MakeDevices(&d)) return int(0xDEAD0001);
    return int(kTries[n].run(d));
}

void BadArguments() {
    P("\nCalls with missing or invalid arguments, each in a process of its own (the call's result; or how the process ended):\n");
    char exe[MAX_PATH];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    for (int i = 0; i < int(sizeof(kTries) / sizeof(kTries[0])); i++) {
        char cmd[MAX_PATH + 32];
        snprintf(cmd, sizeof(cmd), "\"%s\" try %d", exe, i);
        STARTUPINFOA si = {};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi = {};
        if (!CreateProcessA(nullptr, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            P("  %s: the process could not be started (%lu)\n", kTries[i].name, GetLastError());
            continue;
        }
        DWORD code = 0;
        if (WaitForSingleObject(pi.hProcess, 20000) != WAIT_OBJECT_0) {
            TerminateProcess(pi.hProcess, 1);
            P("  %s: no answer in 20 seconds\n", kTries[i].name);
        } else {
            GetExitCodeProcess(pi.hProcess, &code);
            if ((code & 0xFFFF0000) == 0xDEAD0000) P("  %s: could not be set up (%lu)\n", kTries[i].name, code & 0xFFFF);
            else if ((code >> 28) == 0xC) P("  %s: crashed (exception 0x%08lx)\n", kTries[i].name, code);
            else P("  %s: 0x%08lx\n", kTries[i].name, code);
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

// ---------------------------------------------------------------- follow-ups
// What the first runs on Windows XP left open.
