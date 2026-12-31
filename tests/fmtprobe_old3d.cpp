// fmtprobe: what Direct3D 2 and 3 (DirectX 5 and 6) draw, beyond their lights (fmtprobe_drawing.cpp):
//   - D3DRENDERSTATE_TEXTUREMAPBLEND's modes, with and without alpha in the texture, and the
//     older texture states (TEXTUREMAG and MIN's mipmap filters, addresses, wrapping, perspective);
//   - the states of the time: stipple, ROP2, plane mask, monochrome, subpixel, ZBIAS, colour keys;
//   - Direct3D 3's lights, the specular, light states' fog, vertex colours with lights;
//   - Begin/Vertex/End, viewports, materials and lights in order, picking, handles.
#include "fmtprobe_scene.h"

#include <algorithm>

namespace {

const DWORD kTlOld = D3DFVF_TLVERTEX;  // (Tl's layout)

struct TextureFormat {
    DDPIXELFORMAT f;
    bool found;
};
struct TextureFormats {
    TextureFormat opaque, alpha, keyed, palette;
};
void Sort(const DDPIXELFORMAT& f, TextureFormats* t) {
    const auto keep = [&](TextureFormat& to, bool better) {
        if (!to.found || better) to = {f, true};
    };
    if (f.dwFlags & DDPF_PALETTEINDEXED8) keep(t->palette, false);
    if (!(f.dwFlags & DDPF_RGB) || (f.dwFlags & (DDPF_PALETTEINDEXED1 | DDPF_PALETTEINDEXED2 | DDPF_PALETTEINDEXED4 | DDPF_PALETTEINDEXED8))) return;
    if (!(f.dwFlags & DDPF_ALPHAPIXELS)) keep(t->opaque, f.dwRGBBitCount == 32 || f.dwRBitMask == 0xF800);
    else if (f.dwRGBAlphaBitMask == 0x8000) keep(t->keyed, false);
    else keep(t->alpha, f.dwRGBBitCount == 32);
}
HRESULT CALLBACK SortCb2(DDSURFACEDESC* d, void* t) {
    Sort(d->ddpfPixelFormat, static_cast<TextureFormats*>(t));
    return D3DENUMRET_OK;
}
HRESULT CALLBACK SortCb3(DDPIXELFORMAT* f, void* t) {
    Sort(*f, static_cast<TextureFormats*>(t));
    return D3DENUMRET_OK;
}

DWORD Packed(const DDPIXELFORMAT& f, DWORD argb) {
    const auto field = [](DWORD mask, DWORD v8) {
        if (!mask) return 0ul;
        int shift = 0, bits = 0;
        while (!(mask >> shift & 1)) shift++;
        while (shift + bits < 32 && (mask >> (shift + bits) & 1)) bits++;
        return (bits >= 8 ? v8 << (bits - 8) : v8 >> (8 - bits)) << shift;
    };
    return field(f.dwRBitMask, argb >> 16 & 0xFF) | field(f.dwGBitMask, argb >> 8 & 0xFF) | field(f.dwBBitMask, argb & 0xFF) |
           ((f.dwFlags & DDPF_ALPHAPIXELS) ? field(f.dwRGBAlphaBitMask, argb >> 24) : 0);
}

// A device of Direct3D 2 or 3 on a 64x64 target, with a viewport, a material and what both share.
struct OldScene {
    IDirectDraw* dd = nullptr;
    IDirectDrawSurface* rt = nullptr;
    IDirect3D2* d3d2 = nullptr;
    IDirect3D3* d3d3 = nullptr;
    IDirect3DDevice2* dev2 = nullptr;
    IDirect3DDevice3* dev3 = nullptr;
    IDirect3DViewport2* vp2 = nullptr;
    IDirect3DViewport3* vp3 = nullptr;
    IDirect3DMaterial2* mat2 = nullptr;
    IDirect3DMaterial3* mat3 = nullptr;
    D3DMATERIALHANDLE hmat = 0;
    TextureFormats formats = {};
    bool hardware = false;

    HRESULT Create(IDirectDraw* on, const DeviceKind& k, int version, const Rgb* format) {
        dd = on;
        hardware = k.hardware;
        HRESULT hr = OldTarget(dd, k.hardware, format, &rt);
        if (FAILED(hr)) return hr;
        if (version == 2) {
            hr = dd->QueryInterface(IID_IDirect3D2, reinterpret_cast<void**>(&d3d2));
            if (SUCCEEDED(hr)) hr = d3d2->CreateDevice(*k.guid, rt, &dev2);
        } else {
            IDirectDrawSurface4* rt4 = nullptr;
            hr = dd->QueryInterface(IID_IDirect3D3, reinterpret_cast<void**>(&d3d3));
            if (SUCCEEDED(hr)) hr = rt->QueryInterface(IID_IDirectDrawSurface4, reinterpret_cast<void**>(&rt4));
            if (SUCCEEDED(hr)) hr = d3d3->CreateDevice(*k.guid, rt4, &dev3, nullptr);
            if (rt4) rt4->Release();
        }
        return hr;
    }
    HRESULT Prepare() {
        D3DVIEWPORT2 vd = {};
        vd.dwSize = sizeof(vd);
        vd.dwWidth = vd.dwHeight = 64;
        vd.dvClipX = -1.0f, vd.dvClipY = 1.0f, vd.dvClipWidth = vd.dvClipHeight = 2.0f;
        vd.dvMaxZ = 1.0f;
        HRESULT hr;
        if (dev2) {
            hr = d3d2->CreateViewport(&vp2, nullptr);
            if (SUCCEEDED(hr)) hr = dev2->AddViewport(vp2);
            if (SUCCEEDED(hr)) hr = vp2->SetViewport2(&vd);
            if (SUCCEEDED(hr)) hr = dev2->SetCurrentViewport(vp2);
            if (SUCCEEDED(hr)) hr = d3d2->CreateMaterial(&mat2, nullptr);
            if (SUCCEEDED(hr)) hr = mat2->GetHandle(dev2, &hmat);
            dev2->EnumTextureFormats(SortCb2, &formats);
        } else {
            hr = d3d3->CreateViewport(&vp3, nullptr);
            if (SUCCEEDED(hr)) hr = dev3->AddViewport(vp3);
            if (SUCCEEDED(hr)) hr = vp3->SetViewport2(&vd);
            if (SUCCEEDED(hr)) hr = dev3->SetCurrentViewport(vp3);
            if (SUCCEEDED(hr)) hr = d3d3->CreateMaterial(&mat3, nullptr);
            if (SUCCEEDED(hr)) hr = mat3->GetHandle(dev3, &hmat);
            dev3->EnumTextureFormats(SortCb3, &formats);
        }
        D3DMATRIX id = Identity();
        Transform(D3DTRANSFORMSTATE_WORLD, id);
        Transform(D3DTRANSFORMSTATE_VIEW, id);
        Transform(D3DTRANSFORMSTATE_PROJECTION, id);
        Rs(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        Rs(D3DRENDERSTATE_ZENABLE, FALSE);
        Rs(D3DRENDERSTATE_DITHERENABLE, FALSE);
        Rs(D3DRENDERSTATE_SPECULARENABLE, FALSE);
        return hr;
    }
    void Material(const D3DMATERIAL& m) {
        D3DMATERIAL d = m;
        d.dwSize = sizeof(d);
        if (mat2) mat2->SetMaterial(&d);
        if (mat3) mat3->SetMaterial(&d);
    }
    ~OldScene() {
        const auto drop = [](auto*& p) {
            if (p) p->Release();
            p = nullptr;
        };
        drop(mat2), drop(mat3), drop(vp2), drop(vp3), drop(dev2), drop(dev3), drop(d3d2), drop(d3d3), drop(rt);
    }

    HRESULT Rs(D3DRENDERSTATETYPE s, DWORD v) { return dev2 ? dev2->SetRenderState(s, v) : dev3->SetRenderState(s, v); }
    HRESULT Ls(D3DLIGHTSTATETYPE s, DWORD v) { return dev2 ? dev2->SetLightState(s, v) : dev3->SetLightState(s, v); }
    void Transform(D3DTRANSFORMSTATETYPE t, D3DMATRIX m) { dev2 ? dev2->SetTransform(t, &m) : dev3->SetTransform(t, &m); }
    void Clear(DWORD colour = 0) {
        if (colour) {
            DDBLTFX fx = {};
            fx.dwSize = sizeof(fx);
            DDPIXELFORMAT f = {};
            f.dwSize = sizeof(f);
            rt->GetPixelFormat(&f);
            fx.dwFillColor = Packed(f, colour);
            rt->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
            return;
        }
        D3DRECT all;
        all.x1 = all.y1 = 0, all.x2 = all.y2 = 64;
        dev2 ? vp2->Clear(1, &all, D3DCLEAR_TARGET) : vp3->Clear(1, &all, D3DCLEAR_TARGET);
    }
    void Begin() { dev2 ? dev2->BeginScene() : dev3->BeginScene(); }
    void End() { dev2 ? dev2->EndScene() : dev3->EndScene(); }
    bool Read() {
        const HRESULT hr = g_picture.Read<IDirectDrawSurface, DDSURFACEDESC>(rt, 64);
        if (FAILED(hr)) P("    (the target could not be read: 0x%08lx)\n", hr);
        return SUCCEEDED(hr);
    }
    // The vertices of one of Direct3D 2's types.
    HRESULT Draw(D3DPRIMITIVETYPE type, D3DVERTEXTYPE vertex, const void* v, DWORD n, DWORD flags = 0) {
        void* const p = const_cast<void*>(v);
        static const DWORD kFvf[] = {0, D3DFVF_VERTEX, D3DFVF_LVERTEX, D3DFVF_TLVERTEX};
        return dev2 ? dev2->DrawPrimitive(type, vertex, p, n, flags) : dev3->DrawPrimitive(type, kFvf[vertex], p, n, flags);
    }
    HRESULT Quad(float x, float y, float w, float h, DWORD diffuse, DWORD specular = 0, float u = 1, float z = 0.5f, float rhwRight = 1) {
        const Tl q[4] = {{x, y, z, 1, diffuse, specular, 0, 0}, {x + w, y, z, rhwRight, diffuse, specular, u, 0},
                         {x, y + h, z, 1, diffuse, specular, 0, u}, {x + w, y + h, z, rhwRight, diffuse, specular, u, u}};
        return Draw(D3DPT_TRIANGLESTRIP, D3DVT_TLVERTEX, q, 4);
    }
    // A texture of `f`, its texels by value(level, x, y) as colours.
    template <class Value> IDirect3DTexture2* Texture(const DDPIXELFORMAT& f, int size, int levels, const Value& value, HRESULT* hr) {
        DDSURFACEDESC d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | (levels > 1 ? DDSD_MIPMAPCOUNT : 0);
        d.ddsCaps.dwCaps = DDSCAPS_TEXTURE | (levels > 1 ? DDSCAPS_MIPMAP | DDSCAPS_COMPLEX : 0) |
                           (hardware ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
        d.dwWidth = d.dwHeight = DWORD(size);
        d.dwMipMapCount = DWORD(levels);
        d.ddpfPixelFormat = f;
        IDirectDrawSurface* s = nullptr;
        *hr = dd->CreateSurface(&d, &s, nullptr);
        if (!s) return nullptr;
        int level = 0;
        s->AddRef();
        for (IDirectDrawSurface* l = s; l; level++) {
            DDSURFACEDESC ld = {};
            ld.dwSize = sizeof(ld);
            if (SUCCEEDED(l->Lock(nullptr, &ld, DDLOCK_WAIT, nullptr))) {
                for (int y = 0; y < int(ld.dwHeight); y++)
                    for (int x = 0; x < int(ld.dwWidth); x++) {
                        const DWORD bytes = f.dwRGBBitCount / 8, c = value(level, x, y), v = bytes == 1 ? c : Packed(f, c);
                        memcpy(static_cast<BYTE*>(ld.lpSurface) + y * ld.lPitch + x * int(bytes), &v, bytes);
                    }
                l->Unlock(nullptr);
            }
            DDSCAPS c = {DDSCAPS_TEXTURE | DDSCAPS_MIPMAP};
            IDirectDrawSurface* next = nullptr;
            if (levels > 1) l->GetAttachedSurface(&c, &next);
            l->Release();
            l = next;
        }
        IDirect3DTexture2* t = nullptr;
        *hr = s->QueryInterface(IID_IDirect3DTexture2, reinterpret_cast<void**>(&t));
        s->Release();
        return t;
    }
    HRESULT Set(IDirect3DTexture2* t) {
        if (dev3) return dev3->SetTexture(0, t);
        D3DTEXTUREHANDLE h = 0;
        if (t) t->GetHandle(dev2, &h);
        return Rs(D3DRENDERSTATE_TEXTUREHANDLE, h);
    }
};

// Every device of `kinds`, each on the first target it takes.
template <class Draw> void EachOld(const char* title, int version, const Draw& draw) {
    P("\n%s (Direct3D %d):\n", title, version);
    IDirectDraw* dd = nullptr;
    DirectDrawCreate(nullptr, &dd, nullptr);
    if (!dd) return;
    dd->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    for (const DeviceKind& k : kOldDevices) {
        HRESULT hr = E_FAIL;
        for (const Rgb* f : kTargets) {
            OldScene s;
            hr = s.Create(dd, k, version, f);
            if (!s.dev2 && !s.dev3) continue;
            P("\n  %s device, a target of %s:\n", k.name, FormatName(f));
            const HRESULT ready = s.Prepare();
            if (FAILED(ready)) P("    (no viewport or material: 0x%08lx)\n", ready);
            else draw(s);
            hr = 0;
            break;
        }
        if (FAILED(hr)) P("\n  %s device: none (0x%08lx)\n", k.name, hr);
    }
    dd->Release();
}

DWORD Pixel(int x, int y) { return g_picture.At(x, y) & (g_picture.bytes == 2 ? 0xFFFF : 0xFFFFFF); }

// ---------------------------------------------------------------- textures the old way

void MapBlends(OldScene& s) {
    static const char* const kModes[] = {"",           "DECAL",         "MODULATE",      "DECALALPHA", "MODULATEALPHA",
                                         "DECALMASK", "MODULATEMASK", "COPY",       "ADD"};
    P("   A texel of 804060c0, vertices of 60a05030 (specular 102030 with SPECULARENABLE); drawn, blended by SRCALPHA on 203040, and with alpha\n"
      "   test GREATER 70:\n");
    struct Kind {
        const char* name;
        const TextureFormat* f;
        DWORD texel;
    };
    const Kind kinds[] = {{"without alpha", &s.formats.opaque, 0x804060C0}, {"with alpha", &s.formats.alpha, 0x804060C0},
                          {"1-5-5-5, alpha 0", &s.formats.keyed, 0x004060C0}, {"1-5-5-5, alpha 1", &s.formats.keyed, 0xFF4060C0}};
    s.Rs(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
    s.Rs(D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
    s.Rs(D3DRENDERSTATE_ALPHAFUNC, D3DCMP_GREATER);
    s.Rs(D3DRENDERSTATE_ALPHAREF, 0x70);
    for (const Kind& k : kinds) {
        if (!k.f->found) {
            P("    a texture %s: none listed\n", k.name);
            continue;
        }
        HRESULT hr = 0;
        IDirect3DTexture2* const t = s.Texture(k.f->f, 8, 1, [&](int, int, int) { return k.texel; }, &hr);
        P("    a texture %s (%lu bits, 0x%08lx):\n", k.name, k.f->f.dwRGBBitCount, hr);
        if (!t) continue;
        for (DWORD mode = 0; mode <= D3DTBLEND_ADD; mode++) {
            const HRESULT set = mode ? s.Rs(D3DRENDERSTATE_TEXTUREMAPBLEND, mode) : 0;  // (first: the default)
            const HRESULT bound = s.Set(t);
            s.Clear(0x203040);
            s.Begin();
            HRESULT drawn = s.Quad(0, 0, 16, 16, 0x60A05030);
            s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
            s.Quad(16, 0, 16, 16, 0x60A05030);
            s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
            s.Rs(D3DRENDERSTATE_ALPHATESTENABLE, TRUE);
            s.Quad(32, 0, 16, 16, 0x60A05030);
            s.Rs(D3DRENDERSTATE_ALPHATESTENABLE, FALSE);
            s.Rs(D3DRENDERSTATE_SPECULARENABLE, TRUE);
            s.Quad(48, 0, 16, 16, 0x60A05030, 0x00102030);
            s.Rs(D3DRENDERSTATE_SPECULARENABLE, FALSE);
            s.End();
            if (!s.Read()) break;
            P("      %-14s 0x%08lx 0x%08lx 0x%08lx  %06lx %06lx %06lx, specular %06lx\n", mode ? kModes[mode] : "(default)", set, bound, drawn,
              Pixel(8, 8), Pixel(24, 8), Pixel(40, 8), Pixel(56, 8));
        }
        s.Rs(D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_MODULATE);
        s.Set(nullptr);
        t->Release();
    }
    s.Clear(0x203040);
    s.Begin();
    s.Quad(0, 0, 16, 16, 0x60A05030);
    s.End();
    if (s.Read()) P("    no texture, MODULATE: %06lx\n", Pixel(8, 8));
}

void OldStages(OldScene& s) {
    // How Direct3D 3 turns TEXTUREMAPBLEND into stage states, and which of the two wins.
    if (!s.dev3) return;
    P("   Stage 0's COLOROP ARG1 ARG2 ALPHAOP ARG1 ARG2 as read after TEXTUREMAPBLEND's modes:");
    const auto print = [&] {
        P(" ");
        for (const D3DTEXTURESTAGESTATETYPE t :
             {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2}) {
            DWORD v = 0xDEAD;
            s.dev3->GetTextureStageState(0, t, &v);
            P("%s%lx", t == D3DTSS_COLOROP ? "" : ".", v);
        }
    };
    for (DWORD mode = 1; mode <= D3DTBLEND_ADD; mode++) {
        s.Rs(D3DRENDERSTATE_TEXTUREMAPBLEND, mode);
        print();
    }
    s.dev3->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_ADD);
    DWORD v = 0xDEAD;
    const HRESULT hr = s.dev3->GetRenderState(D3DRENDERSTATE_TEXTUREMAPBLEND, &v);
    P("\n    after SetTextureStageState(COLOROP, ADD) TEXTUREMAPBLEND reads %lu (0x%08lx)\n", v, hr);
    s.dev3->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
}

void OldTextures(OldScene& s) {
    MapBlends(s);
    OldStages(s);
    if (!s.formats.opaque.found) return;
    HRESULT hr = 0;
    // Mipmaps by D3DFILTER: each level a grey of its own.
    IDirect3DTexture2* const m =
        s.Texture(s.formats.opaque.f, 32, 6, [](int level, int, int) { return 0xFF000000 | DWORD(level + 1) * 0x202020; }, &hr);
    P("   32x32 with levels of 20 (the largest), 40, 60... (0x%08lx), the blue drawn at texels a pixel of 0.5 1 1.4 1.5 2 3 4 8:\n", hr);
    s.Rs(D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_COPY);
    if (m) {
        s.Set(m);
        static const float kRatios[8] = {0.5f, 1, 1.4f, 1.5f, 2, 3, 4, 8};
        static const char* const kFilters[] = {"", "NEAREST", "LINEAR", "MIPNEAREST", "MIPLINEAR", "LINEARMIPNEAREST", "LINEARMIPLINEAR"};
        const auto line = [&](const char* name) {
            s.Clear();
            s.Begin();
            for (int i = 0; i < 8; i++) s.Quad(float(i % 4 * 16), float(i / 4 * 16), 16, 16, 0xFFFFFFFF, 0, kRatios[i] / 2);
            s.End();
            if (!s.Read()) return;
            P("      %-44s", name);
            for (int i = 0; i < 8; i++) P(" %lx", g_picture.At(i % 4 * 16 + 8, i / 4 * 16 + 8) & (g_picture.bytes == 2 ? 0x1F : 0xFF));
            P("\n");
        };
        for (DWORD f = D3DFILTER_NEAREST; f <= D3DFILTER_LINEARMIPLINEAR; f++) {
            s.Rs(D3DRENDERSTATE_TEXTUREMIN, f);
            char name[64];
            snprintf(name, sizeof(name), "TEXTUREMIN %s", kFilters[f]);
            line(name);
        }
        s.Rs(D3DRENDERSTATE_TEXTUREMIN, D3DFILTER_MIPNEAREST);
        for (const float bias : {-1.0f, 0.5f, 1.0f}) {
            s.Rs(D3DRENDERSTATE_MIPMAPLODBIAS, Bits(bias));
            char name[64];
            snprintf(name, sizeof(name), "MIPNEAREST, MIPMAPLODBIAS %g", double(bias));
            line(name);
        }
        s.Rs(D3DRENDERSTATE_MIPMAPLODBIAS, 0);
        s.Rs(D3DRENDERSTATE_TEXTUREMIN, D3DFILTER_NEAREST);
        s.Set(nullptr);
        m->Release();
    }
    // Addresses, wrapping, perspective: 8 texels, red the column, green the row.
    IDirect3DTexture2* const p = s.Texture(
        s.formats.opaque.f, 8, 1, [](int, int x, int y) { return 0xFF000000 | DWORD(x * 32 + 31) << 16 | DWORD(y * 32 + 31) << 8; }, &hr);
    if (!p) return;
    s.Set(p);
    P("   8 texels (red 1f 3f... ff) across 32 pixels:\n");
    const auto row = [&](const char* name, float u0, float u1, float rhw = 1) {
        const Tl q[4] = {{0, 0, 0.5f, 1, 0xFFFFFFFF, 0, u0, 0.1f}, {32, 0, 0.5f, rhw, 0xFFFFFFFF, 0, u1, 0.1f},
                         {0, 16, 0.5f, 1, 0xFFFFFFFF, 0, u0, 0.1f}, {32, 16, 0.5f, rhw, 0xFFFFFFFF, 0, u1, 0.1f}};
        s.Clear();
        s.Begin();
        s.Draw(D3DPT_TRIANGLESTRIP, D3DVT_TLVERTEX, q, 4);
        s.End();
        if (!s.Read()) return;
        P("      %-52s", name);
        Sheet::Runs(0, 8, 32);
        P("\n");
    };
    row("0 to 1", 0, 1);
    row("0 to 1, rhw 1 to 0.25", 0, 1, 0.25f);
    s.Rs(D3DRENDERSTATE_TEXTUREPERSPECTIVE, FALSE);
    row("the same, TEXTUREPERSPECTIVE off", 0, 1, 0.25f);
    s.Rs(D3DRENDERSTATE_TEXTUREPERSPECTIVE, TRUE);
    row("the same, on", 0, 1, 0.25f);
    s.Rs(D3DRENDERSTATE_SUBPIXEL, FALSE);
    row("SUBPIXEL off", 0, 1);
    s.Rs(D3DRENDERSTATE_SUBPIXEL, TRUE);
    static const char* const kAddresses[] = {"", "WRAP", "MIRROR", "CLAMP", "BORDER"};
    s.Rs(D3DRENDERSTATE_BORDERCOLOR, 0x00102030);
    for (DWORD a = D3DTADDRESS_WRAP; a <= D3DTADDRESS_BORDER; a++) {
        char name[64];
        s.Rs(D3DRENDERSTATE_TEXTUREADDRESS, a);
        snprintf(name, sizeof(name), "-1 to 2, TEXTUREADDRESS %s", kAddresses[a]);
        row(name, -1, 2);
    }
    s.Rs(D3DRENDERSTATE_TEXTUREADDRESSU, D3DTADDRESS_MIRROR);
    row("-1 to 2, then TEXTUREADDRESSU MIRROR", -1, 2);
    s.Rs(D3DRENDERSTATE_TEXTUREADDRESS, D3DTADDRESS_WRAP);
    for (const DWORD wrap : {0u, 1u}) {
        s.Rs(D3DRENDERSTATE_WRAPU, wrap);
        row(wrap ? "0.9 to 0.1, WRAPU" : "0.9 to 0.1", 0.9f, 0.1f);
        row(wrap ? "0.1 to 0.9, WRAPU" : "0.1 to 0.9", 0.1f, 0.9f);
        row(wrap ? "0.2 to 0.6, WRAPU" : "0.2 to 0.6", 0.2f, 0.6f);
        row(wrap ? "0 to 1, WRAPU" : "0 to 1", 0, 1);
        row(wrap ? "-1 to 2, WRAPU" : "-1 to 2", -1, 2);
    }
    s.Rs(D3DRENDERSTATE_WRAPU, FALSE);
    s.Rs(D3DRENDERSTATE_WRAPV, TRUE);
    row("0.9 to 0.1, WRAPV alone", 0.9f, 0.1f);
    s.Rs(D3DRENDERSTATE_WRAPV, FALSE);
    s.Rs(D3DRENDERSTATE_TEXTUREADDRESSV, D3DTADDRESS_CLAMP);
    row("-1 to 2, TEXTUREADDRESSV CLAMP", -1, 2);
    s.Rs(D3DRENDERSTATE_TEXTUREADDRESSV, D3DTADDRESS_WRAP);
    s.Rs(D3DRENDERSTATE_SUBPIXELX, TRUE);
    row("SUBPIXELX", 0, 1);
    s.Rs(D3DRENDERSTATE_SUBPIXELX, FALSE);
    s.Rs(D3DRENDERSTATE_ANISOTROPY, 4);
    row("ANISOTROPY 4", 0, 1);
    s.Rs(D3DRENDERSTATE_ANISOTROPY, 1);
    s.Rs(D3DRENDERSTATE_TEXTUREMAG, D3DFILTER_LINEAR);
    row("0 to 1, TEXTUREMAG LINEAR", 0, 1);
    s.Rs(D3DRENDERSTATE_TEXTUREMAG, D3DFILTER_NEAREST);
    s.Set(nullptr);
    p->Release();
    // The colour key, on by default or not; and with a mode that takes no texture alpha.
    const DWORD texels[4] = {0xFFFF00FF, 0xFFFFFFFF, 0xFFFF00FF, 0xFF00FF00};
    IDirect3DTexture2* const k = s.Texture(s.formats.opaque.f, 4, 1, [&](int, int x, int) { return texels[x]; }, &hr);
    if (!k) return;
    IDirectDrawSurface* surface = nullptr;
    k->QueryInterface(IID_IDirectDrawSurface, reinterpret_cast<void**>(&surface));
    DDCOLORKEY key;
    key.dwColorSpaceLowValue = key.dwColorSpaceHighValue = Packed(s.formats.opaque.f, 0xFFFF00FF);
    if (surface) {
        P("   Texels of the key ff00ff, white, the key, green (SetColorKey 0x%08lx), on 303030, vertices 80208040:\n",
          surface->SetColorKey(DDCKEY_SRCBLT, &key));
        surface->Release();
    }
    s.Set(k);
    const auto keyed = [&](const char* name) {
        s.Clear(0x303030);
        s.Begin();
        s.Quad(0, 0, 16, 16, 0x80208040);
        s.End();
        if (!s.Read()) return;
        P("      %-52s", name);
        Sheet::Runs(0, 8, 16);
        P("\n");
    };
    keyed("COLORKEYENABLE not set, COPY");
    for (const DWORD on : {0u, 1u}) {
        const HRESULT set = s.Rs(D3DRENDERSTATE_COLORKEYENABLE, on);
        for (const DWORD mode : {DWORD(D3DTBLEND_DECAL), DWORD(D3DTBLEND_MODULATE), DWORD(D3DTBLEND_MODULATEALPHA), DWORD(D3DTBLEND_COPY), DWORD(D3DTBLEND_ADD)}) {
            s.Rs(D3DRENDERSTATE_TEXTUREMAPBLEND, mode);
            char name[64];
            snprintf(name, sizeof(name), "COLORKEYENABLE %lu (0x%08lx), mode %lu", on, set, mode);
            keyed(name);
        }
    }
    s.Rs(D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_MODULATE);
    s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
    s.Rs(D3DRENDERSTATE_SRCBLEND, D3DBLEND_ONE);
    s.Rs(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ONE);
    keyed("MODULATE, added");
    s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
    s.Rs(D3DRENDERSTATE_TEXTUREMAG, D3DFILTER_LINEAR);
    keyed("MODULATE, TEXTUREMAG LINEAR");
    s.Rs(D3DRENDERSTATE_TEXTUREMAG, D3DFILTER_NEAREST);
    s.Rs(D3DRENDERSTATE_COLORKEYENABLE, FALSE);
    s.Set(nullptr);
    k->Release();
}

// ---------------------------------------------------------------- the older states

void OldStates(OldScene& s) {
    P("   Each state's result, then 16 pixels across a row of a grey triangle's (a gradient 20 to a0, alpha 80) and the row below:\n");
    const auto show = [&](const char* name, HRESULT set) {
        s.Clear(0x305070);
        s.Begin();
        const Tl q[4] = {{0, 0, 0.5f, 1, 0x80202020, 0, 0, 0}, {16, 0, 0.5f, 1, 0x80A0A0A0, 0, 1, 0},
                         {0, 16, 0.5f, 1, 0x80202020, 0, 0, 1}, {16, 16, 0.5f, 1, 0x80A0A0A0, 0, 1, 1}};
        const HRESULT hr = s.Draw(D3DPT_TRIANGLESTRIP, D3DVT_TLVERTEX, q, 4);
        s.End();
        if (!s.Read()) return;
        P("    %-40s 0x%08lx 0x%08lx", name, set, hr);
        Sheet::Runs(0, 8, 16);
        bool same = true;
        for (int x = 0; x < 16; x++) same = same && g_picture.At(x, 8) == g_picture.At(x, 9);
        if (same) P(" (the same)");
        else P(" |"), Sheet::Runs(0, 9, 16);
        P("\n");
    };
    show("(nothing)", 0);
    show("SHADEMODE FLAT", s.Rs(D3DRENDERSTATE_SHADEMODE, D3DSHADE_FLAT));
    show("SHADEMODE PHONG", s.Rs(D3DRENDERSTATE_SHADEMODE, D3DSHADE_PHONG));
    s.Rs(D3DRENDERSTATE_SHADEMODE, D3DSHADE_GOURAUD);
    show("MONOENABLE", s.Rs(D3DRENDERSTATE_MONOENABLE, TRUE));
    s.Rs(D3DRENDERSTATE_MONOENABLE, FALSE);
    show("ROP2 XORPEN", s.Rs(D3DRENDERSTATE_ROP2, R2_XORPEN));
    show("ROP2 NOT", s.Rs(D3DRENDERSTATE_ROP2, R2_NOT));
    s.Rs(D3DRENDERSTATE_ROP2, R2_COPYPEN);
    show("PLANEMASK 00f0f0", s.Rs(D3DRENDERSTATE_PLANEMASK, 0x00F0F0));
    s.Rs(D3DRENDERSTATE_PLANEMASK, 0xFFFFFFFF);
    show("STIPPLEDALPHA", s.Rs(D3DRENDERSTATE_STIPPLEDALPHA, TRUE));
    s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
    s.Rs(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
    s.Rs(D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
    show("STIPPLEDALPHA, blended", 0);
    s.Rs(D3DRENDERSTATE_STIPPLEDALPHA, FALSE);
    show("blended", 0);
    s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
    for (DWORD i = 0; i < 32; i++) s.Rs(D3DRENDERSTATETYPE(D3DRENDERSTATE_STIPPLEPATTERN00 + i), i & 1 ? 0xF0F0F0F0 : 0xCCCCCCCC);
    show("STIPPLEENABLE, cccccccc and f0f0f0f0", s.Rs(D3DRENDERSTATE_STIPPLEENABLE, TRUE));
    s.Rs(D3DRENDERSTATE_STIPPLEENABLE, FALSE);
    show("TRANSLUCENTSORTINDEPENDENT", s.Rs(D3DRENDERSTATE_TRANSLUCENTSORTINDEPENDENT, TRUE));
    show("ANTIALIAS", s.Rs(D3DRENDERSTATE_ANTIALIAS, D3DANTIALIAS_SORTINDEPENDENT));
    s.Rs(D3DRENDERSTATE_ANTIALIAS, D3DANTIALIAS_NONE);
    show("ZVISIBLE", s.Rs(D3DRENDERSTATE_ZVISIBLE, TRUE));
    s.Rs(D3DRENDERSTATE_ZVISIBLE, FALSE);
    show("ALPHATESTENABLE, GREATER 90", (s.Rs(D3DRENDERSTATE_ALPHAREF, 0x90), s.Rs(D3DRENDERSTATE_ALPHAFUNC, D3DCMP_GREATER),
                                         s.Rs(D3DRENDERSTATE_ALPHATESTENABLE, TRUE)));
    s.Rs(D3DRENDERSTATE_ALPHATESTENABLE, FALSE);
    show("DITHERENABLE", s.Rs(D3DRENDERSTATE_DITHERENABLE, TRUE));
    s.Rs(D3DRENDERSTATE_DITHERENABLE, FALSE);
    P("    the states as read again:");
    for (const DWORD i : {2ul, 3ul, 4ul, 5ul, 10ul, 11ul, 12ul, 13ul, 17ul, 18ul, 21ul, 31ul, 32ul, 39ul, 41ul, 43ul, 44ul, 45ul, 46ul, 47ul, 49ul, 51ul, 64ul, 95ul}) {
        DWORD v = 0xDEAD;
        const HRESULT hr = s.dev2 ? s.dev2->GetRenderState(D3DRENDERSTATETYPE(i), &v) : s.dev3->GetRenderState(D3DRENDERSTATETYPE(i), &v);
        if (hr) P(" %lu:0x%08lx", i, hr);
        else P(" %lu=%lx", i, v);
    }
    P("\n");
}

// ---------------------------------------------------------------- lights

struct Light {
    IDirect3DLight* light = nullptr;
    HRESULT Set(OldScene& s, const D3DLIGHT2& from) {
        D3DLIGHT2 l = from;
        l.dwSize = sizeof(l);
        if (!light) s.d3d2 ? s.d3d2->CreateLight(&light, nullptr) : s.d3d3->CreateLight(&light, nullptr);
        return light ? light->SetLight(reinterpret_cast<D3DLIGHT*>(&l)) : E_FAIL;
    }
    HRESULT On(OldScene& s) { return s.vp2 ? s.vp2->AddLight(light) : s.vp3->AddLight(light); }
    HRESULT Off(OldScene& s) { return s.vp2 ? s.vp2->DeleteLight(light) : s.vp3->DeleteLight(light); }
    ~Light() {
        if (light) light->Release();
    }
};

void MoreLights(OldScene& s) {
    const auto pixel = [&](D3DVERTEXTYPE type, const void* v, DWORD flags = 0) {
        s.Clear();
        s.Begin();
        const HRESULT hr = s.Draw(D3DPT_TRIANGLESTRIP, type, v, 4, flags);
        s.End();
        if (s.Read()) P(" 0x%08lx %06lx", hr, Pixel(32, 32));
    };
    D3DVERTEX quad[4];
    const auto normal = [&](float x, float z) {
        memset(quad, 0, sizeof(quad));
        for (int i = 0; i < 4; i++)
            quad[i].x = i & 1 ? 1.0f : -1.0f, quad[i].y = i & 2 ? -1.0f : 1.0f, quad[i].z = 0.5f, quad[i].nx = x, quad[i].nz = z;
    };
    normal(0, -1);
    D3DMATERIAL m = {};
    m.diffuse.r = 0.5f, m.diffuse.g = 0.75f, m.diffuse.b = m.diffuse.a = 1.0f;
    m.ambient.r = 1.0f, m.ambient.g = 0.5f, m.ambient.b = 0.25f;
    s.Material(m);
    s.Ls(D3DLIGHTSTATE_MATERIAL, s.hmat);
    const float deg60 = 1.04719755f, deg100 = 1.74532925f;
    const auto given = [&](D3DLIGHTTYPE type, float r, float g, float b) {
        D3DLIGHT2 l = {};
        l.dltType = type;
        l.dcvColor.r = r, l.dcvColor.g = g, l.dcvColor.b = b, l.dcvColor.a = 1;
        l.dvPosition.z = -1.5f;
        l.dvDirection.z = 1.0f;
        l.dvRange = 10, l.dvFalloff = 1, l.dvAttenuation0 = 1, l.dvTheta = deg60, l.dvPhi = deg100;
        l.dwFlags = D3DLIGHT_ACTIVE;
        return l;
    };
    // (Direct3D 2's: fmtprobe_drawing.cpp.)
    if (s.dev3) {
        P("   A light of 1 0.5 0.25 (material diffuse 0.5 0.75 1, ambient 1 0.5 0.25): SetLight, the draw, the pixel\n");
        const struct {
            const char* name;
            D3DLIGHTTYPE type;
            float a0, a1, a2, range, falloff;
            DWORD ambient;
        } kLights[] = {{"no light, ambient 404040", D3DLIGHTTYPE(0), 0, 0, 0, 0, 0, 0x404040},
                       {"directional", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0},
                       {"directional, ambient 404040", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0x404040},
                       {"point, attenuation 1, 0, 0, range 10", D3DLIGHT_POINT, 1, 0, 0, 10, 0, 0},
                       {"point, attenuation 0, 0.5, 0, range 10", D3DLIGHT_POINT, 0, 0.5f, 0, 10, 0, 0},
                       {"point, attenuation 0, 1, 0, range 10", D3DLIGHT_POINT, 0, 1, 0, 10, 0, 0},
                       {"point, attenuation 0, 0.25, 0, range 10", D3DLIGHT_POINT, 0, 0.25f, 0, 10, 0, 0},
                       {"point, attenuation 0.25, 0.5, 0.5, range 10", D3DLIGHT_POINT, 0.25f, 0.5f, 0.5f, 10, 0, 0},
                       {"point, attenuation 1, 0, 0, range 2", D3DLIGHT_POINT, 1, 0, 0, 2, 0, 0},
                       {"point, attenuation 1, 0, 0, range 2.6", D3DLIGHT_POINT, 1, 0, 0, 2.6f, 0, 0},
                       {"parallel point, attenuation 1, 0, 0, range 10", D3DLIGHT_PARALLELPOINT, 1, 0, 0, 10, 0, 0},
                       {"spot, falloff 0", D3DLIGHT_SPOT, 1, 0, 0, 10, 0, 0},
                       {"spot, falloff 1", D3DLIGHT_SPOT, 1, 0, 0, 10, 1, 0},
                       {"spot, falloff 2", D3DLIGHT_SPOT, 1, 0, 0, 10, 2, 0}};
        for (const bool old : {false, true})
            for (const auto& c : kLights) {
                D3DLIGHT2 l = given(c.type, 1, 0.5f, 0.25f);
                l.dvAttenuation0 = c.a0, l.dvAttenuation1 = c.a1, l.dvAttenuation2 = c.a2, l.dvRange = c.range, l.dvFalloff = c.falloff;
                Light one;
                HRESULT set = 0;
                if (c.type) {
                    set = one.Set(s, l);
                    if (old) {
                        l.dwSize = sizeof(D3DLIGHT);
                        set = one.light->SetLight(reinterpret_cast<D3DLIGHT*>(&l));
                    }
                    one.On(s);
                }
                s.Ls(D3DLIGHTSTATE_AMBIENT, c.ambient);
                P("    %s%-48s 0x%08lx", old ? "D3DLIGHT:  " : "D3DLIGHT2: ", c.name, set);
                pixel(D3DVT_VERTEX, quad);
                P("\n");
                if (c.type) one.Off(s);
            }
        s.Ls(D3DLIGHTSTATE_AMBIENT, 0);
    }
    // Several lights, one of them off or without its highlight; the specular as the normal turns.
    {
        Light a, b;
        a.Set(s, given(D3DLIGHT_DIRECTIONAL, 0.5f, 0, 0));
        b.Set(s, given(D3DLIGHT_DIRECTIONAL, 0.25f, 0.5f, 0));
        a.On(s), b.On(s);
        P("    two lights, of 0.5 0 0 and 0.25 0.5 0:");
        pixel(D3DVT_VERTEX, quad);
        D3DLIGHT2 off = given(D3DLIGHT_DIRECTIONAL, 0.25f, 0.5f, 0);
        off.dwFlags = 0;
        b.Set(s, off);
        P("; the second without D3DLIGHT_ACTIVE:");
        pixel(D3DVT_VERTEX, quad);
        P("\n");
        b.Off(s), a.Off(s);
    }
    P("   The specular alone (0.5 1 1), a directional light of 1, the normal turned by 0, 5, 10, 20, 30, 45 degrees:\n");
    static const float kTurns[6][2] = {{0, 1}, {0.0871557f, 0.9961947f}, {0.1736482f, 0.9848078f}, {0.3420201f, 0.9396926f}, {0.5f, 0.8660254f}, {0.7071068f, 0.7071068f}};
    s.Rs(D3DRENDERSTATE_SPECULARENABLE, TRUE);
    D3DMATERIAL shine = {};
    shine.specular.r = 0.5f, shine.specular.g = shine.specular.b = 1;
    for (const bool highlight : {true, false})
        for (const float power : {0.0f, 1.0f, 5.0f, 20.0f, 100.0f}) {
            if (!highlight && power != 5) continue;
            shine.power = power;
            s.Material(shine);
            D3DLIGHT2 l = given(D3DLIGHT_DIRECTIONAL, 1, 1, 1);
            if (!highlight) l.dwFlags |= D3DLIGHT_NO_SPECULAR;
            Light one;
            one.Set(s, l);
            one.On(s);
            P("    power %g%s:", double(power), highlight ? "" : ", D3DLIGHT_NO_SPECULAR");
            for (const auto& t : kTurns) {
                normal(t[0], -t[1]);
                pixel(D3DVT_VERTEX, quad);
            }
            P("\n");
            one.Off(s);
        }
    s.Rs(D3DRENDERSTATE_SPECULARENABLE, FALSE);
    normal(0, -1);
    m.emissive.r = 0.125f, m.emissive.g = 0.25f;
    s.Material(m);
    Light one;
    one.Set(s, given(D3DLIGHT_DIRECTIONAL, 0.5f, 0.5f, 0.5f));
    one.On(s);
    P("    emissive 0.125 0.25, a light of 0.5:");
    pixel(D3DVT_VERTEX, quad);
    P("; D3DDP_DONOTLIGHT:");
    pixel(D3DVT_VERTEX, quad, D3DDP_DONOTLIGHT);
    const HRESULT mono = s.Ls(D3DLIGHTSTATE_COLORMODEL, D3DCOLOR_MONO);
    P("; COLORMODEL MONO (0x%08lx):", mono);
    pixel(D3DVT_VERTEX, quad);
    s.Ls(D3DLIGHTSTATE_COLORMODEL, D3DCOLOR_RGB);
    s.Ls(D3DLIGHTSTATE_MATERIAL, 0);
    P("; no material:");
    pixel(D3DVT_VERTEX, quad);
    D3DLVERTEX lit[4];
    memset(lit, 0, sizeof(lit));
    for (int i = 0; i < 4; i++) lit[i].x = quad[i].x, lit[i].y = quad[i].y, lit[i].z = 0.5f, lit[i].color = 0xFF4080C0, lit[i].specular = 0xFF101010;
    P("; D3DLVERTEX 4080c0:");
    pixel(D3DVT_LVERTEX, lit);
    s.Ls(D3DLIGHTSTATE_MATERIAL, s.hmat);
    P(", with a material:");
    pixel(D3DVT_LVERTEX, lit);
    P("\n");
    if (s.dev3) {
        // Vertices with a normal and colours: which lights them, by COLORVERTEX.
        struct {
            float x, y, z, nx, ny, nz;
            DWORD c, sp;
        } v[4];
        for (int i = 0; i < 4; i++) v[i] = {quad[i].x, quad[i].y, 0.5f, 0, 0, -1, 0xFF4080C0, 0xFF101010};
        for (const DWORD on : {0u, 1u}) {
            const HRESULT set = s.Ls(D3DLIGHTSTATE_COLORVERTEX, on);
            P("    a normal and the colour 4080c0, D3DLIGHTSTATE_COLORVERTEX %lu (0x%08lx):", on, set);
            s.Clear();
            s.Begin();
            HRESULT hr = s.dev3->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_SPECULAR, v, 4, 0);
            s.End();
            if (s.Read()) P(" 0x%08lx %06lx", hr, Pixel(32, 32));
            s.Clear();
            s.Begin();
            hr = s.dev3->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_SPECULAR, v, 4, D3DDP_DONOTLIGHT);
            s.End();
            if (s.Read()) P(", D3DDP_DONOTLIGHT 0x%08lx %06lx\n", hr, Pixel(32, 32));
        }
        float bare[4][3];
        for (int i = 0; i < 4; i++) bare[i][0] = quad[i].x, bare[i][1] = quad[i].y, bare[i][2] = 0.5f;
        s.Clear();
        s.Begin();
        const HRESULT hr = s.dev3->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ, bare, 4, 0);
        s.End();
        if (s.Read()) P("    positions alone: 0x%08lx %06lx\n", hr, Pixel(32, 32));
    }
    // Fog by the light states: at z 0.5, from 0 to 1.
    static const char* const kModes[] = {"NONE", "EXP", "EXP2", "LINEAR"};
    s.Rs(D3DRENDERSTATE_FOGENABLE, TRUE);
    s.Rs(D3DRENDERSTATE_FOGCOLOR, 0xFF0000);
    s.Ls(D3DLIGHTSTATE_FOGSTART, Bits(0));
    s.Ls(D3DLIGHTSTATE_FOGEND, Bits(1));
    s.Ls(D3DLIGHTSTATE_FOGDENSITY, Bits(1));
    P("    D3DLIGHTSTATE_FOGMODE, a lit vertex, then D3DLVERTEX:");
    for (DWORD mode = D3DFOG_NONE; mode <= D3DFOG_LINEAR; mode++) {
        const HRESULT set = s.Ls(D3DLIGHTSTATE_FOGMODE, mode);
        P(" %s (0x%08lx)", kModes[mode], set);
        pixel(D3DVT_VERTEX, quad);
        pixel(D3DVT_LVERTEX, lit);
        P(";");
    }
    P("\n");
    s.Rs(D3DRENDERSTATE_FOGENABLE, FALSE);
    s.Ls(D3DLIGHTSTATE_FOGMODE, D3DFOG_NONE);
    one.Off(s);
}

// ---------------------------------------------------------------- calls

void Calls(OldScene& s) {
    // Begin, Vertex, End, and the indexed way.
    const Tl v[4] = {{0, 0, 0.5f, 1, 0xFF4080C0, 0, 0, 0}, {16, 0, 0.5f, 1, 0xFF4080C0, 0, 0, 0}, {0, 16, 0.5f, 1, 0xFF4080C0, 0, 0, 0}, {16, 16, 0.5f, 1, 0xFF4080C0, 0, 0, 0}};
    HRESULT r[8] = {};
    s.Clear();
    s.Begin();
    r[0] = s.dev2 ? s.dev2->Begin(D3DPT_TRIANGLESTRIP, D3DVT_TLVERTEX, 0) : s.dev3->Begin(D3DPT_TRIANGLESTRIP, kTlOld, 0);
    for (int i = 0; i < 4; i++) r[1 + i] = s.dev2 ? s.dev2->Vertex(const_cast<Tl*>(&v[i])) : s.dev3->Vertex(const_cast<Tl*>(&v[i]));
    r[5] = s.dev2 ? s.dev2->End(0) : s.dev3->End(0);
    r[6] = s.dev2 ? s.dev2->End(0) : s.dev3->End(0);
    s.End();
    if (s.Read()) P("    Begin 0x%08lx, Vertex 0x%08lx 0x%08lx, End 0x%08lx, again 0x%08lx: %06lx\n", r[0], r[1], r[4], r[5], r[6], Pixel(8, 8));
    s.Clear();
    s.Begin();
    r[0] = s.dev2 ? s.dev2->BeginIndexed(D3DPT_TRIANGLESTRIP, D3DVT_TLVERTEX, const_cast<Tl*>(v), 4, 0)
                  : s.dev3->BeginIndexed(D3DPT_TRIANGLESTRIP, kTlOld, const_cast<Tl*>(v), 4, 0);
    for (WORD i = 0; i < 4; i++) r[1 + i] = s.dev2 ? s.dev2->Index(i) : s.dev3->Index(i);
    r[5] = s.dev2 ? s.dev2->Index(9) : s.dev3->Index(9);
    r[6] = s.dev2 ? s.dev2->End(0) : s.dev3->End(0);
    s.End();
    if (s.Read()) P("    BeginIndexed 0x%08lx, Index 0x%08lx 0x%08lx, past the vertices 0x%08lx, End 0x%08lx: %06lx\n", r[0], r[1], r[4], r[5], r[6], Pixel(8, 8));
    s.Begin();
    r[0] = s.dev2 ? s.dev2->Begin(D3DPT_TRIANGLELIST, D3DVT_TLVERTEX, 0) : s.dev3->Begin(D3DPT_TRIANGLELIST, kTlOld, 0);
    r[1] = s.dev2 ? s.dev2->Begin(D3DPT_TRIANGLELIST, D3DVT_TLVERTEX, 0) : s.dev3->Begin(D3DPT_TRIANGLELIST, kTlOld, 0);
    r[2] = s.Rs(D3DRENDERSTATE_ALPHAREF, 1);
    r[3] = s.Quad(0, 0, 4, 4, 0xFFFFFFFF);
    r[4] = s.dev2 ? s.dev2->End(0) : s.dev3->End(0);
    s.End();
    P("    Begin 0x%08lx, Begin again 0x%08lx, SetRenderState 0x%08lx, DrawPrimitive 0x%08lx, End 0x%08lx\n", r[0], r[1], r[2], r[3], r[4]);
    r[0] = s.Quad(0, 0, 4, 4, 0xFFFFFFFF);
    P("    DrawPrimitive outside a scene: 0x%08lx\n", r[0]);
    // Lights in the viewport's list, by the order they were added in; viewports in the device's.
    Light a, b, c;
    const D3DLIGHT2 l = [] {
        D3DLIGHT2 d = {};
        d.dltType = D3DLIGHT_DIRECTIONAL, d.dvDirection.z = 1, d.dwFlags = D3DLIGHT_ACTIVE;
        return d;
    }();
    a.Set(s, l), b.Set(s, l), c.Set(s, l);
    a.On(s), b.On(s), c.On(s);
    P("    AddLight of the first again 0x%08lx; NextLight HEAD, NEXT, NEXT, NEXT, TAIL:", a.On(s));
    const auto which = [&](IDirect3DLight* got) { return got == a.light ? "first" : got == b.light ? "second" : got == c.light ? "third" : got ? "another" : "none"; };
    IDirect3DLight* at = nullptr;
    for (const DWORD w : {DWORD(D3DNEXT_HEAD), DWORD(D3DNEXT_NEXT), DWORD(D3DNEXT_NEXT), DWORD(D3DNEXT_NEXT), DWORD(D3DNEXT_TAIL)}) {
        IDirect3DLight* got = nullptr;
        const HRESULT hr = s.vp2 ? s.vp2->NextLight(at, &got, w) : s.vp3->NextLight(at, &got, w);
        P(" %s (0x%08lx)", which(got), hr);
        if (got) got->Release();  // (the viewport and this function hold it)
        if (got) at = got;
    }
    P("\n    DeleteLight 0x%08lx 0x%08lx 0x%08lx, again 0x%08lx", a.Off(s), b.Off(s), c.Off(s), c.Off(s));
    D3DLIGHTDATA ld = {};
    ld.dwSize = sizeof(ld);
    P("; LightElements 0x%08lx", s.vp2 ? s.vp2->LightElements(0, &ld) : s.vp3->LightElements(0, &ld));
    // The background, by material and by depth surface.
    BOOL valid = 5;
    D3DMATERIALHANDLE back = 5;
    HRESULT hr = s.vp2 ? s.vp2->GetBackground(&back, &valid) : s.vp3->GetBackground(&back, &valid);
    P("; GetBackground 0x%08lx, %lu, valid %d", hr, back, valid);
    IDirectDrawSurface* depth = reinterpret_cast<IDirectDrawSurface*>(1);
    IDirectDrawSurface4* depth4 = nullptr;
    valid = 5;
    hr = s.vp2 ? s.vp2->GetBackgroundDepth(&depth, &valid) : s.vp3->GetBackgroundDepth2(&depth4, &valid);
    P("; GetBackgroundDepth 0x%08lx, %s, valid %d\n", hr, (s.vp2 ? !depth : !depth4) ? "none" : "some", valid);
    // A depth surface as the background: what the clear leaves in the Z buffer.
    DDSURFACEDESC zd = {};
    zd.dwSize = sizeof(zd);
    zd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_ZBUFFERBITDEPTH;
    zd.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | (s.hardware ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
    zd.dwWidth = zd.dwHeight = 64, zd.dwZBufferBitDepth = 16;
    IDirectDrawSurface* z[2] = {};
    for (auto*& one : z) s.dd->CreateSurface(&zd, &one, nullptr);
    if (z[0] && z[1]) {
        const auto depthFill = [](IDirectDrawSurface* to, DWORD v) {
            DDBLTFX fx = {};
            fx.dwSize = sizeof(fx);
            fx.dwFillDepth = v;
            return to->Blt(nullptr, nullptr, nullptr, DDBLT_DEPTHFILL | DDBLT_WAIT, &fx);
        };
        IDirectDrawSurface4* back4 = nullptr;
        IDirectDrawSurface4* rt4 = nullptr;
        z[1]->QueryInterface(IID_IDirectDrawSurface4, reinterpret_cast<void**>(&back4));
        s.rt->QueryInterface(IID_IDirectDrawSurface4, reinterpret_cast<void**>(&rt4));
        depthFill(z[0], 0x1111), depthFill(z[1], 0x4321);
        const HRESULT attached = s.rt->AddAttachedSurface(z[0]);
        const HRESULT target = s.dev2 ? s.dev2->SetRenderTarget(s.rt, 0) : s.dev3->SetRenderTarget(rt4, 0);
        const HRESULT given = s.vp2 ? s.vp2->SetBackgroundDepth(z[1]) : s.vp3->SetBackgroundDepth2(back4);
        D3DRECT all;
        all.x1 = all.y1 = 0, all.x2 = all.y2 = 64;
        const HRESULT cleared = s.vp2 ? s.vp2->Clear(1, &all, D3DCLEAR_ZBUFFER) : s.vp3->Clear(1, &all, D3DCLEAR_ZBUFFER);
        DDSURFACEDESC l = {};
        l.dwSize = sizeof(l);
        WORD word = 0;
        if (SUCCEEDED(z[0]->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) word = *static_cast<const WORD*>(l.lpSurface), z[0]->Unlock(nullptr);
        const HRESULT gone = s.vp2 ? s.vp2->SetBackgroundDepth(nullptr) : s.vp3->SetBackgroundDepth2(nullptr);
        P("    a background depth of 4321: attached 0x%08lx, target 0x%08lx, SetBackgroundDepth 0x%08lx, Clear 0x%08lx, the Z buffer then %x; none 0x%08lx\n",
          attached, target, given, cleared, word, gone);
        s.rt->DeleteAttachedSurface(0, z[0]);
        s.dev2 ? s.dev2->SetRenderTarget(s.rt, 0) : s.dev3->SetRenderTarget(rt4, 0);
        if (back4) back4->Release();
        if (rt4) rt4->Release();
    }
    // (z[1] is let go with the program: Windows' viewport keeps the pointer.)
    if (z[0]) z[0]->Release();
    if (s.vp3) {
        D3DRECT all;
        all.x1 = all.y1 = 0, all.x2 = all.y2 = 32;
        hr = s.vp3->Clear2(1, &all, D3DCLEAR_TARGET, 0xFF123456, 1.0f, 0);
        const bool read = s.Read();
        P("    Clear2 of 0,0-32,32 to 123456: 0x%08lx, %06lx, outside %06lx; with a Z buffer asked for and none there 0x%08lx\n", hr, read ? Pixel(8, 8) : 0,
          read ? Pixel(40, 40) : 0, s.vp3->Clear2(1, &all, D3DCLEAR_ZBUFFER, 0, 1.0f, 0));
    }
    // Light and transform states read back.
    DWORD v0 = 0xDEAD;
    hr = s.dev2 ? s.dev2->GetLightState(D3DLIGHTSTATE_MATERIAL, &v0) : s.dev3->GetLightState(D3DLIGHTSTATE_MATERIAL, &v0);
    P("    GetLightState(MATERIAL) 0x%08lx, %s\n", hr, v0 == s.hmat ? "the material" : v0 ? "another" : "0");
    s.Ls(D3DLIGHTSTATE_MATERIAL, 0);
    D3DMATRIX two = Identity(), got = {};
    two._11 = 2, two._41 = 1;
    s.Transform(D3DTRANSFORMSTATE_WORLD, two);
    D3DMATRIX three = Identity();
    three._11 = 3, three._41 = 5;
    hr = s.dev2 ? s.dev2->MultiplyTransform(D3DTRANSFORMSTATE_WORLD, &three) : s.dev3->MultiplyTransform(D3DTRANSFORMSTATE_WORLD, &three);
    s.dev2 ? s.dev2->GetTransform(D3DTRANSFORMSTATE_WORLD, &got) : s.dev3->GetTransform(D3DTRANSFORMSTATE_WORLD, &got);
    P("    a world of scale 2, move 1, multiplied by one of scale 3, move 5 (0x%08lx): scale %g, move %g\n", hr, double(got._11), double(got._41));
    s.Transform(D3DTRANSFORMSTATE_WORLD, Identity());
    // Texture handles exchanged, and one after the target was changed.
    if (s.dev2 && s.formats.opaque.found) {
        IDirect3DTexture2* const red = s.Texture(s.formats.opaque.f, 8, 1, [](int, int, int) { return 0xFFFF0000; }, &hr);
        IDirect3DTexture2* const blue = s.Texture(s.formats.opaque.f, 8, 1, [](int, int, int) { return 0xFF0000FF; }, &hr);
        if (red && blue) {
            const auto show = [&] {
                s.Clear();
                s.Begin();
                s.Quad(0, 0, 16, 16, 0xFFFFFFFF);
                s.End();
                if (s.Read()) P(" %06lx", Pixel(8, 8));
            };
            s.Rs(D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_COPY);
            s.Set(red);
            P("    a red texture's handle set, drawn:");
            show();
            hr = s.dev2->SwapTextureHandles(red, blue);
            P("; SwapTextureHandles with a blue one 0x%08lx, the handle not set again:", hr);
            show();
            s.Set(red);
            P("; red's handle set again:");
            show();
            hr = s.dev2->SwapTextureHandles(red, blue);
            s.Set(red);
            IDirectDrawSurface* other = nullptr;
            DDPIXELFORMAT f = {};
            f.dwSize = sizeof(f);
            s.rt->GetPixelFormat(&f);
            const Rgb same = {"", f.dwRGBBitCount, f.dwRBitMask, f.dwGBitMask, f.dwBBitMask, 0};
            if (SUCCEEDED(OldTarget(s.dd, s.hardware, &same, &other))) {
                hr = s.dev2->SetRenderTarget(other, 0);
                P("; SetRenderTarget 0x%08lx and back 0x%08lx, the handle not set again:", hr, s.dev2->SetRenderTarget(s.rt, 0));
                show();
                s.Set(red);
                P(", set again:");
                show();
                other->Release();
            }
            P("\n");
            IDirect3DTexture* old = nullptr;
            red->QueryInterface(IID_IDirect3DTexture, reinterpret_cast<void**>(&old));
            if (old) P("    IDirect3DTexture::Unload 0x%08lx, PaletteChanged 0x%08lx\n", old->Unload(), old->PaletteChanged(0, 1)), old->Release();
            s.Set(nullptr);
        }
        if (red) red->Release();
        if (blue) blue->Release();
    }
}

// The fog's light states without a start and end, and with them alike; then arguments out of range, each
// named before it is given (Windows crashed on one of them).
void FogAgain(OldScene& s) {
    D3DMATERIAL m = {};
    m.diffuse.r = m.diffuse.g = m.diffuse.b = 1;
    s.Material(m);
    s.Ls(D3DLIGHTSTATE_MATERIAL, 0);
    D3DLVERTEX lit[4];
    memset(lit, 0, sizeof(lit));
    s.Rs(D3DRENDERSTATE_FOGENABLE, TRUE);
    s.Rs(D3DRENDERSTATE_FOGCOLOR, 0xFF0000);
    static const struct {
        float start, end, density;
    } kFogs[] = {{0, 0, 1}, {0, 0, 0}, {0.5f, 0.5f, 1}, {0.25f, 0.75f, 1}, {0.75f, 0.25f, 1}};
    static const char* const kModes[] = {"NONE", "EXP", "EXP2", "LINEAR"};
    P("   Fog ff0000 by the light states over a D3DLVERTEX of 4080c0 at z 0.3, 0.5, 0.7:\n");
    for (const auto& f : kFogs)
        for (DWORD mode = D3DFOG_EXP; mode <= D3DFOG_LINEAR; mode++) {
            s.Ls(D3DLIGHTSTATE_FOGMODE, mode);
            s.Ls(D3DLIGHTSTATE_FOGSTART, Bits(f.start));
            s.Ls(D3DLIGHTSTATE_FOGEND, Bits(f.end));
            s.Ls(D3DLIGHTSTATE_FOGDENSITY, Bits(f.density));
            P("    %-6s start %g, end %g, density %g:", kModes[mode], double(f.start), double(f.end), double(f.density));
            for (const float z : {0.3f, 0.5f, 0.7f}) {
                for (int i = 0; i < 4; i++) lit[i].x = i & 1 ? 1.0f : -1.0f, lit[i].y = i & 2 ? -1.0f : 1.0f, lit[i].z = z, lit[i].color = 0xFF4080C0;
                s.Clear();
                s.Begin();
                const HRESULT hr = s.dev2 ? s.dev2->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DVT_LVERTEX, lit, 4, 0)
                                          : s.dev3->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_LVERTEX, lit, 4, 0);
                s.End();
                if (s.Read()) P(" %06lx", Pixel(32, 32));
                if (hr) P(" (0x%08lx)", hr);
            }
            P("\n");
        }
    s.Rs(D3DRENDERSTATE_FOGENABLE, FALSE);
    s.Ls(D3DLIGHTSTATE_FOGMODE, D3DFOG_NONE);
}
void OddCalls(OldScene& s) {
    if (s.dev2) {
        s.Rs(D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_COPY);
        P("    a handle no texture has (0x7777) set:");
        P(" 0x%08lx, drawn:", s.Rs(D3DRENDERSTATE_TEXTUREHANDLE, 0x7777));
        s.Clear();
        s.Begin();
        s.Quad(0, 0, 16, 16, 0xFFFFFFFF);
        s.End();
        if (s.Read()) P(" %06lx\n", Pixel(8, 8));
        s.Rs(D3DRENDERSTATE_TEXTUREHANDLE, 0);
    }
    P("    SetLightState(9):");
    P(" 0x%08lx; SetLightState(0):", s.Ls(D3DLIGHTSTATETYPE(9), 0));
    P(" 0x%08lx; SetLightState(MATERIAL, 77):", s.Ls(D3DLIGHTSTATETYPE(0), 0));
    P(" 0x%08lx\n", s.Ls(D3DLIGHTSTATE_MATERIAL, 77));
}

// ZBIAS and depth of the older devices: how far behind a surface at 0.5 another is still drawn over it.
void OldBias(OldScene& s) {
    DDSURFACEDESC d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_ZBUFFERBITDEPTH;
    d.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | (s.hardware ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
    d.dwWidth = d.dwHeight = 64;
    d.dwZBufferBitDepth = 16;
    IDirectDrawSurface* z = nullptr;
    HRESULT hr = s.dd->CreateSurface(&d, &z, nullptr);
    if (z) hr = s.rt->AddAttachedSurface(z);
    if (SUCCEEDED(hr)) {
        IDirectDrawSurface4* rt4 = nullptr;
        if (s.dev3) s.rt->QueryInterface(IID_IDirectDrawSurface4, reinterpret_cast<void**>(&rt4));
        hr = s.dev2 ? s.dev2->SetRenderTarget(s.rt, 0) : rt4 ? s.dev3->SetRenderTarget(rt4, 0) : E_FAIL;
        if (rt4) rt4->Release();
    }
    P("    a Z buffer of 16 bits: 0x%08lx; ZBIAS, drawn over 0.5 up to this many steps of 1/65536 behind:", hr);
    if (SUCCEEDED(hr)) {
        static const DWORD kBias[8] = {0, 1, 2, 3, 4, 8, 15, 16};
        s.Rs(D3DRENDERSTATE_ZENABLE, TRUE);
        s.Rs(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
        s.Rs(D3DRENDERSTATE_ZFUNC, D3DCMP_ALWAYS);
        s.Clear();
        s.Begin();
        s.Quad(0, 0, 64, 64, 0xFF000000);
        s.Rs(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
        for (int b = 0; b < 8; b++) {
            s.Rs(D3DRENDERSTATE_ZBIAS, kBias[b]);
            for (int i = 0; i < 32; i++) s.Quad(float(i) * 2, float(b) * 8, 2, 8, 0xFFFFFFFF, 0, 1, 0.5f + float(i) / 65536);
        }
        s.End();
        s.Rs(D3DRENDERSTATE_ZBIAS, 0);
        if (s.Read())
            for (int b = 0; b < 8; b++) {
                int last = -1;
                for (int i = 0; i < 32; i++)
                    if (Pixel(i * 2, b * 8 + 4)) last = i;
                P(" %lu: %d", kBias[b], last);
            }
        s.Rs(D3DRENDERSTATE_ZENABLE, FALSE);
    }
    P("\n");
    if (z) z->Release();
}

}  // namespace

void OldBlends(IDirectDraw7*) {
    for (const int version : {2, 3}) EachOld("Texture blend modes and texture states", version, OldTextures);
}
void OldRenderStates(IDirectDraw7*) {
    for (const int version : {2, 3})
        EachOld("The older render states", version, [](OldScene& s) {
            OldStates(s);
            OldBias(s);
        });
}
void OldMoreLights(IDirectDraw7*) {
    for (const int version : {2, 3}) EachOld("Lights, materials and the light states", version, MoreLights);
}
void OldCalls(IDirectDraw7*) {
    for (const int version : {2, 3}) EachOld("Vertices one by one, lists and handles", version, Calls);
}
void OldFogAgain(IDirectDraw7*) {
    for (const int version : {2, 3}) EachOld("The light states' fog again", version, FogAgain);
}
void OldOddCalls(IDirectDraw7*) {
    for (const int version : {2, 3}) EachOld("Arguments out of range", version, OddCalls);
}
