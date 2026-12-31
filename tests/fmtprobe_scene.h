// What fmtprobe's drawing sections share: a target, a device on it, vertices, the pixels read back.
#pragma once
#include "fmtprobe2.h"

#include <algorithm>
#include <cstdarg>

static const Rgb kA8888 = {"8-8-8-8", 32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000};

// What a target is tried in, in this order (a Voodoo3 draws in 16 bits only).
static const Rgb* const kTargets[] = {&kX888, &k565, nullptr};
inline const char* FormatName(const Rgb* f) { return f ? f->name : "the display's format"; }

struct DeviceKind {
    const char* name;
    const GUID* guid;
    bool hardware;
};

inline DWORD Bits(float f) {
    DWORD d;
    memcpy(&d, &f, 4);
    return d;
}

inline D3DMATRIX Identity() {
    D3DMATRIX m;
    memset(&m, 0, sizeof(m));
    m._11 = m._22 = m._33 = m._44 = 1.0f;
    return m;
}

// A square target's pixels, read at once (a lock for each pixel is slow on a card).
struct Picture {
    static constexpr int kMost = 128;
    int size, bytes;
    DWORD g;  // the green mask
    DWORD px[kMost * kMost];

    template <class Surface, class Desc> HRESULT Read(Surface* s, int n) {
        Desc d;
        memset(&d, 0, sizeof(d));
        d.dwSize = sizeof(d);
        size = n;
        memset(px, 0, sizeof(px));
        const HRESULT hr = s->Lock(nullptr, &d, DDLOCK_WAIT | DDLOCK_READONLY, nullptr);
        if (FAILED(hr)) return hr;
        bytes = int(d.ddpfPixelFormat.dwRGBBitCount / 8);
        g = d.ddpfPixelFormat.dwGBitMask;
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++)
                memcpy(&px[y * n + x], static_cast<const BYTE*>(d.lpSurface) + y * d.lPitch + x * bytes, size_t(bytes));
        s->Unlock(nullptr);
        return hr;
    }
    DWORD At(int x, int y) const { return px[y * size + x]; }
};
inline Picture g_picture;

// What was drawn, a hex digit for each pixel's green (its top four bits); rows with nothing left out.
inline void Greens(const char* name, HRESULT hr, int w, int h) {
    P("    %s (0x%08lx):", name, hr);
    int shift = 0;
    while (shift < 31 && !(g_picture.g >> shift & 1)) shift++;
    int width = 0;
    while (shift + width < 32 && (g_picture.g >> (shift + width) & 1)) width++;
    for (int y = 0; y < h; y++) {
        bool any = false;
        for (int x = 0; x < w; x++) any = any || (g_picture.At(x, y) & g_picture.g);
        if (!any) continue;
        P("\n      %2d ", y);
        for (int x = 0; x < w; x++) {
            const DWORD v = (g_picture.At(x, y) & g_picture.g) >> shift;
            const DWORD d = width >= 4 ? v >> (width - 4) : v;
            P("%c", v ? "0123456789abcdef"[d ? d : 1] : '.');
        }
    }
    P("\n");
}

// The box around what was drawn, "x0,y0-x1,y1" (both included), and the pixels in it.
inline void PrintBox(const char* name, HRESULT hr) {
    int x0 = 1000, y0 = 1000, x1 = -1, y1 = -1, count = 0;
    for (int y = 0; y < g_picture.size; y++)
        for (int x = 0; x < g_picture.size; x++)
            if (g_picture.At(x, y) & 0xFFFFFF) {
                x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y), count++;
            }
    P("    %-64s", name);
    if (hr) P(" 0x%08lx", hr);
    if (count) P(" %d,%d-%d,%d, %d pixels, %lx\n", x0, y0, x1, y1, count, g_picture.At((x0 + x1) / 2, (y0 + y1) / 2));
    else P(" nothing\n");
}

// ---------------------------------------------------------------- Direct3D 7

struct Stage {
    DWORD cop, ca1, ca2, aop, aa1, aa2;
    int tex;  // -1: none
};
struct Tl {
    float x, y, z, rhw;
    DWORD diffuse, specular;
    float u, v;
};
static const DWORD kTlFvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1;

// What the Direct3D 7 cases draw with.
struct Scene {
    IDirectDraw7* dd;
    IDirect3DDevice7* dev;
    IDirectDrawSurface7* rt;
    int size;

    void Rs(D3DRENDERSTATETYPE s, DWORD v) const { dev->SetRenderState(s, v); }
    void Ts(DWORD stage, D3DTEXTURESTAGESTATETYPE s, DWORD v) const { dev->SetTextureStageState(stage, s, v); }
    void SetStage(DWORD n, const Stage& s) const {
        Ts(n, D3DTSS_COLOROP, s.cop);
        Ts(n, D3DTSS_COLORARG1, s.ca1);
        Ts(n, D3DTSS_COLORARG2, s.ca2);
        Ts(n, D3DTSS_ALPHAOP, s.aop);
        Ts(n, D3DTSS_ALPHAARG1, s.aa1);
        Ts(n, D3DTSS_ALPHAARG2, s.aa2);
    }
    // Vertex colours alone.
    void Plain() const {
        const DWORD T = D3DTA_TEXTURE, D = D3DTA_DIFFUSE;
        SetStage(0, {D3DTOP_SELECTARG2, T, D, D3DTOP_SELECTARG2, T, D, -1});
        SetStage(1, {D3DTOP_DISABLE, T, D, D3DTOP_DISABLE, T, D, -1});
        dev->SetTexture(0, nullptr);
        dev->SetTexture(1, nullptr);
    }
    HRESULT Quad(float x, float y, float w, float h, DWORD diffuse, DWORD specular, float z = 0.5f, float rhw = 1.0f) const {
        Tl q[4] = {{x, y, z, rhw, diffuse, specular, 0, 0}, {x + w, y, z, rhw, diffuse, specular, 1, 0},
                   {x, y + h, z, rhw, diffuse, specular, 0, 1}, {x + w, y + h, z, rhw, diffuse, specular, 1, 1}};
        return dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, kTlFvf, q, 4, 0);
    }
    void Viewport(int x, int y, int w) const {
        D3DVIEWPORT7 vp = {DWORD(x), DWORD(y), DWORD(w), DWORD(w), 0.0f, 1.0f};
        dev->SetViewport(&vp);
    }
    void Clear(DWORD c = 0) const { dev->Clear(0, nullptr, D3DCLEAR_TARGET, c, 1.0f, 0); }
    bool Read() const {
        const HRESULT hr = g_picture.Read<IDirectDrawSurface7, DDSURFACEDESC2>(rt, size);
        if (FAILED(hr)) P("    (the target could not be read: 0x%08lx)\n", hr);
        return SUCCEEDED(hr);
    }
};

// A Direct3D 7 device of `k` on a target of the first format it takes: 8-8-8-8 (`alpha`), then kTargets.
inline bool Open(IDirectDraw7* dd, IDirect3D7* d3d, const DeviceKind& k, int size, bool alpha, Scene* s) {
    const DWORD caps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | (k.hardware ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
    HRESULT hr = E_FAIL;
    for (int i = alpha ? -1 : 0; i < 3; i++) {
        const Rgb* const f = i < 0 ? &kA8888 : kTargets[i];
        s->dd = dd;
        s->size = size;
        s->dev = nullptr;
        s->rt = Make(dd, caps, size, size, f, &hr);
        if (s->rt) hr = d3d->CreateDevice(*k.guid, s->rt, &s->dev);
        if (s->dev) {
            P("\n  %s device, a target of %s:\n", k.name, FormatName(f));
            s->Viewport(0, 0, size);
            s->Rs(D3DRENDERSTATE_ZENABLE, FALSE);
            s->Rs(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
            s->Rs(D3DRENDERSTATE_LIGHTING, FALSE);
            s->Rs(D3DRENDERSTATE_DITHERENABLE, FALSE);
            s->Plain();
            return true;
        }
        if (s->rt) s->rt->Release();
        s->rt = nullptr;
    }
    P("\n  %s device: none (0x%08lx)\n", k.name, hr);
    return false;
}
inline void Close(Scene* s) {
    if (s->dev) s->dev->Release();
    if (s->rt) s->rt->Release();
}

static const DeviceKind kDevices7[] = {{"RGB", &IID_IDirect3DRGBDevice, false},
                                       {"Reference", &IID_IDirect3DRefDevice, false},
                                       {"HAL", &IID_IDirect3DHALDevice, true},
                                       {"T&L HAL", &IID_IDirect3DTnLHalDevice, true}};

// Every kind of device in turn, each with a scene of its own.
template <class Draw> void EachDevice7(IDirectDraw7* dd, const char* title, int size, bool alpha, const Draw& draw) {
    P("\n%s:\n", title);
    IDirect3D7* d3d = nullptr;
    dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
    for (const DeviceKind& k : kDevices7) {
        Scene s = {};
        if (!d3d || !Open(dd, d3d, k, size, alpha, &s)) continue;
        draw(s, k.hardware);
        for (DWORD i = 0; i < 8; i++) s.dev->SetTexture(i, nullptr);
        Close(&s);
    }
    if (d3d) d3d->Release();
}

// Cases drawn each into a cell of its own of a 128x128 target, 16 pixels square, and printed
// together: the call's result, then the pixels asked for.
struct Sheet {
    static constexpr int kCell = 16, kCells = 64;
    struct Point {
        int x, y;
    };
    const Scene& s;
    int n = 0;
    char names[kCells][72];
    HRESULT results[kCells];

    explicit Sheet(const Scene& scene) : s(scene) {}
    void Begin(DWORD background = 0) {
        n = 0;
        s.Viewport(0, 0, s.size);
        s.Clear(background);
        s.dev->BeginScene();
    }
    float X() const { return float(n % 8 * kCell); }
    float Y() const { return float(n / 8 * kCell); }
    void CellViewport() const { s.Viewport(n % 8 * kCell, n / 8 * kCell, kCell); }
    void Done(HRESULT hr, const char* format, ...) __attribute__((format(printf, 3, 4))) {
        if (n >= kCells) return;
        va_list a;
        va_start(a, format);
        vsnprintf(names[n], sizeof(names[n]), format, a);
        va_end(a);
        results[n++] = hr;
    }
    void End(std::initializer_list<Point> points = {{8, 8}}) {
        s.dev->EndScene();
        s.Viewport(0, 0, s.size);
        if (!s.Read()) return;
        for (int i = 0; i < n; i++) {
            P("    %-56s", names[i]);
            if (results[i]) P(" 0x%08lx", results[i]);
            for (const Point& p : points) P(" %lx", g_picture.At(i % 8 * kCell + p.x, i / 8 * kCell + p.y));
            P("\n");
        }
    }
    // A whole row of each cell, runs of one value as "value*count".
    void EndRows(int y) {
        s.dev->EndScene();
        s.Viewport(0, 0, s.size);
        if (!s.Read()) return;
        for (int i = 0; i < n; i++) {
            P("    %-44s", names[i]);
            if (results[i]) P(" 0x%08lx", results[i]);
            Runs(i % 8 * kCell, i / 8 * kCell + y, kCell);
            P("\n");
        }
    }
    static void Runs(int x, int y, int count) {
        for (int i = 0; i < count;) {
            const DWORD v = g_picture.At(x + i, y);
            int same = 1;
            while (i + same < count && g_picture.At(x + i + same, y) == v) same++;
            P(same > 1 ? " %lx*%d" : " %lx", v, same);
            i += same;
        }
    }
};

// A 64x64 target for the older devices, in format `f` (the display's: null).
inline HRESULT OldTarget(IDirectDraw* dd, bool hardware, const Rgb* f, IDirectDrawSurface** rt) {
    DDSURFACEDESC d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | (f ? DDSD_PIXELFORMAT : 0);
    d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | (hardware ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
    d.dwWidth = d.dwHeight = 64;
    if (f) SetFormat(&d.ddpfPixelFormat, *f);
    return dd->CreateSurface(&d, rt, nullptr);
}

static const DeviceKind kOldDevices[] = {{"RGB", &IID_IDirect3DRGBDevice, false},
                                         {"MMX", &IID_IDirect3DMMXDevice, false},
                                         {"Ramp", &IID_IDirect3DRampDevice, false},
                                         {"HAL", &IID_IDirect3DHALDevice, true}};

// An execute buffer as it is written.
struct Buffer {
    BYTE* base;
    BYTE* p;
    void Put(const void* what, size_t n) {
        memcpy(p, what, n);
        p += n;
    }
    void Op(BYTE op, size_t size, WORD count) {
        const D3DINSTRUCTION i = {op, BYTE(size), count};
        Put(&i, sizeof(i));
    }
    void Vertices(DWORD flags, WORD start, DWORD count) {
        D3DPROCESSVERTICES v;
        memset(&v, 0, sizeof(v));
        v.dwFlags = flags, v.wStart = v.wDest = start, v.dwCount = count;
        Put(&v, sizeof(v));
    }
    void State(BYTE op, DWORD state, DWORD value) {
        const DWORD s[2] = {state, value};
        Op(op, sizeof(D3DSTATE), 1);
        Put(s, sizeof(s));
    }
    void Quad(WORD first) {
        Op(D3DOP_TRIANGLE, sizeof(D3DTRIANGLE), 2);
        for (WORD t = 0; t < 2; t++) {
            D3DTRIANGLE r;
            memset(&r, 0, sizeof(r));
            r.v1 = WORD(first + t), r.v2 = WORD(first + 1 + t), r.v3 = WORD(first + 2 + t);
            Put(&r, sizeof(r));
        }
    }
};
