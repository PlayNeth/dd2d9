// fmtprobe: how Direct3D 7 fills, orders and masks pixels:
//   - flat and Gouraud shading, with the vertices' rhw apart, and which way round is culled;
//   - depth: the comparisons, the words written, viewports' depth ranges, ZBIAS, stencil;
//   - lines without their last pixel, line and stipple patterns, dithering, the rounding to 16
//     bits, the blend factors that read the target's alpha.
#include "fmtprobe_scene.h"

namespace {

HRESULT Triangles(const Scene& s, D3DPRIMITIVETYPE type, const Tl* v, int n, const WORD* index = nullptr, int indices = 0) {
    return index ? s.dev->DrawIndexedPrimitive(type, kTlFvf, const_cast<Tl*>(v), DWORD(n), const_cast<WORD*>(index), DWORD(indices), 0)
                 : s.dev->DrawPrimitive(type, kTlFvf, const_cast<Tl*>(v), DWORD(n), 0);
}

// ---------------------------------------------------------------- shading and culling

const DWORD kFour[6] = {0x80C02010, 0x4020B030, 0xC03040D0, 0x20E0E040, 0x60606060, 0xA01090F0};
const DWORD kFourSpec[6] = {0x00100000, 0x00001000, 0x00000010, 0x00080800, 0, 0};

void Shading(const Scene& s, bool) {
    Sheet sheet(s);
    struct Shape {
        const char* name;
        D3DPRIMITIVETYPE type;
        int n;
        float xy[12];
        int indices;
        WORD index[6];
    };
    static const Shape kShapes[] = {
        {"list", D3DPT_TRIANGLELIST, 6, {0, 0, 16, 0, 0, 16, 16, 0, 16, 16, 0, 16}, 0, {}},
        {"strip", D3DPT_TRIANGLESTRIP, 4, {0, 0, 16, 0, 0, 16, 16, 16}, 0, {}},
        {"fan", D3DPT_TRIANGLEFAN, 4, {0, 0, 16, 0, 16, 16, 0, 16}, 0, {}},
        {"indexed list 1 3 0, 2 0 3", D3DPT_TRIANGLELIST, 4, {0, 0, 16, 0, 0, 16, 16, 16}, 6, {1, 3, 0, 2, 0, 3}},
        {"indexed strip 2 0 3 1", D3DPT_TRIANGLESTRIP, 4, {0, 0, 16, 0, 0, 16, 16, 16}, 4, {2, 0, 3, 1}},
        {"line list", D3DPT_LINELIST, 4, {1, 4.5f, 15, 4.5f, 1, 12.5f, 15, 12.5f}, 0, {}},
        {"line strip", D3DPT_LINESTRIP, 3, {1, 4.5f, 15, 4.5f, 15, 12.5f}, 0, {}}};
    for (const DWORD specular : {0u, 1u}) {
        P("   Flat shading%s, at 4,4 and 12,12 (and 4,12 and 12,4):\n", specular ? ", with the vertices' specular" : "");
        s.Rs(D3DRENDERSTATE_SPECULARENABLE, specular);
        s.Rs(D3DRENDERSTATE_SHADEMODE, D3DSHADE_FLAT);
        sheet.Begin();
        for (const Shape& c : kShapes) {
            Tl v[6];
            for (int i = 0; i < c.n; i++)
                v[i] = {sheet.X() + c.xy[2 * i], sheet.Y() + c.xy[2 * i + 1], 0.5f, 1, kFour[i], kFourSpec[i], 0, 0};
            sheet.Done(Triangles(s, c.type, v, c.n, c.indices ? c.index : nullptr, c.indices), "%s", c.name);
        }
        sheet.End({{4, 4}, {12, 12}, {4, 12}, {12, 4}});
    }
    s.Rs(D3DRENDERSTATE_SPECULARENABLE, FALSE);
    P("   Gouraud: a quad of 80c02010 4020b030 c03040d0 20e0e040, along row 8 and column 8:\n");
    static const DWORD kModes[] = {D3DSHADE_GOURAUD, D3DSHADE_PHONG};
    for (const DWORD mode : kModes) {
        s.Rs(D3DRENDERSTATE_SHADEMODE, mode);
        for (const DWORD perspective : {1u, 0u}) {
            s.Rs(D3DRENDERSTATE_TEXTUREPERSPECTIVE, perspective);
            sheet.Begin();
            for (int way = 0; way < 3; way++) {  // rhw the same; four times it at the right; at the bottom
                Tl v[4];
                for (int i = 0; i < 4; i++) {
                    const bool far4 = way == 1 ? i & 1 : way == 2 && (i & 2);
                    v[i] = {sheet.X() + float(i & 1) * 16, sheet.Y() + float(i >> 1) * 16, 0.5f, far4 ? 0.25f : 1.0f, kFour[i], 0, 0, 0};
                }
                static const char* const kWays[] = {"rhw 1", "rhw 0.25 at the right", "rhw 0.25 at the bottom"};
                sheet.Done(Triangles(s, D3DPT_TRIANGLESTRIP, v, 4), "%s%s, %s", mode == D3DSHADE_PHONG ? "Phong, " : "",
                           perspective ? "perspective" : "TEXTUREPERSPECTIVE off", kWays[way]);
            }
            sheet.End({{0, 8}, {4, 8}, {8, 8}, {12, 8}, {15, 8}, {8, 0}, {8, 4}, {8, 12}, {8, 15}});
        }
    }
    s.Rs(D3DRENDERSTATE_SHADEMODE, D3DSHADE_GOURAUD);
    s.Rs(D3DRENDERSTATE_TEXTUREPERSPECTIVE, TRUE);
    P("   Culling, the two triangles of each (at 4,4 and 12,12; 0: culled):\n");
    static const char* const kCull[] = {"", "NONE", "CW", "CCW"};
    sheet.Begin();
    for (DWORD cull = D3DCULL_NONE; cull <= D3DCULL_CCW; cull++) {
        s.Rs(D3DRENDERSTATE_CULLMODE, cull);
        for (const Shape& c : kShapes) {
            if (c.type < D3DPT_TRIANGLELIST) continue;
            Tl v[6];
            for (int i = 0; i < c.n; i++) v[i] = {sheet.X() + c.xy[2 * i], sheet.Y() + c.xy[2 * i + 1], 0.5f, 1, 0xFFFFFFFF, 0, 0, 0};
            sheet.Done(Triangles(s, c.type, v, c.n, c.indices ? c.index : nullptr, c.indices), "%s, %s", kCull[cull], c.name);
        }
        // Untransformed, clockwise and not, through a projection that keeps its side and one that mirrors.
        for (int way = 0; way < 4; way++) {
            D3DMATRIX m = Identity();
            if (way & 2) m._11 = -1;
            s.dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &m);
            struct {
                float x, y, z;
                DWORD c;
            } q[4];
            for (int i = 0; i < 4; i++) {
                const bool right = (way & 1) ? !(i & 1) : i & 1;
                q[i] = {right ? 1.0f : -1.0f, i & 2 ? -1.0f : 1.0f, 0.5f, 0xFFFFFFFF};
            }
            sheet.CellViewport();
            sheet.Done(s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_DIFFUSE, q, 4, 0), "%s, untransformed %s%s", kCull[cull],
                       way & 1 ? "counterclockwise" : "clockwise", way & 2 ? ", mirrored" : "");
            s.Viewport(0, 0, s.size);
        }
    }
    sheet.End({{4, 4}, {12, 12}});
    D3DMATRIX id = Identity();
    s.dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &id);
    s.Rs(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
}

// ---------------------------------------------------------------- depth and stencil

struct DepthFormat {
    const char* name;
    DWORD bits, zMask, stencilBits, stencilMask;
};
const DepthFormat kDepths[] = {{"16 bits", 16, 0xFFFF, 0, 0},
                               {"24 bits in 32", 32, 0xFFFFFF, 0, 0},
                               {"24 bits and 8 of stencil", 32, 0xFFFFFF, 8, 0xFF000000},
                               {"8 of stencil and 24 bits above", 32, 0xFFFFFF00, 8, 0xFF},
                               {"32 bits", 32, 0xFFFFFFFF, 0, 0}};

IDirectDrawSurface7* Depth(const Scene& s, bool hardware, const DepthFormat& f, HRESULT* hr) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | (hardware ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
    d.dwWidth = d.dwHeight = DWORD(s.size);
    d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
    d.ddpfPixelFormat.dwFlags = DDPF_ZBUFFER | (f.stencilBits ? DDPF_STENCILBUFFER : 0);
    d.ddpfPixelFormat.dwZBufferBitDepth = f.bits;
    d.ddpfPixelFormat.dwStencilBitDepth = f.stencilBits;
    d.ddpfPixelFormat.dwZBitMask = f.zMask;
    d.ddpfPixelFormat.dwStencilBitMask = f.stencilMask;
    IDirectDrawSurface7* z = nullptr;
    *hr = s.dd->CreateSurface(&d, &z, nullptr);
    if (!z) return nullptr;
    *hr = s.rt->AddAttachedSurface(z);
    if (SUCCEEDED(*hr)) *hr = s.dev->SetRenderTarget(s.rt, 0);
    if (SUCCEEDED(*hr)) return z;
    s.rt->DeleteAttachedSurface(0, z);
    z->Release();
    return nullptr;
}

// The depth buffer's words at `x`,`y` of the first `n` cells.
void PrintWords(IDirectDrawSurface7* z, int n, int x = 8, int y = 8) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    const HRESULT hr = z->Lock(nullptr, &d, DDLOCK_WAIT | DDLOCK_READONLY, nullptr);
    if (FAILED(hr)) {
        P(" (not locked: 0x%08lx)", hr);
        return;
    }
    const DWORD bytes = d.ddpfPixelFormat.dwZBufferBitDepth / 8;
    for (int i = 0; i < n; i++) {
        DWORD v = 0;
        memcpy(&v, static_cast<const BYTE*>(d.lpSurface) + (i / 8 * 16 + y) * d.lPitch + (i % 8 * 16 + x) * int(bytes), bytes);
        P(" %lx", v);
    }
    z->Unlock(nullptr);
}

void ZFunctions(const Scene& s) {
    static const char* const kNames[] = {"", "NEVER", "LESS", "EQUAL", "LESSEQUAL", "GREATER", "NOTEQUAL", "GREATEREQUAL", "ALWAYS"};
    static const float kZ[] = {0.25f, 0.5f, 0.75f};
    Sheet sheet(s);
    s.Rs(D3DRENDERSTATE_ZENABLE, D3DZB_TRUE);
    s.Rs(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
    sheet.Begin();
    s.Rs(D3DRENDERSTATE_ZFUNC, D3DCMP_ALWAYS);
    s.Quad(0, 0, 128, 128, 0xFF404040, 0, 0.5f);
    for (DWORD f = D3DCMP_NEVER; f <= D3DCMP_ALWAYS; f++) {
        s.Rs(D3DRENDERSTATE_ZFUNC, f);
        HRESULT hr = 0;
        for (int i = 0; i < 3; i++) hr = s.Quad(sheet.X() + float(i) * 5, sheet.Y(), 5, 16, 0xFFFFFFFF, 0, kZ[i]);
        sheet.Done(hr, "ZFUNC %s, 0.25 0.5 0.75 over 0.5", kNames[f]);
    }
    sheet.End({{2, 8}, {7, 8}, {12, 8}});
}

void DepthValues(const Scene& s, IDirectDrawSurface7* z) {
    static const float kZ[] = {0.0f, 0.00001f, 0.1f, 1.0f / 3, 0.5f, 0.75f, 0.99999f, 1.0f};
    s.Rs(D3DRENDERSTATE_ZENABLE, D3DZB_TRUE);
    s.Rs(D3DRENDERSTATE_ZFUNC, D3DCMP_ALWAYS);
    s.Rs(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
    const auto clear = [&] { s.dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 1.0f, 0); };
    clear();
    s.dev->BeginScene();
    for (int i = 0; i < 8; i++) s.Quad(float(i) * 16, 0, 16, 16, 0xFFFFFFFF, 0, kZ[i]);
    s.dev->EndScene();
    P("    transformed at 0, 0.00001, 0.1, 1/3, 0.5, 0.75, 0.99999, 1:");
    PrintWords(z, 8);
    P("\n    the same untransformed, through a viewport from 0.25 to 0.75:");
    clear();
    s.dev->BeginScene();
    const auto ndc = [&](float at) {
        struct {
            float x, y, z;
            DWORD c;
        } q[4];
        for (int c = 0; c < 4; c++) q[c] = {c & 1 ? 1.0f : -1.0f, c & 2 ? -1.0f : 1.0f, at, 0xFFFFFFFF};
        return s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_DIFFUSE, q, 4, 0);
    };
    for (int i = 0; i < 8; i++) {
        D3DVIEWPORT7 vp = {DWORD(i) * 16, 0, 16, 16, 0.25f, 0.75f};
        s.dev->SetViewport(&vp);
        ndc(kZ[i]);
    }
    P(" (transformed, 0.1, through it:");
    s.dev->EndScene();
    D3DVIEWPORT7 vp = {0, 16, 16, 16, 0.25f, 0.75f};
    s.dev->SetViewport(&vp);
    s.dev->BeginScene();
    s.Quad(0, 16, 16, 16, 0xFFFFFFFF, 0, 0.1f);
    s.dev->EndScene();
    PrintWords(z, 1, 8, 24);
    P(")");
    PrintWords(z, 8);
    vp = {0, 0, 16, 16, 0.75f, 0.25f};
    const HRESULT back = s.dev->SetViewport(&vp);
    s.dev->BeginScene();
    ndc(0.1f);
    s.dev->EndScene();
    P("\n    a viewport from 0.75 to 0.25 (0x%08lx), 0.1:", back);
    PrintWords(z, 1);
    s.Viewport(0, 0, s.size);
    P("\n    ZWRITEENABLE off, ZENABLE off, ZENABLE_USEW with rhw 0.5 (over 1.0):");
    clear();
    s.dev->BeginScene();
    s.Rs(D3DRENDERSTATE_ZWRITEENABLE, FALSE);
    s.Quad(0, 0, 16, 16, 0xFFFFFFFF, 0, 0.5f);
    s.Rs(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
    s.Rs(D3DRENDERSTATE_ZENABLE, FALSE);
    s.Quad(16, 0, 16, 16, 0xFFFFFFFF, 0, 0.5f);
    s.Rs(D3DRENDERSTATE_ZENABLE, D3DZB_USEW);
    s.Quad(32, 0, 16, 16, 0xFFFFFFFF, 0, 0.25f, 0.5f);
    s.dev->EndScene();
    s.Rs(D3DRENDERSTATE_ZENABLE, D3DZB_TRUE);
    PrintWords(z, 3);
    // A slope: z from 0 to 1 across 128 pixels, and down.
    P("\n    a quad's z from 0 to 1 across 128 pixels, at pixels 8, 24, 40...:");
    clear();
    s.dev->BeginScene();
    Tl v[4];
    for (int i = 0; i < 4; i++) v[i] = {float(i & 1) * 128, float(i >> 1) * 128, float(i & 1), 1, 0xFFFFFFFF, 0, 0, 0};
    s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, kTlFvf, v, 4, 0);
    s.dev->EndScene();
    PrintWords(z, 8);
    P("\n    the clear's 0, 0.1, 0.5, 0.75, 1:");
    for (const float at : {0.0f, 0.1f, 0.5f, 0.75f, 1.0f}) {
        s.dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, at, 0);
        PrintWords(z, 1);
    }
    P("\n");
}

// How far behind a surface at 0.5 another is still drawn over it, for a ZBIAS (its first, 0: the
// buffer's own steps): distances of 2^-24 * 2^(n/4).
void Bias(const Scene& s, bool sloped, bool transformed, bool write = true) {
    static const DWORD kBias[] = {0, 1, 2, 3, 4, 8, 15, 16};
    const float slope = sloped ? 1.0f / 1024 : 0;  // a pixel down
    s.Rs(D3DRENDERSTATE_ZENABLE, D3DZB_TRUE);
    s.Rs(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
    s.Rs(D3DRENDERSTATE_ZFUNC, D3DCMP_ALWAYS);
    s.Rs(D3DRENDERSTATE_ZBIAS, 0);
    s.Viewport(0, 0, s.size);
    s.Clear();
    s.dev->BeginScene();
    const auto quad = [&](float x, float y, float w, float h, float z, DWORD c) {
        Tl v[4];
        for (int i = 0; i < 4; i++)
            v[i] = {x + float(i & 1) * w, y + float(i >> 1) * h, z + (y + float(i >> 1) * h) * slope, 1, c, 0, 0, 0};
        if (transformed) {
            s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, kTlFvf, v, 4, 0);
            return;
        }
        struct {
            float x, y, z;
            DWORD c;
        } q[4];
        for (int i = 0; i < 4; i++) q[i] = {v[i].x / 64 - 1, 1 - v[i].y / 64, v[i].z, c};
        s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_DIFFUSE, q, 4, 0);
    };
    quad(0, 0, 128, 128, 0.5f, 0xFF000000);
    s.Rs(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
    s.Rs(D3DRENDERSTATE_ZWRITEENABLE, write);
    float distance[64];
    float quarter = 1.0f / 16777216.0f;
    static const float kSteps[4] = {1.0f, 1.18920712f, 1.41421356f, 1.68179283f};
    for (int i = 0; i < 64; i++) {
        distance[i] = quarter * kSteps[i % 4];
        if (i % 4 == 3) quarter *= 2;
    }
    for (int b = 0; b < 8; b++) {
        s.Rs(D3DRENDERSTATE_ZBIAS, kBias[b]);
        for (int i = 0; i < 64; i++) quad(float(i) * 2, float(b) * 16, 2, 16, 0.5f + distance[i], 0xFFFFFFFF);
    }
    s.dev->EndScene();
    s.Rs(D3DRENDERSTATE_ZBIAS, 0);
    s.Rs(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
    if (!s.Read()) return;
    P("    ZBIAS, %s, %s%s; drawn up to this far behind:", transformed ? "transformed" : "untransformed",
      sloped ? "sloped 1/1024 a pixel" : "flat", write ? "" : ", ZWRITEENABLE off");
    for (int b = 0; b < 8; b++) {
        int last = -1;
        for (int i = 0; i < 64; i++)
            if (g_picture.At(i * 2, b * 16 + 8) & 0xFFFFFF) last = i;
        if (last < 0) P(" %lu: none", kBias[b]);
        else P(" %lu: %.4g", kBias[b], double(distance[last]));
    }
    P("\n");
}

void Stencil(const Scene& s, IDirectDrawSurface7* z) {
    static const char* const kOps[] = {"", "KEEP", "ZERO", "REPLACE", "INCRSAT", "DECRSAT", "INVERT", "INCR", "DECR"};
    s.Rs(D3DRENDERSTATE_ZENABLE, D3DZB_TRUE);
    s.Rs(D3DRENDERSTATE_ZWRITEENABLE, FALSE);
    s.Rs(D3DRENDERSTATE_STENCILENABLE, TRUE);
    s.Rs(D3DRENDERSTATE_STENCILMASK, 0xFFFFFFFF);
    s.Rs(D3DRENDERSTATE_STENCILWRITEMASK, 0xFFFFFFFF);
    // Each op as the pass, the depth fail and the stencil fail, on 0, 0x81 and 0xff.
    for (const DWORD before : {0u, 0x81u, 0xFFu}) {
        P("    stencil %02lx, the reference 5a; pass, depth fail, stencil fail of\n     ", before);
        for (DWORD op = D3DSTENCILOP_KEEP; op <= D3DSTENCILOP_DECR; op++) {
            s.dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 0.5f, before);
            s.Rs(D3DRENDERSTATE_STENCILREF, 0x5A);
            s.dev->BeginScene();
            for (int way = 0; way < 3; way++) {
                s.Rs(D3DRENDERSTATE_STENCILFUNC, way == 2 ? D3DCMP_NEVER : D3DCMP_ALWAYS);
                s.Rs(D3DRENDERSTATE_ZFUNC, way == 1 ? D3DCMP_NEVER : D3DCMP_ALWAYS);
                s.Rs(D3DRENDERSTATE_STENCILPASS, way == 0 ? op : DWORD(D3DSTENCILOP_KEEP));
                s.Rs(D3DRENDERSTATE_STENCILZFAIL, way == 1 ? op : DWORD(D3DSTENCILOP_KEEP));
                s.Rs(D3DRENDERSTATE_STENCILFAIL, way == 2 ? op : DWORD(D3DSTENCILOP_KEEP));
                s.Quad(float(way) * 16, 0, 16, 16, 0xFFFFFFFF, 0);
            }
            s.dev->EndScene();
            P(" %s", kOps[op]);
            PrintWords(z, 3);
            P(op % 4 ? ";" : "\n     ");
        }
        P("\n");
    }
    // The comparisons: the reference against the buffer, through a mask; and a write mask.
    Sheet sheet(s);
    s.Rs(D3DRENDERSTATE_ZFUNC, D3DCMP_ALWAYS);
    s.Rs(D3DRENDERSTATE_STENCILPASS, D3DSTENCILOP_KEEP);
    s.Rs(D3DRENDERSTATE_STENCILZFAIL, D3DSTENCILOP_KEEP);
    s.Rs(D3DRENDERSTATE_STENCILFAIL, D3DSTENCILOP_KEEP);
    s.dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 1.0f, 0x35);
    sheet.Begin();
    for (DWORD f = D3DCMP_NEVER; f <= D3DCMP_ALWAYS; f++)
        for (const DWORD mask : {0xFFFFFFFFu, 0x0Fu}) {
            s.Rs(D3DRENDERSTATE_STENCILFUNC, f);
            s.Rs(D3DRENDERSTATE_STENCILMASK, mask);
            HRESULT hr = 0;
            static const DWORD kRef[3] = {0x24, 0x35, 0x75};
            for (int i = 0; i < 3; i++) {
                s.Rs(D3DRENDERSTATE_STENCILREF, kRef[i]);
                hr = s.Quad(sheet.X() + float(i) * 5, sheet.Y(), 5, 16, 0xFFFFFFFF, 0);
            }
            sheet.Done(hr, "STENCILFUNC %lu, mask %lx: 24 35 75 against 35", f, mask);
        }
    sheet.End({{2, 8}, {7, 8}, {12, 8}});
    s.Rs(D3DRENDERSTATE_STENCILMASK, 0xFFFFFFFF);
    s.Rs(D3DRENDERSTATE_STENCILFUNC, D3DCMP_ALWAYS);
    s.Rs(D3DRENDERSTATE_STENCILPASS, D3DSTENCILOP_REPLACE);
    s.Rs(D3DRENDERSTATE_STENCILWRITEMASK, 0x0F);
    s.Rs(D3DRENDERSTATE_STENCILREF, 0x1C7);
    s.dev->BeginScene();
    s.Quad(0, 0, 16, 16, 0xFFFFFFFF, 0);
    s.dev->EndScene();
    P("    REPLACE of 35 by 1c7 through a write mask of 0f:");
    PrintWords(z, 1);
    s.dev->Clear(0, nullptr, D3DCLEAR_STENCIL, 0, 1.0f, 0x1A2);
    P("; a clear to 1a2 with that mask set:");
    PrintWords(z, 1);
    P("\n");
    s.Rs(D3DRENDERSTATE_STENCILWRITEMASK, 0xFFFFFFFF);
    s.Rs(D3DRENDERSTATE_STENCILENABLE, FALSE);
}

// ---------------------------------------------------------------- lines, patterns, dithering

void Patterns(const Scene& s, bool) {
    const auto line = [&](const char* name, float x0, float y0, float x1, float y1, float x2, float y2, bool strip) {
        Tl v[4] = {{x0, y0, 0.5f, 1, 0xFFFFFFFF, 0, 0, 0},
                   {x1, y1, 0.5f, 1, 0xFFFFFFFF, 0, 0, 0},
                   {strip ? x2 : x1, strip ? y2 : y1, 0.5f, 1, 0xFFFFFFFF, 0, 0, 0},
                   {x2, y2, 0.5f, 1, 0xFFFFFFFF, 0, 0, 0}};
        s.Clear();
        s.dev->BeginScene();
        const HRESULT hr = s.dev->DrawPrimitive(strip ? D3DPT_LINESTRIP : D3DPT_LINELIST, kTlFvf, v, strip ? 3 : 4, 0);
        s.dev->EndScene();
        if (s.Read()) Greens(name, hr, 20, 14);
    };
    line("a line strip 2,3 14,3 14,11", 2, 3, 14, 3, 14, 11, true);
    s.Rs(D3DRENDERSTATE_LASTPIXEL, FALSE);
    line("the same, LASTPIXEL off", 2, 3, 14, 3, 14, 11, true);
    line("as two lines, LASTPIXEL off", 2, 3, 14, 3, 14, 11, false);
    s.Rs(D3DRENDERSTATE_LASTPIXEL, TRUE);
    s.Rs(D3DRENDERSTATE_LINEPATTERN, 0x0F0F0002);  // (wRepeatFactor 2, wLinePattern 0x0f0f)
    line("LINEPATTERN 0f0f, repeated 2", 2, 3, 18, 3, 18, 11, true);
    s.Rs(D3DRENDERSTATE_LINEPATTERN, 0x55550001);
    line("LINEPATTERN 5555, repeated 1", 2, 3, 18, 3, 2, 11, true);
    s.Rs(D3DRENDERSTATE_LINEPATTERN, 0);
    s.Rs(D3DRENDERSTATE_EDGEANTIALIAS, TRUE);
    line("EDGEANTIALIAS, a line 2,2 to 18,7", 2, 2, 18, 7, 18, 12, true);
    s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
    s.Rs(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
    s.Rs(D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
    line("the same, blended by the source's alpha", 2, 2, 18, 7, 18, 12, true);
    s.Rs(D3DRENDERSTATE_EDGEANTIALIAS, FALSE);
    s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
    static const float kTriangle[8] = {2, 2, 18, 5, 5, 13, 0, 0};
    const auto triangle = [&](const char* name, DWORD colour, int viewport = 0) {
        s.Viewport(0, 0, s.size);  // (the clear keeps to it)
        s.Clear();
        if (viewport) s.Viewport(viewport, viewport, 8);
        Tl v[3];
        for (int i = 0; i < 3; i++) v[i] = {kTriangle[2 * i], kTriangle[2 * i + 1], 0.5f, 1, colour, 0, 0, 0};
        s.dev->BeginScene();
        const HRESULT hr = s.dev->DrawPrimitive(D3DPT_TRIANGLELIST, kTlFvf, v, 3, 0);
        s.dev->EndScene();
        if (s.Read()) Greens(name, hr, 20, 14);
    };
    for (DWORD mode = 1; mode <= 2; mode++) {
        s.Rs(D3DRENDERSTATE_ANTIALIAS, mode);
        triangle(mode == 1 ? "ANTIALIAS SORTDEPENDENT, a triangle" : "ANTIALIAS SORTINDEPENDENT, a triangle", 0xFFFFFFFF);
    }
    s.Rs(D3DRENDERSTATE_ANTIALIAS, 0);
    s.Rs(D3DRENDERSTATE_STIPPLEDALPHA, TRUE);
    triangle("STIPPLEDALPHA, a triangle of alpha 80", 0x80FFFFFF);
    s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
    triangle("the same, blended", 0x80FFFFFF);
    s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
    s.Rs(D3DRENDERSTATE_STIPPLEDALPHA, FALSE);
    s.Rs(D3DRENDERSTATE_ZVISIBLE, TRUE);
    triangle("ZVISIBLE, a triangle", 0xFFFFFFFF);
    s.Rs(D3DRENDERSTATE_ZVISIBLE, FALSE);
    s.Rs(D3DRENDERSTATE_CLIPPING, FALSE);
    triangle("CLIPPING off, a viewport of 4 to 12, transformed vertices past it", 0xFFFFFFFF, 4);
    s.Rs(D3DRENDERSTATE_CLIPPING, TRUE);
    triangle("the same, CLIPPING on", 0xFFFFFFFF, 4);
    s.Viewport(0, 0, s.size);
}

void AlphaFactors(const Scene& s, bool) {
    static const char* const kNames[] = {"",         "ZERO",     "ONE",      "SRCCOLOR",    "INVSRCCOLOR", "SRCALPHA", "INVSRCALPHA",
                                         "DESTALPHA", "INVDESTALPHA", "DESTCOLOR", "INVDESTCOLOR", "SRCALPHASAT", "BOTHSRCALPHA", "BOTHINVSRCALPHA"};
    Sheet sheet(s);
    P("   80604020 on a target of 40a0c0e0, by the source's and the target's factor:\n");
    s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
    sheet.Begin(0x40A0C0E0);
    static const DWORD kPairs[][2] = {{D3DBLEND_DESTALPHA, D3DBLEND_ZERO},      {D3DBLEND_INVDESTALPHA, D3DBLEND_ZERO},
                                      {D3DBLEND_ZERO, D3DBLEND_DESTALPHA},      {D3DBLEND_ZERO, D3DBLEND_INVDESTALPHA},
                                      {D3DBLEND_SRCALPHASAT, D3DBLEND_ONE},     {D3DBLEND_ONE, D3DBLEND_SRCALPHASAT},
                                      {D3DBLEND_BOTHSRCALPHA, D3DBLEND_ZERO},   {D3DBLEND_BOTHSRCALPHA, D3DBLEND_ONE},
                                      {D3DBLEND_BOTHINVSRCALPHA, D3DBLEND_ZERO}, {D3DBLEND_BOTHINVSRCALPHA, D3DBLEND_ONE},
                                      {D3DBLEND_ONE, D3DBLEND_BOTHSRCALPHA},    {D3DBLEND_DESTCOLOR, D3DBLEND_SRCCOLOR},
                                      {D3DBLEND_INVDESTCOLOR, D3DBLEND_INVSRCCOLOR}, {D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA}};
    for (const auto& p : kPairs) {
        s.Rs(D3DRENDERSTATE_SRCBLEND, p[0]);
        s.Rs(D3DRENDERSTATE_DESTBLEND, p[1]);
        const HRESULT hr = s.Quad(sheet.X(), sheet.Y(), 16, 16, 0x80604020, 0);
        sheet.Done(hr, "%s, %s", kNames[p[0]], kNames[p[1]]);
    }
    s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
    sheet.Done(s.Quad(sheet.X(), sheet.Y(), 16, 16, 0x80604020, 0), "no blending");
    s.Rs(D3DRENDERSTATE_ALPHATESTENABLE, TRUE);
    s.Rs(D3DRENDERSTATE_ALPHAFUNC, D3DCMP_GREATEREQUAL);
    for (const DWORD ref : {0x80u, 0x180u, 0x181u, 0x17Fu, 0x8000u, 0x800000u}) {
        s.Rs(D3DRENDERSTATE_ALPHAREF, ref);
        sheet.Done(s.Quad(sheet.X(), sheet.Y(), 16, 16, 0x80604020, 0), "alpha test GREATEREQUAL %lx", ref);
    }
    s.Rs(D3DRENDERSTATE_ALPHATESTENABLE, FALSE);
    sheet.End();
}

// A gradient on a target of 5-6-5, as it rounds and as it dithers.
void Dithering(IDirectDraw7* dd) {
    P("\nDrawing to 5-6-5:\n");
    IDirect3D7* d3d = nullptr;
    dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
    for (const DeviceKind& k : kDevices7) {
        Scene s = {};
        HRESULT hr = 0;
        const DWORD caps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | (k.hardware ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
        s.dd = dd, s.size = 32;
        s.rt = Make(dd, caps, 32, 32, &k565, &hr);
        if (s.rt && d3d) hr = d3d->CreateDevice(*k.guid, s.rt, &s.dev);
        if (!s.dev) {
            P("\n  %s device: none (0x%08lx)\n", k.name, hr);
            if (s.rt) s.rt->Release();
            continue;
        }
        P("\n  %s device:\n", k.name);
        s.Viewport(0, 0, 32);
        s.Rs(D3DRENDERSTATE_ZENABLE, FALSE);
        s.Rs(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        s.Rs(D3DRENDERSTATE_LIGHTING, FALSE);
        s.Plain();
        for (const DWORD dither : {0u, 1u}) {
            s.Rs(D3DRENDERSTATE_DITHERENABLE, dither);
            s.Clear();
            s.dev->BeginScene();
            for (int i = 0; i < 32; i++) s.Quad(float(i), 0, 1, 32, 0xFF000000 | DWORD(i * 0x010101 + 0x303030), 0);
            s.dev->EndScene();
            if (!s.Read()) continue;
            P("    DITHERENABLE %lu, greys 30 to 4f, each row from the top (as many as differ):\n", dither);
            for (int y = 0; y < (dither ? 4 : 1); y++) {
                P("     ");
                Sheet::Runs(0, y, 32);
                P("\n");
            }
            bool repeats = true;
            for (int y = 4; y < 32; y++)
                for (int x = 0; x < 32; x++) repeats = repeats && g_picture.At(x, y) == g_picture.At(x, y & 3);
            P("      (the rows repeat every 4: %s)\n", repeats ? "yes" : "no");
        }
        Close(&s);
    }
    if (d3d) d3d->Release();
}

}  // namespace

void DrawnShades(IDirectDraw7* dd) { EachDevice7(dd, "Shading and culling (Direct3D 7)", 128, true, Shading); }
void DrawnPatterns(IDirectDraw7* dd) {
    EachDevice7(dd, "Lines, patterns, antialiasing (Direct3D 7)", 32, false, Patterns);
    EachDevice7(dd, "Blend factors of a target with alpha, alpha references past 255 (Direct3D 7)", 128, true, AlphaFactors);
    Dithering(dd);
}
void DrawnDepth(IDirectDraw7* dd) {
    EachDevice7(dd, "Depth, ZBIAS and stencil (Direct3D 7)", 128, false, [](const Scene& s, bool hardware) {
        for (const DepthFormat& f : kDepths) {
            HRESULT hr = 0;
            IDirectDrawSurface7* z = Depth(s, hardware, f, &hr);
            P("   A Z buffer of %s: 0x%08lx\n", f.name, hr);
            if (!z) continue;
            ZFunctions(s);
            DepthValues(s, z);
            for (int way = 0; way < 4; way++) Bias(s, way & 1, !(way & 2));
            for (const bool sloped : {false, true}) Bias(s, sloped, true, false);
            if (f.stencilBits) Stencil(s, z);
            s.Rs(D3DRENDERSTATE_ZENABLE, FALSE);
            s.rt->DeleteAttachedSurface(0, z);
            s.dev->SetRenderTarget(s.rt, 0);
            z->Release();
        }
    });
}
