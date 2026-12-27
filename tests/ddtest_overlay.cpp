// ddtest overlay: overlays, colour controls, video ports.
#include "ddtest.h"

// Overlays (emulated): none offered to a windowed program; in exclusive mode (at the screen's
// own size) UpdateOverlay and its siblings, and the presenter laying them over the primary
// (read back from the screen): a YUY2 overlay stretched behind a destination key, an RGB one
// with a source key, z-order, flip chains.
static IDirectDrawSurface7* MakeOverlay(IDirectDraw7* dd, int w, int h, DWORD fourCC, DWORD extraCaps = 0, DWORD backs = 0) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | (backs ? DDSD_BACKBUFFERCOUNT : 0);
    d.dwWidth = w;
    d.dwHeight = h;
    d.dwBackBufferCount = backs;
    d.ddsCaps.dwCaps = DDSCAPS_OVERLAY | extraCaps;
    if (fourCC) {
        d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
        d.ddpfPixelFormat.dwFlags = DDPF_FOURCC;
        d.ddpfPixelFormat.dwFourCC = fourCC;
    } else {
        SetFormat(&d.ddpfPixelFormat, 16);
    }
    IDirectDrawSurface7* s = nullptr;
    HRESULT hr = dd->CreateSurface(&d, &s, nullptr);
    CHECK(SUCCEEDED(hr), "overlay: CreateSurface %dx%d fourcc 0x%08lx -> 0x%08lx", w, h, fourCC, hr);
    return s;
}

static HRESULT WINAPI ListZ(IDirectDrawSurface7* s, DDSURFACEDESC2*, void* ctx) {
    static_cast<std::vector<IDirectDrawSurface7*>*>(ctx)->push_back(s);
    s->Release();
    return DDENUMRET_OK;
}

// A windowed video player: its window's background is the key colour (painted by GDI, which
// dd2d9's primary doesn't see), its left half painted black over it. The overlay shows only
// over the key, as on a real screen.
static LRESULT CALLBACK KeyWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto paintLeft = [h](HDC dc) {
        RECT c;
        GetClientRect(h, &c);
        c.right /= 2;
        FillRect(dc, &c, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    };
    if (m == WM_PRINTCLIENT) {
        paintLeft(reinterpret_cast<HDC>(w));
        return 0;
    }
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        paintLeft(dc);
        EndPaint(h, &ps);
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

int RunOverlayWindowed() {
    WNDCLASSA wc = {};
    wc.lpfnWndProc = KeyWndProc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "ddtestkey";
    wc.hbrBackground = CreateSolidBrush(RGB(255, 0, 255));
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowExA(0, "ddtestkey", "overlay", WS_POPUP, 0, 0, 320, 240, nullptr, nullptr, wc.hInstance, nullptr);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    IDirectDraw7* dd = nullptr;
    DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7* prim = nullptr;
    dd->CreateSurface(&d, &prim, nullptr);
    IDirectDrawSurface7* ov = MakeOverlay(dd, 32, 32, MAKEFOURCC('Y', 'U', 'Y', '2'));
    if (!prim || !ov) return 1;
    d = {};
    d.dwSize = sizeof(d);
    ov->Lock(nullptr, &d, DDLOCK_WAIT, nullptr);
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 16; x++) reinterpret_cast<DWORD*>(static_cast<BYTE*>(d.lpSurface) + y * d.lPitch)[x] = 0x80EB80EB;  // white
    ov->Unlock(nullptr);
    DDOVERLAYFX ofx = {};
    ofx.dwSize = sizeof(ofx);
    ofx.dckDestColorkey.dwColorSpaceLowValue = ofx.dckDestColorkey.dwColorSpaceHighValue = 0xFF00FF;  // (32-bit desktop)
    auto client = [&] {
        RECT c;
        GetClientRect(hwnd, &c);
        MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&c), 2);
        return c;
    };
    RECT r = client();
    CHECK(ov->UpdateOverlay(nullptr, prim, &r, DDOVER_SHOW | DDOVER_KEYDESTOVERRIDE | DDOVER_DDFX, &ofx) == DD_OK,
          "overlay (windowed): shown behind the window's key colour");
    // (Messages answered all the while, as a program's loop does: dd2d9 asks the window to
    // paint itself, WM_PRINT, and waits 50 ms for it; unanswered, the overlay shows whole.)
    for (int i = 0; i < 100; i++) {
        Pump();
        Sleep(10);
        // (Moved or sized by a window manager: the overlay after it, as a player does.)
        if (const RECT now = client(); !EqualRect(&now, &r)) {
            r = now;
            ov->UpdateOverlay(nullptr, prim, &r, DDOVER_SHOW | DDOVER_KEYDESTOVERRIDE | DDOVER_DDFX, &ofx);
            i = 0;
        }
    }
    HDC sdc = GetDC(nullptr);
    const int w = r.right - r.left, y = (r.top + r.bottom) / 2;
    const COLORREF left = GetPixel(sdc, r.left + w / 5, y) & 0xFFFFFF, right = GetPixel(sdc, r.left + w * 4 / 5, y) & 0xFFFFFF;
    ReleaseDC(nullptr, sdc);
    CHECK(right == RGB(255, 255, 255) && left != RGB(255, 255, 255),
          "overlay (windowed): over the GDI key colour only (left %06lx, right %06lx)", left, right);
    ov->Release();
    prim->Release();
    dd->Release();
    DestroyWindow(hwnd);
    return 0;
}

// IDirectDrawColorControl as the DirectX 7 SDK has it (the Voodoo3 has none: XP's answer was
// E_NOINTERFACE), on the primary and on overlays: the caps, where it's handed out, the defaults
// and the flags supported, the checks, and the picture: no saturation (or colour off) grey at
// BT.601's luma, brightness lifting each channel by its IRE (a hundredth of white each).
int RunColorControls() {
    const int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    HWND hwnd = MakeWindow(WS_POPUP | WS_VISIBLE, sw, sh);
    IDirectDraw7* dd = nullptr;
    DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    if (!dd) return 1;
    DDCAPS drv = {}, hel = {};
    drv.dwSize = hel.dwSize = sizeof(DDCAPS);
    dd->GetCaps(&drv, &hel);
    const DWORD both = DDCAPS2_COLORCONTROLPRIMARY | DDCAPS2_COLORCONTROLOVERLAY;
    CHECK((drv.dwCaps2 & both) == both && !(hel.dwCaps2 & both), "colour controls: driver caps2 0x%lx, emulation 0x%lx", drv.dwCaps2,
          hel.dwCaps2);
    dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    dd->SetDisplayMode(sw, sh, 32, 0, 0);
    Pump();
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7* prim = nullptr;
    dd->CreateSurface(&d, &prim, nullptr);
    IDirectDrawSurface7* ov = MakeOverlay(dd, 16, 16, MAKEFOURCC('Y', 'U', 'Y', '2'));
    IDirectDrawSurface7* off = Make32(dd, 16, 16);
    if (!prim || !ov || !off) return 1;
    IDirectDrawColorControl *pc = nullptr, *oc = nullptr, *xc = nullptr;
    const HRESULT hp = prim->QueryInterface(IID_IDirectDrawColorControl, reinterpret_cast<void**>(&pc));
    const HRESULT ho = ov->QueryInterface(IID_IDirectDrawColorControl, reinterpret_cast<void**>(&oc));
    const HRESULT hx = off->QueryInterface(IID_IDirectDrawColorControl, reinterpret_cast<void**>(&xc));
    if (xc) xc->Release();
    CHECK(hp == DD_OK && ho == DD_OK && hx == E_NOINTERFACE,
          "IDirectDrawColorControl: from the primary 0x%08lx, an overlay 0x%08lx, an offscreen surface 0x%08lx", hp, ho, hx);
    if (!pc || !oc) return 1;
    DDCOLORCONTROL c = {};
    c.dwSize = sizeof(c);
    const HRESULT g0 = pc->GetColorControls(&c);
    const DWORD flags = DDCOLOR_BRIGHTNESS | DDCOLOR_CONTRAST | DDCOLOR_HUE | DDCOLOR_SATURATION | DDCOLOR_COLORENABLE;
    DDCOLORCONTROL bad = {};
    const HRESULT gz = pc->GetColorControls(&bad), gn = pc->GetColorControls(nullptr);
    CHECK(g0 == DD_OK && c.dwFlags == flags && c.lBrightness == 750 && c.lContrast == 10000 && !c.lHue && c.lSaturation == 10000 &&
              c.lSharpness == 5 && c.lGamma == 1 && c.lColorEnable == 1 && gz == DDERR_INVALIDPARAMS && gn == DDERR_INVALIDPARAMS,
          "GetColorControls: 0x%08lx, flags 0x%lx, brightness %ld, contrast %ld, hue %ld, saturation %ld, sharpness %ld, gamma %ld, "
          "colour %ld; dwSize 0 0x%08lx, NULL 0x%08lx",
          g0, c.dwFlags, c.lBrightness, c.lContrast, c.lHue, c.lSaturation, c.lSharpness, c.lGamma, c.lColorEnable, gz, gn);
    // Out of their ranges: refused, nothing changed.
    struct Bad {
        DWORD flag;
        LONG DDCOLORCONTROL::*member;
        LONG value;
    };
    static const Bad kBad[] = {{DDCOLOR_BRIGHTNESS, &DDCOLORCONTROL::lBrightness, 10001},
                               {DDCOLOR_BRIGHTNESS, &DDCOLORCONTROL::lBrightness, -1},
                               {DDCOLOR_CONTRAST, &DDCOLORCONTROL::lContrast, 20001},
                               {DDCOLOR_HUE, &DDCOLORCONTROL::lHue, 181},
                               {DDCOLOR_HUE, &DDCOLORCONTROL::lHue, -181},
                               {DDCOLOR_SATURATION, &DDCOLORCONTROL::lSaturation, 20001},
                               {DDCOLOR_COLORENABLE, &DDCOLORCONTROL::lColorEnable, 2}};
    bool refused = true;
    for (const Bad& b : kBad) {
        DDCOLORCONTROL x = {};
        x.dwSize = sizeof(x);
        x.dwFlags = b.flag;
        x.*b.member = b.value;
        refused &= pc->SetColorControls(&x) == DDERR_INVALIDPARAMS;
    }
    DDCOLORCONTROL now = {};
    now.dwSize = sizeof(now);
    pc->GetColorControls(&now);
    CHECK(refused && !memcmp(&now, &c, sizeof(c)), "SetColorControls: values out of range refused (%d), the controls as they were",
          refused);
    // The picture: the primary filled with 200, 100, 50, shown through its controls.
    DDBLTFX fx = {};
    fx.dwSize = sizeof(fx);
    fx.dwFillColor = 0xC86432;
    prim->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    auto about = [](COLORREF v, int r, int g, int b) {
        return abs(int(GetRValue(v)) - r) <= 2 && abs(int(GetGValue(v)) - g) <= 2 && abs(int(GetBValue(v)) - b) <= 2;
    };
    // The screen there, once it shows r, g, b or after two seconds (the first frame through
    // the colour pass waits for its shader to be made).
    auto shown = [&](int x, int y, int r, int g, int b) {
        COLORREF v = 0;
        for (int i = 0; i < 100; i++) {
            Pump();
            Sleep(20);
            HDC sdc = GetDC(nullptr);
            v = GetPixel(sdc, x, y) & 0xFFFFFF;
            ReleaseDC(nullptr, sdc);
            if (about(v, r, g, b)) break;
        }
        return v;
    };
    const COLORREF plain = shown(sw / 2, sh / 2, 200, 100, 50);
    auto set = [&](IDirectDrawColorControl* cc, DWORD f, LONG v) {
        DDCOLORCONTROL x = {};
        x.dwSize = sizeof(x);
        x.dwFlags = f;
        x.lBrightness = x.lContrast = x.lHue = x.lSaturation = x.lColorEnable = v;
        return cc->SetColorControls(&x);
    };
    const HRESULT s0 = set(pc, DDCOLOR_SATURATION, 0);
    const COLORREF grey = shown(sw / 2, sh / 2, 124, 124, 124);  // BT.601's luma of 200, 100, 50: 124
    const HRESULT s1 = set(pc, DDCOLOR_SATURATION | DDCOLOR_BRIGHTNESS, 10000);  // two at once (the rest left)
    DDCOLORCONTROL two = {};
    two.dwSize = sizeof(two);
    pc->GetColorControls(&two);
    set(pc, DDCOLOR_SATURATION, 10000);
    DDCOLORCONTROL lift = {};
    lift.dwSize = sizeof(lift);
    lift.dwFlags = DDCOLOR_BRIGHTNESS;
    lift.lBrightness = 1750;  // 10 IRE more than 7.5: 25.5 a channel
    const HRESULT s2 = pc->SetColorControls(&lift);
    const COLORREF lifted = shown(sw / 2, sh / 2, 226, 126, 76);
    lift.lBrightness = 750;
    pc->SetColorControls(&lift);
    const HRESULT s3 = set(pc, DDCOLOR_COLORENABLE, 0);
    const COLORREF colourless = shown(sw / 2, sh / 2, 124, 124, 124);
    set(pc, DDCOLOR_COLORENABLE, 1);
    const COLORREF back = shown(sw / 2, sh / 2, 200, 100, 50);
    CHECK(about(plain, 200, 100, 50) && s0 == DD_OK && about(grey, 124, 124, 124) && s1 == DD_OK && two.lSaturation == 10000 &&
              two.lBrightness == 10000 && two.lContrast == 10000 && s2 == DD_OK && about(lifted, 226, 126, 76) && s3 == DD_OK &&
              about(colourless, 124, 124, 124) && about(back, 200, 100, 50),
          "the primary's colour controls: shown %06lx; no saturation %06lx; set two at once (0x%08lx: brightness %ld, saturation "
          "%ld, contrast %ld); 10 IRE brighter %06lx; colour off %06lx; back %06lx",
          plain, grey, s1, two.lBrightness, two.lSaturation, two.lContrast, lifted, colourless, back);
    // An overlay of BT.601 red (Y 81, U 90, V 240) over the middle: grey without saturation, as
    // the primary's own controls (the defaults again) leave it.
    d = {};
    d.dwSize = sizeof(d);
    if (SUCCEEDED(ov->Lock(nullptr, &d, DDLOCK_WAIT, nullptr))) {
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 8; x++) reinterpret_cast<DWORD*>(static_cast<BYTE*>(d.lpSurface) + y * d.lPitch)[x] = 0xF0515A51;
        ov->Unlock(nullptr);
    }
    RECT r = {sw / 2 - 50, sh / 2 - 50, sw / 2 + 50, sh / 2 + 50};
    const HRESULT up = ov->UpdateOverlay(nullptr, prim, &r, DDOVER_SHOW, nullptr);
    const COLORREF red = shown(sw / 2, sh / 2, 255, 0, 0);
    const HRESULT so = set(oc, DDCOLOR_SATURATION, 0);
    const COLORREF ovGrey = shown(sw / 2, sh / 2, 76, 76, 76);
    const COLORREF around = shown(sw / 2 - 80, sh / 2, 200, 100, 50);
    CHECK(up == DD_OK && about(red, 255, 0, 0) && so == DD_OK && about(ovGrey, 76, 76, 76) && about(around, 200, 100, 50),
          "an overlay's colour controls: red shown %06lx; without saturation %06lx (BT.601's luma of red: 76); the primary "
          "beside it %06lx",
          red, ovGrey, around);
    ov->UpdateOverlay(nullptr, prim, nullptr, DDOVER_HIDE, nullptr);
    oc->Release();
    pc->Release();
    off->Release();
    ov->Release();
    prim->Release();
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    dd->Release();
    DestroyWindow(hwnd);
    // An emulation-only object's primary: none (its caps have no colour controls).
    IDirectDraw7* emu = nullptr;
    DirectDrawCreateEx(reinterpret_cast<GUID*>(DDCREATE_EMULATIONONLY), reinterpret_cast<void**>(&emu), IID_IDirectDraw7, nullptr);
    if (emu) {
        emu->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
        d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS;
        d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
        IDirectDrawSurface7* ep = nullptr;
        emu->CreateSurface(&d, &ep, nullptr);
        IDirectDrawColorControl* ec = nullptr;
        const HRESULT he = ep ? ep->QueryInterface(IID_IDirectDrawColorControl, reinterpret_cast<void**>(&ec)) : E_FAIL;
        if (ec) ec->Release();
        CHECK(he == E_NOINTERFACE, "an emulation-only object's primary: IDirectDrawColorControl 0x%08lx", he);
        if (ep) ep->Release();
        emu->Release();
    }
    return 0;
}

// UpdateOverlay's bob, interleaving and effects flags, and field flips, as measured on XP
// (fmtprobe section 27, a 64x64 YUY2 overlay with a back buffer, in normal mode): hardware bob
// and bob together refused, autoflipping refused (it needs a video port); the rest taken, and
// Flip's DDFLIP_ODD and DDFLIP_EVEN, with bob or without.
int RunOverlayBob() {
    IDirectDraw7* dd = nullptr;
    DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    if (!dd) return 1;
    dd->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7* prim = nullptr;
    dd->CreateSurface(&d, &prim, nullptr);
    IDirectDrawSurface7* ov =
        MakeOverlay(dd, 64, 64, MAKEFOURCC('Y', 'U', 'Y', '2'), DDSCAPS_VIDEOMEMORY | DDSCAPS_FLIP | DDSCAPS_COMPLEX, 1);
    if (!prim || !ov) return 1;
    const RECT dst = {0, 0, 64, 64};
    auto show = [&](DWORD flags, DDOVERLAYFX* fx) {
        const HRESULT r = ov->UpdateOverlay(nullptr, prim, const_cast<RECT*>(&dst), DDOVER_SHOW | flags, fx);
        ov->UpdateOverlay(nullptr, prim, nullptr, DDOVER_HIDE, nullptr);
        return r;
    };
    struct Flag {
        const char* name;
        DWORD flags;
        HRESULT xp;
    };
    static const Flag kBob[] = {{"BOB", DDOVER_BOB, DD_OK},
                                {"BOB | INTERLEAVED", DDOVER_BOB | DDOVER_INTERLEAVED, DD_OK},
                                {"INTERLEAVED", DDOVER_INTERLEAVED, DD_OK},
                                {"BOBHARDWARE", DDOVER_BOBHARDWARE, DD_OK},
                                {"BOB | BOBHARDWARE", DDOVER_BOB | DDOVER_BOBHARDWARE, DDERR_INVALIDPARAMS},
                                {"OVERRIDEBOBWEAVE", DDOVER_OVERRIDEBOBWEAVE, DD_OK},
                                {"BOB | OVERRIDEBOBWEAVE", DDOVER_BOB | DDOVER_OVERRIDEBOBWEAVE, DD_OK},
                                {"AUTOFLIP", DDOVER_AUTOFLIP, DDERR_INVALIDPARAMS}};
    for (const Flag& f : kBob) {
        const HRESULT r = show(f.flags, nullptr);
        CHECK(r == f.xp, "UpdateOverlay(SHOW | %s): 0x%08lx", f.name, r);
    }
    for (const bool bob : {true, false}) {
        const DWORD how = DDOVER_SHOW | (bob ? DDOVER_BOB | DDOVER_INTERLEAVED : 0);
        const HRESULT shown = ov->UpdateOverlay(nullptr, prim, const_cast<RECT*>(&dst), how, nullptr);
        const HRESULT odd = ov->Flip(nullptr, DDFLIP_ODD | DDFLIP_WAIT), even = ov->Flip(nullptr, DDFLIP_EVEN | DDFLIP_WAIT);
        const HRESULT both = ov->Flip(nullptr, DDFLIP_ODD | DDFLIP_EVEN | DDFLIP_WAIT), plain = ov->Flip(nullptr, DDFLIP_WAIT);
        ov->UpdateOverlay(nullptr, prim, nullptr, DDOVER_HIDE, nullptr);
        CHECK(shown == DD_OK && odd == DD_OK && even == DD_OK && both == DD_OK && plain == DD_OK,
              "shown%s (0x%08lx): Flip(ODD) 0x%08lx, Flip(EVEN) 0x%08lx, Flip(ODD | EVEN) 0x%08lx, Flip(0) 0x%08lx",
              bob ? " with BOB | INTERLEAVED" : "", shown, odd, even, both, plain);
    }
    // The alpha flags (8-bit constants of 0x80), and the effects (DDOVERFX_DEINTERLACE, 8, and
    // the unnamed 0x10 too): all taken.
    static const Flag kAlpha[] = {{"ALPHADEST", DDOVER_ALPHADEST, DD_OK},
                                  {"ALPHADESTCONSTOVERRIDE", DDOVER_ALPHADESTCONSTOVERRIDE, DD_OK},
                                  {"ALPHADESTNEG", DDOVER_ALPHADESTNEG, DD_OK},
                                  {"ALPHADESTSURFACEOVERRIDE", DDOVER_ALPHADESTSURFACEOVERRIDE, DD_OK},
                                  {"ALPHAEDGEBLEND", DDOVER_ALPHAEDGEBLEND, DD_OK},
                                  {"ALPHASRC", DDOVER_ALPHASRC, DD_OK},
                                  {"ALPHASRCCONSTOVERRIDE", DDOVER_ALPHASRCCONSTOVERRIDE, DD_OK},
                                  {"ALPHASRCNEG", DDOVER_ALPHASRCNEG, DD_OK},
                                  {"ALPHASRCSURFACEOVERRIDE", DDOVER_ALPHASRCSURFACEOVERRIDE, DD_OK}};
    for (const Flag& f : kAlpha) {
        DDOVERLAYFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dwAlphaDestConstBitDepth = fx.dwAlphaSrcConstBitDepth = 8;
        fx.dwAlphaDestConst = fx.dwAlphaSrcConst = 0x80;
        fx.dwAlphaEdgeBlendBitDepth = 8;
        fx.dwAlphaEdgeBlend = 0x80;
        const HRESULT r = show(DDOVER_DDFX | f.flags, &fx);
        CHECK(r == f.xp, "UpdateOverlay(SHOW | DDFX | %s): 0x%08lx", f.name, r);
    }
    static const Flag kFx[] = {{"ARITHSTRETCHY", DDOVERFX_ARITHSTRETCHY, DD_OK},
                               {"MIRRORLEFTRIGHT", DDOVERFX_MIRRORLEFTRIGHT, DD_OK},
                               {"MIRRORUPDOWN", DDOVERFX_MIRRORUPDOWN, DD_OK},
                               {"DEINTERLACE", 0x8, DD_OK},
                               {"0x10", 0x10, DD_OK}};
    for (const Flag& f : kFx) {
        DDOVERLAYFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dwDDFX = f.flags;
        const HRESULT r = show(DDOVER_DDFX, &fx);
        CHECK(r == f.xp, "UpdateOverlay(SHOW | DDFX), dwDDFX %s: 0x%08lx", f.name, r);
    }
    ov->Release();
    prim->Release();
    dd->Release();
    return 0;
}

// The video port container (dvp.h, not in the headers used here), as measured on XP with the
// Voodoo3 (fmtprobe section 28): handed out from any interface, one per object with a count of
// its own; one port, its caps, connections and status; no port made (E_FAIL); the checks.
struct VpConnect {
    DWORD dwSize, dwPortWidth;
    GUID guidTypeID;
    DWORD dwFlags;
    ULONG_PTR dwReserved1;
};
struct VpCaps {
    DWORD dwSize, dwFlags, dwMaxWidth, dwMaxVBIWidth, dwMaxHeight, dwVideoPortID, dwCaps, dwFX, dwNumAutoFlipSurfaces,
        dwAlignVideoPortBoundary, dwAlignVideoPortPrescaleWidth, dwAlignVideoPortCropBoundary, dwAlignVideoPortCropWidth,
        dwPreshrinkXStep, dwPreshrinkYStep, dwNumVBIAutoFlipSurfaces, dwNumPreferredAutoflip;
    WORD wNumFilterTapsX, wNumFilterTapsY;
};
struct VpDesc {
    DWORD dwSize, dwFieldWidth, dwVBIWidth, dwFieldHeight, dwMicrosecondsPerField, dwMaxPixelsPerSecond, dwVideoPortID,
        dwReserved1;
    VpConnect VideoPortType;
    ULONG_PTR dwReserved2, dwReserved3;
};
struct VpStatus {
    DWORD dwSize;
    BOOL bInUse;
    DWORD dwFlags, dwReserved1;
    VpConnect VideoPortType;
    ULONG_PTR dwReserved2, dwReserved3;
};
using VpEnumCb = HRESULT(WINAPI*)(VpCaps*, void*);
struct IVpContainer : IUnknown {
    virtual HRESULT WINAPI CreateVideoPort(DWORD, VpDesc*, IUnknown**, IUnknown*) = 0;
    virtual HRESULT WINAPI EnumVideoPorts(DWORD, VpCaps*, void*, VpEnumCb) = 0;
    virtual HRESULT WINAPI GetVideoPortConnectInfo(DWORD, DWORD*, VpConnect*) = 0;
    virtual HRESULT WINAPI QueryVideoPortStatus(DWORD, VpStatus*) = 0;
};

// XP's, word by word: the port's caps as EnumVideoPorts hands them over.
static const DWORD kVpCaps[18] = {0x48, 0xbf, 0x1000, 0x1000, 0x800, 0, 0x2a0f, 0xf00c9, 0xa, 0, 0, 0, 0, 0, 0, 0xa, 3, 0};
struct VpSeen {  // what EnumVideoPorts' callback was given
    int n;
    bool caps;
};
static HRESULT WINAPI VpSeenCb(VpCaps* caps, void* ctx) {
    auto* s = static_cast<VpSeen*>(ctx);
    s->n++;
    s->caps = !memcmp(caps, kVpCaps, sizeof(kVpCaps));
    return DDENUMRET_OK;
}

int RunVideoPorts() {
    static const GUID kContainer = {0x6C142760, 0xA733, 0x11CE, {0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60}};
    static const GUID kAccelerators = {0xACA12120, 0x3356, 0x11D1, {0x8F, 0xCF, 0x00, 0xC0, 0x4F, 0xC2, 0x9B, 0x4E}};
    // XP's connections, word by word.
    static const DWORD kConn[4][8] = {{0x20, 8, 0x54f39980, 0x11cfda60, 0xa000069b, 0xb8a303c9, 0x1e, 0},
                                      {0x20, 8, 0x92783220, 0x11cfda60, 0xa000069b, 0xb8a303c9, 0x1e, 0},
                                      {0x20, 8, 0xa07a02e0, 0x11cfda60, 0xa000069b, 0xb8a303c9, 0x1e, 0},
                                      {0x20, 8, 0xe09c77e0, 0x11cfda60, 0xa000069b, 0xb8a303c9, 0x1e, 0}};
    IDirectDraw7* dd = nullptr;
    DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    if (!dd) return 1;
    dd->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    DDCAPS drv = {}, hel = {};
    drv.dwSize = hel.dwSize = sizeof(DDCAPS);
    dd->GetCaps(&drv, &hel);
    auto refs = [&]() {
        dd->AddRef();
        return dd->Release();
    };
    IUnknown* va = nullptr;
    const HRESULT hva = dd->QueryInterface(kAccelerators, reinterpret_cast<void**>(&va));
    if (va) va->Release();
    IDirectDraw* dd1 = nullptr;
    DirectDrawCreate(nullptr, &dd1, nullptr);
    IVpContainer* c1 = nullptr;
    const HRESULT h1 = dd1 ? dd1->QueryInterface(kContainer, reinterpret_cast<void**>(&c1)) : E_FAIL;
    if (c1) c1->Release();
    if (dd1) dd1->Release();
    const ULONG before = refs();
    IVpContainer* c = nullptr;
    const HRESULT h7 = dd->QueryInterface(kContainer, reinterpret_cast<void**>(&c));
    const ULONG after = refs();
    if (!c) return 1;
    IVpContainer* again = nullptr;
    dd->QueryInterface(kContainer, reinterpret_cast<void**>(&again));
    IUnknown* back = nullptr;
    c->QueryInterface(IID_IDirectDraw7, reinterpret_cast<void**>(&back));
    CHECK((drv.dwCaps2 & DDCAPS2_VIDEOPORT) && drv.dwMaxVideoPorts == 1 && !drv.dwCurrVideoPorts && hva == E_NOINTERFACE &&
              h1 == DD_OK && h7 == DD_OK && before == 1 && after == 1 && again == c && back == dd,
          "video ports: caps (video port %d, %lu ports, %lu in use); the accelerator container 0x%08lx; the port container "
          "from IDirectDraw 0x%08lx, from IDirectDraw7 0x%08lx (the object's count %lu, then %lu), the same again %d, "
          "IDirectDraw7 from it the object %d",
          (drv.dwCaps2 & DDCAPS2_VIDEOPORT) != 0, drv.dwMaxVideoPorts, drv.dwCurrVideoPorts, hva, h1, h7, before, after,
          again == c, back == reinterpret_cast<IUnknown*>(dd));
    if (again) again->Release();
    if (back) back->Release();
    // The port, enumerated: with no filter, flags 1, an empty filter; a filter of size 0.
    VpSeen e0 = {}, e1 = {}, e2 = {}, e3 = {};
    const HRESULT n0 = c->EnumVideoPorts(0, nullptr, &e0, VpSeenCb), n1 = c->EnumVideoPorts(1, nullptr, &e1, VpSeenCb);
    VpCaps filter = {};
    filter.dwSize = sizeof(filter);
    const HRESULT n2 = c->EnumVideoPorts(0, &filter, &e2, VpSeenCb);
    filter.dwSize = 0;
    const HRESULT n3 = c->EnumVideoPorts(0, &filter, &e3, VpSeenCb);
    CHECK(n0 == DD_OK && e0.n == 1 && e0.caps && n1 == DD_OK && e1.n == 1 && e1.caps && n2 == DD_OK && e2.n == 1 && e2.caps &&
              n3 == DDERR_INVALIDPARAMS && !e3.n,
          "EnumVideoPorts: 0x%08lx (%d ports, XP's caps %d), flags 1 0x%08lx (%d, %d), an empty filter 0x%08lx (%d, %d), a "
          "filter of size 0 0x%08lx (%d)",
          n0, e0.n, e0.caps, n1, e1.n, e1.caps, n2, e2.n, e2.caps, n3, e3.n);
    // Its connections, and its status.
    DWORD count = 0;
    const HRESULT ci = c->GetVideoPortConnectInfo(0, &count, nullptr);
    VpConnect conn[4] = {};
    DWORD k = 4;
    const HRESULT ca = c->GetVideoPortConnectInfo(0, &k, conn);
    DWORD none = 0;
    const HRESULT c99 = c->GetVideoPortConnectInfo(99, &none, nullptr);
    CHECK(ci == DD_OK && count == 4 && ca == DD_OK && k == 4 && !memcmp(conn, kConn, sizeof(kConn)) && c99 == DDERR_INVALIDPARAMS,
          "GetVideoPortConnectInfo: 0x%08lx, %lu entries; with an array 0x%08lx, %lu (XP's %d); port 99 0x%08lx", ci, count,
          ca, k, !memcmp(conn, kConn, sizeof(kConn)), c99);
    VpStatus st;
    memset(&st, 0xCC, sizeof(st));
    st.dwSize = sizeof(st);
    const HRESULT q0 = c->QueryVideoPortStatus(0, &st);
    VpStatus zero = {};
    zero.dwSize = sizeof(zero);
    const bool cleared = !memcmp(&st, &zero, sizeof(st));
    st = {};
    st.dwSize = sizeof(st);
    const HRESULT q99 = c->QueryVideoPortStatus(99, &st);
    st = {};
    const HRESULT qs0 = c->QueryVideoPortStatus(0, &st);
    CHECK(q0 == DD_OK && cleared && q99 == DDERR_INVALIDPARAMS && qs0 == DDERR_INVALIDOBJECT,
          "QueryVideoPortStatus: 0x%08lx (none in use, all zero %d); port 99 0x%08lx; dwSize 0 0x%08lx", q0, cleared, q99, qs0);
    // CreateVideoPort: port 0 at 640x240 on its first connection, E_FAIL; the checks.
    VpDesc d = {};
    d.dwSize = sizeof(d);
    d.dwFieldWidth = 640;
    d.dwFieldHeight = 240;
    d.dwMicrosecondsPerField = 16683;
    d.dwMaxPixelsPerSecond = 13500000;
    d.VideoPortType = conn[0];
    IUnknown* vp = nullptr;
    const HRESULT cv = c->CreateVideoPort(0, &d, &vp, nullptr);
    const HRESULT cn = c->CreateVideoPort(0, nullptr, &vp, nullptr);
    d.dwVideoPortID = 99;
    const HRESULT cp = c->CreateVideoPort(0, &d, &vp, nullptr);
    d.dwVideoPortID = 0;
    d.dwSize = 0;
    const HRESULT cz = c->CreateVideoPort(0, &d, &vp, nullptr);
    const HRESULT co = c->CreateVideoPort(0, &d, nullptr, nullptr);
    CHECK(cv == E_FAIL && !vp && cn == DDERR_INVALIDPARAMS && cp == DDERR_INVALIDPARAMS && cz == DDERR_INVALIDPARAMS &&
              co == DDERR_INVALIDPARAMS,
          "CreateVideoPort: 0x%08lx (made %d); no description 0x%08lx, port 99 0x%08lx, dwSize 0 0x%08lx, no out pointer "
          "0x%08lx",
          cv, vp != nullptr, cn, cp, cz, co);
    if (vp) vp->Release();
    const HRESULT nc = c->EnumVideoPorts(0, nullptr, nullptr, nullptr);
    const HRESULT cc = c->GetVideoPortConnectInfo(0, nullptr, nullptr);
    const HRESULT qn = c->QueryVideoPortStatus(0, nullptr);
    const ULONG left = c->Release();
    const ULONG obj = refs();
    CHECK(nc == DDERR_INVALIDPARAMS && cc == DDERR_INVALIDPARAMS && qn == DDERR_INVALIDOBJECT && left == 0 && obj == 1,
          "EnumVideoPorts with no callback 0x%08lx, GetVideoPortConnectInfo with no count 0x%08lx, QueryVideoPortStatus with "
          "none 0x%08lx; the container released: %lu (the object's count %lu)",
          nc, cc, qn, left, obj);
    dd->Release();
    return 0;
}

// Overlay key ranges: a destination key range on the primary, as measured on XP (fmtprobe
// section 27: set, and taken by UpdateOverlay through DDOVER_KEYDEST and KEYDESTOVERRIDE), compared
// colour by colour as the driver's blits compare one (section 26); a source key range on an
// overlay (the Voodoo3 has no source overlay keys; dd2d9 offers them, and their ranges, as the
// SDK has them: DDCKEYCAPS_SRCOVERLAYCLRSPACE).
int RunOverlayRanges() {
    const int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    HWND hwnd = MakeWindow(WS_POPUP, sw, sh);
    IDirectDraw7* dd = nullptr;
    DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    if (!dd) return 1;
    dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    dd->SetDisplayMode(sw, sh, 32, 0, 0);
    DDCAPS hal = {};
    hal.dwSize = sizeof(hal);
    dd->GetCaps(&hal, nullptr);
    const DWORD clr = DDCKEYCAPS_DESTOVERLAYCLRSPACE | DDCKEYCAPS_SRCOVERLAYCLRSPACE;
    CHECK((hal.dwCKeyCaps & clr) == clr, "overlay key ranges: key caps 0x%lx", hal.dwCKeyCaps);
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7* prim = nullptr;
    dd->CreateSurface(&d, &prim, nullptr);
    IDirectDrawSurface7* ov = MakeOverlay(dd, 16, 16, 0);
    if (!prim || !ov) return 1;
    // The primary: three areas, one in the range colour by colour (red 0x10-0x30, green 0, blue
    // 0-0x30), one outside it in blue, one between its ends as a number but outside it in green.
    DDBLTFX fx = {};
    fx.dwSize = sizeof(fx);
    const RECT in = {40, 40, 80, 80}, outB = {100, 40, 140, 80}, outG = {160, 40, 200, 80}, all = {0, 0, 240, 120};
    fx.dwFillColor = 0x000000;
    prim->Blt(const_cast<RECT*>(&all), nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    fx.dwFillColor = 0x200010;
    prim->Blt(const_cast<RECT*>(&in), nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    fx.dwFillColor = 0x200040;
    prim->Blt(const_cast<RECT*>(&outB), nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    fx.dwFillColor = 0x200100;
    prim->Blt(const_cast<RECT*>(&outG), nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    DDCOLORKEY range = {0x100000, 0x300030}, got = {};
    const HRESULT sk = prim->SetColorKey(DDCKEY_DESTOVERLAY | DDCKEY_COLORSPACE, &range);
    const HRESULT gk = prim->GetColorKey(DDCKEY_DESTOVERLAY, &got);
    // The overlay: white, its middle in a source key range (green 0x10-0x3f in 5-6-5).
    d = {};
    d.dwSize = sizeof(d);
    if (SUCCEEDED(ov->Lock(nullptr, &d, DDLOCK_WAIT, nullptr))) {
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 16; x++)
                reinterpret_cast<WORD*>(static_cast<BYTE*>(d.lpSurface) + y * d.lPitch)[x] =
                    (x >= 4 && x < 12 && y >= 4 && y < 12) ? WORD(0x0400 + (x - 4) * 0x0020) : 0xFFFF;
        ov->Unlock(nullptr);
    }
    DDCOLORKEY srcRange = {0x0200, 0x07E0};
    const HRESULT ss = ov->SetColorKey(DDCKEY_SRCOVERLAY | DDCKEY_COLORSPACE, &srcRange);
    RECT r = {0, 0, 240, 120};
    const HRESULT u1 = ov->UpdateOverlay(nullptr, prim, &r, DDOVER_SHOW | DDOVER_KEYDEST, nullptr);
    CHECK(sk == DD_OK && gk == DD_OK && got.dwColorSpaceLowValue == range.dwColorSpaceLowValue &&
              got.dwColorSpaceHighValue == range.dwColorSpaceHighValue && u1 == DD_OK && ss == DD_OK,
          "overlay key ranges: the primary's SetColorKey(DESTOVERLAY | COLORSPACE) 0x%08lx (GetColorKey 0x%08lx: %lx-%lx), "
          "UpdateOverlay(SHOW | KEYDEST) 0x%08lx; the overlay's SetColorKey(SRCOVERLAY | COLORSPACE) 0x%08lx",
          sk, gk, got.dwColorSpaceLowValue, got.dwColorSpaceHighValue, u1, ss);
    for (int i = 0; i < 5; i++) {
        Pump();
        Sleep(100);
    }
    HDC sdc = GetDC(nullptr);
    auto px = [&](int x, int y) { return GetPixel(sdc, x, y) & 0xFFFFFF; };
    const COLORREF white = RGB(255, 255, 255);
    CHECK(px(50, 50) == white && px(110, 50) == RGB(0x20, 0, 0x40) && px(170, 50) == RGB(0x20, 1, 0),
          "overlay key ranges: shown where the primary is in the range colour by colour (%06lx), not outside it (%06lx, "
          "%06lx: between its ends as a number)",
          px(50, 50), px(110, 50), px(170, 50));
    // KEYDESTOVERRIDE with the range, and the source key range: the overlay's middle (in the
    // range) shows the primary.
    DDOVERLAYFX ofx = {};
    ofx.dwSize = sizeof(ofx);
    ofx.dckDestColorkey = range;
    const HRESULT u2 = ov->UpdateOverlay(nullptr, prim, &r, DDOVER_SHOW | DDOVER_KEYDESTOVERRIDE | DDOVER_KEYSRC, &ofx);
    for (int i = 0; i < 5; i++) {
        Pump();
        Sleep(100);
    }
    // (The overlay is 16x16 over 240x120: its middle 8x8 is 60..180 across, 30..90 down.)
    CHECK(u2 == DD_OK && px(42, 42) == white && px(70, 70) == RGB(0x20, 0, 0x10),
          "overlay key ranges: KEYDESTOVERRIDE with the range and KEYSRC 0x%08lx: the overlay where the primary is in "
          "range (%06lx), the primary where the overlay is in its own (%06lx)",
          u2, px(42, 42), px(70, 70));
    ReleaseDC(nullptr, sdc);
    ov->Release();
    prim->Release();
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    dd->Release();
    DestroyWindow(hwnd);
    return 0;
}

// Overlay alpha, as the DirectX 7 SDK has it (the Voodoo3 has none: XP took the flags and showed
// nothing of them): the caps, and a white overlay over the frame by its weight: a constant
// (DDOVER_ALPHASRCCONSTOVERRIDE; with ALPHASRCNEG a transparency), its own alpha (an A8R8G8B8
// overlay, 0x40 on its left half and 0xc0 on its right: DDOVER_ALPHASRC), the destination's
// constant the frame's opacity over it (ALPHADESTCONSTOVERRIDE, and ALPHADESTNEG); with no
// alpha flag, as it is. Alpha surfaces, each 2 by 1 and its whole area over what it covers: the
// overlay's (A8R8G8B8, 0xc0 and 0x40: ALPHASRCSURFACEOVERRIDE), the destination's over the
// screen (A4R4G4B4, 4 and 12: ALPHADESTSURFACEOVERRIDE); one without alpha, and no surface, give
// none. Edge blending (ALPHAEDGEBLEND): the overlay's left half its source key, the column
// beside it shown by the constant.
int RunOverlayAlpha() {
    const int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    HWND hwnd = MakeWindow(WS_POPUP, sw, sh);
    IDirectDraw7* dd = nullptr;
    DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    if (!dd) return 1;
    DDCAPS hal = {};
    hal.dwSize = sizeof(hal);
    dd->GetCaps(&hal, nullptr);
    const DWORD caps = DDFXALPHACAPS_OVERLAYALPHAPIXELS | DDFXALPHACAPS_OVERLAYALPHAPIXELSNEG |
                       DDFXALPHACAPS_OVERLAYALPHASURFACES | DDFXALPHACAPS_OVERLAYALPHASURFACESNEG |
                       DDFXALPHACAPS_OVERLAYALPHAEDGEBLEND;
    CHECK((hal.dwFXAlphaCaps & caps) == caps && (hal.dwAlphaOverlayConstBitDepths & DDBD_8) &&
              (hal.dwAlphaOverlayPixelBitDepths & DDBD_8) && (hal.dwAlphaOverlaySurfaceBitDepths & DDBD_8),
          "overlay alpha: caps 0x%lx, constants of 0x%lx bits, pixels of 0x%lx bits, surfaces of 0x%lx bits",
          hal.dwFXAlphaCaps, hal.dwAlphaOverlayConstBitDepths, hal.dwAlphaOverlayPixelBitDepths,
          hal.dwAlphaOverlaySurfaceBitDepths);
    dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    dd->SetDisplayMode(sw, sh, 32, 0, 0);
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7* prim = nullptr;
    dd->CreateSurface(&d, &prim, nullptr);
    d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d.ddsCaps.dwCaps = DDSCAPS_OVERLAY | DDSCAPS_VIDEOMEMORY;
    d.dwWidth = d.dwHeight = 16;
    SetFormat(&d.ddpfPixelFormat, 32, true);
    IDirectDrawSurface7* ov = nullptr;
    const HRESULT made = dd->CreateSurface(&d, &ov, nullptr);
    CHECK(prim && ov, "overlay alpha: an A8R8G8B8 overlay 0x%08lx", made);
    if (!prim || !ov) return 1;
    DDBLTFX fx = {};
    fx.dwSize = sizeof(fx);
    fx.dwFillColor = 0x204060;
    prim->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    d = {};
    d.dwSize = sizeof(d);
    if (SUCCEEDED(ov->Lock(nullptr, &d, DDLOCK_WAIT, nullptr))) {
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 16; x++)
                reinterpret_cast<DWORD*>(static_cast<BYTE*>(d.lpSurface) + y * d.lPitch)[x] = (x < 8 ? 0x40FFFFFFu : 0xC0FFFFFFu);
        ov->Unlock(nullptr);
    }
    // The alpha surfaces: 2 by 1, in system memory.
    auto fill2 = [](IDirectDrawSurface7* s, DWORD bits, DWORD left, DWORD right) {
        DDSURFACEDESC2 ad = {};
        ad.dwSize = sizeof(ad);
        if (!s || FAILED(s->Lock(nullptr, &ad, DDLOCK_WAIT, nullptr))) return;
        if (bits == 32) {
            static_cast<DWORD*>(ad.lpSurface)[0] = left;
            static_cast<DWORD*>(ad.lpSurface)[1] = right;
        } else {
            static_cast<WORD*>(ad.lpSurface)[0] = WORD(left);
            static_cast<WORD*>(ad.lpSurface)[1] = WORD(right);
        }
        s->Unlock(nullptr);
    };
    auto alphaSurface = [&](DWORD flags, DWORD bits, DWORD alpha, DWORD left, DWORD right) {
        DDSURFACEDESC2 ad = {};
        ad.dwSize = sizeof(ad);
        ad.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        ad.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
        ad.dwWidth = 2;
        ad.dwHeight = 1;
        ad.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
        ad.ddpfPixelFormat.dwFlags = flags;
        ad.ddpfPixelFormat.dwRGBBitCount = bits;
        ad.ddpfPixelFormat.dwRBitMask = bits == 32 ? 0xFF0000 : 0x0F00;
        ad.ddpfPixelFormat.dwGBitMask = bits == 32 ? 0xFF00 : 0x00F0;
        ad.ddpfPixelFormat.dwBBitMask = bits == 32 ? 0xFF : 0x000F;
        ad.ddpfPixelFormat.dwRGBAlphaBitMask = alpha;
        IDirectDrawSurface7* s = nullptr;
        const HRESULT hr = dd->CreateSurface(&ad, &s, nullptr);
        fill2(s, bits, left, right);
        CHECK(s, "overlay alpha: an alpha surface (%lu bits, alpha 0x%lx): 0x%08lx", bits, alpha, hr);
        return s;
    };
    IDirectDrawSurface7* srcAlpha = alphaSurface(DDPF_RGB | DDPF_ALPHAPIXELS, 32, 0xFF000000, 0xC0000000, 0x40000000);
    IDirectDrawSurface7* destAlpha = alphaSurface(DDPF_RGB | DDPF_ALPHAPIXELS, 16, 0xF000, 0x4000, 0xC000);
    IDirectDrawSurface7* noAlpha = alphaSurface(DDPF_RGB, 32, 0, 0x123456, 0x654321);
    RECT r = {sw / 2 - 100, sh / 2 - 50, sw / 2 + 100, sh / 2 + 50};
    struct Case {
        const char* name;
        DWORD flags, srcConst, destConst;
        float left, right;  // the overlay's weight on each half
        IDirectDrawSurface7* srcSurface = nullptr;  // (lpDDSAlphaSrc instead of the constant)
        IDirectDrawSurface7* destSurface = nullptr;
    };
    const float a40 = 64 / 255.0f, aC0 = 192 / 255.0f, a4 = 4 / 15.0f, a12 = 12 / 15.0f;
    const Case kCases[] = {
        {"no alpha flag", 0, 0, 0, 1, 1},
        {"ALPHASRCCONSTOVERRIDE 0x40", DDOVER_ALPHASRCCONSTOVERRIDE, 0x40, 0, a40, a40},
        {"ALPHASRCCONSTOVERRIDE 0x40 | ALPHASRCNEG", DDOVER_ALPHASRCCONSTOVERRIDE | DDOVER_ALPHASRCNEG, 0x40, 0, 1 - a40, 1 - a40},
        {"ALPHASRC", DDOVER_ALPHASRC, 0, 0, a40, aC0},
        {"ALPHASRC | ALPHASRCNEG", DDOVER_ALPHASRC | DDOVER_ALPHASRCNEG, 0, 0, 1 - a40, 1 - aC0},
        {"ALPHADESTCONSTOVERRIDE 0xc0", DDOVER_ALPHADESTCONSTOVERRIDE, 0, 0xC0, 1 - aC0, 1 - aC0},
        {"ALPHASRC | ALPHADESTCONSTOVERRIDE 0x40 | ALPHADESTNEG", DDOVER_ALPHASRC | DDOVER_ALPHADESTCONSTOVERRIDE | DDOVER_ALPHADESTNEG,
         0, 0x40, a40 * a40, aC0 * a40},
        {"ALPHASRCSURFACEOVERRIDE", DDOVER_ALPHASRCSURFACEOVERRIDE, 0, 0, aC0, a40, srcAlpha},
        {"ALPHASRCSURFACEOVERRIDE | ALPHASRCNEG", DDOVER_ALPHASRCSURFACEOVERRIDE | DDOVER_ALPHASRCNEG, 0, 0, 1 - aC0, 1 - a40, srcAlpha},
        {"ALPHASRCSURFACEOVERRIDE, a surface without alpha", DDOVER_ALPHASRCSURFACEOVERRIDE, 0, 0, 1, 1, noAlpha},
        {"ALPHASRCSURFACEOVERRIDE | ALPHASRC, a surface without alpha", DDOVER_ALPHASRCSURFACEOVERRIDE | DDOVER_ALPHASRC, 0, 0,
         a40, aC0, noAlpha},
        {"ALPHASRCSURFACEOVERRIDE, no surface (0x80)", DDOVER_ALPHASRCSURFACEOVERRIDE, 0x80, 0, 1, 1},
        {"ALPHADESTSURFACEOVERRIDE", DDOVER_ALPHADESTSURFACEOVERRIDE, 0, 0, 1 - a4, 1 - a12, nullptr, destAlpha},
        {"ALPHASRC | ALPHADESTSURFACEOVERRIDE | ALPHADESTNEG", DDOVER_ALPHASRC | DDOVER_ALPHADESTSURFACEOVERRIDE | DDOVER_ALPHADESTNEG,
         0, 0, a40 * a4, aC0 * a12, nullptr, destAlpha}};
    HDC sdc = GetDC(nullptr);
    auto as = [](COLORREF v, float w) {  // white over 0x20, 0x40, 0x60 by w
        const int want[3] = {int(0x20 + (255 - 0x20) * w + 0.5f), int(0x40 + (255 - 0x40) * w + 0.5f),
                             int(0x60 + (255 - 0x60) * w + 0.5f)};
        return abs(int(GetRValue(v)) - want[0]) <= 3 && abs(int(GetGValue(v)) - want[1]) <= 3 &&
               abs(int(GetBValue(v)) - want[2]) <= 3;
    };
    for (const Case& k : kCases) {
        DDOVERLAYFX ofx = {};
        ofx.dwSize = sizeof(ofx);
        ofx.dwAlphaSrcConstBitDepth = ofx.dwAlphaDestConstBitDepth = 8;
        ofx.dwAlphaSrcConst = k.srcConst;
        ofx.dwAlphaDestConst = k.destConst;
        if (k.srcSurface) ofx.lpDDSAlphaSrc = reinterpret_cast<IDirectDrawSurface*>(k.srcSurface);
        if (k.destSurface) ofx.lpDDSAlphaDest = reinterpret_cast<IDirectDrawSurface*>(k.destSurface);
        const HRESULT u = ov->UpdateOverlay(nullptr, prim, &r, DDOVER_SHOW | k.flags, &ofx);
        for (int i = 0; i < 5; i++) {
            Pump();
            Sleep(60);
        }
        WaitShown([&] {
            return as(GetPixel(sdc, sw / 2 - 50, sh / 2) & 0xFFFFFF, k.left) && as(GetPixel(sdc, sw / 2 + 50, sh / 2) & 0xFFFFFF, k.right);
        });
        const COLORREF left = GetPixel(sdc, sw / 2 - 50, sh / 2) & 0xFFFFFF, right = GetPixel(sdc, sw / 2 + 50, sh / 2) & 0xFFFFFF;
        CHECK(u == DD_OK && as(left, k.left) && as(right, k.right),
              "overlay alpha, %s: 0x%08lx; shown %06lx and %06lx (white by %.3f and %.3f over 204060)", k.name, u, DWORD(left),
              DWORD(right), k.left, k.right);
    }
    // What the game writes into an alpha surface shows: the halves swapped.
    for (const bool dest : {false, true}) {
        DDOVERLAYFX ofx = {};
        ofx.dwSize = sizeof(ofx);
        ofx.lpDDSAlphaSrc = reinterpret_cast<IDirectDrawSurface*>(srcAlpha);
        ofx.lpDDSAlphaDest = reinterpret_cast<IDirectDrawSurface*>(destAlpha);
        const DWORD flag = dest ? DDOVER_ALPHADESTSURFACEOVERRIDE : DDOVER_ALPHASRCSURFACEOVERRIDE;
        const HRESULT u = ov->UpdateOverlay(nullptr, prim, &r, DDOVER_SHOW | flag, &ofx);
        for (int i = 0; i < 5; i++) {
            Pump();
            Sleep(60);
        }
        if (dest) fill2(destAlpha, 16, 0xC000, 0x4000);
        else fill2(srcAlpha, 32, 0x40000000, 0xC0000000);
        for (int i = 0; i < 5; i++) {
            Pump();
            Sleep(60);
        }
        const float wl = dest ? 1 - a12 : a40, wr = dest ? 1 - a4 : aC0;
        WaitShown([&] {
            return as(GetPixel(sdc, sw / 2 - 50, sh / 2) & 0xFFFFFF, wl) && as(GetPixel(sdc, sw / 2 + 50, sh / 2) & 0xFFFFFF, wr);
        });
        const COLORREF left = GetPixel(sdc, sw / 2 - 50, sh / 2) & 0xFFFFFF, right = GetPixel(sdc, sw / 2 + 50, sh / 2) & 0xFFFFFF;
        CHECK(u == DD_OK && as(left, wl) && as(right, wr),
              "overlay alpha, %s: its alpha surface written to while shown: 0x%08lx; shown %06lx and %06lx (white by %.3f and "
              "%.3f over 204060)",
              dest ? "ALPHADESTSURFACEOVERRIDE" : "ALPHASRCSURFACEOVERRIDE", u, DWORD(left), DWORD(right), wl, wr);
    }
    // Edge blending: the left half the source key (green), the right half white with alpha 0xc0.
    d = {};
    d.dwSize = sizeof(d);
    if (SUCCEEDED(ov->Lock(nullptr, &d, DDLOCK_WAIT, nullptr))) {
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 16; x++)
                reinterpret_cast<DWORD*>(static_cast<BYTE*>(d.lpSurface) + y * d.lPitch)[x] = (x < 8 ? 0x0000FF00u : 0xC0FFFFFFu);
        ov->Unlock(nullptr);
    }
    struct EdgeCase {
        const char* name;
        DWORD flags, bits, edge;
        float edgeWeight, inside;  // the overlay's weight in the column beside the key, and further in
    };
    const EdgeCase kEdges[] = {
        {"KEYSRCOVERRIDE", DDOVER_KEYSRCOVERRIDE, 8, 0x40, 1, 1},
        {"KEYSRCOVERRIDE | ALPHAEDGEBLEND 0x40", DDOVER_KEYSRCOVERRIDE | DDOVER_ALPHAEDGEBLEND, 8, 0x40, a40, 1},
        {"KEYSRCOVERRIDE | ALPHAEDGEBLEND 0x40 | ALPHASRC", DDOVER_KEYSRCOVERRIDE | DDOVER_ALPHAEDGEBLEND | DDOVER_ALPHASRC, 8, 0x40,
         a40, aC0},
        {"KEYSRCOVERRIDE | ALPHAEDGEBLEND 4 (4 bits)", DDOVER_KEYSRCOVERRIDE | DDOVER_ALPHAEDGEBLEND, 4, 4, a4, 1}};
    for (const EdgeCase& k : kEdges) {
        DDOVERLAYFX ofx = {};
        ofx.dwSize = sizeof(ofx);
        ofx.dckSrcColorkey.dwColorSpaceLowValue = ofx.dckSrcColorkey.dwColorSpaceHighValue = 0x0000FF00;
        ofx.dwAlphaEdgeBlendBitDepth = k.bits;
        ofx.dwAlphaEdgeBlend = k.edge;
        const HRESULT u = ov->UpdateOverlay(nullptr, prim, &r, DDOVER_SHOW | k.flags, &ofx);
        for (int i = 0; i < 5; i++) {
            Pump();
            Sleep(60);
        }
        // (The overlay's columns 4, 8 and 12: 200 pixels of the screen for its 16.)
        WaitShown([&] {
            return as(GetPixel(sdc, sw / 2 - 50, sh / 2) & 0xFFFFFF, 0) && as(GetPixel(sdc, sw / 2 + 6, sh / 2) & 0xFFFFFF, k.edgeWeight) &&
                   as(GetPixel(sdc, sw / 2 + 50, sh / 2) & 0xFFFFFF, k.inside);
        });
        const COLORREF keyed = GetPixel(sdc, sw / 2 - 50, sh / 2) & 0xFFFFFF, edge = GetPixel(sdc, sw / 2 + 6, sh / 2) & 0xFFFFFF,
                       inside = GetPixel(sdc, sw / 2 + 50, sh / 2) & 0xFFFFFF;
        CHECK(u == DD_OK && as(keyed, 0) && as(edge, k.edgeWeight) && as(inside, k.inside),
              "overlay alpha, %s: 0x%08lx; shown %06lx where keyed, %06lx beside it and %06lx further (white by 0, %.3f and %.3f "
              "over 204060)",
              k.name, u, DWORD(keyed), DWORD(edge), DWORD(inside), k.edgeWeight, k.inside);
    }
    ReleaseDC(nullptr, sdc);
    for (IDirectDrawSurface7* s : {srcAlpha, destAlpha, noAlpha})
        if (s) s->Release();
    ov->UpdateOverlay(nullptr, prim, nullptr, DDOVER_HIDE, nullptr);
    ov->Release();
    prim->Release();
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    dd->Release();
    DestroyWindow(hwnd);
    return 0;
}


int RunOverlay() {
    const int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    HWND hwnd = MakeWindow(WS_POPUP, sw, sh);
    IDirectDraw7* dd = nullptr;
    DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    DDCAPS hal = {}, hel = {};
    hal.dwSize = hel.dwSize = sizeof(DDCAPS);
    dd->GetCaps(&hal, nullptr);
    CHECK((hal.dwCaps & DDCAPS_OVERLAY) && (hal.dwCKeyCaps & DDCKEYCAPS_DESTOVERLAY), "overlay: offered to a windowed program");
    dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    CHECK(SUCCEEDED(dd->SetDisplayMode(sw, sh, 32, 0, 0)), "overlay: exclusive at %dx%dx32", sw, sh);
    hal = {};
    hal.dwSize = sizeof(DDCAPS);
    dd->GetCaps(&hal, &hel);
    CHECK((hal.dwCaps & DDCAPS_OVERLAY) && (hal.dwCKeyCaps & DDCKEYCAPS_DESTOVERLAY) && (hal.ddsCaps.dwCaps & DDSCAPS_OVERLAY) &&
              !(hel.dwCaps & DDCAPS_OVERLAY),
          "overlay: caps 0x%08lx, key caps 0x%08lx, emulation layer 0x%08lx", hal.dwCaps, hal.dwCKeyCaps, hel.dwCaps);
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7* prim = nullptr;
    dd->CreateSurface(&d, &prim, nullptr);
    if (!prim) return 1;
    DDBLTFX fx = {};
    fx.dwSize = sizeof(fx);
    RECT all = {0, 0, 320, 240}, keyArea = {40, 40, 160, 160};
    fx.dwFillColor = 0x000040;
    prim->Blt(&all, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    fx.dwFillColor = 0xFF00FF;
    prim->Blt(&keyArea, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    DDCOLORKEY key = {0xFF00FF, 0xFF00FF};
    CHECK(prim->SetColorKey(DDCKEY_DESTOVERLAY, &key) == DD_OK, "overlay: destination key on the primary");
    IDirectDrawSurface7* plain = Make32(dd, 8, 8);
    CHECK(plain->SetColorKey(DDCKEY_DESTOVERLAY, &key) == DDERR_NOTAOVERLAYSURFACE, "overlay: no destination key on an offscreen surface");

    // A: YUY2 32x32, left half white, right half black.
    IDirectDrawSurface7* a = MakeOverlay(dd, 32, 32, MAKEFOURCC('Y', 'U', 'Y', '2'));
    // B: R5G6B5 16x16, red with a green 8x8 middle (its source key).
    IDirectDrawSurface7* b = MakeOverlay(dd, 16, 16, 0);
    if (!a || !b) return 1;
    d = {};
    d.dwSize = sizeof(d);
    a->Lock(nullptr, &d, DDLOCK_WAIT, nullptr);
    CHECK(d.ddsCaps.dwCaps == (DDSCAPS_OVERLAY | DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM), "overlay: caps 0x%08lx", d.ddsCaps.dwCaps);
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 16; x++)
            reinterpret_cast<DWORD*>(static_cast<BYTE*>(d.lpSurface) + y * d.lPitch)[x] = x < 8 ? 0x80EB80EB : 0x80108010;
    a->Unlock(nullptr);
    d = {};
    d.dwSize = sizeof(d);
    b->Lock(nullptr, &d, DDLOCK_WAIT, nullptr);
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++)
            reinterpret_cast<WORD*>(static_cast<BYTE*>(d.lpSurface) + y * d.lPitch)[x] =
                (x >= 4 && x < 12 && y >= 4 && y < 12) ? 0x07E0 : 0xF800;
    b->Unlock(nullptr);
    DDCOLORKEY green = {0x07E0, 0x07E0};
    CHECK(b->SetColorKey(DDCKEY_SRCOVERLAY, &green) == DD_OK, "overlay: source key");

    LONG x = -1, y = -1;
    CHECK(a->GetOverlayPosition(&x, &y) == DDERR_OVERLAYNOTVISIBLE && x == 0 && y == 0, "overlay: hidden, no position");
    CHECK(plain->UpdateOverlay(nullptr, prim, nullptr, DDOVER_SHOW, nullptr) == DDERR_NOTAOVERLAYSURFACE, "overlay: not an overlay");
    RECT r = {20, 20, 180, 180};
    CHECK(a->UpdateOverlay(nullptr, prim, &r, DDOVER_SHOW | DDOVER_KEYSRC, nullptr) == DDERR_INVALIDPARAMS,
          "overlay: DDOVER_KEYSRC without a source key");
    CHECK(a->UpdateOverlay(nullptr, prim, &r, DDOVER_SHOW | DDOVER_AUTOFLIP, nullptr) == DDERR_INVALIDPARAMS, "overlay: no autoflip");
    RECT bad = {300, 0, 200, 10};
    CHECK(a->UpdateOverlay(nullptr, prim, &bad, DDOVER_SHOW, nullptr) == DDERR_INVALIDRECT, "overlay: bad rectangle");
    CHECK(a->UpdateOverlay(nullptr, prim, &r, DDOVER_SHOW | DDOVER_KEYDEST, nullptr) == DD_OK, "overlay: A shown behind the destination key");
    RECT rb = {200, 40, 264, 104};
    CHECK(b->UpdateOverlay(nullptr, prim, &rb, DDOVER_SHOW | DDOVER_KEYSRC, nullptr) == DD_OK, "overlay: B shown with its source key");
    CHECK(a->GetOverlayPosition(&x, &y) == DD_OK && x == 20 && y == 20, "overlay: position %ld,%ld", x, y);
    CHECK(a->SetOverlayPosition(100000, 0) == DDERR_INVALIDPOSITION, "overlay: position off the screen");
    CHECK(a->SetOverlayPosition(10, 10) == DD_OK && a->GetOverlayPosition(&x, &y) == DD_OK && x == 10 && y == 10,
          "overlay: moved to %ld,%ld", x, y);
    a->SetOverlayPosition(20, 20);
    DDSCAPS2 caps = {};
    a->GetCaps(&caps);
    CHECK(caps.dwCaps & DDSCAPS_VISIBLE, "overlay: shown, DDSCAPS_VISIBLE");
    hal = {};
    hal.dwSize = sizeof(hal);
    dd->GetCaps(&hal, nullptr);
    CHECK(hal.dwCurrVisibleOverlays == 2, "overlay: %lu visible", hal.dwCurrVisibleOverlays);

    // Z-order: the newer in front; then A sent to the front.
    std::vector<IDirectDrawSurface7*> z;
    a->EnumOverlayZOrders(1 /* DDENUMOVERLAYZ_FRONTTOBACK */, &z, ListZ);
    CHECK(z.size() == 2 && z[0] == b && z[1] == a, "overlay: z-order B, A");
    CHECK(a->UpdateOverlayZOrder(0 /* DDOVERZ_SENDTOFRONT */, nullptr) == DD_OK, "overlay: A to the front");
    z.clear();
    b->EnumOverlayZOrders(0 /* DDENUMOVERLAYZ_BACKTOFRONT */, &z, ListZ);
    CHECK(z.size() == 2 && z[0] == b && z[1] == a, "overlay: back to front B, A");

    // On the screen.
    for (int i = 0; i < 10; i++) {
        Pump();
        Sleep(100);
    }
    HDC sdc = GetDC(nullptr);
    auto px = [&](int sx, int sy) { return GetPixel(sdc, sx, sy) & 0xFFFFFF; };
    const COLORREF blue = RGB(0, 0, 0x40), white = RGB(255, 255, 255), black = RGB(0, 0, 0), red = RGB(255, 0, 0);
    CHECK(px(30, 30) == blue, "overlay: outside the key, the primary (%06lx)", px(30, 30));
    CHECK(px(60, 100) == white, "overlay: A's left half in the key (%06lx)", px(60, 100));
    CHECK(px(150, 100) == black, "overlay: A's right half in the key (%06lx)", px(150, 100));
    CHECK(px(170, 100) == blue, "overlay: past the key, the primary (%06lx)", px(170, 100));
    CHECK(px(210, 50) == red, "overlay: B (%06lx)", px(210, 50));
    CHECK(px(232, 72) == blue, "overlay: B's keyed middle shows the primary (%06lx)", px(232, 72));
    // Mirrored left to right: A's black half on the left.
    DDOVERLAYFX ofx = {};
    ofx.dwSize = sizeof(ofx);
    ofx.dwDDFX = DDOVERFX_MIRRORLEFTRIGHT;
    CHECK(a->UpdateOverlay(nullptr, prim, &r, DDOVER_SHOW | DDOVER_KEYDEST | DDOVER_DDFX, &ofx) == DD_OK, "overlay: A mirrored");
    for (int i = 0; i < 5; i++) {
        Pump();
        Sleep(100);
    }
    CHECK(px(60, 100) == black && px(150, 100) == white, "overlay: mirrored (%06lx %06lx)", px(60, 100), px(150, 100));
    // A blit into a visible overlay shows.
    fx.dwFillColor = 0xFFE0;  // yellow
    b->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    for (int i = 0; i < 5; i++) {
        Pump();
        Sleep(100);
    }
    CHECK(px(210, 50) == RGB(255, 255, 0) && px(232, 72) == RGB(255, 255, 0), "overlay: B filled (%06lx %06lx)", px(210, 50),
          px(232, 72));
    CHECK(a->UpdateOverlay(nullptr, a, nullptr, DDOVER_SHOW, nullptr) == DDERR_INVALIDSURFACETYPE, "overlay: not on an overlay");
    CHECK(a->UpdateOverlay(nullptr, prim, nullptr, DDOVER_HIDE, nullptr) == DD_OK, "overlay: A hidden");
    for (int i = 0; i < 5; i++) {
        Pump();
        Sleep(100);
    }
    CHECK(px(60, 100) == RGB(255, 0, 255), "overlay: hidden, the key colour (%06lx)", px(60, 100));
    CHECK(a->GetOverlayPosition(&x, &y) == DDERR_OVERLAYNOTVISIBLE, "overlay: hidden again");
    ReleaseDC(nullptr, sdc);

    // A flip chain of overlays; DDFLIP_EVEN/ODD only for those.
    IDirectDrawSurface7* chain = MakeOverlay(dd, 16, 16, 0, DDSCAPS_FLIP | DDSCAPS_COMPLEX, 1);
    if (chain) {
        CHECK(chain->Flip(nullptr, DDFLIP_WAIT) == DD_OK, "overlay: flip chain flips");
        CHECK(chain->Flip(nullptr, DDFLIP_EVEN) == DD_OK, "overlay: DDFLIP_EVEN");
        chain->Release();
    }
    // System memory: no overlays (ddraw.dll's answer).
    IDirectDrawSurface7* sys = nullptr;
    d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    d.dwWidth = d.dwHeight = 16;
    d.ddsCaps.dwCaps = DDSCAPS_OVERLAY | DDSCAPS_SYSTEMMEMORY;
    CHECK(dd->CreateSurface(&d, &sys, nullptr) == DDERR_NOOVERLAYHW, "overlay: none in system memory");

    // The primary released first: the visible overlay still holds it, as in ddraw.dll.
    prim->Release();
    b->Release();
    a->Release();
    plain->Release();
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    dd->Release();
    DestroyWindow(hwnd);
    return 0;
}
