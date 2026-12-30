// losstest soak: what a long session does to a program's memory. Each case makes, uses and
// releases the same things over and over; after a quarter of its time (dd2d9's and Direct3D 9's
// own caches full by then), what the program has is noted at 12 points of the rest:
//   - the memory it has committed, the bytes in use on its heaps, and the address space gone
//     (32 bits of it: what runs out first);
//   - its handles, threads, and GDI and USER objects (Wine counts no GDI and USER ones);
//   - the objects alive on the Direct3D 9 devices (their references, through dfshim.dll).
// Something not given back grows with the rounds; a cache levels off. So the least of the last
// four points is held against the most of the first four: more than a little above it, and with
// the middle four between the two, is a leak.
#include "losstest.h"

#include <winternl.h>

#include <algorithm>
#include <vector>

namespace {

constexpr int kPoints = 12, kThird = kPoints / 3;

enum { kCommitted, kHeaps, kAddresses, kHandles, kThreads, kGdi, kUser, kLive, kMetrics };
struct Metric {
    const char* name;
    LONGLONG slack;  // growth from the first third to the last that is nobody's leak
};
// The KB of heap each round may keep in a case that makes a Direct3D 9 device each time (a
// DirectDraw object has its own) while another is there: Wine's Direct3D 9 itself keeps some
// of each device released (a program of a few triangles without dd2d9: 0.3 KB; with dd2d9's
// shaders and buffers 1 KB, while on DXVK nothing is left on the heap). DXVK keeps address
// space instead, 20 MB a device without dd2d9: this isn't run on it (tools/runtests.sh).
constexpr LONGLONG kDeviceKb = 2;
// (A heap takes its memory a megabyte or so at a time.)
const Metric kMetric[kMetrics] = {{"committed KB", 1536}, {"heap KB in use", 64}, {"address space KB", 4096}, {"handles", 6},
                                  {"threads", 2},         {"GDI objects", 4},     {"USER objects", 4},        {"Direct3D 9 objects", 8}};

struct Sample {
    LONGLONG v[kMetrics];
};

// The system's list of one kind (its size grown until it fits), or null.
const BYTE* SystemList(ULONG what, ULONG* size) {
    static const auto query = reinterpret_cast<LONG(WINAPI*)(ULONG, void*, ULONG, ULONG*)>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQuerySystemInformation")));
    static std::vector<BYTE> list(8 << 20);  // (kept: what is measured isn't changed by it)
    LONG status = -1;
    while (query && (status = query(what, list.data(), ULONG(list.size()), size)) == LONG(0xC0000004) && list.size() < (256u << 20))
        list.resize(list.size() * 2);
    return status >= 0 ? list.data() : nullptr;
}

LONGLONG Threads() {
    ULONG size = 0;
    const BYTE* p = SystemList(5 /* SystemProcessInformation */, &size);
    while (p) {
        const auto* const e = reinterpret_cast<const SYSTEM_PROCESS_INFORMATION*>(p);
        if (DWORD_PTR(e->UniqueProcessId) == GetCurrentProcessId()) return LONGLONG(e->NumberOfThreads);
        p = e->NextEntryOffset ? p + e->NextEntryOffset : nullptr;
    }
    return 0;
}

// This process's handles, counted in the system's list of them: under Wine GetProcessHandleCount
// answers 0, and the process's entry the room its table has.
LONGLONG Handles() {
    struct Entry {  // SYSTEM_HANDLE_TABLE_ENTRY_INFO_EX (32-bit)
        ULONG_PTR object, pid, handle;
        ULONG access;
        USHORT trace, type;
        ULONG attributes, reserved;
    };
    ULONG size = 0;
    const BYTE* const list = SystemList(64 /* SystemExtendedHandleInformation */, &size);
    if (!list) return 0;
    const ULONG_PTR n = *reinterpret_cast<const ULONG_PTR*>(list);
    const Entry* const e = reinterpret_cast<const Entry*>(list + 2 * sizeof(ULONG_PTR));
    LONGLONG mine = 0;
    for (ULONG_PTR i = 0; i < n; i++) mine += e[i].pid == GetCurrentProcessId();
    return mine;
}

LONGLONG HeapBytes() {
    HANDLE heaps[64];
    const DWORD n = std::min<DWORD>(GetProcessHeaps(64, heaps), 64);
    LONGLONG bytes = 0;
    for (DWORD i = 0; i < n; i++) {
        if (!HeapLock(heaps[i])) continue;
        PROCESS_HEAP_ENTRY e = {};
        while (HeapWalk(heaps[i], &e))
            if (e.wFlags & PROCESS_HEAP_ENTRY_BUSY) bytes += LONGLONG(e.cbData);
        HeapUnlock(heaps[i]);
    }
    return bytes;
}

Sample Take() {
    Sample s = {};
    MEMORY_BASIC_INFORMATION m;
    for (const BYTE* p = nullptr; VirtualQuery(p, &m, sizeof(m));) {
        if (m.State != MEM_FREE) s.v[kAddresses] += LONGLONG(m.RegionSize / 1024);
        if (m.State == MEM_COMMIT) s.v[kCommitted] += LONGLONG(m.RegionSize / 1024);
        const BYTE* const next = static_cast<const BYTE*>(m.BaseAddress) + m.RegionSize;
        if (next <= p) break;
        p = next;
    }
    s.v[kHeaps] = HeapBytes() / 1024;
    s.v[kHandles] = Handles();
    s.v[kThreads] = Threads();
    s.v[kGdi] = LONGLONG(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS));
    s.v[kUser] = LONGLONG(GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS));
    s.v[kLive] = g_live ? g_live() : 0;
    return s;
}

HWND g_window;
DWORD g_round;
HRESULT g_error;  // the first failure of the case, and the line here it came from
int g_errorLine;

HRESULT Ok(HRESULT hr, int line = __builtin_LINE()) {
    if (FAILED(hr) && SUCCEEDED(g_error)) g_error = hr, g_errorLine = line;
    return hr;
}

// ---- the cases: a round of each

IDirectDrawSurface7* Surface(IDirectDraw7* dd, DWORD caps, DWORD caps2, int w, int h, int bpp, bool alpha = false, DWORD mips = 0) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | (mips ? DDSD_MIPMAPCOUNT : 0);
    d.ddsCaps.dwCaps = caps | (mips ? DDSCAPS_COMPLEX | DDSCAPS_MIPMAP : 0);
    d.ddsCaps.dwCaps2 = caps2;
    d.dwWidth = DWORD(w);
    d.dwHeight = DWORD(h);
    d.dwMipMapCount = mips;
    SetFormat(&d.ddpfPixelFormat, bpp, alpha);
    IDirectDrawSurface7* s = nullptr;
    Ok(dd->CreateSurface(&d, &s, nullptr));
    return s;
}

void Fill(IDirectDrawSurface7* s, DWORD color, RECT* r = nullptr) {
    DDBLTFX fx = {};
    fx.dwSize = sizeof(fx);
    fx.dwFillColor = color;
    Ok(s->Blt(r, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx));
}

void Scribble(IDirectDrawSurface7* s) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    if (FAILED(Ok(s->Lock(nullptr, &d, DDLOCK_WAIT, nullptr)))) return;
    for (DWORD y = 0; y < d.dwHeight; y++) memset(static_cast<BYTE*>(d.lpSurface) + LONG(y) * d.lPitch, int(y + g_round), d.dwWidth);
    s->Unlock(nullptr);
}

Game g_game;  // open while the cases that need one run

// Surfaces of each depth in both memories: filled, locked, blitted (keyed, stretched, mirrored),
// drawn into through a DC, given palettes, clippers and private data.
void Surfaces() {
    static const GUID kTag = {0x6b1d0e1a, 0x51c2, 0x4f0e, {0x9a, 0x11, 0x30, 0x52, 0x77, 0xd0, 0x4c, 0x21}};
    IDirectDraw7* const dd = g_game.dd;
    const int w = 32 + int(g_round * 37 % 400), h = 32 + int(g_round * 53 % 300);
    IDirectDrawPalette* pal = nullptr;
    IDirectDrawClipper* clip = nullptr;
    PALETTEENTRY e[256] = {};
    for (int i = 0; i < 256; i++) e[i].peRed = BYTE(i), e[i].peGreen = BYTE(i + g_round);
    Ok(dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256, e, &pal, nullptr));
    Ok(dd->CreateClipper(0, &clip, nullptr));
    for (DWORD memory : {DDSCAPS_VIDEOMEMORY, DDSCAPS_SYSTEMMEMORY})
        for (int bpp : {8, 16, 32}) {
            IDirectDrawSurface7* const a = Surface(dd, DDSCAPS_OFFSCREENPLAIN | memory, 0, w, h, bpp);
            IDirectDrawSurface7* const b = Surface(dd, DDSCAPS_OFFSCREENPLAIN | memory, 0, h, w, bpp);
            if (a && b) {
                Fill(a, g_round);
                Scribble(b);
                if (bpp == 8 && pal) Ok(a->SetPalette(pal)), Ok(b->SetPalette(pal));
                Ok(b->SetPrivateData(kTag, &g_round, sizeof(g_round), 0));
                DDCOLORKEY key = {1, 1};
                Ok(b->SetColorKey(DDCKEY_SRCBLT, &key));
                RECT all = {0, 0, h, w}, part = {4, 4, 28, 28};
                struct {
                    RGNDATAHEADER head;
                    RECT rects[2];
                } region = {{sizeof(RGNDATAHEADER), RDH_RECTANGLES, 2, 2 * sizeof(RECT), {0, 0, w, h}}, {{0, 0, w / 2, h}, {w / 2, 0, w, h / 2}}};
                if (clip) Ok(clip->SetClipList(reinterpret_cast<RGNDATA*>(&region), 0));
                Ok(a->SetClipper(clip));
                Ok(a->Blt(nullptr, b, &all, DDBLT_KEYSRC | DDBLT_WAIT, nullptr));
                Ok(a->SetClipper(nullptr));
                DDBLTFX fx = {};
                fx.dwSize = sizeof(fx);
                fx.dwDDFX = DDBLTFX_MIRRORLEFTRIGHT;
                Ok(a->Blt(&part, b, &part, DDBLT_DDFX | DDBLT_WAIT, &fx));
                HDC dc = nullptr;
                if (SUCCEEDED(Ok(a->GetDC(&dc)))) {
                    TextOutA(dc, 2, 2, "soak", 4);
                    Ok(a->ReleaseDC(dc));
                }
                if (bpp == 32) Ok(g_game.back->Blt(&part, a, nullptr, DDBLT_WAIT, nullptr));
            }
            if (a) a->Release();
            if (b) b->Release();
        }
    if (clip) clip->Release();
    if (pal) pal->Release();
    g_game.Frame(0x202020, kColors[g_round % 6]);
}

struct TexturedVertex {
    float x, y, z;
    DWORD color;
    float u, v;
};

// Textures of many sizes and formats, with and without smaller levels, managed or not, drawn
// with; vertex buffers, state blocks, lights.
void Textures() {
    IDirect3DDevice7* const dev = g_game.dev;
    IDirectDrawSurface7* tex[6] = {};
    int n = 0;
    for (int bpp : {16, 32}) {
        const int size = 16 << (g_round + DWORD(n)) % 4;
        tex[n++] = Surface(g_game.dd, DDSCAPS_TEXTURE, DDSCAPS2_TEXTUREMANAGE, size, size, bpp, bpp == 32, 4);
        tex[n++] = Surface(g_game.dd, DDSCAPS_TEXTURE, DDSCAPS2_TEXTUREMANAGE, size, 32, bpp);
        tex[n++] = Surface(g_game.dd, DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY, 0, 32, size, bpp);
    }
    DWORD block = 0;
    Ok(dev->CreateStateBlock(D3DSBT_ALL, &block));
    IDirect3DVertexBuffer7* vb = nullptr;
    D3DVERTEXBUFFERDESC vd = {};
    vd.dwSize = sizeof(vd);
    vd.dwFVF = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1;
    vd.dwNumVertices = 100 + g_round % 900;
    Ok(g_game.d3d->CreateVertexBuffer(&vd, &vb, 0));
    const TexturedVertex q[4] = {{-1, 1, 0.5f, 0xFFFFFFFF, 0, 0}, {1, 1, 0.5f, 0xFFFFFFFF, 1, 0},
                                 {-1, -1, 0.5f, 0xFFFFFFFF, 0, 1}, {1, -1, 0.5f, 0xFFFFFFFF, 1, 1}};
    void* p = nullptr;
    if (vb && SUCCEEDED(Ok(vb->Lock(DDLOCK_WAIT | DDLOCK_WRITEONLY, &p, nullptr)))) {
        memcpy(p, q, sizeof(q));
        vb->Unlock();
    }
    D3DLIGHT7 light = {};
    light.dltType = D3DLIGHT_DIRECTIONAL;
    light.dvDirection.z = 1.0f;
    Ok(dev->SetLight(g_round % 64, &light));
    Ok(dev->BeginScene());
    for (IDirectDrawSurface7* t : tex) {
        if (!t) continue;
        Scribble(t);
        Ok(dev->SetTexture(0, t));
        if (vb) Ok(dev->DrawPrimitiveVB(D3DPT_TRIANGLESTRIP, vb, 0, 4, 0));
        Ok(dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, vd.dwFVF, const_cast<TexturedVertex*>(q), 4, 0));
    }
    Ok(dev->EndScene());
    Ok(dev->SetTexture(0, nullptr));
    if (block) Ok(dev->ApplyStateBlock(block)), Ok(dev->DeleteStateBlock(block));
    if (vb) vb->Release();
    for (IDirectDrawSurface7* t : tex)
        if (t) t->Release();
    if (g_round % 8 == 0) g_game.Frame(0x202020, kColors[g_round % 6]);
}

// A render target, Z buffer and device of their own, drawn with and released.
void Devices() {
    const int size = 64 << g_round % 3;
    IDirectDrawSurface7* const rt = Surface(g_game.dd, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY, 0, size, size, 32);
    if (!rt) return;
    DDSURFACEDESC2 zd = {};
    zd.dwSize = sizeof(zd);
    zd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    zd.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | DDSCAPS_VIDEOMEMORY;
    zd.dwWidth = zd.dwHeight = DWORD(size);
    zd.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
    zd.ddpfPixelFormat.dwFlags = DDPF_ZBUFFER;
    zd.ddpfPixelFormat.dwZBufferBitDepth = 16;
    zd.ddpfPixelFormat.dwZBitMask = 0xFFFF;
    IDirectDrawSurface7* z = nullptr;
    if (SUCCEEDED(Ok(g_game.dd->CreateSurface(&zd, &z, nullptr)))) Ok(rt->AddAttachedSurface(z));
    IDirect3DDevice7* dev = nullptr;
    if (SUCCEEDED(Ok(g_game.d3d->CreateDevice(IID_IDirect3DHALDevice, rt, &dev)))) {
        D3DVIEWPORT7 vp = {0, 0, DWORD(size), DWORD(size), 0.0f, 1.0f};
        Ok(dev->SetViewport(&vp));
        Ok(dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE));
        Ok(dev->Clear(0, nullptr, D3DCLEAR_TARGET | (z ? D3DCLEAR_ZBUFFER : 0), g_round, 1.0f, 0));
        const float s = float(size);
        Vertex v[3] = {{0, 0, 0.5f, 1, 0xFFFF0000}, {s, 0, 0.5f, 1, 0xFF00FF00}, {0, s, 0.5f, 1, 0xFF0000FF}};
        Ok(dev->BeginScene());
        Ok(dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, v, 3, 0));
        Ok(dev->EndScene());
        Scribble(rt);
        dev->Release();
    }
    if (z) z->Release();
    rt->Release();
    if (g_round % 8 == 0) g_game.Frame(0x202020, kColors[g_round % 6]);
}

// Direct3D 1 and 2 as the games of 1996 and 1997 use them: a device, viewport, light, materials
// and texture handles, an execute buffer. (A DirectDraw object of their own: DirectDrawCreateEx's
// has Direct3D 7 only.)
void OldDirect3D() {
    IDirectDraw* dd = nullptr;
    if (FAILED(Ok(DirectDrawCreate(nullptr, &dd, nullptr)))) return;
    Ok(dd->SetCooperativeLevel(nullptr, DDSCL_NORMAL));
    DDSURFACEDESC d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
    d.dwWidth = d.dwHeight = 64;
    SetFormat(&d.ddpfPixelFormat, 32);
    IDirectDrawSurface *rt = nullptr, *ts = nullptr;
    IDirect3D* d3d = nullptr;
    IDirect3D2* d3d2 = nullptr;
    IDirect3DDevice* dev = nullptr;
    IDirect3DDevice2* dev2 = nullptr;
    IDirect3DViewport2* vp = nullptr;
    IDirect3DMaterial2* mat = nullptr;
    IDirect3DLight* light = nullptr;
    IDirect3DTexture2* tex = nullptr;
    IDirect3DExecuteBuffer* eb = nullptr;
    HRESULT hr = Ok(dd->CreateSurface(&d, &rt, nullptr));
    d.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
    if (SUCCEEDED(hr)) hr = Ok(dd->CreateSurface(&d, &ts, nullptr));
    if (SUCCEEDED(hr)) hr = Ok(dd->QueryInterface(IID_IDirect3D, reinterpret_cast<void**>(&d3d)));
    if (SUCCEEDED(hr)) hr = Ok(dd->QueryInterface(IID_IDirect3D2, reinterpret_cast<void**>(&d3d2)));
    if (SUCCEEDED(hr)) hr = Ok(d3d2->CreateDevice(IID_IDirect3DHALDevice, rt, &dev2));
    if (SUCCEEDED(hr)) hr = Ok(dev2->QueryInterface(IID_IDirect3DDevice, reinterpret_cast<void**>(&dev)));
    if (SUCCEEDED(hr)) hr = Ok(d3d2->CreateViewport(&vp, nullptr));
    if (SUCCEEDED(hr)) hr = Ok(dev2->AddViewport(vp));
    if (SUCCEEDED(hr)) {
        D3DVIEWPORT2 vd = {};
        vd.dwSize = sizeof(vd);
        vd.dwWidth = vd.dwHeight = 64;
        vd.dvClipX = -1.0f, vd.dvClipY = 1.0f, vd.dvClipWidth = vd.dvClipHeight = 2.0f, vd.dvMaxZ = 1.0f;
        Ok(vp->SetViewport2(&vd));
        Ok(dev2->SetCurrentViewport(vp));
        D3DMATERIAL m = {};
        m.dwSize = sizeof(m);
        m.diffuse.r = m.diffuse.a = 1.0f;
        D3DMATERIALHANDLE hm = 0;
        D3DTEXTUREHANDLE ht = 0;
        if (SUCCEEDED(Ok(d3d2->CreateMaterial(&mat, nullptr)))) Ok(mat->SetMaterial(&m)), Ok(mat->GetHandle(dev2, &hm)), Ok(vp->SetBackground(hm));
        if (SUCCEEDED(Ok(ts->QueryInterface(IID_IDirect3DTexture2, reinterpret_cast<void**>(&tex))))) Ok(tex->GetHandle(dev2, &ht));
        D3DLIGHT l = {};
        l.dwSize = sizeof(l);
        l.dltType = D3DLIGHT_DIRECTIONAL;
        l.dcvColor.r = l.dvDirection.z = 1.0f;
        if (SUCCEEDED(Ok(d3d->CreateLight(&light, nullptr)))) Ok(light->SetLight(&l)), Ok(vp->AddLight(light));
        D3DRECT all;
        all.x1 = all.y1 = 0, all.x2 = all.y2 = 64;
        Ok(vp->Clear(1, &all, D3DCLEAR_TARGET));
        D3DVERTEX q[4] = {};
        for (int i = 0; i < 4; i++) q[i].x = i & 1 ? 1.0f : -1.0f, q[i].y = i & 2 ? -1.0f : 1.0f, q[i].z = 0.5f, q[i].nz = -1.0f;
        Ok(dev2->BeginScene());
        Ok(dev2->SetLightState(D3DLIGHTSTATE_MATERIAL, hm));
        Ok(dev2->SetRenderState(D3DRENDERSTATE_TEXTUREHANDLE, ht));
        Ok(dev2->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DVT_VERTEX, q, 4, 0));
        Ok(dev2->EndScene());
        D3DEXECUTEBUFFERDESC e = {};
        e.dwSize = sizeof(e);
        e.dwFlags = D3DDEB_BUFSIZE;
        e.dwBufferSize = 1024;
        D3DMATRIXHANDLE hx = 0;
        Ok(dev->CreateMatrix(&hx));
        if (SUCCEEDED(Ok(dev->CreateExecuteBuffer(&e, &eb, nullptr))) && SUCCEEDED(Ok(eb->Lock(&e)))) {
            const D3DINSTRUCTION exit = {D3DOP_EXIT, 0, 0};
            memcpy(e.lpData, &exit, sizeof(exit));
            eb->Unlock();
            D3DEXECUTEDATA x = {};
            x.dwSize = sizeof(x);
            x.dwInstructionLength = sizeof(exit);
            Ok(eb->SetExecuteData(&x));
            IDirect3DViewport* vp1 = nullptr;
            if (SUCCEEDED(Ok(vp->QueryInterface(IID_IDirect3DViewport, reinterpret_cast<void**>(&vp1))))) {
                Ok(dev->BeginScene());
                Ok(dev->Execute(eb, vp1, D3DEXECUTE_CLIPPED));
                Ok(dev->EndScene());
                vp1->Release();
            }
        }
        Ok(dev->DeleteMatrix(hx));
        if (light) Ok(vp->DeleteLight(light));
        Ok(dev2->DeleteViewport(vp));
    }
    if (eb) eb->Release();
    if (tex) tex->Release();
    if (light) light->Release();
    if (mat) mat->Release();
    if (vp) vp->Release();
    if (dev) dev->Release();
    if (dev2) dev2->Release();
    if (d3d2) d3d2->Release();
    if (d3d) d3d->Release();
    if (ts) ts->Release();
    if (rt) rt->Release();
    dd->Release();
    if (g_round % 8 == 0) g_game.Frame(0x202020, kColors[g_round % 6]);
}

// The display's mode changed under the game, everything made for it made anew.
void Modes() {
    static const struct {
        int w, h;
    } kModes[] = {{800, 600}, {640, 480}, {1024, 768}, {320, 240}};
    Ok(g_game.Mode(kModes[g_round % 4].w, kModes[g_round % 4].h, true, nullptr));
    if (!g_game.dev) return;
    for (int i = 0; i < 3; i++) g_game.Frame(0x202020, kColors[(g_round + DWORD(i)) % 6]);
}

// A whole game, from its window to its last Release; every other one with a windowed primary.
void Programs() {
    const HWND h = CreateTestWindow("losstest", "soak", PlainWndProc, nullptr, WS_POPUP | WS_VISIBLE, 0, 0, 320, 240);
    if (g_round & 1) {
        Game g;
        Ok(g.Open(h, 640, 480, true));
        if (g.dev)
            for (int i = 0; i < 2; i++) g.Frame(0x202020, kColors[(g_round + DWORD(i)) % 6]);
        g.Close();
    } else {
        IDirectDraw7* dd = nullptr;
        IDirectDrawSurface7* front = nullptr;
        IDirectDrawClipper* clip = nullptr;
        Ok(DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr));
        if (dd) {
            Ok(dd->SetCooperativeLevel(h, DDSCL_NORMAL));
            DDSURFACEDESC2 d = {};
            d.dwSize = sizeof(d);
            d.dwFlags = DDSD_CAPS;
            d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
            Ok(dd->CreateSurface(&d, &front, nullptr));
            Ok(dd->CreateClipper(0, &clip, nullptr));
            if (front && clip) {
                Ok(clip->SetHWnd(0, h));
                Ok(front->SetClipper(clip));
                RECT r = {0, 0, 320, 240};
                Fill(front, 0x4080C0, &r);
            }
            if (clip) clip->Release();
            if (front) front->Release();
            dd->Release();
        }
    }
    DestroyWindow(h);
    Pump();
}

// The Direct3D 9 device lost and got back (reset; a 9Ex one made anew).
void Losses() {
    Lose(0);
    Lose(1);
    for (int i = 0; i < 2; i++) g_game.Frame(0x202020, kColors[i]);
    Lose(2);
    AwaitNewDevice(g_game);
    DWORD ms = 0;
    if (FramesUntilGood(g_game, 240, &ms) < 0) Ok(E_FAIL);
}

// ---- the measuring

// A case's rounds for `seconds`, then its verdict.
void Soak(const char* name, void (*round)(), bool game, bool devices, int seconds) {
    g_error = DD_OK;
    g_errorLine = 0;
    g_round = 0;
    if (game && FAILED(Ok(g_game.Open(g_window, 640, 480, true)))) {
        CHECK(false, "soak: %s: no game to run it in (0x%08lx, line %d)", name, g_error, g_errorLine);
        g_game.Close();
        return;
    }
    static Sample s[kPoints];
    DWORD rounds[kPoints] = {};
    const double start = Now(), length = double(seconds);
    // (The display modes go round in fours, and other sizes with them: each point is after a fourth.)
    for (int p = 0; p < kPoints; p++) {
        const double until = start + length * 0.25 + length * 0.75 * (p + 1) / kPoints;
        const DWORD least = g_round + (p ? 4 : 16);
        while (Now() < until || g_round < least || g_round % 4) {
            Pump();
            round();
            g_round++;
        }
        s[p] = Take();
        rounds[p] = g_round;
    }
    if (game) g_game.Close();
    CHECK(SUCCEEDED(g_error), "soak: %s: %lu rounds, every call answered (0x%08lx, line %d)", name, g_round, g_error, g_errorLine);
    for (int m = 0; m < kMetrics; m++) {
        LONGLONG least[3], most[3];
        for (int t = 0; t < 3; t++) {
            least[t] = most[t] = s[t * kThird].v[m];
            for (int i = 1; i < kThird; i++) {
                least[t] = std::min(least[t], s[t * kThird + i].v[m]);
                most[t] = std::max(most[t], s[t * kThird + i].v[m]);
            }
        }
        const LONGLONG kept = devices && (m == kCommitted || m == kHeaps) ? kDeviceKb * (rounds[kPoints - 1] - rounds[0]) : 0;
        const bool leak = least[2] > most[0] + kMetric[m].slack + kept && most[1] > most[0] && most[2] > most[1];
        char points[kPoints * 21 + 1] = "";
        size_t used = 0;
        for (const Sample& p : s) used += size_t(snprintf(points + used, sizeof(points) - used, " %ld", long(p.v[m])));
        CHECK(!leak, "soak: %s: %s from round %lu to %lu:%s", name, kMetric[m].name, rounds[0], rounds[kPoints - 1], points);
    }
}

}  // namespace

int RunSoak(const char* arguments) {
    char* only = nullptr;
    int seconds = int(strtol(arguments, &only, 10));
    if (seconds <= 0) seconds = 8;
    while (*only == ' ') only++;
    g_window = MakeWindow();
    // (A game first, as RunLoss: it loads the Direct3D 9 dd2d9 uses.)
    if (FAILED(g_game.Open(g_window, 640, 480, true))) {
        CHECK(false, "soak: a Direct3D 7 game opened");
        return g_fail;
    }
    g_game.Frame(0, 0xFFFFFF);
    const bool shim = Shim();
    g_game.Close();
    if (!shim) fprintf(g_out, "SKIP soak: dfshim.dll isn't the d3d9.dll in use: no lost devices, no count of Direct3D 9's objects\n");
    static const struct {
        const char* name;
        void (*round)();
        bool game, devices, shim;  // runs in a game already open; makes a Direct3D 9 device a round; needs dfshim.dll
    } kCases[] = {{"surfaces", Surfaces, true, false, false},
                  {"textures", Textures, true, false, false},
                  {"devices", Devices, true, false, false},
                  {"old Direct3D (1 and 2)", OldDirect3D, true, true, false},
                  {"modes", Modes, true, false, false},
                  {"whole games", Programs, false, true, false},
                  {"lost devices", Losses, true, true, true}};
    for (const auto& c : kCases)
        if (!strncmp(c.name, only, strlen(only)) && (shim || !c.shim)) Soak(c.name, c.round, c.game, c.devices, seconds);
    DestroyWindow(g_window);
    return g_fail;
}
