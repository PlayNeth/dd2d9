// fmtprobe: what of DirectDraw no section asked before:
//   - each capability bit alone in CreateSurface, FOURCC textures, an emulation-only object's caps;
//   - copies between the formats, raster operations, blit flags, overlapping copies;
//   - clippers (GetClipList's sizes, a window's clip list on an offscreen surface);
//   - display modes listed, EnumSurfaces' other questions, private data, lock flags, status calls;
//   - gamma ramps Windows may refuse, the messages of a game restored from its taskbar button;
//   - three things apart, each in a process of its own as they may well end it.
#include "fmtprobe_scene.h"

namespace {

// ---------------------------------------------------------------- surfaces

DWORD CapsOf(IDirectDrawSurface7* s, DWORD* caps2 = nullptr) {
    DDSCAPS2 c = {};
    s->GetCaps(&c);
    if (caps2) *caps2 = c.dwCaps2;
    return c.dwCaps;
}

void Create(IDirectDraw7* dd, DWORD caps, DWORD caps2, const DDPIXELFORMAT* f = nullptr) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | (f ? DDSD_PIXELFORMAT : 0);
    d.ddsCaps.dwCaps = caps, d.ddsCaps.dwCaps2 = caps2;
    d.dwWidth = d.dwHeight = 16;
    if (f) d.ddpfPixelFormat = *f;
    IDirectDrawSurface7* s = nullptr;
    const HRESULT hr = dd->CreateSurface(&d, &s, nullptr);
    P(" 0x%08lx", hr);
    if (!s) return;
    DWORD got2 = 0;
    const DWORD got = CapsOf(s, &got2);
    P(" (%lx", got);
    if (got2) P(" %lx", got2);
    P(")");
    s->Release();
}

void Bits32(IDirectDraw7* dd) {
    P("\nCreateSurface with one more bit in dwCaps, 16x16 (the result, the caps it has then): with OFFSCREENPLAIN, TEXTURE, and alone:\n");
    for (int i = 0; i < 32; i++) {
        const DWORD bit = 1ul << i;
        if (bit == DDSCAPS_PRIMARYSURFACE) continue;  // (the screen's)
        P("  %08lx:", bit);
        Create(dd, bit | DDSCAPS_OFFSCREENPLAIN, 0);
        P(",");
        Create(dd, bit | DDSCAPS_TEXTURE, 0);
        P(",");
        Create(dd, bit, 0);
        P("\n");
    }
    P("The same in dwCaps2: with OFFSCREENPLAIN, TEXTURE, TEXTURE in system memory:\n");
    for (int i = 0; i < 32; i++) {
        const DWORD bit = 1ul << i;
        P("  %08lx:", bit);
        Create(dd, DDSCAPS_OFFSCREENPLAIN, bit);
        P(",");
        Create(dd, DDSCAPS_TEXTURE, bit);
        P(",");
        Create(dd, DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY, bit);
        P("\n");
    }
}

void Fourccs(IDirectDraw7* dd) {
    static const DWORD kCodes[] = {MAKEFOURCC('Y', 'U', 'Y', '2'), MAKEFOURCC('U', 'Y', 'V', 'Y'), MAKEFOURCC('Y', 'V', 'Y', 'U'), MAKEFOURCC('Y', 'V', '1', '2'),
                                   MAKEFOURCC('N', 'V', '1', '2'), MAKEFOURCC('D', 'X', 'T', '1'), MAKEFOURCC('D', 'X', 'T', '2'), MAKEFOURCC('D', 'X', 'T', '3'),
                                   MAKEFOURCC('D', 'X', 'T', '4'), MAKEFOURCC('D', 'X', 'T', '5'), MAKEFOURCC('R', 'G', 'B', 'G'), MAKEFOURCC('A', 'B', 'C', 'D')};
    P("\nFOURCC surfaces of 16x16, no memory named, system, video memory, managed (textures):\n");
    DWORD n = 0;
    dd->GetFourCCCodes(&n, nullptr);
    DWORD codes[64] = {};
    if (n > 64) n = 64;
    const HRESULT hr = dd->GetFourCCCodes(&n, codes);
    P("  GetFourCCCodes 0x%08lx, %lu:", hr, n);
    for (DWORD i = 0; i < n && i < 64; i++) P(" %.4s", reinterpret_cast<const char*>(&codes[i]));
    P("\n");
    for (const DWORD code : kCodes) {
        DDPIXELFORMAT f = {};
        f.dwSize = sizeof(f);
        f.dwFlags = DDPF_FOURCC;
        f.dwFourCC = code;
        for (const DWORD kind : {DWORD(DDSCAPS_TEXTURE), DWORD(DDSCAPS_OFFSCREENPLAIN)}) {
            P("  %.4s %s:", reinterpret_cast<const char*>(&code), kind == DDSCAPS_TEXTURE ? "texture" : "offscreen");
            Create(dd, kind, 0, &f);
            Create(dd, kind | DDSCAPS_SYSTEMMEMORY, 0, &f);
            Create(dd, kind | DDSCAPS_VIDEOMEMORY, 0, &f);
            if (kind == DDSCAPS_TEXTURE) Create(dd, kind, DDSCAPS2_TEXTUREMANAGE, &f);
            P("\n");
        }
    }
}

HRESULT WINAPI CountModes(DDSURFACEDESC2* d, void* n) {
    int* const c = static_cast<int*>(n);
    c[0]++;
    if (d->dwRefreshRate) c[1]++;
    if (d->dwWidth == 320 && d->dwHeight == 200) c[2]++;
    if (d->ddsCaps.dwCaps) c[3]++;
    return DDENUMRET_OK;
}

void EmulationCaps() {
    P("\nAn emulation-only object (DDCREATE_EMULATIONONLY):\n");
    IDirectDraw7* const dd = NewDD7(reinterpret_cast<GUID*>(DDCREATE_EMULATIONONLY));
    if (!dd) {
        P("  not made\n");
        return;
    }
    dd->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    DDCAPS drv = {}, hel = {};
    drv.dwSize = hel.dwSize = sizeof(drv);
    P("  GetCaps 0x%08lx\n", dd->GetCaps(&drv, &hel));
    Hex("the driver's", &drv, sizeof(drv));
    Hex("the emulation's", &hel, sizeof(hel));
    DDSCAPS2 c = {};
    c.dwCaps = DDSCAPS_VIDEOMEMORY;
    DWORD total = 0, free = 0;
    HRESULT hr = dd->GetAvailableVidMem(&c, &total, &free);
    P("  GetAvailableVidMem 0x%08lx, %lu, %lu", hr, total, free);
    int modes[4] = {};
    hr = dd->EnumDisplayModes(0, nullptr, modes, CountModes);
    P("; EnumDisplayModes 0x%08lx, %s", hr, modes[0] ? "some" : "none");
    DWORD line = 0;
    BOOL blank = 0;
    P("; GetScanLine 0x%08lx, GetVerticalBlankStatus 0x%08lx, WaitForVerticalBlank 0x%08lx\n", dd->GetScanLine(&line), dd->GetVerticalBlankStatus(&blank),
      dd->WaitForVerticalBlank(DDWAITVB_BLOCKBEGIN, nullptr));
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7* primary = nullptr;
    hr = dd->CreateSurface(&d, &primary, nullptr);
    P("  a primary: 0x%08lx", hr);
    if (primary) {
        IDirectDrawGammaControl* g = nullptr;
        hr = primary->QueryInterface(IID_IDirectDrawGammaControl, reinterpret_cast<void**>(&g));
        DDGAMMARAMP ramp;
        P(" (caps %lx); its gamma control 0x%08lx, GetGammaRamp 0x%08lx", CapsOf(primary), hr, g ? g->GetGammaRamp(0, &ramp) : E_FAIL);
        if (g) g->Release();
        primary->Release();
    }
    P("\n");
    dd->Release();
}

// ---------------------------------------------------------------- copies

struct Kind {
    const char* name;
    DDPIXELFORMAT f;
};
DDPIXELFORMAT Rgbs(DWORD bits, DWORD r, DWORD g, DWORD b, DWORD a = 0) {
    DDPIXELFORMAT f = {};
    f.dwSize = sizeof(f);
    f.dwFlags = DDPF_RGB | (a ? DDPF_ALPHAPIXELS : 0) | (bits == 8 && !r ? DDPF_PALETTEINDEXED8 : 0);
    f.dwRGBBitCount = bits, f.dwRBitMask = r, f.dwGBitMask = g, f.dwBBitMask = b, f.dwRGBAlphaBitMask = a;
    return f;
}

IDirectDrawSurface7* Plain(IDirectDraw7* dd, const DDPIXELFORMAT& f, int w, int h, HRESULT* hr) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    d.dwWidth = DWORD(w), d.dwHeight = DWORD(h);
    d.ddpfPixelFormat = f;
    IDirectDrawSurface7* s = nullptr;
    *hr = dd->CreateSurface(&d, &s, nullptr);
    return s;
}
DWORD Word(IDirectDrawSurface7* s, int x, int y) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    if (FAILED(s->Lock(nullptr, &d, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) return 0xDEAD;
    DWORD v = 0;
    const DWORD bytes = d.ddpfPixelFormat.dwRGBBitCount / 8;
    memcpy(&v, static_cast<const BYTE*>(d.lpSurface) + y * d.lPitch + x * int(bytes), bytes);
    s->Unlock(nullptr);
    return v;
}
HRESULT FillWith(IDirectDrawSurface7* s, DWORD v) {
    DDBLTFX fx = {};
    fx.dwSize = sizeof(fx);
    fx.dwFillColor = v;
    return s->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
}

void Conversions(IDirectDraw7* dd) {
    const Kind kinds[] = {{"pal8", Rgbs(8, 0, 0, 0)},
                          {"332", Rgbs(8, 0xE0, 0x1C, 0x03)},
                          {"555", Rgbs(16, 0x7C00, 0x03E0, 0x001F)},
                          {"1555", Rgbs(16, 0x7C00, 0x03E0, 0x001F, 0x8000)},
                          {"565", Rgbs(16, 0xF800, 0x07E0, 0x001F)},
                          {"4444", Rgbs(16, 0x0F00, 0x00F0, 0x000F, 0xF000)},
                          {"888", Rgbs(24, 0xFF0000, 0xFF00, 0xFF)},
                          {"x888", Rgbs(32, 0xFF0000, 0xFF00, 0xFF)},
                          {"8888", Rgbs(32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000)},
                          {"bgr32", Rgbs(32, 0xFF, 0xFF00, 0xFF0000)}};
    P("\nBlt between formats in system memory (rows: from, columns: to; the word that arrives, or the result):\n        ");
    for (const Kind& k : kinds) P(" %10s", k.name);
    P("\n");
    IDirectDrawPalette* pal = nullptr;
    PALETTEENTRY e[256] = {};
    for (int i = 0; i < 256; i++) e[i] = {BYTE(i), BYTE(255 - i), BYTE(i / 2), 0};
    dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256, e, &pal, nullptr);
    static const DWORD kWords[] = {0x47, 0xB2, 0x5A97, 0xDA97, 0xB52E, 0xC5A3, 0x4080C1, 0x994080C1, 0x994080C1, 0x994080C1};
    for (int from = 0; from < 10; from++) {
        P("  %-6s", kinds[from].name);
        HRESULT hr = 0;
        IDirectDrawSurface7* const a = Plain(dd, kinds[from].f, 4, 4, &hr);
        if (!a) {
            P(" 0x%08lx\n", hr);
            continue;
        }
        if (from == 0) a->SetPalette(pal);
        FillWith(a, kWords[from]);
        for (const Kind& to : kinds) {
            IDirectDrawSurface7* const b = Plain(dd, to.f, 4, 4, &hr);
            if (b) {
                if (&to == kinds) b->SetPalette(pal);
                hr = b->Blt(nullptr, a, nullptr, DDBLT_WAIT, nullptr);
                if (SUCCEEDED(hr)) P(" %10lx", Word(b, 1, 1));
            }
            if (FAILED(hr)) P(" x%08lx ", hr);
            if (b) b->Release();
        }
        P("\n");
        a->Release();
    }
    if (pal) pal->Release();
}

void Rops(IDirectDraw7* dd) {
    P("\nBlt with a raster operation, 32 bits in system memory (00ff00f0 onto 00f0f0f0) and in no memory named; the result, the word:\n");
    static const struct {
        const char* name;
        DWORD rop;
    } kRops[] = {{"SRCCOPY", SRCCOPY}, {"SRCPAINT", SRCPAINT}, {"SRCAND", SRCAND}, {"SRCINVERT", SRCINVERT}, {"SRCERASE", SRCERASE},
                 {"NOTSRCCOPY", NOTSRCCOPY}, {"NOTSRCERASE", NOTSRCERASE}, {"MERGEPAINT", MERGEPAINT}, {"DSTINVERT", DSTINVERT},
                 {"BLACKNESS", BLACKNESS}, {"WHITENESS", WHITENESS}, {"PATCOPY", PATCOPY}, {"PATINVERT", PATINVERT}};
    HRESULT hr = 0;
    for (const auto& r : kRops) {
        P("  %-12s", r.name);
        for (const DWORD memory : {DWORD(DDSCAPS_SYSTEMMEMORY), 0ul}) {
            IDirectDrawSurface7* const a = Make(dd, DDSCAPS_OFFSCREENPLAIN | memory, 8, 8, &kX888, &hr);
            IDirectDrawSurface7* const b = Make(dd, DDSCAPS_OFFSCREENPLAIN | memory, 8, 8, &kX888, &hr);
            if (a && b) {
                FillWith(a, 0x00FF00F0);
                FillWith(b, 0x00F0F0F0);
                DDBLTFX fx = {};
                fx.dwSize = sizeof(fx);
                fx.dwROP = r.rop;
                hr = b->Blt(nullptr, a, nullptr, DDBLT_ROP | DDBLT_WAIT, &fx);
                P(" 0x%08lx %lx;", hr, Word(b, 2, 2));
                FillWith(b, 0x00F0F0F0);
                hr = b->Blt(nullptr, nullptr, nullptr, DDBLT_ROP | DDBLT_WAIT, &fx);
                P(" no source 0x%08lx %lx;", hr, Word(b, 2, 2));
            }
            if (a) a->Release();
            if (b) b->Release();
        }
        P("\n");
    }
    P("Blt with one more flag, a copy of 00123456 in system memory (the result, the word):\n ");
    IDirectDrawSurface7* const a = Make(dd, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 8, 8, &kX888, &hr);
    IDirectDrawSurface7* const b = Make(dd, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 8, 8, &kX888, &hr);
    if (a && b) {
        FillWith(a, 0x00123456);
        for (int i = 0; i < 32; i++) {
            FillWith(b, 0);
            DDBLTFX fx = {};
            fx.dwSize = sizeof(fx);
            hr = b->Blt(nullptr, a, nullptr, (1ul << i) | DDBLT_WAIT, &fx);
            P(" %08lx: 0x%08lx %lx;%s", 1ul << i, hr, Word(b, 2, 2), i % 4 == 3 ? "\n " : "");
        }
        P("\nBltFast with one more flag:\n ");
        for (int i = 0; i < 32; i++) {
            FillWith(b, 0);
            hr = b->BltFast(0, 0, a, nullptr, (1ul << i) | DDBLTFAST_WAIT);
            P(" %08lx: 0x%08lx %lx;%s", 1ul << i, hr, Word(b, 2, 2), i % 4 == 3 ? "\n " : "");
        }
        P("\nLock with one flag (the result, its Unlock's):\n ");
        for (int i = 0; i < 32; i++) {
            DDSURFACEDESC2 d = {};
            d.dwSize = sizeof(d);
            hr = b->Lock(nullptr, &d, 1ul << i, nullptr);
            P(" %08lx: 0x%08lx", 1ul << i, hr);
            if (SUCCEEDED(hr)) P(" 0x%08lx", b->Unlock(nullptr));
            P(";%s", i % 4 == 3 ? "\n " : "");
        }
        P("\n");
    }
    if (a) a->Release();
    if (b) b->Release();
}

void Overlaps(IDirectDraw7* dd) {
    P("\nA surface's pixels stretched onto itself (numbered from 1; the source, the destination; row, then the same down a column):\n");
    static const int kCases[][4] = {{0, 8, 4, 8}, {0, 8, 0, 4}, {0, 8, 6, 10}, {0, 8, 7, 11}, {0, 8, 8, 12}, {4, 12, 0, 4}, {4, 12, 2, 6}, {4, 12, 3, 7},
                                    {0, 4, 2, 10}, {4, 8, 0, 8}, {0, 4, 4, 12}, {0, 9, 5, 8}, {0, 3, 1, 9}, {0, 16, 2, 7}, {8, 16, 0, 9}, {0, 6, 0, 9}};
    HRESULT hr = 0;
    for (const auto& c : kCases) {
        P("  %d-%d to %d-%d:", c[0], c[1], c[2], c[3]);
        for (int down = 0; down < 2; down++) {
            IDirectDrawSurface7* const s = Make(dd, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, down ? 1 : 16, down ? 16 : 1, &kX888, &hr);
            if (!s) break;
            Put(s, Count(16), down ? 1 : 16);
            RECT from = {c[0], 0, c[1], 1}, to = {c[2], 0, c[3], 1};
            if (down) from = {0, c[0], 1, c[1]}, to = {0, c[2], 1, c[3]};
            hr = s->Blt(&to, s, &from, DDBLT_WAIT, nullptr);
            P("%s 0x%08lx%s", down ? " |" : "", hr, Row(s, down ? 1 : 16, down ? 16 : 1));
            s->Release();
        }
        P("\n");
    }
    // The same with the rows apart: only the columns overlap.
    P("  rows apart: 0-8 of row 0 to 4-8 of row 1:");
    if (IDirectDrawSurface7* const s = Make(dd, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 8, 2, &kX888, &hr)) {
        Put(s, Count(8), 8);
        RECT from = {0, 0, 8, 1}, to = {4, 1, 8, 2};
        hr = s->Blt(&to, s, &from, DDBLT_WAIT, nullptr);
        P(" 0x%08lx%s\n", hr, Row(s, 8, 2));
        s->Release();
    }
}

// ---------------------------------------------------------------- clippers

void Clippers(IDirectDraw7* dd) {
    P("\nClippers:\n");
    IDirectDrawClipper* c = nullptr;
    HRESULT hr = dd->CreateClipper(0, &c, nullptr);
    if (!c) {
        P("  none: 0x%08lx\n", hr);
        return;
    }
    BYTE buffer[512];
    auto* const list = reinterpret_cast<RGNDATA*>(buffer);
    DWORD size = 0;
    BOOL changed = 5;
    HWND got = reinterpret_cast<HWND>(1);
    hr = c->GetClipList(nullptr, nullptr, &size);
    P("  empty: GetClipList 0x%08lx (size %lu)", hr, size);
    hr = c->IsClipListChanged(&changed);
    P(", IsClipListChanged 0x%08lx (%d)", hr, changed);
    hr = c->GetHWnd(&got);
    P(", GetHWnd 0x%08lx (%s)\n", hr, got ? "a window" : "none");
    struct {
        RGNDATAHEADER h;
        RECT r[3];
    } three = {};
    three.h.dwSize = sizeof(RGNDATAHEADER), three.h.iType = RDH_RECTANGLES, three.h.nCount = 3, three.h.nRgnSize = sizeof(three.r);
    three.h.rcBound = {0, 0, 60, 30};
    three.r[0] = {0, 0, 10, 10}, three.r[1] = {20, 0, 30, 10}, three.r[2] = {40, 20, 60, 30};
    hr = c->SetClipList(reinterpret_cast<RGNDATA*>(&three), 0);
    P("  SetClipList of three rectangles 0x%08lx", hr);
    size = 7;
    hr = c->GetClipList(nullptr, nullptr, &size);
    P("; its size 0x%08lx %lu", hr, size);
    size = 40;
    hr = c->GetClipList(nullptr, list, &size);
    P("; into 40 bytes 0x%08lx (%lu)", hr, size);
    size = sizeof(buffer);
    memset(buffer, 0xCC, sizeof(buffer));
    hr = c->GetClipList(nullptr, list, &size);
    P("; into 512 0x%08lx (%lu)\n", hr, size);
    const auto print = [&] {
        P("    header %lu, type %lu, %lu rectangles, %lu bytes, bound %ld,%ld-%ld,%ld:", list->rdh.dwSize, list->rdh.iType, list->rdh.nCount, list->rdh.nRgnSize,
          list->rdh.rcBound.left, list->rdh.rcBound.top, list->rdh.rcBound.right, list->rdh.rcBound.bottom);
        const auto* r = reinterpret_cast<const RECT*>(list->Buffer);
        for (DWORD i = 0; i < list->rdh.nCount && i < 8; i++) P(" %ld,%ld-%ld,%ld", r[i].left, r[i].top, r[i].right, r[i].bottom);
        P("\n");
    };
    if (SUCCEEDED(hr)) print();
    static const RECT kWithin[] = {{5, 5, 45, 25}, {12, 0, 18, 5}, {10, 10, 5, 5}};
    for (RECT within : kWithin) {
        size = sizeof(buffer);
        hr = c->GetClipList(&within, list, &size);
        P("    within %ld,%ld-%ld,%ld: 0x%08lx (%lu)\n", within.left, within.top, within.right, within.bottom, hr, size);
        if (SUCCEEDED(hr)) print();
    }
    P("  SetClipList of none 0x%08lx, GetClipList then 0x%08lx\n", c->SetClipList(nullptr, 0), c->GetClipList(nullptr, nullptr, &size));
    // A window's clip list, on the screen and on an offscreen surface: the window's place, or its client area's own?
    WNDCLASSA wc = {};
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "fmtprobe clipper";
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RegisterClassA(&wc);
    const HWND hwnd = CreateWindowExA(WS_EX_TOPMOST, wc.lpszClassName, "fmtprobe", WS_POPUP | WS_VISIBLE, 100, 60, 80, 40, nullptr, nullptr, wc.hInstance, nullptr);
    Pump(300);
    hr = c->SetHWnd(0, hwnd);
    P("  a window at 100,60 of 80x40: SetHWnd 0x%08lx", hr);
    size = sizeof(buffer);
    hr = c->GetClipList(nullptr, list, &size);
    P(", GetClipList 0x%08lx\n", hr);
    if (SUCCEEDED(hr)) print();
    P("    SetClipList with a window set: 0x%08lx\n", c->SetClipList(reinterpret_cast<RGNDATA*>(&three), 0));
    IDirectDrawSurface7* const off = Make(dd, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 320, 200, &kX888, &hr);
    IDirectDrawSurface7* const from = Make(dd, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 320, 200, &kX888, &hr);
    if (off && from) {
        FillWith(off, 0);
        FillWith(from, 0xFFFFFF);
        const HRESULT set = off->SetClipper(c);
        for (int way = 0; way < 2; way++) {
            FillWith(off, 0);
            off->SetClipper(nullptr);
            FillWith(off, 0);
            off->SetClipper(c);
            hr = way ? FillWith(off, 0xFFFFFF) : off->Blt(nullptr, from, nullptr, DDBLT_WAIT, nullptr);
            RECT box = {1000, 1000, -1, -1};
            for (int y = 0; y < 200; y += 5)
                for (int x = 0; x < 320; x += 5)
                    if (Word(off, x, y)) box = {std::min(box.left, LONG(x)), std::min(box.top, LONG(y)), std::max(box.right, LONG(x)), std::max(box.bottom, LONG(y))};
            P("    on an offscreen surface of 320x200 (SetClipper 0x%08lx), a %s reaches (0x%08lx): %ld,%ld-%ld,%ld (every fifth pixel looked at)\n", set,
              way ? "colour fill" : "copy", hr, box.left, box.top, box.right, box.bottom);
        }
        off->SetClipper(nullptr);
    }
    if (off) off->Release();
    if (from) from->Release();
    DestroyWindow(hwnd);
    P("    the window destroyed: GetClipList 0x%08lx, SetHWnd(null) 0x%08lx\n", c->GetClipList(nullptr, nullptr, &size), c->SetHWnd(0, nullptr));
    c->Release();
}

// ---------------------------------------------------------------- lists and calls

HRESULT WINAPI CountSurfaces(IDirectDrawSurface7* s, DDSURFACEDESC2* d, void* n) {
    int* const c = static_cast<int*>(n);
    if (++c[0] <= 4) P(" %lux%lu(%lx)", d->dwWidth, d->dwHeight, d->ddsCaps.dwCaps);
    if (s) s->Release(), c[1]++;
    return DDENUMRET_OK;
}
BOOL WINAPI StopAtOnce(GUID*, char*, char*, void* n) {
    ++*static_cast<int*>(n);
    return FALSE;
}

void Lists(IDirectDraw7* dd, IDirectDraw* dd1) {
    P("\nLists and calls:\n");
    int stopped = 0;
    HRESULT hr = DirectDrawEnumerateA(StopAtOnce, &stopped);
    P("  DirectDrawEnumerateA with a callback that returns FALSE: 0x%08lx, called %d times\n", hr, stopped);
    static const struct {
        const char* name;
        DWORD flags;
    } kFlags[] = {{"0", 0}, {"REFRESHRATES", DDEDM_REFRESHRATES}, {"STANDARDVGAMODES", DDEDM_STANDARDVGAMODES}, {"4", 4}};
    for (const auto& f : kFlags) {
        int n[4] = {};
        hr = dd->EnumDisplayModes(f.flags, nullptr, n, CountModes);
        P("  EnumDisplayModes %s: 0x%08lx, %d modes, %d with a rate, %d of 320x200, %d with caps\n", f.name, hr, n[0], n[1], n[2], n[3]);
    }
    DDSURFACEDESC2 want = {};
    want.dwSize = sizeof(want);
    want.dwFlags = DDSD_WIDTH | DDSD_HEIGHT;
    want.dwWidth = 640, want.dwHeight = 480;
    int n[4] = {};
    hr = dd->EnumDisplayModes(0, &want, n, CountModes);
    P("  EnumDisplayModes of 640x480: 0x%08lx, %d modes\n", hr, n[0]);
    DWORD rate = 0, line = 0;
    BOOL blank = 5;
    hr = dd->GetMonitorFrequency(&rate);
    P("  GetMonitorFrequency 0x%08lx %s; ", hr, rate > 40 && rate < 250 ? "a rate" : rate ? "another number" : "0");
    hr = dd->GetScanLine(&line);
    P("GetScanLine 0x%08lx; ", hr);
    hr = dd->GetVerticalBlankStatus(&blank);
    P("GetVerticalBlankStatus 0x%08lx; WaitForVerticalBlank", hr);
    for (const DWORD f : {1ul, 2ul, 4ul, 5ul, 8ul}) P(" %lu: 0x%08lx", f, dd->WaitForVerticalBlank(f, nullptr));
    P("\n");
    // EnumSurfaces' other questions.
    IDirectDrawSurface7* const a = Make(dd, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 32, 16, &kX888, &hr);
    IDirectDrawSurface7* const b = Make(dd, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 64, 16, &kX888, &hr);
    DDSURFACEDESC2 like = {};
    like.dwSize = sizeof(like);
    like.dwFlags = DDSD_WIDTH;
    like.dwWidth = 32;
    DDSURFACEDESC2 made = {};
    made.dwSize = sizeof(made);
    made.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    made.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN;
    made.dwWidth = 40, made.dwHeight = 30;
    static const struct {
        const char* name;
        DWORD flags;
        int which;
    } kAsks[] = {{"DOESEXIST ALL", DDENUMSURFACES_DOESEXIST | DDENUMSURFACES_ALL, 0},       {"DOESEXIST MATCH, width 32", DDENUMSURFACES_DOESEXIST | DDENUMSURFACES_MATCH, 1},
                 {"DOESEXIST NOMATCH, width 32", DDENUMSURFACES_DOESEXIST | DDENUMSURFACES_NOMATCH, 1},
                 {"CANBECREATED MATCH, 40x30", DDENUMSURFACES_CANBECREATED | DDENUMSURFACES_MATCH, 2},
                 {"CANBECREATED ALL", DDENUMSURFACES_CANBECREATED | DDENUMSURFACES_ALL, 2},
                 {"0", 0, 0}};
    for (const auto& k : kAsks) {
        int c[2] = {};
        P("  EnumSurfaces %s:", k.name);
        hr = dd->EnumSurfaces(k.flags, k.which == 0 ? nullptr : k.which == 1 ? &like : &made, c, CountSurfaces);
        P(" 0x%08lx, %d (%d with a surface)\n", hr, c[0], c[1]);
    }
    if (a && b) {
        P("  GetBltStatus 1: 0x%08lx, 2: 0x%08lx, 3: 0x%08lx; GetFlipStatus 1: 0x%08lx, 2: 0x%08lx\n", a->GetBltStatus(1), a->GetBltStatus(2), a->GetBltStatus(3),
          a->GetFlipStatus(1), a->GetFlipStatus(2));
        // Private data: volatile data goes with a change; the uniqueness value counts them.
        static const GUID kTag = {0x12345678, 1, 2, {3, 4, 5, 6, 7, 8, 9, 10}};
        DWORD value = 77, back = 0, bytes = sizeof(back), u[3] = {};
        P("  private data: SetPrivateData 0x%08lx", a->SetPrivateData(kTag, &value, sizeof(value), 0));
        bytes = 0;
        hr = a->GetPrivateData(kTag, nullptr, &bytes);
        P(", its size asked for 0x%08lx (%lu)", hr, bytes);
        bytes = sizeof(back);
        hr = a->GetPrivateData(kTag, &back, &bytes);
        P(", read 0x%08lx (%lu)", hr, back);
        P("; DDSPD_VOLATILE 0x%08lx", a->SetPrivateData(kTag, &value, sizeof(value), DDSPD_VOLATILE));
        a->GetUniquenessValue(&u[0]);
        FillWith(a, 5);
        a->GetUniquenessValue(&u[1]);
        bytes = sizeof(back);
        hr = a->GetPrivateData(kTag, &back, &bytes);
        P(", read after a fill 0x%08lx", hr);
        hr = a->ChangeUniquenessValue();
        a->GetUniquenessValue(&u[2]);
        P("; the uniqueness value new %lu, after the fill +%lu, after ChangeUniquenessValue (0x%08lx) +%lu", u[0], u[1] - u[0], hr, u[2] - u[1]);
        P("; DDSPD_IUNKNOWNPOINTER of 4 bytes 0x%08lx", a->SetPrivateData(kTag, b, sizeof(IUnknown*), DDSPD_IUNKNOWNPOINTER));
        P(" (the other surface's count then %lu", Refs(b));
        P(", freed 0x%08lx", a->FreePrivateData(kTag));
        P(", %lu), of 8 bytes 0x%08lx, flags 4 0x%08lx\n", Refs(b), a->SetPrivateData(kTag, b, 8, DDSPD_IUNKNOWNPOINTER), a->SetPrivateData(kTag, &value, 4, 4));
    }
    if (a) {
        IDirectDrawColorControl* control = nullptr;
        hr = a->QueryInterface(IID_IDirectDrawColorControl, reinterpret_cast<void**>(&control));
        DDCOLORCONTROL c = {};
        c.dwSize = sizeof(c);
        P("  IDirectDrawColorControl of a plain surface: 0x%08lx", hr);
        if (control) {
            hr = control->GetColorControls(&c);
            P(", GetColorControls 0x%08lx (flags 0x%lx)", hr, c.dwFlags);
            c.dwFlags = DDCOLOR_BRIGHTNESS, c.lBrightness = 750;
            P(", SetColorControls 0x%08lx", control->SetColorControls(&c));
            control->Release();
        }
        int order[2] = {};
        P("; EnumOverlayZOrders 0x%08lx\n", a->EnumOverlayZOrders(0, order, CountSurfaces));  // (back to front)
    }
    if (a) a->Release();
    if (b) b->Release();
    // GetDDInterface: which version, from surfaces made through each.
    DDSURFACEDESC d1 = {};
    d1.dwSize = sizeof(d1);
    d1.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    d1.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    d1.dwWidth = d1.dwHeight = 16;
    IDirectDrawSurface* s1 = nullptr;
    if (dd1) dd1->CreateSurface(&d1, &s1, nullptr);
    if (s1) {
        IDirectDrawSurface2* s2 = nullptr;
        IDirectDrawSurface4* s4 = nullptr;
        s1->QueryInterface(IID_IDirectDrawSurface2, reinterpret_cast<void**>(&s2));
        s1->QueryInterface(IID_IDirectDrawSurface4, reinterpret_cast<void**>(&s4));
        IDirectDraw2* dd2 = nullptr;
        IDirectDraw4* dd4 = nullptr;
        dd1->QueryInterface(IID_IDirectDraw2, reinterpret_cast<void**>(&dd2));
        dd1->QueryInterface(IID_IDirectDraw4, reinterpret_cast<void**>(&dd4));
        const auto which = [&](void* p) { return p == dd1 ? "IDirectDraw" : p == dd2 ? "IDirectDraw2" : p == dd4 ? "IDirectDraw4" : p ? "another pointer" : "none"; };
        void* p2 = nullptr;
        void* p4 = nullptr;
        const HRESULT h2 = s2 ? s2->GetDDInterface(&p2) : E_FAIL, h4 = s4 ? s4->GetDDInterface(&p4) : E_FAIL;
        P("  GetDDInterface of a surface made through IDirectDraw: from IDirectDrawSurface2 0x%08lx %s, from IDirectDrawSurface4 0x%08lx %s\n", h2, which(p2), h4,
          which(p4));
        if (p2) static_cast<IUnknown*>(p2)->Release();
        if (p4) static_cast<IUnknown*>(p4)->Release();
        // A lock and a DC of the older interface, each let go by the other's call.
        DDSURFACEDESC l = {};
        l.dwSize = sizeof(l);
        HDC dc = nullptr;
        HRESULT r[4] = {s1->Lock(nullptr, &l, DDLOCK_WAIT, nullptr), s1->ReleaseDC(nullptr), s1->Unlock(nullptr), s1->Unlock(nullptr)};
        P("  IDirectDrawSurface: Lock 0x%08lx, ReleaseDC(null) 0x%08lx, Unlock 0x%08lx, again 0x%08lx", r[0], r[1], r[2], r[3]);
        r[0] = s1->GetDC(&dc), r[1] = s1->Unlock(nullptr), r[2] = s1->Lock(nullptr, &l, DDLOCK_WAIT, nullptr), r[3] = s1->ReleaseDC(dc);
        const HRESULT last = s1->Unlock(nullptr);
        P("; GetDC 0x%08lx, Unlock 0x%08lx, Lock 0x%08lx, ReleaseDC 0x%08lx, Unlock 0x%08lx\n", r[0], r[1], r[2], r[3], last);
        if (dd2) dd2->Release();
        if (dd4) dd4->Release();
        if (s2) s2->Release();
        if (s4) s4->Release();
        s1->Release();
    }
    // A texture in system memory locked twice, as Direct3D's textures may be; its order of levels.
    IDirectDrawSurface7* const t = Make(dd, DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY, 16, 16, &k565, &hr);
    if (t) {
        DDSURFACEDESC2 l = {};
        l.dwSize = sizeof(l);
        RECT past = {8, 8, 20, 20}, one = {0, 0, 4, 4}, two = {8, 8, 12, 12};
        HRESULT r[6];
        r[0] = t->Lock(&past, &l, DDLOCK_WAIT, nullptr);
        r[1] = SUCCEEDED(r[0]) ? t->Unlock(&past) : 0;
        r[2] = t->Lock(&one, &l, DDLOCK_WAIT, nullptr);
        l.dwSize = sizeof(l);
        r[3] = t->Lock(&two, &l, DDLOCK_WAIT, nullptr);
        r[4] = t->Unlock(&one);
        r[5] = t->Unlock(&two);
        P("  a system-memory texture: Lock past its edge 0x%08lx, Unlock 0x%08lx; two rectangles at once 0x%08lx 0x%08lx, Unlock 0x%08lx 0x%08lx\n", r[0], r[1], r[2],
          r[3], r[4], r[5]);
        t->Release();
    }
    // (Last: Wine's ends here.)
    int c[2] = {};
    P("  EnumSurfaces DOESEXIST alone:");
    P(" 0x%08lx\n", dd->EnumSurfaces(DDENUMSURFACES_DOESEXIST, nullptr, c, CountSurfaces));
}

// ---------------------------------------------------------------- the screen

void Ramps(IDirectDraw7* dd, HWND hwnd) {
    P("\nGamma ramps in exclusive mode (what SetGammaRamp answers; what Windows then has for the screen, red 0, 128, 255):\n");
    HRESULT hr = dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    if (SUCCEEDED(hr)) hr = dd->SetDisplayMode(640, 480, 16, 0, 0);
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7* primary = nullptr;
    IDirectDrawGammaControl* g = nullptr;
    if (SUCCEEDED(hr)) hr = dd->CreateSurface(&d, &primary, nullptr);
    if (primary) hr = primary->QueryInterface(IID_IDirectDrawGammaControl, reinterpret_cast<void**>(&g));
    if (!g) P("  no gamma control: 0x%08lx\n", hr);
    static DDGAMMARAMP saved, ramp;
    if (g && SUCCEEDED(g->GetGammaRamp(0, &saved))) {
        static const struct {
            const char* name;
            int kind;
        } kRamps[] = {{"as it was", 0}, {"half as bright", 1}, {"a quarter", 2}, {"black", 3}, {"white", 4}, {"upside down", 5}, {"twice as bright", 6}, {"as it was", 0}};
        for (const auto& k : kRamps) {
            for (int i = 0; i < 256; i++) {
                const int v = k.kind == 0 ? saved.red[i] : k.kind == 1 ? i * 128 : k.kind == 2 ? i * 64 : k.kind == 3 ? 0 : k.kind == 4 ? 0xFFFF : k.kind == 5 ? (255 - i) * 257
                                                                                                                                              : std::min(i * 514, 0xFFFF);
                ramp.red[i] = WORD(v);
                ramp.green[i] = k.kind ? WORD(v) : saved.green[i];
                ramp.blue[i] = k.kind ? WORD(v) : saved.blue[i];
            }
            hr = g->SetGammaRamp(0, &ramp);
            static WORD now[3][256];
            const HDC dc = GetDC(nullptr);
            const BOOL read = GetDeviceGammaRamp(dc, now);
            ReleaseDC(nullptr, dc);
            P("  %-16s 0x%08lx; GetDeviceGammaRamp %d: %04x %04x %04x\n", k.name, hr, read, now[0][0], now[0][128], now[0][255]);
        }
    }
    if (g) g->Release();
    if (primary) primary->Release();
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
}

void PrintMessages(const char* what) {
    P("  %s:", what);
    for (int i = 0; i < g_messageCount; i++) P(" %s", g_messages[i]);
    P("\n");
    g_messageCount = 0;
}

// Another program's window (this one's, run again): losing the front to it is losing the program's.
const char kOther[] = "fmtprobe other";
enum { kRestore = WM_APP, kForegroundRestore, kSwitch, kForeground };  // what it is asked to do to the window in wParam
HWND StartOther(PROCESS_INFORMATION* pi) {
    char exe[MAX_PATH], cmd[MAX_PATH + 16];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    snprintf(cmd, sizeof(cmd), "\"%s\" window", exe);
    STARTUPINFOA si = {};
    si.cb = sizeof(si);
    if (!CreateProcessA(nullptr, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, pi)) return nullptr;
    HWND other = nullptr;
    for (int i = 0; i < 100 && !other; i++) {
        Pump(100);
        other = FindWindowA(kOther, nullptr);
    }
    return other;
}

void Restored(IDirectDraw7* dd, HWND hwnd) {
    PROCESS_INFORMATION pi = {};
    const HWND other = StartOther(&pi);
    P("\nAn exclusive game minimized and brought back (its window's messages; the other window is %s):\n", other ? "there" : "not there");
    HRESULT hr = dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    if (SUCCEEDED(hr)) hr = dd->SetDisplayMode(640, 480, 16, 0, 0);
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7* primary = nullptr;
    if (SUCCEEDED(hr)) hr = dd->CreateSurface(&d, &primary, nullptr);
    P("  exclusive at 640x480 with a primary: 0x%08lx\n", hr);
    Pump(500);
    g_logMessages = true;
    const auto state = [&] {
        RECT r = WindowRect(hwnd);
        P("    minimized %d, in front %d, %ld,%ld-%ld,%ld, the screen %dx%d, TestCooperativeLevel 0x%08lx, the primary's IsLost 0x%08lx\n", IsIconic(hwnd) != 0,
          GetForegroundWindow() == hwnd, r.left, r.top, r.right, r.bottom, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), dd->TestCooperativeLevel(),
          primary ? primary->IsLost() : E_FAIL);
    };
    // Brought back by the program in front, as the taskbar and Alt+Tab do (a program that isn't may not).
    static const struct {
        const char* name;
        int step;
    } kSteps[] = {{"another program's window brought to the front", 0}, {"SC_RESTORE posted by it, then SetForegroundWindow", kRestore},
                  {"the other window again", 0},                       {"SetForegroundWindow by it, then SC_RESTORE posted", kForegroundRestore},
                  {"the other window again", 0},                       {"SwitchToThisWindow by it", kSwitch},
                  {"the other window again", 0},                       {"SetForegroundWindow by it alone", kForeground},
                  {"ShowWindow(SW_RESTORE) by the game", 1},           {"SC_MINIMIZE posted", 2},
                  {"SC_RESTORE posted by the other window, then SetForegroundWindow", kRestore}};
    SetForegroundWindow(hwnd);
    Pump(500);
    g_messageCount = 0;
    for (const auto& k : kSteps) {
        if (k.step == 0) SetForegroundWindow(other);
        else if (k.step == 1) ShowWindow(hwnd, SW_RESTORE);
        else if (k.step == 2) PostMessageA(hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
        else PostMessageA(other, UINT(k.step), WPARAM(hwnd), 0);
        Pump(1500);
        PrintMessages(k.name);
        state();
    }
    g_logMessages = false;
    if (other) PostMessageA(other, WM_CLOSE, 0, 0);
    if (pi.hProcess) {
        if (WaitForSingleObject(pi.hProcess, 5000) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (primary) primary->Release();
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
}

HWND GameWindow() {
    WNDCLASSA wc = {};
    wc.lpfnWndProc = ProbeProc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "fmtprobe game";
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RegisterClassA(&wc);
    const HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "fmtprobe", WS_POPUP | WS_VISIBLE | WS_SYSMENU | WS_MINIMIZEBOX, 0, 0, 640, 480, nullptr, nullptr, wc.hInstance, nullptr);
    SetForegroundWindow(hwnd);
    Pump(200);
    return hwnd;
}

LRESULT CALLBACK OtherProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    const HWND game = HWND(wp);
    if (msg == WM_DESTROY || msg == WM_TIMER) PostQuitMessage(0);
    if (msg == kRestore) PostMessageA(game, WM_SYSCOMMAND, SC_RESTORE, 0), SetForegroundWindow(game);
    if (msg == kForegroundRestore) SetForegroundWindow(game), PostMessageA(game, WM_SYSCOMMAND, SC_RESTORE, 0);
    if (msg == kForeground) SetForegroundWindow(game);
    if (msg == kSwitch) {
        typedef void(WINAPI * SwitchFn)(HWND, BOOL);
        const FARPROC f = GetProcAddress(GetModuleHandleA("user32.dll"), "SwitchToThisWindow");
        if (f) reinterpret_cast<SwitchFn>(reinterpret_cast<void*>(f))(game, TRUE);
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

}  // namespace

int FmtprobeWindow() {
    WNDCLASSA wc = {};
    wc.lpfnWndProc = OtherProc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = kOther;
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
    RegisterClassA(&wc);
    const HWND hwnd = CreateWindowExA(0, kOther, "fmtprobe's other window", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 200, 200, 240, 120, nullptr, nullptr, wc.hInstance, nullptr);
    SetTimer(hwnd, 1, 60000, nullptr);  // (left alone, it goes by itself)
    MSG m;
    while (GetMessageA(&m, nullptr, 0, 0) > 0) DispatchMessageA(&m);
    return 0;
}

void SurfaceBits(IDirectDraw7* dd) {
    Bits32(dd);
    Fourccs(dd);
    EmulationCaps();
}
void MoreCopies(IDirectDraw7* dd) {
    Conversions(dd);
    Rops(dd);
    Overlaps(dd);
}
void ClipLists(IDirectDraw7* dd) { Clippers(dd); }
void ListsAndCalls(IDirectDraw7* dd, IDirectDraw* dd1) { Lists(dd, dd1); }
void ScreenRamps(IDirectDraw7* dd) {
    const HWND hwnd = GameWindow();
    Ramps(dd, hwnd);
    DestroyWindow(hwnd);
}
void GameRestored(IDirectDraw7* dd) {
    const HWND hwnd = GameWindow();
    Restored(dd, hwnd);
    DestroyWindow(hwnd);
}

// A light of a type there is none of, lit by Direct3D 2 (Windows' code has no function for it).
void OddLight(IDirectDraw7*) {
    P("\nA light of type 5, 4 and 0 in a Direct3D 2 viewport, drawn with:\n");
    IDirectDraw* dd = nullptr;
    IDirect3D2* d3d = nullptr;
    IDirectDrawSurface* rt = nullptr;
    IDirect3DDevice2* dev = nullptr;
    IDirect3DViewport2* vp = nullptr;
    IDirect3DMaterial2* mat = nullptr;
    DirectDrawCreate(nullptr, &dd, nullptr);
    if (!dd) return;
    dd->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    dd->QueryInterface(IID_IDirect3D2, reinterpret_cast<void**>(&d3d));
    HRESULT hr = E_FAIL;
    for (const Rgb* f : kTargets) {
        if (dev || !d3d) break;
        if (SUCCEEDED(OldTarget(dd, false, f, &rt))) hr = d3d->CreateDevice(IID_IDirect3DRGBDevice, rt, &dev);
    }
    if (!dev) {
        P("  no device: 0x%08lx\n", hr);
        return;
    }
    D3DVIEWPORT2 vd = {};
    vd.dwSize = sizeof(vd);
    vd.dwWidth = vd.dwHeight = 64;
    vd.dvClipX = -1, vd.dvClipY = 1, vd.dvClipWidth = vd.dvClipHeight = 2, vd.dvMaxZ = 1;
    d3d->CreateViewport(&vp, nullptr);
    dev->AddViewport(vp);
    vp->SetViewport2(&vd);
    dev->SetCurrentViewport(vp);
    D3DMATERIAL m = {};
    m.dwSize = sizeof(m);
    m.diffuse.r = m.diffuse.g = m.diffuse.b = 1;
    D3DMATERIALHANDLE hm = 0;
    d3d->CreateMaterial(&mat, nullptr);
    mat->SetMaterial(&m);
    mat->GetHandle(dev, &hm);
    dev->SetLightState(D3DLIGHTSTATE_MATERIAL, hm);
    dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
    for (const DWORD type : {5ul, 4ul, 0ul}) {
        IDirect3DLight* light = nullptr;
        d3d->CreateLight(&light, nullptr);
        D3DLIGHT2 l = {};
        l.dwSize = sizeof(l);
        l.dltType = D3DLIGHTTYPE(type);
        l.dcvColor.r = l.dcvColor.g = l.dcvColor.b = 0.5f;
        l.dvPosition.z = -1, l.dvDirection.z = 1, l.dvRange = 10, l.dvAttenuation0 = 1;
        l.dwFlags = D3DLIGHT_ACTIVE;
        P("  type %lu: SetLight 0x%08lx", type, light->SetLight(reinterpret_cast<D3DLIGHT*>(&l)));
        P(", AddLight 0x%08lx", vp->AddLight(light));
        D3DVERTEX v[4];
        memset(v, 0, sizeof(v));
        for (int i = 0; i < 4; i++) v[i].x = i & 1 ? 1.0f : -1.0f, v[i].y = i & 2 ? -1.0f : 1.0f, v[i].z = 0.5f, v[i].nz = -1;
        dev->BeginScene();
        hr = dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DVT_VERTEX, v, 4, 0);
        dev->EndScene();
        g_picture.Read<IDirectDrawSurface, DDSURFACEDESC>(rt, 64);
        P(", drawn 0x%08lx %lx\n", hr, g_picture.At(32, 32));
        vp->DeleteLight(light);
        light->Release();
    }
    P("  (done)\n");
}

// A Direct3D 1 device (its surface's own) outliving the DirectDraw object it came from.
void Outliving(IDirectDraw7*) {
    P("\nThe DirectDraw object's last reference let go before its Direct3D 1 device's and surface's:\n");
    IDirectDraw* dd = nullptr;
    IDirect3D* d3d = nullptr;
    IDirectDrawSurface* rt = nullptr;
    IDirect3DDevice* dev = nullptr;
    DirectDrawCreate(nullptr, &dd, nullptr);
    if (!dd) return;
    dd->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    dd->QueryInterface(IID_IDirect3D, reinterpret_cast<void**>(&d3d));
    for (const Rgb* f : kTargets)
        if (!dev && SUCCEEDED(OldTarget(dd, false, f, &rt))) rt->QueryInterface(IID_IDirect3DRGBDevice, reinterpret_cast<void**>(&dev));
    P("  counts: DirectDraw %lu, Direct3D %lu, surface %lu, device %lu\n", Refs(dd), Refs(d3d), Refs(rt), Refs(dev));
    if (!dev) return;
    P("  Direct3D released:");
    P(" %lu left", d3d->Release());
    P("; DirectDraw released:");
    P(" %lu left\n", dd->Release());
    D3DDEVICEDESC hw = {}, hel = {};
    hw.dwSize = hel.dwSize = 172;
    P("  the device's GetCaps then:");
    P(" 0x%08lx; released:", dev->GetCaps(&hw, &hel));
    P(" %lu left; the surface released:", dev->Release());
    P(" %lu left\n", rt->Release());
}
