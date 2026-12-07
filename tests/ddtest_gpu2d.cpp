// ddtest gpu2d: Blts onto a render target Direct3D drew into, drawn there by dd2d9 (gpu2d=on)
// or on the CPU after reading it back (gpu2d=off), alike: plain and source-keyed BltFast, a
// keyed Blt through a clipper of two rectangles, a source changed between two of its blits,
// colour fills (one through the clipper), and a Direct3D draw after them over one (drawn on top: the blits keep their place). The
// target is read back and every pixel compared with what those steps make (dd2d9's own
// expectations: a copy is the source's value, a key's pixels left alone), in 16 and 32 bits.
#include "ddtest.h"

#include <algorithm>
#include <initializer_list>
#include <vector>

namespace {

constexpr int kW = 64, kH = 64, kS = 16;

void Format(DDPIXELFORMAT* pf, int bpp) {
    memset(pf, 0, sizeof(*pf));
    pf->dwSize = sizeof(*pf);
    pf->dwFlags = DDPF_RGB;
    pf->dwRGBBitCount = DWORD(bpp);
    pf->dwRBitMask = bpp == 16 ? 0xF800 : 0xFF0000;
    pf->dwGBitMask = bpp == 16 ? 0x07E0 : 0x00FF00;
    pf->dwBBitMask = bpp == 16 ? 0x001F : 0x0000FF;
}

// A D3D colour (pure channels only: exact in 16 bits) as the target's pixel value.
DWORD Pixel(DWORD argb, int bpp) {
    if (bpp == 32) return argb & 0xFFFFFF;
    return ((argb >> 8) & 0xF800) | ((argb >> 5) & 0x07E0) | ((argb >> 3) & 0x001F);
}

struct Img {
    int bpp;
    std::vector<DWORD> px = std::vector<DWORD>(kW * kH);
    DWORD& at(int x, int y) { return px[size_t(y) * kW + x]; }
};

DWORD SrcValue(int x, int y, int bpp, DWORD key, int gen) {
    const DWORD mask = bpp == 16 ? 0xFFFF : 0xFFFFFF;
    if ((x + y) % 3 == 0) return key;
    DWORD v = (DWORD(x) * 0x0A0B0Cu + DWORD(y) * 0x010305u + DWORD(gen) * 0x404040u) & mask;
    if (v == key) v ^= 1;
    return v;
}

void Fill(IDirectDrawSurface7* s, int bpp, DWORD key, int gen) {
    DDSURFACEDESC2 ld = {};
    ld.dwSize = sizeof(ld);
    if (FAILED(s->Lock(nullptr, &ld, DDLOCK_WAIT, nullptr))) return;
    for (int y = 0; y < kS; y++)
        for (int x = 0; x < kS; x++) {
            BYTE* row = static_cast<BYTE*>(ld.lpSurface) + y * ld.lPitch;
            const DWORD v = SrcValue(x, y, bpp, key, gen);
            if (bpp == 16) reinterpret_cast<WORD*>(row)[x] = WORD(v);
            else reinterpret_cast<DWORD*>(row)[x] = v;
        }
    s->Unlock(nullptr);
}

// The source (generation gen) at (dx, dy) of the model, from its (sx, sy) w x h, keyed or not,
// within `clip` (left, top, right, bottom).
void Blit(Img& m, int dx, int dy, int sx, int sy, int w, int h, bool keyed, DWORD key, int gen, const RECT& clip) {
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const int px = dx + x, py = dy + y;
            if (px < clip.left || px >= clip.right || py < clip.top || py >= clip.bottom) continue;
            const DWORD v = SrcValue(sx + x, sy + y, m.bpp, key, gen);
            if (keyed && v == key) continue;
            m.at(px, py) = v;
        }
}

struct V {
    float x, y, z, rhw;
    DWORD c;
};

void Quad(IDirect3DDevice7* dev, float x0, float y0, float x1, float y1, DWORD c) {
    const V q[4] = {{x0, y0, 0.5f, 1, c}, {x1, y0, 0.5f, 1, c}, {x0, y1, 0.5f, 1, c}, {x1, y1, 0.5f, 1, c}};
    dev->BeginScene();
    dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, const_cast<V*>(q), 4, 0);
    dev->EndScene();
}

void RunBpp(IDirectDraw7* dd, int bpp) {
    DDSURFACEDESC2 sd = {};
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
    sd.dwWidth = kW;
    sd.dwHeight = kH;
    Format(&sd.ddpfPixelFormat, bpp);
    IDirectDrawSurface7* rt = nullptr;
    IDirectDrawSurface7* src = nullptr;
    IDirect3D7* d3d = nullptr;
    IDirect3DDevice7* dev = nullptr;
    IDirectDrawClipper* clipper = nullptr;
    HRESULT hr = dd->CreateSurface(&sd, &rt, nullptr);
    DDSURFACEDESC2 ss = sd;
    ss.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    ss.dwWidth = ss.dwHeight = kS;
    if (SUCCEEDED(hr)) hr = dd->CreateSurface(&ss, &src, nullptr);
    if (SUCCEEDED(hr)) hr = dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
    if (SUCCEEDED(hr)) hr = d3d->CreateDevice(IID_IDirect3DHALDevice, rt, &dev);
    if (SUCCEEDED(hr)) hr = dd->CreateClipper(0, &clipper, nullptr);
    CHECK(SUCCEEDED(hr), "gpu2d %d-bit: a render target, a source, a device, a clipper (0x%08lx)", bpp, hr);
    if (SUCCEEDED(hr)) {
        const DWORD key = bpp == 16 ? 0xF81F : 0xFF00FF;
        DDCOLORKEY ck = {key, key};
        src->SetColorKey(DDCKEY_SRCBLT, &ck);
        Fill(src, bpp, key, 0);
        D3DVIEWPORT7 vp = {0, 0, kW, kH, 0.0f, 1.0f};
        dev->SetViewport(&vp);
        dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        Img m{bpp};
        const DWORD blue = 0xFF0000FF, green = 0xFF00FF00, red = 0xFFFF0000;
        const RECT all = {0, 0, kW, kH};
        // Direct3D's frame: blue, the left half green.
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, blue, 1.0f, 0);
        Quad(dev, 0, 0, 32, kH, green);
        for (int y = 0; y < kH; y++)
            for (int x = 0; x < kW; x++) m.at(x, y) = Pixel(x < 32 ? green : blue, bpp);
        // a) keyed, b) plain, part of the source
        HRESULT b1 = rt->BltFast(4, 4, src, nullptr, DDBLTFAST_SRCCOLORKEY | DDBLTFAST_WAIT);
        Blit(m, 4, 4, 0, 0, kS, kS, true, key, 0, all);
        RECT part = {2, 3, 10, 11};
        HRESULT b2 = rt->BltFast(24, 4, src, &part, DDBLTFAST_NOCOLORKEY | DDBLTFAST_WAIT);
        Blit(m, 24, 4, 2, 3, 8, 8, false, key, 0, all);
        // c) the source changed, blitted again
        Fill(src, bpp, key, 1);
        HRESULT b3 = rt->BltFast(44, 4, src, nullptr, DDBLTFAST_SRCCOLORKEY | DDBLTFAST_WAIT);
        Blit(m, 44, 4, 0, 0, kS, kS, true, key, 1, all);
        // d) keyed Blt through a clipper of two rectangles
        struct {
            RGNDATAHEADER h;
            RECT r[2];
        } rgn = {};
        rgn.h.dwSize = sizeof(rgn.h);
        rgn.h.iType = RDH_RECTANGLES;
        rgn.h.nCount = 2;
        rgn.h.nRgnSize = sizeof(rgn.r);
        rgn.r[0] = {0, 30, 36, 50};
        rgn.r[1] = {40, 30, kW, 50};
        rgn.h.rcBound = {0, 30, kW, 50};
        clipper->SetClipList(reinterpret_cast<RGNDATA*>(&rgn), 0);
        rt->SetClipper(clipper);
        RECT dst = {28, 28, 28 + kS, 28 + kS};
        HRESULT b4 = rt->Blt(&dst, src, nullptr, DDBLT_KEYSRC | DDBLT_WAIT, nullptr);
        Blit(m, 28, 28, 0, 0, kS, kS, true, key, 1, rgn.r[0]);
        Blit(m, 28, 28, 0, 0, kS, kS, true, key, 1, rgn.r[1]);
        // e) colour fills, one through the clipper, values not pure colours
        const DWORD fill1 = bpp == 16 ? 0x1234 : 0x123456, fill2 = bpp == 16 ? 0xA5C3 : 0xA5C3E1;
        DDBLTFX bfx = {};
        bfx.dwSize = sizeof(bfx);
        bfx.dwFillColor = fill1;
        RECT band = {0, 40, kW, 48};
        HRESULT b5 = rt->Blt(&band, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &bfx);
        for (const RECT& r : rgn.r)
            for (int y = std::max<LONG>(r.top, band.top); y < std::min<LONG>(r.bottom, band.bottom); y++)
                for (int x = std::max<LONG>(r.left, band.left); x < std::min<LONG>(r.right, band.right); x++) m.at(x, y) = fill1;
        rt->SetClipper(nullptr);
        bfx.dwFillColor = fill2;
        RECT box = {50, 52, 62, 60};
        HRESULT b6 = rt->Blt(&box, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &bfx);
        for (int y = box.top; y < box.bottom; y++)
            for (int x = box.left; x < box.right; x++) m.at(x, y) = fill2;
        // f) Direct3D after them, over a corner of a)
        Quad(dev, 4, 4, 10, 10, red);
        for (int y = 4; y < 10; y++)
            for (int x = 4; x < 10; x++) m.at(x, y) = Pixel(red, bpp);
        CHECK(SUCCEEDED(b1) && SUCCEEDED(b2) && SUCCEEDED(b3) && SUCCEEDED(b4) && SUCCEEDED(b5) && SUCCEEDED(b6),
              "gpu2d %d-bit: the blits and fills succeed (0x%08lx 0x%08lx 0x%08lx 0x%08lx 0x%08lx 0x%08lx)", bpp, b1, b2, b3,
              b4, b5, b6);
        DDSURFACEDESC2 ld = {};
        ld.dwSize = sizeof(ld);
        int wrong = 0, fx = -1, fy = -1;
        DWORD got = 0, want = 0;
        if (SUCCEEDED(rt->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
            for (int y = 0; y < kH; y++)
                for (int x = 0; x < kW; x++) {
                    const BYTE* row = static_cast<const BYTE*>(ld.lpSurface) + y * ld.lPitch;
                    const DWORD v = bpp == 16 ? reinterpret_cast<const WORD*>(row)[x] : reinterpret_cast<const DWORD*>(row)[x] & 0xFFFFFF;
                    if (v != m.at(x, y)) {
                        if (!wrong++) fx = x, fy = y, got = v, want = m.at(x, y);
                    }
                }
            rt->Unlock(nullptr);
        }
        CHECK(wrong == 0, "gpu2d %d-bit: every pixel as the blits and draws make it: %d wrong (first at %d,%d: 0x%06lx, "
              "dd2d9's own: 0x%06lx)", bpp, wrong, fx, fy, got, want);
    }
    if (clipper) clipper->Release();
    if (dev) dev->Release();
    if (d3d) d3d->Release();
    if (src) src->Release();
    if (rt) rt->Release();
}

// Stretched, shrunk and mirrored blits onto a render target Direct3D drew into, one through
// a clipper of two rectangles, compared with the same blits into a surface in system memory
// (the CPU's blitter, whose choice of source pixels is XP's, measured): every pixel the same.
void RunStretch(IDirectDraw7* dd, int bpp) {
    DDSURFACEDESC2 sd = {};
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
    sd.dwWidth = kW;
    sd.dwHeight = kH;
    Format(&sd.ddpfPixelFormat, bpp);
    DDSURFACEDESC2 md = sd;
    md.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    DDSURFACEDESC2 ss = sd;
    ss.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    ss.dwWidth = ss.dwHeight = kS;
    IDirectDrawSurface7 *rt = nullptr, *mem = nullptr, *src = nullptr;
    IDirect3D7* d3d = nullptr;
    IDirect3DDevice7* dev = nullptr;
    IDirectDrawClipper *c1 = nullptr, *c2 = nullptr;
    HRESULT hr = dd->CreateSurface(&sd, &rt, nullptr);
    if (SUCCEEDED(hr)) hr = dd->CreateSurface(&md, &mem, nullptr);
    if (SUCCEEDED(hr)) hr = dd->CreateSurface(&ss, &src, nullptr);
    if (SUCCEEDED(hr)) hr = dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
    if (SUCCEEDED(hr)) hr = d3d->CreateDevice(IID_IDirect3DHALDevice, rt, &dev);
    if (SUCCEEDED(hr)) hr = dd->CreateClipper(0, &c1, nullptr);
    if (SUCCEEDED(hr)) hr = dd->CreateClipper(0, &c2, nullptr);
    CHECK(SUCCEEDED(hr), "gpu2d stretch %d-bit: a render target, a surface in system memory, a source (0x%08lx)", bpp, hr);
    if (SUCCEEDED(hr)) {
        const DWORD key = bpp == 16 ? 0xF81F : 0xFF00FF;
        DDCOLORKEY ck = {key, key};
        src->SetColorKey(DDCKEY_SRCBLT, &ck);
        Fill(src, bpp, key, 0);
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF0000FF, 1.0f, 0);
        DDBLTFX bfx = {};
        bfx.dwSize = sizeof(bfx);
        bfx.dwFillColor = Pixel(0xFF0000FF, bpp);
        mem->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &bfx);
        struct {
            RGNDATAHEADER h;
            RECT r[2];
        } rgn = {};
        rgn.h.dwSize = sizeof(rgn.h);
        rgn.h.iType = RDH_RECTANGLES;
        rgn.h.nCount = 2;
        rgn.h.nRgnSize = sizeof(rgn.r);
        rgn.r[0] = {0, 40, 29, kH};
        rgn.r[1] = {33, 40, kW, kH};
        rgn.h.rcBound = {0, 40, kW, kH};
        c1->SetClipList(reinterpret_cast<RGNDATA*>(&rgn), 0);
        c2->SetClipList(reinterpret_cast<RGNDATA*>(&rgn), 0);
        HRESULT r[2][5];
        IDirectDrawSurface7* both[2] = {rt, mem};
        for (int k = 0; k < 2; k++) {
            IDirectDrawSurface7* t = both[k];
            RECT up = {2, 2, 39, 25};  // 16x16 to 37x23, keyed
            r[k][0] = t->Blt(&up, src, nullptr, DDBLT_KEYSRC | DDBLT_WAIT, nullptr);
            RECT down = {42, 2, 49, 11}, part = {1, 2, 15, 16};  // 14x14 to 7x9
            r[k][1] = t->Blt(&down, src, &part, DDBLT_WAIT, nullptr);
            DDBLTFX mfx = {};
            mfx.dwSize = sizeof(mfx);
            mfx.dwDDFX = DDBLTFX_MIRRORLEFTRIGHT | DDBLTFX_MIRRORUPDOWN;
            RECT mir = {44, 18, 60, 34};  // 1:1 mirrored both ways, keyed
            r[k][2] = t->Blt(&mir, src, nullptr, DDBLT_DDFX | DDBLT_KEYSRC | DDBLT_WAIT, &mfx);
            mfx.dwDDFX = DDBLTFX_MIRRORLEFTRIGHT;
            RECT mir2 = {2, 28, 27, 38};  // stretched and mirrored left-right
            r[k][3] = t->Blt(&mir2, src, nullptr, DDBLT_DDFX | DDBLT_WAIT, &mfx);
            t->SetClipper(k ? c2 : c1);
            RECT clipped = {5, 36, 57, 63};  // stretched across the clipper's gap
            r[k][4] = t->Blt(&clipped, src, nullptr, DDBLT_KEYSRC | DDBLT_WAIT, nullptr);
            t->SetClipper(nullptr);
        }
        bool okAll = true;
        for (int k = 0; k < 2; k++)
            for (int i = 0; i < 5; i++) okAll &= SUCCEEDED(r[k][i]);
        CHECK(okAll, "gpu2d stretch %d-bit: the blits succeed on both", bpp);
        DDSURFACEDESC2 la = {}, lb = {};
        la.dwSize = lb.dwSize = sizeof(la);
        int wrong = 0, fx = -1, fy = -1;
        DWORD got = 0, want = 0;
        const DWORD mask = bpp == 16 ? 0xFFFF : 0xFFFFFF;
        if (SUCCEEDED(rt->Lock(nullptr, &la, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
            if (SUCCEEDED(mem->Lock(nullptr, &lb, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                for (int y = 0; y < kH; y++)
                    for (int x = 0; x < kW; x++) {
                        const BYTE* ra = static_cast<const BYTE*>(la.lpSurface) + y * la.lPitch;
                        const BYTE* rb = static_cast<const BYTE*>(lb.lpSurface) + y * lb.lPitch;
                        const DWORD va = (bpp == 16 ? reinterpret_cast<const WORD*>(ra)[x] : reinterpret_cast<const DWORD*>(ra)[x]) & mask;
                        const DWORD vb = (bpp == 16 ? reinterpret_cast<const WORD*>(rb)[x] : reinterpret_cast<const DWORD*>(rb)[x]) & mask;
                        if (va != vb && !wrong++) fx = x, fy = y, got = va, want = vb;
                    }
                mem->Unlock(nullptr);
            }
            rt->Unlock(nullptr);
        }
        CHECK(wrong == 0, "gpu2d stretch %d-bit: the render target as the CPU's blits make it: %d wrong (first at %d,%d: "
              "0x%06lx, the CPU's 0x%06lx)", bpp, wrong, fx, fy, got, want);
    }
    for (IUnknown* u : std::initializer_list<IUnknown*>{c1, c2, dev, d3d, src, mem, rt})
        if (u) u->Release();
}

// A flip chain in exclusive mode drawn by DirectDraw alone (gpu2d keeps its buffers on the
// GPU): each frame a fill and sprites, flipped; both buffers read back after two frames, then
// a third frame drawn after those reads (the CPU's copies newest again) and read back.
constexpr int kFw = 640, kFh = 480;

struct Frame {
    int bpp;
    std::vector<DWORD> px = std::vector<DWORD>(size_t(kFw) * kFh);
    DWORD& at(int x, int y) { return px[size_t(y) * kFw + x]; }
};

void DrawFrame(IDirectDrawSurface7* back, IDirectDrawSurface7* src, Frame& m, DWORD fill, DWORD key, int n) {
    DDBLTFX bfx = {};
    bfx.dwSize = sizeof(bfx);
    bfx.dwFillColor = fill;
    back->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &bfx);
    std::fill(m.px.begin(), m.px.end(), fill);
    for (int i = 0; i < 40; i++) {
        const int x = (i * 53 + n * 17) % (kFw - kS), y = (i * 31 + n * 7) % (kFh - kS);
        const bool keyed = i % 4 != 3;
        back->BltFast(DWORD(x), DWORD(y), src, nullptr, (keyed ? DDBLTFAST_SRCCOLORKEY : DDBLTFAST_NOCOLORKEY) | DDBLTFAST_WAIT);
        for (int sy = 0; sy < kS; sy++)
            for (int sx = 0; sx < kS; sx++) {
                const DWORD v = SrcValue(sx, sy, m.bpp, key, 0);
                if (!keyed || v != key) m.at(x + sx, y + sy) = v;
            }
    }
}

int Compare(IDirectDrawSurface7* s, Frame& m, int* fx, int* fy) {
    DDSURFACEDESC2 ld = {};
    ld.dwSize = sizeof(ld);
    if (FAILED(s->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) return -1;
    int wrong = 0;
    // (All 32 bits: the byte no channel has comes clear, as the sources and fills here have it.)
    const DWORD mask = m.bpp == 16 ? 0xFFFF : 0xFFFFFFFF;
    for (int y = 0; y < kFh; y++)
        for (int x = 0; x < kFw; x++) {
            const BYTE* row = static_cast<const BYTE*>(ld.lpSurface) + y * ld.lPitch;
            const DWORD v = (m.bpp == 16 ? reinterpret_cast<const WORD*>(row)[x] : reinterpret_cast<const DWORD*>(row)[x]) & mask;
            if (v != (m.at(x, y) & mask) && !wrong++) *fx = x, *fy = y;
        }
    s->Unlock(nullptr);
    return wrong;
}

void RunFlip(IDirectDraw7* dd, HWND hwnd, int bpp) {
    dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    HRESULT hr = dd->SetDisplayMode(kFw, kFh, DWORD(bpp), 0, 0);
    Pump();
    DDSURFACEDESC2 fd = {};
    fd.dwSize = sizeof(fd);
    fd.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
    fd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX;
    fd.dwBackBufferCount = 1;
    IDirectDrawSurface7* front = nullptr;
    IDirectDrawSurface7* back = nullptr;
    IDirectDrawSurface7* src = nullptr;
    if (SUCCEEDED(hr)) hr = dd->CreateSurface(&fd, &front, nullptr);
    DDSCAPS2 bc = {DDSCAPS_BACKBUFFER, 0, 0, {0}};
    if (SUCCEEDED(hr)) hr = front->GetAttachedSurface(&bc, &back);
    DDSURFACEDESC2 ss = {};
    ss.dwSize = sizeof(ss);
    ss.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    ss.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    ss.dwWidth = ss.dwHeight = kS;
    Format(&ss.ddpfPixelFormat, bpp);
    if (SUCCEEDED(hr)) hr = dd->CreateSurface(&ss, &src, nullptr);
    CHECK(SUCCEEDED(hr), "gpu2d flip %d-bit: a 640x480 mode, a flip chain, a source (0x%08lx)", bpp, hr);
    if (SUCCEEDED(hr)) {
        const DWORD key = bpp == 16 ? 0xF81F : 0xFF00FF;
        DDCOLORKEY ck = {key, key};
        src->SetColorKey(DDCKEY_SRCBLT, &ck);
        Fill(src, bpp, key, 0);
        Frame f1{bpp}, f2{bpp}, f3{bpp};
        DrawFrame(back, src, f1, bpp == 16 ? 0x1234 : 0x123456, key, 1);
        front->Flip(nullptr, DDFLIP_WAIT);
        DrawFrame(back, src, f2, bpp == 16 ? 0xA5C3 : 0xA5C3E1, key, 2);
        front->Flip(nullptr, DDFLIP_WAIT);
        int x = -1, y = -1;
        const int w2 = Compare(front, f2, &x, &y);
        CHECK(w2 == 0, "gpu2d flip %d-bit: the front buffer after two frames: %d wrong (first at %d,%d)", bpp, w2, x, y);
        const int w1 = Compare(back, f1, &x, &y);
        CHECK(w1 == 0, "gpu2d flip %d-bit: the back buffer (the first frame): %d wrong (first at %d,%d)", bpp, w1, x, y);
        DrawFrame(back, src, f3, bpp == 16 ? 0x0F0F : 0x0F0F0F, key, 3);
        front->Flip(nullptr, DDFLIP_WAIT);
        const int w3 = Compare(front, f3, &x, &y);
        CHECK(w3 == 0, "gpu2d flip %d-bit: a third frame after those reads: %d wrong (first at %d,%d)", bpp, w3, x, y);
    }
    if (src) src->Release();
    if (back) back->Release();
    if (front) front->Release();
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
}

// A windowed game's frame: composed in an offscreen surface in video memory (a fill and
// sprites, kept on the GPU by gpu2d), blitted onto the primary through a clipper on the
// window, the primary's part read back; twice, the second frame after the first's read.
void RunWindowed(IDirectDraw7* dd, HWND hwnd) {
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    DDSURFACEDESC2 pd = {};
    pd.dwSize = sizeof(pd);
    pd.dwFlags = DDSD_CAPS;
    pd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7* primary = nullptr;
    IDirectDrawSurface7* frame = nullptr;
    IDirectDrawSurface7* src = nullptr;
    IDirectDrawClipper* clip = nullptr;
    HRESULT hr = dd->CreateSurface(&pd, &primary, nullptr);
    DDSURFACEDESC2 desc = {};
    desc.dwSize = sizeof(desc);
    if (SUCCEEDED(hr)) hr = primary->GetSurfaceDesc(&desc);
    const int bpp = int(desc.ddpfPixelFormat.dwRGBBitCount);
    if (SUCCEEDED(hr) && bpp != 16 && bpp != 32) hr = E_FAIL;
    DDSURFACEDESC2 fd = {};
    fd.dwSize = sizeof(fd);
    fd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    fd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY;
    fd.dwWidth = 160;
    fd.dwHeight = 120;
    if (SUCCEEDED(hr)) hr = dd->CreateSurface(&fd, &frame, nullptr);
    DDSURFACEDESC2 ss = {};
    ss.dwSize = sizeof(ss);
    ss.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    ss.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    ss.dwWidth = ss.dwHeight = kS;
    if (SUCCEEDED(hr)) hr = dd->CreateSurface(&ss, &src, nullptr);
    if (SUCCEEDED(hr)) hr = dd->CreateClipper(0, &clip, nullptr);
    if (SUCCEEDED(hr)) hr = clip->SetHWnd(0, hwnd);
    if (SUCCEEDED(hr)) hr = primary->SetClipper(clip);
    CHECK(SUCCEEDED(hr), "gpu2d window: a primary (%d-bit), an offscreen frame, a source, a clipper (0x%08lx)", bpp, hr);
    if (SUCCEEDED(hr)) {
        const DWORD key = bpp == 16 ? 0xF81F : 0xFF00FF;
        DDCOLORKEY ck = {key, key};
        src->SetColorKey(DDCKEY_SRCBLT, &ck);
        Fill(src, bpp, key, 0);
        POINT o = {0, 0};
        ClientToScreen(hwnd, &o);
        for (int n = 0; n < 2; n++) {
            DDBLTFX bfx = {};
            bfx.dwSize = sizeof(bfx);
            bfx.dwFillColor = bpp == 16 ? (n ? 0x0F0F : 0x1234) : (n ? 0x0F0F0F : 0x123456);
            frame->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &bfx);
            std::vector<DWORD> m(160 * 120, bfx.dwFillColor);
            for (int i = 0; i < 12; i++) {
                const int x = (i * 37 + n * 11) % (160 - kS), y = (i * 23 + n * 5) % (120 - kS);
                frame->BltFast(DWORD(x), DWORD(y), src, nullptr, DDBLTFAST_SRCCOLORKEY | DDBLTFAST_WAIT);
                for (int sy = 0; sy < kS; sy++)
                    for (int sx = 0; sx < kS; sx++) {
                        const DWORD v = SrcValue(sx, sy, bpp, key, 0);
                        if (v != key) m[size_t(y + sy) * 160 + x + sx] = v;
                    }
            }
            RECT dst = {o.x, o.y, o.x + 160, o.y + 120};
            HRESULT hb = primary->Blt(&dst, frame, nullptr, DDBLT_WAIT, nullptr);
            int wrong = 0, fx = -1, fy = -1;
            DDSURFACEDESC2 ld = {};
            ld.dwSize = sizeof(ld);
            const DWORD mask = bpp == 16 ? 0xFFFF : 0xFFFFFF;
            if (SUCCEEDED(primary->Lock(&dst, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                for (int y = 0; y < 120; y++)
                    for (int x = 0; x < 160; x++) {
                        const BYTE* row = static_cast<const BYTE*>(ld.lpSurface) + y * ld.lPitch;
                        const DWORD v = (bpp == 16 ? reinterpret_cast<const WORD*>(row)[x] : reinterpret_cast<const DWORD*>(row)[x]) & mask;
                        if (v != (m[size_t(y) * 160 + x] & mask) && !wrong++) fx = x, fy = y;
                    }
                primary->Unlock(&dst);
            } else {
                wrong = -1;
            }
            CHECK(SUCCEEDED(hb) && wrong == 0, "gpu2d window: frame %d on the primary: %d wrong (first at %d,%d; Blt 0x%08lx)", n + 1,
                  wrong, fx, fy, hb);
        }
    }
    if (clip) clip->Release();
    if (src) src->Release();
    if (frame) frame->Release();
    if (primary) primary->Release();
}

}  // namespace

int RunGpu2d() {
    IDirectDraw7* dd = nullptr;
    if (FAILED(DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr))) return 1;
    HWND hwnd = MakeWindow(WS_OVERLAPPEDWINDOW, 320, 240);
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    RunBpp(dd, 16);
    RunBpp(dd, 32);
    RunStretch(dd, 16);
    RunStretch(dd, 32);
    RunWindowed(dd, hwnd);
    dd->Release();
    // (a DirectDraw object of its own for exclusive mode)
    for (int bpp : {16, 32}) {
        if (FAILED(DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr))) return 1;
        RunFlip(dd, hwnd, bpp);
        dd->Release();
    }
    DestroyWindow(hwnd);
    return 0;
}
