// ddtest: formats, an 8-bit desktop, YUV surfaces, own DCs, key ranges, lifetimes, cooperative levels.
#include "ddtest.h"

// A texture format as a short name ("565", "P4", "A8L8"), and a device's list of them in order.
static void ListFormat(const DDPIXELFORMAT& f, std::string* list) {
    const char* name = "?";
    if (f.dwFlags & DDPF_PALETTEINDEXED4) name = "P4";
    else if (f.dwFlags & DDPF_PALETTEINDEXED8) name = "P8";
    else if (f.dwFlags == DDPF_LUMINANCE) name = f.dwLuminanceBitCount == 8 ? "L8" : "?";
    else if (f.dwFlags == (DDPF_LUMINANCE | DDPF_ALPHAPIXELS)) name = f.dwLuminanceBitCount == 16 ? "A8L8" : "A4L4";
    else if (f.dwFlags == DDPF_ALPHA) name = "A";
    else if (f.dwFlags == DDPF_RGB && f.dwRGBBitCount == 32) name = "X8";
    else if (f.dwFlags == (DDPF_RGB | DDPF_ALPHAPIXELS) && f.dwRGBBitCount == 32) name = "A8";
    else if (f.dwFlags == DDPF_RGB && f.dwRGBBitCount == 16) name = f.dwGBitMask == 0x07E0 ? "565" : "555";
    else if (f.dwFlags == (DDPF_RGB | DDPF_ALPHAPIXELS) && f.dwRGBBitCount == 16)
        name = f.dwRGBAlphaBitMask == 0x8000 ? "1555" : "4444";
    if (!list->empty()) *list += ' ';
    *list += name;
}
static HRESULT WINAPI ListFormatCb(DDPIXELFORMAT* f, void* list) {
    ListFormat(*f, static_cast<std::string*>(list));
    return D3DENUMRET_OK;
}
static HRESULT WINAPI ListFormatCb2(DDSURFACEDESC* d, void* list) {
    ListFormat(d->ddpfPixelFormat, static_cast<std::string*>(list));
    return D3DENUMRET_OK;
}

// 1-, 2- and 4-bit palettized surfaces, luminance and alpha-only textures: what ddraw.dll makes
// of them (memory to lock, a palette of their size, a DC where GDI has the format and the
// surface a palette; no blits for the low depths, copies between the same format for the others).
int RunFormats() {
    IDirectDraw7* dd = nullptr;
    if (FAILED(DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr))) return 1;
    HWND hwnd = MakeWindow(WS_OVERLAPPEDWINDOW, 320, 240);
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    auto make = [&](const DDPIXELFORMAT& pf, int w, int h, HRESULT* hrOut = nullptr, bool texture = false) {
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        d.ddsCaps.dwCaps = (texture ? DDSCAPS_TEXTURE : DDSCAPS_OFFSCREENPLAIN) | DDSCAPS_SYSTEMMEMORY;
        d.dwWidth = DWORD(w);
        d.dwHeight = DWORD(h);
        d.ddpfPixelFormat = pf;
        d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
        IDirectDrawSurface7* s = nullptr;
        const HRESULT hr = dd->CreateSurface(&d, &s, nullptr);
        if (hrOut) *hrOut = hr;
        return s;
    };
    auto indexed = [](int bits, DWORD count) {
        DDPIXELFORMAT pf = {};
        pf.dwFlags = DDPF_RGB | (bits == 1 ? DDPF_PALETTEINDEXED1 : bits == 2 ? DDPF_PALETTEINDEXED2 : DDPF_PALETTEINDEXED4);
        pf.dwRGBBitCount = count;
        return pf;
    };
    // Rows of `n` bytes written through Lock and read back through another.
    auto rows = [](IDirectDrawSurface7* s, int h, int n, BYTE seed, LONG* pitch) {
        DDSURFACEDESC2 l = {};
        l.dwSize = sizeof(l);
        if (FAILED(s->Lock(nullptr, &l, DDLOCK_WAIT, nullptr))) return false;
        *pitch = l.lPitch;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < n; x++) (static_cast<BYTE*>(l.lpSurface) + y * l.lPitch)[x] = BYTE(seed + y * 16 + x);
        s->Unlock(nullptr);
        bool same = SUCCEEDED(s->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr));
        if (!same) return false;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < n; x++) same = same && (static_cast<BYTE*>(l.lpSurface) + y * l.lPitch)[x] == BYTE(seed + y * 16 + x);
        s->Unlock(nullptr);
        return same;
    };
    for (int bits : {1, 2, 4}) {
        HRESULT hr = E_FAIL;
        IDirectDrawSurface7* s = make(indexed(bits, DWORD(bits)), 20, 3, &hr);
        const int rowBytes = (20 * bits + 7) / 8;
        DDPIXELFORMAT got = {};
        got.dwSize = sizeof(got);
        LONG pitch = 0;
        const bool kept = s && SUCCEEDED(s->GetPixelFormat(&got)) && rows(s, 3, rowBytes, BYTE(bits), &pitch);
        CHECK(kept && got.dwFlags == indexed(bits, 0).dwFlags && got.dwRGBBitCount == DWORD(bits) && pitch >= rowBytes,
              "a %d-bit palettized surface (0x%08lx): format flags 0x%lx, %lu bits, pitch %ld for rows of %d bytes, rows kept %d",
              bits, hr, got.dwFlags, got.dwRGBBitCount, pitch, rowBytes, kept);
        if (!s) continue;
        // No DC before it has a palette (the display isn't palettized).
        HDC bare = nullptr;
        const HRESULT noPal = s->GetDC(&bare);
        if (SUCCEEDED(noPal)) s->ReleaseDC(bare);
        CHECK(noPal == DDERR_CANTCREATEDC, "its DC without a palette: 0x%08lx (DDERR_CANTCREATEDC)", noPal);
        // Its palette: one of its own size.
        PALETTEENTRY pe[256] = {};
        pe[1] = {10, 200, 30, 0};
        IDirectDrawPalette *own = nullptr, *big = nullptr;
        dd->CreatePalette(bits == 1 ? DDPCAPS_1BIT : bits == 2 ? DDPCAPS_2BIT : DDPCAPS_4BIT, pe, &own, nullptr);
        dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256, pe, &big, nullptr);
        const HRESULT wrong = big ? s->SetPalette(big) : E_FAIL, right = own ? s->SetPalette(own) : E_FAIL;
        CHECK(wrong == DDERR_INVALIDPIXELFORMAT && right == DD_OK,
              "its palette: an 8-bit one 0x%08lx (DDERR_INVALIDPIXELFORMAT), one of %d entries 0x%08lx", wrong, 1 << bits, right);
        // No blits, as ddraw.dll's emulation layer: fills, copies out and in.
        IDirectDrawSurface7* twin = make(indexed(bits, DWORD(bits)), 20, 3);
        IDirectDrawSurface7* rgb = Make32(dd, 20, 3);
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        const HRESULT fill = s->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        const HRESULT same = twin ? twin->Blt(nullptr, s, nullptr, DDBLT_WAIT, nullptr) : E_FAIL;
        const HRESULT out = rgb ? rgb->Blt(nullptr, s, nullptr, DDBLT_WAIT, nullptr) : E_FAIL;
        const HRESULT in = rgb ? s->BltFast(0, 0, rgb, nullptr, DDBLTFAST_WAIT) : E_FAIL;
        CHECK(fill == DDERR_UNSUPPORTED && same == DDERR_UNSUPPORTED && out == DDERR_UNSUPPORTED && in == DDERR_UNSUPPORTED,
              "its blits are DDERR_UNSUPPORTED: a fill 0x%08lx, a copy to its like 0x%08lx, to 32 bits 0x%08lx, from 32 bits 0x%08lx",
              fill, same, out, in);
        // A DC where GDI has the format (1 and 4 bits), drawing with the surface's palette.
        DDSURFACEDESC2 l = {};
        l.dwSize = sizeof(l);
        if (SUCCEEDED(s->Lock(nullptr, &l, DDLOCK_WAIT, nullptr))) {
            memset(l.lpSurface, bits == 1 ? 0xFF : bits == 2 ? 0x55 : 0x11, size_t(l.lPitch) * 3);  // index 1 everywhere
            s->Unlock(nullptr);
        }
        HDC dc = nullptr;
        const HRESULT dr = s->GetDC(&dc);
        COLORREF c = 0xBAD;
        if (SUCCEEDED(dr)) {
            c = GetPixel(dc, 5, 1);
            s->ReleaseDC(dc);
        }
        CHECK(bits == 2 ? FAILED(dr) : SUCCEEDED(dr) && c == RGB(10, 200, 30),
              "its DC: 0x%08lx, a pixel of index 1 is 0x%06lx through it (%s)", dr, c,
              bits == 2 ? "none: GDI has no 2-bit bitmaps" : "the palette's 0x1ec80a");
        if (rgb) rgb->Release();
        if (twin) twin->Release();
        s->Release();
        if (big) big->Release();
        if (own) own->Release();
    }
    {
        HRESULT mixed = E_FAIL, count = E_FAIL, bare = E_FAIL;
        DDPIXELFORMAT two = indexed(4, 4), noRgb = indexed(4, 4);
        two.dwFlags |= DDPF_PALETTEINDEXED1;
        noRgb.dwFlags &= ~DWORD(DDPF_RGB);
        IDirectDrawSurface7* a = make(two, 8, 8, &mixed);
        IDirectDrawSurface7* b = make(indexed(4, 8), 8, 8, &count);
        IDirectDrawSurface7* c = make(noRgb, 8, 8, &bare);
        CHECK(!a && !b && !c && FAILED(mixed) && FAILED(count) && bare == DDERR_INVALIDPIXELFORMAT,
              "palettized formats refused: two depths flagged 0x%08lx, 4-bit flagged with a count of 8 0x%08lx, "
              "4-bit without DDPF_RGB 0x%08lx (DDERR_INVALIDPIXELFORMAT)", mixed, count, bare);
        if (a) a->Release();
        if (b) b->Release();
        if (c) c->Release();
        // 8 bits: palettized with both its flags; DDPF_RGB without masks is no format.
        DDPIXELFORMAT flagOnly = {}, noMasks = {}, both = {}, rgb332 = {};
        flagOnly.dwFlags = DDPF_PALETTEINDEXED8;
        noMasks.dwFlags = DDPF_RGB;
        both.dwFlags = DDPF_RGB | DDPF_PALETTEINDEXED8;
        flagOnly.dwRGBBitCount = noMasks.dwRGBBitCount = both.dwRGBBitCount = 8;
        HRESULT h1 = E_FAIL, h2 = E_FAIL, h3 = E_FAIL;
        a = make(flagOnly, 8, 8, &h1);
        b = make(noMasks, 8, 8, &h2);
        c = make(both, 8, 8, &h3);
        CHECK(!a && !b && c && h1 == DDERR_INVALIDPIXELFORMAT && h2 == DDERR_INVALIDPIXELFORMAT,
              "8 bits: palettized without DDPF_RGB 0x%08lx, DDPF_RGB without masks 0x%08lx (DDERR_INVALIDPIXELFORMAT), "
              "palettized with both flags 0x%08lx", h1, h2, h3);
        if (a) a->Release();
        if (b) b->Release();
        if (c) c->Release();
        // 8-bit RGB 3-3-2: a texture's format alone.
        rgb332.dwFlags = DDPF_RGB;
        rgb332.dwRGBBitCount = 8;
        rgb332.dwRBitMask = 0xE0;
        rgb332.dwGBitMask = 0x1C;
        rgb332.dwBBitMask = 0x03;
        a = make(rgb332, 8, 8, &h1);
        b = make(rgb332, 8, 8, &h2, true);
        CHECK(!a && h1 == DDERR_INVALIDPIXELFORMAT && b, "8-bit RGB 3-3-2: a plain surface 0x%08lx (DDERR_INVALIDPIXELFORMAT), a texture 0x%08lx",
              h1, h2);
        if (a) a->Release();
        if (b) b->Release();
    }
    // Luminance (with alpha or not) and alpha-only: textures only, as ddraw.dll.
    struct Kind {
        const char* name;
        DWORD flags, bits, lum, alpha;
    };
    static const Kind kKinds[] = {{"8-bit luminance", DDPF_LUMINANCE, 8, 0xFF, 0},
                                  {"luminance with alpha, 16 bits", DDPF_LUMINANCE | DDPF_ALPHAPIXELS, 16, 0xFF, 0xFF00},
                                  {"luminance with alpha, 8 bits", DDPF_LUMINANCE | DDPF_ALPHAPIXELS, 8, 0x0F, 0xF0},
                                  {"alpha-only", DDPF_ALPHA, 8, 0, 0}};
    for (const Kind& k : kKinds) {
        DDPIXELFORMAT pf = {};
        pf.dwFlags = k.flags;
        pf.dwLuminanceBitCount = k.bits;  // (dwAlphaBitDepth, the same field)
        pf.dwLuminanceBitMask = k.lum;
        pf.dwLuminanceAlphaBitMask = k.alpha;
        HRESULT hr = E_FAIL, plainHr = E_FAIL;
        IDirectDrawSurface7* plain = make(pf, 8, 4, &plainHr);
        CHECK(!plain && plainHr == DDERR_INVALIDPIXELFORMAT, "a plain surface of %s: 0x%08lx (DDERR_INVALIDPIXELFORMAT)", k.name,
              plainHr);
        if (plain) plain->Release();
        IDirectDrawSurface7* s = make(pf, 8, 4, &hr, true);
        IDirectDrawSurface7* twin = make(pf, 8, 4, nullptr, true);
        IDirectDrawSurface7* rgb = Make32(dd, 8, 4);
        DDPIXELFORMAT got = {};
        got.dwSize = sizeof(got);
        LONG pitch = 0;
        const int rowBytes = int(8 * k.bits / 8);
        const bool kept = s && SUCCEEDED(s->GetPixelFormat(&got)) && rows(s, 4, rowBytes, 0x40, &pitch);
        CHECK(kept && got.dwFlags == k.flags && got.dwLuminanceBitCount == k.bits && got.dwLuminanceBitMask == k.lum &&
                  (k.flags == DDPF_ALPHA || got.dwLuminanceAlphaBitMask == k.alpha),
              "a texture of %s (0x%08lx): format flags 0x%lx, %lu bits, masks 0x%lx and 0x%lx, rows kept %d", k.name, hr,
              got.dwFlags, got.dwLuminanceBitCount, got.dwLuminanceBitMask, got.dwLuminanceAlphaBitMask, kept);
        // Copied as it is to another of its format; nothing converts it.
        const HRESULT copy = s && twin ? twin->Blt(nullptr, s, nullptr, DDBLT_WAIT, nullptr) : E_FAIL;
        bool copied = SUCCEEDED(copy);
        DDSURFACEDESC2 l = {};
        l.dwSize = sizeof(l);
        if (copied && SUCCEEDED(twin->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
            for (int y = 0; y < 4; y++)
                for (int x = 0; x < rowBytes; x++)
                    copied = copied && (static_cast<BYTE*>(l.lpSurface) + y * l.lPitch)[x] == BYTE(0x40 + y * 16 + x);
            twin->Unlock(nullptr);
        }
        const HRESULT out = s && rgb ? rgb->Blt(nullptr, s, nullptr, DDBLT_WAIT, nullptr) : E_FAIL;
        const HRESULT in = s && rgb ? s->Blt(nullptr, rgb, nullptr, DDBLT_WAIT, nullptr) : E_FAIL;
        HDC dc = nullptr;
        const HRESULT dr = s ? s->GetDC(&dc) : E_FAIL;
        if (SUCCEEDED(dr)) s->ReleaseDC(dc);
        CHECK(copied && out == DDERR_UNSUPPORTED && in == DDERR_UNSUPPORTED && FAILED(dr),
              "its blits: to its like 0x%08lx (copied %d), to 32 bits 0x%08lx and from 32 bits 0x%08lx (DDERR_UNSUPPORTED); "
              "no DC (0x%08lx)", copy, copied, out, in, dr);
        if (rgb) rgb->Release();
        if (twin) twin->Release();
        if (s) s->Release();
    }
    // Not made: luminance flagged as RGB too (as ddraw.dll), and layouts dd2d9 has no texture
    // for (its own limit: the ones Direct3D 9 has are made).
    {
        DDPIXELFORMAT lumRgb = {}, alpha4 = {}, lum24 = {}, alphaRgb = {}, lumBump = {};
        lumRgb.dwFlags = DDPF_LUMINANCE | DDPF_RGB;
        lumRgb.dwLuminanceBitCount = 8;
        lumRgb.dwLuminanceBitMask = 0xFF;
        alpha4.dwFlags = DDPF_ALPHA;
        alpha4.dwAlphaBitDepth = 4;
        lum24.dwFlags = DDPF_LUMINANCE;
        lum24.dwLuminanceBitCount = 24;
        lum24.dwLuminanceBitMask = 0xFFFFFF;
        HRESULT h1 = E_FAIL, h2 = E_FAIL, h3 = E_FAIL;
        IDirectDrawSurface7* a = make(lumRgb, 8, 8, &h1, true);
        IDirectDrawSurface7* b = make(alpha4, 8, 8, &h2, true);
        IDirectDrawSurface7* c = make(lum24, 8, 8, &h3, true);
        CHECK(!a && !b && !c, "refused: luminance flagged with RGB 0x%08lx, 4-bit alpha-only 0x%08lx, 24-bit luminance 0x%08lx", h1, h2, h3);
        if (a) a->Release();
        if (b) b->Release();
        if (c) c->Release();
        // DDPF_ALPHA with another flag is DDERR_INVALIDPARAMS (as ddraw.dll); a bump map
        // flagged luminance too is no format.
        alphaRgb.dwFlags = DDPF_ALPHA | DDPF_RGB;
        alphaRgb.dwRGBBitCount = 16;
        alphaRgb.dwRBitMask = 0xF800;
        alphaRgb.dwGBitMask = 0x07E0;
        alphaRgb.dwBBitMask = 0x001F;
        lumBump.dwFlags = DDPF_LUMINANCE | DDPF_BUMPDUDV;
        lumBump.dwBumpBitCount = 16;
        lumBump.dwBumpDuBitMask = 0xFF;
        lumBump.dwBumpDvBitMask = 0xFF00;
        HRESULT h4 = E_FAIL, h5 = E_FAIL, h6 = E_FAIL;
        a = make(alphaRgb, 8, 8, &h4, true);
        b = make(alphaRgb, 8, 8, &h5);
        c = make(lumBump, 8, 8, &h6, true);
        CHECK(!a && !b && !c && h4 == DDERR_INVALIDPARAMS && h5 == DDERR_INVALIDPARAMS && h6 == DDERR_INVALIDPIXELFORMAT,
              "5-6-5 flagged alpha-only too: a texture 0x%08lx, a plain surface 0x%08lx (DDERR_INVALIDPARAMS); a bump map flagged "
              "luminance 0x%08lx (DDERR_INVALIDPIXELFORMAT)", h4, h5, h6);
        if (a) a->Release();
        if (b) b->Release();
        if (c) c->Release();
    }
    // The texture formats the devices list, in order: the software ones as Windows XP's, the
    // hardware ones with luminance from Direct3D 3 on.
    {
        const char* const kFull = "X8 A8 565 555 P4 P8 1555 4444 L8 A8L8";
        auto has = [](const std::string& list, const char* name) {
            return (" " + list + " ").find(std::string(" ") + name + " ") != std::string::npos;
        };
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
        d.dwWidth = d.dwHeight = 32;
        IDirectDrawSurface7 *soft7 = nullptr, *hard7 = nullptr;
        d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_SYSTEMMEMORY;
        dd->CreateSurface(&d, &soft7, nullptr);
        d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
        dd->CreateSurface(&d, &hard7, nullptr);
        IDirect3D7* d3d7 = nullptr;
        dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d7));
        std::string rgb7, hal7;
        IDirect3DDevice7* dev7 = nullptr;
        if (d3d7 && soft7 && SUCCEEDED(d3d7->CreateDevice(IID_IDirect3DRGBDevice, soft7, &dev7))) {
            dev7->EnumTextureFormats(ListFormatCb, &rgb7);
            dev7->Release();
        }
        if (d3d7 && hard7 && SUCCEEDED(d3d7->CreateDevice(IID_IDirect3DHALDevice, hard7, &dev7))) {
            dev7->EnumTextureFormats(ListFormatCb, &hal7);
            dev7->Release();
        }
        CHECK(rgb7 == kFull, "Direct3D 7's RGB device lists: %s (%s)", rgb7.c_str(), kFull);
        // The RGB device's clear, as XP's software rasterizer leaves it: 4-bit channels and
        // the alpha bit scaled down and cut, the byte no channel has clear.
        struct Soft {
            const char* name;
            DWORD bits, r, g, b, a, first, second;  // held after 0x40c02010 and 0xc0c0c0c0
        };
        static const Soft kSoft[] = {
            {"1-5-5-5", 16, 0x7C00, 0x03E0, 0x001F, 0x8000, 0x6082, 0x6318},
            {"4-4-4-4", 16, 0x0F00, 0x00F0, 0x000F, 0xF000, 0x3B10, 0xBBBB},
            {"8-8-8 in 32 bits", 32, 0xFF0000, 0xFF00, 0xFF, 0, 0x00C02010, 0x00C0C0C0},
            {"8-8-8-8", 32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000, 0x40C02010, 0xC0C0C0C0},
        };
        for (const Soft& k : kSoft) {
            DDSURFACEDESC2 td = d;
            td.dwFlags |= DDSD_PIXELFORMAT;
            td.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_SYSTEMMEMORY;
            td.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
            td.ddpfPixelFormat.dwFlags = DDPF_RGB | (k.a ? DDPF_ALPHAPIXELS : 0);
            td.ddpfPixelFormat.dwRGBBitCount = k.bits;
            td.ddpfPixelFormat.dwRBitMask = k.r;
            td.ddpfPixelFormat.dwGBitMask = k.g;
            td.ddpfPixelFormat.dwBBitMask = k.b;
            td.ddpfPixelFormat.dwRGBAlphaBitMask = k.a;
            IDirectDrawSurface7* target = nullptr;
            DWORD held[2] = {0xBAD, 0xBAD};
            dev7 = nullptr;
            if (d3d7 && SUCCEEDED(dd->CreateSurface(&td, &target, nullptr)) &&
                SUCCEEDED(d3d7->CreateDevice(IID_IDirect3DRGBDevice, target, &dev7))) {
                for (int i = 0; i < 2; i++) {
                    dev7->Clear(0, nullptr, D3DCLEAR_TARGET, i ? 0xC0C0C0C0 : 0x40C02010, 1.0f, 0);
                    DDSURFACEDESC2 l = {};
                    l.dwSize = sizeof(l);
                    if (FAILED(target->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) continue;
                    held[i] = k.bits == 16 ? *static_cast<const WORD*>(l.lpSurface) : *static_cast<const DWORD*>(l.lpSurface);
                    target->Unlock(nullptr);
                }
            }
            CHECK(held[0] == k.first && held[1] == k.second,
                  "Direct3D 7's RGB device clearing a %s target to 0x40c02010 leaves 0x%lx (0x%lx), to 0xc0c0c0c0 0x%lx (0x%lx)", k.name,
                  held[0], k.first, held[1], k.second);
            if (dev7) dev7->Release();
            if (target) target->Release();
        }
        CHECK(has(hal7, "L8") && has(hal7, "A8L8") && has(hal7, "A4L4") && has(hal7, "A") && !has(hal7, "P4"),
              "Direct3D 7's hardware device lists: %s (with L8, A8L8, A4L4 and A; without P4)", hal7.c_str());
        if (d3d7) d3d7->Release();
        if (hard7) hard7->Release();
        if (soft7) soft7->Release();
        // Direct3D 3 and 2, on a DirectDraw object of their time.
        IDirectDraw* dd1 = nullptr;
        IDirectDraw4* dd4 = nullptr;
        IDirect3D3* d3d3 = nullptr;
        IDirect3D2* d3d2 = nullptr;
        if (SUCCEEDED(DirectDrawCreate(nullptr, &dd1, nullptr))) {
            dd1->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
            dd1->QueryInterface(IID_IDirectDraw4, reinterpret_cast<void**>(&dd4));
            dd1->QueryInterface(IID_IDirect3D3, reinterpret_cast<void**>(&d3d3));
            dd1->QueryInterface(IID_IDirect3D2, reinterpret_cast<void**>(&d3d2));
        }
        std::string rgb3, hal3, rgb2, hal2, mmx2;
        DWORD cleared[2] = {0xBAD, 0xBAD};  // an 8-8-8-8 target after Clear2 to 0xc0c0c0c0: software, hardware
        for (int hard = 0; hard < 2 && dd4 && d3d3 && d3d2; hard++) {
            d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | (hard ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
            IDirectDrawSurface4* s4 = nullptr;
            IDirectDrawSurface* s1 = nullptr;
            if (FAILED(dd4->CreateSurface(&d, &s4, nullptr))) continue;
            s4->QueryInterface(IID_IDirectDrawSurface, reinterpret_cast<void**>(&s1));
            IDirect3DDevice3* dev3 = nullptr;
            if (SUCCEEDED(d3d3->CreateDevice(hard ? IID_IDirect3DHALDevice : IID_IDirect3DRGBDevice, s4, &dev3, nullptr))) {
                dev3->EnumTextureFormats(ListFormatCb, hard ? &hal3 : &rgb3);
                dev3->Release();
            }
            IDirect3DDevice2* dev2 = nullptr;
            if (s1 && SUCCEEDED(d3d2->CreateDevice(hard ? IID_IDirect3DHALDevice : IID_IDirect3DRGBDevice, s1, &dev2))) {
                dev2->EnumTextureFormats(ListFormatCb2, hard ? &hal2 : &rgb2);
                dev2->Release();
            }
            if (!hard && s1 && SUCCEEDED(d3d2->CreateDevice(IID_IDirect3DMMXDevice, s1, &dev2))) {
                dev2->EnumTextureFormats(ListFormatCb2, &mmx2);
                dev2->Release();
            }
            if (s1) s1->Release();
            s4->Release();
            // A clear through the viewport, into a target with alpha.
            DDSURFACEDESC2 ad = d;
            ad.dwFlags |= DDSD_PIXELFORMAT;
            SetFormat(&ad.ddpfPixelFormat, 32, true);
            IDirectDrawSurface4* target = nullptr;
            IDirect3DViewport3* vp = nullptr;
            dev3 = nullptr;
            if (SUCCEEDED(dd4->CreateSurface(&ad, &target, nullptr)) &&
                SUCCEEDED(d3d3->CreateDevice(hard ? IID_IDirect3DHALDevice : IID_IDirect3DRGBDevice, target, &dev3, nullptr)) &&
                SUCCEEDED(d3d3->CreateViewport(&vp, nullptr)) && SUCCEEDED(dev3->AddViewport(vp))) {
                D3DVIEWPORT2 vd = {};
                vd.dwSize = sizeof(vd);
                vd.dwWidth = vd.dwHeight = 32;
                vd.dvClipX = -1.0f, vd.dvClipY = 1.0f, vd.dvClipWidth = vd.dvClipHeight = 2.0f;
                vd.dvMaxZ = 1.0f;
                vp->SetViewport2(&vd);
                dev3->SetCurrentViewport(vp);
                D3DRECT all = {{0}, {0}, {32}, {32}};
                vp->Clear2(1, &all, D3DCLEAR_TARGET, 0xC0C0C0C0, 1.0f, 0);
                DDSURFACEDESC2 l = {};
                l.dwSize = sizeof(l);
                if (SUCCEEDED(target->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                    cleared[hard] = *static_cast<const DWORD*>(l.lpSurface);
                    target->Unlock(nullptr);
                }
            }
            if (vp) vp->Release();
            if (dev3) dev3->Release();
            if (target) target->Release();
        }
        CHECK(cleared[0] == 0x00C0C0C0 && cleared[1] == 0xC0C0C0C0,
              "Direct3D 3's Clear2 to 0xc0c0c0c0 on an 8-8-8-8 target: the RGB device leaves 0x%08lx (0x00c0c0c0: no alpha written), "
              "the hardware device 0x%08lx (0xc0c0c0c0)", cleared[0], cleared[1]);
        CHECK(rgb3 == kFull, "Direct3D 3's RGB device lists: %s (%s)", rgb3.c_str(), kFull);
        CHECK(has(hal3, "L8") && has(hal3, "A8L8") && !has(hal3, "A4L4") && !has(hal3, "A") && !has(hal3, "P4"),
              "Direct3D 3's hardware device lists: %s (with L8 and A8L8; without A4L4, A and P4)", hal3.c_str());
        CHECK(rgb2 == "X8 A8 565 555 P4 P8" && mmx2 == "P8", "Direct3D 2's RGB device lists: %s (X8 A8 565 555 P4 P8); its MMX one: %s (P8)",
              rgb2.c_str(), mmx2.c_str());
        CHECK(!hal2.empty() && !has(hal2, "L8") && !has(hal2, "A8L8") && !has(hal2, "P4"),
              "Direct3D 2's hardware device lists: %s (no luminance, no P4)", hal2.c_str());
        if (d3d2) d3d2->Release();
        if (d3d3) d3d3->Release();
        if (dd4) dd4->Release();
        if (dd1) dd1->Release();
    }
    const ULONG left = dd->Release();
    CHECK(left == 0, "DirectDraw released (refcount %lu)", left);
    DestroyWindow(hwnd);
    return 0;
}

// "desktop8", with desktopbpp=8 in dd2d9.ini: the desktop a 256-colour one to the game, through
// DirectDraw, GDI's device capabilities and the display settings alike.
int RunDesktop8() {
    IDirectDraw7* dd = nullptr;
    if (FAILED(DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr))) return 1;
    HWND hwnd = MakeWindow(WS_OVERLAPPEDWINDOW, 320, 240);
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    DDSURFACEDESC2 mode = {};
    mode.dwSize = sizeof(mode);
    HRESULT hr = dd->GetDisplayMode(&mode);
    CHECK(SUCCEEDED(hr) && (mode.ddpfPixelFormat.dwFlags & DDPF_PALETTEINDEXED8) && mode.ddpfPixelFormat.dwRGBBitCount == 8,
          "desktopbpp=8: GetDisplayMode says %lu bits, format flags 0x%lx (8, palettized)", mode.ddpfPixelFormat.dwRGBBitCount,
          mode.ddpfPixelFormat.dwFlags);
    HDC screen = GetDC(nullptr);
    const int bits = GetDeviceCaps(screen, BITSPIXEL), raster = GetDeviceCaps(screen, RASTERCAPS),
              entries = GetDeviceCaps(screen, SIZEPALETTE);
    ReleaseDC(nullptr, screen);
    CHECK(bits == 8 && (raster & RC_PALETTE) && entries == 256,
          "desktopbpp=8: the screen's DC has %d bits a pixel, a palette %d, of %d entries (8, yes, 256)", bits,
          (raster & RC_PALETTE) != 0, entries);
    DEVMODEA dm = {};
    dm.dmSize = sizeof(dm);
    const BOOL got = EnumDisplaySettingsA(nullptr, ENUM_CURRENT_SETTINGS, &dm);
    // (The mode read put back: its made-up depth isn't asked of the real display.)
    const LONG back = got ? ChangeDisplaySettingsA(&dm, CDS_TEST) : -99;
    CHECK(got && dm.dmBitsPerPel == 8 && back == DISP_CHANGE_SUCCESSFUL,
          "desktopbpp=8: the current display settings say %lu bits (8); asking for them again gives %ld (0)", dm.dmBitsPerPel,
          back);
    // The primary and a plain surface are 8-bit palettized; the primary takes a palette, and
    // a surface without one has a DC (the screen is palettized).
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7 *prim = nullptr, *plain = nullptr;
    hr = dd->CreateSurface(&d, &prim, nullptr);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    d.dwWidth = d.dwHeight = 16;
    const HRESULT hr2 = dd->CreateSurface(&d, &plain, nullptr);
    DDPIXELFORMAT pf = {}, pf2 = {};
    pf.dwSize = pf2.dwSize = sizeof(pf);
    if (prim) prim->GetPixelFormat(&pf);
    if (plain) plain->GetPixelFormat(&pf2);
    PALETTEENTRY pe[256] = {};
    pe[7] = {200, 100, 50, 0};
    IDirectDrawPalette* pal = nullptr;
    dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256, pe, &pal, nullptr);
    const HRESULT sp = prim && pal ? prim->SetPalette(pal) : E_FAIL;
    HDC dc = nullptr;
    const HRESULT dr = plain ? plain->GetDC(&dc) : E_FAIL;
    if (SUCCEEDED(dr)) plain->ReleaseDC(dc);
    CHECK(SUCCEEDED(hr) && SUCCEEDED(hr2) && (pf.dwFlags & DDPF_PALETTEINDEXED8) && (pf2.dwFlags & DDPF_PALETTEINDEXED8) &&
              sp == DD_OK && dr == DD_OK,
          "desktopbpp=8: the primary (0x%08lx, format flags 0x%lx) and a plain surface (0x%08lx, 0x%lx) are 8-bit palettized; "
          "SetPalette on the primary 0x%08lx, GetDC on the plain one without a palette 0x%08lx",
          hr, pf.dwFlags, hr2, pf2.dwFlags, sp, dr);
    // (A 4-bit one without a palette has none on a palettized display either.)
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
    d.ddpfPixelFormat.dwFlags = DDPF_RGB | DDPF_PALETTEINDEXED4;
    d.ddpfPixelFormat.dwRGBBitCount = 4;
    IDirectDrawSurface7* four = nullptr;
    dd->CreateSurface(&d, &four, nullptr);
    const HRESULT dr4 = four ? four->GetDC(&dc) : E_FAIL;
    if (SUCCEEDED(dr4)) four->ReleaseDC(dc);
    CHECK(dr4 == DDERR_CANTCREATEDC, "desktopbpp=8: GetDC on a 4-bit surface without a palette 0x%08lx (DDERR_CANTCREATEDC)", dr4);
    if (four) four->Release();
    // Drawn into the window through the primary: shown in its palette's colours.
    IDirectDrawClipper* clip = nullptr;
    dd->CreateClipper(0, &clip, nullptr);
    int right = 0, other = 0;
    std::vector<std::string> seen;
    HRESULT fr = E_FAIL;
    COLORREF last = CLR_INVALID;
    if (prim && clip && SUCCEEDED(sp)) {
        clip->SetHWnd(0, hwnd);
        prim->SetClipper(clip);
        auto client = [&] {
            RECT r;
            GetClientRect(hwnd, &r);
            MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&r), 2);
            return r;
        };
        auto fill = [&](RECT r) {
            DDBLTFX fx = {};
            fx.dwSize = sizeof(fx);
            fx.dwFillColor = 7;
            return prim->Blt(&r, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        };
        RECT cr = client();
        fr = fill(cr);
        bool shown = false;  // (up to 5 s for the presenter's device to be made; then it stays)
        // (What was seen, told when the check fails: each colour, when it came, and the window there.)
        const DWORD start = GetTickCount();
        auto told = [&](const char* what, COLORREF c) {
            if (seen.size() >= 24) return;
            const HWND at = WindowFromPoint(POINT{(cr.left + cr.right) / 2, (cr.top + cr.bottom) / 2});
            char cls[64] = "none", line[256];
            if (at) GetClassNameA(at, cls, sizeof(cls));
            snprintf(line, sizeof(line), "%s 0x%06lx at %lu ms, client %ld,%ld-%ld,%ld, there %s (\"%s\"), in front %d", what, c,
                     GetTickCount() - start, cr.left, cr.top, cr.right, cr.bottom, at == hwnd ? "the test's window" : "another", cls,
                     GetForegroundWindow() == hwnd);
            seen.push_back(line);
        };
        for (int i = 0; i < 200 && right + other < 30; i++) {
            Pump();
            Sleep(25);
            // (Moved or sized by the window manager: filled again, as a game redraws, and awaited.)
            if (const RECT now = client(); !EqualRect(&now, &cr)) {
                cr = now;
                fr = fill(cr);
                shown = false;
                right = other = 0;
                told("moved; last", last);
            }
            HDC sdc = GetDC(nullptr);
            const COLORREF c = GetPixel(sdc, (cr.left + cr.right) / 2, (cr.top + cr.bottom) / 2) & 0xFFFFFF;
            ReleaseDC(nullptr, sdc);
            if (c != last) told("colour", c);
            last = c;
            shown |= c == RGB(200, 100, 50);
            if (shown) (c == RGB(200, 100, 50) ? right : other)++;
        }
    }
    // (Wine may paint a new window's blank image over the first frame: shown again a moment later, see
    // RunNewWindows.)
    const bool stays = right >= 26 && right + other == 30 && last == RGB(200, 100, 50);
    CHECK(SUCCEEDED(fr) && stays,
          "desktopbpp=8: index 7 filled into the window through the primary (0x%08lx) shows its palette's colour (%d of 30 reads, "
          "%d other; at least 26, the last one too)", fr, right, other);
    if (!stays)
        for (const std::string& s : seen) fprintf(g_out, "     %s\n", s.c_str());
    if (clip) clip->Release();
    if (pal) pal->Release();
    if (plain) plain->Release();
    if (prim) prim->Release();
    dd->Release();
    DestroyWindow(hwnd);
    return 0;
}

// A program that draws once into each window it makes (a menu, a still picture): there within a
// moment. Under Wine the window's own blank image could come over it, until the presenter's next
// refresh a quarter of a second later.
int RunNewWindows() {
    IDirectDraw7* dd = nullptr;
    if (FAILED(DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr))) return 1;
    IDirectDrawSurface7* prim = nullptr;
    IDirectDrawClipper* clip = nullptr;
    int late = 0, wrong = 0;
    DWORD latest = 0;
    HWND before = nullptr;
    char seen[1024] = "";
    for (int i = 0; i < 13; i++) {
        HWND hwnd = MakeWindow(WS_POPUP, 200, 150);
        dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
        if (before) DestroyWindow(before);
        before = hwnd;
        if (!prim) {
            DDSURFACEDESC2 d = {};
            d.dwSize = sizeof(d);
            d.dwFlags = DDSD_CAPS;
            d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
            dd->CreateSurface(&d, &prim, nullptr);
            dd->CreateClipper(0, &clip, nullptr);
            if (!prim || !clip) break;
            prim->SetClipper(clip);
        }
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        clip->SetHWnd(0, hwnd);
        Pump();
        RECT r;
        GetClientRect(hwnd, &r);
        MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&r), 2);
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dwFillColor = i & 1 ? 0xFF8000 : 0x0080FF;
        const COLORREF want = i & 1 ? RGB(255, 128, 0) : RGB(0, 128, 255);
        const DWORD start = GetTickCount();
        prim->Blt(&r, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        // (The first: up to 5 s for the presenter's device to be made.)
        DWORD since = 0;  // when it was last seen to come right
        bool right = false;
        while (GetTickCount() - start < (i ? 400u : 5000u) && (i || !right)) {
            Pump();
            POINT p = {100, 75};  // (where the window is by now: a window manager may move a new one)
            ClientToScreen(hwnd, &p);
            HDC dc = GetDC(nullptr);
            const bool now = (GetPixel(dc, p.x, p.y) & 0xFFFFFF) == want;
            ReleaseDC(nullptr, dc);
            if (now && !right) since = GetTickCount() - start;
            right = now;
            Sleep(5);
        }
        if (!right) {
            wrong++;
            POINT p = {100, 75};
            ClientToScreen(hwnd, &p);
            HDC dc = GetDC(nullptr);
            snprintf(seen + strlen(seen), sizeof(seen) - strlen(seen), "; window %d (drawn at %ld,%ld, now at %ld,%ld): %06lx for %06lx%s", i, r.left,
                     r.top, p.x - 100, p.y - 75, GetPixel(dc, p.x, p.y) & 0xFFFFFF, want, WindowFromPoint(p) == hwnd ? "" : ", another window's there");
            ReleaseDC(nullptr, dc);
        } else if (i) latest = std::max(latest, since), late += since > 180;
    }
    CHECK(prim && clip && !late && !wrong,
          "drawn once into each of 12 new windows: there to stay %lu ms after at most (180), %d later, %d not at all%s", latest, late, wrong, seen);
    if (clip) clip->Release();
    if (prim) prim->Release();
    dd->Release();
    if (before) DestroyWindow(before);
    return 0;
}

// Which windows a windowed primary's blits show in, as measured on XP (fmtprobe section 39, the
// Voodoo3 and VirtualBox's driver alike): any the program has there, with a clipper on it or
// none, a child alone, one moved with its picture.
int RunWindowsDrawn() {
    WNDCLASSA wc = {};
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "ddtest grey";
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH));
    RegisterClassA(&wc);
    const auto window = [&](int x, int y, HWND parent, DWORD style) {
        const HWND h = CreateWindowExA(parent ? 0 : WS_EX_TOPMOST, wc.lpszClassName, "", (parent ? WS_CHILD : WS_POPUP) | WS_VISIBLE | style, x, y,
                                       parent ? 120 : 200, parent ? 80 : 150, parent, nullptr, wc.hInstance, nullptr);
        UpdateWindow(h);
        return h;
    };
    struct Look {
        HWND h;
        int x, y;
        COLORREF want;
    };
    const COLORREF grey = RGB(128, 128, 128), red = RGB(255, 0, 0), green = RGB(0, 255, 0), blue = RGB(0, 0, 255);
    // (Up to 5 s to come right, the device's making included; right for 0.4 s then, past a refresh.)
    const auto seen = [&](std::initializer_list<Look> looks, char* what, size_t size, DWORD most = 5000) {
        const DWORD start = GetTickCount();
        DWORD since = 0;
        for (bool right = false;;) {
            Pump();
            what[0] = 0;
            bool now = true;
            for (const Look& l : looks) {
                POINT p = {l.x, l.y};
                ClientToScreen(l.h, &p);
                HDC dc = GetDC(nullptr);
                const COLORREF c = GetPixel(dc, p.x, p.y) & 0xFFFFFF;
                ReleaseDC(nullptr, dc);
                now &= c == l.want;
                snprintf(what + strlen(what), size - strlen(what), "%s%06lx", what[0] ? ", " : "", c);
            }
            if (now && !right) since = GetTickCount();
            right = now;
            if (right && GetTickCount() - since > 400) return true;
            if (!right && GetTickCount() - start > most) return false;
            Sleep(10);
        }
    };
    IDirectDraw7* dd = nullptr;
    IDirectDrawSurface7* prim = nullptr;
    IDirectDrawClipper* clip = nullptr;
    const auto begin = [&](HWND h) {
        if (FAILED(DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr))) return false;
        dd->SetCooperativeLevel(h, DDSCL_NORMAL);
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS;
        d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
        return SUCCEEDED(dd->CreateSurface(&d, &prim, nullptr)) && SUCCEEDED(dd->CreateClipper(0, &clip, nullptr));
    };
    const auto end = [&] {
        if (clip) clip->Release();
        if (prim) prim->Release();
        if (dd) dd->Release();
        clip = nullptr, prim = nullptr, dd = nullptr;
    };
    const auto fill = [&](HWND h, bool clipped, COLORREF c) {
        RECT r;
        GetClientRect(h, &r);
        MapWindowPoints(h, nullptr, reinterpret_cast<POINT*>(&r), 2);
        clip->SetHWnd(0, h);
        prim->SetClipper(clipped ? clip : nullptr);
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dwFillColor = DWORD(GetRValue(c)) << 16 | DWORD(GetGValue(c)) << 8 | GetBValue(c);
        return prim->Blt(&r, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    };
    char got[80];
    HWND a = window(10, 10, nullptr, 0), b = window(230, 10, nullptr, 0);
    if (!begin(a)) {
        CHECK(false, "windows drawn into: no DirectDraw, primary or clipper");
        end();
        return 1;
    }
    HRESULT hr = fill(a, true, red);
    bool ok = seen({{a, 100, 75, red}, {b, 100, 75, grey}}, got, sizeof(got));
    CHECK(ok, "drawn into the window given to SetCooperativeLevel (0x%08lx): shown there alone (%s)", hr, got);
    hr = fill(b, true, green);
    ok = seen({{a, 100, 75, red}, {b, 100, 75, green}}, got, sizeof(got));
    CHECK(ok, "another window drawn into through a clipper (0x%08lx): shown there, the first as it was (%s)", hr, got);
    hr = fill(b, false, blue);
    ok = seen({{a, 100, 75, red}, {b, 100, 75, blue}}, got, sizeof(got));
    CHECK(ok, "the same without a clipper (0x%08lx): shown there (%s)", hr, got);
    SetWindowPos(a, nullptr, 40, 180, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    ok = seen({{a, 100, 75, red}, {a, 5, 5, red}, {a, 194, 144, red}}, got, sizeof(got));
    CHECK(ok, "the first window moved, not drawn again: its picture moved with it (%s)", got);
    SetWindowPos(a, nullptr, 60, 200, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    hr = fill(a, true, green);
    ok = seen({{a, 100, 75, green}, {a, 5, 5, green}, {a, 194, 144, green}}, got, sizeof(got));
    CHECK(ok, "moved again and drawn at once (0x%08lx): the new picture alone (%s)", hr, got);
    // Moved at once after its first picture (a window manager placing a new window), over where the
    // one before had another.
    DestroyWindow(b);
    int left = 0;
    for (int i = 0; i < 8; i++) {
        b = window(230, 10, nullptr, 0);
        dd->SetCooperativeLevel(b, DDSCL_NORMAL);
        const COLORREF c = i & 1 ? red : blue;
        hr = fill(b, true, c);
        SetWindowPos(b, nullptr, 300, 200, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
        bool good = seen({{b, 100, 75, c}, {b, 5, 5, c}, {b, 194, 144, c}}, got, sizeof(got), 1500);
        if (!good) {
            // (With no window manager Wine 11 may leave the X window where it was, and later moves
            // too: its picture is looked for there.)
            good = true;
            HDC dc = GetDC(nullptr);
            for (const POINT& p : {POINT{330, 85}, POINT{235, 15}, POINT{424, 154}}) good &= (GetPixel(dc, p.x, p.y) & 0xFFFFFF) == c;
            ReleaseDC(nullptr, dc);
        }
        left += !good;
        DestroyWindow(b);
    }
    CHECK(!left, "8 new windows, each moved as soon as it is drawn into (0x%08lx): %d without their picture (the last %s)", hr, left, got);
    end();
    // The first window over a second and away again, the clipper still the second's: its own picture.
    SetWindowPos(a, nullptr, 10, 10, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    b = window(400, 10, nullptr, 0);
    if (begin(a)) {
        fill(a, true, red);
        hr = fill(b, true, blue);
        ok = seen({{a, 100, 75, red}, {b, 20, 75, blue}}, got, sizeof(got));
        SetWindowPos(a, HWND_TOPMOST, 300, 10, 0, 0, SWP_NOSIZE);
        ok &= seen({{a, 180, 75, red}, {b, 180, 75, blue}}, got, sizeof(got));
        SetWindowPos(a, nullptr, 10, 10, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
        ok &= seen({{a, 100, 75, red}, {b, 20, 75, blue}, {b, 180, 75, blue}}, got, sizeof(got));
        CHECK(ok, "one window moved over another and away, the clipper the other's (0x%08lx): each has its own picture (%s)", hr, got);
    }
    end();
    DestroyWindow(b);
    for (const DWORD style : {DWORD(0), DWORD(WS_CLIPCHILDREN)}) {
        HWND parent = window(230, 10, nullptr, style), child = window(20, 20, parent, 0);
        if (begin(parent)) {
            hr = fill(child, true, blue);
            ok = seen({{child, 60, 40, blue}, {parent, 8, 8, grey}}, got, sizeof(got));
            CHECK(ok, "a child window%s drawn into, its parent given to SetCooperativeLevel (0x%08lx): the parent beside it as it was (%s)",
                  style ? " of a WS_CLIPCHILDREN one" : "", hr, got);
            hr = fill(parent, true, green);
            ok = seen({{child, 60, 40, style ? blue : green}, {parent, 8, 8, green}}, got, sizeof(got));
            CHECK(ok, "  then the parent (0x%08lx): %s (%s)", hr, style ? "the child as it was" : "over the child too", got);
        }
        end();
        DestroyWindow(parent);
    }
    if (begin(nullptr)) {
        HWND c = window(230, 10, nullptr, 0);
        hr = fill(c, false, blue);
        ok = seen({{c, 100, 75, blue}}, got, sizeof(got));
        CHECK(ok, "no window given, no clipper (0x%08lx): shown in the window that is there (%s)", hr, got);
        DestroyWindow(c);
    }
    end();
    DestroyWindow(a);
    return 0;
}

// YUV surfaces as measured on XP (fmtprobe section 33, the Voodoo3): where each video format is
// made, as an offscreen surface, an overlay and a texture, and its colour fills (dwFillColor's
// low 16 bits repeated where the driver fills it).
int RunYuvSurfaces() {
    IDirectDraw7* dd = nullptr;
    DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    if (!dd) return 1;
    dd->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    const HRESULT ok = DD_OK, bad = DDERR_INVALIDPIXELFORMAT, tex = DDERR_UNSUPPORTEDFORMAT;
    struct Case {
        const char* name;
        DWORD fourcc;
        // Offscreen video, offscreen system, overlay video, texture video, texture system, texture
        // with no memory named.
        HRESULT made[6];
        bool filled;      // video memory filled (otherwise DDERR_UNSUPPORTED)
    };
    static const Case kCases[] = {{"YUY2", MAKEFOURCC('Y', 'U', 'Y', '2'), {ok, bad, ok, tex, ok, ok}, true},
                                  {"UYVY", MAKEFOURCC('U', 'Y', 'V', 'Y'), {ok, bad, ok, tex, ok, ok}, true},
                                  {"YV12", MAKEFOURCC('Y', 'V', '1', '2'), {ok, bad, ok, tex, bad, bad}, false},
                                  {"I420", MAKEFOURCC('I', '4', '2', '0'), {bad, bad, bad, tex, bad, bad}, false},
                                  {"IYUV", MAKEFOURCC('I', 'Y', 'U', 'V'), {bad, bad, bad, tex, bad, bad}, false}};
    // (The last not measured: ddraw.dll goes on to the emulation layer where the driver has none.)
    static const DWORD kKinds[6] = {DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY,
                                    DDSCAPS_OVERLAY | DDSCAPS_VIDEOMEMORY, DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY,
                                    DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY, DDSCAPS_TEXTURE};
    static const char* const kKindNames[6] = {"offscreen, video memory", "offscreen, system memory", "overlay, video memory",
                                              "texture, video memory", "texture, system memory", "texture, no memory named"};
    for (const Case& c : kCases)
        for (int k = 0; k < 6; k++) {
            DDSURFACEDESC2 d = {};
            d.dwSize = sizeof(d);
            d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
            d.ddsCaps.dwCaps = kKinds[k];
            d.dwWidth = 8;
            d.dwHeight = 4;
            d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
            d.ddpfPixelFormat.dwFlags = DDPF_FOURCC;
            d.ddpfPixelFormat.dwFourCC = c.fourcc;
            IDirectDrawSurface7* sf = nullptr;
            const HRESULT hr = dd->CreateSurface(&d, &sf, nullptr);
            HRESULT fill = E_FAIL;
            bool repeated = true;
            if (sf) {
                DDBLTFX fx = {};
                fx.dwSize = sizeof(fx);
                fx.dwFillColor = 0x12345678;
                fill = sf->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
                DDSURFACEDESC2 l = {};
                l.dwSize = sizeof(l);
                if (SUCCEEDED(fill) && SUCCEEDED(sf->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                    for (int i = 0; i < 16; i++) repeated &= static_cast<const BYTE*>(l.lpSurface)[i] == (i & 1 ? 0x56 : 0x78);
                    sf->Unlock(nullptr);
                }
                sf->Release();
            }
            const bool video = k != 1 && k < 4;
            const HRESULT wantFill = c.filled && video ? DD_OK : DDERR_UNSUPPORTED;
            CHECK(hr == c.made[k] && (FAILED(hr) || (fill == wantFill && repeated)),
                  "%s, %s: 0x%08lx; a colour fill 0x%08lx (the low 16 bits repeated %d)", c.name, kKindNames[k], hr, fill, repeated);
        }
    dd->Release();
    return 0;
}

// DDSCAPS_OWNDC, as measured on XP (fmtprobe section 31): system memory only; the DC GetDC
// gives stays the surface's (the same one asked again, and after ReleaseDC), it can be locked
// and filled with the DC out, ReleaseDC only checks the DC (any interface), and the
// uniqueness value stays 0. What GDI draws on the DC is in the memory at the next lock.
int RunOwnDc() {
    IDirectDraw7* dd = nullptr;
    DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    if (!dd) return 1;
    dd->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    auto make = [&](DWORD caps, HRESULT* hr) {
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        d.ddsCaps.dwCaps = caps;
        d.dwWidth = d.dwHeight = 64;
        SetFormat(&d.ddpfPixelFormat, 16);
        IDirectDrawSurface7* s = nullptr;
        *hr = dd->CreateSurface(&d, &s, nullptr);
        return s;
    };
    HRESULT hv, hn, ht, hr;
    IDirectDrawSurface7* v = make(DDSCAPS_OFFSCREENPLAIN | DDSCAPS_OWNDC | DDSCAPS_VIDEOMEMORY, &hv);
    IDirectDrawSurface7* n = make(DDSCAPS_OFFSCREENPLAIN | DDSCAPS_OWNDC, &hn);
    IDirectDrawSurface7* t = make(DDSCAPS_TEXTURE | DDSCAPS_OWNDC | DDSCAPS_SYSTEMMEMORY, &ht);
    CHECK(hv == DDERR_UNSUPPORTED && hn == DDERR_UNSUPPORTED && ht == DD_OK,
          "OWNDC: video memory 0x%08lx, no memory named 0x%08lx, a system-memory texture 0x%08lx", hv, hn, ht);
    if (v) v->Release();
    if (n) n->Release();
    if (t) t->Release();
    IDirectDrawSurface7* s = make(DDSCAPS_OFFSCREENPLAIN | DDSCAPS_OWNDC | DDSCAPS_SYSTEMMEMORY, &hr);
    if (!s) return 1;
    DWORD u0 = 99, u1 = 99, u2 = 99;
    s->GetUniquenessValue(&u0);
    HDC dc1 = nullptr, dc2 = nullptr;
    const HRESULT g1 = s->GetDC(&dc1), g2 = s->GetDC(&dc2);
    DDSURFACEDESC2 l = {};
    l.dwSize = sizeof(l);
    const HRESULT lk = s->Lock(nullptr, &l, DDLOCK_WAIT, nullptr);
    const HRESULT ul = SUCCEEDED(lk) ? s->Unlock(nullptr) : E_FAIL;
    DDBLTFX fx = {};
    fx.dwSize = sizeof(fx);
    fx.dwFillColor = 0x1234;
    const HRESULT fill = s->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    s->GetUniquenessValue(&u1);
    CHECK(SUCCEEDED(hr) && g1 == DD_OK && g2 == DD_OK && dc1 && dc2 == dc1 && lk == DD_OK && ul == DD_OK && fill == DD_OK &&
              !u0 && !u1,
          "OWNDC: GetDC 0x%08lx, again 0x%08lx (the same DC: %d), locked 0x%08lx and filled 0x%08lx with it out, uniqueness "
          "%lu and %lu",
          g1, g2, dc1 && dc2 == dc1, lk, fill, u0, u1);
    // The DC and the memory see each other's pixels with the DC still out (no GdiFlush), as on
    // XP (fmtprobe section 31): the fill above on the DC, GDI's drawing at the next lock, a
    // lock's write on the DC.
    const COLORREF fillOnDc = GetPixel(dc1, 0, 0);
    SetPixelV(dc1, 3, 2, RGB(255, 0, 0));
    WORD px = 0;
    l = {};
    l.dwSize = sizeof(l);
    if (SUCCEEDED(s->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
        px = reinterpret_cast<const WORD*>(static_cast<const BYTE*>(l.lpSurface) + 2 * l.lPitch)[3];
        s->Unlock(nullptr);
    }
    l = {};
    l.dwSize = sizeof(l);
    if (SUCCEEDED(s->Lock(nullptr, &l, DDLOCK_WAIT, nullptr))) {
        static_cast<WORD*>(l.lpSurface)[5] = 0x001F;
        s->Unlock(nullptr);
    }
    const COLORREF blueOnDc = GetPixel(dc1, 5, 0);
    CHECK(fillOnDc == 0xA54510 && px == 0xF800 && blueOnDc == 0xFF0000,
          "OWNDC, the DC out: the fill on it (0x%06lx), what GDI drew on it at the next lock (0x%04x), a lock's write on it "
          "(0x%06lx)",
          DWORD(fillOnDc), px, DWORD(blueOnDc));
    {
        // 8 bits with a palette (GDI draws on a copy there), with OWNDC and without, as on XP: the
        // same both ways with the DC out; a palette change while it's out not on it, nor, with
        // OWNDC, on the DC kept (the colours of its first GetDC); without, on the next DC.
        PALETTEENTRY e[256] = {};
        for (int i = 0; i < 256; i++) e[i] = {BYTE(i), BYTE(255 - i), BYTE(i * 7), 0};
        const COLORREF e9 = RGB(e[9].peRed, e[9].peGreen, e[9].peBlue);
        for (const bool own : {true, false}) {
            DDSURFACEDESC2 d = {};
            d.dwSize = sizeof(d);
            d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
            d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY | (own ? DWORD(DDSCAPS_OWNDC) : 0);
            d.dwWidth = d.dwHeight = 16;
            SetFormat(&d.ddpfPixelFormat, 8);
            IDirectDrawSurface7* p8 = nullptr;
            dd->CreateSurface(&d, &p8, nullptr);
            IDirectDrawPalette* pal = nullptr;
            dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256, e, &pal, nullptr);
            if (!p8 || !pal || FAILED(p8->SetPalette(pal))) return 1;
            auto at = [&](int x, int y) {  // an index through a lock, -1 where it fails
                DDSURFACEDESC2 pl = {};
                pl.dwSize = sizeof(pl);
                if (FAILED(p8->Lock(nullptr, &pl, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) return -1;
                const int v = static_cast<const BYTE*>(pl.lpSurface)[y * pl.lPitch + x];
                p8->Unlock(nullptr);
                return v;
            };
            auto put = [&](int x, BYTE v) {  // an index written through a lock, on row 0
                DDSURFACEDESC2 pl = {};
                pl.dwSize = sizeof(pl);
                const HRESULT h = p8->Lock(nullptr, &pl, DDLOCK_WAIT, nullptr);
                if (SUCCEEDED(h)) {
                    static_cast<BYTE*>(pl.lpSurface)[x] = v;
                    p8->Unlock(nullptr);
                }
                return h;
            };
            put(2, 9);
            HDC pdc = nullptr;
            const HRESULT g = p8->GetDC(&pdc);
            if (FAILED(g)) return 1;
            const COLORREF first = GetPixel(pdc, 2, 0);
            SetPixelV(pdc, 1, 1, RGB(e[5].peRed, e[5].peGreen, e[5].peBlue));
            const HRESULT lk = put(3, 9);
            const int gdiOut = SUCCEEDED(lk) ? at(1, 1) : -1;
            const COLORREF written = SUCCEEDED(lk) ? GetPixel(pdc, 3, 0) : CLR_INVALID;
            PALETTEENTRY n = {1, 2, 3, 0};
            pal->SetEntries(0, 9, 1, &n);
            const COLORREF changed = GetPixel(pdc, 2, 0);
            const HRESULT rl = p8->ReleaseDC(pdc);
            const int gdi = at(1, 1);
            HDC again = nullptr;
            p8->GetDC(&again);
            const COLORREF next = again ? GetPixel(again, 2, 0) : CLR_INVALID;
            if (again) p8->ReleaseDC(again);
            CHECK(first == e9 && (own ? lk == DD_OK && gdiOut == 5 && written == e9 : lk == DDERR_SURFACEBUSY) && changed == e9 &&
                      rl == DD_OK && gdi == 5 && next == (own ? e9 : RGB(1, 2, 3)),
                  "8 bits%s: on the DC 0x%06lx; with it out a lock 0x%08lx (GDI's pixel %d, the lock's on the DC 0x%06lx); "
                  "entry 9 changed with it out, on it 0x%06lx; released 0x%08lx (GDI's pixel %d); on the next DC 0x%06lx",
                  own ? " with OWNDC" : "", DWORD(first), lk, gdiOut, DWORD(written), DWORD(changed), rl, gdi, DWORD(next));
            pal->Release();
            p8->Release();
        }
    }
    HDC other = CreateCompatibleDC(nullptr);
    const HRESULT ro = s->ReleaseDC(other);
    DeleteDC(other);
    const HRESULT r1 = s->ReleaseDC(dc1), r2 = s->ReleaseDC(dc1);
    s->GetUniquenessValue(&u2);
    HDC dc3 = nullptr;
    const HRESULT g3 = s->GetDC(&dc3);
    const HRESULT r3 = s->ReleaseDC(dc3);
    HRESULT v1g = E_FAIL, v1r = E_FAIL;
    IDirectDrawSurface* s1 = nullptr;
    s->QueryInterface(IID_IDirectDrawSurface, reinterpret_cast<void**>(&s1));
    if (s1) {
        HDC dc4 = nullptr;
        v1g = s1->GetDC(&dc4);
        v1r = s1->ReleaseDC(nullptr);
        s1->Release();
    }
    CHECK(ro == DDERR_INVALIDPARAMS && r1 == DD_OK && r2 == DD_OK && !u2 && g3 == DD_OK && dc3 == dc1 && r3 == DD_OK &&
              v1g == DD_OK && v1r == DDERR_INVALIDPARAMS,
          "OWNDC: ReleaseDC of another DC 0x%08lx, of its own 0x%08lx and again 0x%08lx (uniqueness %lu); GetDC after 0x%08lx "
          "(the same DC: %d); through IDirectDrawSurface GetDC 0x%08lx, ReleaseDC(NULL) 0x%08lx",
          ro, r1, r2, u2, g3, dc3 == dc1, v1g, v1r);
    s->Release();
    dd->Release();
    return 0;
}

// Colour-key ranges (DDCKEY_COLORSPACE), as measured on XP (fmtprobe section 26): in video
// memory set, made with (kept as the low value alone) and blitted with, compared colour by
// colour; in system memory, the emulation layer's, none. An override (DDBLTFX's key) is its
// low value alone in either memory: dd2d9's own, deliberately (on XP the Voodoo3's driver
// compared an override's range in video memory, and the emulation layer refused a destination
// override's; see OverrideKey in blit.cpp).
int RunKeyRanges() {
    IDirectDraw7* dd = nullptr;
    DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    if (!dd) return 1;
    dd->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    DDCAPS drv = {}, hel = {};
    drv.dwSize = hel.dwSize = sizeof(DDCAPS);
    dd->GetCaps(&drv, &hel);
    const DWORD clr = DDCKEYCAPS_SRCBLTCLRSPACE | DDCKEYCAPS_DESTBLTCLRSPACE;
    CHECK((drv.dwCKeyCaps & clr) == clr && hel.dwCKeyCaps == DDCKEYCAPS_SRCBLT,
          "key ranges: the driver's key caps 0x%lx (colour-space blit keys), the emulation's 0x%lx", drv.dwCKeyCaps, hel.dwCKeyCaps);
    struct Case {
        const char* name;
        DWORD bits, r, g, b, low, high, marker, solid;
        DWORD px[8];
        DWORD keyed[8], destKeyed[8], lowOnly[8];
    };
    static const Case kCases[] = {
        {"5-6-5", 16, 0xF800, 0x07E0, 0x001F, 0x0841, 0x2104, 0xF81F, 0x07E0,
         {0x0840, 0x0841, 0x1000, 0x1082, 0x2104, 0x2105, 0x1FFF, 0x0001},
         {0x0840, 0xF81F, 0x1000, 0xF81F, 0xF81F, 0x2105, 0x1FFF, 0x0001},
         {0x0840, 0x07E0, 0x1000, 0x07E0, 0x07E0, 0x2105, 0x1FFF, 0x0001},
         {0x0840, 0xF81F, 0x1000, 0x1082, 0x2104, 0x2105, 0x1FFF, 0x0001}},
        {"8-8-8 in 32 bits", 32, 0xFF0000, 0xFF00, 0xFF, 0x102030, 0x405060, 0xFF00FF, 0xFF00,
         {0x10202F, 0x102030, 0x300000, 0x203040, 0x405060, 0x405061, 0x3FFFFF, 0x000001},
         {0x10202F, 0xFF00FF, 0x300000, 0xFF00FF, 0xFF00FF, 0x405061, 0x3FFFFF, 0x000001},
         {0x10202F, 0x00FF00, 0x300000, 0x00FF00, 0x00FF00, 0x405061, 0x3FFFFF, 0x000001},
         {0x10202F, 0xFF00FF, 0x300000, 0x203040, 0x405060, 0x405061, 0x3FFFFF, 0x000001}}};
    for (const Case& c : kCases) {
        for (DWORD memory : {DWORD(DDSCAPS_VIDEOMEMORY), DWORD(DDSCAPS_SYSTEMMEMORY)}) {
            const bool video = memory == DDSCAPS_VIDEOMEMORY;
            auto make = [&](DWORD flags, const DDCOLORKEY* key, HRESULT* hr) {
                DDSURFACEDESC2 d = {};
                d.dwSize = sizeof(d);
                d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | flags;
                d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | memory;
                d.dwWidth = 8;
                d.dwHeight = 1;
                d.ddpfPixelFormat.dwSize = sizeof(d.ddpfPixelFormat);
                d.ddpfPixelFormat.dwFlags = DDPF_RGB;
                d.ddpfPixelFormat.dwRGBBitCount = c.bits;
                d.ddpfPixelFormat.dwRBitMask = c.r;
                d.ddpfPixelFormat.dwGBitMask = c.g;
                d.ddpfPixelFormat.dwBBitMask = c.b;
                if (key) d.ddckCKSrcBlt = *key;
                IDirectDrawSurface7* out = nullptr;
                *hr = dd->CreateSurface(&d, &out, nullptr);
                return out;
            };
            auto put = [&](IDirectDrawSurface7* s, const DWORD* v) {
                DDSURFACEDESC2 l = {};
                l.dwSize = sizeof(l);
                if (FAILED(s->Lock(nullptr, &l, DDLOCK_WAIT, nullptr))) return;
                for (int x = 0; x < 8; x++)
                    if (c.bits == 16) static_cast<WORD*>(l.lpSurface)[x] = WORD(v[x]);
                    else static_cast<DWORD*>(l.lpSurface)[x] = v[x];
                s->Unlock(nullptr);
            };
            auto fill = [&](IDirectDrawSurface7* s, DWORD v) {
                const DWORD row[8] = {v, v, v, v, v, v, v, v};
                put(s, row);
            };
            auto is = [&](IDirectDrawSurface7* s, const DWORD* want) {
                DDSURFACEDESC2 l = {};
                l.dwSize = sizeof(l);
                if (FAILED(s->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) return false;
                bool same = true;
                for (int x = 0; x < 8; x++)
                    same &= (c.bits == 16 ? static_cast<const WORD*>(l.lpSurface)[x] : static_cast<const DWORD*>(l.lpSurface)[x]) ==
                            want[x];
                s->Unlock(nullptr);
                return same;
            };
            HRESULT hs, hd;
            IDirectDrawSurface7* src = make(0, nullptr, &hs);
            IDirectDrawSurface7* dst = make(0, nullptr, &hd);
            if (!src || !dst) return 1;
            const DWORD markers[8] = {c.marker, c.marker, c.marker, c.marker, c.marker, c.marker, c.marker, c.marker};
            DDCOLORKEY range = {c.low, c.high}, got = {};
            const HRESULT sk = src->SetColorKey(DDCKEY_SRCBLT | DDCKEY_COLORSPACE, &range);
            const HRESULT gk = src->GetColorKey(DDCKEY_SRCBLT, &got);
            put(src, c.px);
            fill(dst, c.marker);
            const HRESULT b1 = dst->Blt(nullptr, src, nullptr, DDBLT_KEYSRC | DDBLT_WAIT, nullptr);
            const bool r1 = is(dst, video ? c.keyed : markers);
            fill(dst, c.marker);
            DDBLTFX fx = {};
            fx.dwSize = sizeof(fx);
            fx.ddckSrcColorkey = range;
            const HRESULT b2 = dst->Blt(nullptr, src, nullptr, DDBLT_KEYSRCOVERRIDE | DDBLT_WAIT, &fx);
            const bool r2 = is(dst, c.lowOnly);
            fill(dst, c.marker);
            RECT all = {0, 0, 8, 1};
            const HRESULT b3 = dst->BltFast(0, 0, src, &all, DDBLTFAST_SRCCOLORKEY | DDBLTFAST_WAIT);
            const bool r3 = is(dst, video ? c.keyed : markers);
            CHECK((video ? sk == DD_OK && gk == DD_OK && got.dwColorSpaceLowValue == c.low && got.dwColorSpaceHighValue == c.high
                         : sk == DDERR_NOCOLORKEYHW && gk == DDERR_NOCOLORKEY) &&
                      b1 == (video ? DD_OK : DDERR_INVALIDPARAMS) && r1 && b2 == DD_OK && r2 &&
                      b3 == (video ? DD_OK : DDERR_INVALIDPARAMS) && r3,
                  "key ranges, %s in %s: SetColorKey(SRCBLT | COLORSPACE) 0x%08lx (GetColorKey 0x%08lx: %lx-%lx); Blt KEYSRC "
                  "0x%08lx (%s), KEYSRCOVERRIDE 0x%08lx (%s), BltFast SRCCOLORKEY 0x%08lx (%s)",
                  c.name, video ? "video memory" : "system memory", sk, gk, got.dwColorSpaceLowValue, got.dwColorSpaceHighValue,
                  b1, r1 ? "right" : "wrong", b2, r2 ? "right" : "wrong", b3, r3 ? "right" : "wrong");
            fill(src, c.solid);
            got = {};
            const HRESULT dk = dst->SetColorKey(DDCKEY_DESTBLT | DDCKEY_COLORSPACE, &range);
            const HRESULT gdk = dst->GetColorKey(DDCKEY_DESTBLT, &got);
            put(dst, c.px);
            const HRESULT b4 = dst->Blt(nullptr, src, nullptr, DDBLT_KEYDEST | DDBLT_WAIT, nullptr);
            const bool r4 = is(dst, video ? c.destKeyed : c.px);
            put(dst, c.px);
            fx.ddckDestColorkey = range;
            const HRESULT b5 = dst->Blt(nullptr, src, nullptr, DDBLT_KEYDESTOVERRIDE | DDBLT_WAIT, &fx);
            DWORD destLow[8];  // (the solid colour where the destination is the low value)
            for (int x = 0; x < 8; x++) destLow[x] = c.px[x] == c.low ? c.solid : c.px[x];
            const bool r5 = is(dst, destLow);
            src->Release();
            dst->Release();
            HRESULT hm;
            IDirectDrawSurface7* made = make(DDSD_CKSRCBLT, &range, &hm);
            DDCOLORKEY mk = {};
            const HRESULT gm = made ? made->GetColorKey(DDCKEY_SRCBLT, &mk) : E_FAIL;
            if (made) made->Release();
            CHECK((video ? dk == DD_OK && gdk == DD_OK : dk == DDERR_NOCOLORKEYHW && gdk == DDERR_NOCOLORKEY) &&
                      b4 == (video ? DD_OK : DDERR_INVALIDPARAMS) && r4 && b5 == DD_OK && r5 &&
                      (video ? hm == DD_OK && gm == DD_OK && mk.dwColorSpaceLowValue == c.low && mk.dwColorSpaceHighValue == c.low
                             : hm == DDERR_NOCOLORKEYHW),
                  "key ranges, %s in %s: SetColorKey(DESTBLT | COLORSPACE) 0x%08lx (GetColorKey 0x%08lx); Blt KEYDEST 0x%08lx "
                  "(%s), KEYDESTOVERRIDE 0x%08lx (%s); CreateSurface with a CKSRCBLT range 0x%08lx (its key %lx-%lx)",
                  c.name, video ? "video memory" : "system memory", dk, gdk, b4, r4 ? "right" : "wrong", b5,
                  r5 ? "right" : "wrong", hm, mk.dwColorSpaceLowValue, mk.dwColorSpaceHighValue);
        }
    }
    dd->Release();
    return 0;
}

int RunLifetime() {
    IDirectDraw7* dd = nullptr;
    HRESULT hr = DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    if (!dd) return 1;
    HWND hwnd = MakeWindow(WS_POPUP, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    hr = dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    CHECK(SUCCEEDED(hr), "lifetime: exclusive mode -> 0x%08lx", hr);

    // Flip chain: release the front buffer while holding the back buffer (Jazz Jackrabbit 2).
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX;
    d.dwBackBufferCount = 2;
    IDirectDrawSurface7* front = nullptr;
    hr = dd->CreateSurface(&d, &front, nullptr);
    CHECK(SUCCEEDED(hr) && front, "lifetime: flip chain -> 0x%08lx", hr);
    if (!front) return 1;
    DDSCAPS2 caps = {DDSCAPS_BACKBUFFER, 0, 0, {0}};
    IDirectDrawSurface7* back = nullptr;
    front->GetAttachedSurface(&caps, &back);
    const ULONG backRef = back ? back->AddRef() - 1 : 0;
    if (back) back->Release();
    CHECK(backRef == 2, "lifetime: back buffer counts its own references (%lu: the root's and ours)", backRef);
    ULONG r = front->Release();
    CHECK(r == 0, "lifetime: front buffer released (refcount %lu)", r);
    IDirectDrawSurface7* front2 = nullptr;
    hr = dd->CreateSurface(&d, &front2, nullptr);
    CHECK(SUCCEEDED(hr), "lifetime: new primary while the old back buffer is still referenced -> 0x%08lx", hr);
    DDSURFACEDESC2 l = {};
    l.dwSize = sizeof(l);
    hr = back ? back->Lock(nullptr, &l, DDLOCK_WAIT, nullptr) : E_FAIL;
    CHECK(SUCCEEDED(hr), "lifetime: old back buffer still usable -> 0x%08lx", hr);
    if (SUCCEEDED(hr)) back->Unlock(nullptr);
    r = back ? back->Release() : 1;
    CHECK(r == 0, "lifetime: old back buffer released (refcount %lu)", r);
    if (front2) front2->Release();

    // Mipmaps: hold only the smallest level, release the others and the root.
    DDSURFACEDESC2 m = {};
    m.dwSize = sizeof(m);
    m.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_MIPMAPCOUNT | DDSD_PIXELFORMAT;
    m.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_MIPMAP | DDSCAPS_COMPLEX | DDSCAPS_SYSTEMMEMORY;
    m.dwWidth = m.dwHeight = 16;
    m.dwMipMapCount = 3;
    SetFormat(&m.ddpfPixelFormat, 32);
    IDirectDrawSurface7* tex = nullptr;
    hr = dd->CreateSurface(&m, &tex, nullptr);
    CHECK(SUCCEEDED(hr) && tex, "lifetime: mipmapped texture -> 0x%08lx", hr);
    if (tex) {
        DDSCAPS2 mc = {DDSCAPS_TEXTURE | DDSCAPS_MIPMAP, DDSCAPS2_MIPMAPSUBLEVEL, 0, {0}};
        IDirectDrawSurface7 *l1 = nullptr, *l2 = nullptr;
        tex->GetAttachedSurface(&mc, &l1);
        if (l1) l1->GetAttachedSurface(&mc, &l2);
        CHECK(l1 && l2, "lifetime: mip levels 1 and 2 found");
        if (l1) l1->Release();
        r = tex->Release();
        CHECK(r == 0, "lifetime: texture released with level 2 still referenced (refcount %lu)", r);
        DDSURFACEDESC2 ld = {};
        ld.dwSize = sizeof(ld);
        hr = l2 ? l2->Lock(nullptr, &ld, DDLOCK_WAIT, nullptr) : E_FAIL;
        CHECK(SUCCEEDED(hr) && ld.dwWidth == 4, "lifetime: level 2 still usable (0x%08lx, %lux%lu)", hr, ld.dwWidth,
              ld.dwHeight);
        if (SUCCEEDED(hr)) l2->Unlock(nullptr);
        r = l2 ? l2->Release() : 1;
        CHECK(r == 0, "lifetime: level 2 released (refcount %lu)", r);
    }

    // Writes a few rows past either end of a surface's memory (Xuan-Yuan Sword 3 EX's loose
    // sprite clipping): no crash, and the surface still frees.
    DDSURFACEDESC2 o = {};
    o.dwSize = sizeof(o);
    o.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    o.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    o.dwWidth = 640;
    o.dwHeight = 480;
    IDirectDrawSurface7* off = nullptr;
    hr = dd->CreateSurface(&o, &off, nullptr);
    CHECK(SUCCEEDED(hr) && off, "lifetime: 640x480 offscreen -> 0x%08lx", hr);
    if (off) {
        DDSURFACEDESC2 ld = {};
        ld.dwSize = sizeof(ld);
        if (SUCCEEDED(off->Lock(nullptr, &ld, DDLOCK_WAIT, nullptr))) {
            auto* p = static_cast<uint8_t*>(ld.lpSurface);
            const size_t pitch = size_t(ld.lPitch);
            memset(p + pitch * ld.dwHeight, 0x5A, pitch * 8);  // 8 rows below
            memset(p - pitch * 4, 0x5A, pitch * 4);             // 4 rows above
            off->Unlock(nullptr);
        }
        r = off->Release();
        CHECK(r == 0, "lifetime: offscreen written past its ends released (refcount %lu)", r);
    }
    r = dd->Release();
    CHECK(r == 0, "lifetime: DirectDraw released (refcount %lu)", r);
    DestroyWindow(hwnd);

    {
        // A game DLL that releases DirectDraw as it is unloaded (from its DllMain, under the
        // loader lock): dd2d9's threads can't end until that lock is free, and waiting for
        // their end took 3 s at every such unload (and left the presenter behind). The object
        // has shown something, so its presenter and device are up.
        char path[MAX_PATH];
        const DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
        char* slash = n && n < MAX_PATH ? strrchr(path, '\\') : nullptr;
        HMODULE wc = nullptr;
        if (slash && size_t(slash - path) < MAX_PATH - 16) {
            strcpy(slash + 1, "wincaller.dll");
            wc = LoadLibraryA(path);
        }
        using HoldFn = void(WINAPI*)(IUnknown*, IUnknown*);
        const auto hold = wc ? reinterpret_cast<HoldFn>(reinterpret_cast<void*>(GetProcAddress(wc, "ReleaseAtUnload"))) : nullptr;
        IDirectDraw7* dd2 = nullptr;
        if (hold) DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd2), IID_IDirectDraw7, nullptr);
        if (dd2) {
            HWND w2 = MakeWindow(WS_OVERLAPPEDWINDOW, 320, 240);
            dd2->SetCooperativeLevel(w2, DDSCL_NORMAL);
            DDSURFACEDESC2 pd = {};
            pd.dwSize = sizeof(pd);
            pd.dwFlags = DDSD_CAPS;
            pd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
            IDirectDrawSurface7* prim = nullptr;
            hr = dd2->CreateSurface(&pd, &prim, nullptr);
            if (prim) {
                DDBLTFX fx = {};
                fx.dwSize = sizeof(fx);
                fx.dwFillColor = 0x00FF00;
                RECT fill = {0, 0, 100, 100};
                // (A second of it: the device is made by the presenter's thread, and one still
                // being made at the unload waits for a Direct3D 9 thread to start, which the
                // loader lock keeps from starting: the 3 s again, for another reason.)
                for (int i = 0; i < 50; i++) {
                    prim->Blt(&fill, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
                    Pump();
                    Sleep(20);
                }
            }
            hold(prim, dd2);
            const DWORD t0 = GetTickCount();
            FreeLibrary(wc);
            wc = nullptr;
            const DWORD took = GetTickCount() - t0;
            CHECK(prim && took < 1000, "lifetime: DirectDraw released by a DLL as it is unloaded, in %lu ms (primary 0x%08lx)", took, hr);
            DestroyWindow(w2);
        } else {
            fprintf(g_out, "SKIP DirectDraw released by a DLL as it is unloaded: wincaller.dll not next to ddtest\n");
        }
        if (wc) FreeLibrary(wc);
    }
    return 0;
}

// Whether dd2d9 minimizes a fullscreen window that loses the focus, as its dd2d9.ini has it:
// display=window is an ordinary window, and minimize=off (or auto under i3 or sway, which
// pass their programs I3SOCK or SWAYSOCK, or whose session's desktop names them) leaves it as
// it is.
static bool TilingDesktop() {
    if (GetEnvironmentVariableA("I3SOCK", nullptr, 0) > 1 || GetEnvironmentVariableA("SWAYSOCK", nullptr, 0) > 1)
        return true;
    // (Wine hands the XDG_ variables on as WINE_HOST_XDG_..., as dd2d9 reads them.)
    auto hostEnv = [](const char* name, char* v, DWORD n) {
        const DWORD r = GetEnvironmentVariableA((std::string("WINE_HOST_") + name).c_str(), v, n);
        return r ? r : GetEnvironmentVariableA(name, v, n);
    };
    for (const char* name : {"XDG_CURRENT_DESKTOP", "XDG_SESSION_DESKTOP", "DESKTOP_SESSION"}) {
        char v[256] = "";
        if (!hostEnv(name, v, sizeof(v)) || strlen(v) >= sizeof(v) - 1) continue;
        for (char* d = strtok(CharLowerA(v), ":"); d; d = strtok(nullptr, ":"))
            if (!strcmp(d, "i3") || !strncmp(d, "i3-", 3) || !strcmp(d, "sway") || !strncmp(d, "sway-", 5)) return true;
    }
    // Under Wine, as dd2d9: i3's or sway's IPC socket in the runtime directory, its process alive.
    using DosFn = WCHAR*(CDECL*)(LPCSTR);
    const auto dos = reinterpret_cast<DosFn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "wine_get_dos_file_name")));
    char runtime[MAX_PATH] = "";
    if (!dos || !hostEnv("XDG_RUNTIME_DIR", runtime, sizeof(runtime))) return false;
    bool found = false;
    for (const char* pattern : {"/i3/ipc-socket.*", "/sway-ipc.*.sock"}) {
        WCHAR* dir = dos((std::string(runtime) + pattern).c_str());
        if (!dir) continue;
        WIN32_FIND_DATAW fd;
        const HANDLE h = FindFirstFileW(dir, &fd);
        HeapFree(GetProcessHeap(), 0, dir);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            std::wstring pid = fd.cFileName;
            if (pid.size() > 5 && pid.compare(pid.size() - 5, 5, L".sock") == 0) pid.resize(pid.size() - 5);
            pid = pid.substr(pid.find_last_of(L'.') + 1);
            WCHAR* p = dos(("/proc/" + std::string(pid.begin(), pid.end())).c_str());
            if (p) {
                found = GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES;
                HeapFree(GetProcessHeap(), 0, p);
            }
        } while (!found && FindNextFileW(h, &fd));
        FindClose(h);
        if (found) break;
    }
    return found;
}

bool MinimizesOnFocusLoss() {
    char display[32] = "", minimize[32] = "";
    GetPrivateProfileStringA("dd2d9", "display", "", display, sizeof(display), ".\\dd2d9.ini");
    GetPrivateProfileStringA("dd2d9", "minimize", "auto", minimize, sizeof(minimize), ".\\dd2d9.ini");
    if (!strcmp(display, "window") || !strcmp(minimize, "off")) return false;
    return !strcmp(minimize, "on") || !TilingDesktop();
}

// Leaving exclusive mode: DirectDraw 2+ restores the desktop mode, DirectDraw 1
// keeps the game's mode (as Windows does; Jazz Jackrabbit 2 relies on it).
int RunCoopModes() {
    HWND hwnd = MakeWindow(WS_POPUP, 640, 480);
    const int deskW = GetSystemMetrics(SM_CXSCREEN), deskH = GetSystemMetrics(SM_CYSCREEN);
    for (int v : {1, 7}) {
        DWORD w = 0, h = 0;
        HRESULT hr;
        if (v == 1) {
            IDirectDraw* dd = nullptr;
            DirectDrawCreate(nullptr, &dd, nullptr);
            if (!dd) return 1;
            dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
            hr = dd->SetDisplayMode(640, 480, 16);
            dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
            DDSURFACEDESC d = {};
            d.dwSize = sizeof(d);
            dd->GetDisplayMode(&d);
            w = d.dwWidth;
            h = d.dwHeight;
            dd->Release();
        } else {
            IDirectDraw7* dd = nullptr;
            DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
            if (!dd) return 1;
            dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
            hr = dd->SetDisplayMode(640, 480, 16, 0, 0);
            dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
            DDSURFACEDESC2 d = {};
            d.dwSize = sizeof(d);
            dd->GetDisplayMode(&d);
            w = d.dwWidth;
            h = d.dwHeight;
            dd->Release();
        }
        const bool keeps = v == 1;
        CHECK(SUCCEEDED(hr) && (keeps ? (w == 640 && h == 480) : (int(w) == deskW && int(h) == deskH)),
              "DirectDraw %d: exclusive -> NORMAL %s the display mode (%lux%lu)", v, keeps ? "keeps" : "restores", w, h);
    }

    // DDSCL_CREATEDEVICEWINDOW twice: the device window the first call made stays (ddraw.dll
    // destroys it only when the window changes); it went, and came back with every other call.
    {
        HWND focus = MakeWindow(WS_POPUP, 100, 100);
        IDirectDraw7* dd = nullptr;
        DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
        if (dd) {
            const DWORD fs = DDSCL_CREATEDEVICEWINDOW | DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN;
            dd->SetCooperativeLevel(focus, DDSCL_SETFOCUSWINDOW);
            const HRESULT hr1 = dd->SetCooperativeLevel(nullptr, fs);
            const HWND first = FindWindowA("DirectDrawDeviceWnd", nullptr);
            const HRESULT hr2 = dd->SetCooperativeLevel(nullptr, fs);
            const HWND second = FindWindowA("DirectDrawDeviceWnd", nullptr);
            CHECK(SUCCEEDED(hr1) && SUCCEEDED(hr2) && first && first == second && IsWindow(first),
                  "CREATEDEVICEWINDOW twice keeps the device window (0x%08lx 0x%08lx, %p then %p)", hr1, hr2,
                  static_cast<void*>(first), static_cast<void*>(second));
            dd->SetCooperativeLevel(focus, DDSCL_NORMAL);
            dd->Release();
        }
        DestroyWindow(focus);
    }

    // Back to exclusive mode and a new primary: refused while the old one exists (lost or
    // not, as ddraw.dll), fine once it is released (Jazz Jackrabbit 2 releases it).
    {
        IDirectDraw* dd = nullptr;
        DirectDrawCreate(nullptr, &dd, nullptr);
        if (!dd) return 1;
        DDSURFACEDESC d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
        d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX;
        d.dwBackBufferCount = 2;
        IDirectDrawSurface *p1 = nullptr, *p2 = nullptr;
        dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN | DDSCL_ALLOWREBOOT);
        dd->SetDisplayMode(640, 480, 8);
        HRESULT hr = dd->CreateSurface(&d, &p1, nullptr);
        CHECK(hr == DD_OK, "JJ2 pattern: first primary (0x%08lx)", hr);
        IDirectDraw2* dd2 = nullptr;  // through IDirectDraw2, as JJ2: leaving restores the mode
        dd->QueryInterface(IID_IDirectDraw2, reinterpret_cast<void**>(&dd2));
        if (dd2) {
            dd2->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
            dd2->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN | DDSCL_ALLOWREBOOT);
            dd2->SetDisplayMode(640, 480, 8, 0, 0);
            hr = dd->CreateSurface(&d, &p2, nullptr);
            CHECK(hr == DDERR_PRIMARYSURFACEALREADYEXISTS && !p2, "no new primary while the lost one exists (0x%08lx)", hr);
            if (p1) p1->Release();
            p1 = nullptr;
            hr = dd->CreateSurface(&d, &p2, nullptr);
            CHECK(hr == DD_OK && p2, "JJ2 pattern: a new primary once the old one is released (0x%08lx)", hr);
            if (p2) {
                hr = p2->Flip(nullptr, DDFLIP_WAIT);
                CHECK(hr == DD_OK, "JJ2 pattern: the new primary flips (0x%08lx)", hr);
            }
            dd2->Release();
        }
        if (p2) p2->Release();
        if (p1) p1->Release();
        dd->Release();
    }

    // A second DirectDraw object: exclusive mode refused while the first holds it in front
    // (as ddraw.dll); once the first is released, it can have it.
    {
        IDirectDraw *a = nullptr, *b = nullptr;
        DirectDrawCreate(nullptr, &a, nullptr);
        DirectDrawCreate(nullptr, &b, nullptr);
        if (!a || !b) return 1;
        a->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
        a->SetDisplayMode(640, 480, 16);
        HRESULT hr = b->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
        CHECK(hr == DDERR_EXCLUSIVEMODEALREADYSET, "second DirectDraw object: exclusive mode refused (0x%08lx)", hr);
        a->Release();
        hr = b->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
        CHECK(hr == DD_OK, "...and granted once the first is released (0x%08lx)", hr);
        hr = b->SetDisplayMode(800, 600, 16);
        CHECK(hr == DD_OK, "...with its own display mode (0x%08lx)", hr);
        b->Release();
    }
    {
        // An owned fullscreen window (a Visual Basic form can be owned by its hidden main
        // window, which has the taskbar button): on focus loss its owner is minimized, hiding
        // it, and both come back with the focus (minimized itself, it couldn't be reached).
        HWND owner = CreateWindowExA(0, "ddtest", "owner", WS_POPUP | WS_VISIBLE, -100, -100, 0, 0, nullptr, nullptr,
                                     GetModuleHandleA(nullptr), nullptr);
        HWND form = CreateWindowExA(0, "ddtest", "form", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, owner, nullptr,
                                    GetModuleHandleA(nullptr), nullptr);
        IDirectDraw7* dd = nullptr;
        DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
        if (!dd) return 1;
        SetForegroundWindow(form);
        dd->SetCooperativeLevel(form, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
        dd->SetDisplayMode(640, 480, 16, 0, 0);
        Pump();
        SendMessageA(form, WM_ACTIVATEAPP, FALSE, 0);
        Pump();
        const bool ownerMin = IsIconic(owner) != FALSE, formMin = IsIconic(form) != FALSE,
                   formShown = IsWindowVisible(form) != FALSE;
        CHECK(!MinimizesOnFocusLoss() ? !ownerMin && !formMin && formShown : ownerMin && !formMin && !formShown,
              "owned exclusive window, focus lost: its owner minimized (%d), it hidden with it (minimized %d, shown %d)",
              ownerMin, formMin, formShown);
        // Back as from its owner's taskbar button: the owner activated, the game told.
        SetForegroundWindow(owner);
        BringBack(form);
        CHECK(!IsIconic(owner) && IsWindowVisible(form) && !IsIconic(form),
              "...and both back with the focus (owner minimized %d, form shown %d)", IsIconic(owner) != FALSE,
              IsWindowVisible(form) != FALSE);
        dd->Release();
        DestroyWindow(form);
        DestroyWindow(owner);
    }
    {
        // A 16-bit bitmap the game makes (CreateBitmapIndirect) in a 16-bit mode, selected into
        // a memory DC (CreateCompatibleDC(NULL)) and blitted into a 16-bit surface's DC: its
        // pixels arrive unchanged, as on XP's 16-bit screen. Sakura Taisen draws each letter
        // so; on Windows' 32-bit screen the bitmap couldn't be selected and nothing arrived.
        HWND w = MakeWindow(WS_POPUP | WS_VISIBLE, 640, 480);
        IDirectDraw7* dd = nullptr;
        DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
        if (!dd) return 1;
        dd->SetCooperativeLevel(w, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
        dd->SetDisplayMode(640, 480, 16, 0, 0);
        IDirectDrawSurface7* s = MakeSurface(dd, 8, 2, 16, 0xF800, 0x7E0, 0x1F);
        WORD px[16];
        for (int i = 0; i < 16; i++) px[i] = WORD(0x07FF + i * 0x0841);  // the key colour, then others
        BITMAP bm = {0, 8, 2, 16, 1, 16, px};
        HBITMAP b = CreateBitmapIndirect(&bm);
        HDC mem = CreateCompatibleDC(nullptr);
        const HGDIOBJ old = mem && b ? SelectObject(mem, b) : nullptr;
        HDC dc = nullptr;
        if (s && old && SUCCEEDED(s->GetDC(&dc))) {
            BitBlt(dc, 0, 0, 8, 2, mem, 0, 0, SRCCOPY);
            s->ReleaseDC(dc);
        }
        int same = 0;
        DDSURFACEDESC2 sd = {};
        sd.dwSize = sizeof(sd);
        if (s && SUCCEEDED(s->Lock(nullptr, &sd, DDLOCK_WAIT, nullptr))) {
            for (int y = 0; y < 2; y++)
                for (int x = 0; x < 8; x++)
                    same += reinterpret_cast<const WORD*>(static_cast<const BYTE*>(sd.lpSurface) + y * sd.lPitch)[x] == px[y * 8 + x];
            s->Unlock(nullptr);
        }
        CHECK(b && old && same == 16, "16-bit mode: a 16-bit CreateBitmapIndirect bitmap goes into a memory DC (%d) and "
              "blits into a 16-bit surface unchanged (%d of 16)", old != nullptr, same);
        if (old) SelectObject(mem, old);
        if (mem) DeleteDC(mem);
        if (b) DeleteObject(b);
        if (s) s->Release();
        dd->Release();
        DestroyWindow(w);
    }
    {
        // A tool window (no taskbar button, no place in Alt+Tab): minimized with a taskbar
        // button given to it, and its own style back with the focus. (Pal95's window, which
        // the taskbar had no button for, Windows minimized onto the desktop: Wine doesn't
        // place minimized windows so, the same repair confirmed in the game.)
        HWND tool = CreateWindowExA(WS_EX_TOOLWINDOW, "ddtest", "tool", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, nullptr,
                                    nullptr, GetModuleHandleA(nullptr), nullptr);
        IDirectDraw7* dd = nullptr;
        DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
        if (!dd) return 1;
        SetForegroundWindow(tool);
        dd->SetCooperativeLevel(tool, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
        dd->SetDisplayMode(640, 480, 16, 0, 0);
        Pump();
        SendMessageA(tool, WM_ACTIVATEAPP, FALSE, 0);
        Pump();
        const LONG bg = GetWindowLongA(tool, GWL_EXSTYLE);
        const bool min = IsIconic(tool) != FALSE;
        CHECK(!MinimizesOnFocusLoss() ? !min && (bg & WS_EX_TOOLWINDOW)
                                      : min && (bg & WS_EX_APPWINDOW) && !(bg & WS_EX_TOOLWINDOW),
              "tool window, focus lost: minimized (%d) with a taskbar button (ex style 0x%lx)", min, bg);
        BringBack(tool);
        const LONG fg = GetWindowLongA(tool, GWL_EXSTYLE);
        CHECK(!IsIconic(tool) && (fg & WS_EX_TOOLWINDOW) && !(fg & WS_EX_APPWINDOW),
              "...and back with the focus, its own style again (ex style 0x%lx)", fg);
        dd->Release();
        DestroyWindow(tool);
    }
    DestroyWindow(hwnd);
    return 0;
}

// ---------------------------------------------------------------- fuzz
