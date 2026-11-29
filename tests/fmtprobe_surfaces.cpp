// fmtprobe: emulation-only objects, more blits and surfaces, Z buffers, key ranges,
// overlays, video ports.
#include "fmtprobe2.h"

// An emulation-only object: made first in its process, then beside an ordinary one.
void EmulationOnly() {
    P("\nDDCREATE_EMULATIONONLY and DDCREATE_HARDWAREONLY objects:\n");
    if (!g_createEx) return;
    GUID* const emuGuid = reinterpret_cast<GUID*>(DDCREATE_EMULATIONONLY);
    IDirectDraw7* emu = nullptr;
    HRESULT hr = g_createEx(emuGuid, reinterpret_cast<void**>(&emu), IID_IDirectDraw7, nullptr);
    P("  emulation-only, the first object of the process: 0x%08lx\n", hr);
    if (emu) {
        P("    SetCooperativeLevel(NORMAL): 0x%08lx\n", emu->SetCooperativeLevel(nullptr, DDSCL_NORMAL));
        DDCAPS drv = {}, hel = {};
        drv.dwSize = hel.dwSize = sizeof(DDCAPS);
        hr = emu->GetCaps(&drv, &hel);
        P("    GetCaps 0x%08lx: driver caps 0x%lx caps2 0x%lx Z depths 0x%lx; emulation caps 0x%lx caps2 0x%lx Z depths 0x%lx\n", hr, drv.dwCaps,
          drv.dwCaps2, drv.dwZBufferBitDepths, hel.dwCaps, hel.dwCaps2, hel.dwZBufferBitDepths);
        IDirect3D7* d3d = nullptr;
        hr = emu->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
        P("    IDirect3D7 from it: 0x%08lx\n", hr);
        if (d3d) {
            P("    its devices:\n");
            d3d->EnumDevices(DeviceCb7, nullptr);
            d3d->Release();
        }
        HRESULT vh = E_FAIL, sh = E_FAIL;
        IDirectDrawSurface7* v = Make(emu, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY, 16, 16, nullptr, &vh);
        IDirectDrawSurface7* s = Make(emu, DDSCAPS_OFFSCREENPLAIN, 16, 16, nullptr, &sh);
        DDSURFACEDESC2 sd = {};
        sd.dwSize = sizeof(sd);
        if (s) s->GetSurfaceDesc(&sd);
        P("    a video-memory surface: 0x%08lx; one with no memory type: 0x%08lx (caps 0x%lx)\n", vh, sh, sd.ddsCaps.dwCaps);
        if (v) v->Release();
        if (s) s->Release();
    }
    IDirectDraw7* plain = nullptr;
    hr = g_createEx(nullptr, reinterpret_cast<void**>(&plain), IID_IDirectDraw7, nullptr);
    P("  an ordinary object %s: 0x%08lx\n", emu ? "beside it" : "after that", hr);
    if (emu) emu->Release();
    emu = nullptr;
    hr = g_createEx(emuGuid, reinterpret_cast<void**>(&emu), IID_IDirectDraw7, nullptr);
    P("  emulation-only while an ordinary object exists: 0x%08lx\n", hr);
    if (emu) emu->Release();
    IDirectDraw* emu1 = nullptr;
    hr = DirectDrawCreate(emuGuid, &emu1, nullptr);
    P("  the same through DirectDrawCreate: 0x%08lx\n", hr);
    if (emu1) emu1->Release();
    if (plain) plain->Release();
    emu1 = nullptr;
    hr = DirectDrawCreate(emuGuid, &emu1, nullptr);
    P("  through DirectDrawCreate with no other object left: 0x%08lx\n", hr);
    if (emu1) emu1->Release();
    IDirectDraw7* hard = nullptr;
    hr = g_createEx(reinterpret_cast<GUID*>(DDCREATE_HARDWAREONLY), reinterpret_cast<void**>(&hard), IID_IDirectDraw7, nullptr);
    P("  hardware-only: 0x%08lx\n", hr);
    if (hard) hard->Release();
}

// Shrinks by whole and other factors, and BltFast with both colour-key flags and keys set.
void MoreBlits(IDirectDraw7* dd) {
    P("\nMore blits between 32-bit system-memory surfaces:\n");
    const DWORD kMem = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    static const int kShrink[][2] = {{8, 4}, {6, 3}, {9, 3}, {12, 4}, {8, 2}, {10, 5}, {6, 2}, {16, 4}, {16, 8}, {12, 3}, {15, 5},
                                     {7, 3}, {5, 2}, {16, 6}, {11, 4}, {13, 5}, {16, 7}, {10, 3}, {10, 4}, {16, 3}, {2, 1}, {3, 1},
                                     {4, 1}, {5, 1}, {7, 5}, {9, 7}, {16, 15}, {16, 9}, {6, 4}, {6, 5}, {32, 5}, {32, 12}};
    for (const auto& c : kShrink) {
        IDirectDrawSurface7* src = Make(dd, kMem, c[0], 1, &kX888);
        IDirectDrawSurface7* dst = Make(dd, kMem, c[1], 1, &kX888);
        IDirectDrawSurface7* srcV = Make(dd, kMem, 1, c[0], &kX888);
        IDirectDrawSurface7* dstV = Make(dd, kMem, 1, c[1], &kX888);
        if (src && dst && srcV && dstV) {
            Put(src, Count(c[0]), c[0]);
            Put(srcV, Count(c[0]), 1);
            const HRESULT h = dst->Blt(nullptr, src, nullptr, DDBLT_WAIT, nullptr);
            P("  %d to %d across (0x%08lx):%s\n", c[0], c[1], h, Row(dst, c[1], 1));
            const HRESULT v = dstV->Blt(nullptr, srcV, nullptr, DDBLT_WAIT, nullptr);
            P("  %d to %d down (0x%08lx):%s\n", c[0], c[1], v, Row(dstV, 1, c[1]));
        }
        if (src) src->Release();
        if (dst) dst->Release();
        if (srcV) srcV->Release();
        if (dstV) dstV->Release();
    }
    {  // Shrinks through a clip list (pixels 2-3 and 6-8 of the destination's 8).
        IDirectDrawSurface7* src = Make(dd, kMem, 32, 1, &kX888);
        IDirectDrawSurface7* dst = Make(dd, kMem, 8, 1, &kX888);
        IDirectDrawClipper* clip = nullptr;
        dd->CreateClipper(0, &clip, nullptr);
        if (src && dst && clip) {
            struct {
                RGNDATAHEADER h;
                RECT r[2];
            } rgn = {};
            rgn.h.dwSize = sizeof(RGNDATAHEADER);
            rgn.h.iType = RDH_RECTANGLES;
            rgn.h.nCount = 2;
            rgn.h.nRgnSize = sizeof(rgn.r);
            rgn.h.rcBound = {1, 0, 8, 1};
            rgn.r[0] = {1, 0, 3, 1};
            rgn.r[1] = {5, 0, 8, 1};
            clip->SetClipList(reinterpret_cast<RGNDATA*>(&rgn), 0);
            dst->SetClipper(clip);
            Put(src, Count(32), 32);
            for (int w : {16, 24, 32, 12, 9}) {
                RECT sr = {0, 0, w, 1};
                Put(dst, Zero(8), 8);
                const HRESULT hr = dst->Blt(nullptr, src, &sr, DDBLT_WAIT, nullptr);
                P("  %d to 8 across, clipped to pixels 2-3 and 6-8 (0x%08lx):%s\n", w, hr, Row(dst, 8, 1));
            }
            dst->SetClipper(nullptr);
        }
        if (clip) clip->Release();
        if (src) src->Release();
        if (dst) dst->Release();
    }
    {  // BltFast's colour-key flags, with the source's key on pixel value 2 and the destination's on 7.
        IDirectDrawSurface7* src = Make(dd, kMem, 4, 1, &kX888);
        IDirectDrawSurface7* dst = Make(dd, kMem, 4, 1, &kX888);
        if (src && dst) {
            DDCOLORKEY two = {2, 2}, seven = {7, 7};
            const HRESULT ks = src->SetColorKey(DDCKEY_SRCBLT, &two), kd = dst->SetColorKey(DDCKEY_DESTBLT, &seven);
            P("  with a source key on 2 (0x%08lx) and a destination key on 7 (0x%08lx), onto 7 7 9 9:\n", ks, kd);
            Put(src, Count(4), 4);
            Pixels base = Zero(4);
            base.v[0] = base.v[1] = 7;
            base.v[2] = base.v[3] = 9;
            for (DWORD trans : {DWORD(0), DWORD(1), DWORD(2), DWORD(3)}) {
                Put(dst, base, 4);
                const HRESULT hr = dst->BltFast(0, 0, src, nullptr, trans | DDBLTFAST_WAIT);
                P("    BltFast with dwTrans %lu: 0x%08lx:%s\n", trans, hr, Row(dst, 4, 1));
            }
            for (DWORD flags : {DWORD(DDBLT_KEYSRC), DWORD(DDBLT_KEYDEST), DWORD(DDBLT_KEYSRC | DDBLT_KEYDEST)}) {
                Put(dst, base, 4);
                const HRESULT hr = dst->Blt(nullptr, src, nullptr, flags | DDBLT_WAIT, nullptr);
                P("    Blt with flags 0x%lx: 0x%08lx:%s\n", flags, hr, Row(dst, 4, 1));
            }
        }
        if (src) src->Release();
        if (dst) dst->Release();
    }
}

// TestCooperativeLevel out of exclusive mode: which display mode an object takes as its own.
void ExpectedMode() {
    P("\nTestCooperativeLevel and the display mode (a new object for each sequence; the desktop's mode is put back after each):\n");
    if (!g_createEx) return;
    WNDCLASSA wc = {};
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "fmtprobe mode window";
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "fmtprobe", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, nullptr, nullptr, wc.hInstance, nullptr);
    Pump(200);
    DEVMODEA desk = {};
    desk.dmSize = sizeof(desk);
    EnumDisplaySettingsA(nullptr, ENUM_CURRENT_SETTINGS, &desk);
    const DWORD dw = desk.dmPelsWidth, dh = desk.dmPelsHeight, dbpp = desk.dmBitsPerPel;
    P("  the desktop: %lux%lu, %lu bits\n", dw, dh, dbpp);
    enum Step { kEnd, kExclusive, kNormal, kSet640, kSet800, kSetDesktop, kRestore, kOther640, kOtherRestore, kOtherRelease };
    static const char* const kStepNames[] = {"", "SetCooperativeLevel(EXCLUSIVE | FULLSCREEN)", "SetCooperativeLevel(NORMAL)",
                                             "SetDisplayMode(640, 480, 16)", "SetDisplayMode(800, 600, 16)",
                                             "SetDisplayMode(the desktop's mode)", "RestoreDisplayMode",
                                             "a second object's SetDisplayMode(640, 480, 16)", "the second object's RestoreDisplayMode",
                                             "the second object released"};
    static const Step kRuns[][8] = {
        {kSet640, kRestore, kSet640, kSetDesktop, kRestore, kEnd},
        {kSetDesktop, kRestore, kEnd},
        {kExclusive, kNormal, kEnd},
        {kExclusive, kSetDesktop, kNormal, kEnd},
        {kExclusive, kSet640, kNormal, kSet640, kRestore, kEnd},
        {kExclusive, kSet640, kRestore, kNormal, kSetDesktop, kEnd},
        {kExclusive, kSet640, kSet800, kRestore, kSet640, kNormal, kEnd},
        {kOther640, kOtherRestore, kOtherRelease, kEnd},
        {kOther640, kSet640, kOtherRestore, kOtherRelease, kEnd},
        {kSet640, kOther640, kOtherRestore, kOtherRelease, kEnd},
    };
    for (const auto& run : kRuns) {
        IDirectDraw7* dd = NewDD7();
        IDirectDraw7* other = nullptr;
        if (!dd) break;
        HRESULT hr = dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
        P("  new, SetCooperativeLevel(NORMAL) 0x%08lx: TestCooperativeLevel 0x%08lx\n", hr, dd->TestCooperativeLevel());
        for (int i = 0; run[i] != kEnd; i++) {
            if (!other && run[i] >= kOther640) {
                other = NewDD7();
                if (other) other->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
            }
            switch (run[i]) {
            case kExclusive: hr = dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN); break;
            case kNormal: hr = dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL); break;
            case kSet640: hr = dd->SetDisplayMode(640, 480, 16, 0, 0); break;
            case kSet800: hr = dd->SetDisplayMode(800, 600, 16, 0, 0); break;
            case kSetDesktop: hr = dd->SetDisplayMode(dw, dh, dbpp, 0, 0); break;
            case kRestore: hr = dd->RestoreDisplayMode(); break;
            case kOther640: hr = other ? other->SetDisplayMode(640, 480, 16, 0, 0) : E_FAIL; break;
            case kOtherRestore: hr = other ? other->RestoreDisplayMode() : E_FAIL; break;
            case kOtherRelease:
                hr = other ? HRESULT(other->Release()) : E_FAIL;
                other = nullptr;
                break;
            default: break;
            }
            Pump(300);
            DDSURFACEDESC2 m = {};
            m.dwSize = sizeof(m);
            dd->GetDisplayMode(&m);
            P("    %s: 0x%08lx; TestCooperativeLevel 0x%08lx; mode %lux%lu, %lu bits\n", kStepNames[run[i]], hr, dd->TestCooperativeLevel(),
              m.dwWidth, m.dwHeight, m.ddpfPixelFormat.dwRGBBitCount);
        }
        if (other) other->Release();
        dd->Release();
        ChangeDisplaySettingsA(nullptr, 0);
        Pump(300);
    }
    DestroyWindow(hwnd);
}

// EnumSurfaces: which interface comes back, in which order, for which surfaces.
struct Listed {
    void* iface[16];
    DWORD w[16];
    int n;
};
static HRESULT WINAPI ListCb(IDirectDrawSurface* s, DDSURFACEDESC* d, void* ctx) {
    Listed* l = static_cast<Listed*>(ctx);
    if (l->n < 16) {
        l->iface[l->n] = s;
        l->w[l->n++] = d ? d->dwWidth : 0;
    }
    if (s) s->Release();
    return DDENUMRET_OK;
}
static HRESULT WINAPI ListCb7(IDirectDrawSurface7* s, DDSURFACEDESC2* d, void* ctx) {
    Listed* l = static_cast<Listed*>(ctx);
    if (l->n < 16) {
        l->iface[l->n] = s;
        l->w[l->n++] = d ? d->dwWidth : 0;
    }
    if (s) s->Release();
    return DDENUMRET_OK;
}

void MoreSurfaces(IDirectDraw7* dd7, IDirectDraw* dd1) {
    P("\nEnumSurfaces (DOESEXIST | ALL), each entry as the surface's width and which of its interfaces came:\n");
    const DWORD kAll = DDENUMSURFACES_DOESEXIST | DDENUMSURFACES_ALL;
    {
        auto make = [&](DWORD w) {
            DDSURFACEDESC d = {};
            d.dwSize = sizeof(d);
            d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
            d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
            d.dwWidth = w;
            d.dwHeight = 8;
            IDirectDrawSurface* s = nullptr;
            dd1->CreateSurface(&d, &s, nullptr);
            return s;
        };
        IDirectDrawSurface* a = make(11);
        IDirectDrawSurface* b = make(22);
        IDirectDrawSurface2* a2 = nullptr;
        IDirectDrawSurface3* a3 = nullptr;
        IDirectDrawSurface4* b4 = nullptr;
        auto list = [&](const char* when) {
            Listed l = {};
            const HRESULT hr = dd1->EnumSurfaces(kAll, nullptr, &l, ListCb);
            P("  IDirectDraw, %s (0x%08lx):", when, hr);
            for (int i = 0; i < l.n; i++) {
                const void* p = l.iface[i];
                P(" %lu:%s", l.w[i], p == a || p == b ? "v1" : p == a2 ? "v2" : p == a3 ? "v3" : p == b4 ? "v4" : "another pointer");
            }
            P("\n");
        };
        if (a && b) {
            list("surfaces 11 and 22 made in that order");
            a->QueryInterface(IID_IDirectDrawSurface2, reinterpret_cast<void**>(&a2));
            list("11 asked for IDirectDrawSurface2");
            b->QueryInterface(IID_IDirectDrawSurface4, reinterpret_cast<void**>(&b4));
            list("22 asked for IDirectDrawSurface4");
            a->QueryInterface(IID_IDirectDrawSurface3, reinterpret_cast<void**>(&a3));
            list("11 asked for IDirectDrawSurface3");
            if (a2) {
                a2->AddRef();
                list("11's IDirectDrawSurface2 referenced once more");
                a2->Release();
            }
            const ULONG left = a->Release();
            a = nullptr;
            P("  11's IDirectDrawSurface released: %lu left\n", left);
            list("after that");
            if (a2) a2->Release();
            a2 = nullptr;
            list("11's IDirectDrawSurface2 released");
        }
        if (a3) a3->Release();
        if (a2) a2->Release();
        if (a) a->Release();
        if (b4) b4->Release();
        if (b) b->Release();
        // A flip chain's and a mipmap's members.
        DDSURFACEDESC d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_MIPMAPCOUNT;
        d.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_MIPMAP | DDSCAPS_COMPLEX | DDSCAPS_SYSTEMMEMORY;
        d.dwWidth = d.dwHeight = 32;
        d.dwMipMapCount = 3;
        IDirectDrawSurface* mip = nullptr;
        const HRESULT mh = dd1->CreateSurface(&d, &mip, nullptr);
        Listed l = {};
        const HRESULT eh = dd1->EnumSurfaces(kAll, nullptr, &l, ListCb);
        P("  IDirectDraw, a mipmap of 3 levels (0x%08lx) alone (0x%08lx):", mh, eh);
        for (int i = 0; i < l.n; i++) P(" %lu%s", l.w[i], l.iface[i] == mip ? ":the top level" : "");
        P("\n");
        if (mip) {
            DDSCAPS caps = {DDSCAPS_MIPMAP};
            IDirectDrawSurface* level = nullptr;
            mip->GetAttachedSurface(&caps, &level);
            l = {};
            dd1->EnumSurfaces(kAll, nullptr, &l, ListCb);
            P("  its second level fetched:");
            for (int i = 0; i < l.n; i++) P(" %lu%s", l.w[i], l.iface[i] == mip ? ":the top level" : l.iface[i] == level ? ":the one fetched" : "");
            P("\n");
            if (level) level->Release();
            mip->Release();
        }
    }
    {
        IDirectDrawSurface7* a = Make(dd7, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 33, 8);
        IDirectDrawSurface7* b = Make(dd7, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 44, 8);
        IDirectDrawSurface4* a4 = nullptr;
        IDirectDrawSurface* a1 = nullptr;
        auto list = [&](const char* when) {
            Listed l = {};
            const HRESULT hr = dd7->EnumSurfaces(kAll, nullptr, &l, ListCb7);
            P("  IDirectDraw7, %s (0x%08lx):", when, hr);
            for (int i = 0; i < l.n; i++) {
                const void* p = l.iface[i];
                P(" %lu:%s", l.w[i], p == a || p == b ? "v7" : p == a4 ? "v4" : p == a1 ? "v1" : "another pointer");
            }
            P("\n");
        };
        if (a && b) {
            list("surfaces 33 and 44 made in that order");
            a->QueryInterface(IID_IDirectDrawSurface4, reinterpret_cast<void**>(&a4));
            a->QueryInterface(IID_IDirectDrawSurface, reinterpret_cast<void**>(&a1));
            list("33 asked for IDirectDrawSurface4 and IDirectDrawSurface");
        }
        if (a1) a1->Release();
        if (a4) a4->Release();
        if (a) a->Release();
        if (b) b->Release();
    }

    P("\nSetLOD and GetLOD on managed textures:\n");
    for (DWORD levels : {DWORD(1), DWORD(3), DWORD(6)}) {
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | (levels > 1 ? DDSD_MIPMAPCOUNT : 0);
        d.ddsCaps.dwCaps = DDSCAPS_TEXTURE | (levels > 1 ? DDSCAPS_MIPMAP | DDSCAPS_COMPLEX : 0);
        d.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
        d.dwWidth = d.dwHeight = 32;
        d.dwMipMapCount = levels > 1 ? levels : 0;
        IDirectDrawSurface7* t = nullptr;
        const HRESULT hr = dd7->CreateSurface(&d, &t, nullptr);
        P("  %lu level%s (0x%08lx):", levels, levels > 1 ? "s" : "", hr);
        if (t) {
            for (DWORD lod : {DWORD(0), DWORD(1), DWORD(2), DWORD(3), DWORD(5), DWORD(6), DWORD(100)}) {
                DWORD got = 0xBAD;
                const HRESULT sh = t->SetLOD(lod), gh = t->GetLOD(&got);
                P(" SetLOD(%lu) 0x%08lx, GetLOD 0x%08lx (%lu);", lod, sh, gh, got);
            }
            t->Release();
        }
        P("\n");
    }

    P("\nSurface sizes, Z buffers through DDSD_ZBUFFERBITDEPTH, palettes:\n");
    static const int kSizes[][2] = {{65535, 1}, {65536, 1}, {1, 65535}, {1, 65536}, {32768, 1}, {0, 1}};
    for (const auto& s : kSizes) {
        HRESULT sh = E_FAIL, vh = E_FAIL;
        IDirectDrawSurface7* sys = Make(dd7, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, s[0], s[1], nullptr, &sh);
        IDirectDrawSurface7* vid = Make(dd7, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY, s[0], s[1], nullptr, &vh);
        P("  %dx%d: system memory 0x%08lx, video memory 0x%08lx\n", s[0], s[1], sh, vh);
        if (sys) sys->Release();
        if (vid) vid->Release();
    }
    for (DWORD depth : {DWORD(8), DWORD(15), DWORD(16), DWORD(24), DWORD(32)}) {
        P("  IDirectDraw, a Z buffer of %lu bits by DDSD_ZBUFFERBITDEPTH:", depth);
        for (DWORD mem : {DWORD(DDSCAPS_SYSTEMMEMORY), DWORD(DDSCAPS_VIDEOMEMORY), DWORD(0)}) {
            DDSURFACEDESC d = {};
            d.dwSize = sizeof(d);
            d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_ZBUFFERBITDEPTH;
            d.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | mem;
            d.dwWidth = d.dwHeight = 64;
            d.dwZBufferBitDepth = depth;
            IDirectDrawSurface* z = nullptr;
            const HRESULT hr = dd1->CreateSurface(&d, &z, nullptr);
            DDSURFACEDESC got = {};
            got.dwSize = sizeof(got);
            if (z) z->GetSurfaceDesc(&got);
            P(" %s 0x%08lx (caps 0x%lx, pitch %ld, %lu bits);", mem == DDSCAPS_SYSTEMMEMORY ? "system" : mem ? "video" : "no memory type", hr,
              got.ddsCaps.dwCaps, got.lPitch, got.dwZBufferBitDepth);
            if (z) z->Release();
        }
        P("\n");
    }
    static const DWORD kPalFlags[] = {DDPCAPS_8BIT | DDPCAPS_PRIMARYSURFACE, DDPCAPS_8BIT | DDPCAPS_ALLOW256 | DDPCAPS_PRIMARYSURFACE,
                                      DDPCAPS_8BIT | DDPCAPS_PRIMARYSURFACELEFT, DDPCAPS_8BIT | DDPCAPS_VSYNC, DDPCAPS_8BIT | DDPCAPS_ALPHA,
                                      DDPCAPS_8BIT | DDPCAPS_INITIALIZE, DDPCAPS_8BIT | 0x800, DDPCAPS_8BIT | DDPCAPS_4BIT, 0};
    PALETTEENTRY entries[256] = {};
    for (DWORD flags : kPalFlags) {
        IDirectDrawPalette* p7 = nullptr;
        IDirectDrawPalette* p1 = nullptr;
        const HRESULT h7 = dd7->CreatePalette(flags, entries, &p7, nullptr), h1 = dd1->CreatePalette(flags, entries, &p1, nullptr);
        DWORD c7 = 0, c1 = 0;
        if (p7) p7->GetCaps(&c7);
        if (p1) p1->GetCaps(&c1);
        P("  CreatePalette with flags 0x%lx: IDirectDraw7 0x%08lx (caps 0x%lx), IDirectDraw 0x%08lx (caps 0x%lx)\n", flags, h7, c7, h1, c1);
        if (p7) p7->Release();
        if (p1) p1->Release();
    }
}

// ----------------------------------------------------------------

// The sections, each run in a process of its own ("fmtprobe section N") that appends to the
// file: one that crashes or hangs on some ddraw.dll costs that section only.
// ---------------------------------------------------------------- a 15+1 Z buffer, large surfaces
// What 1.8.2 left unmeasured. A Z buffer of 15 bits with 1 of stencil: where it is made when
// no memory is named, and what each device does with it (its clears, its depth test, each
// stencil operation and the stencil test, read back from the buffer's words and the
// target's pixels). Surfaces of very many pixels in system memory.
static IDirectDrawSurface7* MakeZ(IDirectDraw7* dd, DWORD memory, DWORD bits, DWORD zmask, DWORD stencilBits, DWORD stencilMask,
                                  HRESULT* hr) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | memory;
    d.dwWidth = d.dwHeight = 64;
    d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
    d.ddpfPixelFormat.dwFlags = DDPF_ZBUFFER | (stencilBits ? DDPF_STENCILBUFFER : 0);
    d.ddpfPixelFormat.dwZBufferBitDepth = bits;
    d.ddpfPixelFormat.dwZBitMask = zmask;
    d.ddpfPixelFormat.dwStencilBitDepth = stencilBits;
    d.ddpfPixelFormat.dwStencilBitMask = stencilMask;
    IDirectDrawSurface7* s = nullptr;
    *hr = dd->CreateSurface(&d, &s, nullptr);
    return s;
}

void StencilZCreation(IDirectDraw7* dd) {
    P("\nZ buffers through CreateSurface (64x64) with no memory named, beside each memory named:\n");
    struct Z {
        const char* name;
        DWORD bits, zmask, stencilBits, stencilMask;
    };
    static const Z kZ[] = {{"15 bits and 1 of stencil", 16, 0xFFFE, 1, 0x0001},
                           {"15 bits and 1 of stencil, stencil high", 16, 0x7FFF, 1, 0x8000},
                           {"16 bits", 16, 0xFFFF, 0, 0},
                           {"24 bits and 8 of stencil", 32, 0xFFFFFF00, 8, 0xFF},
                           {"8 bits and 8 of stencil", 16, 0xFF00, 8, 0xFF},
                           {"12 bits and 4 of stencil", 16, 0xFFF0, 4, 0xF},
                           {"16 bits and 16 of stencil", 32, 0xFFFF0000, 16, 0xFFFF}};
    for (const Z& k : kZ) {
        P("  %s:\n", k.name);
        for (DWORD memory : {DWORD(0), DWORD(DDSCAPS_SYSTEMMEMORY), DWORD(DDSCAPS_VIDEOMEMORY)}) {
            HRESULT hr;
            IDirectDrawSurface7* s = MakeZ(dd, memory, k.bits, k.zmask, k.stencilBits, k.stencilMask, &hr);
            P("    %s: 0x%08lx", !memory ? "no memory named" : memory == DDSCAPS_SYSTEMMEMORY ? "system memory" : "video memory",
              hr);
            if (s) {
                DDSURFACEDESC2 got = {};
                got.dwSize = sizeof(got);
                s->GetSurfaceDesc(&got);
                P(", caps 0x%08lx, pitch %ld, flags 0x%lx, %lu bits, Z mask 0x%lx, %lu stencil bits, stencil mask 0x%lx",
                  got.ddsCaps.dwCaps, got.lPitch, got.ddpfPixelFormat.dwFlags, got.ddpfPixelFormat.dwZBufferBitDepth,
                  got.ddpfPixelFormat.dwZBitMask, got.ddpfPixelFormat.dwStencilBitDepth, got.ddpfPixelFormat.dwStencilBitMask);
                s->Release();
            }
            P("\n");
        }
    }
}

// The Z buffer's word and the target's pixel at 32,32 (0xdead, 0xdeadbeef: not locked).
static DWORD ZWord(IDirectDrawSurface7* z) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    if (FAILED(z->Lock(nullptr, &d, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) return 0xDEAD;
    const DWORD v = *reinterpret_cast<const WORD*>(static_cast<const BYTE*>(d.lpSurface) + 32 * d.lPitch + 32 * 2);
    z->Unlock(nullptr);
    return v;
}
static DWORD TargetPixel(IDirectDrawSurface7* s) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    if (FAILED(s->Lock(nullptr, &d, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) return 0xDEADBEEF;
    const DWORD bytes = d.ddpfPixelFormat.dwRGBBitCount / 8;
    DWORD v = 0;
    memcpy(&v, static_cast<const BYTE*>(d.lpSurface) + 32 * d.lPitch + 32 * bytes, bytes > 4 ? 4 : bytes);
    s->Unlock(nullptr);
    return v;
}
// A quad over the whole target at depth z.
static HRESULT Quad(IDirect3DDevice7* dev, float z, D3DCOLOR color) {
    D3DTLVERTEX v[4] = {};
    const float xy[4][2] = {{0, 0}, {64, 0}, {0, 64}, {64, 64}};
    for (int i = 0; i < 4; i++) {
        v[i].sx = xy[i][0];
        v[i].sy = xy[i][1];
        v[i].sz = z;
        v[i].rhw = 1.0f;
        v[i].color = color;
    }
    HRESULT hr = dev->BeginScene();
    if (FAILED(hr)) return hr;
    hr = dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_TLVERTEX, v, 4, 0);
    dev->EndScene();
    return hr;
}

void StencilZDevice(IDirectDraw7* dd, const char* name, const GUID& guid, bool hardware) {
    P("\nA Z buffer of 15 bits and 1 of stencil (Z mask 0xfffe, stencil mask 0x1) with the %s device:\n", name);
    IDirect3D7* d3d = nullptr;
    dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
    if (!d3d) {
        P("  (no IDirect3D7)\n");
        return;
    }
    const DWORD memory = hardware ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY;
    HRESULT hr;
    IDirectDrawSurface7* rt = Make(dd, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | memory, 64, 64, nullptr, &hr);
    P("  target in %s memory: 0x%08lx\n", hardware ? "video" : "system", hr);
    IDirectDrawSurface7* z = MakeZ(dd, memory, 16, 0xFFFE, 1, 1, &hr);
    P("  Z buffer in %s memory: 0x%08lx\n", hardware ? "video" : "system", hr);
    if (!z && hardware) {
        z = MakeZ(dd, DDSCAPS_SYSTEMMEMORY, 16, 0xFFFE, 1, 1, &hr);
        P("  Z buffer in system memory instead: 0x%08lx\n", hr);
    }
    IDirect3DDevice7* dev = nullptr;
    if (rt && z) {
        P("  AddAttachedSurface: 0x%08lx\n", rt->AddAttachedSurface(z));
        P("  CreateDevice: 0x%08lx\n", d3d->CreateDevice(guid, rt, &dev));
    }
    if (dev) {
        D3DVIEWPORT7 vp = {0, 0, 64, 64, 0.0f, 1.0f};
        dev->SetViewport(&vp);
        dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        DWORD a = 0, b = 0, c = 0;
        dev->GetRenderState(D3DRENDERSTATE_STENCILMASK, &a);
        dev->GetRenderState(D3DRENDERSTATE_STENCILWRITEMASK, &b);
        dev->GetRenderState(D3DRENDERSTATE_STENCILREF, &c);
        P("  at first: STENCILMASK 0x%lx, STENCILWRITEMASK 0x%lx, STENCILREF 0x%lx, the buffer's word 0x%04lx\n", a, b, c, ZWord(z));

        P("  Clear(ZBUFFER | STENCIL), then the buffer's word:\n");
        struct ClearCase {
            float depth;
            DWORD stencil;
        };
        static const ClearCase kClears[] = {{1.0f, 0}, {1.0f, 1}, {0.0f, 0}, {0.0f, 1}, {0.5f, 0}, {0.5f, 1},
                                            {1.0f, 2}, {1.0f, 3}, {1.0f, 0xFF}, {1.0f, 0xFFFFFFFF}};
        for (const ClearCase& k : kClears) {
            hr = dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, k.depth, k.stencil);
            P("    depth %.1f, stencil 0x%lx: 0x%08lx, word 0x%04lx\n", double(k.depth), k.stencil, hr, ZWord(z));
        }
        dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 1.0f, 1);
        hr = dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 0.5f, 0);
        P("    after depth 1.0 and stencil 1, Clear(ZBUFFER) alone to 0.5: 0x%08lx, word 0x%04lx\n", hr, ZWord(z));
        hr = dev->Clear(0, nullptr, D3DCLEAR_STENCIL, 0, 1.0f, 0);
        P("    then Clear(STENCIL) alone to 0: 0x%08lx, word 0x%04lx\n", hr, ZWord(z));
        hr = dev->Clear(0, nullptr, D3DCLEAR_STENCIL, 0, 1.0f, 1);
        P("    then Clear(STENCIL) alone to 1: 0x%08lx, word 0x%04lx\n", hr, ZWord(z));

        P("  the depth test (ZFUNC LESSEQUAL), the buffer cleared to depth 0.5 and stencil 0, the target to 0:\n");
        dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 0.5f, 0);
        dev->SetRenderState(D3DRENDERSTATE_ZENABLE, D3DZB_TRUE);
        dev->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
        dev->SetRenderState(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
        hr = Quad(dev, 0.75f, 0xFFFF0000);
        P("    a red quad at 0.75: 0x%08lx, pixel 0x%lx, word 0x%04lx\n", hr, TargetPixel(rt), ZWord(z));
        hr = Quad(dev, 0.25f, 0xFFFFFFFF);
        P("    a white quad at 0.25: 0x%08lx, pixel 0x%lx, word 0x%04lx\n", hr, TargetPixel(rt), ZWord(z));
        dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 0.5f, 1);
        hr = Quad(dev, 0.25f, 0xFF00FF00);
        P("    stencil 1 and a green quad at 0.25, the stencil disabled: 0x%08lx, pixel 0x%lx, word 0x%04lx\n", hr, TargetPixel(rt),
          ZWord(z));

        P("  each stencil operation as STENCILPASS (STENCILFUNC ALWAYS, ZFUNC ALWAYS, a quad at 0.5 over depth 1.0):\n");
        dev->SetRenderState(D3DRENDERSTATE_ZFUNC, D3DCMP_ALWAYS);
        P("    STENCILENABLE: 0x%08lx\n", dev->SetRenderState(D3DRENDERSTATE_STENCILENABLE, TRUE));
        dev->SetRenderState(D3DRENDERSTATE_STENCILFUNC, D3DCMP_ALWAYS);
        struct Op {
            const char* name;
            DWORD op, start, ref, writeMask;
        };
        static const Op kOps[] = {{"KEEP from 1", D3DSTENCILOP_KEEP, 1, 0, 0xFFFFFFFF},
                                  {"ZERO from 1", D3DSTENCILOP_ZERO, 1, 1, 0xFFFFFFFF},
                                  {"REPLACE with 1 from 0", D3DSTENCILOP_REPLACE, 0, 1, 0xFFFFFFFF},
                                  {"REPLACE with 2 from 1", D3DSTENCILOP_REPLACE, 1, 2, 0xFFFFFFFF},
                                  {"REPLACE with 3 from 0", D3DSTENCILOP_REPLACE, 0, 3, 0xFFFFFFFF},
                                  {"REPLACE with 0xff from 0", D3DSTENCILOP_REPLACE, 0, 0xFF, 0xFFFFFFFF},
                                  {"REPLACE with 1 from 0, STENCILWRITEMASK 0", D3DSTENCILOP_REPLACE, 0, 1, 0},
                                  {"REPLACE with 1 from 0, STENCILWRITEMASK 2", D3DSTENCILOP_REPLACE, 0, 1, 2},
                                  {"INCRSAT from 0", D3DSTENCILOP_INCRSAT, 0, 0, 0xFFFFFFFF},
                                  {"INCRSAT from 1", D3DSTENCILOP_INCRSAT, 1, 0, 0xFFFFFFFF},
                                  {"DECRSAT from 1", D3DSTENCILOP_DECRSAT, 1, 0, 0xFFFFFFFF},
                                  {"DECRSAT from 0", D3DSTENCILOP_DECRSAT, 0, 0, 0xFFFFFFFF},
                                  {"INVERT from 0", D3DSTENCILOP_INVERT, 0, 0, 0xFFFFFFFF},
                                  {"INVERT from 1", D3DSTENCILOP_INVERT, 1, 0, 0xFFFFFFFF},
                                  {"INCR from 0", D3DSTENCILOP_INCR, 0, 0, 0xFFFFFFFF},
                                  {"INCR from 1", D3DSTENCILOP_INCR, 1, 0, 0xFFFFFFFF},
                                  {"DECR from 1", D3DSTENCILOP_DECR, 1, 0, 0xFFFFFFFF},
                                  {"DECR from 0", D3DSTENCILOP_DECR, 0, 0, 0xFFFFFFFF}};
        for (const Op& k : kOps) {
            dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 1.0f, k.start);
            const HRESULT h1 = dev->SetRenderState(D3DRENDERSTATE_STENCILPASS, k.op);
            dev->SetRenderState(D3DRENDERSTATE_STENCILREF, k.ref);
            dev->SetRenderState(D3DRENDERSTATE_STENCILWRITEMASK, k.writeMask);
            hr = Quad(dev, 0.5f, 0xFFFFFFFF);
            P("    %s: set 0x%08lx, drawn 0x%08lx, word 0x%04lx\n", k.name, h1, hr, ZWord(z));
        }
        dev->SetRenderState(D3DRENDERSTATE_STENCILWRITEMASK, 0xFFFFFFFF);
        dev->SetRenderState(D3DRENDERSTATE_STENCILPASS, D3DSTENCILOP_KEEP);

        P("  the stencil test (a white quad over a target cleared to 0; STENCILPASS KEEP):\n");
        struct Test {
            const char* name;
            DWORD func, start, ref, mask;
        };
        static const Test kTests[] = {{"EQUAL, stencil 1, ref 1, mask 0xffffffff", D3DCMP_EQUAL, 1, 1, 0xFFFFFFFF},
                                      {"EQUAL, stencil 0, ref 1, mask 0xffffffff", D3DCMP_EQUAL, 0, 1, 0xFFFFFFFF},
                                      {"EQUAL, stencil 1, ref 0xff, mask 0xffffffff", D3DCMP_EQUAL, 1, 0xFF, 0xFFFFFFFF},
                                      {"EQUAL, stencil 1, ref 3, mask 0xffffffff", D3DCMP_EQUAL, 1, 3, 0xFFFFFFFF},
                                      {"EQUAL, stencil 1, ref 3, mask 1", D3DCMP_EQUAL, 1, 3, 1},
                                      {"EQUAL, stencil 0, ref 2, mask 0xffffffff", D3DCMP_EQUAL, 0, 2, 0xFFFFFFFF},
                                      {"EQUAL, stencil 1, ref 1, mask 2", D3DCMP_EQUAL, 1, 1, 2},
                                      {"EQUAL, stencil 1, ref 0, mask 2", D3DCMP_EQUAL, 1, 0, 2},
                                      {"LESS, stencil 1, ref 0, mask 0xffffffff", D3DCMP_LESS, 1, 0, 0xFFFFFFFF},
                                      {"LESS, stencil 1, ref 2, mask 0xffffffff", D3DCMP_LESS, 1, 2, 0xFFFFFFFF},
                                      {"GREATER, stencil 1, ref 2, mask 0xffffffff", D3DCMP_GREATER, 1, 2, 0xFFFFFFFF},
                                      {"NEVER, stencil 1", D3DCMP_NEVER, 1, 1, 0xFFFFFFFF}};
        for (const Test& k : kTests) {
            dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 1.0f, k.start);
            dev->SetRenderState(D3DRENDERSTATE_STENCILFUNC, k.func);
            dev->SetRenderState(D3DRENDERSTATE_STENCILREF, k.ref);
            dev->SetRenderState(D3DRENDERSTATE_STENCILMASK, k.mask);
            hr = Quad(dev, 0.5f, 0xFFFFFFFF);
            P("    %s: drawn 0x%08lx, pixel 0x%lx, word 0x%04lx\n", k.name, hr, TargetPixel(rt), ZWord(z));
        }
        // A failed stencil test's operation, and a failed depth test's.
        dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 0.25f, 0);
        dev->SetRenderState(D3DRENDERSTATE_STENCILMASK, 0xFFFFFFFF);
        dev->SetRenderState(D3DRENDERSTATE_STENCILFUNC, D3DCMP_NEVER);
        dev->SetRenderState(D3DRENDERSTATE_STENCILFAIL, D3DSTENCILOP_INVERT);
        hr = Quad(dev, 0.5f, 0xFFFFFFFF);
        P("    NEVER with STENCILFAIL INVERT from 0: drawn 0x%08lx, pixel 0x%lx, word 0x%04lx\n", hr, TargetPixel(rt), ZWord(z));
        dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 0.25f, 0);
        dev->SetRenderState(D3DRENDERSTATE_STENCILFUNC, D3DCMP_ALWAYS);
        dev->SetRenderState(D3DRENDERSTATE_STENCILFAIL, D3DSTENCILOP_KEEP);
        dev->SetRenderState(D3DRENDERSTATE_STENCILZFAIL, D3DSTENCILOP_INVERT);
        dev->SetRenderState(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
        hr = Quad(dev, 0.5f, 0xFFFFFFFF);
        P("    a quad at 0.5 behind depth 0.25 with STENCILZFAIL INVERT from 0: drawn 0x%08lx, pixel 0x%lx, word 0x%04lx\n", hr,
          TargetPixel(rt), ZWord(z));
        P("  the device released: %lu left\n", dev->Release());
    }
    if (rt && z) rt->DeleteAttachedSurface(0, z);
    if (z) z->Release();
    if (rt) rt->Release();
    d3d->Release();
}

// What a device leaves in a Z buffer: the word after Clear at several depths, and
// after a quad drawn at them (ZFUNC ALWAYS), in each layout the emulation layer makes; and
// along a quad whose depth runs from 0 at the left edge to 1 at the right.
void DepthWords(IDirectDraw7* dd, const char* name, const GUID& guid, bool hardware) {
    P("\nZ buffer words with the %s device (the value at 32,32 as the buffer's bits; 64x64):\n", name);
    IDirect3D7* d3d = nullptr;
    dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
    if (!d3d) {
        P("  (no IDirect3D7)\n");
        return;
    }
    struct Z {
        const char* name;
        DWORD bits, zmask, stencilBits, stencilMask;
    };
    static const Z kZ[] = {{"16 bits", 16, 0xFFFF, 0, 0},
                           {"24 bits in 32, high", 32, 0xFFFFFF00, 0, 0},
                           {"24 bits in 32, low", 32, 0x00FFFFFF, 0, 0},
                           {"32 bits", 32, 0xFFFFFFFF, 0, 0},
                           {"24 bits and 8 of stencil", 32, 0xFFFFFF00, 8, 0xFF},
                           {"24 bits and 8 of stencil, stencil high", 32, 0x00FFFFFF, 8, 0xFF000000}};
    static const float kDepths[] = {0.0f, 0.1f, 0.25f, 1.0f / 3, 0.5f, 0.6f, 0.75f, 0.9f, 0.999f, 1.0f};
    const DWORD memory = hardware ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY;
    for (const Z& k : kZ) {
        HRESULT hr, zh;
        IDirectDrawSurface7* rt = Make(dd, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | memory, 64, 64, nullptr, &hr);
        IDirectDrawSurface7* z = MakeZ(dd, memory, k.bits, k.zmask, k.stencilBits, k.stencilMask, &zh);
        IDirect3DDevice7* dev = nullptr;
        HRESULT ah = E_FAIL, dh = E_FAIL;
        if (rt && z) {
            ah = rt->AddAttachedSurface(z);
            dh = d3d->CreateDevice(guid, rt, &dev);
        }
        P("  %s: target 0x%08lx, Z buffer 0x%08lx, attached 0x%08lx, device 0x%08lx\n", k.name, hr, zh, ah, dh);
        if (dev) {
            auto word = [&](int x) -> DWORD {
                DDSURFACEDESC2 d = {};
                d.dwSize = sizeof(d);
                if (FAILED(z->Lock(nullptr, &d, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) return 0xDEADDEAD;
                DWORD v = 0;
                memcpy(&v, static_cast<const BYTE*>(d.lpSurface) + 32 * d.lPitch + x * (k.bits / 8), k.bits / 8);
                z->Unlock(nullptr);
                return v;
            };
            D3DVIEWPORT7 vp = {0, 0, 64, 64, 0.0f, 1.0f};
            dev->SetViewport(&vp);
            dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
            dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
            dev->SetRenderState(D3DRENDERSTATE_ZENABLE, D3DZB_TRUE);
            dev->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
            dev->SetRenderState(D3DRENDERSTATE_ZFUNC, D3DCMP_ALWAYS);
            const DWORD clearFlags = D3DCLEAR_ZBUFFER | (k.stencilBits ? D3DCLEAR_STENCIL : 0);
            P("    cleared to:");
            for (float depth : kDepths) {
                hr = dev->Clear(0, nullptr, clearFlags, 0, depth, 0);
                P(" %.3f 0x%lx%s", double(depth), word(32), FAILED(hr) ? " (failed)" : "");
            }
            P("\n    a quad at (over a buffer cleared to 0.0):");
            for (float depth : kDepths) {
                dev->Clear(0, nullptr, clearFlags, 0, 0.0f, 0);
                hr = Quad(dev, depth, 0xFFFFFFFF);
                P(" %.3f 0x%lx%s", double(depth), word(32), FAILED(hr) ? " (failed)" : "");
            }
            // Depth 0 at x = 0 to 1 at x = 64.
            dev->Clear(0, nullptr, clearFlags, 0, 0.0f, 0);
            D3DTLVERTEX v[4] = {};
            const float xy[4][2] = {{0, 0}, {64, 0}, {0, 64}, {64, 64}};
            for (int i = 0; i < 4; i++) {
                v[i].sx = xy[i][0];
                v[i].sy = xy[i][1];
                v[i].sz = xy[i][0] / 64.0f;
                v[i].rhw = 1.0f;
                v[i].color = 0xFFFFFFFF;
            }
            hr = dev->BeginScene();
            if (SUCCEEDED(hr)) {
                hr = dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_TLVERTEX, v, 4, 0);
                dev->EndScene();
            }
            P("\n    a quad from 0.0 at the left edge to 1.0 at the right (0x%08lx), at x =", hr);
            for (int x : {0, 1, 15, 16, 31, 32, 48, 62, 63}) P(" %d 0x%lx", x, word(x));
            P("\n");
            dev->Release();
        }
        if (rt && z) rt->DeleteAttachedSurface(0, z);
        if (z) z->Release();
        if (rt) rt->Release();
    }
    d3d->Release();
}

void LargeSurfaces(IDirectDraw7* dd) {
    P("\nSurfaces of very many pixels in system memory (then Lock and the last pixel written and read back):\n");
    static const Rgb kPal8 = {"8 bits", 8, 0, 0, 0, 0};
    static const Rgb* const kFormats[] = {&kPal8, &k565, &kX888};
    // (By size in bytes, so that a ddraw.dll that stops at one has answered the smaller.)
    static const int kSizes[][2] = {{16384, 16384}, {16385, 16384}, {65535, 4096}, {65535, 4097}, {20000, 20000},
                                    {32768, 32768}, {46341, 46341}, {65535, 65535}};
    for (const Rgb* f : kFormats) {
        for (const auto& size : kSizes) {
            DDSURFACEDESC2 d = {};
            d.dwSize = sizeof(d);
            d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
            d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
            d.dwWidth = DWORD(size[0]);
            d.dwHeight = DWORD(size[1]);
            SetFormat(&d.ddpfPixelFormat, *f);
            if (f->bits == 8) d.ddpfPixelFormat.dwFlags = DDPF_RGB | DDPF_PALETTEINDEXED8;
            IDirectDrawSurface7* s = nullptr;
            const HRESULT hr = dd->CreateSurface(&d, &s, nullptr);
            P("  %dx%d, %s: 0x%08lx", size[0], size[1], f->name, hr);
            if (s) {
                DDSURFACEDESC2 l = {};
                l.dwSize = sizeof(l);
                const HRESULT lh = s->Lock(nullptr, &l, DDLOCK_WAIT, nullptr);
                P(", Lock 0x%08lx", lh);
                if (SUCCEEDED(lh)) {
                    BYTE* last = static_cast<BYTE*>(l.lpSurface) + size_t(size[1] - 1) * size_t(l.lPitch) +
                                 size_t(size[0] - 1) * (f->bits / 8);
                    *last = 0x5A;
                    P(", pitch %ld, last pixel's byte 0x%02x", l.lPitch, *last);
                    s->Unlock(nullptr);
                }
                P(", released: %lu left", s->Release());
            }
            P("\n");
        }
    }
}

// ---------------------------------------------------------------- what 1.9.0 asked

// A surface of `w` pixels in one row (16 or 32 bits), as text: each pixel in hex.
static const char* Pixels16or32(IDirectDrawSurface7* s, int w) {
    static char out[512];
    size_t used = 0;
    out[0] = 0;
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    if (FAILED(s->Lock(nullptr, &d, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) return " (no lock)";
    const DWORD bits = d.ddpfPixelFormat.dwRGBBitCount;
    for (int x = 0; x < w && used < sizeof(out) - 16; x++) {
        const BYTE* p = static_cast<const BYTE*>(d.lpSurface);
        const DWORD v = bits == 16 ? reinterpret_cast<const WORD*>(p)[x] : reinterpret_cast<const DWORD*>(p)[x];
        used += size_t(snprintf(out + used, sizeof(out) - used, bits == 16 ? " %04lx" : " %08lx", v));
    }
    s->Unlock(nullptr);
    return out;
}
static void PutRow(IDirectDrawSurface7* s, const DWORD* v, int w) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    if (FAILED(s->Lock(nullptr, &d, DDLOCK_WAIT, nullptr))) return;
    BYTE* p = static_cast<BYTE*>(d.lpSurface);
    for (int x = 0; x < w; x++)
        if (d.ddpfPixelFormat.dwRGBBitCount == 16) reinterpret_cast<WORD*>(p)[x] = WORD(v[x]);
        else reinterpret_cast<DWORD*>(p)[x] = v[x];
    s->Unlock(nullptr);
}
static void FillRow(IDirectDrawSurface7* s, DWORD v, int w) {
    DWORD row[16];
    for (int x = 0; x < w; x++) row[x] = v;
    PutRow(s, row, w);
}

// Colour-key ranges (DDCKEY_COLORSPACE): set, created with, and blitted with, in video and
// system memory, at 16 and 32 bits. The pixels are chosen so that comparing the whole value
// and comparing each colour on its own give different answers.
void KeyRanges(IDirectDraw7* dd) {
    DDCAPS drv = {}, hel = {};
    drv.dwSize = hel.dwSize = sizeof(DDCAPS);
    dd->GetCaps(&drv, &hel);
    P("\nColour-key ranges: the driver's key caps 0x%08lx, the emulation's 0x%08lx\n", drv.dwCKeyCaps, hel.dwCKeyCaps);
    struct Case {
        const char* name;
        Rgb f;
        DWORD low, high, marker, solid;
        DWORD px[8];
    };
    static const Case kCases[] = {
        {"5-6-5", k565, 0x0841, 0x2104, 0xF81F, 0x07E0, {0x0840, 0x0841, 0x1000, 0x1082, 0x2104, 0x2105, 0x1FFF, 0x0001}},
        {"8-8-8 in 32 bits", kX888, 0x00102030, 0x00405060, 0x00FF00FF, 0x0000FF00,
         {0x0010202F, 0x00102030, 0x00300000, 0x00203040, 0x00405060, 0x00405061, 0x003FFFFF, 0x00000001}}};
    for (const Case& c : kCases)
        for (DWORD memory : {DWORD(DDSCAPS_VIDEOMEMORY), DWORD(DDSCAPS_SYSTEMMEMORY)}) {
            const char* where = memory == DDSCAPS_VIDEOMEMORY ? "video memory" : "system memory";
            HRESULT hs, hd;
            IDirectDrawSurface7* src = Make(dd, DDSCAPS_OFFSCREENPLAIN | memory, 8, 1, &c.f, &hs);
            IDirectDrawSurface7* dst = Make(dd, DDSCAPS_OFFSCREENPLAIN | memory, 8, 1, &c.f, &hd);
            P("  %s, %s (key %lx-%lx; source pixels", c.name, where, c.low, c.high);
            for (DWORD v : c.px) P(" %lx", v);
            P("):\n");
            if (!src || !dst) {
                P("    surfaces not made: 0x%08lx, 0x%08lx\n", hs, hd);
                if (src) src->Release();
                if (dst) dst->Release();
                continue;
            }
            DDCOLORKEY range = {c.low, c.high}, got = {};
            HRESULT hr = src->SetColorKey(DDCKEY_SRCBLT | DDCKEY_COLORSPACE, &range);
            const HRESULT gh = src->GetColorKey(DDCKEY_SRCBLT, &got);
            P("    SetColorKey(SRCBLT | COLORSPACE): 0x%08lx; GetColorKey 0x%08lx: %lx-%lx\n", hr, gh, got.dwColorSpaceLowValue,
              got.dwColorSpaceHighValue);
            PutRow(src, c.px, 8);
            FillRow(dst, c.marker, 8);
            hr = dst->Blt(nullptr, src, nullptr, DDBLT_KEYSRC | DDBLT_WAIT, nullptr);
            P("    Blt KEYSRC: 0x%08lx, the destination:%s\n", hr, Pixels16or32(dst, 8));
            FillRow(dst, c.marker, 8);
            DDBLTFX fx = {};
            fx.dwSize = sizeof(fx);
            fx.ddckSrcColorkey = range;
            hr = dst->Blt(nullptr, src, nullptr, DDBLT_KEYSRCOVERRIDE | DDBLT_WAIT, &fx);
            P("    Blt KEYSRCOVERRIDE with the range: 0x%08lx, the destination:%s\n", hr, Pixels16or32(dst, 8));
            FillRow(dst, c.marker, 8);
            RECT all = {0, 0, 8, 1};
            hr = dst->BltFast(0, 0, src, &all, DDBLTFAST_SRCCOLORKEY | DDBLTFAST_WAIT);
            P("    BltFast SRCCOLORKEY: 0x%08lx, the destination:%s\n", hr, Pixels16or32(dst, 8));
            // Destination keys: the pixels in the destination, a solid source over them.
            FillRow(src, c.solid, 8);
            hr = dst->SetColorKey(DDCKEY_DESTBLT | DDCKEY_COLORSPACE, &range);
            const HRESULT gd = dst->GetColorKey(DDCKEY_DESTBLT, &got);
            P("    SetColorKey(DESTBLT | COLORSPACE): 0x%08lx; GetColorKey 0x%08lx: %lx-%lx\n", hr, gd, got.dwColorSpaceLowValue,
              got.dwColorSpaceHighValue);
            PutRow(dst, c.px, 8);
            hr = dst->Blt(nullptr, src, nullptr, DDBLT_KEYDEST | DDBLT_WAIT, nullptr);
            P("    Blt KEYDEST of %lx: 0x%08lx, the destination:%s\n", c.solid, hr, Pixels16or32(dst, 8));
            PutRow(dst, c.px, 8);
            fx.ddckDestColorkey = range;
            hr = dst->Blt(nullptr, src, nullptr, DDBLT_KEYDESTOVERRIDE | DDBLT_WAIT, &fx);
            P("    Blt KEYDESTOVERRIDE with the range: 0x%08lx, the destination:%s\n", hr, Pixels16or32(dst, 8));
            src->Release();
            dst->Release();
            // A surface made with a range.
            DDSURFACEDESC2 d = {};
            d.dwSize = sizeof(d);
            d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | DDSD_CKSRCBLT;
            d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | memory;
            d.dwWidth = 8;
            d.dwHeight = 1;
            SetFormat(&d.ddpfPixelFormat, c.f);
            d.ddckCKSrcBlt = range;
            IDirectDrawSurface7* made = nullptr;
            hr = dd->CreateSurface(&d, &made, nullptr);
            got = {};
            const HRESULT gm = made ? made->GetColorKey(DDCKEY_SRCBLT, &got) : E_FAIL;
            P("    CreateSurface with a CKSRCBLT range: 0x%08lx; GetColorKey 0x%08lx: %lx-%lx\n", hr, gm, got.dwColorSpaceLowValue,
              got.dwColorSpaceHighValue);
            if (made) made->Release();
        }
}

// Overlays: keys with ranges, bob and interleaving, flips of a field, alpha and effects; and
// the colour controls of the primary and an overlay.
void OverlayMore(IDirectDraw7* dd) {
    DWORD codes[32] = {}, n = 32;
    HRESULT hr = dd->GetFourCCCodes(&n, codes);
    P("\nOverlays (keys, bob, interleaving, field flips, alpha, effects); GetFourCCCodes 0x%08lx:", hr);
    for (DWORD i = 0; i < n && i < 32; i++) P(" %.4s", reinterpret_cast<const char*>(&codes[i]));
    P("\n");
    DDSURFACEDESC2 pd = {};
    pd.dwSize = sizeof(pd);
    pd.dwFlags = DDSD_CAPS;
    pd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7* prim = nullptr;
    hr = dd->CreateSurface(&pd, &prim, nullptr);
    if (!prim) {
        P("  no primary: 0x%08lx\n", hr);
        return;
    }
    // A video-memory YUV overlay with a back buffer (the first YUY2 or UYVY listed), else one alone.
    DWORD fourcc = 0;
    for (DWORD i = 0; i < n && i < 32; i++)
        if (codes[i] == MAKEFOURCC('Y', 'U', 'Y', '2') || codes[i] == MAKEFOURCC('U', 'Y', 'V', 'Y')) {
            fourcc = codes[i];
            break;
        }
    IDirectDrawSurface7* ov = nullptr;
    bool chain = false;
    for (int attempt = 0; attempt < 4 && !ov; attempt++) {
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        d.ddsCaps.dwCaps = DDSCAPS_OVERLAY | DDSCAPS_VIDEOMEMORY;
        d.dwWidth = 64;
        d.dwHeight = 64;
        chain = attempt % 2 == 0;
        if (chain) {
            d.dwFlags |= DDSD_BACKBUFFERCOUNT;
            d.ddsCaps.dwCaps |= DDSCAPS_FLIP | DDSCAPS_COMPLEX;
            d.dwBackBufferCount = 1;
        }
        if (attempt < 2 && fourcc) {
            d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
            d.ddpfPixelFormat.dwFlags = DDPF_FOURCC;
            d.ddpfPixelFormat.dwFourCC = fourcc;
        } else {
            SetFormat(&d.ddpfPixelFormat, k565);
        }
        hr = dd->CreateSurface(&d, &ov, nullptr);
        P("  an overlay, %s%s: 0x%08lx\n", attempt < 2 && fourcc ? "YUV" : "5-6-5", chain ? " with a back buffer" : "", hr);
    }
    if (ov) {
        const RECT dst = {0, 0, 64, 64};
        auto show = [&](const char* what, DWORD flags, DDOVERLAYFX* fx) {
            const HRESULT r = ov->UpdateOverlay(nullptr, prim, const_cast<RECT*>(&dst), DDOVER_SHOW | flags, fx);
            P("    UpdateOverlay(SHOW | %s): 0x%08lx\n", what, r);
            ov->UpdateOverlay(nullptr, prim, nullptr, DDOVER_HIDE, nullptr);
        };
        show("nothing else", 0, nullptr);
        DDCOLORKEY range = {0x0841, 0x2104}, got = {};
        hr = prim->SetColorKey(DDCKEY_DESTOVERLAY | DDCKEY_COLORSPACE, &range);
        const HRESULT gp = prim->GetColorKey(DDCKEY_DESTOVERLAY, &got);
        P("    the primary's SetColorKey(DESTOVERLAY | COLORSPACE, 841-2104): 0x%08lx; GetColorKey 0x%08lx: %lx-%lx\n", hr, gp,
          got.dwColorSpaceLowValue, got.dwColorSpaceHighValue);
        show("KEYDEST", DDOVER_KEYDEST, nullptr);
        DDOVERLAYFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dckDestColorkey = range;
        show("KEYDESTOVERRIDE with a range", DDOVER_KEYDESTOVERRIDE, &fx);
        hr = ov->SetColorKey(DDCKEY_SRCOVERLAY | DDCKEY_COLORSPACE, &range);
        got = {};
        const HRESULT go = ov->GetColorKey(DDCKEY_SRCOVERLAY, &got);
        P("    the overlay's SetColorKey(SRCOVERLAY | COLORSPACE): 0x%08lx; GetColorKey 0x%08lx: %lx-%lx\n", hr, go,
          got.dwColorSpaceLowValue, got.dwColorSpaceHighValue);
        fx = {};
        fx.dwSize = sizeof(fx);
        fx.dckSrcColorkey = range;
        show("KEYSRCOVERRIDE with a range", DDOVER_KEYSRCOVERRIDE, &fx);
        struct Flag {
            const char* name;
            DWORD flags;
        };
        static const Flag kBob[] = {{"BOB", DDOVER_BOB},
                                    {"BOB | INTERLEAVED", DDOVER_BOB | DDOVER_INTERLEAVED},
                                    {"INTERLEAVED", DDOVER_INTERLEAVED},
                                    {"BOBHARDWARE", DDOVER_BOBHARDWARE},
                                    {"BOB | BOBHARDWARE", DDOVER_BOB | DDOVER_BOBHARDWARE},
                                    {"OVERRIDEBOBWEAVE", DDOVER_OVERRIDEBOBWEAVE},
                                    {"BOB | OVERRIDEBOBWEAVE", DDOVER_BOB | DDOVER_OVERRIDEBOBWEAVE},
                                    {"AUTOFLIP", DDOVER_AUTOFLIP}};
        for (const Flag& f : kBob) show(f.name, f.flags, nullptr);
        // Field flips: shown with bob, then without.
        for (int bob = 1; bob >= 0; bob--) {
            hr = ov->UpdateOverlay(nullptr, prim, const_cast<RECT*>(&dst), DDOVER_SHOW | (bob ? DDOVER_BOB | DDOVER_INTERLEAVED : 0),
                                   nullptr);
            const HRESULT odd = ov->Flip(nullptr, DDFLIP_ODD | DDFLIP_WAIT);
            const HRESULT even = ov->Flip(nullptr, DDFLIP_EVEN | DDFLIP_WAIT);
            const HRESULT both = ov->Flip(nullptr, DDFLIP_ODD | DDFLIP_EVEN | DDFLIP_WAIT);
            const HRESULT plain = ov->Flip(nullptr, DDFLIP_WAIT);
            P("    shown%s (0x%08lx): Flip(ODD) 0x%08lx, Flip(EVEN) 0x%08lx, Flip(ODD | EVEN) 0x%08lx, Flip(0) 0x%08lx\n",
              bob ? " with BOB | INTERLEAVED" : "", hr, odd, even, both, plain);
            ov->UpdateOverlay(nullptr, prim, nullptr, DDOVER_HIDE, nullptr);
        }
        static const Flag kAlpha[] = {{"ALPHADEST", DDOVER_ALPHADEST},
                                      {"ALPHADESTCONSTOVERRIDE", DDOVER_ALPHADESTCONSTOVERRIDE},
                                      {"ALPHADESTNEG", DDOVER_ALPHADESTNEG},
                                      {"ALPHADESTSURFACEOVERRIDE", DDOVER_ALPHADESTSURFACEOVERRIDE},
                                      {"ALPHAEDGEBLEND", DDOVER_ALPHAEDGEBLEND},
                                      {"ALPHASRC", DDOVER_ALPHASRC},
                                      {"ALPHASRCCONSTOVERRIDE", DDOVER_ALPHASRCCONSTOVERRIDE},
                                      {"ALPHASRCNEG", DDOVER_ALPHASRCNEG},
                                      {"ALPHASRCSURFACEOVERRIDE", DDOVER_ALPHASRCSURFACEOVERRIDE}};
        for (const Flag& f : kAlpha) {
            fx = {};
            fx.dwSize = sizeof(fx);
            fx.dwAlphaDestConstBitDepth = fx.dwAlphaSrcConstBitDepth = 8;
            fx.dwAlphaDestConst = fx.dwAlphaSrcConst = 0x80;
            fx.dwAlphaEdgeBlendBitDepth = 8;
            fx.dwAlphaEdgeBlend = 0x80;
            char name[64];
            snprintf(name, sizeof(name), "DDFX | %s", f.name);
            show(name, DDOVER_DDFX | f.flags, &fx);
        }
        static const Flag kFx[] = {{"ARITHSTRETCHY", DDOVERFX_ARITHSTRETCHY},
                                   {"MIRRORLEFTRIGHT", DDOVERFX_MIRRORLEFTRIGHT},
                                   {"MIRRORUPDOWN", DDOVERFX_MIRRORUPDOWN},
                                   {"DEINTERLACE", 0x00000008},
                                   {"0x10", 0x10}};
        for (const Flag& f : kFx) {
            fx = {};
            fx.dwSize = sizeof(fx);
            fx.dwDDFX = f.flags;
            char name[64];
            snprintf(name, sizeof(name), "DDFX, dwDDFX %s", f.name);
            show(name, DDOVER_DDFX, &fx);
        }
        // Colour controls on the overlay.
        IDirectDrawColorControl* cc = nullptr;
        hr = ov->QueryInterface(IID_IDirectDrawColorControl, reinterpret_cast<void**>(&cc));
        P("    the overlay's IDirectDrawColorControl: 0x%08lx", hr);
        if (cc) {
            DDCOLORCONTROL c = {};
            c.dwSize = sizeof(c);
            hr = cc->GetColorControls(&c);
            P(", GetColorControls 0x%08lx: flags 0x%lx, brightness %ld, contrast %ld, hue %ld, saturation %ld, sharpness %ld, "
              "gamma %ld, colour %ld",
              hr, c.dwFlags, c.lBrightness, c.lContrast, c.lHue, c.lSaturation, c.lSharpness, c.lGamma, c.lColorEnable);
            cc->Release();
        }
        P("\n");
        ov->Release();
    }
    IDirectDrawColorControl* cc = nullptr;
    hr = prim->QueryInterface(IID_IDirectDrawColorControl, reinterpret_cast<void**>(&cc));
    P("  the primary's IDirectDrawColorControl: 0x%08lx", hr);
    if (cc) {
        DDCOLORCONTROL c = {};
        c.dwSize = sizeof(c);
        hr = cc->GetColorControls(&c);
        P(", GetColorControls 0x%08lx: flags 0x%lx, brightness %ld, contrast %ld, hue %ld, saturation %ld, sharpness %ld, gamma %ld, "
          "colour %ld",
          hr, c.dwFlags, c.lBrightness, c.lContrast, c.lHue, c.lSaturation, c.lSharpness, c.lGamma, c.lColorEnable);
        cc->Release();
    }
    P("\n");
    IDirectDrawSurface7* plain = Make(dd, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY, 16, 16);
    if (plain) {
        cc = nullptr;
        P("  an offscreen surface's IDirectDrawColorControl: 0x%08lx\n",
          plain->QueryInterface(IID_IDirectDrawColorControl, reinterpret_cast<void**>(&cc)));
        if (cc) cc->Release();
        plain->Release();
    }
    prim->Release();
}

// The video-port interfaces (dvp.h; not in the headers used here).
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
static const GUID kIidVpContainer = {0x6C142760, 0xA733, 0x11CE, {0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60}};
static const GUID kIidVideoPort = {0xB36D93E0, 0x2B43, 0x11CF, {0xA2, 0xDE, 0x00, 0xAA, 0x00, 0xB9, 0x33, 0x56}};
static const GUID kIidVpNotify = {0xA655FB94, 0x0589, 0x4E57, {0xB3, 0x33, 0x56, 0x7A, 0x89, 0x46, 0x8C, 0x88}};
static const GUID kIidVaContainer = {0xACA12120, 0x3356, 0x11D1, {0x8F, 0xCF, 0x00, 0xC0, 0x4F, 0xC2, 0x9B, 0x4E}};

static int g_ports;
static HRESULT WINAPI PortCb(VpCaps* c, void*) {
    g_ports++;
    Hex("a port's caps", c, sizeof(VpCaps));
    return DDENUMRET_OK;
}

void VideoPorts(IDirectDraw7* dd7, IDirectDraw* dd1) {
    DDCAPS drv = {}, hel = {};
    drv.dwSize = hel.dwSize = sizeof(DDCAPS);
    dd7->GetCaps(&drv, &hel);
    P("\nVideo ports (the driver's caps2 0x%08lx, at most %lu ports, %lu in use):\n", drv.dwCaps2, drv.dwMaxVideoPorts,
      drv.dwCurrVideoPorts);
    IUnknown* va = nullptr;
    const HRESULT hva = dd7->QueryInterface(kIidVaContainer, reinterpret_cast<void**>(&va));
    P("  IDDVideoAcceleratorContainer from IDirectDraw7: 0x%08lx\n", hva);
    if (va) va->Release();
    IVpContainer* c1 = nullptr;
    HRESULT hr = dd1->QueryInterface(kIidVpContainer, reinterpret_cast<void**>(&c1));
    P("  IDDVideoPortContainer from IDirectDraw: 0x%08lx\n", hr);
    if (c1) c1->Release();
    IVpContainer* c = nullptr;
    const ULONG before = Refs(dd7);
    hr = dd7->QueryInterface(kIidVpContainer, reinterpret_cast<void**>(&c));
    P("  IDDVideoPortContainer from IDirectDraw7: 0x%08lx (the object's count %lu before, %lu after)\n", hr, before, Refs(dd7));
    if (!c) return;
    IVpContainer* again = nullptr;
    dd7->QueryInterface(kIidVpContainer, reinterpret_cast<void**>(&again));
    IUnknown* back = nullptr;
    c->QueryInterface(IID_IDirectDraw7, reinterpret_cast<void**>(&back));
    P("    the same pointer when asked again: %s; IDirectDraw7 from it: %s\n", again == c ? "yes" : "no",
      back == reinterpret_cast<IUnknown*>(dd7) ? "the object" : back ? "another pointer" : "none");
    if (again) again->Release();
    if (back) back->Release();
    g_ports = 0;
    hr = c->EnumVideoPorts(0, nullptr, nullptr, PortCb);
    P("    EnumVideoPorts: 0x%08lx, %d ports\n", hr, g_ports);
    g_ports = 0;
    hr = c->EnumVideoPorts(1, nullptr, nullptr, PortCb);
    P("    EnumVideoPorts with flags 1: 0x%08lx, %d ports\n", hr, g_ports);
    VpCaps filter = {};
    filter.dwSize = sizeof(filter);
    g_ports = 0;
    hr = c->EnumVideoPorts(0, &filter, nullptr, PortCb);
    P("    EnumVideoPorts with an empty filter: 0x%08lx, %d ports\n", hr, g_ports);
    filter.dwSize = 0;
    g_ports = 0;
    hr = c->EnumVideoPorts(0, &filter, nullptr, PortCb);
    P("    with a filter of size 0: 0x%08lx, %d ports\n", hr, g_ports);
    DWORD count = 0;
    hr = c->GetVideoPortConnectInfo(0, &count, nullptr);
    P("    GetVideoPortConnectInfo(0): 0x%08lx, %lu entries\n", hr, count);
    VpConnect conn[8] = {};
    if (SUCCEEDED(hr) && count) {
        DWORD k = count < 8 ? count : 8;
        for (DWORD i = 0; i < k; i++) conn[i].dwSize = sizeof(VpConnect);
        hr = c->GetVideoPortConnectInfo(0, &k, conn);
        P("    with an array: 0x%08lx, %lu entries\n", hr, k);
        for (DWORD i = 0; i < k && i < 8; i++) Hex("an entry", &conn[i], sizeof(VpConnect));
    }
    count = 0;
    hr = c->GetVideoPortConnectInfo(99, &count, nullptr);
    P("    GetVideoPortConnectInfo(99): 0x%08lx\n", hr);
    VpStatus st = {};
    st.dwSize = sizeof(st);
    hr = c->QueryVideoPortStatus(0, &st);
    P("    QueryVideoPortStatus(0): 0x%08lx\n", hr);
    if (SUCCEEDED(hr)) Hex("the status", &st, sizeof(st));
    st = {};
    st.dwSize = sizeof(st);
    const HRESULT st99 = c->QueryVideoPortStatus(99, &st);
    st = {};
    const HRESULT st0 = c->QueryVideoPortStatus(0, &st);
    P("    QueryVideoPortStatus(99): 0x%08lx; with dwSize 0: 0x%08lx\n", st99, st0);
    VpDesc d = {};
    d.dwSize = sizeof(d);
    d.dwFieldWidth = 640;
    d.dwFieldHeight = 240;
    d.dwMicrosecondsPerField = 16683;
    d.dwMaxPixelsPerSecond = 13500000;
    d.dwVideoPortID = 0;
    d.VideoPortType = conn[0];
    d.VideoPortType.dwSize = sizeof(VpConnect);
    IUnknown* vp = nullptr;
    hr = c->CreateVideoPort(0, &d, &vp, nullptr);
    P("    CreateVideoPort(0, port 0 at 640x240, its first connection): 0x%08lx\n", hr);
    if (vp) {
        IUnknown* x = nullptr;
        P("      IDirectDrawVideoPort from it: 0x%08lx; ", vp->QueryInterface(kIidVideoPort, reinterpret_cast<void**>(&x)));
        if (x) x->Release();
        x = nullptr;
        P("IDirectDrawVideoPortNotify: 0x%08lx\n", vp->QueryInterface(kIidVpNotify, reinterpret_cast<void**>(&x)));
        if (x) x->Release();
        vp->Release();
    }
    vp = nullptr;
    P("    CreateVideoPort with no description: 0x%08lx; ", c->CreateVideoPort(0, nullptr, &vp, nullptr));
    if (vp) vp->Release();
    vp = nullptr;
    d.dwVideoPortID = 99;
    P("port 99: 0x%08lx; ", c->CreateVideoPort(0, &d, &vp, nullptr));
    if (vp) vp->Release();
    vp = nullptr;
    d.dwVideoPortID = 0;
    d.dwSize = 0;
    P("dwSize 0: 0x%08lx; ", c->CreateVideoPort(0, &d, &vp, nullptr));
    if (vp) vp->Release();
    P("no out pointer: 0x%08lx\n", c->CreateVideoPort(0, &d, nullptr, nullptr));
    // (Last: what a ddraw.dll may fault on.)
    hr = c->EnumVideoPorts(0, nullptr, nullptr, nullptr);
    P("    EnumVideoPorts with no callback: 0x%08lx; ", hr);
    hr = c->GetVideoPortConnectInfo(0, nullptr, nullptr);
    P("GetVideoPortConnectInfo with no count: 0x%08lx; ", hr);
    hr = c->QueryVideoPortStatus(0, nullptr);
    P("QueryVideoPortStatus with none: 0x%08lx\n", hr);
    const ULONG left = c->Release();
    P("    Release of the container: %lu (the object's count %lu)\n", left, Refs(dd7));
}

// Z buffers whose depth and stencil masks share bits.
void SharedZMasks(IDirectDraw7* dd) {
    P("\nZ buffers through CreateSurface (64x64) whose depth and stencil masks share bits:\n");
    struct Z {
        const char* name;
        DWORD bits, zmask, stencilBits, stencilMask;
    };
    static const Z kZ[] = {{"16 bits of depth, 1 of stencil in its lowest bit", 16, 0xFFFF, 1, 0x0001},
                           {"15 bits of depth, 2 of stencil, sharing one", 16, 0xFFFE, 2, 0x0003},
                           {"8 bits of depth and 8 of stencil, the same 8", 16, 0xFF00, 8, 0xFF00},
                           {"32 bits of depth, 8 of stencil in its lowest byte", 32, 0xFFFFFFFF, 8, 0xFF},
                           {"24 bits of depth, 9 of stencil, sharing one", 32, 0xFFFFFF00, 9, 0x1FF},
                           {"24 bits of depth low, 8 of stencil inside it", 32, 0x00FFFFFF, 8, 0x00FF0000},
                           {"15 bits of depth, 1 of stencil outside the word", 16, 0xFFFE, 1, 0x10000}};
    for (const Z& k : kZ) {
        P("  %s (Z mask 0x%lx, stencil mask 0x%lx):\n", k.name, k.zmask, k.stencilMask);
        for (DWORD memory : {DWORD(0), DWORD(DDSCAPS_SYSTEMMEMORY), DWORD(DDSCAPS_VIDEOMEMORY)}) {
            HRESULT hr;
            IDirectDrawSurface7* s = MakeZ(dd, memory, k.bits, k.zmask, k.stencilBits, k.stencilMask, &hr);
            P("    %s: 0x%08lx", !memory ? "no memory named" : memory == DDSCAPS_SYSTEMMEMORY ? "system memory" : "video memory",
              hr);
            if (s) {
                DDSURFACEDESC2 got = {};
                got.dwSize = sizeof(got);
                s->GetSurfaceDesc(&got);
                P(", caps 0x%08lx, pitch %ld, flags 0x%lx, %lu bits, Z mask 0x%lx, %lu stencil bits, stencil mask 0x%lx",
                  got.ddsCaps.dwCaps, got.lPitch, got.ddpfPixelFormat.dwFlags, got.ddpfPixelFormat.dwZBufferBitDepth,
                  got.ddpfPixelFormat.dwZBitMask, got.ddpfPixelFormat.dwStencilBitDepth, got.ddpfPixelFormat.dwStencilBitMask);
                DDBLTFX fx = {};
                fx.dwSize = sizeof(fx);
                fx.dwFillDepth = 0x12345678;
                P("; DEPTHFILL 0x12345678: 0x%08lx", s->Blt(nullptr, nullptr, nullptr, DDBLT_DEPTHFILL | DDBLT_WAIT, &fx));
                DDSURFACEDESC2 l = {};
                l.dwSize = sizeof(l);
                if (SUCCEEDED(s->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                    if (k.bits == 16) P(", the word 0x%04x", *static_cast<const WORD*>(l.lpSurface));
                    else P(", the word 0x%08lx", *static_cast<const DWORD*>(l.lpSurface));
                    s->Unlock(nullptr);
                }
                s->Release();
            }
            P("\n");
        }
    }
}
