// ddtest: what was measured on XP, checked value by value.
#include "ddtest.h"

static HRESULT WINAPI CountSurfaces(IDirectDrawSurface* s, DDSURFACEDESC*, void* n) {
    ++*static_cast<int*>(n);
    if (s) s->Release();
    return DDENUMRET_OK;
}

static HRESULT WINAPI CountDevices(LPSTR, LPSTR, LPD3DDEVICEDESC7, void* n) {
    ++*static_cast<int*>(n);
    return D3DENUMRET_OK;
}

// What fmtprobe's second part measured on Windows XP SP3 (dd2d9 1.8.2): the pixels a stretched
// Blt takes, and the answers to calls dd2d9 answered otherwise.
// A 64x64 target and a 16-bit Z buffer of the given masks, both in system memory, the buffer
// attached and the RGB device made on them with the whole target as its viewport (what the
// Z buffer checks measured on XP share). Any member may be null; FreeZRig releases them.
struct ZRig {
    IDirectDrawSurface7 *rt = nullptr, *z = nullptr;
    IDirect3D7* d3d = nullptr;
    IDirect3DDevice7* dev = nullptr;
    HRESULT attach = E_FAIL, made = E_FAIL;
};

static ZRig MakeZRig(IDirectDraw7* dd, DWORD zmask, DWORD stencilBits, DWORD stencilMask) {
    ZRig r;
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_SYSTEMMEMORY;
    d.dwWidth = d.dwHeight = 64;
    dd->CreateSurface(&d, &r.rt, nullptr);
    d.dwFlags |= DDSD_PIXELFORMAT;
    d.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | DDSCAPS_SYSTEMMEMORY;
    d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
    d.ddpfPixelFormat.dwFlags = DDPF_ZBUFFER | (stencilBits ? DDPF_STENCILBUFFER : 0);
    d.ddpfPixelFormat.dwZBufferBitDepth = 16;
    d.ddpfPixelFormat.dwStencilBitDepth = stencilBits;
    d.ddpfPixelFormat.dwZBitMask = zmask;
    d.ddpfPixelFormat.dwStencilBitMask = stencilMask;
    dd->CreateSurface(&d, &r.z, nullptr);
    dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&r.d3d));
    if (r.rt && r.z && r.d3d) {
        r.attach = r.rt->AddAttachedSurface(r.z);
        r.made = r.d3d->CreateDevice(IID_IDirect3DRGBDevice, r.rt, &r.dev);
    }
    if (r.dev) {
        D3DVIEWPORT7 vp = {0, 0, 64, 64, 0.0f, 1.0f};
        r.dev->SetViewport(&vp);
    }
    return r;
}

// The Z buffer's word at 32,32, locked for it (0xDEAD: not locked).
static DWORD ZRigWord(const ZRig& r) {
    DDSURFACEDESC2 l = {};
    l.dwSize = sizeof(l);
    if (FAILED(r.z->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) return 0xDEAD;
    const DWORD v = *reinterpret_cast<const WORD*>(static_cast<const BYTE*>(l.lpSurface) + 32 * l.lPitch + 32 * 2);
    r.z->Unlock(nullptr);
    return v;
}

static void FreeZRig(ZRig* r) {
    if (r->dev) r->dev->Release();
    if (r->d3d) r->d3d->Release();
    if (r->rt && r->z) r->rt->DeleteAttachedSurface(0, r->z);
    if (r->z) r->z->Release();
    if (r->rt) r->rt->Release();
    *r = ZRig();
}

int RunMeasured() {
    IDirectDraw7* dd = nullptr;
    if (FAILED(DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr))) return 1;
    HWND hwnd = MakeWindow(WS_POPUP, 640, 480);
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    HRESULT hr;

    // Stretches: XP's rows (source pixels numbered from 1), across and down.
    struct Stretch {
        int from, to;
        const char* across;
        const char* down;
    };
    static const Stretch kStretch[] = {
        {4, 7, "1 1 2 2 3 4 4", "1 1 2 3 3 4 4"},
        {4, 8, "1 1 2 2 3 3 4 4", "1 1 2 2 3 3 4 4"},
        {5, 3, "1 3 4", "1 3 4"},
        {3, 8, "1 1 1 2 2 3 3 3", "1 1 1 2 2 3 3 3"},
        {8, 3, "2 5 7", "2 5 7"},
        {7, 4, "1 3 5 6", "1 3 5 6"},
        {2, 5, "1 1 1 2 2", "1 1 2 2 2"},
        {16, 5, "2 5 8 12 15", "2 5 8 12 15"},
        {5, 16, "1 1 1 2 2 2 3 3 3 3 4 4 4 5 5 5", "1 1 1 2 2 2 3 3 3 3 4 4 4 5 5 5"},
        {3, 2, "1 3", "1 3"},
        {9, 4, "2 4 7 9", "2 4 7 9"},
        {1, 5, "1 1 1 1 1", "1 1 1 1 1"},
        {8, 4, "2 4 6 8", "2 4 6 8"},
        {16, 4, "3 7 11 15", "3 7 11 15"},
        {4, 1, "3", "3"},
        {16, 3, "3 8 14", "3 8 14"},
        {32, 5, "4 10 17 23 30", "4 10 17 23 30"},
        {16, 9, "1 3 5 6 8 10 12 13 15", "1 3 5 6 8 10 12 13 15"},
    };
    auto fill = [](IDirectDrawSurface7* s, int w, int h, bool numbered) {
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        s->Lock(nullptr, &d, DDLOCK_WAIT, nullptr);
        for (int i = 0; i < w * h; i++)
            reinterpret_cast<DWORD*>(static_cast<BYTE*>(d.lpSurface) + (i / w) * d.lPitch)[i % w] = numbered ? DWORD(i + 1) : 0;
        s->Unlock(nullptr);
    };
    auto row = [](IDirectDrawSurface7* s, int w, int h) {
        std::string out;
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        s->Lock(nullptr, &d, DDLOCK_WAIT | DDLOCK_READONLY, nullptr);
        for (int i = 0; i < w * h; i++) {
            const DWORD v = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(d.lpSurface) + (i / w) * d.lPitch)[i % w] & 0xFFFFFF;
            out += (i ? " " : "") + (v ? std::to_string(v) : std::string("."));
        }
        s->Unlock(nullptr);
        return out;
    };
    for (const Stretch& c : kStretch) {
        IDirectDrawSurface7* src = Make32(dd, c.from, 1);
        IDirectDrawSurface7* dst = Make32(dd, c.to, 1);
        IDirectDrawSurface7* srcV = Make32(dd, 1, c.from);
        IDirectDrawSurface7* dstV = Make32(dd, 1, c.to);
        if (src && dst && srcV && dstV) {
            fill(src, c.from, 1, true);
            fill(srcV, 1, c.from, true);
            dst->Blt(nullptr, src, nullptr, DDBLT_WAIT, nullptr);
            dstV->Blt(nullptr, srcV, nullptr, DDBLT_WAIT, nullptr);
            const std::string a = row(dst, c.to, 1), d = row(dstV, 1, c.to);
            CHECK(a == c.across && d == c.down, "Blt %d to %d takes source pixels %s across (XP: %s) and %s down (XP: %s)", c.from, c.to,
                  a.c_str(), c.across, d.c_str(), c.down);
        }
        if (src) src->Release();
        if (dst) dst->Release();
        if (srcV) srcV->Release();
        if (dstV) dstV->Release();
    }
    {
        IDirectDrawSurface7* src = Make32(dd, 8, 1);
        IDirectDrawSurface7* dst = Make32(dd, 12, 1);
        IDirectDrawSurface7* wide = Make32(dd, 16, 1);
        IDirectDrawClipper* clip = nullptr;
        dd->CreateClipper(0, &clip, nullptr);
        if (src && dst && wide && clip) {
            fill(src, 8, 1, true);
            fill(dst, 12, 1, false);
            RECT sr = {2, 0, 5, 1}, dr = {1, 0, 8, 1};
            dst->Blt(&dr, src, &sr, DDBLT_WAIT, nullptr);
            std::string got = row(dst, 12, 1);
            CHECK(got == ". 3 3 4 4 4 5 5 . . . .", "Blt of source pixels 3-5 to destination pixels 2-8: %s", got.c_str());
            fill(dst, 12, 1, false);
            RECT sr2 = {1, 0, 8, 1}, dr2 = {4, 0, 7, 1};
            dst->Blt(&dr2, src, &sr2, DDBLT_WAIT, nullptr);
            got = row(dst, 12, 1);
            CHECK(got == ". . . . 3 5 8 . . . . .", "Blt of source pixels 2-8 to destination pixels 5-7: %s", got.c_str());
            // Through a clip list each rectangle is a stretch of its own part of the source.
            struct {
                RGNDATAHEADER h;
                RECT r[2];
            } rgn = {};
            rgn.h.dwSize = sizeof(RGNDATAHEADER);
            rgn.h.iType = RDH_RECTANGLES;
            rgn.h.nCount = 2;
            rgn.h.nRgnSize = sizeof(rgn.r);
            rgn.h.rcBound = {3, 0, 14, 1};
            rgn.r[0] = {3, 0, 9, 1};
            rgn.r[1] = {11, 0, 14, 1};
            clip->SetClipList(reinterpret_cast<RGNDATA*>(&rgn), 0);
            wide->SetClipper(clip);
            fill(wide, 16, 1, false);
            RECT five = {0, 0, 5, 1};
            wide->Blt(nullptr, src, &five, DDBLT_WAIT, nullptr);
            got = row(wide, 16, 1);
            CHECK(got == ". . . 2 2 2 3 3 3 . . 4 4 4 . .", "Blt 5 to 16 clipped to pixels 4-9 and 12-14: %s", got.c_str());
            fill(wide, 16, 1, false);
            wide->Blt(nullptr, src, nullptr, DDBLT_WAIT, nullptr);
            got = row(wide, 16, 1);
            CHECK(got == ". . . 3 3 4 4 5 5 . . 7 7 7 . .", "Blt 8 to 16 clipped the same: %s", got.c_str());
            wide->SetClipper(nullptr);
            // A shrink through a clip list: 16 to 8, and 12 to 8 from the wide surface's first 12.
            IDirectDrawSurface7* small = Make32(dd, 8, 1);
            if (small) {
                rgn.h.rcBound = {1, 0, 8, 1};
                rgn.r[0] = {1, 0, 3, 1};
                rgn.r[1] = {5, 0, 8, 1};
                clip->SetClipList(reinterpret_cast<RGNDATA*>(&rgn), 0);
                small->SetClipper(clip);
                fill(wide, 16, 1, true);
                fill(small, 8, 1, false);
                small->Blt(nullptr, wide, nullptr, DDBLT_WAIT, nullptr);
                got = row(small, 8, 1);
                CHECK(got == ". 4 6 . . 12 14 16", "Blt 16 to 8 clipped to pixels 2-3 and 6-8: %s", got.c_str());
                fill(small, 8, 1, false);
                RECT twelve = {0, 0, 12, 1};
                small->Blt(nullptr, wide, &twelve, DDBLT_WAIT, nullptr);
                got = row(small, 8, 1);
                CHECK(got == ". 3 5 . . 9 10 12", "Blt 12 to 8 clipped the same: %s", got.c_str());
                small->SetClipper(nullptr);
                small->Release();
            }
            // Onto itself: the source is read as it was, and sampled at the destination pixels' near edges.
            fill(src, 8, 1, true);
            RECT inner = {2, 0, 6, 1};
            src->Blt(&inner, src, nullptr, DDBLT_WAIT, nullptr);
            got = row(src, 8, 1);
            CHECK(got == "1 2 1 3 5 7 7 8", "Blt of a surface's 8 pixels shrunk onto its pixels 3-6: %s", got.c_str());
        }
        if (clip) clip->Release();
        if (wide) wide->Release();
        if (dst) dst->Release();
        if (src) src->Release();
    }

    {  // Flags the blitter isn't meant to get.
        IDirectDrawSurface7* src = Make32(dd, 4, 1);
        IDirectDrawSurface7* dst = Make32(dd, 4, 1);
        if (src && dst) {
            fill(src, 4, 1, true);
            fill(dst, 4, 1, false);
            hr = dst->BltFast(0, 0, src, nullptr, DDBLTFAST_SRCCOLORKEY | DDBLTFAST_DESTCOLORKEY);
            const std::string got = row(dst, 4, 1);
            CHECK(hr == DD_OK && got == "1 2 3 4", "BltFast with both colour-key flags and no keys copies (0x%08lx: %s)", hr, got.c_str());
            DDBLTFX fx = {};
            fx.dwSize = sizeof(fx);
            fx.dwDDFX = DDBLTFX_MIRRORLEFTRIGHT;
            hr = dst->Blt(nullptr, nullptr, nullptr, DDBLT_WAIT | DDBLT_DDFX, &fx);
            CHECK(hr == DDERR_EXCEPTION, "Blt with DDBLT_DDFX and no source: 0x%08lx (DDERR_EXCEPTION)", hr);
        }
        if (src) src->Release();
        if (dst) dst->Release();
    }

    {  // Managed textures.
        auto texture = [&](DWORD levels, DWORD caps2, DWORD memory) {
            DDSURFACEDESC2 d = {};
            d.dwSize = sizeof(d);
            d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | (levels > 1 ? DDSD_MIPMAPCOUNT : 0);
            d.ddsCaps.dwCaps = DDSCAPS_TEXTURE | memory | (levels > 1 ? DDSCAPS_MIPMAP | DDSCAPS_COMPLEX : 0);
            d.ddsCaps.dwCaps2 = caps2;
            d.dwWidth = d.dwHeight = 32;
            d.dwMipMapCount = levels > 1 ? levels : 0;
            IDirectDrawSurface7* t = nullptr;
            dd->CreateSurface(&d, &t, nullptr);
            return t;
        };
        IDirectDrawSurface7* one = texture(1, DDSCAPS2_TEXTUREMANAGE, 0);
        IDirectDrawSurface7* three = texture(3, DDSCAPS2_TEXTUREMANAGE, 0);
        IDirectDrawSurface7* video = texture(1, 0, DDSCAPS_VIDEOMEMORY);
        if (one && three && video) {
            DWORD lod = 99;
            const HRESULT l0 = one->SetLOD(0), l1 = one->SetLOD(1);
            const HRESULT gh = one->GetLOD(&lod);
            CHECK(l0 == DDERR_INVALIDPARAMS && l1 == DDERR_INVALIDPARAMS && gh == DD_OK && lod == 0,
                  "SetLOD on a managed texture that isn't a mipmap: 0 0x%08lx, 1 0x%08lx (DDERR_INVALIDPARAMS); GetLOD 0x%08lx, %lu", l0,
                  l1, gh, lod);
            const HRESULT h2 = three->SetLOD(2), h3 = three->SetLOD(3);
            three->GetLOD(&lod);
            CHECK(h2 == DD_OK && h3 == DDERR_INVALIDPARAMS && lod == 2,
                  "SetLOD on a managed texture of 3 levels: 2 0x%08lx, 3 0x%08lx (DDERR_INVALIDPARAMS); GetLOD %lu", h2, h3, lod);
            RECT r = {0, 0, 8, 8};
            const HRESULT om = one->AddOverlayDirtyRect(&r), ov = video->AddOverlayDirtyRect(&r);
            CHECK(om == DDERR_UNSUPPORTED && ov == DD_OK,
                  "AddOverlayDirtyRect: a managed texture 0x%08lx (DDERR_UNSUPPORTED, as any system-memory surface), "
                  "a video-memory one 0x%08lx",
                  om, ov);
            // Never lost: not by exclusive mode, not by a display mode.
            dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
            dd->SetDisplayMode(640, 480, 16, 0, 0);
            const HRESULT lm = one->IsLost(), lv = video->IsLost();
            dd->RestoreDisplayMode();
            dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
            CHECK(lm == DD_OK && lv == DDERR_SURFACELOST,
                  "after exclusive mode and a display mode: a managed texture's IsLost 0x%08lx (not lost), a video-memory one's 0x%08lx", lm,
                  lv);
        } else {
            CHECK(false, "managed textures created");
        }
        if (one) one->Release();
        if (three) three->Release();
        if (video) video->Release();
    }

    {  // Creation.
        PALETTEENTRY entries[256] = {};
        IDirectDrawPalette* pal = nullptr;
        hr = dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_PRIMARYSURFACE, entries, &pal, nullptr);
        CHECK(hr == DDERR_INVALIDPARAMS && !pal, "CreatePalette with DDPCAPS_PRIMARYSURFACE: 0x%08lx (DDERR_INVALIDPARAMS)", hr);
        if (pal) pal->Release();
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
        d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
        d.dwWidth = 70000;
        d.dwHeight = 1;
        IDirectDrawSurface7* s = nullptr;
        hr = dd->CreateSurface(&d, &s, nullptr);
        CHECK(hr == DDERR_INVALIDPARAMS, "CreateSurface 70000 pixels wide: 0x%08lx (DDERR_INVALIDPARAMS: sizes are 16 bits)", hr);
        if (s) s->Release();
        // Up to 65535 a side (measured on XP; in video memory the driver decides: VMware's
        // made 32768x1).
        const struct {
            DWORD w, h, caps;
            HRESULT want;
        } sized[] = {
            {65535, 1, DDSCAPS_SYSTEMMEMORY, DD_OK},
            {65536, 1, DDSCAPS_SYSTEMMEMORY, DDERR_INVALIDPARAMS},
            {1, 65535, DDSCAPS_SYSTEMMEMORY, DD_OK},
            {1, 65536, DDSCAPS_SYSTEMMEMORY, DDERR_INVALIDPARAMS},
            {32768, 1, DDSCAPS_SYSTEMMEMORY, DD_OK},
            {32768, 1, DDSCAPS_VIDEOMEMORY, DD_OK},
        };
        // And as many pixels as memory has room for (measured on XP in 8 bits, with their
        // pitches: 16385x16384 16392, 65535x4097 65536, 20000x20000 20000).
        const struct {
            DWORD w, h;
            LONG pitch;
        } many[] = {{16385, 16384, 16392}, {65535, 4097, 65536}, {20000, 20000, 20000}};
        for (const auto& z : many) {
            DDSURFACEDESC2 m = {};
            m.dwSize = sizeof(m);
            m.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
            m.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
            m.dwWidth = z.w;
            m.dwHeight = z.h;
            m.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
            m.ddpfPixelFormat.dwFlags = DDPF_RGB | DDPF_PALETTEINDEXED8;
            m.ddpfPixelFormat.dwRGBBitCount = 8;
            s = nullptr;
            hr = dd->CreateSurface(&m, &s, nullptr);
            DDSURFACEDESC2 l = {};
            l.dwSize = sizeof(l);
            BYTE last = 0;
            HRESULT lh = E_FAIL;
            if (s && SUCCEEDED(lh = s->Lock(nullptr, &l, DDLOCK_WAIT, nullptr))) {
                BYTE* p = static_cast<BYTE*>(l.lpSurface) + size_t(z.h - 1) * size_t(l.lPitch) + (z.w - 1);
                *p = 0x5A;
                last = *p;
                s->Unlock(nullptr);
            }
            CHECK(hr == DD_OK && lh == DD_OK && l.lPitch == z.pitch && last == 0x5A,
                  "CreateSurface %lux%lu in 8 bits in system memory: 0x%08lx, Lock 0x%08lx, pitch %ld (%ld), its last pixel written",
                  z.w, z.h, hr, lh, l.lPitch, z.pitch);
            if (s) s->Release();
        }
        for (const auto& z : sized) {
            d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | z.caps;
            d.dwWidth = z.w;
            d.dwHeight = z.h;
            s = nullptr;
            hr = dd->CreateSurface(&d, &s, nullptr);
            DDSURFACEDESC2 got = {};
            got.dwSize = sizeof(got);
            if (s) s->GetSurfaceDesc(&got);
            CHECK(hr == z.want && (FAILED(hr) || (got.dwWidth == z.w && got.dwHeight == z.h)),
                  "CreateSurface %lux%lu in %s memory: 0x%08lx, described as %lux%lu (0x%08lx)", z.w, z.h,
                  z.caps == DDSCAPS_SYSTEMMEMORY ? "system" : "video", hr, got.dwWidth, got.dwHeight, z.want);
            if (s) s->Release();
        }
        HRESULT z[2];
        for (int i = 0; i < 2; i++) {
            d = {};
            d.dwSize = sizeof(d);
            d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
            d.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | DDSCAPS_SYSTEMMEMORY;
            d.dwWidth = d.dwHeight = 64;
            d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
            d.ddpfPixelFormat.dwFlags = DDPF_ZBUFFER;
            d.ddpfPixelFormat.dwZBufferBitDepth = i ? 32 : 24;
            d.ddpfPixelFormat.dwZBitMask = i ? 0xFFFFFF00 : 0xFFFFFF;
            s = nullptr;
            z[i] = dd->CreateSurface(&d, &s, nullptr);
            if (s) s->Release();
        }
        CHECK(z[0] == DDERR_INVALIDPIXELFORMAT && z[1] == DD_OK,
              "a system-memory Z buffer: 24 bits in 24 0x%08lx (DDERR_INVALIDPIXELFORMAT), 24 bits in 32 0x%08lx", z[0], z[1]);
        // 15 bits with 1 of stencil: in system memory, and in video memory as the Voodoo3's
        // driver took it on XP (VMware's, which doesn't list it, refused it).
        for (int i = 0; i < 2; i++) {
            d = {};
            d.dwSize = sizeof(d);
            d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
            d.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | (i ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
            d.dwWidth = d.dwHeight = 64;
            d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
            d.ddpfPixelFormat.dwFlags = DDPF_ZBUFFER | DDPF_STENCILBUFFER;
            d.ddpfPixelFormat.dwZBufferBitDepth = 16;
            d.ddpfPixelFormat.dwStencilBitDepth = 1;
            d.ddpfPixelFormat.dwZBitMask = 0xFFFE;
            d.ddpfPixelFormat.dwStencilBitMask = 1;
            s = nullptr;
            hr = dd->CreateSurface(&d, &s, nullptr);
            DDSURFACEDESC2 got = {};
            got.dwSize = sizeof(got);
            if (s) s->GetSurfaceDesc(&got);
            const DDPIXELFORMAT& pf = got.ddpfPixelFormat;
            if (i)
                CHECK(hr == DD_OK && pf.dwFlags == (DDPF_ZBUFFER | DDPF_STENCILBUFFER) && pf.dwZBitMask == 0xFFFE &&
                          pf.dwStencilBitMask == 1,
                      "a Z buffer of 15 bits and 1 of stencil in video memory: 0x%08lx, flags 0x%lx, Z mask 0x%lx, stencil mask "
                      "0x%lx (made, 0x4400, 0xfffe, 0x1)",
                      hr, pf.dwFlags, pf.dwZBitMask, pf.dwStencilBitMask);
            else
                CHECK(hr == DD_OK && got.lPitch == 128 && pf.dwFlags == (DDPF_ZBUFFER | DDPF_STENCILBUFFER) &&
                          pf.dwZBufferBitDepth == 16 && pf.dwZBitMask == 0xFFFE && pf.dwStencilBitMask == 1,
                      "a Z buffer of 15 bits and 1 of stencil in system memory: 0x%08lx, pitch %ld, flags 0x%lx, %lu bits, "
                      "Z mask 0x%lx, stencil mask 0x%lx (made, 128, 0x4400, 16, 0xfffe, 0x1)",
                      hr, got.lPitch, pf.dwFlags, pf.dwZBufferBitDepth, pf.dwZBitMask, pf.dwStencilBitMask);
            if (s) s->Release();
        }
        // The emulation layer makes any stencil layout in 16 or 32 bits; one no driver takes
        // is its also when no memory is named (measured on XP with the Voodoo3: 16+16).
        const struct {
            DWORD memory, bits, zmask, stencilBits, stencilMask;
            LONG pitch;
        } layouts[] = {
            {DDSCAPS_SYSTEMMEMORY, 16, 0x7FFF, 1, 0x8000, 128}, {DDSCAPS_SYSTEMMEMORY, 16, 0xFF00, 8, 0xFF, 128},
            {DDSCAPS_SYSTEMMEMORY, 16, 0xFFF0, 4, 0xF, 128},    {DDSCAPS_SYSTEMMEMORY, 32, 0xFFFF0000, 16, 0xFFFF, 256},
            {0, 32, 0xFFFF0000, 16, 0xFFFF, 256},
        };
        for (const auto& k : layouts) {
            d = {};
            d.dwSize = sizeof(d);
            d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
            d.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | k.memory;
            d.dwWidth = d.dwHeight = 64;
            d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
            d.ddpfPixelFormat.dwFlags = DDPF_ZBUFFER | DDPF_STENCILBUFFER;
            d.ddpfPixelFormat.dwZBufferBitDepth = k.bits;
            d.ddpfPixelFormat.dwStencilBitDepth = k.stencilBits;
            d.ddpfPixelFormat.dwZBitMask = k.zmask;
            d.ddpfPixelFormat.dwStencilBitMask = k.stencilMask;
            s = nullptr;
            hr = dd->CreateSurface(&d, &s, nullptr);
            DDSURFACEDESC2 got = {};
            got.dwSize = sizeof(got);
            if (s) s->GetSurfaceDesc(&got);
            const DDPIXELFORMAT& pf = got.ddpfPixelFormat;
            CHECK(hr == DD_OK && got.ddsCaps.dwCaps == (DDSCAPS_ZBUFFER | DDSCAPS_SYSTEMMEMORY) && got.lPitch == k.pitch &&
                      pf.dwFlags == (DDPF_ZBUFFER | DDPF_STENCILBUFFER) && pf.dwZBufferBitDepth == k.bits &&
                      pf.dwZBitMask == k.zmask && pf.dwStencilBitDepth == k.stencilBits && pf.dwStencilBitMask == k.stencilMask,
                  "a Z buffer of %lu bits, Z mask 0x%lx and stencil mask 0x%lx, %s: 0x%08lx, caps 0x%lx, pitch %ld, flags 0x%lx, "
                  "%lu bits, Z mask 0x%lx, %lu stencil bits, stencil mask 0x%lx (made in system memory as asked)",
                  k.bits, k.zmask, k.stencilMask, k.memory ? "in system memory" : "no memory named", hr, got.ddsCaps.dwCaps,
                  got.lPitch, pf.dwFlags, pf.dwZBufferBitDepth, pf.dwZBitMask, pf.dwStencilBitDepth, pf.dwStencilBitMask);
            if (s) s->Release();
        }
        // Depth and stencil sharing bits, or the stencil outside the word: made as given, as
        // measured on XP (fmtprobe section 29): 16 bits in video memory when none is named, 32 in
        // system memory (refused in video memory); a depth fill writes dwFillDepth as it is.
        const struct {
            DWORD bits, zmask, stencilBits, stencilMask;
        } shared[] = {{16, 0xFFFF, 1, 0x1},         {16, 0xFFFE, 2, 0x3},         {16, 0xFF00, 8, 0xFF00},
                      {32, 0xFFFFFFFF, 8, 0xFF},     {32, 0xFFFFFF00, 9, 0x1FF},   {32, 0xFFFFFF, 8, 0xFF0000},
                      {16, 0xFFFE, 1, 0x10000}};
        for (const auto& k : shared) {
            for (DWORD memory : {DWORD(0), DWORD(DDSCAPS_SYSTEMMEMORY), DWORD(DDSCAPS_VIDEOMEMORY)}) {
                d = {};
                d.dwSize = sizeof(d);
                d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
                d.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | memory;
                d.dwWidth = d.dwHeight = 64;
                d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
                d.ddpfPixelFormat.dwFlags = DDPF_ZBUFFER | DDPF_STENCILBUFFER;
                d.ddpfPixelFormat.dwZBufferBitDepth = k.bits;
                d.ddpfPixelFormat.dwStencilBitDepth = k.stencilBits;
                d.ddpfPixelFormat.dwZBitMask = k.zmask;
                d.ddpfPixelFormat.dwStencilBitMask = k.stencilMask;
                s = nullptr;
                hr = dd->CreateSurface(&d, &s, nullptr);
                const bool video = k.bits == 16 ? memory != DDSCAPS_SYSTEMMEMORY : false;
                const char* where = memory == DDSCAPS_SYSTEMMEMORY ? "system memory" : memory ? "video memory" : "no memory named";
                if (k.bits == 32 && memory == DDSCAPS_VIDEOMEMORY) {
                    CHECK(hr == DDERR_INVALIDPIXELFORMAT,
                          "a Z buffer of 32 bits, Z mask 0x%lx and stencil mask 0x%lx, %s: 0x%08lx (0x88760091)", k.zmask,
                          k.stencilMask, where, hr);
                    if (s) s->Release();
                    continue;
                }
                DDSURFACEDESC2 got = {};
                got.dwSize = sizeof(got);
                if (s) s->GetSurfaceDesc(&got);
                const DDPIXELFORMAT& pf = got.ddpfPixelFormat;
                DDBLTFX fx = {};
                fx.dwSize = sizeof(fx);
                fx.dwFillDepth = 0x12345678;
                const HRESULT fill = s ? s->Blt(nullptr, nullptr, nullptr, DDBLT_DEPTHFILL | DDBLT_WAIT, &fx) : E_FAIL;
                DWORD word = 0;
                DDSURFACEDESC2 l = {};
                l.dwSize = sizeof(l);
                if (s && SUCCEEDED(s->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                    word = k.bits == 16 ? *static_cast<const WORD*>(l.lpSurface) : *static_cast<const DWORD*>(l.lpSurface);
                    s->Unlock(nullptr);
                }
                const DWORD caps = DDSCAPS_ZBUFFER | (video ? DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM : DDSCAPS_SYSTEMMEMORY);
                CHECK(hr == DD_OK && got.ddsCaps.dwCaps == caps && pf.dwFlags == (DDPF_ZBUFFER | DDPF_STENCILBUFFER) &&
                          pf.dwZBufferBitDepth == k.bits && pf.dwZBitMask == k.zmask && pf.dwStencilBitDepth == k.stencilBits &&
                          pf.dwStencilBitMask == k.stencilMask && fill == DD_OK &&
                          word == (k.bits == 16 ? 0x5678u : 0x12345678u),
                      "a Z buffer of %lu bits, Z mask 0x%lx and stencil mask 0x%lx, %s: 0x%08lx, caps 0x%lx, flags 0x%lx, "
                      "%lu bits, masks 0x%lx 0x%lx (%lu stencil bits); DEPTHFILL 0x12345678: 0x%08lx, the word 0x%lx",
                      k.bits, k.zmask, k.stencilMask, where, hr, got.ddsCaps.dwCaps, pf.dwFlags, pf.dwZBufferBitDepth,
                      pf.dwZBitMask, pf.dwStencilBitMask, pf.dwStencilBitDepth, fill, word);
                if (s) s->Release();
            }
        }
    }

    {  // A Z buffer of 15 bits with 1 of stencil under the RGB device: Clear takes the stencil
       // value in the buffer's one bit, and the buffer locked shows it (measured on XP, the
       // RGB and MMX devices alike; what they draw with it isn't checked: see the spec).
        ZRig r = MakeZRig(dd, 0xFFFE, 1, 1);
        CHECK(r.attach == DD_OK && r.made == D3D_OK, "a Z buffer of 15 bits and 1 of stencil: attached 0x%08lx, the RGB device 0x%08lx",
              r.attach, r.made);
        if (r.dev) {
            const struct {
                DWORD flags;
                float depth;
                DWORD stencil, want;
            } clears[] = {
                {D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 1.0f, 0, 0xFFFE},    {D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 1.0f, 1, 0xFFFF},
                {D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0.0f, 0, 0x0000},    {D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0.0f, 1, 0x0001},
                {D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0.5f, 0, 0x8000},    {D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0.5f, 1, 0x8001},
                {D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 1.0f, 2, 0xFFFE},    {D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 1.0f, 3, 0xFFFF},
                {D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 1.0f, 0xFF, 0xFFFF}, {D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 1.0f, 0xFFFFFFFF, 0xFFFF},
                {D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 1.0f, 1, 0xFFFF},    {D3DCLEAR_ZBUFFER, 0.5f, 0, 0x8001},
                {D3DCLEAR_STENCIL, 1.0f, 0, 0x8000},                       {D3DCLEAR_STENCIL, 1.0f, 1, 0x8001},
            };
            int wrong = 0;
            char first[96] = "";
            for (const auto& k : clears) {
                const HRESULT ch = r.dev->Clear(0, nullptr, k.flags, 0, k.depth, k.stencil);
                const DWORD got = ZRigWord(r);
                if ((ch != D3D_OK || got != k.want) && !wrong++)
                    snprintf(first, sizeof(first), "; first: flags %lu, depth %.1f, stencil 0x%lx: 0x%08lx, word 0x%04lx, want 0x%04lx",
                             k.flags, double(k.depth), k.stencil, ch, got, k.want);
            }
            CHECK(wrong == 0, "a Z buffer of 15 bits and 1 of stencil cleared 14 ways and locked: %d words not XP's%s", wrong, first);
        }
        if (r.dev) {
            // Several clears with no lock between them, whole and in part, and a depth fill:
            // the buffer locked at the end holds them all in order (each clear as XP's above).
            auto at = [&r](int x, int y) -> DWORD {
                DDSURFACEDESC2 l = {};
                l.dwSize = sizeof(l);
                if (FAILED(r.z->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) return 0xDEAD;
                const DWORD v = *reinterpret_cast<const WORD*>(static_cast<const BYTE*>(l.lpSurface) + y * l.lPitch + x * 2);
                r.z->Unlock(nullptr);
                return v;
            };
            D3DRECT part = {};
            part.x2 = part.y2 = 16;
            r.dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 1.0f, 1);
            r.dev->Clear(0, nullptr, D3DCLEAR_STENCIL, 0, 1.0f, 0);
            const DWORD a0 = at(63, 63);
            r.dev->Clear(0, nullptr, D3DCLEAR_STENCIL, 0, 1.0f, 1);
            r.dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 0.5f, 0);
            r.dev->Clear(0, nullptr, D3DCLEAR_STENCIL, 0, 1.0f, 0);
            r.dev->Clear(1, &part, D3DCLEAR_STENCIL, 0, 1.0f, 1);
            const DWORD b0 = at(8, 8), b1 = at(32, 32), b2 = at(0, 63);
            r.dev->Clear(0, nullptr, D3DCLEAR_STENCIL, 0, 1.0f, 1);
            DDBLTFX fx = {};
            fx.dwSize = sizeof(fx);
            fx.dwFillDepth = 0x1234;
            RECT fr = {0, 0, 16, 16};
            const HRESULT fill = r.z->Blt(&fr, nullptr, nullptr, DDBLT_DEPTHFILL | DDBLT_WAIT, &fx);
            const DWORD c0 = at(8, 8), c1 = at(32, 32), c2 = at(63, 63);
            CHECK(a0 == 0xFFFE && b0 == 0x8001 && b1 == 0x8000 && b2 == 0x8000 && fill == DD_OK && c0 == 0x1234 && c1 == 0x8001 &&
                      c2 == 0x8001,
                  "a Z buffer of 15 bits and 1 of stencil, clears with no lock between them: 0x%04lx (0xfffe); a part's after: "
                  "0x%04lx 0x%04lx 0x%04lx (0x8001 0x8000 0x8000); a depth fill of a part after (0x%08lx): 0x%04lx 0x%04lx 0x%04lx "
                  "(0x1234 0x8001 0x8001)",
                  a0, b0, b1, b2, fill, c0, c1, c2);
        }
        FreeZRig(&r);
    }

    {  // A 16-bit Z buffer under the RGB device, cleared and locked: the depth rounded to the
       // nearest word (0.9, a float just under it, is 0xe665). Measured on XP, the RGB and
       // MMX devices alike.
        ZRig r = MakeZRig(dd, 0xFFFF, 0, 0);
        CHECK(r.dev != nullptr, "a 16-bit Z buffer in system memory: the RGB device made");
        if (r.dev) {
            const struct {
                float depth;
                DWORD want;
            } clears[] = {{0.0f, 0x0000}, {0.1f, 0x199A},  {0.25f, 0x4000}, {1.0f / 3, 0x5555}, {0.5f, 0x8000},
                          {0.6f, 0x9999}, {0.75f, 0xBFFF}, {0.9f, 0xE665},  {0.999f, 0xFFBD},   {1.0f, 0xFFFF}};
            int wrong = 0;
            char first[96] = "";
            for (const auto& k : clears) {
                const HRESULT ch = r.dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, k.depth, 0);
                const DWORD got = ZRigWord(r);
                if ((ch != D3D_OK || got != k.want) && !wrong++)
                    snprintf(first, sizeof(first), "; first: depth %.3f: 0x%08lx, word 0x%04lx, want 0x%04lx", double(k.depth), ch, got,
                             k.want);
            }
            CHECK(wrong == 0, "a 16-bit Z buffer cleared to 10 depths and locked: %d words not XP's%s", wrong, first);
        }
        FreeZRig(&r);
    }

    {  // TestCooperativeLevel out of exclusive mode: the mode the object set itself is the one it expects.
        IDirectDraw7* d2 = nullptr;
        DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&d2), IID_IDirectDraw7, nullptr);
        if (d2) {
            d2->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
            const HRESULT t0 = d2->TestCooperativeLevel();
            d2->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
            d2->SetDisplayMode(640, 480, 8, 0, 0);
            d2->RestoreDisplayMode();
            const HRESULT t1 = d2->TestCooperativeLevel();
            d2->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
            const HRESULT t2 = d2->TestCooperativeLevel();
            CHECK(t0 == DD_OK && t1 == DD_OK && t2 == DDERR_WRONGMODE,
                  "TestCooperativeLevel: new 0x%08lx; exclusive, after SetDisplayMode and RestoreDisplayMode 0x%08lx; back in normal mode "
                  "0x%08lx (DDERR_WRONGMODE: the mode it set is not the display's)",
                  t0, t1, t2);
            d2->Release();
        }
    }

    {  // A window whose style exclusive mode didn't change is told of no style change on leaving it.
        IDirectDraw7* d2 = nullptr;
        DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&d2), IID_IDirectDraw7, nullptr);
        if (d2) {
            d2->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
            Pump();
            const LONG before = g_styleChanges;
            d2->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
            Pump();
            CHECK(g_styleChanges == before, "leaving exclusive mode sends a WS_POPUP window %ld WM_STYLECHANGED (none)",
                  g_styleChanges - before);
            d2->Release();
        }
    }

    {  // DirectDraw 1: EnumSurfaces lists a surface once for each interface version held; devices not through IDirectDrawSurface4.
        IDirectDraw* dd1 = nullptr;
        DirectDrawCreate(nullptr, &dd1, nullptr);
        if (dd1) {
            dd1->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
            DDSURFACEDESC d = {};
            d.dwSize = sizeof(d);
            d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
            d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_SYSTEMMEMORY;
            d.dwWidth = d.dwHeight = 64;
            IDirectDrawSurface* s = nullptr;
            dd1->CreateSurface(&d, &s, nullptr);
            if (s) {
                auto count = [&] {
                    int n = 0;
                    dd1->EnumSurfaces(DDENUMSURFACES_DOESEXIST | DDENUMSURFACES_ALL, nullptr, &n, CountSurfaces);
                    return n;
                };
                IDirectDrawSurface2* s2 = nullptr;
                IDirectDrawSurface3* s3 = nullptr;
                IDirectDrawSurface4* s4 = nullptr;
                const int n1 = count();
                s->QueryInterface(IID_IDirectDrawSurface2, reinterpret_cast<void**>(&s2));
                s->QueryInterface(IID_IDirectDrawSurface3, reinterpret_cast<void**>(&s3));
                const int n3 = count();
                if (s3) s3->Release();
                if (s2) s2->Release();
                const int n1again = count();
                CHECK(n1 == 1 && n3 == 3 && n1again == 1,
                      "EnumSurfaces lists a surface %d time(s); held as IDirectDrawSurface2 and 3 too: %d; those released: %d (1, 3, 1)", n1,
                      n3, n1again);
                s->QueryInterface(IID_IDirectDrawSurface4, reinterpret_cast<void**>(&s4));
                void* dev = nullptr;
                const HRESULT h4 = s4 ? s4->QueryInterface(IID_IDirect3DRGBDevice, &dev) : E_FAIL;
                IUnknown* dev1 = nullptr;
                const HRESULT h1 = s->QueryInterface(IID_IDirect3DRGBDevice, reinterpret_cast<void**>(&dev1));
                CHECK(h4 == DDERR_INVALIDPARAMS && !dev && h1 == DD_OK,
                      "QueryInterface for the software device: through IDirectDrawSurface4 0x%08lx (DDERR_INVALIDPARAMS), through "
                      "IDirectDrawSurface 0x%08lx",
                      h4, h1);
                if (dev1) dev1->Release();
                if (s4) s4->Release();
                s->Release();
            }
            // Direct3D 3's Begin/Vertex/End: Vertex fails until the device's first Begin (its
            // batch is made there), then is taken outside one too.
            IDirectDraw4* dd4 = nullptr;
            IDirect3D3* d3d3 = nullptr;
            IDirectDrawSurface4* rt = nullptr;
            IDirect3DDevice3* dev3 = nullptr;
            IDirect3DViewport3* vp = nullptr;
            dd1->QueryInterface(IID_IDirectDraw4, reinterpret_cast<void**>(&dd4));
            dd1->QueryInterface(IID_IDirect3D3, reinterpret_cast<void**>(&d3d3));
            DDSURFACEDESC2 rd = {};
            rd.dwSize = sizeof(rd);
            rd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
            rd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_SYSTEMMEMORY;
            rd.dwWidth = rd.dwHeight = 64;
            if (dd4) dd4->CreateSurface(&rd, &rt, nullptr);
            if (d3d3 && rt) d3d3->CreateDevice(IID_IDirect3DRGBDevice, rt, &dev3, nullptr);
            if (dev3 && SUCCEEDED(d3d3->CreateViewport(&vp, nullptr))) {
                dev3->AddViewport(vp);
                D3DVIEWPORT2 vd = {};
                vd.dwSize = sizeof(vd);
                vd.dwWidth = vd.dwHeight = 64;
                vd.dvClipX = -1.0f, vd.dvClipY = 1.0f, vd.dvClipWidth = vd.dvClipHeight = 2.0f;
                vd.dvMaxZ = 1.0f;
                vp->SetViewport2(&vd);
                dev3->SetCurrentViewport(vp);
                D3DTLVERTEX v[3] = {};
                const HRESULT v0 = dev3->Vertex(&v[0]), i0 = dev3->Index(0);
                dev3->BeginScene();
                dev3->Begin(D3DPT_TRIANGLELIST, D3DFVF_TLVERTEX, 0);
                for (D3DTLVERTEX& x : v) dev3->Vertex(&x);
                dev3->End(0);
                const HRESULT v1 = dev3->Vertex(&v[0]), i1 = dev3->Index(0);
                dev3->Begin(D3DPT_TRIANGLELIST, D3DFVF_TLVERTEX, 0);
                const HRESULT i2 = dev3->Index(0);
                dev3->End(0);
                const HRESULT f0 = dev3->DrawPrimitive(D3DPT_TRIANGLELIST, 0, v, 3, 0);
                dev3->EndScene();
                CHECK(v0 == DDERR_INVALIDPARAMS && i0 == DDERR_INVALIDPARAMS && v1 == D3D_OK && i1 == D3D_OK,
                      "IDirect3DDevice3 before its first Begin: Vertex 0x%08lx, Index 0x%08lx (DDERR_INVALIDPARAMS); after a Begin and its "
                      "End: Vertex 0x%08lx, Index 0x%08lx",
                      v0, i0, v1, i1);
                CHECK(i2 == DDERR_INVALIDPARAMS, "IDirect3DDevice3::Index inside a Begin that isn't indexed: 0x%08lx (DDERR_INVALIDPARAMS)", i2);
                D3DVERTEXBUFFERDESC vbd = {};
                vbd.dwSize = sizeof(vbd);
                vbd.dwCaps = D3DVBCAPS_SYSTEMMEMORY;
                vbd.dwFVF = D3DFVF_XYZ;
                IDirect3DVertexBuffer* vb = nullptr;
                const HRESULT vh = d3d3->CreateVertexBuffer(&vbd, &vb, 0, nullptr);
                CHECK(vh == DDERR_INVALIDPARAMS && !vb, "IDirect3D3::CreateVertexBuffer with no vertices: 0x%08lx (DDERR_INVALIDPARAMS)", vh);
                if (vb) vb->Release();
                CHECK(f0 == D3D_OK, "IDirect3DDevice3::DrawPrimitive with a vertex format of no position: 0x%08lx (D3D_OK)", f0);
            } else {
                CHECK(false, "a Direct3D 3 software device and viewport made");
            }
            if (vp) vp->Release();
            if (dev3) dev3->Release();
            if (rt) rt->Release();
            if (d3d3) d3d3->Release();
            if (dd4) dd4->Release();
            dd1->Release();
        }
    }

    {  // Direct3D 7.
        IDirect3D7* d3d = nullptr;
        dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
        for (int hard = 0; hard < 2 && d3d; hard++) {
            DDSURFACEDESC2 rd = {};
            rd.dwSize = sizeof(rd);
            rd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
            rd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | (hard ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
            rd.dwWidth = rd.dwHeight = 64;
            IDirectDrawSurface7* rt = nullptr;
            IDirect3DDevice7* dev = nullptr;
            dd->CreateSurface(&rd, &rt, nullptr);
            if (rt) d3d->CreateDevice(hard ? IID_IDirect3DHALDevice : IID_IDirect3DRGBDevice, rt, &dev);
            if (!dev) {
                CHECK(false, "a Direct3D 7 %s device made", hard ? "hardware" : "software");
                if (rt) rt->Release();
                continue;
            }
            DWORD aa = 1, edge = 1;
            dev->GetRenderState(D3DRENDERSTATE_ANTIALIAS, &aa);
            dev->GetRenderState(D3DRENDERSTATE_EDGEANTIALIAS, &edge);
            const DWORD want = hard ? 0xFFFFFFFF : 0;
            CHECK(aa == want && edge == want, "the %s device's ANTIALIAS and EDGEANTIALIAS states at first: 0x%lx, 0x%lx (0x%lx)",
                  hard ? "hardware" : "software", aa, edge, want);
            if (!hard) {
                BYTE info[16];
                memset(info, 0xEE, sizeof(info));
                const HRESULT g2 = dev->GetInfo(2, info, sizeof(info)), g9 = dev->GetInfo(9, info, sizeof(info));
                // (The generic failure code, not by its name: a line with that in it would count as a failed check.)
                CHECK(g2 == S_FALSE && g9 == HRESULT(0x80004005) && !info[0],
                      "GetInfo: id 2 0x%08lx (S_FALSE), id 9 0x%08lx (0x80004005), the buffer zeroed %d", g2, g9, !info[0]);
                D3DTLVERTEX tri[3] = {};
                dev->BeginScene();
                const HRESULT p0 = dev->DrawPrimitive(D3DPRIMITIVETYPE(0), D3DFVF_TLVERTEX, tri, 3, 0);
                const HRESULT p7 = dev->DrawPrimitive(D3DPRIMITIVETYPE(7), D3DFVF_TLVERTEX, tri, 3, 0);
                dev->EndScene();
                CHECK(p0 == D3D_OK && p7 == D3D_OK, "DrawPrimitive with primitive types 0 and 7: 0x%08lx, 0x%08lx (D3D_OK)", p0, p7);
                D3DVERTEXBUFFERDESC vd = {};
                vd.dwSize = sizeof(vd);
                vd.dwCaps = D3DVBCAPS_SYSTEMMEMORY;
                vd.dwFVF = D3DFVF_XYZ;
                IDirect3DVertexBuffer7* vb = nullptr;
                hr = d3d->CreateVertexBuffer(&vd, &vb, 0);
                CHECK(hr == DDERR_INVALIDPARAMS && !vb, "CreateVertexBuffer with no vertices: 0x%08lx (DDERR_INVALIDPARAMS)", hr);
                if (vb) vb->Release();
            }
            dev->Release();
            rt->Release();
        }
        if (d3d) d3d->Release();
    }

    {  // The emulation layer's caps are ddraw.dll's own, and an emulation-only object has nothing else.
        DDCAPS drv = {}, hel = {};
        drv.dwSize = hel.dwSize = sizeof(DDCAPS);
        dd->GetCaps(&drv, &hel);
        CHECK(hel.dwCaps == 0xF4C08241 && hel.dwCaps2 == DDCAPS2_CERTIFIED && hel.dwCKeyCaps == DDCKEYCAPS_SRCBLT &&
                  hel.dwFXCaps == 0x3FCE3 && hel.dwPalCaps == 0x347 && hel.dwZBufferBitDepths == DDBD_16 &&
                  hel.ddsCaps.dwCaps == 0x421350 && hel.ddsCaps.dwCaps2 == DDSCAPS2_CUBEMAP && hel.dwSSBCaps == hel.dwCaps,
              "the emulation's caps are XP's: caps 0x%lx, caps2 0x%lx, colour keys 0x%lx, effects 0x%lx, palettes 0x%lx, surfaces 0x%lx",
              hel.dwCaps, hel.dwCaps2, hel.dwCKeyCaps, hel.dwFXCaps, hel.dwPalCaps, hel.ddsCaps.dwCaps);
        IDirectDraw7* emu = nullptr;
        DirectDrawCreateEx(reinterpret_cast<GUID*>(DDCREATE_EMULATIONONLY), reinterpret_cast<void**>(&emu), IID_IDirectDraw7, nullptr);
        if (emu) {
            emu->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
            drv = {};
            drv.dwSize = sizeof(DDCAPS);
            emu->GetCaps(&drv, nullptr);
            DDSURFACEDESC2 d = {};
            d.dwSize = sizeof(d);
            d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
            d.dwWidth = d.dwHeight = 16;
            d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY;
            IDirectDrawSurface7* v = nullptr;
            const HRESULT vh = emu->CreateSurface(&d, &v, nullptr);
            if (v) v->Release();
            d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN;
            IDirectDrawSurface7* s = nullptr;
            const HRESULT sh = emu->CreateSurface(&d, &s, nullptr);
            if (s) s->GetSurfaceDesc(&d);
            if (s) s->Release();
            int devices = 0;
            IDirect3D7* d3d = nullptr;
            emu->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
            if (d3d) {
                d3d->EnumDevices(CountDevices, &devices);
                d3d->Release();
            }
            CHECK(drv.dwCaps == DDCAPS_NOHARDWARE && vh == DDERR_NODIRECTDRAWHW && sh == DD_OK &&
                      (d.ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) && devices == 1,
                  "an emulation-only object: driver caps 0x%lx (DDCAPS_NOHARDWARE), a video-memory surface 0x%08lx "
                  "(DDERR_NODIRECTDRAWHW), one with no memory type 0x%08lx with caps 0x%lx, %d Direct3D 7 device(s) (the software one)",
                  drv.dwCaps, vh, sh, d.ddsCaps.dwCaps, devices);
            emu->Release();
        } else {
            CHECK(false, "an emulation-only object made");
        }
    }
    DestroyWindow(hwnd);
    dd->Release();
    return 0;
}
