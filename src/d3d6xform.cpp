// dd2d9's Direct3D 3-6: the CPU front end's transform and lighting (XP had no hardware T&L
// for DX3-6: d3dim's front end transformed, lit and clipped every vertex), into PVerts for
// the clipper and the draws (d3d6draw.cpp).
#include "d3d6int.h"

#include <emmintrin.h>
#include <xmmintrin.h>

namespace dd2d9 {
namespace d6 {

namespace {

struct LightC {
    DWORD type;
    bool v2, noSpec;
    Color color;
    Vec3 pos, dir;  // camera space; dir normalized
    float range, range2, a0, a1, a2, falloff, cosTheta, cosPhi, k;
};

// The lights of the viewport in use that were set and are active, in the order added (C §1.14).
void ActiveLights(Device* d, std::vector<LightC>* out) {
    out->clear();
    if (!d->cur) return;
    for (const Light* l : d->cur->lights) {
        if (!l->data.dwSize || !l->Active()) continue;
        const D3DLIGHT2& s = l->data;
        LightC c = {};
        c.type = s.dltType;
        c.v2 = s.dwSize == sizeof(D3DLIGHT2);
        c.noSpec = c.v2 && (s.dwFlags & D3DLIGHT_NO_SPECULAR);
        c.color = FromCv(s.dcvColor);
        if (d->kind == kRamp) {  // the mono model: the light's brightness only (C §2.2)
            const float y = 0.3f * c.color.r + 0.59f * c.color.g + 0.11f * c.color.b;
            c.color.r = c.color.g = c.color.b = y;
        }
        c.pos = XformPoint({s.dvPosition.x, s.dvPosition.y, s.dvPosition.z}, d->view);
        c.dir = Norm(XformDir({s.dvDirection.x, s.dvDirection.y, s.dvDirection.z}, d->view));
        c.range = s.dvRange;
        c.range2 = s.dvRange * s.dvRange;
        c.a0 = s.dvAttenuation0;
        c.a1 = s.dvAttenuation1;
        c.a2 = s.dvAttenuation2;
        c.falloff = s.dvFalloff;
        c.cosTheta = cosf(s.dvTheta * 0.5f);
        c.cosPhi = cosf(s.dvPhi * 0.5f);
        const float den = c.cosTheta - c.cosPhi;
        c.k = den != 0.0f ? 1.0f / den : (c.v2 ? 1.0f : 0.0f);
        out->push_back(c);
    }
}

inline DWORD ColorToArgb(float r, float g, float b, float a) {
    auto q = [](float v) { return TruncToDword(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return (q(a) << 24) | (q(r) << 16) | (q(g) << 8) | q(b);
}

std::vector<LightC> t_lights;

// The active lights in camera space (ActiveLights): kept while nothing they depend on changed
// (the device, its viewport, any light or viewport light list, the view matrix).
const std::vector<LightC>& CachedLights(Device* d) {
    static const Device* cDev = nullptr;
    static const Viewport* cVp = nullptr;
    static unsigned cGen = ~0u;
    static D3DMATRIX cView;
    if (cDev != d || cVp != d->cur || cGen != g_lightGen || memcmp(&cView, &d->view, sizeof(cView)) != 0) {
        ActiveLights(d, &t_lights);
        cDev = d, cVp = d->cur, cGen = g_lightGen, cView = d->view;
    }
    return t_lights;
}

}  // namespace

// ---------------------------------------------------------------- transform and light
//
// Four vertices at a time with SSE2, each lane doing the scalar code's operations in the
// scalar code's order (no fused or reordered arithmetic, IEEE division and square roots), so
// the output is bit for bit the scalar code's; expf is called per lane, and both use Pow4
// for the specular and spot powers. The scalar code does the vertices left over (fewer than
// four) and is the reference.

namespace {

inline __m128 Splat(float v) { return _mm_set1_ps(v); }
inline __m128 Sel(__m128 m, __m128 a, __m128 b) { return _mm_or_ps(_mm_and_ps(m, a), _mm_andnot_ps(m, b)); }
inline __m128 Neg(__m128 a) { return _mm_xor_ps(a, _mm_set1_ps(-0.0f)); }
// a.x * b.x + a.y * b.y + a.z * b.z, as Dot.
inline __m128 Dot3(__m128 ax, __m128 ay, __m128 az, __m128 bx, __m128 by, __m128 bz) {
    return _mm_add_ps(_mm_add_ps(_mm_mul_ps(ax, bx), _mm_mul_ps(ay, by)), _mm_mul_ps(az, bz));
}
// Norm: a / |a| where |a| > 0, else a.
inline void Norm3(__m128* x, __m128* y, __m128* z) {
    const __m128 l = _mm_sqrt_ps(Dot3(*x, *y, *z, *x, *y, *z));
    const __m128 ok = _mm_cmpgt_ps(l, _mm_setzero_ps());
    *x = Sel(ok, _mm_div_ps(*x, l), *x);
    *y = Sel(ok, _mm_div_ps(*y, l), *y);
    *z = Sel(ok, _mm_div_ps(*z, l), *z);
}
// p * row-major m: XformPoint (with the translation) or XformDir.
inline void Xform3(__m128 x, __m128 y, __m128 z, const D3DMATRIX& m, bool point, __m128* ox, __m128* oy, __m128* oz) {
    *ox = _mm_add_ps(_mm_add_ps(_mm_mul_ps(x, Splat(m._11)), _mm_mul_ps(y, Splat(m._21))), _mm_mul_ps(z, Splat(m._31)));
    *oy = _mm_add_ps(_mm_add_ps(_mm_mul_ps(x, Splat(m._12)), _mm_mul_ps(y, Splat(m._22))), _mm_mul_ps(z, Splat(m._32)));
    *oz = _mm_add_ps(_mm_add_ps(_mm_mul_ps(x, Splat(m._13)), _mm_mul_ps(y, Splat(m._23))), _mm_mul_ps(z, Splat(m._33)));
    if (point) {
        *ox = _mm_add_ps(*ox, Splat(m._41));
        *oy = _mm_add_ps(*oy, Splat(m._42));
        *oz = _mm_add_ps(*oz, Splat(m._43));
    }
}
// Three floats from each of four vertices, as lanes.
inline void Load3(const uint8_t* const v[4], int off, __m128* x, __m128* y, __m128* z) {
    const float *a = reinterpret_cast<const float*>(v[0] + off), *b = reinterpret_cast<const float*>(v[1] + off),
                *c = reinterpret_cast<const float*>(v[2] + off), *e = reinterpret_cast<const float*>(v[3] + off);
    *x = _mm_setr_ps(a[0], b[0], c[0], e[0]);
    *y = _mm_setr_ps(a[1], b[1], c[1], e[1]);
    *z = _mm_setr_ps(a[2], b[2], c[2], e[2]);
}
// f(lane) for the lanes in mask (the others keep a), as the scalar code calls it.
template <class Fn>
inline __m128 PerLane(__m128 a, __m128 mask, Fn fn) {
    const int m = _mm_movemask_ps(mask);
    if (!m) return a;
    alignas(16) float t[4];
    _mm_store_ps(t, a);
    for (int k = 0; k < 4; k++)
        if (m & (1 << k)) t[k] = fn(t[k], k);
    return _mm_load_ps(t);
}
// x to the power y for the lanes in mask (the others keep x), as exp2(y log2 x) with Cephes'
// single-precision polynomials: within 1e-5 of powf (115 ulps at most, at a power of 128),
// which moved an 8-bit colour by one step in 6 of 4.2 million lighting terms tried. powf was
// most of the time of lighting with specular or spot lights. Lanes where x isn't a positive
// normal number or y log2 x leaves [-125, 125] go through powf; a power of 1 gives x.
inline __m128 Pow4(__m128 x, float y, __m128 mask) {
    if (y == 1.0f) return x;  // (powf's answer: x itself)
    const __m128 normMin = Splat(FLT_MIN), normMax = Splat(FLT_MAX);
    const __m128 ok = _mm_and_ps(mask, _mm_and_ps(_mm_cmpge_ps(x, normMin), _mm_cmple_ps(x, normMax)));
    // log2 x: x = m 2^e, m in [sqrt(1/2), sqrt(2)); log(m) = f + f^3 P(f) - f^2 / 2, f = m - 1.
    const __m128i xi = _mm_castps_si128(x);
    __m128i e = _mm_sub_epi32(_mm_srli_epi32(xi, 23), _mm_set1_epi32(127));
    __m128 m = _mm_castsi128_ps(_mm_or_si128(_mm_and_si128(xi, _mm_set1_epi32(0x007FFFFF)), _mm_set1_epi32(0x3F800000)));
    const __m128 big = _mm_cmpgt_ps(m, Splat(1.41421356f));
    m = Sel(big, _mm_mul_ps(m, Splat(0.5f)), m);
    e = _mm_sub_epi32(e, _mm_castps_si128(big));  // (big: -1, e + 1)
    const __m128 f = _mm_sub_ps(m, Splat(1.0f)), z = _mm_mul_ps(f, f);
    __m128 p = Splat(7.0376836292e-2f);
    for (float c : {-1.1514610310e-1f, 1.1676998740e-1f, -1.2420140846e-1f, 1.4249322787e-1f, -1.6668057665e-1f,
                    2.0000714765e-1f, -2.4999993993e-1f, 3.3333331174e-1f})
        p = _mm_add_ps(_mm_mul_ps(p, f), Splat(c));
    const __m128 ln = _mm_add_ps(f, _mm_sub_ps(_mm_mul_ps(_mm_mul_ps(p, f), z), _mm_mul_ps(Splat(0.5f), z)));
    const __m128 l2 = _mm_add_ps(_mm_mul_ps(ln, Splat(1.44269504089f)), _mm_cvtepi32_ps(e));
    // exp2 t: t = i + g, g in [-0.5, 0.5]; 2^g = 1 + g Q(g).
    const __m128 t = _mm_mul_ps(l2, Splat(y));
    const __m128 inRange = _mm_and_ps(_mm_cmpge_ps(t, Splat(-125.0f)), _mm_cmple_ps(t, Splat(125.0f)));
    const __m128 tc = _mm_and_ps(inRange, t);  // (out of range: computed from 0, then replaced)
    // i = floor(tc + 1/2), whatever the rounding mode (cvtps rounds by it).
    const __m128 half = _mm_add_ps(tc, Splat(0.5f));
    __m128i i = _mm_cvttps_epi32(half);
    i = _mm_add_epi32(i, _mm_castps_si128(_mm_cmpgt_ps(_mm_cvtepi32_ps(i), half)));  // (above: -1)
    const __m128 g = _mm_sub_ps(tc, _mm_cvtepi32_ps(i));
    __m128 q = Splat(1.535336188319500e-4f);
    for (float c : {1.339887440266574e-3f, 9.618437357674640e-3f, 5.550332471162809e-2f, 2.402264791363012e-1f,
                    6.931472028550421e-1f})
        q = _mm_add_ps(_mm_mul_ps(q, g), Splat(c));
    const __m128 two = _mm_castsi128_ps(_mm_slli_epi32(_mm_add_epi32(i, _mm_set1_epi32(127)), 23));
    const __m128 r = _mm_mul_ps(_mm_add_ps(_mm_mul_ps(q, g), Splat(1.0f)), two);
    const __m128 fast = _mm_and_ps(ok, inRange);
    __m128 out = Sel(fast, r, x);
    const __m128 slow = _mm_andnot_ps(fast, mask);
    if (_mm_movemask_ps(slow)) out = PerLane(out, slow, [&](float, int k) {
        alignas(16) float xs[4];
        _mm_store_ps(xs, x);
        return powf(xs[k], y);
    });
    return out;
}
// One value through Pow4 (the vertices left over, so that every vertex gets the same answer).
inline float Pow1(float x, float y) { return _mm_cvtss_f32(Pow4(_mm_set_ss(x), y, _mm_castsi128_ps(_mm_setr_epi32(-1, 0, 0, 0)))); }

// ColorToArgb for four lanes; a lane with a NaN goes through ColorToArgb itself (its float
// to DWORD conversion of NaN isn't the vector one's).
inline void ToArgb4(__m128 r, __m128 g, __m128 b, __m128 a, DWORD out[4]) {
    const __m128 nan = _mm_or_ps(_mm_or_ps(_mm_cmpunord_ps(r, r), _mm_cmpunord_ps(g, g)),
                                 _mm_or_ps(_mm_cmpunord_ps(b, b), _mm_cmpunord_ps(a, a)));
    auto q = [](__m128 v) {  // std::clamp(v, 0, 1) * 255 + 0.5, truncated (v isn't NaN)
        const __m128 zero = _mm_setzero_ps(), one = Splat(1.0f);
        v = Sel(_mm_cmplt_ps(v, zero), zero, Sel(_mm_cmplt_ps(one, v), one, v));
        return _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(v, Splat(255.0f)), Splat(0.5f)));
    };
    const __m128i c = _mm_or_si128(_mm_or_si128(_mm_slli_epi32(q(a), 24), _mm_slli_epi32(q(r), 16)),
                                   _mm_or_si128(_mm_slli_epi32(q(g), 8), q(b)));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out), c);
    if (const int m = _mm_movemask_ps(nan)) {
        alignas(16) float rr[4], gg[4], bb[4], aa[4];
        _mm_store_ps(rr, r), _mm_store_ps(gg, g), _mm_store_ps(bb, b), _mm_store_ps(aa, a);
        for (int k = 0; k < 4; k++)
            if (m & (1 << k)) out[k] = ColorToArgb(rr[k], gg[k], bb[k], aa[k]);
    }
}

// FromArgb's channel (c >> shift) & 0xFF, / 255.
inline __m128 Channel(__m128i c, int shift) {
    return _mm_div_ps(_mm_cvtepi32_ps(_mm_and_si128(_mm_srli_epi32(c, shift), _mm_set1_epi32(0xFF))), Splat(255.0f));
}

// What the steps work with: the call's vertices, and what the device says of them.
struct Work {
    const uint8_t* const src;
    const UINT stride;
    PVert* const out;
    const Layout in;
    const VpMap map;
    const bool clip, extents;
    const D3DMATRIX wv, M;  // to camera space, and to the viewport's clip volume
    const Vec3 origin;      // the model's, in camera space

    const D3DMATERIAL& mat;
    const std::vector<LightC>& lights;
    Color amb;
    bool spec;
    bool colorDiffuse, colorSpecular;  // the material's by the vertex's (COLORVERTEX)
    bool rangeFog;
    DWORD fogMode;
    float fogStart, fogEnd, fogDensity;

    const uint8_t* Src(DWORD i) const { return src + size_t(i) * stride; }
    DWORD Diffuse(const uint8_t* v) const { return in.diffuse >= 0 ? *reinterpret_cast<const DWORD*>(v + in.diffuse) : 0xFFFFFFFF; }
    DWORD Specular(const uint8_t* v) const { return in.specular >= 0 ? *reinterpret_cast<const DWORD*>(v + in.specular) : 0; }
};

// What the positions leave behind: the clip codes together, and the extents.
struct Kept {
    DWORD orCodes = 0, andCodes = 0xFFFF;
    float ext[4];
    bool grew = false;  // a vertex counted in them

    void Extend(const PVert& o) {
        GrowExtents(ext, o.sx, o.sy);
        grew = true;
    }
};

struct Vec3x4 {
    __m128 x, y, z;
};

// ---- positions: clip and screen coordinates, clip codes and extents

inline void PositionOne(const Work& x, DWORD i, Kept* kept) {
    const D3DMATRIX& M = x.M;
    const float* p = reinterpret_cast<const float*>(x.Src(i));
    PVert& o = x.out[i];
    const float px = p[0], py = p[1], pz = p[2];
    o.cx = px * M._11 + py * M._21 + pz * M._31 + M._41;
    o.cy = px * M._12 + py * M._22 + pz * M._32 + M._42;
    o.cz = px * M._13 + py * M._23 + pz * M._33 + M._43;
    o.cw = px * M._14 + py * M._24 + pz * M._34 + M._44;
    WORD code = 0;
    if (x.clip) {
        code = WORD(ClipCode01(o.cx, o.cy, o.cz, o.cw));
        kept->orCodes |= code;
        kept->andCodes &= code;
    }
    o.code = code;
    if (!code) {
        Project(x.map, &o);
        if (x.extents) kept->Extend(o);
    } else {  // XP's TL buffer: an outside vertex keeps its clip coordinates there
        o.sx = o.cx;
        o.sy = o.cy;
        o.sz = o.cz;
        o.rhw = o.cw;
    }
}

inline void PositionFour(const Work& x, DWORD i, Kept* kept) {
    const D3DMATRIX& M = x.M;
    const __m128 zero = _mm_setzero_ps();
    const uint8_t* v[4] = {x.Src(i), x.Src(i + 1), x.Src(i + 2), x.Src(i + 3)};
    __m128 px, py, pz;
    Load3(v, 0, &px, &py, &pz);
    auto row = [&](float a, float b, float c, float e) {
        return _mm_add_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(px, Splat(a)), _mm_mul_ps(py, Splat(b))), _mm_mul_ps(pz, Splat(c))),
                          Splat(e));
    };
    __m128 cx = row(M._11, M._21, M._31, M._41), cy = row(M._12, M._22, M._32, M._42),
           cz = row(M._13, M._23, M._33, M._43), cw = row(M._14, M._24, M._34, M._44);
    alignas(16) int codes[4] = {0, 0, 0, 0};
    __m128i code4 = _mm_setzero_si128();
    if (x.clip) {
        auto bit = [](__m128 m, int b) { return _mm_and_si128(_mm_castps_si128(m), _mm_set1_epi32(b)); };
        code4 = _mm_or_si128(_mm_or_si128(_mm_or_si128(bit(_mm_cmplt_ps(cx, zero), D3DCLIP_LEFT),
                                                       bit(_mm_cmpgt_ps(cx, cw), D3DCLIP_RIGHT)),
                                          _mm_or_si128(bit(_mm_cmpgt_ps(cy, cw), D3DCLIP_TOP),
                                                       bit(_mm_cmplt_ps(cy, zero), D3DCLIP_BOTTOM))),
                             _mm_or_si128(bit(_mm_cmplt_ps(cz, zero), D3DCLIP_FRONT), bit(_mm_cmpgt_ps(cz, cw), D3DCLIP_BACK)));
        _mm_store_si128(reinterpret_cast<__m128i*>(codes), code4);
        kept->orCodes |= DWORD(codes[0] | codes[1] | codes[2] | codes[3]);
        kept->andCodes &= DWORD(codes[0] & codes[1] & codes[2] & codes[3]);
    }
    // Project: rhw 1 / w (w 0: 2097152), then the viewport mapping.
    const __m128 rhw = Sel(_mm_cmpneq_ps(cw, zero), _mm_div_ps(Splat(1.0f), cw), Splat(2097152.0f));
    __m128 sx = _mm_add_ps(Splat(x.map.X), _mm_mul_ps(_mm_mul_ps(Splat(x.map.W), cx), rhw));
    __m128 sy = _mm_sub_ps(Splat(x.map.Y + x.map.H), _mm_mul_ps(_mm_mul_ps(Splat(x.map.H), cy), rhw));
    __m128 sz = _mm_mul_ps(cz, rhw), sw = rhw;
    const __m128 outside = _mm_castsi128_ps(_mm_cmpgt_epi32(code4, _mm_setzero_si128()));
    sx = Sel(outside, cx, sx);
    sy = Sel(outside, cy, sy);
    sz = Sel(outside, cz, sz);
    sw = Sel(outside, cw, sw);
    _MM_TRANSPOSE4_PS(cx, cy, cz, cw);
    _MM_TRANSPOSE4_PS(sx, sy, sz, sw);
    const __m128 c4[4] = {cx, cy, cz, cw}, s4[4] = {sx, sy, sz, sw};
    for (int k = 0; k < 4; k++) {
        PVert& o = x.out[i + k];
        _mm_storeu_ps(&o.cx, c4[k]);
        _mm_storeu_ps(&o.sx, s4[k]);
        o.code = WORD(codes[k]);
        if (x.extents && !codes[k]) kept->Extend(o);  // in vertex order, as the scalar code
    }
}

// ---- a light: the way to it from P (*L), and what is left of it there (*f, 1 to begin with)

// false: it doesn't reach P.
inline bool TowardOne(const Work& x, const LightC& l, const Vec3& P, Vec3* L, float* f) {
    if (l.type == D3DLIGHT_DIRECTIONAL) {
        *L = {-l.dir.x, -l.dir.y, -l.dir.z};
    } else if (l.type == D3DLIGHT_PARALLELPOINT) {
        *L = Norm(Sub(l.pos, x.origin));  // from the position toward the model's origin
    } else if (l.type == D3DLIGHT_POINT || l.type == D3DLIGHT_SPOT) {
        const Vec3 toL = Sub(l.pos, P);
        const float d2 = Dot(toL, toL), dist = sqrtf(d2);
        if (l.v2) {
            if (d2 >= l.range2) return false;
            const float t = l.range > 0 ? (l.range - dist) / l.range : 0.0f;
            *f = (l.a0 != 0 ? l.a0 : 0.0f) + (l.a1 != 0 ? l.a1 * t : 0.0f) + (l.a2 != 0 ? l.a2 * t * t : 0.0f);
        } else {
            float att = l.a0 + l.a1 * dist + l.a2 * d2;
            if (att > 1000.0f) return false;
            if (att <= 1.0f) att = 1.0f;
            *f = 1.0f / att;
        }
        *L = dist > 0 ? Vec3{toL.x / dist, toL.y / dist, toL.z / dist} : Vec3{0, 0, 1};
        if (l.type == D3DLIGHT_SPOT) {
            const float ca = -Dot(*L, l.dir);
            if (ca <= l.cosPhi) return false;
            if (ca < l.cosTheta) {
                if (l.v2) {
                    const float s = (ca - l.cosPhi) * l.k;
                    *f *= l.falloff == 1.0f ? s : Pow1(s, l.falloff);
                } else {
                    *f *= 1.0f - (l.cosTheta - ca) * l.k;
                }
            }
        }
    } else {
        return false;  // no lighting function (XP likely faults)
    }
    return true;
}

// *inc: the lanes it reaches (all to begin with). false: a light with no lighting function.
inline bool TowardFour(const Work& x, const LightC& l, const Vec3x4& P, Vec3x4* L, __m128* f, __m128* inc) {
    const __m128 zero = _mm_setzero_ps(), one = Splat(1.0f);
    if (l.type == D3DLIGHT_DIRECTIONAL) {
        L->x = Splat(-l.dir.x), L->y = Splat(-l.dir.y), L->z = Splat(-l.dir.z);
    } else if (l.type == D3DLIGHT_PARALLELPOINT) {
        const Vec3 to = Norm(Sub(l.pos, x.origin));
        L->x = Splat(to.x), L->y = Splat(to.y), L->z = Splat(to.z);
    } else if (l.type == D3DLIGHT_POINT || l.type == D3DLIGHT_SPOT) {
        const __m128 tLx = _mm_sub_ps(Splat(l.pos.x), P.x), tLy = _mm_sub_ps(Splat(l.pos.y), P.y),
                     tLz = _mm_sub_ps(Splat(l.pos.z), P.z);
        const __m128 d2 = Dot3(tLx, tLy, tLz, tLx, tLy, tLz), dist = _mm_sqrt_ps(d2);
        if (l.v2) {
            *inc = _mm_cmpnge_ps(d2, Splat(l.range2));
            const __m128 t = l.range > 0 ? _mm_div_ps(_mm_sub_ps(Splat(l.range), dist), Splat(l.range)) : zero;
            const __m128 f1 = l.a1 != 0 ? _mm_mul_ps(Splat(l.a1), t) : zero;
            const __m128 f2 = l.a2 != 0 ? _mm_mul_ps(_mm_mul_ps(Splat(l.a2), t), t) : zero;
            *f = _mm_add_ps(_mm_add_ps(Splat(l.a0 != 0 ? l.a0 : 0.0f), f1), f2);
        } else {
            __m128 att = _mm_add_ps(_mm_add_ps(Splat(l.a0), _mm_mul_ps(Splat(l.a1), dist)), _mm_mul_ps(Splat(l.a2), d2));
            *inc = _mm_cmpngt_ps(att, Splat(1000.0f));
            att = Sel(_mm_cmple_ps(att, one), one, att);
            *f = _mm_div_ps(one, att);
        }
        const __m128 pos = _mm_cmpgt_ps(dist, zero);
        L->x = Sel(pos, _mm_div_ps(tLx, dist), zero);
        L->y = Sel(pos, _mm_div_ps(tLy, dist), zero);
        L->z = Sel(pos, _mm_div_ps(tLz, dist), one);
        if (l.type == D3DLIGHT_SPOT) {
            const __m128 ca = Neg(Dot3(L->x, L->y, L->z, Splat(l.dir.x), Splat(l.dir.y), Splat(l.dir.z)));
            *inc = _mm_and_ps(*inc, _mm_cmpnle_ps(ca, Splat(l.cosPhi)));
            const __m128 edge = _mm_and_ps(*inc, _mm_cmplt_ps(ca, Splat(l.cosTheta)));
            if (_mm_movemask_ps(edge)) {
                __m128 g;
                if (l.v2) {
                    g = _mm_mul_ps(_mm_sub_ps(ca, Splat(l.cosPhi)), Splat(l.k));
                    if (l.falloff != 1.0f) g = Pow4(g, l.falloff, edge);
                } else {
                    g = _mm_sub_ps(one, _mm_mul_ps(_mm_sub_ps(Splat(l.cosTheta), ca), Splat(l.k)));
                }
                *f = Sel(edge, _mm_mul_ps(*f, g), *f);
            }
        }
    } else {
        return false;  // no lighting function
    }
    return true;
}

// ---- lighting: the vertex's own colours in, the lit ones out (P: its place in camera space)

inline void LightOne(const Work& x, const uint8_t* v, const Vec3& P, DWORD* diffuse, DWORD* specular) {
    // C §2.2: the D3DLIGHT (DX3/5) and D3DLIGHT2 (DX6) models; COLORVERTEX takes the
    // vertex colours for the material's diffuse and specular (B §2.3).
    Color md = FromCv(x.mat.diffuse), ms = FromCv(x.mat.specular);
    if (x.colorDiffuse) md = FromArgb(*diffuse);
    if (x.colorSpecular) ms = FromArgb(*specular);
    const float* nn = reinterpret_cast<const float*>(v + x.in.normal);
    const Vec3 n0 = {nn[0], nn[1], nn[2]};
    // Lit in model space on XP: the normal keeps its length through world and view.
    const Vec3 N = [&] {
        const Vec3 t = XformDir(n0, x.wv);
        const float tt = Dot(t, t);
        if (!(tt > 0)) return t;
        const float k = sqrtf(Dot(n0, n0) / tt);  // |n0| / |t|: one root
        return Vec3{t.x * k, t.y * k, t.z * k};
    }();
    float dr = x.mat.emissive.r + x.amb.r * x.mat.ambient.r, dg = x.mat.emissive.g + x.amb.g * x.mat.ambient.g,
          db = x.mat.emissive.b + x.amb.b * x.mat.ambient.b;
    float sr = 0, sg = 0, sb = 0;
    Vec3 V = {0, 0, 0};  // toward the eye: for specular only
    if (x.spec) V = Norm({-P.x, -P.y, -P.z});
    for (const LightC& l : x.lights) {
        Vec3 L;
        float f = 1.0f;
        if (!TowardOne(x, l, P, &L, &f)) continue;
        const float nl = Dot(N, L);
        if (nl <= 0) continue;
        dr += l.color.r * md.r * nl * f;
        dg += l.color.g * md.g * nl * f;
        db += l.color.b * md.b * nl * f;
        if (x.spec && !l.noSpec) {
            const Vec3 H = Norm({L.x + V.x, L.y + V.y, L.z + V.z});
            const float nh = Dot(N, H);
            if (nh > 0) {
                const float k = Pow1(nh, x.mat.dvPower) * f;
                sr += l.color.r * ms.r * k;
                sg += l.color.g * ms.g * k;
                sb += l.color.b * ms.b * k;
            }
        }
    }
    *diffuse = ColorToArgb(dr, dg, db, md.a);
    *specular = ColorToArgb(sr, sg, sb, 0.0f);  // alpha 0 (Wine's test_lighting on Windows)
}

inline void LightFour(const Work& x, const uint8_t* const v[4], const Vec3x4& P, DWORD diffuse[4], DWORD specular[4]) {
    const __m128 zero = _mm_setzero_ps();
    __m128 mdr = Splat(x.mat.diffuse.r), mdg = Splat(x.mat.diffuse.g), mdb = Splat(x.mat.diffuse.b), mda = Splat(x.mat.diffuse.a);
    __m128 msr = Splat(x.mat.specular.r), msg = Splat(x.mat.specular.g), msb = Splat(x.mat.specular.b);
    if (x.colorDiffuse) {
        const __m128i c = _mm_loadu_si128(reinterpret_cast<const __m128i*>(diffuse));
        mdr = Channel(c, 16), mdg = Channel(c, 8), mdb = Channel(c, 0), mda = Channel(c, 24);
    }
    if (x.colorSpecular) {
        const __m128i c = _mm_loadu_si128(reinterpret_cast<const __m128i*>(specular));
        msr = Channel(c, 16), msg = Channel(c, 8), msb = Channel(c, 0);
    }
    __m128 nx, ny, nz, tx, ty, tz;
    Load3(v, x.in.normal, &nx, &ny, &nz);
    Xform3(nx, ny, nz, x.wv, false, &tx, &ty, &tz);
    const __m128 tt = Dot3(tx, ty, tz, tx, ty, tz);
    const __m128 kN = _mm_sqrt_ps(_mm_div_ps(Dot3(nx, ny, nz, nx, ny, nz), tt));
    const __m128 okN = _mm_cmpgt_ps(tt, zero);
    const __m128 Nx = Sel(okN, _mm_mul_ps(tx, kN), tx), Ny = Sel(okN, _mm_mul_ps(ty, kN), ty),
                 Nz = Sel(okN, _mm_mul_ps(tz, kN), tz);
    __m128 dr = Splat(x.mat.emissive.r + x.amb.r * x.mat.ambient.r), dg = Splat(x.mat.emissive.g + x.amb.g * x.mat.ambient.g),
           db = Splat(x.mat.emissive.b + x.amb.b * x.mat.ambient.b);
    __m128 sr = zero, sg = zero, sb = zero;
    Vec3x4 V = {zero, zero, zero};
    if (x.spec) {
        V = {Neg(P.x), Neg(P.y), Neg(P.z)};
        Norm3(&V.x, &V.y, &V.z);
    }
    for (const LightC& l : x.lights) {
        Vec3x4 L;
        __m128 f = Splat(1.0f), inc = _mm_cmpeq_ps(zero, zero);
        if (!TowardFour(x, l, P, &L, &f, &inc)) continue;
        const __m128 nl = Dot3(Nx, Ny, Nz, L.x, L.y, L.z);
        inc = _mm_and_ps(inc, _mm_cmpnle_ps(nl, zero));
        if (!_mm_movemask_ps(inc)) continue;
        dr = Sel(inc, _mm_add_ps(dr, _mm_mul_ps(_mm_mul_ps(_mm_mul_ps(Splat(l.color.r), mdr), nl), f)), dr);
        dg = Sel(inc, _mm_add_ps(dg, _mm_mul_ps(_mm_mul_ps(_mm_mul_ps(Splat(l.color.g), mdg), nl), f)), dg);
        db = Sel(inc, _mm_add_ps(db, _mm_mul_ps(_mm_mul_ps(_mm_mul_ps(Splat(l.color.b), mdb), nl), f)), db);
        if (x.spec && !l.noSpec) {
            __m128 Hx = _mm_add_ps(L.x, V.x), Hy = _mm_add_ps(L.y, V.y), Hz = _mm_add_ps(L.z, V.z);
            Norm3(&Hx, &Hy, &Hz);
            const __m128 nh = Dot3(Nx, Ny, Nz, Hx, Hy, Hz);
            const __m128 lit = _mm_and_ps(inc, _mm_cmpgt_ps(nh, zero));
            if (_mm_movemask_ps(lit)) {
                const __m128 k = _mm_mul_ps(Pow4(nh, x.mat.dvPower, lit), f);
                sr = Sel(lit, _mm_add_ps(sr, _mm_mul_ps(_mm_mul_ps(Splat(l.color.r), msr), k)), sr);
                sg = Sel(lit, _mm_add_ps(sg, _mm_mul_ps(_mm_mul_ps(Splat(l.color.g), msg), k)), sg);
                sb = Sel(lit, _mm_add_ps(sb, _mm_mul_ps(_mm_mul_ps(Splat(l.color.b), msb), k)), sb);
            }
        }
    }
    ToArgb4(dr, dg, db, mda, diffuse);
    ToArgb4(sr, sg, sb, zero, specular);
}

// ---- vertex fog from the light states, into the specular alpha

inline DWORD FogOne(const Work& x, const Vec3& P, DWORD specular) {
    const float dist = x.rangeFog ? sqrtf(Dot(P, P)) : P.z;
    const float fs = x.fogStart, fe = x.fogEnd, fd = x.fogDensity;
    float f = 1.0f;
    if (x.fogMode == D3DFOG_LINEAR) f = fe != fs ? (fe - dist) / (fe - fs) : (dist < fs ? 1.0f : 0.0f);
    else if (x.fogMode == D3DFOG_EXP) f = expf(-dist * fd);
    else if (x.fogMode == D3DFOG_EXP2) f = expf(-(dist * fd) * (dist * fd));
    f = std::clamp(f, 0.0f, 1.0f);
    return (specular & 0x00FFFFFF) | (TruncToDword(f * 255.0f + 0.5f) << 24);
}

inline void FogFour(const Work& x, const Vec3x4& P, DWORD specular[4]) {
    const __m128 dist = x.rangeFog ? _mm_sqrt_ps(Dot3(P.x, P.y, P.z, P.x, P.y, P.z)) : P.z;
    const __m128 zero = _mm_setzero_ps(), one = Splat(1.0f);
    __m128 f = one;
    const DWORD mode = x.fogMode;
    const float fs = x.fogStart, fe = x.fogEnd, fd = x.fogDensity;
    if (mode == D3DFOG_LINEAR) {
        f = fe != fs ? _mm_div_ps(_mm_sub_ps(Splat(fe), dist), Splat(fe - fs))
                     : Sel(_mm_cmplt_ps(dist, Splat(fs)), one, zero);
    } else if (mode == D3DFOG_EXP || mode == D3DFOG_EXP2) {
        f = PerLane(dist, _mm_cmpeq_ps(zero, zero), [&](float dd, int) {
            return mode == D3DFOG_EXP ? expf(-dd * fd) : expf(-(dd * fd) * (dd * fd));
        });
    }
    // std::clamp(f, 0, 1) * 255 + 0.5, truncated, into the alpha (a NaN stays NaN
    // through the clamp and truncates to 0x80000000, as TruncToDword: alpha 0).
    const __m128 c = Sel(_mm_cmplt_ps(f, zero), zero, Sel(_mm_cmplt_ps(one, f), one, f));
    const __m128i fa = _mm_slli_epi32(_mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(c, Splat(255.0f)), Splat(0.5f))), 24);
    __m128i sp = _mm_loadu_si128(reinterpret_cast<const __m128i*>(specular));
    sp = _mm_or_si128(_mm_and_si128(sp, _mm_set1_epi32(0x00FFFFFF)), fa);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(specular), sp);
}

}  // namespace

DWORD TransformVerts(Device* d, const uint8_t* src, UINT stride, DWORD fvf, DWORD n, bool clip, bool light,
                     bool extents, PVert* out, DWORD lo, DWORD hi) {
    // The four-lane code divides and takes roots on every lane and picks the answers after,
    // where the scalar code skips (a vertex outside, a light on the vertex): with the game's
    // floating-point exceptions unmasked (some runtimes' default) that would trap. Masked
    // here, the game's state put back after (its flags as they were). The rounding stays.
    struct Csr {
        unsigned saved = _mm_getcsr();
        Csr() { _mm_setcsr(saved | 0x1F80); }
        ~Csr() { _mm_setcsr(saved); }
    } csr;
    const Layout in(fvf & 0xFFFF);
    const D3DMATRIX wv = Mul(d->world, d->view);
    static const std::vector<LightC> kNone;
    const D3DMATERIAL& mat = d->curMat;
    // Ramp devices light in the mono model: the lights' and the ambient light's brightness
    // shade the material's colours, uncoloured (XP's Ramp rasterizer drew through a ramp of
    // each material's shades).
    Color amb = FromArgb(d->ls.ambient);
    if (d->kind == kRamp) amb.r = amb.g = amb.b = 0.3f * amb.r + 0.59f * amb.g + 0.11f * amb.b;
    const bool fog = d->rs[28] == TRUE && d->ls.fogMode != D3DFOG_NONE;
    const Work x = {src, stride, out, in, d->map, clip, extents, wv, Mul(Mul(wv, d->proj), d->map.mclip),
                    {wv._41, wv._42, wv._43}, mat, light ? CachedLights(d) : kNone, amb,
                    d->rs[29] == TRUE && mat.dvPower > 0.001f, d->ls.colorVertex && in.diffuse >= 0,
                    d->ls.colorVertex && in.specular >= 0, d->rs[48] == TRUE, d->ls.fogMode, F(d->ls.fogStart),
                    F(d->ls.fogEnd), F(d->ls.fogDensity)};
    Kept kept;
    memcpy(kept.ext, d->ext, sizeof(kept.ext));

    // Positions, clip codes, screen coordinates and extents: every vertex where the clip
    // status or the extents keep something of it, else only those drawn (lo..hi).
    const DWORD aFrom = lo, aTo = hi >= n ? n : hi + 1;  // the vertices drawn
    const bool all = clip || extents;
    const DWORD pFrom = all ? 0 : aFrom, pTo = all ? n : aTo;
    DWORD i = pFrom;
    if (pTo - std::min(pFrom, pTo) >= 4)
        for (; i + 4 <= pTo; i += 4) PositionFour(x, i, &kept);
    for (; i < pTo; i++) PositionOne(x, i, &kept);

    // Colours (lit, fogged) and texture coordinates of the vertices drawn.
    i = aFrom;
    if ((light || fog) && aTo > aFrom && aTo - aFrom >= 4) {
        for (; i + 4 <= aTo; i += 4) {
            const uint8_t* v[4] = {x.Src(i), x.Src(i + 1), x.Src(i + 2), x.Src(i + 3)};
            DWORD diffuse[4], specular[4];
            for (int k = 0; k < 4; k++) diffuse[k] = x.Diffuse(v[k]), specular[k] = x.Specular(v[k]);
            __m128 px, py, pz;
            Vec3x4 P;
            Load3(v, 0, &px, &py, &pz);
            Xform3(px, py, pz, x.wv, true, &P.x, &P.y, &P.z);
            if (light) LightFour(x, v, P, diffuse, specular);
            if (fog) FogFour(x, P, specular);
            for (int k = 0; k < 4; k++) {
                PVert& o = out[i + k];
                o.diffuse = diffuse[k];
                o.specular = specular[k];
                for (DWORD t = 0; t < in.texCount; t++) memcpy(o.tex[t], v[k] + in.tex[t], 8);
            }
        }
    }
    for (; i < aTo; i++) {
        const uint8_t* v = x.Src(i);
        const float* p = reinterpret_cast<const float*>(v);
        DWORD diffuse = x.Diffuse(v), specular = x.Specular(v);
        Vec3 P = {0, 0, 0};
        if (light || fog) P = XformPoint({p[0], p[1], p[2]}, x.wv);
        if (light) LightOne(x, v, P, &diffuse, &specular);
        if (fog) specular = FogOne(x, P, specular);
        PVert& o = out[i];
        o.diffuse = diffuse;
        o.specular = specular;
        for (DWORD t = 0; t < in.texCount; t++) memcpy(o.tex[t], v + in.tex[t], 8);
    }
    if (extents) memcpy(d->ext, kept.ext, sizeof(kept.ext));
    if (kept.grew) WidenExtents(d->ext, d->map.View(), d->ExtentsWider());
    if (clip && n) d->status = MergeClipStatus(d->status, kept.orCodes, kept.andCodes);
    return kept.orCodes;
}

// ---------------------------------------------------------------- on the GPU (gpumesh)
// The draw of untransformed vertices by the lighting vertex shader (gpulit.cpp), with the
// constants TransformVerts' model gives: the same transform to the viewport's clip volume,
// the lights as ActiveLights finds them, the material, colour sources and vertex fog (the
// clip status and the extents: DrawCommon's, clipAsked). GpuLitParams: the constants (L: room
// for kLitMaxLights lights); false: more lights than that, or texture coordinates the
// shader doesn't pass so. GpuMeshDraw: false, drawn on the CPU after all.
bool GpuLitParams(Device* d, DWORD fvf, bool light, GpuContext::LitParams* out, float (*L)[4]) {
    // With gpups the shader routes each stage to the texture coordinate set TEXCOORDINDEX names;
    // without it, stage s must use set s.
    for (DWORD st = 0; st < 8 && d->tss[st][D3DTSS_COLOROP] != D3DTOP_DISABLE; st++) {
        const DWORD tci = d->tss[st][D3DTSS_TEXCOORDINDEX];
        if ((tci & ~7u) != 0) return false;
        if (tci != st && !g_config.gpuPs) return false;
    }
    GpuContext::LitParams& lp = *out;
    const Layout in(fvf & 0xFFFF);
    const D3DMATRIX wv = Mul(d->world, d->view);
    const D3DMATRIX M = Mul(Mul(wv, d->proj), d->map.mclip);
    lp = {};
    const float(*Mm)[4] = reinterpret_cast<const float(*)[4]>(&M._11);  // (rows)
    const float(*Wv)[4] = reinterpret_cast<const float(*)[4]>(&wv._11);
    // XP's clip volume, x and y 0 to w, made D3D9's: -w to w.
    for (int r = 0; r < 4; r++) {
        lp.toClip[r * 4 + 0] = 2.0f * Mm[r][0] - Mm[r][3];
        lp.toClip[r * 4 + 1] = 2.0f * Mm[r][1] - Mm[r][3];
        lp.toClip[r * 4 + 2] = Mm[r][2];
        lp.toClip[r * 4 + 3] = Mm[r][3];
    }
    lp.rect[0] = d->map.X, lp.rect[1] = d->map.Y, lp.rect[2] = d->map.W, lp.rect[3] = d->map.H;
    auto set = [&](int reg, float a, float b, float c, float e) {
        float* f = lp.c[reg - 4];
        f[0] = a, f[1] = b, f[2] = c, f[3] = e;
    };
    for (int r = 0; r < 4; r++) set(4 + r, Wv[r][0], Wv[r][1], Wv[r][2], Wv[r][3]);
    for (int r = 0; r < 3; r++) set(8 + r, Wv[r][0], Wv[r][1], Wv[r][2], 0);
    const D3DMATERIAL& mat = d->curMat;
    const bool spec = light && d->rs[29] == TRUE && mat.dvPower > 0.001f;
    set(11, mat.dvPower, 0, 0, 0);
    // COLORVERTEX: the vertex's diffuse and specular for the material's (B §2.3).
    const bool cvD = d->ls.colorVertex && in.diffuse >= 0, cvS = d->ls.colorVertex && in.specular >= 0;
    set(12, 0, cvD ? 1.0f : 0.0f, 0, 0);
    set(13, 0, 0, 0, 0);
    set(14, 0, 0, cvS ? 1.0f : 0.0f, 0);
    set(15, 0, 0, 0, 0);
    const float kD = cvD ? 0.0f : 1.0f, kS = cvS ? 0.0f : 1.0f;
    set(16, mat.diffuse.r * kD, mat.diffuse.g * kD, mat.diffuse.b * kD, mat.diffuse.a * kD);
    set(17, mat.ambient.r, mat.ambient.g, mat.ambient.b, mat.ambient.a);
    set(18, mat.specular.r * kS, mat.specular.g * kS, mat.specular.b * kS, mat.specular.a * kS);
    set(19, mat.emissive.r, mat.emissive.g, mat.emissive.b, mat.emissive.a);
    const Color amb = FromArgb(d->ls.ambient);
    set(20, amb.r, amb.g, amb.b, 0);
    const bool fog = d->rs[28] == TRUE && d->ls.fogMode != D3DFOG_NONE;
    const DWORD fm = d->ls.fogMode;
    const float fs = F(d->ls.fogStart), fe = F(d->ls.fogEnd);
    set(22, fs, fe, F(d->ls.fogDensity), fe != fs ? 1.0f / (fe - fs) : 1e30f);  // (start = end: a step, lit.vsa)
    BOOL* b = lp.b;
    b[0] = light, b[1] = spec, b[2] = TRUE, b[3] = FALSE, b[4] = TRUE;  // the normal's length kept, the eye local
    b[5] = fog, b[6] = fm == D3DFOG_LINEAR, b[7] = fm == D3DFOG_EXP, b[8] = fm == D3DFOG_EXP2, b[9] = d->rs[48] == TRUE;
    b[10] = in.diffuse >= 0, b[11] = in.specular >= 0, b[12] = FALSE, b[13] = FALSE;  // (specular alpha 0; b13 any spot light, below)
    UINT nl = 0;
    if (light) {
        const std::vector<LightC>& lights = CachedLights(d);
        const Vec3 origin = {wv._41, wv._42, wv._43};
        for (const LightC& l : lights) {
            const bool directional = l.type == D3DLIGHT_DIRECTIONAL || l.type == D3DLIGHT_PARALLELPOINT;
            if (!directional && l.type != D3DLIGHT_POINT && l.type != D3DLIGHT_SPOT) continue;  // no lighting function
            if (nl == kLitMaxLights) return false;
            Vec3 Lc = {0, 0, 0};
            if (l.type == D3DLIGHT_DIRECTIONAL) Lc = {-l.dir.x, -l.dir.y, -l.dir.z};
            else if (l.type == D3DLIGHT_PARALLELPOINT) Lc = Norm(Sub(l.pos, origin));  // toward the model's origin
            const bool spot = l.type == D3DLIGHT_SPOT;
            if (spot) b[13] = TRUE;
            const float sc = l.noSpec ? 0.0f : 1.0f, wd = directional ? 1.0f : 0.0f;
            const float w6 = !directional && l.v2 ? 1.0f : 0.0f, w5 = !directional && !l.v2 ? 1.0f : 0.0f;
            const float row[8][4] = {{l.color.r, l.color.g, l.color.b, wd},
                                     {l.pos.x, l.pos.y, l.pos.z, l.range},
                                     {Lc.x, Lc.y, Lc.z, w6},
                                     {l.dir.x, l.dir.y, l.dir.z, l.v2 ? 1.0f : 0.0f},
                                     {l.a0, l.a1, l.a2, l.range > 0 ? 1.0f / l.range : 0.0f},
                                     {spot ? l.cosTheta : -2.0f, spot ? l.cosPhi : -2.0f, l.k, l.falloff},
                                     {l.color.r * sc, l.color.g * sc, l.color.b * sc, l.range2},
                                     {0, 0, 0, w5}};
            memcpy(&L[nl * 8], row, sizeof row);
            nl++;
        }
    }
    lp.lights = L;
    lp.nLights = nl;
    return true;
}

bool GpuMeshDraw(Device* d, const GpuContext::DrawCall& c, bool light) {
    static float L[kLitMaxLights * 8][4];  // (g_lock held)
    GpuContext::LitParams lp;
    if (!GpuLitParams(d, c.fvf, light, &lp, L)) return false;
    d->ctx.SetFogProjection(&d->proj._11);
    const D3DMATRIX pm = Mul(d->proj, d->map.mclip);
    d->ctx.SetWProj(&pm._11);
    return d->ctx.DrawLit(lp, c);
}

}  // namespace d6
}  // namespace dd2d9
