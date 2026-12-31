// ddtest: a Direct3D 7 device on a small target, for the tests of what it draws.
#pragma once

#include "ddtest.h"

inline DWORD PixelOf(IDirectDrawSurface7* s, int x, int y) {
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

    bool Open(const char* what, const GUID& kind = IID_IDirect3DHALDevice) {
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
        if (SUCCEEDED(hr)) hr = d3d->CreateDevice(kind, rt, &dev);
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
