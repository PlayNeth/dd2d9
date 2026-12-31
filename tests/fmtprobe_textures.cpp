// fmtprobe: what Direct3D 7 makes of a texture:
//   - colour keys: which pixels go, with each filter, stage op, blend and alpha test;
//   - each format a device lists: what its bits are as colours, palettes and their alpha, DXT;
//   - mipmaps: the level drawn at each reduction, with bias and limits;
//   - addresses past the edge, WRAP0, the coordinate sets, sizes, transforms and generated ones;
//   - bump maps and cube maps;
//   - Load, SetLOD, a copy into a texture, one drawn into, a surface that is no texture.
#include "fmtprobe_scene.h"

namespace {

const DWORD T = D3DTA_TEXTURE, D = D3DTA_DIFFUSE, C = D3DTA_CURRENT;
const Stage kTexture = {D3DTOP_SELECTARG1, T, D, D3DTOP_SELECTARG1, T, D, 0};
const Stage kModulate = {D3DTOP_MODULATE, T, D, D3DTOP_MODULATE, T, D, 0};
const Stage kOff = {D3DTOP_DISABLE, T, C, D3DTOP_DISABLE, T, C, -1};

struct Formats {
    DDPIXELFORMAT f[64];
    int n = 0;
    explicit Formats(IDirect3DDevice7* dev) { dev->EnumTextureFormats(Add, this); }
    static HRESULT CALLBACK Add(DDPIXELFORMAT* f, void* me) {
        auto* const s = static_cast<Formats*>(me);
        if (s->n < 64) s->f[s->n++] = *f;
        return D3DENUMRET_OK;
    }
    // A plain RGB one of `bits` with these masks (alpha: its mask; 0: none).
    const DDPIXELFORMAT* Rgb(DWORD bits, DWORD red, DWORD alpha) const {
        for (int i = 0; i < n; i++)
            if ((f[i].dwFlags & DDPF_RGB) && !(f[i].dwFlags & (DDPF_PALETTEINDEXED1 | DDPF_PALETTEINDEXED2 | DDPF_PALETTEINDEXED4 | DDPF_PALETTEINDEXED8)) &&
                f[i].dwRGBBitCount == bits && f[i].dwRBitMask == red && ((f[i].dwFlags & DDPF_ALPHAPIXELS) ? f[i].dwRGBAlphaBitMask : 0) == alpha)
                return &f[i];
        return nullptr;
    }
    const DDPIXELFORMAT* With(DWORD flag) const {
        for (int i = 0; i < n; i++)
            if (f[i].dwFlags & flag) return &f[i];
        return nullptr;
    }
    // The best there is for colours: 32 bits with alpha, 4-4-4-4, 5-6-5.
    const DDPIXELFORMAT* Best() const {
        if (const auto* p = Rgb(32, 0xFF0000, 0xFF000000)) return p;
        if (const auto* p = Rgb(16, 0x0F00, 0xF000)) return p;
        return Rgb(16, 0xF800, 0);
    }
};

DWORD Pack(const DDPIXELFORMAT& f, DWORD argb) {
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

void FormatText(const DDPIXELFORMAT& f, char* out, size_t n) {
    if (f.dwFlags & DDPF_FOURCC) {
        snprintf(out, n, "%.4s", reinterpret_cast<const char*>(&f.dwFourCC));
    } else {
        snprintf(out, n, "%lu bits, flags %lx, %lx %lx %lx %lx", f.dwRGBBitCount, f.dwFlags, f.dwRBitMask, f.dwGBitMask, f.dwBBitMask,
                 f.dwRGBAlphaBitMask);
    }
}

IDirectDrawSurface7* NewTexture(const Scene& s, bool hardware, const DDPIXELFORMAT& f, int w, int h, int levels, HRESULT* hr, DWORD caps2 = 0,
                                DWORD caps = 0) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | (levels > 1 ? DDSD_MIPMAPCOUNT : 0);
    d.ddsCaps.dwCaps = DDSCAPS_TEXTURE | caps | (levels > 1 ? DDSCAPS_MIPMAP | DDSCAPS_COMPLEX : 0) |
                       (hardware || caps ? 0 : DDSCAPS_SYSTEMMEMORY);
    d.ddsCaps.dwCaps2 = caps2 | (hardware && !caps ? DDSCAPS2_TEXTUREMANAGE : 0);
    d.dwWidth = DWORD(w), d.dwHeight = DWORD(h);
    d.dwMipMapCount = DWORD(levels);
    d.ddpfPixelFormat = f;
    IDirectDrawSurface7* t = nullptr;
    *hr = s.dd->CreateSurface(&d, &t, nullptr);
    return t;
}

// Every texel of a surface from its place: value(x, y), as its bits are.
template <class Value> HRESULT Fill(IDirectDrawSurface7* t, const Value& value) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    const HRESULT hr = t->Lock(nullptr, &d, DDLOCK_WAIT, nullptr);
    if (FAILED(hr)) return hr;
    const DWORD bits = d.ddpfPixelFormat.dwRGBBitCount;
    for (int y = 0; y < int(d.dwHeight); y++) {
        BYTE* const row = static_cast<BYTE*>(d.lpSurface) + y * d.lPitch;
        for (int x = 0; x < int(d.dwWidth); x++) {
            const DWORD v = value(x, y);
            if (bits >= 8) {
                memcpy(row + x * int(bits / 8), &v, bits / 8);
            } else {
                const int per = int(8 / bits), at = x % per * int(bits);
                const DWORD mask = (1u << bits) - 1;
                row[x / per] = BYTE((row[x / per] & ~(mask << at)) | (v & mask) << at);
            }
        }
    }
    t->Unlock(nullptr);
    return hr;
}

IDirectDrawSurface7* Below(IDirectDrawSurface7* t) {
    DDSCAPS2 c = {};
    c.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_MIPMAP;
    c.dwCaps2 = DDSCAPS2_MIPMAPSUBLEVEL;
    IDirectDrawSurface7* next = nullptr;
    t->GetAttachedSurface(&c, &next);
    return next;
}

HRESULT TexturedQuad(const Scene& s, const Sheet& sheet, float u0, float v0, float u1, float v1, DWORD diffuse = 0xFFFFFFFF) {
    const float x = sheet.X(), y = sheet.Y();
    Tl q[4] = {{x, y, 0.5f, 1, diffuse, 0, u0, v0}, {x + 16, y, 0.5f, 1, diffuse, 0, u1, v0},
               {x, y + 16, 0.5f, 1, diffuse, 0, u0, v1}, {x + 16, y + 16, 0.5f, 1, diffuse, 0, u1, v1}};
    return s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, kTlFvf, q, 4, 0);
}

void Filter(const Scene& s, DWORD stage, bool linear) {
    s.Ts(stage, D3DTSS_MAGFILTER, linear ? D3DTFG_LINEAR : D3DTFG_POINT);
    s.Ts(stage, D3DTSS_MINFILTER, linear ? D3DTFN_LINEAR : D3DTFN_POINT);
}

// ---------------------------------------------------------------- colour keys

void SetKey(IDirectDrawSurface7* t, DWORD low, DWORD high, DWORD which = DDCKEY_SRCBLT) {
    DDCOLORKEY k = {low, high};
    t->SetColorKey(which | (low != high ? DDCKEY_COLORSPACE : 0), &k);
}

void Keys(const Scene& s, bool hardware) {
    const Formats formats(s.dev);
    static const struct {
        const char* name;
        DWORD bits, red, alpha;
    } kFormats[] = {{"5-6-5", 16, 0xF800, 0},
                    {"1-5-5-5", 16, 0x7C00, 0x8000},
                    {"5-5-5", 16, 0x7C00, 0},
                    {"4-4-4-4", 16, 0x0F00, 0xF000},
                    {"8-8-8 in 32 bits", 32, 0xFF0000, 0},
                    {"8-8-8-8", 32, 0xFF0000, 0xFF000000},
                    {"8-bit palettized", 8, 0, 0}};
    IDirectDrawPalette* pal = nullptr;
    PALETTEENTRY e[256];
    for (int i = 0; i < 256; i++) e[i] = {BYTE(i * 16 + 8), BYTE(255 - i), BYTE(i), 0};
    s.dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256, e, &pal, nullptr);
    P("   Four texels across 16 pixels: the key, a neighbour of it (one blue step), white, the key with its alpha turned over (or black);\n"
      "   on 303030; vertices 80208040; TEXTURE is SELECTARG1, MODULATE both colour and alpha:\n");
    for (const auto& k : kFormats) {
        const DDPIXELFORMAT* const f = k.red ? formats.Rgb(k.bits, k.red, k.alpha) : formats.With(DDPF_PALETTEINDEXED8);
        if (!f) {
            P("    (%s: not listed)\n", k.name);
            continue;
        }
        HRESULT hr = 0;
        IDirectDrawSurface7* const t = NewTexture(s, hardware, *f, 4, 4, 1, &hr);
        P("    %s: 0x%08lx\n", k.name, hr);
        if (!t) continue;
        const DWORD key = k.red ? Pack(*f, 0xFFFF00FF) : 5;
        const DWORD one = k.red ? f->dwBBitMask & (0 - f->dwBBitMask) : 1;
        const DWORD texels[4] = {key, key ^ one, k.red ? Pack(*f, 0xFFFFFFFF) : 9, k.red ? key ^ k.alpha : 0};
        if (!k.red) t->SetPalette(pal);
        Fill(t, [&](int x, int) { return k.red && !k.alpha && x == 3 ? 0 : texels[x]; });
        s.Plain();
        s.SetStage(0, kTexture);
        s.dev->SetTexture(0, t);
        Sheet sheet(s);
        sheet.Begin(0x303030);
        const auto draw = [&](const char* name) { sheet.Done(TexturedQuad(s, sheet, 0, 0, 1, 1, 0x80208040), "%s", name); };
        draw("no key, COLORKEYENABLE off");
        s.Rs(D3DRENDERSTATE_COLORKEYENABLE, TRUE);
        draw("no key, on");
        SetKey(t, key, key);
        draw("TEXTURE");
        s.Rs(D3DRENDERSTATE_COLORKEYENABLE, FALSE);
        draw("COLORKEYENABLE off");
        s.Rs(D3DRENDERSTATE_COLORKEYENABLE, TRUE);
        s.SetStage(0, kModulate);
        draw("MODULATE");
        s.SetStage(0, {D3DTOP_SELECTARG2, T, D, D3DTOP_SELECTARG2, T, D, 0});
        draw("the diffuse alone");
        s.SetStage(0, {D3DTOP_SELECTARG1, T, D, D3DTOP_DISABLE, T, D, 0});
        draw("TEXTURE, ALPHAOP DISABLE");
        s.SetStage(0, {D3DTOP_DISABLE, T, D, D3DTOP_DISABLE, T, D, 0});
        draw("COLOROP DISABLE");
        s.SetStage(0, kModulate);
        s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
        s.Rs(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
        s.Rs(D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
        draw("MODULATE blended by alpha");
        s.Rs(D3DRENDERSTATE_SRCBLEND, D3DBLEND_ONE);
        s.Rs(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ONE);
        draw("MODULATE added");
        s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
        s.SetStage(0, kTexture);
        s.Rs(D3DRENDERSTATE_ALPHATESTENABLE, TRUE);
        s.Rs(D3DRENDERSTATE_ALPHAREF, 0x40);
        s.Rs(D3DRENDERSTATE_ALPHAFUNC, D3DCMP_GREATER);
        draw("TEXTURE, alpha test GREATER 40");
        s.Rs(D3DRENDERSTATE_ALPHAFUNC, D3DCMP_LESS);
        draw("TEXTURE, alpha test LESS 40");
        s.Rs(D3DRENDERSTATE_ALPHATESTENABLE, FALSE);
        s.Rs(D3DRENDERSTATE_COLORKEYBLENDENABLE, TRUE);
        draw("COLORKEYBLENDENABLE too");
        s.Rs(D3DRENDERSTATE_COLORKEYENABLE, FALSE);
        draw("COLORKEYBLENDENABLE alone");
        s.Rs(D3DRENDERSTATE_COLORKEYENABLE, TRUE);
        s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
        s.Rs(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
        s.Rs(D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
        draw("COLORKEYBLENDENABLE too, blended by alpha");
        s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
        s.Rs(D3DRENDERSTATE_COLORKEYBLENDENABLE, FALSE);
        SetKey(t, key & ~one, key | one);
        draw("a key range of the two");
        t->SetColorKey(DDCKEY_SRCBLT, nullptr);
        draw("the key taken away");
        SetKey(t, key, key, DDCKEY_DESTBLT);
        draw("a destination key alone");
        SetKey(t, key ^ k.alpha, key ^ k.alpha);
        draw("the key's own alpha turned over");
        SetKey(t, key, key);
        Filter(s, 0, true);
        draw("TEXTURE, linear");
        s.Rs(D3DRENDERSTATE_COLORKEYENABLE, FALSE);
        draw("TEXTURE, linear, COLORKEYENABLE off");
        s.Rs(D3DRENDERSTATE_COLORKEYENABLE, TRUE);
        s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
        draw("TEXTURE, linear, blended by alpha");
        s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
        Filter(s, 0, false);
        // In stage 1, over the diffuse.
        s.SetStage(0, {D3DTOP_SELECTARG2, T, D, D3DTOP_SELECTARG2, T, D, -1});
        s.SetStage(1, {D3DTOP_SELECTARG1, T, C, D3DTOP_SELECTARG2, T, C, 1});
        s.Ts(1, D3DTSS_TEXCOORDINDEX, 0);
        s.dev->SetTexture(0, nullptr);
        s.dev->SetTexture(1, t);
        draw("in stage 1");
        s.dev->SetTexture(1, nullptr);
        s.SetStage(1, kOff);
        sheet.EndRows(8);
        s.Rs(D3DRENDERSTATE_COLORKEYENABLE, FALSE);
        s.dev->SetTexture(0, nullptr);
        t->Release();
    }
    if (pal) pal->Release();
}

// ---------------------------------------------------------------- formats

void PrintTexels(const char* what, int columns = 4) {
    P("      %s:", what);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < columns; x++) P(" %lx", g_picture.At(x * 4 + 2, y * 4 + 2));
    P("\n");
}

// The 4x4 texture in stage 0 as colours and as its alpha.
void DrawTexels(const Scene& s, const char* what, bool alpha) {
    char name[96];
    for (int way = 0; way <= int(alpha); way++) {
        s.SetStage(0, {D3DTOP_SELECTARG1, way ? T | D3DTA_ALPHAREPLICATE : T, D, D3DTOP_SELECTARG1, T, D, 0});
        Sheet sheet(s);
        sheet.Begin();
        const HRESULT hr = TexturedQuad(s, sheet, 0, 0, 1, 1);
        s.dev->EndScene();
        if (!s.Read()) return;
        snprintf(name, sizeof(name), "%s%s (0x%08lx)", what, way ? ", its alpha" : "", hr);
        PrintTexels(name);
    }
}

void TextureFormats(const Scene& s, bool hardware) {
    const Formats formats(s.dev);
    s.Plain();
    for (int i = 0; i < formats.n; i++) {
        const DDPIXELFORMAT& f = formats.f[i];
        char text[96];
        FormatText(f, text, sizeof(text));
        if (f.dwFlags & (DDPF_BUMPDUDV | DDPF_BUMPLUMINANCE)) {
            P("    %s (bump)\n", text);
            continue;
        }
        HRESULT hr = 0;
        IDirectDrawSurface7* const t = NewTexture(s, hardware, f, 4, 4, 1, &hr);
        P("    %s: 0x%08lx\n", text, hr);
        if (!t) continue;
        s.dev->SetTexture(0, t);
        if (f.dwFlags & DDPF_FOURCC) {
            // Two colours each way round (four and three colours); alphas of a step for each texel.
            const bool dxt1 = f.dwFourCC == MAKEFOURCC('D', 'X', 'T', '1');
            for (int way = 0; way < 2; way++) {
                static const BYTE kColours[2][8] = {{0x1F, 0xF8, 0xE0, 0x07, 0x1B, 0xE4, 0x4E, 0xB1}, {0xE0, 0x07, 0x1F, 0xF8, 0x1B, 0xE4, 0x4E, 0xB1}};
                static const BYTE kExplicit[8] = {0x10, 0x32, 0x54, 0x76, 0x98, 0xBA, 0xDC, 0xFE};
                static const BYTE kSteps[2][8] = {{0xF0, 0x20, 0x88, 0xC6, 0xFA, 0x88, 0xC6, 0xFA}, {0x20, 0xF0, 0x88, 0xC6, 0xFA, 0x88, 0xC6, 0xFA}};
                DDSURFACEDESC2 d = {};
                d.dwSize = sizeof(d);
                hr = t->Lock(nullptr, &d, DDLOCK_WAIT, nullptr);
                if (FAILED(hr)) break;
                BYTE* p = static_cast<BYTE*>(d.lpSurface);
                if (!dxt1) {
                    memcpy(p, f.dwFourCC >= MAKEFOURCC('D', 'X', 'T', '4') ? kSteps[way] : kExplicit, 8);
                    p += 8;
                }
                memcpy(p, kColours[way], 8);
                t->Unlock(nullptr);
                DrawTexels(s, way ? "the smaller colour first" : "the larger colour first", true);
            }
        } else if (f.dwFlags & (DDPF_PALETTEINDEXED1 | DDPF_PALETTEINDEXED2 | DDPF_PALETTEINDEXED4 | DDPF_PALETTEINDEXED8)) {
            const DWORD bits = f.dwRGBBitCount;
            const DWORD size = bits == 8 ? DDPCAPS_8BIT | DDPCAPS_ALLOW256 : bits == 4 ? DDPCAPS_4BIT : bits == 2 ? DDPCAPS_2BIT : DDPCAPS_1BIT;
            Fill(t, [](int x, int y) { return DWORD(y * 4 + x); });
            DrawTexels(s, "no palette", false);
            PALETTEENTRY e[256];
            for (int c = 0; c < 256; c++) e[c] = {BYTE(c * 16 + 1), BYTE(255 - c * 8), BYTE(c + 2), BYTE(c * 17)};
            for (const DWORD alpha : {0ul, DWORD(DDPCAPS_ALPHA)}) {
                IDirectDrawPalette* pal = nullptr;
                hr = s.dd->CreatePalette(size | alpha, e, &pal, nullptr);
                P("      a palette%s: 0x%08lx", alpha ? " with DDPCAPS_ALPHA" : "", hr);
                if (!pal) {
                    P("\n");
                    continue;
                }
                P(", SetPalette 0x%08lx\n", t->SetPalette(pal));
                DrawTexels(s, "with it", true);
                PALETTEENTRY other = {0x12, 0x34, 0x56, 0x78};
                pal->SetEntries(0, 1, 1, &other);
                DrawTexels(s, "entry 1 changed to 123456, alpha 78", false);
                t->SetPalette(nullptr);
                pal->Release();
            }
        } else {
            // 0, all ones, alternate bits; each field alone: full, its lowest and its highest bit.
            DWORD v[16] = {0, 0xFFFFFFFF, 0x55555555, 0xAAAAAAAA};
            const DWORD masks[4] = {f.dwRBitMask, f.dwGBitMask, f.dwBBitMask, f.dwRGBAlphaBitMask};
            for (int m = 0; m < 4; m++) {
                const DWORD low = masks[m] & (0 - masks[m]);
                v[4 + m * 3] = masks[m], v[5 + m * 3] = low, v[6 + m * 3] = masks[m] & ~(masks[m] >> 1);
            }
            Fill(t, [&](int x, int y) { return v[y * 4 + x]; });
            DrawTexels(s, "0, ones, 5, a; each field full, lowest, highest bit", (f.dwFlags & (DDPF_ALPHAPIXELS | DDPF_ALPHA)) != 0);
        }
        s.dev->SetTexture(0, nullptr);
        t->Release();
    }
}

// ---------------------------------------------------------------- mipmaps

void Mipmaps(const Scene& s, bool hardware) {
    const Formats formats(s.dev);
    const DDPIXELFORMAT* const f = formats.Best();
    HRESULT hr = 0;
    IDirectDrawSurface7* const t = f ? NewTexture(s, hardware, *f, 32, 32, 6, &hr) : nullptr;
    if (!t) {
        P("    (no mipmapped texture: 0x%08lx)\n", hr);
        return;
    }
    int level = 0;
    for (IDirectDrawSurface7* l = t; l; level++) {
        const DWORD c = Pack(*f, 0xFF000000 | DWORD(level + 1) * 0x202020);
        Fill(l, [&](int, int) { return c; });
        IDirectDrawSurface7* const next = Below(l);
        if (next) next->Release();  // (the chain keeps it)
        l = next;
    }
    s.Plain();
    s.SetStage(0, kTexture);
    s.dev->SetTexture(0, t);
    static const float kRatios[] = {0.5f, 1, 1.2f, 1.4f, 1.5f, 2, 2.5f, 3, 4, 6, 8, 16, 32, 64};
    P("    32x32, %d levels of 20 (the largest), 40, 60... The blue drawn at texels a pixel of 0.5 1 1.2 1.4 1.5 2 2.5 3 4 6 8 16 32 64:\n", level);
    const auto line = [&](const char* name, float down = 0) {
        Sheet sheet(s);
        sheet.Begin();
        for (const float r : kRatios) sheet.Done(TexturedQuad(s, sheet, 0, 0, r / 2, (down != 0 ? down : r) / 2), " ");
        s.dev->EndScene();
        if (!s.Read()) return;
        P("      %-64s", name);
        for (int i = 0; i < sheet.n; i++) P(" %lx", g_picture.At(i % 8 * 16 + 8, i / 8 * 16 + 8) & (g_picture.bytes == 2 ? 0x1F : 0xFF));
        P("\n");
    };
    static const char* const kMip[] = {"", "NONE", "POINT", "LINEAR"};
    char name[80];
    for (int linear = 0; linear < 2; linear++)
        for (DWORD mip = D3DTFP_NONE; mip <= D3DTFP_LINEAR; mip++) {
            Filter(s, 0, linear);
            s.Ts(0, D3DTSS_MIPFILTER, mip);
            snprintf(name, sizeof(name), "%s, MIPFILTER %s", linear ? "linear" : "point", kMip[mip]);
            line(name);
        }
    Filter(s, 0, false);
    for (DWORD mip = D3DTFP_POINT; mip <= D3DTFP_LINEAR; mip++) {
        s.Ts(0, D3DTSS_MIPFILTER, mip);
        for (const float bias : {-1.0f, -0.5f, 0.25f, 0.5f, 1.0f, 3.0f}) {
            s.Ts(0, D3DTSS_MIPMAPLODBIAS, Bits(bias));
            snprintf(name, sizeof(name), "MIPFILTER %s, MIPMAPLODBIAS %g", kMip[mip], double(bias));
            line(name);
        }
        s.Ts(0, D3DTSS_MIPMAPLODBIAS, 0);
        for (const DWORD most : {1u, 3u, 9u}) {
            s.Ts(0, D3DTSS_MAXMIPLEVEL, most);
            snprintf(name, sizeof(name), "MIPFILTER %s, MAXMIPLEVEL %lu", kMip[mip], most);
            line(name);
        }
        s.Ts(0, D3DTSS_MAXMIPLEVEL, 0);
        snprintf(name, sizeof(name), "MIPFILTER %s, one texel a pixel down", kMip[mip]);
        line(name, 1);
        s.Ts(0, D3DTSS_MINFILTER, D3DTFN_ANISOTROPIC);
        s.Ts(0, D3DTSS_MAXANISOTROPY, 4);
        snprintf(name, sizeof(name), "the same, MINFILTER ANISOTROPIC of 4");
        line(name, 1);
        s.Ts(0, D3DTSS_MAXANISOTROPY, 1);
        s.Ts(0, D3DTSS_MINFILTER, D3DTFN_POINT);
        if (hardware)
            for (const DWORD lod : {1u, 2u}) {
                const HRESULT set = t->SetLOD(lod);
                snprintf(name, sizeof(name), "MIPFILTER %s, SetLOD %lu (0x%08lx)", kMip[mip], lod, set);
                line(name);
            }
        if (hardware) t->SetLOD(0);
    }
    s.Ts(0, D3DTSS_MIPFILTER, D3DTFP_NONE);
    s.dev->SetTexture(0, nullptr);
    t->Release();
    // Where minifying starts: linear one way and point the other, on a texture of black and white columns.
    IDirectDrawSurface7* const two = NewTexture(s, hardware, *f, 32, 32, 1, &hr);
    if (!two) return;
    Fill(two, [&](int x, int) { return Pack(*f, x & 1 ? 0xFFFFFFFF : 0xFF000000); });
    s.dev->SetTexture(0, two);
    P("    Black and white columns, u from 0.7 of a texel, at texels a pixel of 0.5 0.9 1 1.1 2:\n");
    for (int way = 0; way < 2; way++) {
        s.Ts(0, D3DTSS_MAGFILTER, way ? D3DTFG_POINT : D3DTFG_LINEAR);
        s.Ts(0, D3DTSS_MINFILTER, way ? D3DTFN_LINEAR : D3DTFN_POINT);
        Sheet sheet(s);
        sheet.Begin();
        for (const float r : {0.5f, 0.9f, 1.0f, 1.1f, 2.0f}) {
            const float u = 0.7f / 32;
            const HRESULT q = TexturedQuad(s, sheet, u, u, u + r / 2, u + r / 2);
            sheet.Done(q, "%s, %g", way ? "MAG point, MIN linear" : "MAG linear, MIN point", double(r));
        }
        sheet.EndRows(8);
    }
    Filter(s, 0, false);
    s.dev->SetTexture(0, nullptr);
    two->Release();
}

// ---------------------------------------------------------------- addresses and coordinates

// A square texture whose texel x,y is red (x + 1) * step, green (y + 1) * step.
IDirectDrawSurface7* Places(const Scene& s, bool hardware, const DDPIXELFORMAT& f, int size, HRESULT* hr) {
    IDirectDrawSurface7* const t = NewTexture(s, hardware, f, size, size, 1, hr);
    const DWORD step = 0x100 / DWORD(size);
    if (t)
        Fill(t, [&](int x, int y) {
            const DWORD r = DWORD(x + 1) * step - 1, g = DWORD(y + 1) * step - 1;
            return Pack(f, 0xFF000000 | r << 16 | g << 8);
        });
    return t;
}

void Addresses(const Scene& s, bool hardware) {
    const Formats formats(s.dev);
    const DDPIXELFORMAT* const f = formats.Best();
    HRESULT hr = 0;
    IDirectDrawSurface7* const t = f ? Places(s, hardware, *f, 4, &hr) : nullptr;
    if (!t) {
        P("    (no texture: 0x%08lx)\n", hr);
        return;
    }
    s.Plain();
    s.SetStage(0, kTexture);
    s.dev->SetTexture(0, t);
    P("    Four texels (red 3f 7f bf ff, the same green down), one a pixel, u from -1.5 to 2.5, v 0.125; then v so, u 0.125:\n");
    static const char* const kNames[] = {"", "WRAP", "MIRROR", "CLAMP", "BORDER"};
    s.Ts(0, D3DTSS_BORDERCOLOR, 0x80102030);
    for (int linear = 0; linear < 2; linear++) {
        Filter(s, 0, linear);
        Sheet sheet(s);
        sheet.Begin();
        for (DWORD u = D3DTADDRESS_WRAP; u <= D3DTADDRESS_BORDER; u++) {
            s.Ts(0, D3DTSS_ADDRESS, u);
            sheet.Done(TexturedQuad(s, sheet, -1.5f, 0.125f, 2.5f, 0.125f), "%s%s", kNames[u], linear ? ", linear" : "");
            s.Ts(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
            s.Ts(0, D3DTSS_ADDRESSV, u);
            Tl q[4];
            for (int i = 0; i < 4; i++)
                q[i] = {sheet.X() + float(i & 1) * 16, sheet.Y() + float(i >> 1) * 16, 0.5f, 1, 0xFFFFFFFF, 0, 0.125f, i & 1 ? 2.5f : -1.5f};
            sheet.Done(s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, kTlFvf, q, 4, 0), "ADDRESSU CLAMP, ADDRESSV %s%s", kNames[u], linear ? ", linear" : "");
        }
        s.Ts(0, D3DTSS_ADDRESS, D3DTADDRESS_WRAP);
        sheet.Done(TexturedQuad(s, sheet, 1000.0f, 0.125f, 1004.0f, 0.125f), "WRAP, u from 1000%s", linear ? ", linear" : "");
        sheet.Done(TexturedQuad(s, sheet, -3000.0f, 0.125f, -2996.0f, 0.125f), "WRAP, u from -3000%s", linear ? ", linear" : "");
        sheet.EndRows(8);
    }
    s.Ts(0, D3DTSS_ADDRESS, D3DTADDRESS_WRAP);
    P("    Other filters, four texels across 16 pixels:\n");
    {
        Sheet sheet(s);
        sheet.Begin();
        static const char* const kMag[] = {"", "POINT", "LINEAR", "FLATCUBIC", "GAUSSIANCUBIC", "ANISOTROPIC"};
        for (DWORD m = D3DTFG_POINT; m <= D3DTFG_ANISOTROPIC; m++) {
            s.Ts(0, D3DTSS_MAGFILTER, m);
            sheet.Done(TexturedQuad(s, sheet, 0, 0.125f, 1, 0.125f), "MAGFILTER %s", kMag[m]);
        }
        sheet.EndRows(8);
    }
    Filter(s, 0, false);
    s.dev->SetTexture(0, nullptr);
    t->Release();

    // WRAP0 and the rest, on 16 texels.
    IDirectDrawSurface7* const w = Places(s, hardware, *f, 16, &hr);
    if (!w) return;
    s.dev->SetTexture(0, w);
    P("    WRAP0 on 16 texels (0f, 1f... ff): red across for U, green down for V, u or v between the edges:\n");
    static const float kEnds[][2] = {{0.1f, 0.9f}, {0.9f, 0.1f}, {0.25f, 0.75f}, {0.4f, 0.6f}, {0.9f, 1.1f}};
    Sheet sheet(s);
    sheet.Begin();
    for (const DWORD wrap : {0ul, DWORD(D3DWRAP_U), DWORD(D3DWRAP_V)}) {
        s.Rs(D3DRENDERSTATE_WRAP0, wrap);
        for (const auto& e : kEnds) {
            Tl q[4];
            for (int i = 0; i < 4; i++) {
                const float at = e[i & 1];
                q[i] = {sheet.X() + float(i & 1) * 16, sheet.Y() + float(i >> 1) * 16, 0.5f, 1, 0xFFFFFFFF, 0, wrap == D3DWRAP_V ? 0 : at,
                        wrap == D3DWRAP_V ? at : 0};
            }
            sheet.Done(s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, kTlFvf, q, 4, 0), "WRAP0 %lu, %g to %g", wrap, double(e[0]), double(e[1]));
        }
    }
    s.Rs(D3DRENDERSTATE_WRAP0, 0);
    sheet.EndRows(8);

    // Coordinate sets, sizes and transforms: which texel (red across, green down) is at three points.
    P("    Which texel, at 2,2  8,8  14,14 (red its column, green its row, f, 1f... ff); a quad of 0..1 both ways:\n");
    D3DMATRIX id = Identity();
    s.dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &id);
    s.dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &id);
    s.dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &id);
    sheet.Begin();
    struct Corner {
        float u, v;
    };
    static const Corner kCorners[4] = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};
    // A vertex: position (4 floats transformed, else 3 and a normal), then `sets` sets of `count` coordinates.
    const auto shape = [&](bool transformed, int count, int sets, const char* name, bool normal = true) {
        float v[4 * 32];
        const int floats = (transformed ? 4 : normal ? 6 : 3) + count * sets;
        for (int i = 0; i < 4; i++) {
            float* p = v + i * floats;
            if (transformed) {
                *p++ = sheet.X() + kCorners[i].u * 16, *p++ = sheet.Y() + kCorners[i].v * 16, *p++ = 0.5f, *p++ = i & 1 ? 0.5f : 1.0f;
            } else {
                *p++ = kCorners[i].u * 2 - 1, *p++ = 1 - kCorners[i].v * 2, *p++ = 0.5f;
                if (normal) *p++ = kCorners[i].u * 0.6f, *p++ = kCorners[i].v * 0.6f, *p++ = -0.5f;
            }
            for (int c = 0; c < sets; c++) {
                // (The second set turned: u and v changed over.)
                const float u = c ? kCorners[i].v : kCorners[i].u, w2 = c ? kCorners[i].u : kCorners[i].v;
                const float all[4] = {u, w2, 0.5f + 0.5f * u, 2.0f};
                for (int k = 0; k < count; k++) *p++ = all[k];
            }
        }
        DWORD fvf = (transformed ? D3DFVF_XYZRHW : DWORD(D3DFVF_XYZ) | (normal ? D3DFVF_NORMAL : 0)) | DWORD(sets) << D3DFVF_TEXCOUNT_SHIFT;
        for (int c = 0; c < sets; c++)
            fvf |= count == 1 ? D3DFVF_TEXCOORDSIZE1(c) : count == 3 ? D3DFVF_TEXCOORDSIZE3(c) : count == 4 ? D3DFVF_TEXCOORDSIZE4(c) : 0;
        if (!transformed) sheet.CellViewport();
        const HRESULT drawn = s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, fvf, v, 4, 0);
        s.Viewport(0, 0, s.size);
        sheet.Done(drawn, "%s%s", transformed ? "transformed (rhw 1 to 0.5): " : "", name);
    };
    for (const bool transformed : {false, true}) {
        shape(transformed, 2, 2, "TEXCOORDINDEX 0 of 2");
        s.Ts(0, D3DTSS_TEXCOORDINDEX, 1);
        shape(transformed, 2, 2, "TEXCOORDINDEX 1 of 2");
        shape(transformed, 2, 1, "TEXCOORDINDEX 1 of 1");
        s.Ts(0, D3DTSS_TEXCOORDINDEX, 0);
        shape(transformed, 1, 1, "one coordinate");
        shape(transformed, 3, 1, "three coordinates");
        shape(transformed, 4, 1, "four coordinates");
        D3DMATRIX m = id;
        m._11 = 0.5f, m._22 = 0.25f, m._31 = 0.25f, m._32 = 0.5f, m._41 = 0.125f, m._42 = 0.0625f;
        s.dev->SetTransform(D3DTRANSFORMSTATE_TEXTURE0, &m);
        static const struct {
            const char* name;
            DWORD flags;
        } kFlags[] = {{"DISABLE", D3DTTFF_DISABLE},
                      {"COUNT1", D3DTTFF_COUNT1},
                      {"COUNT2", D3DTTFF_COUNT2},
                      {"COUNT3", D3DTTFF_COUNT3},
                      {"COUNT3 PROJECTED", D3DTTFF_COUNT3 | DWORD(D3DTTFF_PROJECTED)},
                      {"COUNT4 PROJECTED", D3DTTFF_COUNT4 | DWORD(D3DTTFF_PROJECTED)}};
        for (const auto& k : kFlags) {
            s.Ts(0, D3DTSS_TEXTURETRANSFORMFLAGS, k.flags);
            char name[64];
            for (int count = 2; count <= 4; count++) {
                snprintf(name, sizeof(name), "a matrix, %s, %d coordinates", k.name, count);
                shape(transformed, count, 1, name);
            }
        }
        s.Ts(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    }
    sheet.End({{2, 2}, {8, 8}, {14, 14}});
    sheet.Begin();
    static const struct {
        const char* name;
        DWORD index;
    } kGenerated[] = {{"CAMERASPACENORMAL", D3DTSS_TCI_CAMERASPACENORMAL},
                      {"CAMERASPACEPOSITION", D3DTSS_TCI_CAMERASPACEPOSITION},
                      {"CAMERASPACEREFLECTIONVECTOR", D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR}};
    D3DMATRIX half = id;
    half._11 = half._22 = 0.5f, half._41 = half._42 = 0.5f;
    D3DMATRIX view = id;
    view._43 = 1.0f;
    s.dev->SetTransform(D3DTRANSFORMSTATE_TEXTURE0, &half);
    for (const bool moved : {false, true}) {
        s.dev->SetTransform(D3DTRANSFORMSTATE_VIEW, moved ? &view : &id);
        D3DMATRIX back = id;
        back._43 = -1.0f;
        s.dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, moved ? &back : &id);
        for (const bool normalize : {false, true}) {
            s.Rs(D3DRENDERSTATE_NORMALIZENORMALS, normalize);
            for (const bool local : {true, false}) {
                s.Rs(D3DRENDERSTATE_LOCALVIEWER, local);
                for (const auto& g : kGenerated) {
                    s.Ts(0, D3DTSS_TEXCOORDINDEX, g.index);
                    s.Ts(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
                    char name[72];
                    snprintf(name, sizeof(name), "%s%s%s%s", g.name, moved ? ", view z + 1" : "", normalize ? ", NORMALIZE" : "",
                             local ? "" : ", LOCALVIEWER off");
                    shape(false, 2, 1, name);
                }
            }
        }
    }
    s.Ts(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    s.dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &id);
    s.dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &id);
    s.Rs(D3DRENDERSTATE_NORMALIZENORMALS, FALSE);
    s.Rs(D3DRENDERSTATE_LOCALVIEWER, TRUE);
    for (const auto& g : kGenerated) {
        s.Ts(0, D3DTSS_TEXCOORDINDEX, g.index);
        char name[72];
        snprintf(name, sizeof(name), "%s, no matrix", g.name);
        shape(false, 2, 1, name);
        snprintf(name, sizeof(name), "%s, no normals", g.name);
        s.Ts(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
        shape(false, 2, 1, name, false);
        s.Ts(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    }
    s.Ts(0, D3DTSS_TEXCOORDINDEX, 0);
    s.dev->SetTransform(D3DTRANSFORMSTATE_TEXTURE0, &id);
    sheet.End({{2, 2}, {8, 8}, {14, 14}});
    s.dev->SetTexture(0, nullptr);
    w->Release();
}

// ---------------------------------------------------------------- bump maps and cube maps

void Bumps(const Scene& s, bool hardware) {
    const Formats formats(s.dev);
    const DDPIXELFORMAT* const f = formats.Best();
    HRESULT hr = 0;
    IDirectDrawSurface7* const map = f ? Places(s, hardware, *f, 16, &hr) : nullptr;
    if (!map) {
        P("    (no texture: 0x%08lx)\n", hr);
        return;
    }
    bool any = false;
    for (int i = 0; i < formats.n; i++) {
        const DDPIXELFORMAT& b = formats.f[i];
        if (!(b.dwFlags & DDPF_BUMPDUDV)) continue;
        any = true;
        char text[96];
        FormatText(b, text, sizeof(text));
        IDirectDrawSurface7* const t = NewTexture(s, hardware, b, 4, 4, 1, &hr);
        P("    %s: 0x%08lx\n", text, hr);
        if (!t) continue;
        // du: -1, -1/2, 0, 1/2 by columns; dv the same by rows; the luminance 0, 1/3, 2/3, 1 by columns.
        const auto lowest = [](DWORD mask) { return mask & (0 - mask); };
        const DWORD du = b.dwBumpDuBitMask, dv = b.dwBumpDvBitMask, lum = (b.dwFlags & DDPF_BUMPLUMINANCE) ? b.dwBumpLuminanceBitMask : 0;
        const auto part = [&](DWORD mask, int at) {
            const DWORD full = mask / lowest(mask) + 1;
            return (DWORD(at + 2) * full / 4 & (full - 1)) * lowest(mask);
        };
        Fill(t, [&](int x, int y) {
            return part(du, x) | part(dv, y) | (lum ? DWORD(x) * (lum / lowest(lum)) / 3 * lowest(lum) : 0);
        });
        s.Plain();
        s.dev->SetTexture(0, t);
        s.dev->SetTexture(1, map);
        s.Ts(1, D3DTSS_TEXCOORDINDEX, 0);
        s.SetStage(1, {D3DTOP_SELECTARG1, T, C, D3DTOP_SELECTARG1, T, C, 1});
        for (const DWORD op : {DWORD(D3DTOP_BUMPENVMAP), DWORD(D3DTOP_BUMPENVMAPLUMINANCE)}) {
            s.SetStage(0, {op, T, D, D3DTOP_SELECTARG2, T, D, 0});
            static const float kMatrices[][4] = {{0, 0, 0, 0}, {0.25f, 0, 0, 0.25f}, {0, 0.25f, 0.125f, 0}, {1, 0, 0, 1}};
            for (const auto& m : kMatrices) {
                s.Ts(0, D3DTSS_BUMPENVMAT00, Bits(m[0]));
                s.Ts(0, D3DTSS_BUMPENVMAT01, Bits(m[1]));
                s.Ts(0, D3DTSS_BUMPENVMAT10, Bits(m[2]));
                s.Ts(0, D3DTSS_BUMPENVMAT11, Bits(m[3]));
                s.Ts(0, D3DTSS_BUMPENVLSCALE, Bits(0.5f));
                s.Ts(0, D3DTSS_BUMPENVLOFFSET, Bits(0.25f));
                DWORD passes = 0;
                const HRESULT valid = s.dev->ValidateDevice(&passes);
                Sheet sheet(s);
                sheet.Begin();
                TexturedQuad(s, sheet, 0, 0, 1, 1);
                s.dev->EndScene();
                if (!s.Read()) break;
                char name[128];
                snprintf(name, sizeof(name), "%s, matrix %g %g %g %g (ValidateDevice 0x%08lx)", op == D3DTOP_BUMPENVMAP ? "BUMPENVMAP" : "with luminance",
                         double(m[0]), double(m[1]), double(m[2]), double(m[3]), valid);
                PrintTexels(name);
            }
        }
        s.dev->SetTexture(0, nullptr);
        s.dev->SetTexture(1, nullptr);
        t->Release();
    }
    if (!any) P("    no bump map formats\n");
    map->Release();
    s.Plain();
}

HRESULT CALLBACK FaceCb(IDirectDrawSurface7* s, DDSURFACEDESC2* d, void*) {
    P(" %lx", d->ddsCaps.dwCaps2);
    s->Release();
    return DDENUMRET_OK;
}

void Cubes(const Scene& s, bool hardware) {
    const Formats formats(s.dev);
    const DDPIXELFORMAT* const f = formats.Best();
    D3DDEVICEDESC7 caps = {};
    s.dev->GetCaps(&caps);
    P("    D3DPTEXTURECAPS_CUBEMAP: %s\n", caps.dpcTriCaps.dwTextureCaps & D3DPTEXTURECAPS_CUBEMAP ? "yes" : "no");
    static const DWORD kFaces[6] = {DDSCAPS2_CUBEMAP_POSITIVEX, DDSCAPS2_CUBEMAP_NEGATIVEX, DDSCAPS2_CUBEMAP_POSITIVEY,
                                    DDSCAPS2_CUBEMAP_NEGATIVEY, DDSCAPS2_CUBEMAP_POSITIVEZ, DDSCAPS2_CUBEMAP_NEGATIVEZ};
    HRESULT hr = 0;
    IDirectDrawSurface7* const t = f ? NewTexture(s, hardware, *f, 4, 4, 1, &hr, DDSCAPS2_CUBEMAP | DDSCAPS2_CUBEMAP_ALLFACES, 0) : nullptr;
    P("    a cube map of 4x4: 0x%08lx", hr);
    if (!t) {
        // (A complex surface, the documentation says.)
        P("\n");
    }
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_COMPLEX | (hardware ? 0 : DDSCAPS_SYSTEMMEMORY);
    d.ddsCaps.dwCaps2 = DDSCAPS2_CUBEMAP | DDSCAPS2_CUBEMAP_ALLFACES | (hardware ? DDSCAPS2_TEXTUREMANAGE : 0);
    d.dwWidth = d.dwHeight = 4;
    if (f) d.ddpfPixelFormat = *f;
    IDirectDrawSurface7* cube = nullptr;
    hr = s.dd->CreateSurface(&d, &cube, nullptr);
    P("%s with DDSCAPS_COMPLEX 0x%08lx; attached:", t ? ";" : "   ", hr);
    if (t) t->Release();
    if (!cube) {
        P(" -\n");
        return;
    }
    cube->EnumAttachedSurfaces(nullptr, FaceCb);
    P("\n");
    // Each face's texels: red its number (1f, 3f... bf), green the column, blue the row (3f, 7f, bf, ff).
    for (int i = 0; i < 6; i++) {
        IDirectDrawSurface7* face = nullptr;
        DDSCAPS2 c = {};
        c.dwCaps = DDSCAPS_TEXTURE;
        c.dwCaps2 = DDSCAPS2_CUBEMAP | kFaces[i];
        if (i) hr = cube->GetAttachedSurface(&c, &face);
        else face = cube, face->AddRef();
        if (!face) {
            P("    face %d: 0x%08lx\n", i, hr);
            continue;
        }
        Fill(face, [&](int x, int y) { return Pack(*f, 0xFF000000 | DWORD(i * 32 + 31) << 16 | DWORD(x * 64 + 63) << 8 | DWORD(y * 64 + 63)); });
        face->Release();
    }
    s.Plain();
    s.SetStage(0, kTexture);
    P("    SetTexture 0x%08lx; by the direction of the coordinates (red the face, green the column, blue the row):\n", s.dev->SetTexture(0, cube));
    static const float kWays[][3] = {{1, 0.4f, 0.6f}, {-1, 0.4f, 0.6f}, {0.4f, 1, 0.6f}, {0.4f, -1, 0.6f}, {0.4f, 0.6f, 1}, {0.4f, 0.6f, -1},
                                     {1, -0.4f, -0.6f}, {0.4f, -1, -0.6f}, {-0.4f, -0.6f, 1}, {3, 0.4f, 0.6f}, {1, 1, 0.5f}, {1, 0.5f, 1}};
    Sheet sheet(s);
    sheet.Begin();
    for (const auto& w : kWays) {
        struct {
            float x, y, z, rhw, u, v, w;
        } q[4];
        for (int i = 0; i < 4; i++)
            q[i] = {sheet.X() + float(i & 1) * 16, sheet.Y() + float(i >> 1) * 16, 0.5f, 1, w[0], w[1], w[2]};
        sheet.Done(s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_TEX1 | D3DFVF_TEXCOORDSIZE3(0), q, 4, 0), "%g %g %g",
                   double(w[0]), double(w[1]), double(w[2]));
    }
    sheet.End();
    s.dev->SetTexture(0, nullptr);
    cube->Release();
}

// ---------------------------------------------------------------- textures changed

void Changes(const Scene& s, bool hardware) {
    const Formats formats(s.dev);
    const DDPIXELFORMAT* const f = formats.Best();
    HRESULT hr = 0;
    if (!f) return;
    IDirectDrawSurface7* const a = Places(s, hardware, *f, 4, &hr);
    IDirectDrawSurface7* const b = NewTexture(s, hardware, *f, 4, 4, 1, &hr);
    if (!a || !b) {
        P("    (no textures: 0x%08lx)\n", hr);
        return;
    }
    s.Plain();
    s.dev->SetTexture(0, b);
    const auto show = [&](const char* name, HRESULT result) {
        char text[96];
        snprintf(text, sizeof(text), "%s 0x%08lx;", name, result);
        DrawTexels(s, text, false);
    };
    const auto fill = [&](IDirectDrawSurface7* t, DWORD v) { Fill(t, [&](int, int) { return v; }); };
    fill(b, 0);
    show("a new texture, zeroes", 0);
    show("Load of all of another", s.dev->Load(b, nullptr, a, nullptr, 0));
    fill(b, 0);
    RECT part = {1, 1, 3, 4};
    show("Load of 1,1-3,4", s.dev->Load(b, nullptr, a, &part, 0));
    fill(b, 0);
    POINT to = {0, 0};
    show("Load of 1,1-3,4 to 0,0", s.dev->Load(b, &to, a, &part, 0));
    fill(b, 0);
    to = {2, 2};
    show("Load of 1,1-3,4 to 2,2 (past the edge)", s.dev->Load(b, &to, a, &part, 0));
    fill(b, 0);
    show("Blt of 1,1-3,4 to the same place", b->Blt(&part, a, &part, DDBLT_WAIT, nullptr));
    fill(b, 0);
    show("BltFast of 1,1-3,4 to 0,1", b->BltFast(0, 1, a, &part, DDBLTFAST_WAIT));
    DDBLTFX fx = {};
    fx.dwSize = sizeof(fx);
    fx.dwFillColor = Pack(*f, 0xFF204060);
    show("a colour fill of 1,1-3,4", b->Blt(&part, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx));
    P("      PreLoad: 0x%08lx\n", s.dev->PreLoad(b));
    HDC dc = nullptr;
    hr = b->GetDC(&dc);
    if (dc) {
        SetPixel(dc, 0, 0, RGB(0xFF, 0x80, 0x40));
        b->ReleaseDC(dc);
    }
    show("a pixel set through GetDC", hr);
    // Another size and format: refused, or converted?
    const DDPIXELFORMAT* const other = formats.Rgb(16, 0xF800, 0);
    if (IDirectDrawSurface7* const c = other ? NewTexture(s, hardware, *other, 4, 4, 1, &hr) : nullptr) {
        Fill(c, [](int x, int y) { return DWORD(0xF800 | (y * 4 + x)); });
        fill(b, 0);
        show("Load of a 5-6-5 texture", s.dev->Load(b, nullptr, c, nullptr, 0));
        c->Release();
    }
    if (IDirectDrawSurface7* const c = Places(s, hardware, *f, 8, &hr)) {
        fill(b, 0);
        show("Load of an 8x8 texture", s.dev->Load(b, nullptr, c, nullptr, 0));
        RECT corner = {4, 4, 8, 8};
        to = {0, 0};
        show("Load of its 4,4-8,8 to 0,0", s.dev->Load(b, &to, c, &corner, 0));
        c->Release();
    }
    // Levels of one going to a texture of fewer, and of more.
    IDirectDrawSurface7* const three = NewTexture(s, hardware, *f, 8, 8, 4, &hr);
    IDirectDrawSurface7* const less = NewTexture(s, hardware, *f, 4, 4, 3, &hr);
    if (three && less) {
        const auto levels = [&](IDirectDrawSurface7* t, DWORD first) {
            for (IDirectDrawSurface7* l = t; l;) {
                fill(l, Pack(*f, 0xFF000000 | first));
                first += first ? 0x202020 : 0;
                IDirectDrawSurface7* const next = Below(l);
                if (next) next->Release();
                l = next;
            }
        };
        levels(three, 0x202020);
        levels(less, 0);
        P("      Load of 8x8 with 4 levels (20, 40...) into 4x4 with 3: 0x%08lx, its levels then:", s.dev->Load(less, nullptr, three, nullptr, 0));
        for (IDirectDrawSurface7* l = less; l;) {
            DDSURFACEDESC2 d = {};
            d.dwSize = sizeof(d);
            if (SUCCEEDED(l->Lock(nullptr, &d, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                P(" %lx", *static_cast<const DWORD*>(d.lpSurface));
                l->Unlock(nullptr);
            }
            IDirectDrawSurface7* const next = Below(l);
            if (next) next->Release();
            l = next;
        }
        levels(three, 0x202020);
        P("\n      and of the 4x4 (40, 60, 80) into the 8x8: ");
        levels(less, 0x404040);
        P("0x%08lx\n", s.dev->Load(three, nullptr, less, nullptr, 0));
    }
    if (three) three->Release();
    if (less) less->Release();
    // A surface that is no texture, and a texture drawn into.
    IDirectDrawSurface7* const plain =
        Make(s.dd, DDSCAPS_OFFSCREENPLAIN | (hardware ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY), 4, 4, nullptr, &hr);
    if (plain) {
        Fill(plain, [](int, int) { return 0xFF8040C0; });
        show("SetTexture with a plain surface", s.dev->SetTexture(0, plain));
        IDirectDrawSurface7* got = nullptr;
        hr = s.dev->GetTexture(0, &got);
        P("      GetTexture then: 0x%08lx, %s\n", hr, got == plain ? "the plain surface" : got == b ? "the texture before" : got ? "another" : "none");
        if (got) got->Release();
        s.dev->SetTexture(0, nullptr);
        plain->Release();
    }
    DDSURFACEDESC2 rt = {};
    rt.dwSize = sizeof(rt);
    s.rt->GetSurfaceDesc(&rt);
    IDirectDrawSurface7* const both = NewTexture(s, hardware, rt.ddpfPixelFormat, 16, 16, 1, &hr, 0,
                                                 DDSCAPS_3DDEVICE | (hardware ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY));
    P("      a texture with DDSCAPS_3DDEVICE in the target's format: 0x%08lx", hr);
    if (both) {
        hr = s.dev->SetRenderTarget(both, 0);
        P(", SetRenderTarget 0x%08lx", hr);
        if (SUCCEEDED(hr)) {
            s.Viewport(0, 0, 16);
            s.Plain();
            s.Clear(0x405060);
            s.dev->BeginScene();
            for (int i = 0; i < 4; i++) s.Quad(float(i) * 4, float(i) * 4, 4, 4, 0xFF000000 | DWORD(i + 1) * 0x304010, 0);
            s.dev->EndScene();
            hr = s.dev->SetRenderTarget(s.rt, 0);
            P(", back 0x%08lx\n", hr);
            s.Viewport(0, 0, s.size);
            s.dev->SetTexture(0, both);
            show("what was drawn into it", 0);
            s.dev->SetTexture(0, nullptr);
        }
        both->Release();
    } else {
        P("\n");
    }
    a->Release();
    b->Release();
}

// ---------------------------------------------------------------- stages past the first

void Stages(const Scene& s, bool hardware) {
    const Formats formats(s.dev);
    const DDPIXELFORMAT* const f = formats.Best();
    D3DDEVICEDESC7 caps = {};
    s.dev->GetCaps(&caps);
    P("    wMaxTextureBlendStages %u, wMaxSimultaneousTextures %u\n", caps.wMaxTextureBlendStages, caps.wMaxSimultaneousTextures);
    if (!f) return;
    static const DWORD kColours[4] = {0x80402010, 0xC0104020, 0x40201040, 0xFF080808};
    IDirectDrawSurface7* t[4] = {};
    HRESULT hr = 0;
    for (int i = 0; i < 4; i++) {
        t[i] = NewTexture(s, hardware, *f, 4, 4, 1, &hr);
        if (t[i]) Fill(t[i], [&](int, int) { return Pack(*f, kColours[i]); });
    }
    if (!t[0] || !t[1] || !t[2] || !t[3]) {
        P("    (no textures: 0x%08lx)\n", hr);
    } else {
        s.Plain();
        Sheet sheet(s);
        sheet.Begin();
        const auto draw = [&](const char* name) {
            DWORD passes = 0;
            const HRESULT valid = s.dev->ValidateDevice(&passes);
            TexturedQuad(s, sheet, 0, 0, 1, 1, 0xFF101010);
            sheet.Done(valid, "%s", name);
        };
        const auto stop = [&](DWORD from) {
            for (DWORD i = from; i < 8; i++) s.SetStage(i, kOff), s.dev->SetTexture(i, nullptr);
        };
        for (int count = 1; count <= 4; count++) {
            for (int i = 0; i < count; i++) {
                s.dev->SetTexture(DWORD(i), t[i]);
                s.Ts(DWORD(i), D3DTSS_TEXCOORDINDEX, 0);
                s.SetStage(DWORD(i), {D3DTOP_ADD, T, C, D3DTOP_SELECTARG1, T, C, i});
            }
            stop(DWORD(count));
            char name[64];
            snprintf(name, sizeof(name), "%d textures added to the diffuse", count);
            draw(name);
        }
        for (DWORD i = 0; i < 8; i++) {
            s.dev->SetTexture(i, nullptr);
            s.SetStage(i, {D3DTOP_ADD, D3DTA_DIFFUSE, C, D3DTOP_SELECTARG1, T, C, -1});
        }
        draw("eight stages of the diffuse added");
        stop(1);
        // A stage between that has no texture set but reads one; one DISABLEd before others.
        s.dev->SetTexture(0, t[0]);
        s.SetStage(0, kTexture);
        s.SetStage(1, {D3DTOP_ADD, T, C, D3DTOP_ADD, T, C, -1});
        draw("stage 1 ADDs a texture that isn't set");
        s.SetStage(1, kOff);
        s.dev->SetTexture(2, t[2]);
        s.SetStage(2, {D3DTOP_ADD, T, C, D3DTOP_ADD, T, C, 2});
        draw("stage 1 disabled, stage 2 on");
        stop(1);
        s.dev->SetTexture(1, t[1]);
        s.SetStage(0, {D3DTOP_PREMODULATE, T, D, D3DTOP_SELECTARG1, T, D, 0});
        s.SetStage(1, {D3DTOP_SELECTARG1, C, T, D3DTOP_SELECTARG1, C, T, 1});
        draw("PREMODULATE, then stage 1 CURRENT alone");
        s.SetStage(1, {D3DTOP_ADD, C, T, D3DTOP_SELECTARG1, C, T, 1});
        draw("PREMODULATE, then stage 1 ADD");
        s.SetStage(0, {D3DTOP_SELECTARG1, T, D, D3DTOP_DISABLE, T, D, 0});
        s.SetStage(1, {D3DTOP_MODULATE, T, C, D3DTOP_SELECTARG1, T, C, 1});
        draw("stage 0's alpha disabled, stage 1's on");
        s.SetStage(0, kTexture);
        s.SetStage(1, {D3DTOP_SELECTARG1, C, T, D3DTOP_SELECTARG1, C | D3DTA_COMPLEMENT, T, 1});
        s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
        s.Rs(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
        s.Rs(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ZERO);
        draw("stage 1 the alpha's complement, times the source's alpha");
        s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
        stop(1);
        sheet.End();
        // The second stage's own coordinates, transform and addresses.
        IDirectDrawSurface7* const map = Places(s, hardware, *f, 16, &hr);
        if (map) {
            s.dev->SetTexture(0, t[3]);
            s.dev->SetTexture(1, map);
            s.SetStage(0, kTexture);
            s.SetStage(1, {D3DTOP_SELECTARG1, T, C, D3DTOP_SELECTARG1, T, C, 1});
            D3DMATRIX m = Identity();
            s.dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &m);
            s.dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &m);
            s.dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &m);
            m._11 = 0.5f, m._22 = 0.25f;
            s.dev->SetTransform(D3DTRANSFORMSTATE_TEXTURE1, &m);
            sheet.Begin();
            for (DWORD index = 0; index < 2; index++)
                for (const DWORD flags : {DWORD(D3DTTFF_DISABLE), DWORD(D3DTTFF_COUNT2)}) {
                    s.Ts(1, D3DTSS_TEXCOORDINDEX, index);
                    s.Ts(1, D3DTSS_TEXTURETRANSFORMFLAGS, flags);
                    struct {
                        float x, y, z, u0, v0, u1, v1;
                    } v[4];
                    for (int i = 0; i < 4; i++) {
                        const float x = float(i & 1), y = float(i >> 1);
                        v[i] = {x * 2 - 1, 1 - y * 2, 0.5f, x, y, y, x};
                    }
                    sheet.CellViewport();
                    hr = s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_TEX2, v, 4, 0);
                    s.Viewport(0, 0, s.size);
                    sheet.Done(hr, "stage 1 on set %lu%s", index, flags ? ", its transform 0.5 0.25" : "");
                }
            sheet.End({{2, 2}, {8, 8}, {14, 4}});
            s.Ts(1, D3DTSS_TEXCOORDINDEX, 1);
            s.Ts(1, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
            map->Release();
        }
        for (DWORD i = 0; i < 8; i++) s.dev->SetTexture(i, nullptr);
    }
    for (auto* one : t)
        if (one) one->Release();
}

}  // namespace

void DrawnKeys(IDirectDraw7* dd) { EachDevice7(dd, "Colour-keyed textures (Direct3D 7)", 128, false, Keys); }
void DrawnFormats(IDirectDraw7* dd) { EachDevice7(dd, "Texture formats (Direct3D 7)", 128, true, TextureFormats); }
void DrawnMipmaps(IDirectDraw7* dd) { EachDevice7(dd, "Mipmaps (Direct3D 7)", 128, false, Mipmaps); }
void DrawnAddresses(IDirectDraw7* dd) { EachDevice7(dd, "Texture addresses and coordinates (Direct3D 7)", 128, false, Addresses); }
void DrawnBumps(IDirectDraw7* dd) {
    EachDevice7(dd, "Bump maps (Direct3D 7)", 128, false, Bumps);
    EachDevice7(dd, "Cube maps (Direct3D 7)", 128, false, Cubes);
}
void DrawnChanges(IDirectDraw7* dd) {
    EachDevice7(dd, "Textures changed (Direct3D 7)", 128, false, Changes);
    EachDevice7(dd, "Texture stages (Direct3D 7; ValidateDevice's answer where it isn't 0)", 128, true, Stages);
}
