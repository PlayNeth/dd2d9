// ddtest scale [aspect]: what resolution= and aspect= make of an exclusive-mode game's screen,
// read off the real one.
//   (none)   resolution=2x: a 640x360 mode's Direct3D frame has the edges it only has at
//            1280x720; a HUD written through Lock, one blitted and one drawn stay on whole
//            pixels, and leave the rest of the frame as Direct3D drew it; what the game reads
//            back is its own size.
//   aspect   aspect=4:3: a 320x200 mode is shown 4:3, bars at the sides, and the cursor told
//            in the mode's coordinates.
#include "ddtest.h"

namespace {

struct V {
    float x, y, z, rhw;
    DWORD c;
};

COLORREF At(int x, int y) {
    HDC dc = GetDC(nullptr);
    const COLORREF c = GetPixel(dc, x, y);
    ReleaseDC(nullptr, dc);
    return c;
}

}  // namespace

int RunScale(const char* cmd) {
    const bool aspect = strstr(cmd, "aspect") != nullptr;
    const int w = aspect ? 320 : 640, h = aspect ? 200 : 360;
    const int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    if (sw != 1280 || sh != 720) {
        fprintf(g_out, "SKIP scale: the screen is %dx%d, not 1280x720\n", sw, sh);
        return 0;
    }
    HWND hwnd = MakeWindow(WS_POPUP, 100, 100);
    IDirectDraw7* dd = nullptr;
    DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    HRESULT hr = dd->SetDisplayMode(DWORD(w), DWORD(h), 32, 0, 0);
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX | DDSCAPS_3DDEVICE;
    d.dwBackBufferCount = 1;
    IDirectDrawSurface7 *front = nullptr, *back = nullptr, *sprite = nullptr;
    if (SUCCEEDED(hr)) hr = dd->CreateSurface(&d, &front, nullptr);
    DDSCAPS2 caps = {};
    caps.dwCaps = DDSCAPS_BACKBUFFER;
    if (SUCCEEDED(hr)) hr = front->GetAttachedSurface(&caps, &back);
    IDirect3D7* d3d = nullptr;
    IDirect3DDevice7* dev = nullptr;
    if (SUCCEEDED(hr)) hr = dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
    if (SUCCEEDED(hr)) hr = d3d->CreateDevice(IID_IDirect3DHALDevice, back, &dev);
    CHECK(SUCCEEDED(hr), "scale: a %dx%d mode, a flip chain, a device (0x%08lx)", w, h, hr);
    if (SUCCEEDED(hr)) {
        D3DVIEWPORT7 vp = {0, 0, DWORD(w), DWORD(h), 0.0f, 1.0f};
        dev->SetViewport(&vp);
        dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        sprite = Make32(dd, 8, 8);
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dwFillColor = 0xFFFF00;
        if (sprite) sprite->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        const auto quad = [&](float x0, float y0, float x1, float y1, DWORD c) {
            V q[4] = {{x0, y0, 0.5f, 1, c}, {x1, y0, 0.5f, 1, c}, {x0, y1, 0.5f, 1, c}, {x1, y1, 0.5f, 1, c}};
            dev->BeginScene();
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, q, 4, 0);
            dev->EndScene();
        };
        DWORD half = 0, corner = 0;
        for (int f = 0; f < 6; f++) {
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF0000FF, 1.0f, 0);
            quad(100, 40, 200.5f, 80.5f, 0xFF00FF00);         // its right column and last row half covered
            quad(300, 40, 310, 50, 0xFFFF0000);                // a HUD drawn, on whole pixels
            V line[2] = {{100, 200, 0.5f, 1, 0xFFFFFFFF}, {140, 200, 0.5f, 1, 0xFFFFFFFF}}, dot = {200, 200, 0.5f, 1, 0xFFFFFFFF};
            dev->BeginScene();
            dev->DrawPrimitive(D3DPT_LINELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, line, 2, 0);
            dev->DrawPrimitive(D3DPT_POINTLIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, &dot, 1, 0);
            dev->EndScene();
            if (sprite) back->BltFast(20, 20, sprite, nullptr, DDBLTFAST_WAIT);
            // Another written through Lock, in two corners.
            DDSURFACEDESC2 l = {};
            l.dwSize = sizeof(l);
            if (SUCCEEDED(back->Lock(nullptr, &l, DDLOCK_WAIT, nullptr))) {
                const auto px = [&](int x, int y) -> DWORD& {
                    return reinterpret_cast<DWORD*>(static_cast<BYTE*>(l.lpSurface) + y * l.lPitch)[x];
                };
                half = px(150, 60) & 0xFFFFFF;
                corner = px(300, 40) & 0xFFFFFF;
                for (int y = 0; y < 8; y++)
                    for (int x = 0; x < 8; x++) px(x, y) = px(w - 1 - x, h - 1 - y) = 0xFFFFFF;
                back->Unlock(nullptr);
            }
            front->Flip(nullptr, DDFLIP_WAIT);
            Pump();
        }
        CHECK(half == 0x00FF00 && corner == 0xFF0000, "scale: read back at the game's size: 0x%06lx in the quad, 0x%06lx in the HUD's corner",
              half, corner);
        if (!aspect) {
            WaitShown([&] { return At(300, 120) == RGB(0, 255, 0); });
            const COLORREF in = At(400, 120), out = At(401, 120), row = At(300, 160), below = At(300, 161), first = At(200, 80),
                           before = At(199, 80);
            CHECK(in == RGB(0, 255, 0) && out == RGB(0, 0, 255) && row == RGB(0, 255, 0) && below == RGB(0, 0, 255) &&
                      first == RGB(0, 255, 0) && before == RGB(0, 0, 255),
                  "scale: a quad to x 200.5, y 80.5 ends inside a pixel of the game's: %06lx then %06lx across, %06lx then %06lx down; "
                  "starts at 100, 40: %06lx after %06lx",
                  in, out, row, below, first, before);
            const COLORREF a = At(600, 80), b = At(619, 99), c = At(599, 80), e = At(620, 99);
            CHECK(a == RGB(255, 0, 0) && b == RGB(255, 0, 0) && c == RGB(0, 0, 255) && e == RGB(0, 0, 255),
                  "scale: a HUD's quad on whole pixels covers those: %06lx %06lx inside, %06lx %06lx outside", a, b, c, e);
            int lit = 0, dotLit = 0;
            for (int y = 396; y < 406; y++) {
                for (int x = 190; x < 290; x++) lit += At(x, y) == RGB(255, 255, 255);
                for (int x = 396; x < 406; x++) dotLit += At(x, y) == RGB(255, 255, 255);
            }
            CHECK(lit == 160 && At(200, 400) == RGB(255, 255, 255) && At(279, 401) == RGB(255, 255, 255) && dotLit == 4 &&
                      At(400, 400) == RGB(255, 255, 255) && At(401, 401) == RGB(255, 255, 255),
                  "scale: a line of 40 pixels covers %d of the screen's (160), a point %d (4), at the pixels they had", lit, dotLit);
            // (Not the screen's first pixel: multisampled, a rasterizer without a guard band (lavapipe)
            // cuts half of it off everything at the target's edge.)
            const COLORREF s0 = At(40, 40), s1 = At(55, 55), s2 = At(56, 56), t0 = At(1, 1), t1 = At(15, 15), t2 = At(1279, 719),
                           t3 = At(1264, 704), t4 = At(1263, 703);
            CHECK(s0 == RGB(255, 255, 0) && s1 == s0 && s2 == RGB(0, 0, 255) && t0 == RGB(255, 255, 255) && t1 == t0 && t2 == t0 &&
                      t3 == t0 && t4 == RGB(0, 0, 255),
                  "scale: a blitted sprite (%06lx %06lx, past it %06lx) and what Lock wrote (%06lx %06lx, %06lx %06lx, past it %06lx)", s0,
                  s1, s2, t0, t1, t2, t3, t4);
        } else {
            WaitShown([&] { return At(640, 600) == RGB(0, 0, 255); });
            // 960x720 of 1280x720: 160 to 1119 (square pixels: 1152 wide, 64 to 1215).
            const COLORREF bar = At(150, 600), l0 = At(170, 600), r0 = At(1110, 600), bar2 = At(1130, 600);
            CHECK(bar == 0 && bar2 == 0 && l0 == RGB(0, 0, 255) && r0 == RGB(0, 0, 255),
                  "aspect: 320x200 shown 960x720: %06lx %06lx at its sides, %06lx %06lx past them", l0, r0, bar, bar2);
            SetCursorPos(160, 100);
            POINT p = {};
            GetCursorPos(&p);
            CHECK(abs(p.x - 160) <= 1 && abs(p.y - 100) <= 1, "aspect: the cursor set to 160,100 is told at %ld,%ld", p.x, p.y);
        }
        if (sprite) sprite->Release();
    }
    if (dev) dev->Release();
    if (d3d) d3d->Release();
    if (back) back->Release();
    if (front) front->Release();
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    dd->Release();
    DestroyWindow(hwnd);
    return g_fail;
}
