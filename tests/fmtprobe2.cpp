// fmtprobe, second part: what else a ddraw.dll answers that dd2d9's specs (re/spec, their
// "Not determined" lists) could not read from Windows XP's code. Only with DirectX 7's
// interfaces present; the older ones are asked through them where the question is theirs.
//   - the registry keys and files Direct3D's device lists depend on;
//   - DirectDrawEnumerate's entries, and each Direct3D version's device list;
//   - Z-buffer formats: listed by the devices, and made by CreateSurface;
//   - DirectDraw's and the devices' caps, as hex words;
//   - reference counts around Direct3D objects;
//   - EnumSurfaces after a surface was asked for other interface versions;
//   - blits: stretch sampling, overlapping copies, clipped stretches, odd flags;
//   - texture-management calls on surfaces that aren't managed textures;
//   - palettes: the entries and flags as stored;
//   - clears through Direct3D 1, 2 and 3's viewports (the background material's colour);
//   - exclusive mode: TestCooperativeLevel, lost surfaces and the window's messages after each
//     step; attachment order; a palette on an 8-bit primary; gamma ramps;
//   - the devices' default render, light and texture-stage states;
//   - what the first runs on Windows XP left open: emulation-only objects, more stretch
//     ratios, the display mode TestCooperativeLevel expects, EnumSurfaces' order, SetLOD;
//   - calls with NULL or invalid arguments, each in a process of its own ("fmtprobe try N":
//     its exit code is the result, or the exception's code);
//   - what 1.9.0 asked: colour-key ranges in blits and overlays, overlay bob, interleaving,
//     field flips, alpha and effects, colour controls, the video-port container, Z buffers
//     whose depth and stencil masks share bits, the device window's mouse messages,
//     DDSCAPS_OWNDC, activation and focus loss (the system settings, the flip chain, Alt+Tab's
//     key-up), YUV fills and planar surfaces, the gamma calibrator (fmtcal.dll), and the
//     primary copied to the clipboard on PrintScreen (EnablePrintScreen), and GDI's palette
//     of an 8-bit screen beside DirectDraw's palettes, and a palette's entries read back
//     (their peFlags);
//   - what Direct3D draws: texture stages, blends, fog, lights, the pixels covered, execute
//     buffers (fmtprobe_drawing.cpp);
//   - everything of the interfaces no section had asked, from their headers' lists of states,
//     flags and calls: shading, depth, ZBIAS, stencil, patterns (fmtprobe_raster.cpp); colour keys,
//     formats, mipmaps, coordinates, bump and cube maps, stages (fmtprobe_textures.cpp); vertex
//     blending, clip planes, lights, vertex buffers, state blocks (fmtprobe_vertices.cpp); Direct3D
//     2 and 3's blend modes, states and lights (fmtprobe_old3d.cpp); execute buffers' instructions
//     (fmtprobe_execute.cpp); surfaces by capability, copies, clippers, lists, gamma, a game
//     brought back (fmtprobe_more.cpp).
// What the last of these were answered with: re/spec/measured.md; what isn't asked and why: unmeasured.md.
// Each section runs in a process of its own too ("fmtprobe section N", appending to the file),
// so that one a ddraw.dll crashes or hangs in costs only itself.
#include "fmtprobe2.h"

FILE* g_out;
const char* g_path;  // the file g_out writes to
CreateExFn g_createEx;

// ---------------------------------------------------------------- helpers

void Hex(const char* what, const void* p, size_t bytes) {
    P("  %s, %u bytes:", what, unsigned(bytes));
    const DWORD* w = static_cast<const DWORD*>(p);
    for (size_t i = 0; i < bytes / 4; i++) P("%s%08lx", i % 8 ? " " : "\n    ", w[i]);
    P("\n");
}

void GuidText(const GUID* g, char* out, size_t n) {
    if (!g) snprintf(out, n, "(null)");
    else
        snprintf(out, n, "{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", g->Data1, g->Data2, g->Data3, g->Data4[0], g->Data4[1],
                 g->Data4[2], g->Data4[3], g->Data4[4], g->Data4[5], g->Data4[6], g->Data4[7]);
}


IDirectDraw7* NewDD7(GUID* which) {
    IDirectDraw7* dd = nullptr;
    if (g_createEx) g_createEx(which, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    return dd;
}


void SetFormat(DDPIXELFORMAT* pf, const Rgb& f) {
    memset(pf, 0, sizeof(*pf));
    pf->dwSize = sizeof(*pf);
    pf->dwFlags = DDPF_RGB | (f.a ? DDPF_ALPHAPIXELS : 0);
    pf->dwRGBBitCount = f.bits;
    pf->dwRBitMask = f.r;
    pf->dwGBitMask = f.g;
    pf->dwBBitMask = f.b;
    pf->dwRGBAlphaBitMask = f.a;
}

// A surface of `caps` (the display's format without `f`).
IDirectDrawSurface7* Make(IDirectDraw7* dd, DWORD caps, int w, int h, const Rgb* f, HRESULT* hrOut,
                                 DWORD caps2) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | (f ? DDSD_PIXELFORMAT : 0);
    d.ddsCaps.dwCaps = caps;
    d.ddsCaps.dwCaps2 = caps2;
    d.dwWidth = DWORD(w);
    d.dwHeight = DWORD(h);
    if (f) SetFormat(&d.ddpfPixelFormat, *f);
    IDirectDrawSurface7* s = nullptr;
    const HRESULT hr = dd->CreateSurface(&d, &s, nullptr);
    if (hrOut) *hrOut = hr;
    return s;
}

Pixels Count(int n) {
    Pixels p = {};
    p.n = n;
    for (int i = 0; i < n; i++) p.v[i] = DWORD(i + 1);
    return p;
}
Pixels Zero(int n) {
    Pixels p = {};
    p.n = n;
    return p;
}
// A w-wide 32-bit surface's pixels set to `p`, and read back as text (into one buffer: one
// Row to a line).
void Put(IDirectDrawSurface7* s, const Pixels& p, int w) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    if (FAILED(s->Lock(nullptr, &d, DDLOCK_WAIT, nullptr))) return;
    for (int i = 0; i < p.n; i++) reinterpret_cast<DWORD*>(static_cast<BYTE*>(d.lpSurface) + (i / w) * d.lPitch)[i % w] = p.v[i];
    s->Unlock(nullptr);
}
const char* Row(IDirectDrawSurface7* s, int w, int h) {
    static char out[512];
    size_t used = 0;
    out[0] = 0;
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    if (FAILED(s->Lock(nullptr, &d, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) return "(no lock)";
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w && used < sizeof(out) - 16; x++) {
            const DWORD v = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(d.lpSurface) + y * d.lPitch)[x] & 0xFFFFFF;
            if (v == 0) used += size_t(snprintf(out + used, sizeof(out) - used, " ."));
            else if (v < 100) used += size_t(snprintf(out + used, sizeof(out) - used, " %lu", v));
            else used += size_t(snprintf(out + used, sizeof(out) - used, " %lx", v));
        }
    s->Unlock(nullptr);
    return out;
}

// ---------------------------------------------------------------- registry and files

static void RegistryAndFiles() {
    P("\nRegistry and files:\n");
    static const char* const kKeys[] = {"Software\\Microsoft\\Direct3D", "Software\\Microsoft\\Direct3D\\Drivers",
                                        "Software\\Microsoft\\Direct3D\\Drivers\\Ramp Emulation",
                                        "Software\\Microsoft\\Direct3D\\Drivers\\Direct3D HAL",
                                        "Software\\Microsoft\\Direct3D\\DX6TextureEnumInclusionList",
                                        "Software\\Microsoft\\Direct3D\\DX6TextureEnumExclusionList", "Software\\Microsoft\\DirectDraw",
                                        "Software\\Microsoft\\DirectDraw\\Compatibility"};
    for (const char* key : kKeys) {
        HKEY k = nullptr;
        const LONG r = RegOpenKeyExA(HKEY_LOCAL_MACHINE, key, 0, KEY_READ, &k);
        P("  HKLM\\%s: %s\n", key, r == ERROR_SUCCESS ? "there" : "not there");
        if (r != ERROR_SUCCESS) continue;
        for (DWORD i = 0; i < 64; i++) {
            char name[128];
            DWORD n = sizeof(name);
            if (RegEnumKeyExA(k, i, name, &n, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            P("    key %s\n", name);
        }
        for (DWORD i = 0; i < 64; i++) {
            char name[128];
            BYTE data[256];
            DWORD n = sizeof(name), size = sizeof(data), type = 0;
            if (RegEnumValueA(k, i, name, &n, nullptr, &type, data, &size) != ERROR_SUCCESS) break;
            P("    value %s (type %lu, %lu bytes):", name, type, size);
            if (type == REG_SZ) P(" \"%.*s\"", int(size), reinterpret_cast<const char*>(data));
            else
                for (DWORD b = 0; b < size && b < 48; b++) P(" %02x", data[b]);
            P("\n");
        }
        RegCloseKey(k);
    }
    char sys[MAX_PATH];
    GetSystemDirectoryA(sys, MAX_PATH);
    static const char* const kFiles[] = {"ddraw.dll", "d3dim.dll", "d3dim700.dll", "d3dref.dll", "d3drm.dll", "d3dramp.dll",
                                         "d3dpmesh.dll", "ddrawex.dll", "d3d8.dll", "d3d9.dll"};
    for (const char* f : kFiles) {
        char path[MAX_PATH];
        snprintf(path, sizeof(path), "%s\\%s", sys, f);
        WIN32_FILE_ATTRIBUTE_DATA a;
        if (GetFileAttributesExA(path, GetFileExInfoStandard, &a)) P("  %s: %lu bytes\n", f, a.nFileSizeLow);
        else P("  %s: not there\n", f);
    }
}

// ---------------------------------------------------------------- enumeration

static int g_enumCalls;
static BOOL WINAPI DriverCb(GUID* guid, char* description, char* name, void* stop) {
    char g[64];
    GuidText(guid, g, sizeof(g));
    g_enumCalls++;
    if (!stop) P("    %s, \"%s\", \"%s\"\n", g, description, name);
    return stop ? FALSE : TRUE;
}
static BOOL WINAPI DriverCbEx(GUID* guid, char* description, char* name, void* stop, HMONITOR monitor) {
    char g[64];
    GuidText(guid, g, sizeof(g));
    g_enumCalls++;
    if (!stop) P("    %s, \"%s\", \"%s\", monitor %s\n", g, description, name, monitor ? "given" : "null");
    return stop ? FALSE : TRUE;
}

static HRESULT CALLBACK DeviceCb(GUID* guid, char* description, char* name, D3DDEVICEDESC* hw, D3DDEVICEDESC* hel, void*) {
    char g[64];
    GuidText(guid, g, sizeof(g));
    P("    \"%s\" (%s) %s\n      hardware desc: size %lu, flags 0x%lx, colour model %lu, render depths 0x%lx, Z depths 0x%lx\n"
      "      emulation desc: size %lu, flags 0x%lx, colour model %lu, render depths 0x%lx, Z depths 0x%lx\n",
      name, description, g, hw->dwSize, hw->dwFlags, DWORD(hw->dcmColorModel), hw->dwDeviceRenderBitDepth, hw->dwDeviceZBufferBitDepth,
      hel->dwSize, hel->dwFlags, DWORD(hel->dcmColorModel), hel->dwDeviceRenderBitDepth, hel->dwDeviceZBufferBitDepth);
    return D3DENUMRET_OK;
}
HRESULT CALLBACK DeviceCb7(char* description, char* name, D3DDEVICEDESC7* d, void*) {
    char g[64];
    GuidText(&d->deviceGUID, g, sizeof(g));
    P("    \"%s\" (%s) %s\n      dev caps 0x%lx, render depths 0x%lx, Z depths 0x%lx\n", name, description, g, d->dwDevCaps,
      d->dwDeviceRenderBitDepth, d->dwDeviceZBufferBitDepth);
    return D3DENUMRET_OK;
}
HRESULT CALLBACK ZCb(DDPIXELFORMAT* f, void*) {
    P("    flags 0x%lx, %lu bits, Z mask 0x%lx, stencil %lu bits (mask 0x%lx)\n", f->dwFlags, f->dwZBufferBitDepth, f->dwZBitMask,
      (f->dwFlags & DDPF_STENCILBUFFER) ? f->dwStencilBitDepth : 0, f->dwStencilBitMask);
    return D3DENUMRET_OK;
}

static void Enumeration(IDirectDraw7* dd7, IDirectDraw* dd1) {
    P("\nDirectDrawEnumerateA:\n");
    HRESULT hr = DirectDrawEnumerateA(DriverCb, nullptr);
    P("  result 0x%08lx\n", hr);
    g_enumCalls = 0;
    hr = DirectDrawEnumerateA(DriverCb, &g_enumCalls);
    P("  with a callback that returns 0: 0x%08lx, called %d time(s)\n", hr, g_enumCalls);
    using EnumEx = HRESULT(WINAPI*)(LPDDENUMCALLBACKEXA, void*, DWORD);
    const auto enumEx = reinterpret_cast<EnumEx>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("ddraw.dll"), "DirectDrawEnumerateExA")));
    if (enumEx) {
        P("DirectDrawEnumerateExA, flags 0:\n");
        P("  result 0x%08lx\n", enumEx(DriverCbEx, nullptr, 0));
        P("DirectDrawEnumerateExA, attached secondary and detached and non-display devices:\n");
        P("  result 0x%08lx\n",
          enumEx(DriverCbEx, nullptr, DDENUM_ATTACHEDSECONDARYDEVICES | DDENUM_DETACHEDSECONDARYDEVICES | DDENUM_NONDISPLAYDEVICES));
    }

    IDirect3D* d3d1 = nullptr;
    IDirect3D2* d3d2 = nullptr;
    IDirect3D3* d3d3 = nullptr;
    IDirect3D7* d3d7 = nullptr;
    dd1->QueryInterface(IID_IDirect3D, reinterpret_cast<void**>(&d3d1));
    dd1->QueryInterface(IID_IDirect3D2, reinterpret_cast<void**>(&d3d2));
    dd1->QueryInterface(IID_IDirect3D3, reinterpret_cast<void**>(&d3d3));
    dd7->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d7));
    P("\nIDirect3D::EnumDevices:\n");
    if (d3d1) P("  result 0x%08lx\n", d3d1->EnumDevices(DeviceCb, nullptr));
    P("IDirect3D2::EnumDevices:\n");
    if (d3d2) P("  result 0x%08lx\n", d3d2->EnumDevices(DeviceCb, nullptr));
    P("IDirect3D3::EnumDevices:\n");
    if (d3d3) P("  result 0x%08lx\n", d3d3->EnumDevices(DeviceCb, nullptr));
    P("IDirect3D7::EnumDevices:\n");
    if (d3d7) P("  result 0x%08lx\n", d3d7->EnumDevices(DeviceCb7, nullptr));
    // Other interface versions from each object: which a DirectDraw object of each kind gives.
    {
        void* p = nullptr;
        const HRESULT a = dd7->QueryInterface(IID_IDirect3D3, &p);
        if (SUCCEEDED(a)) static_cast<IUnknown*>(p)->Release();
        p = nullptr;
        const HRESULT b = dd1->QueryInterface(IID_IDirect3D7, &p);
        if (SUCCEEDED(b)) static_cast<IUnknown*>(p)->Release();
        P("IDirect3D3 from a DirectDrawCreateEx object: 0x%08lx; IDirect3D7 from a DirectDrawCreate object: 0x%08lx\n", a, b);
    }

    struct Dev {
        const char* name;
        const GUID* guid;
    };
    static const Dev kDevs[] = {{"RGB", &IID_IDirect3DRGBDevice},     {"HAL", &IID_IDirect3DHALDevice},
                                {"T&L HAL", &IID_IDirect3DTnLHalDevice}, {"MMX", &IID_IDirect3DMMXDevice},
                                {"Ramp", &IID_IDirect3DRampDevice},   {"Reference", &IID_IDirect3DRefDevice},
                                {"Null", &IID_IDirect3DNullDevice}};
    P("\nZ-buffer formats (EnumZBufferFormats):\n");
    for (const Dev& k : kDevs) {
        if (d3d7) {
            P("  Direct3D 7, %s:\n", k.name);
            P("    result 0x%08lx\n", d3d7->EnumZBufferFormats(*k.guid, ZCb, nullptr));
        }
        if (d3d3) {
            P("  Direct3D 3, %s:\n", k.name);
            P("    result 0x%08lx\n", d3d3->EnumZBufferFormats(*k.guid, ZCb, nullptr));
        }
    }
    P("\nZ buffers through CreateSurface (64x64), in system memory and in video memory:\n");
    struct Z {
        const char* name;
        DWORD flags, bits, zmask, stencilBits, stencilMask;
    };
    static const Z kZ[] = {{"8 bits", DDPF_ZBUFFER, 8, 0xFF, 0, 0},
                           {"15 bits and 1 of stencil", DDPF_ZBUFFER | DDPF_STENCILBUFFER, 16, 0xFFFE, 1, 0x0001},
                           {"16 bits", DDPF_ZBUFFER, 16, 0xFFFF, 0, 0},
                           {"24 bits", DDPF_ZBUFFER, 24, 0xFFFFFF, 0, 0},
                           {"24 bits in 32", DDPF_ZBUFFER, 32, 0xFFFFFF00, 0, 0},
                           {"24 bits in 32, low", DDPF_ZBUFFER, 32, 0x00FFFFFF, 0, 0},
                           {"24 bits and 8 of stencil", DDPF_ZBUFFER | DDPF_STENCILBUFFER, 32, 0xFFFFFF00, 8, 0xFF},
                           {"24 bits and 8 of stencil, stencil high", DDPF_ZBUFFER | DDPF_STENCILBUFFER, 32, 0x00FFFFFF, 8, 0xFF000000},
                           {"32 bits", DDPF_ZBUFFER, 32, 0xFFFFFFFF, 0, 0},
                           {"16 bits, no mask given", DDPF_ZBUFFER, 16, 0, 0, 0},
                           {"12 bits", DDPF_ZBUFFER, 12, 0xFFF, 0, 0}};
    for (const Z& k : kZ) {
        P("  %s:", k.name);
        for (DWORD memory : {DWORD(DDSCAPS_SYSTEMMEMORY), DWORD(DDSCAPS_VIDEOMEMORY)}) {
            DDSURFACEDESC2 d = {};
            d.dwSize = sizeof(d);
            d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
            d.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | memory;
            d.dwWidth = d.dwHeight = 64;
            d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
            d.ddpfPixelFormat.dwFlags = k.flags;
            d.ddpfPixelFormat.dwZBufferBitDepth = k.bits;
            d.ddpfPixelFormat.dwZBitMask = k.zmask;
            d.ddpfPixelFormat.dwStencilBitDepth = k.stencilBits;
            d.ddpfPixelFormat.dwStencilBitMask = k.stencilMask;
            IDirectDrawSurface7* s = nullptr;
            const HRESULT hr2 = dd7->CreateSurface(&d, &s, nullptr);
            P(" %s 0x%08lx", memory == DDSCAPS_SYSTEMMEMORY ? "system" : "; video", hr2);
            if (s) {
                DDSURFACEDESC2 got = {};
                got.dwSize = sizeof(got);
                s->GetSurfaceDesc(&got);
                P(" (pitch %ld, reads back flags 0x%lx, %lu bits, Z mask 0x%lx, stencil mask 0x%lx)", got.lPitch,
                  got.ddpfPixelFormat.dwFlags, got.ddpfPixelFormat.dwZBufferBitDepth, got.ddpfPixelFormat.dwZBitMask,
                  got.ddpfPixelFormat.dwStencilBitMask);
                s->Release();
            }
        }
        P("\n");
    }
    if (d3d7) d3d7->Release();
    if (d3d3) d3d3->Release();
    if (d3d2) d3d2->Release();
    if (d3d1) d3d1->Release();
}

// ---------------------------------------------------------------- caps

static void Caps(IDirectDraw7* dd7) {
    P("\nDirectDraw caps (GetCaps: the driver's, then the emulation's):\n");
    DDCAPS drv = {}, hel = {};
    drv.dwSize = hel.dwSize = sizeof(DDCAPS);
    HRESULT hr = dd7->GetCaps(&drv, &hel);
    P("  result 0x%08lx\n", hr);
    Hex("driver", &drv, sizeof(drv));
    Hex("emulation", &hel, sizeof(hel));
    IDirectDraw7* emu = NewDD7(reinterpret_cast<GUID*>(DDCREATE_EMULATIONONLY));
    P("An emulation-only object (DDCREATE_EMULATIONONLY): %s\n", emu ? "made" : "not made");
    if (emu) {
        emu->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
        DDCAPS d2 = {}, h2 = {};
        d2.dwSize = h2.dwSize = sizeof(DDCAPS);
        hr = emu->GetCaps(&d2, &h2);
        P("  result 0x%08lx\n", hr);
        Hex("driver", &d2, sizeof(d2));
        Hex("emulation", &h2, sizeof(h2));
        IDirect3D7* d3d = nullptr;
        hr = emu->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
        P("  IDirect3D7 from it: 0x%08lx\n", hr);
        if (d3d) {
            P("  its devices:\n");
            d3d->EnumDevices(DeviceCb7, nullptr);
            d3d->Release();
        }
        HRESULT vh = E_FAIL;
        IDirectDrawSurface7* v = Make(emu, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY, 16, 16, nullptr, &vh);
        P("  a video-memory surface on it: 0x%08lx\n", vh);
        if (v) v->Release();
        emu->Release();
    }

    IDirect3D7* d3d7 = nullptr;
    dd7->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d7));
    P("\nDevice caps (GetCaps):\n");
    for (int hard = 0; hard < 2 && d3d7; hard++) {
        IDirectDrawSurface7* rt =
            Make(dd7, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | (hard ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY), 64, 64);
        IDirect3DDevice7* dev = nullptr;
        if (rt) d3d7->CreateDevice(hard ? IID_IDirect3DHALDevice : IID_IDirect3DRGBDevice, rt, &dev);
        if (dev) {
            D3DDEVICEDESC7 d = {};
            hr = dev->GetCaps(&d);
            P("  Direct3D 7 %s device: 0x%08lx\n", hard ? "hardware" : "RGB", hr);
            Hex("desc", &d, sizeof(d));
            dev->Release();
        }
        if (rt) rt->Release();
    }
    if (d3d7) d3d7->Release();
    IDirectDraw* dd1 = nullptr;
    IDirectDraw4* dd4 = nullptr;
    IDirect3D3* d3d3 = nullptr;
    DirectDrawCreate(nullptr, &dd1, nullptr);
    if (dd1) {
        dd1->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
        dd1->QueryInterface(IID_IDirectDraw4, reinterpret_cast<void**>(&dd4));
        dd1->QueryInterface(IID_IDirect3D3, reinterpret_cast<void**>(&d3d3));
    }
    for (int hard = 0; hard < 2 && dd4 && d3d3; hard++) {
        DDSURFACEDESC2 sd = {};
        sd.dwSize = sizeof(sd);
        sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
        sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | (hard ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
        sd.dwWidth = sd.dwHeight = 64;
        IDirectDrawSurface4* rt = nullptr;
        IDirect3DDevice3* dev = nullptr;
        if (SUCCEEDED(dd4->CreateSurface(&sd, &rt, nullptr)))
            d3d3->CreateDevice(hard ? IID_IDirect3DHALDevice : IID_IDirect3DRGBDevice, rt, &dev, nullptr);
        if (dev) {
            D3DDEVICEDESC hw = {}, sw = {};
            hw.dwSize = sw.dwSize = sizeof(D3DDEVICEDESC);
            hr = dev->GetCaps(&hw, &sw);
            P("  Direct3D 3 %s device: 0x%08lx (asked with size %u; sizes then %lu and %lu)\n", hard ? "hardware" : "RGB", hr,
              unsigned(sizeof(D3DDEVICEDESC)), hw.dwSize, sw.dwSize);
            Hex("hardware desc", &hw, sizeof(hw));
            Hex("emulation desc", &sw, sizeof(sw));
            dev->Release();
        }
        if (rt) rt->Release();
    }
    if (d3d3) d3d3->Release();
    if (dd4) dd4->Release();
    if (dd1) dd1->Release();
}

// ---------------------------------------------------------------- reference counts

static void References() {
    P("\nReference counts (read with AddRef and Release):\n");
    IDirectDraw7* dd = NewDD7();
    if (!dd) return;
    dd->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    P("  IDirectDraw7 new: %lu\n", Refs(dd));
    IDirect3D7* d3d = nullptr;
    dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
    P("  after QueryInterface for IDirect3D7: DirectDraw %lu, Direct3D %lu\n", Refs(dd), Refs(d3d));
    IDirectDrawSurface7* rt = Make(dd, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_SYSTEMMEMORY, 64, 64);
    HRESULT zh = E_FAIL;
    IDirectDrawSurface7* z = nullptr;
    {
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        d.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | DDSCAPS_SYSTEMMEMORY;
        d.dwWidth = d.dwHeight = 64;
        d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
        d.ddpfPixelFormat.dwFlags = DDPF_ZBUFFER;
        d.ddpfPixelFormat.dwZBufferBitDepth = 16;
        d.ddpfPixelFormat.dwZBitMask = 0xFFFF;
        zh = dd->CreateSurface(&d, &z, nullptr);
    }
    const HRESULT ah = rt && z ? rt->AddAttachedSurface(z) : E_FAIL;
    P("  with a target and a Z buffer (0x%08lx) attached to it (0x%08lx): DirectDraw %lu, target %lu, Z buffer %lu\n", zh, ah, Refs(dd),
      Refs(rt), Refs(z));
    IDirect3DDevice7* dev = nullptr;
    const HRESULT dh = d3d && rt ? d3d->CreateDevice(IID_IDirect3DRGBDevice, rt, &dev) : E_FAIL;
    P("  after CreateDevice (RGB, 0x%08lx): DirectDraw %lu, Direct3D %lu, target %lu, Z buffer %lu, device %lu\n", dh, Refs(dd), Refs(d3d),
      Refs(rt), Refs(z), Refs(dev));
    IDirect3DVertexBuffer7* vb = nullptr;
    D3DVERTEXBUFFERDESC vd = {};
    vd.dwSize = sizeof(vd);
    vd.dwCaps = D3DVBCAPS_SYSTEMMEMORY;
    vd.dwFVF = D3DFVF_XYZ | D3DFVF_DIFFUSE;
    vd.dwNumVertices = 16;
    const HRESULT vh = d3d ? d3d->CreateVertexBuffer(&vd, &vb, 0) : E_FAIL;
    P("  after CreateVertexBuffer (0x%08lx): DirectDraw %lu, Direct3D %lu, vertex buffer %lu\n", vh, Refs(dd), Refs(d3d), Refs(vb));
    IDirectDrawSurface7* tex = Make(dd, DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY, 16, 16);
    if (dev && tex) {
        dev->SetTexture(0, tex);
        P("  a texture set in stage 0: texture %lu", Refs(tex));
        dev->SetTexture(0, nullptr);
        P(", unset: %lu\n", Refs(tex));
    }
    if (dev && rt) {
        IDirectDrawSurface7* other = Make(dd, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_SYSTEMMEMORY, 64, 64);
        if (other) {
            const HRESULT sh = dev->SetRenderTarget(other, 0);
            P("  after SetRenderTarget to another surface (0x%08lx): old target %lu, new %lu, Z buffer %lu\n", sh, Refs(rt), Refs(other),
              Refs(z));
            dev->SetRenderTarget(rt, 0);
            P("  and back: old target %lu, the other %lu\n", Refs(rt), Refs(other));
            other->Release();
        }
    }
    // (Each count read after the release it follows: the arguments of one call aren't evaluated in order.)
    if (vb) {
        const ULONG left = vb->Release();
        P("  vertex buffer released: %lu left; DirectDraw then %lu\n", left, Refs(dd));
    }
    if (dev) {
        const ULONG left = dev->Release();
        P("  device released: %lu left; DirectDraw then %lu, Direct3D %lu, target %lu, Z buffer %lu\n", left, Refs(dd), Refs(d3d), Refs(rt),
          Refs(z));
    }
    if (tex) tex->Release();
    if (z) z->Release();
    if (rt) rt->Release();
    P("  texture, Z buffer and target released: DirectDraw then %lu\n", Refs(dd));
    if (d3d) {
        const ULONG left = d3d->Release();
        P("  Direct3D released: %lu left; DirectDraw then %lu\n", left, Refs(dd));
    }
    P("  DirectDraw released: %lu left\n", dd->Release());

    // Direct3D 3 on a DirectDrawCreate object.
    IDirectDraw* dd1 = nullptr;
    DirectDrawCreate(nullptr, &dd1, nullptr);
    if (!dd1) return;
    dd1->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    IDirectDraw4* dd4 = nullptr;
    IDirect3D3* d3d3 = nullptr;
    const ULONG fresh = Refs(dd1);
    dd1->QueryInterface(IID_IDirectDraw4, reinterpret_cast<void**>(&dd4));
    P("  IDirectDraw new: %lu; with IDirectDraw4: v1 %lu, v4 %lu\n", fresh, Refs(dd1), Refs(dd4));
    dd1->QueryInterface(IID_IDirect3D3, reinterpret_cast<void**>(&d3d3));
    P("  after QueryInterface for IDirect3D3: v1 %lu, v4 %lu, Direct3D %lu\n", Refs(dd1), Refs(dd4), Refs(d3d3));
    IDirectDrawSurface4* rt4 = nullptr;
    IDirect3DDevice3* dev3 = nullptr;
    if (dd4 && d3d3) {
        DDSURFACEDESC2 sd = {};
        sd.dwSize = sizeof(sd);
        sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
        sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_SYSTEMMEMORY;
        sd.dwWidth = sd.dwHeight = 64;
        dd4->CreateSurface(&sd, &rt4, nullptr);
        P("  with a target: v1 %lu, v4 %lu, target %lu\n", Refs(dd1), Refs(dd4), Refs(rt4));
        if (rt4) d3d3->CreateDevice(IID_IDirect3DRGBDevice, rt4, &dev3, nullptr);
        P("  after CreateDevice (RGB): v1 %lu, v4 %lu, Direct3D %lu, target %lu, device %lu\n", Refs(dd1), Refs(dd4), Refs(d3d3),
          Refs(rt4), Refs(dev3));
        IDirect3DViewport3* vp = nullptr;
        d3d3->CreateViewport(&vp, nullptr);
        P("  with a viewport: Direct3D %lu, viewport %lu", Refs(d3d3), Refs(vp));
        if (vp && dev3) {
            dev3->AddViewport(vp);
            P("; added to the device: viewport %lu, device %lu", Refs(vp), Refs(dev3));
            dev3->SetCurrentViewport(vp);
            P("; made current: viewport %lu", Refs(vp));
        }
        P("\n");
        if (dev3) {
            const ULONG left = dev3->Release();
            P("  device released: %lu left; then v1 %lu, v4 %lu, Direct3D %lu, target %lu, viewport %lu\n", left, Refs(dd1), Refs(dd4),
              Refs(d3d3), Refs(rt4), Refs(vp));
        }
        if (vp) vp->Release();
    }
    if (rt4) rt4->Release();
    if (d3d3) d3d3->Release();
    if (dd4) dd4->Release();
    P("  DirectDraw released: %lu left\n", dd1->Release());
}

// ---------------------------------------------------------------- EnumSurfaces after QueryInterface

static HRESULT WINAPI CountCb(IDirectDrawSurface* s, DDSURFACEDESC*, void* n) {
    ++*static_cast<int*>(n);
    if (s) s->Release();
    return DDENUMRET_OK;
}

static void EnumAfterQuery() {
    P("\nEnumSurfaces (DOESEXIST | ALL) on a DirectDrawCreate object:\n");
    IDirectDraw* dd1 = nullptr;
    DirectDrawCreate(nullptr, &dd1, nullptr);
    if (!dd1) return;
    dd1->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    IDirectDraw2* dd2 = nullptr;
    dd1->QueryInterface(IID_IDirectDraw2, reinterpret_cast<void**>(&dd2));
    auto count = [&](const char* when) {
        int a = 0, b = 0;
        const HRESULT h1 = dd1->EnumSurfaces(DDENUMSURFACES_DOESEXIST | DDENUMSURFACES_ALL, nullptr, &a, CountCb);
        const HRESULT h2 = dd2 ? dd2->EnumSurfaces(DDENUMSURFACES_DOESEXIST | DDENUMSURFACES_ALL, nullptr, &b, CountCb) : E_FAIL;
        P("  %s: through IDirectDraw %d (0x%08lx), through IDirectDraw2 %d (0x%08lx)\n", when, a, h1, b, h2);
    };
    count("no surfaces");
    DDSURFACEDESC d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    d.dwWidth = d.dwHeight = 16;
    IDirectDrawSurface* s = nullptr;
    dd1->CreateSurface(&d, &s, nullptr);
    count("one surface");
    IDirectDrawSurface2* s2 = nullptr;
    IDirectDrawSurface3* s3 = nullptr;
    if (s) {
        s->QueryInterface(IID_IDirectDrawSurface2, reinterpret_cast<void**>(&s2));
        s->QueryInterface(IID_IDirectDrawSurface3, reinterpret_cast<void**>(&s3));
    }
    count("asked for IDirectDrawSurface2 and 3");
    if (s3) s3->Release();
    if (s2) s2->Release();
    count("those two released");
    if (s) s->Release();
    count("the surface released");
    if (dd2) dd2->Release();
    dd1->Release();
}

// ---------------------------------------------------------------- blits

static void Blits(IDirectDraw7* dd) {
    P("\nBlits between 32-bit system-memory surfaces (source pixels numbered from 1; '.' is a pixel left 0):\n");
    const DWORD kMem = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    static const int kStretch[][2] = {{4, 7}, {4, 8}, {5, 3}, {3, 8}, {8, 3}, {7, 4}, {2, 5}, {16, 5}, {5, 16}, {3, 2}, {9, 4}, {1, 5}};
    for (const auto& c : kStretch) {
        IDirectDrawSurface7* src = Make(dd, kMem, c[0], 1, &kX888);
        IDirectDrawSurface7* dst = Make(dd, kMem, c[1], 1, &kX888);
        IDirectDrawSurface7* srcV = Make(dd, kMem, 1, c[0], &kX888);
        IDirectDrawSurface7* dstV = Make(dd, kMem, 1, c[1], &kX888);
        if (src && dst && srcV && dstV) {
            Put(src, Count(c[0]), c[0]);
            Put(srcV, Count(c[0]), 1);
            const HRESULT h = dst->Blt(nullptr, src, nullptr, DDBLT_WAIT, nullptr);
            const HRESULT v = dstV->Blt(nullptr, srcV, nullptr, DDBLT_WAIT, nullptr);
            P("  %d to %d across (0x%08lx):%s\n", c[0], c[1], h, Row(dst, c[1], 1));
            P("  %d to %d down (0x%08lx):%s\n", c[0], c[1], v, Row(dstV, 1, c[1]));
            DDBLTFX fx = {};
            fx.dwSize = sizeof(fx);
            fx.dwDDFX = DDBLTFX_MIRRORLEFTRIGHT;
            Put(dst, Zero(c[1]), c[1]);
            const HRESULT m = dst->Blt(nullptr, src, nullptr, DDBLT_WAIT | DDBLT_DDFX, &fx);
            P("  %d to %d across, mirrored left-right (0x%08lx):%s\n", c[0], c[1], m, Row(dst, c[1], 1));
        }
        if (src) src->Release();
        if (dst) dst->Release();
        if (srcV) srcV->Release();
        if (dstV) dstV->Release();
    }
    {  // Part of a source, part of a destination.
        IDirectDrawSurface7* src = Make(dd, kMem, 8, 1, &kX888);
        IDirectDrawSurface7* dst = Make(dd, kMem, 12, 1, &kX888);
        if (src && dst) {
            Put(src, Count(8), 8);
            RECT sr = {2, 0, 5, 1}, dr = {1, 0, 8, 1};
            HRESULT hr = dst->Blt(&dr, src, &sr, DDBLT_WAIT, nullptr);
            P("  source pixels 3-5 to destination pixels 2-8 of 12 (0x%08lx):%s\n", hr, Row(dst, 12, 1));
            Put(dst, Zero(12), 12);
            RECT sr2 = {1, 0, 8, 1}, dr2 = {4, 0, 7, 1};
            hr = dst->Blt(&dr2, src, &sr2, DDBLT_WAIT, nullptr);
            P("  source pixels 2-8 to destination pixels 5-7 of 12 (0x%08lx):%s\n", hr, Row(dst, 12, 1));
            // Clipped: the destination's clip list is pixels 4-9 and 12-14 of 16.
            IDirectDrawSurface7* wide = Make(dd, kMem, 16, 1, &kX888);
            IDirectDrawClipper* clip = nullptr;
            dd->CreateClipper(0, &clip, nullptr);
            if (wide && clip) {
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
                const HRESULT ch = clip->SetClipList(reinterpret_cast<RGNDATA*>(&rgn), 0);
                const HRESULT sh = wide->SetClipper(clip);
                RECT five = {0, 0, 5, 1};
                hr = wide->Blt(nullptr, src, &five, DDBLT_WAIT, nullptr);
                P("  5 to 16 across, clipped to pixels 4-9 and 12-14 (SetClipList 0x%08lx, SetClipper 0x%08lx, Blt 0x%08lx):%s\n", ch, sh,
                  hr, Row(wide, 16, 1));
                Put(wide, Zero(16), 16);
                hr = wide->Blt(nullptr, src, nullptr, DDBLT_WAIT, nullptr);
                P("  8 to 16 across, clipped the same (0x%08lx):%s\n", hr, Row(wide, 16, 1));
                Put(wide, Zero(16), 16);
                hr = wide->BltFast(0, 0, src, nullptr, DDBLTFAST_WAIT);
                P("  BltFast to a surface with a clipper: 0x%08lx:%s\n", hr, Row(wide, 16, 1));
                wide->SetClipper(nullptr);
            }
            if (clip) clip->Release();
            if (wide) wide->Release();
        }
        if (src) src->Release();
        if (dst) dst->Release();
    }
    {  // A surface onto itself.
        struct Self {
            const char* name;
            RECT src, dst;
        };
        static const Self kSelf[] = {{"pixels 1-6 to 3-8", {0, 0, 6, 1}, {2, 0, 8, 1}},
                                     {"pixels 3-8 to 1-6", {2, 0, 8, 1}, {0, 0, 6, 1}},
                                     {"pixels 3-6 stretched to 1-8", {2, 0, 6, 1}, {0, 0, 8, 1}},
                                     {"pixels 1-8 shrunk to 3-6", {0, 0, 8, 1}, {2, 0, 6, 1}}};
        for (const Self& k : kSelf) {
            IDirectDrawSurface7* s = Make(dd, kMem, 8, 1, &kX888);
            if (!s) continue;
            Put(s, Count(8), 8);
            RECT sr = k.src, dr = k.dst;
            HRESULT hr = s->Blt(&dr, s, &sr, DDBLT_WAIT, nullptr);
            P("  onto itself, %s: Blt 0x%08lx:%s", k.name, hr, Row(s, 8, 1));
            if (sr.right - sr.left == dr.right - dr.left) {
                Put(s, Count(8), 8);
                hr = s->BltFast(DWORD(dr.left), 0, s, &sr, DDBLTFAST_WAIT);
                P("; BltFast 0x%08lx:%s", hr, Row(s, 8, 1));
            }
            P("\n");
            s->Release();
        }
        // Down: rows 1-3 of 4 to rows 2-4, and back.
        IDirectDrawSurface7* s = Make(dd, kMem, 1, 4, &kX888);
        if (s) {
            Put(s, Count(4), 1);
            RECT sr = {0, 0, 1, 3}, dr = {0, 1, 1, 4};
            HRESULT hr = s->Blt(&dr, s, &sr, DDBLT_WAIT, nullptr);
            P("  onto itself, rows 1-3 to 2-4: Blt 0x%08lx:%s", hr, Row(s, 1, 4));
            Put(s, Count(4), 1);
            hr = s->Blt(&sr, s, &dr, DDBLT_WAIT, nullptr);
            P("; rows 2-4 to 1-3: 0x%08lx:%s\n", hr, Row(s, 1, 4));
            s->Release();
        }
    }
    {  // Odd flags.
        IDirectDrawSurface7* src = Make(dd, kMem, 4, 1, &kX888);
        IDirectDrawSurface7* dst = Make(dd, kMem, 4, 1, &kX888);
        if (src && dst) {
            Put(src, Count(4), 4);
            for (DWORD trans : {DWORD(3), DWORD(4), DWORD(8), DWORD(0x20)}) {
                Put(dst, Zero(4), 4);
                const HRESULT hr = dst->BltFast(0, 0, src, nullptr, trans);
                P("  BltFast with dwTrans %lu: 0x%08lx:%s\n", trans, hr, Row(dst, 4, 1));
            }
            DDBLTFX fx = {};
            fx.dwSize = sizeof(fx);
            fx.dwDDFX = DDBLTFX_MIRRORLEFTRIGHT;
            Put(dst, Count(4), 4);
            HRESULT hr = dst->Blt(nullptr, nullptr, nullptr, DDBLT_WAIT | DDBLT_DDFX, &fx);
            P("  Blt with DDBLT_DDFX (mirror) and no source: 0x%08lx:%s\n", hr, Row(dst, 4, 1));
            hr = dst->Blt(nullptr, src, nullptr, DDBLT_WAIT | DDBLT_DDFX, nullptr);
            P("  Blt with DDBLT_DDFX and no DDBLTFX: 0x%08lx\n", hr);
            fx.dwDDFX = DDBLTFX_MIRRORUPDOWN | DDBLTFX_MIRRORLEFTRIGHT;
            hr = dst->Blt(nullptr, src, nullptr, DDBLT_WAIT | DDBLT_DDFX, &fx);
            P("  Blt mirrored both ways: 0x%08lx:%s\n", hr, Row(dst, 4, 1));
            for (DWORD ddfx : {DWORD(DDBLTFX_ROTATE90), DWORD(DDBLTFX_ROTATE180), DWORD(DDBLTFX_ARITHSTRETCHY), DWORD(DDBLTFX_NOTEARING),
                               DWORD(DDBLTFX_ZBUFFERBASEDEST)}) {
                fx.dwDDFX = ddfx;
                Put(dst, Zero(4), 4);
                hr = dst->Blt(nullptr, src, nullptr, DDBLT_WAIT | DDBLT_DDFX, &fx);
                P("  Blt with dwDDFX 0x%lx: 0x%08lx:%s\n", ddfx, hr, Row(dst, 4, 1));
            }
            RECT empty = {2, 0, 2, 1}, backwards = {3, 0, 1, 1}, outside = {2, 0, 6, 1};
            P("  Blt with an empty destination rectangle: 0x%08lx; a backwards one: 0x%08lx; one past the surface: 0x%08lx\n",
              dst->Blt(&empty, src, nullptr, DDBLT_WAIT, nullptr), dst->Blt(&backwards, src, nullptr, DDBLT_WAIT, nullptr),
              dst->Blt(&outside, src, nullptr, DDBLT_WAIT, nullptr));
            P("  Blt with an empty source rectangle: 0x%08lx; one past the surface: 0x%08lx\n",
              dst->Blt(nullptr, src, &empty, DDBLT_WAIT, nullptr), dst->Blt(nullptr, src, &outside, DDBLT_WAIT, nullptr));
        }
        if (src) src->Release();
        if (dst) dst->Release();
    }
    {  // A colour fill and a keyed copy on 16 bits: which bits of the value count.
        IDirectDrawSurface7* a = Make(dd, kMem, 4, 1, &k565);
        IDirectDrawSurface7* b = Make(dd, kMem, 4, 1, &k565);
        if (a && b) {
            DDBLTFX fx = {};
            fx.dwSize = sizeof(fx);
            fx.dwFillColor = 0xABCD1234;
            const HRESULT fh = a->Blt(nullptr, nullptr, nullptr, DDBLT_WAIT | DDBLT_COLORFILL, &fx);
            DDSURFACEDESC2 d = {};
            d.dwSize = sizeof(d);
            WORD got = 0;
            if (SUCCEEDED(a->Lock(nullptr, &d, DDLOCK_WAIT, nullptr))) {
                got = *static_cast<WORD*>(d.lpSurface);
                static_cast<WORD*>(d.lpSurface)[1] = 0x0001;
                a->Unlock(nullptr);
            }
            P("  a 5-6-5 surface filled with 0xabcd1234 (0x%08lx) holds 0x%04x\n", fh, got);
            DDCOLORKEY key = {0xFFFF1234, 0xFFFF1234};
            const HRESULT kh = a->SetColorKey(DDCKEY_SRCBLT, &key);
            DDCOLORKEY back = {};
            a->GetColorKey(DDCKEY_SRCBLT, &back);
            fx.dwFillColor = 0x7777;
            b->Blt(nullptr, nullptr, nullptr, DDBLT_WAIT | DDBLT_COLORFILL, &fx);
            const HRESULT bh = b->BltFast(0, 0, a, nullptr, DDBLTFAST_WAIT | DDBLTFAST_SRCCOLORKEY);
            WORD px[4] = {};
            if (SUCCEEDED(b->Lock(nullptr, &d, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                memcpy(px, d.lpSurface, sizeof(px));
                b->Unlock(nullptr);
            }
            P("  its source key set to 0xffff1234 (0x%08lx) reads back 0x%lx; copied with the key over 0x7777 (0x%08lx): %04x %04x %04x %04x\n",
              kh, back.dwColorSpaceLowValue, bh, px[0], px[1], px[2], px[3]);
        }
        if (a) a->Release();
        if (b) b->Release();
    }
}

// ---------------------------------------------------------------- texture management and overlays

static void TextureCalls(IDirectDraw7* dd) {
    P("\nTexture-management and overlay calls:\n");
    struct Kind {
        const char* name;
        DWORD caps, caps2;
    };
    static const Kind kKinds[] = {{"a managed texture", DDSCAPS_TEXTURE, DDSCAPS2_TEXTUREMANAGE},
                                  {"a system-memory texture", DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY, 0},
                                  {"a video-memory texture", DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY, 0},
                                  {"a plain system-memory surface", DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 0}};
    for (const Kind& k : kKinds) {
        HRESULT hr = E_FAIL;
        IDirectDrawSurface7* s = Make(dd, k.caps, 16, 16, nullptr, &hr, k.caps2);
        P("  %s (0x%08lx):", k.name, hr);
        if (s) {
            DWORD lod = 0xBAD, pri = 0xBAD;
            const HRESULT a = s->SetLOD(1), b = s->GetLOD(&lod), c = s->SetPriority(5), e = s->GetPriority(&pri);
            P(" SetLOD 0x%08lx, GetLOD 0x%08lx (%lu), SetPriority 0x%08lx, GetPriority 0x%08lx (%lu)", a, b, lod, c, e, pri);
            RECT r = {0, 0, 8, 8};
            const HRESULT f = s->AddOverlayDirtyRect(&r), g = s->UpdateOverlayDisplay(0);
            LONG x = 0, y = 0;
            const HRESULT h = s->GetOverlayPosition(&x, &y), i = s->SetOverlayPosition(1, 1), j = s->UpdateOverlayZOrder(0 /* DDOVERZ_SENDTOFRONT */, nullptr);
            P("; AddOverlayDirtyRect 0x%08lx, UpdateOverlayDisplay 0x%08lx, GetOverlayPosition 0x%08lx, SetOverlayPosition 0x%08lx, "
              "UpdateOverlayZOrder 0x%08lx",
              f, g, h, i, j);
            s->Release();
        }
        P("\n");
    }
}

// ---------------------------------------------------------------- palettes

void Entries(const char* what, IDirectDrawPalette* pal) {
    PALETTEENTRY e[256] = {};
    DWORD caps = 0;
    const HRESULT gh = pal->GetEntries(0, 0, 256, e);
    const HRESULT ch = pal->GetCaps(&caps);
    P("  %s: GetEntries 0x%08lx, caps 0x%lx (0x%08lx);", what, gh, caps, ch);
    for (int i : {0, 1, 2, 3, 4, 10, 245, 246, 254, 255}) P(" [%d] %02x %02x %02x flags %02x", i, e[i].peRed, e[i].peGreen, e[i].peBlue, e[i].peFlags);
    P("\n");
}

void FillEntries(PALETTEENTRY* e) {
    static const BYTE kFlags[4] = {0, PC_RESERVED, PC_EXPLICIT, PC_NOCOLLAPSE};
    for (int i = 0; i < 256; i++) e[i] = {BYTE(i), BYTE(255 - i), BYTE(i / 2), kFlags[i % 4]};
    e[0] = {10, 20, 30, PC_NOCOLLAPSE};
    e[255] = {40, 50, 60, 0};
}

static void Palettes(IDirectDraw7* dd) {
    P("\nPalettes (entry i given as red i, green 255-i, blue i/2, flags 0, 1, 2, 4 in turn; [0] as 0a 14 1e flags 04, [255] as 28 32 3c flags 00):\n");
    PALETTEENTRY e[256];
    FillEntries(e);
    struct Kind {
        const char* name;
        DWORD caps;
    };
    static const Kind kKinds[] = {{"8 bits", DDPCAPS_8BIT},
                                  {"8 bits, ALLOW256", DDPCAPS_8BIT | DDPCAPS_ALLOW256},
                                  {"8 bits, INITIALIZE", DDPCAPS_8BIT | DDPCAPS_INITIALIZE},
                                  {"4 bits", DDPCAPS_4BIT},
                                  {"2 bits", DDPCAPS_2BIT},
                                  {"1 bit", DDPCAPS_1BIT},
                                  {"8 bits, 8BITENTRIES", DDPCAPS_8BIT | DDPCAPS_8BITENTRIES},
                                  {"4 bits, 8BITENTRIES", DDPCAPS_4BIT | DDPCAPS_8BITENTRIES},
                                  {"8 bits, ALPHA", DDPCAPS_8BIT | DDPCAPS_ALPHA},
                                  {"8 bits, PRIMARYSURFACE", DDPCAPS_8BIT | DDPCAPS_PRIMARYSURFACE},
                                  {"8 bits, VSYNC", DDPCAPS_8BIT | DDPCAPS_VSYNC},
                                  {"no size", 0},
                                  {"8 and 4 bits", DDPCAPS_8BIT | DDPCAPS_4BIT}};
    for (const Kind& k : kKinds) {
        IDirectDrawPalette* pal = nullptr;
        const HRESULT hr = dd->CreatePalette(k.caps, e, &pal, nullptr);
        if (!pal) {
            P("  %s: CreatePalette 0x%08lx\n", k.name, hr);
            continue;
        }
        Entries(k.name, pal);
        PALETTEENTRY one[2] = {{1, 2, 3, 0xFF}, {4, 5, 6, 0x80}};
        const HRESULT a = pal->SetEntries(0, 0, 1, one), b = pal->SetEntries(0, 255, 1, one), c = pal->SetEntries(0, 255, 2, one),
                      d = pal->SetEntries(0, 5, 2, one), f = pal->SetEntries(1, 5, 1, one);
        P("    SetEntries of [0] 0x%08lx, of [255] 0x%08lx, of two from 255 0x%08lx, of [5] and [6] 0x%08lx, with flags 1 0x%08lx\n", a, b,
          c, d, f);
        Entries("    then", pal);
        pal->Release();
    }
}

// ---------------------------------------------------------------- legacy clears

// A 64x64 target of `f` cleared through a viewport of Direct3D `version` (1, 2 or 3) whose
// background material is `color`, inside a scene: the result and what the target holds.
static void LegacyClear(IDirectDraw* dd1, int version, const Rgb& f, bool hard) {
    DDSURFACEDESC sd = {};
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | (hard ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
    sd.dwWidth = sd.dwHeight = 64;
    SetFormat(&sd.ddpfPixelFormat, f);
    IDirectDrawSurface* rt = nullptr;
    HRESULT hr = dd1->CreateSurface(&sd, &rt, nullptr);
    P("  Direct3D %d, %s, %s device: target 0x%08lx", version, f.name, hard ? "hardware" : "RGB", hr);
    if (!rt) {
        sd.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_3DDEVICE | (hard ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
        hr = dd1->CreateSurface(&sd, &rt, nullptr);
        P(", as a texture 0x%08lx", hr);
    }
    if (!rt) {
        P("\n");
        return;
    }
    const GUID& guid = hard ? IID_IDirect3DHALDevice : IID_IDirect3DRGBDevice;
    static const DWORD kColors[3] = {0x40C02010, 0xC0C0C0C0, 0xFFFFFFFF};
    for (DWORD color : kColors) {
        DDSURFACEDESC l = {};
        l.dwSize = sizeof(l);
        if (SUCCEEDED(rt->Lock(nullptr, &l, DDLOCK_WAIT, nullptr))) {
            for (int y = 0; y < 64; y++)
                for (int x = 0; x < 64; x++) {
                    BYTE* row = static_cast<BYTE*>(l.lpSurface) + y * l.lPitch;
                    if (f.bits == 16) reinterpret_cast<WORD*>(row)[x] = 0x1234;
                    else reinterpret_cast<DWORD*>(row)[x] = 0x12345678;
                }
            rt->Unlock(nullptr);
        }
        D3DMATERIAL m = {};
        m.dwSize = sizeof(m);
        m.diffuse.r = float((color >> 16) & 0xFF) / 255.0f;
        m.diffuse.g = float((color >> 8) & 0xFF) / 255.0f;
        m.diffuse.b = float(color & 0xFF) / 255.0f;
        m.diffuse.a = float(color >> 24) / 255.0f;
        m.dwRampSize = 1;
        D3DRECT all = {{0}, {0}, {64}, {64}};
        D3DMATERIALHANDLE h = 0;
        hr = E_FAIL;
        if (version == 1) {
            IDirect3D* d3d = nullptr;
            IDirect3DDevice* dev = nullptr;
            IDirect3DViewport* vp = nullptr;
            IDirect3DMaterial* mat = nullptr;
            dd1->QueryInterface(IID_IDirect3D, reinterpret_cast<void**>(&d3d));
            hr = rt->QueryInterface(guid, reinterpret_cast<void**>(&dev));
            if (d3d && dev && SUCCEEDED(hr = d3d->CreateViewport(&vp, nullptr)) && SUCCEEDED(hr = dev->AddViewport(vp)) &&
                SUCCEEDED(hr = d3d->CreateMaterial(&mat, nullptr))) {
                D3DVIEWPORT vd = {};
                vd.dwSize = sizeof(vd);
                vd.dwWidth = vd.dwHeight = 64;
                vd.dvScaleX = vd.dvScaleY = 32.0f;
                vd.dvMaxX = vd.dvMaxY = 1.0f;
                vd.dvMaxZ = 1.0f;
                vp->SetViewport(&vd);
                mat->SetMaterial(&m);
                mat->GetHandle(dev, &h);
                vp->SetBackground(h);
                dev->BeginScene();
                hr = vp->Clear(1, &all, D3DCLEAR_TARGET);
                dev->EndScene();
            }
            if (mat) mat->Release();
            if (vp) vp->Release();
            if (dev) dev->Release();
            if (d3d) d3d->Release();
        } else if (version == 2) {
            IDirect3D2* d3d = nullptr;
            IDirect3DDevice2* dev = nullptr;
            IDirect3DViewport2* vp = nullptr;
            IDirect3DMaterial2* mat = nullptr;
            dd1->QueryInterface(IID_IDirect3D2, reinterpret_cast<void**>(&d3d));
            if (d3d) hr = d3d->CreateDevice(guid, rt, &dev);
            if (dev && SUCCEEDED(hr = d3d->CreateViewport(&vp, nullptr)) && SUCCEEDED(hr = dev->AddViewport(vp)) &&
                SUCCEEDED(hr = d3d->CreateMaterial(&mat, nullptr))) {
                D3DVIEWPORT2 vd = {};
                vd.dwSize = sizeof(vd);
                vd.dwWidth = vd.dwHeight = 64;
                vd.dvClipX = -1.0f, vd.dvClipY = 1.0f, vd.dvClipWidth = vd.dvClipHeight = 2.0f;
                vd.dvMaxZ = 1.0f;
                vp->SetViewport2(&vd);
                dev->SetCurrentViewport(vp);
                mat->SetMaterial(&m);
                mat->GetHandle(dev, &h);
                vp->SetBackground(h);
                dev->BeginScene();
                hr = vp->Clear(1, &all, D3DCLEAR_TARGET);
                dev->EndScene();
            }
            if (mat) mat->Release();
            if (vp) vp->Release();
            if (dev) dev->Release();
            if (d3d) d3d->Release();
        } else {
            IDirect3D3* d3d = nullptr;
            IDirect3DDevice3* dev = nullptr;
            IDirect3DViewport3* vp = nullptr;
            IDirect3DMaterial3* mat = nullptr;
            IDirectDrawSurface4* rt4 = nullptr;
            dd1->QueryInterface(IID_IDirect3D3, reinterpret_cast<void**>(&d3d));
            rt->QueryInterface(IID_IDirectDrawSurface4, reinterpret_cast<void**>(&rt4));
            if (d3d && rt4) hr = d3d->CreateDevice(guid, rt4, &dev, nullptr);
            if (dev && SUCCEEDED(hr = d3d->CreateViewport(&vp, nullptr)) && SUCCEEDED(hr = dev->AddViewport(vp)) &&
                SUCCEEDED(hr = d3d->CreateMaterial(&mat, nullptr))) {
                D3DVIEWPORT2 vd = {};
                vd.dwSize = sizeof(vd);
                vd.dwWidth = vd.dwHeight = 64;
                vd.dvClipX = -1.0f, vd.dvClipY = 1.0f, vd.dvClipWidth = vd.dvClipHeight = 2.0f;
                vd.dvMaxZ = 1.0f;
                vp->SetViewport2(&vd);
                dev->SetCurrentViewport(vp);
                mat->SetMaterial(&m);
                mat->GetHandle(dev, &h);
                vp->SetBackground(h);
                dev->BeginScene();
                hr = vp->Clear(1, &all, D3DCLEAR_TARGET);
                dev->EndScene();
            }
            if (mat) mat->Release();
            if (vp) vp->Release();
            if (dev) dev->Release();
            if (rt4) rt4->Release();
            if (d3d) d3d->Release();
        }
        P(", clear 0x%08lx", hr);
        if (SUCCEEDED(rt->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
            const BYTE* row = static_cast<const BYTE*>(l.lpSurface) + 32 * l.lPitch;
            if (f.bits == 16) P(" holds 0x%04x", reinterpret_cast<const WORD*>(row)[32]);
            else P(" holds 0x%08lx", reinterpret_cast<const DWORD*>(row)[32]);
            rt->Unlock(nullptr);
        }
    }
    P("\n");
    rt->Release();
}

static void LegacyClears() {
    P("\nA viewport's Clear with a background material of 0x40c02010, 0xc0c0c0c0, then 0xffffffff, in a scene "
      "(0x1234 or 0x12345678 in the target before each):\n");
    IDirectDraw* dd1 = nullptr;
    DirectDrawCreate(nullptr, &dd1, nullptr);
    if (!dd1) return;
    dd1->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    static const Rgb kTargets[] = {k565,
                                   {"5-5-5", 16, 0x7C00, 0x03E0, 0x001F, 0},
                                   {"1-5-5-5", 16, 0x7C00, 0x03E0, 0x001F, 0x8000},
                                   {"4-4-4-4", 16, 0x0F00, 0x00F0, 0x000F, 0xF000},
                                   kX888,
                                   {"8-8-8-8", 32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000}};
    for (int version = 1; version <= 3; version++)
        for (const Rgb& f : kTargets)
            for (int hard = 0; hard < 2; hard++) LegacyClear(dd1, version, f, hard != 0);
    dd1->Release();
}

// ---------------------------------------------------------------- exclusive mode

static void WithObjects(void (*run)(IDirectDraw7*, IDirectDraw*)) {
    IDirectDraw7* dd7 = NewDD7();
    IDirectDraw* dd1 = nullptr;
    DirectDrawCreate(nullptr, &dd1, nullptr);
    if (dd7 && dd1) {
        dd7->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
        dd1->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
        run(dd7, dd1);
    } else {
        P("\n(No DirectDraw objects for this section.)\n");
    }
    if (dd1) dd1->Release();
    if (dd7) dd7->Release();
}

struct Section {
    const char* name;
    void (*run)();
    DWORD seconds;  // how long it may take
};
static const Section kSections[] = {
    {"registry and files", RegistryAndFiles, 60},
    {"enumeration", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw* dd1) { Enumeration(dd7, dd1); }); }, 120},
    {"caps", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { Caps(dd7); }); }, 120},
    {"reference counts", References, 60},
    {"EnumSurfaces", EnumAfterQuery, 60},
    {"blits", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { Blits(dd7); }); }, 120},
    {"texture calls", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { TextureCalls(dd7); }); }, 60},
    {"palettes", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { Palettes(dd7); }); }, 120},
    {"viewport clears", LegacyClears, 300},
    {"default states", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { States(dd7); }); }, 120},
    {"exclusive mode", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { Exclusive(dd7); }); }, 300},
    {"emulation only", EmulationOnly, 60},
    {"more blits", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { MoreBlits(dd7); }); }, 120},
    {"the expected display mode", ExpectedMode, 600},
    {"more surfaces", [] { WithObjects(MoreSurfaces); }, 120},
    {"a Z buffer with stencil, where it is made", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { StencilZCreation(dd7); }); }, 60},
    {"a 15+1 Z buffer, RGB device",
     [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { StencilZDevice(dd7, "RGB", IID_IDirect3DRGBDevice, false); }); }, 120},
    {"a 15+1 Z buffer, MMX device",
     [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { StencilZDevice(dd7, "MMX", IID_IDirect3DMMXDevice, false); }); }, 120},
    {"a 15+1 Z buffer, Reference device",
     [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { StencilZDevice(dd7, "Reference", IID_IDirect3DRefDevice, false); }); }, 120},
    {"a 15+1 Z buffer, HAL device",
     [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { StencilZDevice(dd7, "HAL", IID_IDirect3DHALDevice, true); }); }, 120},
    {"a 15+1 Z buffer, T&L HAL device",
     [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { StencilZDevice(dd7, "T&L HAL", IID_IDirect3DTnLHalDevice, true); }); },
     120},
    {"large surfaces", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { LargeSurfaces(dd7); }); }, 900},
    {"Z buffer words, RGB device",
     [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { DepthWords(dd7, "RGB", IID_IDirect3DRGBDevice, false); }); }, 120},
    {"Z buffer words, MMX device",
     [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { DepthWords(dd7, "MMX", IID_IDirect3DMMXDevice, false); }); }, 120},
    {"Z buffer words, HAL device",
     [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { DepthWords(dd7, "HAL", IID_IDirect3DHALDevice, true); }); }, 120},
    {"bad arguments", BadArguments, 4 * 60 * 60},
    {"colour-key ranges", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { KeyRanges(dd7); }); }, 120},
    {"overlays: keys, bob, interleaving, field flips, alpha, effects; colour controls",
     [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { OverlayMore(dd7); }); }, 120},
    {"video ports", [] { WithObjects(VideoPorts); }, 120},
    {"Z buffers whose depth and stencil masks share bits",
     [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { SharedZMasks(dd7); }); }, 60},
    {"the device window and the mouse", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { DeviceWindowMouse(dd7); }); }, 120},
    {"DDSCAPS_OWNDC", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { OwnDc(dd7); }); }, 60},
    {"activation and focus loss", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { Activation(dd7); }); }, 180},
    {"YUV fills and planar surfaces", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { YuvFills(dd7); }); }, 60},
    {"the gamma calibrator", Calibrator, 180},
    {"the gamma calibrator, registered", CalibratorRegistered, 120},
    {"PrintScreen", PrintScreenCopy, 180},
    {"GDI's palette of the screen", ScreenPalette, 120},
    {"palette entries read back", PaletteFlags, 120},
    {"a windowed primary and the program's windows",
     [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { WindowedPictures(dd7); }); }, 120},
    {"what Direct3D 7 draws", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { DrawnColours(dd7); }); }, 300},
    {"which pixels Direct3D 7 draws", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { DrawnPixels(dd7); }); }, 300},
    {"Direct3D 2's lights and fog", OldLights, 300},
    {"execute buffers", ExecuteBuffers, 120},
    {"extents and clip status", Extents, 120},
    {"shading and culling", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { DrawnShades(dd7); }); }, 900},
    {"depth, ZBIAS and stencil", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { DrawnDepth(dd7); }); }, 900},
    {"lines, patterns, blend factors, dithering", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { DrawnPatterns(dd7); }); }, 900},
    {"colour-keyed textures", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { DrawnKeys(dd7); }); }, 900},
    {"texture formats", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { DrawnFormats(dd7); }); }, 900},
    {"mipmaps", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { DrawnMipmaps(dd7); }); }, 900},
    {"texture addresses and coordinates", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { DrawnAddresses(dd7); }); }, 900},
    {"bump maps and cube maps", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { DrawnBumps(dd7); }); }, 900},
    {"textures changed", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { DrawnChanges(dd7); }); }, 900},
    {"vertex blending, clip planes", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { DrawnBlends(dd7); }); }, 900},
    {"more lights and vertex fog", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { DrawnLights(dd7); }); }, 900},
    {"ProcessVertices, each way to draw", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { VertexProcessing(dd7); }); }, 900},
    {"state blocks, spheres", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { StateBlocks(dd7); }); }, 900},
    {"Direct3D 2 and 3: texture blend modes and states", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { OldBlends(dd7); }); }, 900},
    {"Direct3D 2 and 3: the older render states", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { OldRenderStates(dd7); }); }, 900},
    {"Direct3D 2 and 3: lights and light states", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { OldMoreLights(dd7); }); }, 900},
    {"Direct3D 2 and 3: calls", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { OldCalls(dd7); }); }, 900},
    {"execute buffers: every instruction", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { ExecuteCodes(dd7); }); }, 900},
    {"surfaces: each capability, FOURCC, emulation only", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { SurfaceBits(dd7); }); }, 900},
    {"copies: formats, raster operations, flags, overlaps", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { MoreCopies(dd7); }); }, 900},
    {"lists and calls", [] { WithObjects(ListsAndCalls); }, 300},
    {"clippers", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { ClipLists(dd7); }); }, 300},
    {"gamma ramps Windows may refuse", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { ScreenRamps(dd7); }); }, 300},
    {"a game minimized and brought back", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { GameRestored(dd7); }); }, 300},
    {"ProcessVertices, unchecked", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { VertexProcessingOdd(dd7); }); }, 300},
    {"execute buffers of many vertices", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { ExecuteMany(dd7); }); }, 300},
    {"lights of no type", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { OddLight(dd7); }); }, 300},
    {"a device outliving DirectDraw", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { Outliving(dd7); }); }, 300},
    {"the specular and the light states' fog again",
     [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { LightsAgain(dd7); OldFogAgain(dd7); ExecuteFog(dd7); }); }, 600},
    {"arguments out of range, Direct3D 7", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { OddArguments(dd7); }); }, 300},
    {"arguments out of range, Direct3D 2 and 3", [] { WithObjects([](IDirectDraw7* dd7, IDirectDraw*) { OldOddCalls(dd7); }); }, 300},
};

int SectionIndex(void (*run)()) {
    for (int i = 0; i < int(sizeof(kSections) / sizeof(kSections[0])); i++)
        if (kSections[i].run == run) return i;
    return -1;
}

int FmtprobeSection(const char* number, const char* path, CreateExFn createEx) {
    g_createEx = createEx;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    const int n = atoi(number);
    if (n < 0 || n >= int(sizeof(kSections) / sizeof(kSections[0]))) return 2;
    g_path = path;
    g_out = fopen(path, "a");
    if (!g_out) return 3;
    setvbuf(g_out, nullptr, _IONBF, 0);
    kSections[n].run();
    if (g_out) fclose(g_out);  // (closed by a section that ran another, and not opened again)
    return 0;
}

// Section i in a process of its own; a note in the file where it didn't end by itself.
static void RunSection(int i, const char* path) {
    char exe[MAX_PATH], cmd[MAX_PATH + 32], note[160] = "";
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    snprintf(cmd, sizeof(cmd), "\"%s\" section %d", exe, i);
    STARTUPINFOA si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessA(nullptr, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        snprintf(note, sizeof(note), "could not be started (%lu)", GetLastError());
    } else {
        DWORD code = 0;
        if (WaitForSingleObject(pi.hProcess, kSections[i].seconds * 1000) != WAIT_OBJECT_0) {
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 5000);
            snprintf(note, sizeof(note), "did not finish in %lu seconds and was stopped", kSections[i].seconds);
        } else if (GetExitCodeProcess(pi.hProcess, &code) && code) {
            snprintf(note, sizeof(note), "ended early (exit code 0x%08lx)", code);
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (!note[0]) return;
    // (A section stopped in a display mode of its own: the desktop's back.)
    ChangeDisplaySettingsA(nullptr, 0);
    if (FILE* f = fopen(path, "a")) {
        fprintf(f, "\n(The section \"%s\" %s.)\n", kSections[i].name, note);
        fclose(f);
    }
}

static void End(const char* path) {
    if (FILE* f = fopen(path, "a")) {
        fprintf(f, "\nEnd of the probe.\n");
        fclose(f);
    }
}

void FmtprobeMore(const char* path) {
    for (int i = 0; i < int(sizeof(kSections) / sizeof(kSections[0])); i++) RunSection(i, path);
    End(path);
}

void FmtprobeOnly(const char* numbers, const char* path) {
    char* next = nullptr;
    for (const char* p = numbers;; p = next) {
        const long i = strtol(p, &next, 10);
        if (next == p) break;
        if (i < 0 || i >= long(sizeof(kSections) / sizeof(kSections[0]))) continue;
        // (Which one, in case the machine itself doesn't come back from it.)
        if (FILE* f = fopen(path, "a")) {
            fprintf(f, "\n[section %ld, \"%s\"]\n", i, kSections[i].name);
            fclose(f);
        }
        RunSection(int(i), path);
    }
    End(path);
}
