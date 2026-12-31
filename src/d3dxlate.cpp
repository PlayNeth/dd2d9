// Direct3D 3-7 state as Direct3D 9 gets it (see d3dxlate.h).
#include "d3dxlate.h"

#include "gpures.h"
#include "objects.h"

namespace dd2d9 {

bool TssToSampler(DWORD type, DWORD v, DWORD* sampler, DWORD* value9) {
    switch (type) {
    case D3DTSS_BORDERCOLOR: *sampler = 4, *value9 = v; return true;
    case D3DTSS_MAGFILTER: {
        static const DWORD kMap[] = {0, 1, 2, 2, 2, 3};  // FLAT/GAUSSIANCUBIC: linear; ANISOTROPIC 5 -> 3
        *sampler = 5, *value9 = v < 6 ? kMap[v] : 2;
        return true;
    }
    case D3DTSS_MINFILTER: *sampler = 6, *value9 = v <= 3 ? v : 2; return true;
    case D3DTSS_MIPFILTER: *sampler = 7, *value9 = v >= 2 && v <= 3 ? v - 1 : 0; return true;
    case D3DTSS_MIPMAPLODBIAS: *sampler = 8, *value9 = v; return true;
    case D3DTSS_MAXMIPLEVEL: *sampler = 9, *value9 = v; return true;
    case D3DTSS_MAXANISOTROPY: *sampler = 10, *value9 = v; return true;
    default: return false;
    }
}

void AddBumpFormats(std::vector<DDPIXELFORMAT>* list) {
    const GpuCaps c = GpuGetCaps();
    auto bump = [&](bool have, DWORD bits, DWORD du, DWORD dv, DWORD lum) {
        if (!have) return;
        DDPIXELFORMAT f = {};
        f.dwSize = sizeof(f);
        f.dwFlags = DDPF_BUMPDUDV | (lum ? DDPF_BUMPLUMINANCE : 0);
        f.dwBumpBitCount = bits;
        f.dwBumpDuBitMask = du;
        f.dwBumpDvBitMask = dv;
        f.dwBumpLuminanceBitMask = lum;
        list->push_back(f);
    };
    bump(c.bumpV8U8, 16, 0xFF, 0xFF00, 0);
    bump(c.bumpL6V5U5, 16, 0x1F, 0x3E0, 0xFC00);
    bump(c.bumpX8L8V8U8, 24, 0xFF, 0xFF00, 0xFF0000);
}

void AddLuminanceFormats(std::vector<DDPIXELFORMAT>* list, bool dx6) {
    const GpuCaps c = GpuGetCaps();
    auto add = [&](bool have, DWORD flags, DWORD bits, DWORD lum, DWORD alpha) {
        if (!have) return;
        DDPIXELFORMAT f = {};
        f.dwSize = sizeof(f);
        f.dwFlags = flags;
        f.dwLuminanceBitCount = bits;  // (the alpha depth of an alpha-only format, in the same place)
        f.dwLuminanceBitMask = lum;
        f.dwLuminanceAlphaBitMask = alpha;
        list->push_back(f);
    };
    add(c.lumL8, DDPF_LUMINANCE, 8, 0xFF, 0);
    add(c.alphaA8 && !dx6, DDPF_ALPHA, 8, 0, 0xFF);
    // (A4L4: Direct3D 9's own format where the GPU has it, converted where not.)
    add(c.lumA8L8 && !dx6, DDPF_LUMINANCE | DDPF_ALPHAPIXELS, 8, 0x0F, 0xF0);
    add(c.lumA8L8, DDPF_LUMINANCE | DDPF_ALPHAPIXELS, 16, 0xFF, 0xFF00);
}

void AddSoftwareFormats(std::vector<DDPIXELFORMAT>* list, SoftList which, bool palettized) {
    auto add = [&](DWORD flags, DWORD bits, DWORD m0, DWORD m1, DWORD m2, DWORD alpha) {
        DDPIXELFORMAT f = {};
        f.dwSize = sizeof(f);
        f.dwFlags = flags;
        f.dwRGBBitCount = bits;  // (dwLuminanceBitCount, in the same place)
        f.dwRBitMask = m0;       // (dwLuminanceBitMask)
        f.dwGBitMask = m1;
        f.dwBBitMask = m2;
        f.dwRGBAlphaBitMask = alpha;
        list->push_back(f);
    };
    const DWORD rgb = DDPF_RGB, rgba = DDPF_RGB | DDPF_ALPHAPIXELS;
    if (which == kSoftPal8) {
        add(DDPF_RGB | DDPF_PALETTEINDEXED8, 8, 0, 0, 0, 0);
        return;
    }
    add(rgb, 32, 0xFF0000, 0xFF00, 0xFF, 0);
    add(rgba, 32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000);
    add(rgb, 16, 0xF800, 0x07E0, 0x001F, 0);
    add(rgb, 16, 0x7C00, 0x03E0, 0x001F, 0);
    if (palettized) {
        add(DDPF_RGB | DDPF_PALETTEINDEXED4, 4, 0, 0, 0, 0);
        add(DDPF_RGB | DDPF_PALETTEINDEXED8, 8, 0, 0, 0, 0);
    }
    if (which == kSoftDx5) return;
    add(rgba, 16, 0x7C00, 0x03E0, 0x001F, 0x8000);
    add(rgba, 16, 0x0F00, 0x00F0, 0x000F, 0xF000);
    add(DDPF_LUMINANCE, 8, 0xFF, 0, 0, 0);
    add(DDPF_LUMINANCE | DDPF_ALPHAPIXELS, 16, 0xFF, 0, 0, 0xFF00);
}

float ZBiasToDepthBias(DWORD zbias) { return -0.000005f * float(LONG(zbias)); }

bool Stage0AlphaUsed(const DWORD* const later[7], bool targetAlpha) {
    bool fromStage0 = true;  // whether the alpha so far (CURRENT's) still depends on stage 0's
    for (int i = 0; i < 7 && later[i]; i++) {
        const DWORD* s = later[i];
        auto get = [&](DWORD t, DWORD def) { return s[t] == 0xFFFFFFFF ? def : s[t]; };
        const DWORD cop = get(D3DTSS_COLOROP, D3DTOP_DISABLE);
        if (cop == D3DTOP_DISABLE) break;
        const DWORD c1 = get(D3DTSS_COLORARG1, D3DTA_TEXTURE), c2 = get(D3DTSS_COLORARG2, D3DTA_CURRENT);
        const DWORD aop = get(D3DTSS_ALPHAOP, D3DTOP_DISABLE);
        const DWORD a1 = get(D3DTSS_ALPHAARG1, D3DTA_TEXTURE), a2 = get(D3DTSS_ALPHAARG2, D3DTA_CURRENT);
        auto current = [](DWORD arg) { return (arg & D3DTA_SELECTMASK) == D3DTA_CURRENT; };
        // (SELECTARG1 and SELECTARG2 read one argument, the rest both.)
        auto reads = [](DWORD op, DWORD x1, DWORD x2, auto test) {
            return (op != D3DTOP_SELECTARG2 && test(x1)) || (op != D3DTOP_SELECTARG1 && test(x2));
        };
        if (fromStage0) {
            auto currentAlpha = [&](DWORD arg) { return current(arg) && (arg & D3DTA_ALPHAREPLICATE); };
            if (cop == D3DTOP_BLENDCURRENTALPHA || reads(cop, c1, c2, currentAlpha) ||
                (cop >= D3DTOP_MODULATEALPHA_ADDCOLOR && cop <= D3DTOP_MODULATEINVCOLOR_ADDALPHA && current(c1)))
                return true;
        }
        // An alpha op DISABLE with the colour on is undefined in Direct3D: taken as passing the
        // alpha on.
        if (aop != D3DTOP_DISABLE)
            fromStage0 = fromStage0 && (aop == D3DTOP_BLENDCURRENTALPHA || reads(aop, a1, a2, current));
    }
    return fromStage0 && targetAlpha;
}

KeyedAlpha KeyedAlphaState(const DWORD* rs, const DWORD* tss0, const Surface* tex0, bool alphaUsed) {
    KeyedAlpha k;
    k.alphaOp = tss0[D3DTSS_ALPHAOP];
    k.alphaArg1 = tss0[D3DTSS_ALPHAARG1];
    k.alphaArg2 = tss0[D3DTSS_ALPHAARG2];
    const bool test = rs[D3DRENDERSTATE_ALPHATESTENABLE] == TRUE;
    const DWORD func = rs[D3DRENDERSTATE_ALPHAFUNC] == 0xFFFFFFFF ? DWORD(D3DCMP_ALWAYS) : rs[D3DRENDERSTATE_ALPHAFUNC];
    k.test[0] = test;
    k.test[1] = rs[D3DRENDERSTATE_ALPHAREF] & 0xFF;
    k.test[2] = func;
    // An untextured pass (COLOROP DISABLE) with a keyed texture still bound samples nothing:
    // no key.
    const bool key = rs[D3DRENDERSTATE_COLORKEYENABLE] == TRUE && tex0 && tex0->hasCk[kCkSrcBlt] &&
                     tss0[D3DTSS_COLOROP] != D3DTOP_DISABLE;
    if (!key) return k;
    if (rs[D3DRENDERSTATE_ALPHABLENDENABLE] != TRUE && !test && !alphaUsed) {
        // The game's alpha is unused (no blending, no alpha test, no later stage or render
        // target reading it): the test gets the texel's.
        k.alphaOp = D3DTOP_SELECTARG1;
        k.alphaArg1 = D3DTA_TEXTURE;
    } else if (k.alphaOp == D3DTOP_SELECTARG2 && !TextureHasAlpha(tex0)) {
        // The other alpha kept, keyed texels still dropped: the texture's alpha is 1 except
        // there, so MODULATE gives the same alpha everywhere else.
        k.alphaOp = D3DTOP_MODULATE;
        k.alphaArg1 = D3DTA_TEXTURE;
    }
    // A game test that lets alpha 0 through as a whole (ALWAYS, GREATEREQUAL 0) becomes the
    // key's, which drops only alpha 0. Any other game test is kept, as one stage can't AND two
    // tests: where it too drops alpha 0 (GREATER, NOTEQUAL 0, GREATEREQUAL above 0, EQUAL above
    // 0, NEVER) the key still works, but LESS, LESSEQUAL, EQUAL 0 and NOTEQUAL above 0 let keyed
    // texels through.
    if (!test || func == D3DCMP_ALWAYS || (func == D3DCMP_GREATEREQUAL && k.test[1] == 0)) {
        k.test[0] = TRUE;
        k.test[1] = 0;
        k.test[2] = D3DCMP_GREATER;
    }
    return k;
}

// One part of the vertices, of a size the compiler knows (a call of memcpy for each took ten
// times as long).
template <UINT Size>
static void GatherPart(uint8_t* to, UINT stride, const D3DDP_PTRSTRIDE& from, DWORD n) {
    const auto* p = static_cast<const uint8_t*>(from.lpvData);
    for (DWORD i = 0; i < n; i++) memcpy(to + size_t(i) * stride, p + size_t(i) * from.dwStride, Size);
}

bool GatherStrided(DWORD fvf, const D3DDRAWPRIMITIVESTRIDEDDATA& d, DWORD n, UINT posSize, UINT stride,
                   std::vector<uint8_t>* out) {
    try {
        out->assign(size_t(stride) * n + 16, 0);  // slack: see VertexBuffer7's memory
    } catch (const std::exception&) {
        return false;
    }
    uint8_t* o = out->data();
    const auto part = [&](const D3DDP_PTRSTRIDE& from, UINT size) {
        if (from.lpvData) {
            switch (size) {
            case 4: GatherPart<4>(o, stride, from, n); break;
            case 8: GatherPart<8>(o, stride, from, n); break;
            case 12: GatherPart<12>(o, stride, from, n); break;
            case 16: GatherPart<16>(o, stride, from, n); break;
            case 20: GatherPart<20>(o, stride, from, n); break;
            case 24: GatherPart<24>(o, stride, from, n); break;
            case 28: GatherPart<28>(o, stride, from, n); break;
            case 32: GatherPart<32>(o, stride, from, n); break;
            }
        }
        o += size;
    };
    part(d.position, posSize);
    if (fvf & D3DFVF_NORMAL) part(d.normal, 12);
    if (fvf & D3DFVF_RESERVED1) o += 4;
    if (fvf & D3DFVF_DIFFUSE) part(d.diffuse, 4);
    if (fvf & D3DFVF_SPECULAR) part(d.specular, 4);
    const DWORD tex = (fvf >> 8) & 0xF;
    for (DWORD t = 0; t < tex && t < D3DDP_MAXTEXCOORD; t++) {
        static const UINT kSize[] = {8, 12, 16, 4};
        part(d.textureCoords[t], kSize[(fvf >> (16 + 2 * t)) & 3]);
    }
    return true;
}

// ---------------------------------------------------------------- extents

void CutExtents::Cut(const ClipPoint* p, int n, DWORD planes) {
    // How far inside each plane a point is, in D3DCLIP_* order (LEFT, RIGHT, TOP, BOTTOM, FRONT, BACK, GEN0 to 5).
    const auto inside = [&](const ClipPoint& a, int plane) {
        if (plane >= 6) {
            const float* q = planes_[plane - 6];
            return q[0] * (2 * a.x - a.w) + q[1] * (2 * a.y - a.w) + q[2] * a.z + q[3] * a.w;
        }
        switch (plane) {
        case 0: return a.x;
        case 1: return a.w - a.x;
        case 2: return a.w - a.y;
        case 3: return a.y;
        case 4: return a.z;
        default: return a.w - a.z;
        }
    };
    constexpr int kMost = 3 + 12;  // (a plane adds one corner at most)
    ClipPoint poly[kMost], next[kMost];
    std::copy(p, p + n, poly);
    for (int plane = 0; plane < 12 && n; plane++) {
        if (!(planes & (1u << plane))) continue;
        int m = 0;
        for (int i = 0; i < n; i++) {
            const ClipPoint &a = poly[i], &b = poly[i + 1 < n ? i + 1 : 0];
            const float da = inside(a, plane), db = inside(b, plane);
            if (da >= 0 && m < kMost) next[m++] = a;
            if ((da >= 0) != (db >= 0) && m < kMost) {
                const float t = da / (da - db);
                next[m++] = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
            }
        }
        std::copy(next, next + m, poly);
        n = m;
    }
    // (A pixel wider where a user plane cut, as the vertices inside: 98 and Windows 11.)
    const float wider = planes >> 6 ? 1.0f : 0.0f;
    const auto grow = [&](float x, float y) {
        GrowExtents(ext_, std::clamp(x, v_.x, v_.x + v_.w), std::clamp(y, v_.y, v_.y + v_.h));
    };
    for (int i = 0; i < n; i++) {
        const float rhw = poly[i].w != 0.0f ? 1.0f / poly[i].w : 2097152.0f;
        const float x = v_.x + v_.w * poly[i].x * rhw, y = v_.y + v_.h - v_.h * poly[i].y * rhw;
        grow(x - wider, y - wider);
        if (wider != 0.0f) grow(x + wider, y + wider);
    }
}

DWORD TlClipCodes(const uint8_t* v, UINT stride, DWORD n, const ViewRect& view, bool depth, float (*ext)[4], bool guardBand,
                  WORD* codes, DWORD* andCodes) {
    // x, y and z below their lower bounds: D3DCLIP_LEFT, TOP and FRONT, bits 0, 2 and 4; at the
    // upper ones or past them: RIGHT, BOTTOM and BACK, the bits after those.
    static const BYTE kSpread[8] = {0, 1, 4, 5, 16, 17, 20, 21};
    const int tested = depth ? 7 : 3;
    const __m128 lo = _mm_setr_ps(view.x, view.y, 0.0f, 0.0f);
    const __m128 hi = _mm_setr_ps(view.x + view.w, view.y + view.h, 1.0f, 0.0f);
    const __m128 sign = _mm_set1_ps(-0.0f), zero = _mm_setzero_ps();
    const DWORD out = guardBand ? D3DCLIP_FRONT | D3DCLIP_BACK : ~DWORD(0);  // what keeps a vertex out of the extents
    DWORD orCodes = 0, andC = 0xFFFF;
    for (DWORD i = 0; i < n; i++) {
        const __m128 f = _mm_loadu_ps(reinterpret_cast<const float*>(v + size_t(i) * stride));
        const __m128 behind = _mm_cmplt_ps(_mm_shuffle_ps(f, f, 0xFF), zero);
        const __m128 p = _mm_xor_ps(f, _mm_and_ps(behind, sign));
        const DWORD code = DWORD(kSpread[_mm_movemask_ps(_mm_cmplt_ps(p, lo)) & tested]) |
                           DWORD(kSpread[_mm_movemask_ps(_mm_cmpge_ps(p, hi)) & tested]) << 1;
        if (ext && !(code & out)) GrowExtents(*ext, _mm_cvtss_f32(p), _mm_cvtss_f32(_mm_shuffle_ps(p, p, 1)));
        orCodes |= code;
        andC &= code;
        if (codes) codes[i] = WORD(code);
    }
    *andCodes = andC;
    return orCodes;
}

void TlCutExtents(D3DPRIMITIVETYPE type, const uint8_t* v, UINT stride, DWORD n, const WORD* idx, DWORD ni, const ViewRect& view,
                  const WORD* codes, float (&ext)[4]) {
    // (On the screen a line is straight as it is: w 1.)
    const auto at = [&](DWORD i) {
        const float* f = reinterpret_cast<const float*>(v + size_t(i) * stride);
        return ClipPoint{(f[0] - view.x) / view.w, (view.y + view.h - f[1]) / view.h, f[2], 1.0f};
    };
    CutExtents(view, ext).Primitives(type, idx, idx ? ni : n, n, [&](DWORD i) { return codes[i]; }, at);
}

}  // namespace dd2d9
