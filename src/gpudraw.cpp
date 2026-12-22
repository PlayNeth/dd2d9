// The Direct3D 9 side of a Direct3D 7 device: its draws (see gpures.h, gpuint.h).
#include "gpuint.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <emmintrin.h>

namespace dd2d9 {

GpuVb* NewGpuVb(Gpu& gpu) { return NewOwner<GpuVb>(gpu); }

void DropGpuVb(GpuVb* v) {
    if (!v) return;
    if (v->gpu) {
        GpuGuard l(*v->gpu);
        v->ReleaseGpuResources();
        v->gpu->RemoveOwner(v);
    }
    delete v;
}

namespace {

IDirect3DVertexBuffer9* EnsureGpuVb(Gpu& gpu, IDirect3DDevice9* d, GpuVb* v, const void* mem, UINT bytes) {
    if (!v || v->failed || !v->gpu || v->gpu != &gpu || !bytes) return nullptr;
    if (v->buf && v->bytes == bytes) return v->buf;
    if (v->buf) {
        if (gpu.lastVb == v->buf) gpu.lastVbEpoch = -1;
        v->buf->Release();
    }
    v->buf = nullptr;
    v->bytes = 0;
    if (FAILED(d->CreateVertexBuffer(bytes, D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &v->buf, nullptr)) &&
        FAILED(d->CreateVertexBuffer(bytes, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &v->buf, nullptr))) {
        v->buf = nullptr;
        v->failed = true;
        return nullptr;
    }
    void* dst = nullptr;
    if (FAILED(v->buf->Lock(0, bytes, &dst, 0))) {
        v->buf->Release();
        v->buf = nullptr;
        v->failed = true;
        return nullptr;
    }
    memcpy(dst, mem, bytes);
    v->buf->Unlock();
    v->bytes = bytes;
    return v->buf;
}

inline void BindStream0(Gpu& gpu, IDirect3DDevice9* dev, IDirect3DVertexBuffer9* vb, UINT stride) {
    if (gpu.lastVb != vb || gpu.lastVbStride != stride || gpu.lastVbEpoch != g_deviceStateEpoch) {
        dev->SetStreamSource(0, vb, 0, stride);
        gpu.lastVb = vb;
        gpu.lastVbStride = stride;
        gpu.lastVbEpoch = g_deviceStateEpoch;
    }
}

inline void BindIndices(Gpu& gpu, IDirect3DDevice9* dev, IDirect3DIndexBuffer9* ib) {
    if (gpu.lastIb != ib || gpu.lastIbEpoch != g_deviceStateEpoch) {
        dev->SetIndices(ib);
        gpu.lastIb = ib;
        gpu.lastIbEpoch = g_deviceStateEpoch;
    }
}

bool UploadDynIb(Gpu& gpu, IDirect3DDevice9* dev, IDirect3DIndexBuffer9** dynIb, UINT* ibCap, UINT* ibPos,
                 const WORD* idx, UINT count, UINT* outStart) {
    if (!count || count > (1u << 24)) return false;
    if (!*dynIb || *ibCap < count) {
        if (*dynIb) {
            if (gpu.lastIb == *dynIb) gpu.lastIbEpoch = -1;
            (*dynIb)->Release();
        }
        *dynIb = nullptr;
        *ibCap = *ibPos = 0;
        const UINT want[2] = {std::max<UINT>(262144u, count), 65536u};
        for (int i = 0; i < 2; i++) {
            const UINT cap = want[i];
            if (cap < count || (i > 0 && cap >= want[i - 1])) continue;
            if (SUCCEEDED(dev->CreateIndexBuffer(cap * 2, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, D3DFMT_INDEX16,
                                                 D3DPOOL_DEFAULT, dynIb, nullptr))) {
                *ibCap = cap;
                break;
            }
            *dynIb = nullptr;
        }
        if (!*dynIb) return false;
    }
    DWORD fl = D3DLOCK_NOOVERWRITE;
    if (*ibPos + count > *ibCap) {
        *ibPos = 0;
        fl = D3DLOCK_DISCARD;
    }
    void* dst = nullptr;
    if (FAILED((*dynIb)->Lock(*ibPos * 2, count * 2, &dst, fl))) return false;
    memcpy(dst, idx, count * 2);
    (*dynIb)->Unlock();
    *outStart = *ibPos;
    *ibPos += count;
    return true;
}

}  // namespace

// One pass over transformed vertices (x, y, z, rhw first; stride 16 or more): four at a time,
// transposed so that each lane is a vertex (x, y, z and rhw a vector each), then the ones
// left one by one. minps and maxps with the vertex first give std::min's and std::max's
// answers (NaN included), so the loops this replaces decide the same (a zero's sign aside,
// which no use of x0..y1 sees); vertex 0 isn't compared with itself for `flat` (a NaN z or
// rhw there keeps a one-vertex draw flat, as before). Twice as fast as a vertex a vector.
struct TlScan {
    float x0, y0, x1, y1;  // x and y from lowest to highest
    bool flat;             // every vertex at vertex 0's z and rhw
    bool zOut;             // a z below 0 or above 1
    bool badRhw;           // an rhw that isn't a positive normal number (0, negative, a denormal, NaN, infinite)
    float minRhw, maxRhw;  // the others' (0: none)
};
static TlScan ScanTl(const uint8_t* src, UINT stride, UINT n) {
    if (!n) return TlScan{};
    const float* f0 = reinterpret_cast<const float*>(src);
    const __m128 zero = _mm_setzero_ps(), one = _mm_set1_ps(1.0f), inf = _mm_set1_ps(INFINITY), all = _mm_cmpeq_ps(zero, zero);
    const __m128 normMin = _mm_set1_ps(FLT_MIN), normMax = _mm_set1_ps(FLT_MAX);
    const __m128 x0 = _mm_set1_ps(f0[0]), y0 = _mm_set1_ps(f0[1]), z0 = _mm_set1_ps(f0[2]), w0 = _mm_set1_ps(f0[3]);
    __m128 xlo = x0, xhi = x0, ylo = y0, yhi = y0, eq = all, out = zero, bad = zero, gMin = inf, gMax = zero;
    UINT i = 0;
    for (; i + 4 <= n; i += 4) {
        __m128 x = _mm_loadu_ps(reinterpret_cast<const float*>(src + size_t(i) * stride));
        __m128 y = _mm_loadu_ps(reinterpret_cast<const float*>(src + size_t(i + 1) * stride));
        __m128 z = _mm_loadu_ps(reinterpret_cast<const float*>(src + size_t(i + 2) * stride));
        __m128 w = _mm_loadu_ps(reinterpret_cast<const float*>(src + size_t(i + 3) * stride));
        _MM_TRANSPOSE4_PS(x, y, z, w);
        xlo = _mm_min_ps(x, xlo), xhi = _mm_max_ps(x, xhi);
        ylo = _mm_min_ps(y, ylo), yhi = _mm_max_ps(y, yhi);
        __m128 same = _mm_and_ps(_mm_cmpeq_ps(z, z0), _mm_cmpeq_ps(w, w0));
        if (!i) same = _mm_or_ps(same, _mm_castsi128_ps(_mm_setr_epi32(-1, 0, 0, 0)));  // (vertex 0 itself: not compared)
        eq = _mm_and_ps(eq, same);
        out = _mm_or_ps(out, _mm_or_ps(_mm_cmplt_ps(z, zero), _mm_cmpgt_ps(z, one)));
        const __m128 good = _mm_and_ps(_mm_cmpge_ps(w, normMin), _mm_cmple_ps(w, normMax));
        bad = _mm_or_ps(bad, _mm_andnot_ps(good, all));
        gMin = _mm_min_ps(_mm_or_ps(_mm_and_ps(good, w), _mm_andnot_ps(good, inf)), gMin);
        gMax = _mm_max_ps(_mm_and_ps(good, w), gMax);
    }
    // The lanes together (lane 0's first), then the vertices left, one by one.
    auto fold = [](__m128 a, bool mn) {
        alignas(16) float t[4];
        _mm_store_ps(t, a);
        __m128 r = _mm_set_ss(t[0]);
        for (int k = 1; k < 4; k++) r = mn ? _mm_min_ss(_mm_set_ss(t[k]), r) : _mm_max_ss(_mm_set_ss(t[k]), r);
        return r;
    };
    __m128 lo = _mm_unpacklo_ps(fold(xlo, true), fold(ylo, true)), hi = _mm_unpacklo_ps(fold(xhi, false), fold(yhi, false));
    bool flat = _mm_movemask_ps(eq) == 0xF, zOut = _mm_movemask_ps(out) != 0, badRhw = _mm_movemask_ps(bad) != 0;
    __m128 mnv = fold(gMin, true), mxv = fold(gMax, false);
    for (; i < n; i++) {
        const __m128 v = _mm_loadu_ps(reinterpret_cast<const float*>(src + size_t(i) * stride));
        lo = _mm_min_ps(v, lo), hi = _mm_max_ps(v, hi);
        const __m128 zw = _mm_movehl_ps(v, v);  // z, rhw
        const float z = _mm_cvtss_f32(zw), w = _mm_cvtss_f32(_mm_shuffle_ps(zw, zw, 1));
        if (i) flat = flat && f0[2] == z && f0[3] == w;  // (vertex 0 itself: not compared)
        zOut = zOut || z < 0.0f || z > 1.0f;
        const bool good = w >= FLT_MIN && w <= FLT_MAX;
        badRhw = badRhw || !good;
        mnv = _mm_min_ss(_mm_set_ss(good ? w : INFINITY), mnv);
        mxv = _mm_max_ss(_mm_set_ss(good ? w : 0.0f), mxv);
    }
    alignas(16) float l[4], h[4];
    _mm_store_ps(l, lo), _mm_store_ps(h, hi);
    TlScan r;
    r.x0 = l[0], r.y0 = l[1], r.x1 = h[0], r.y1 = h[1];
    r.flat = flat, r.zOut = zOut, r.badRhw = badRhw;
    const float mn = _mm_cvtss_f32(mnv);
    r.minRhw = mn == INFINITY ? 0.0f : mn;
    r.maxRhw = _mm_cvtss_f32(mxv);
    return r;
}

// Emulated W buffering: an rhw above this (a w below 1/65536) is nearer than a W buffer's
// range reaches. Such a vertex is the nearest there can be (depth 0) and doesn't set the
// scale the others' depths are taken with (GpuSurf::wScale). KOF 99 Evolution draws its low-life
// warning lines first in the frame with an rhw of 13131952 (an integer made a float, by the
// look of it): the scale it set left every depth after it in that frame the same, and the
// picture flickered with the warning's blinking.
constexpr float kWNearest = 65536.0f;

// The scale emulated W buffering takes depth with once a draw whose nearest held rhw is `rhw`
// comes, from scale `s`: shrunk to hold it (at depth 0.5, room for nearer ones after), but
// only while nothing has been drawn into the depth buffer with `s` since it was cleared
// (`written`: a whole Clear or depth fill). Shrunk after, the depths already there would no
// longer compare with the new ones: a player's Unreal Tournament trace had its weapon, drawn
// after a depth clear with part of it nearer than w 1, then its HUD at w 1. The scale shrank
// in the middle of the weapon, whose parts drawn before then came out in front of the nearer
// ones drawn after, and in front of the HUD and its text. Nearer than the scale holds is the
// nearest there is (depth 0), as at a W buffer's near end, and what is drawn there later at
// the same depth comes in front (LESSEQUAL). (With a projection the near end is its near
// plane instead: wNearEnd in Draw.)
static float WScaleAfter(float s, float rhw, bool written) { return !written && rhw * s > 1.0f ? 0.5f / rhw : s; }

// The largest rhw of `n` transformed vertices that emulated W buffering's scale has to hold
// (0: none), given the largest valid one of all (TlScan::maxRhw).
static float WScaleRhw(const uint8_t* src, UINT stride, UINT n, float maxRhw) {
    if (maxRhw <= kWNearest) return maxRhw;  // (nearly always)
    float held = 0.0f;
    for (UINT i = 0; i < n; i++) {
        float rhw;
        memcpy(&rhw, src + size_t(i) * stride + 12, sizeof(rhw));
        if (rhw >= FLT_MIN && rhw <= kWNearest) held = std::max(held, rhw);
    }
    return held;
}

// Transformed vertices past depth 0 to 1 with the depth test on: the hardware of the era
// drew them whole, their depth clamped pixel by pixel, and so does a Direct3D 9 with
// D3DRS_CLIPPING off on most drivers. DXVK clips depth whatever D3DRS_CLIPPING says, and
// such a triangle is cut where its depth passes 0 or 1 (Wine's own Direct3D cut d3d7test's
// too, though its CLIPPING is off). So dd2d9 cuts them itself: each triangle
// (line) is split where its depth, which runs straight across the screen, passes 0 and 1,
// and the parts beyond get depth 0 or 1. Every pixel then has the depth it had clamped, and
// the pieces keep the triangle's colours and texture coordinates (taken across the cut as
// the GPU interpolates them, with the rhw).
namespace zsplit {

// What each 4-byte word of a vertex is: interpolated as a float, as 4 colour bytes, or kept
// from one end (past what the FVF says).
enum Kind : uint8_t { kFloat, kColor, kKeep };

struct Cutter {
    UINT stride;
    Kind kinds[64];
    std::vector<uint8_t> out;   // the triangle (line) list made
    std::vector<uint8_t> pool;  // vertices made along the way

    void Layout(DWORD fvf) {
        UINT colorAt = 16 + ((fvf & D3DFVF_NORMAL) ? 12 : 0) + ((fvf & D3DFVF_PSIZE) ? 4 : 0);
        UINT end = colorAt + ((fvf & D3DFVF_DIFFUSE) ? 4 : 0) + ((fvf & D3DFVF_SPECULAR) ? 4 : 0);  // (then texture coordinates)
        const UINT tex = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
        for (UINT i = 0; i < tex && i < 8; i++) {
            static const UINT kSize[4] = {8, 12, 16, 4};  // (D3DFVF_TEXCOORDSIZE: 2, 3, 4, 1 floats)
            end += kSize[(fvf >> (16 + 2 * i)) & 3];
        }
        const UINT colorEnd = colorAt + ((fvf & D3DFVF_DIFFUSE) ? 4 : 0) + ((fvf & D3DFVF_SPECULAR) ? 4 : 0);
        for (UINT w = 0; w < 64; w++) {
            const UINT at = w * 4;
            kinds[w] = at >= end ? kKeep : at >= colorAt && at < colorEnd ? kColor : kFloat;
        }
    }
    static float Z(const uint8_t* v) {
        float z;
        memcpy(&z, v + 8, 4);
        return z;
    }
    static void SetZ(uint8_t* v, float z) { memcpy(v + 8, &z, 4); }
    uint8_t* At(size_t k) { return pool.data() + k * stride; }
    size_t Add(const uint8_t* v) {
        const size_t k = pool.size() / stride;
        pool.insert(pool.end(), v, v + stride);
        return k;
    }
    // The vertex between `a` and `b` where the depth is `bound` (strictly between theirs):
    // always taken from the nearer one, so an edge two triangles share is cut at the same
    // point for both, whichever way round they have it.
    size_t Cut(size_t ia, size_t ib, float bound) {
        if (Z(At(ia)) > Z(At(ib))) std::swap(ia, ib);
        const size_t k = pool.size() / stride;
        pool.resize(pool.size() + stride);
        const uint8_t *a = At(ia), *b = At(ib);
        uint8_t* v = At(k);
        float fa[4], fb[4];
        memcpy(fa, a, 16);
        memcpy(fb, b, 16);
        // (Within the edge whatever the depths: with a NaN one, at the nearer end.)
        float t = (bound - fa[2]) / (fb[2] - fa[2]);
        t = t > 0.0f ? std::min(t, 1.0f) : 0.0f;
        const float o[4] = {fa[0] + (fb[0] - fa[0]) * t, fa[1] + (fb[1] - fa[1]) * t, bound, fa[3] + (fb[3] - fa[3]) * t};
        memcpy(v, o, 16);
        // The rest weighed by rhw, as the GPU interpolates them (straight, without a usable one).
        double wa = double(fa[3]) * (1.0 - t), wb = double(fb[3]) * t, sum = wa + wb;
        if (!(sum > 0.0) || !std::isfinite(sum)) wa = 1.0 - t, wb = t, sum = 1.0;
        for (UINT w = 4; w * 4 + 4 <= stride; w++) {
            const UINT at = w * 4;
            const Kind kind = w < 64 ? kinds[w] : kKeep;
            if (kind == kFloat) {
                float x, y;
                memcpy(&x, a + at, 4);
                memcpy(&y, b + at, 4);
                const float r = float((x * wa + y * wb) / sum);
                memcpy(v + at, &r, 4);
            } else if (kind == kColor) {
                for (int c = 0; c < 4; c++)
                    v[at + c] = uint8_t(std::clamp(std::lround((a[at + c] * wa + b[at + c] * wb) / sum), 0L, 255L));
            } else {
                memcpy(v + at, a + at, 4);
            }
        }
        for (UINT at = stride & ~3u; at < stride; at++) v[at] = a[at];
        return k;
    }
    void Emit(size_t k) {
        const uint8_t* v = At(k);
        out.insert(out.end(), v, v + stride);
    }
    // A convex polygon split where its depth passes `bound`: the part on the near side of it
    // (below: depth under `bound`, else over it) and the rest.
    void Split(const size_t* poly, int n, float bound, bool keepBelow, size_t* in, int* nIn, size_t* rest, int* nRest) {
        *nIn = *nRest = 0;
        for (int i = 0; i < n; i++) {
            const size_t c = poly[i], d = poly[(i + 1) % n];
            const float zc = Z(At(c)), zd = Z(At(d));
            const bool cIn = keepBelow ? !(zc > bound) : !(zc < bound);
            const bool dIn = keepBelow ? !(zd > bound) : !(zd < bound);
            if (cIn) in[(*nIn)++] = c;
            else rest[(*nRest)++] = c;
            if (cIn != dIn) {
                const size_t x = Cut(c, d, bound);
                in[(*nIn)++] = x;
                rest[(*nRest)++] = x;
            }
        }
    }
    // The polygon as a fan of triangles, every vertex at depth `z` (or as it is: NaN).
    void Fan(const size_t* poly, int n, float z) {
        for (int i = 1; i + 1 < n; i++) {
            const size_t tri[3] = {poly[0], poly[i], poly[i + 1]};
            for (size_t k : tri) {
                Emit(k);
                if (!std::isnan(z)) SetZ(out.data() + out.size() - stride, z);
            }
        }
    }
    void Triangle(const uint8_t* a, const uint8_t* b, const uint8_t* c) {
        const float za = Z(a), zb = Z(b), zc = Z(c);
        const auto inside = [](float z) { return !(z < 0.0f) && !(z > 1.0f); };  // (NaN: as it is)
        if (inside(za) && inside(zb) && inside(zc)) {
            out.insert(out.end(), a, a + stride);
            out.insert(out.end(), b, b + stride);
            out.insert(out.end(), c, c + stride);
            return;
        }
        pool.clear();
        const size_t tri[3] = {Add(a), Add(b), Add(c)};
        size_t below[8], over[8], mid[8], under[8];
        int nBelow, nOver, nMid, nUnder;
        Split(tri, 3, 1.0f, true, below, &nBelow, over, &nOver);
        Split(below, nBelow, 0.0f, false, mid, &nMid, under, &nUnder);
        Fan(mid, nMid, NAN);
        Fan(over, nOver, 1.0f);
        Fan(under, nUnder, 0.0f);
    }
    void Line(const uint8_t* a, const uint8_t* b) {
        pool.clear();
        size_t pts[4] = {Add(a), 0, 0, 0};
        int n = 1;
        // The cuts in order from `a`: 0 and 1, where the line passes them.
        const float za = Z(a), zb = Z(b);
        float bounds[2] = {0.0f, 1.0f};
        if (za > zb) std::swap(bounds[0], bounds[1]);
        const size_t ib = Add(b);
        for (float bound : bounds)
            if ((za < bound && zb > bound) || (za > bound && zb < bound)) pts[n++] = Cut(0, ib, bound);
        pts[n++] = ib;
        for (int i = 0; i + 1 < n; i++) {
            const float mz = (Z(At(pts[i])) + Z(At(pts[i + 1]))) * 0.5f;  // (which side the piece is on)
            const float z = mz > 1.0f ? 1.0f : mz < 0.0f ? 0.0f : NAN;
            for (size_t k : {pts[i], pts[i + 1]}) {
                Emit(k);
                if (!std::isnan(z)) SetZ(out.data() + out.size() - stride, z);
            }
        }
    }
};

}  // namespace zsplit

// resolution=: lines of transformed vertices, a pixel of the larger image wide by themselves, as
// wide as the game's: each a quad over the pixels it had there (from its first to short of its
// last, a pixel high or, steeper, wide). Not culled nor in wireframe, as lines aren't.
void GpuContext::Impl::ThickLines(GpuContext& ctx, bool strip, DWORD fvf, const uint8_t* verts, UINT stride, UINT vertexCount,
                                  const WORD* indices, UINT indexCount, UINT primCount, bool zEnabled) {
    std::vector<uint8_t> quads;
    const UINT count = indices ? indexCount : vertexCount;
    for (UINT i = 0; i < primCount; i++) {
        const UINT a = strip ? i : 2 * i, b = a + 1;
        if (b >= count) break;
        const UINT ia = indices ? indices[a] : a, ib = indices ? indices[b] : b;
        if (ia >= vertexCount || ib >= vertexCount) continue;
        const uint8_t *va = verts + size_t(ia) * stride, *vb = verts + size_t(ib) * stride;
        float pa[2], pb[2];
        memcpy(pa, va, 8);
        memcpy(pb, vb, 8);
        const int along = std::fabs(pb[0] - pa[0]) >= std::fabs(pb[1] - pa[1]) ? 0 : 1, across = 1 - along;
        if (pb[along] < pa[along]) pa[along] += 1.0f, pb[along] += 1.0f;  // (the last pixel's far side)
        const size_t at = quads.size();
        quads.resize(at + size_t(stride) * 6);
        const uint8_t* const from[6] = {va, vb, va, va, vb, vb};
        static const float kOut[6] = {0, 0, 1, 1, 0, 1};
        for (int c = 0; c < 6; c++) {
            uint8_t* const o = quads.data() + at + size_t(c) * stride;
            memcpy(o, from[c], stride);
            float q[2] = {from[c] == va ? pa[0] : pb[0], from[c] == va ? pa[1] : pb[1]};
            q[across] += kOut[c];
            memcpy(o, q, 8);
        }
    }
    const UINT n = UINT(quads.size() / stride);
    if (!n) return;
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    ctx.Draw(D3DPT_TRIANGLELIST, fvf, quads.data(), stride, n, nullptr, 0, n / 3, zEnabled);
    dev->SetRenderState(D3DRS_CULLMODE, rsMirror[D3DRS_CULLMODE]);
    dev->SetRenderState(D3DRS_FILLMODE, rsMirror[D3DRS_FILLMODE]);
}

void GpuContext::Draw(DWORD primType, DWORD fvf, const void* verts, UINT stride, UINT vertexCount,
                      const WORD* indices, UINT indexCount, UINT primCount, bool zEnabled, const DrawSeg* segs,
                      UINT segCount, const VbRef* vb) {
    Impl& p = *p_;
    if (!p.dev || !primCount || !verts || !vertexCount) return;
    if (segCount < 2) segs = nullptr, segCount = 0;
    // overlaybias: whether this draw is an overlay (below), its depth pulled forward and not
    // written; and whether it writes depth at all.
    const auto overlayPass = [&] { return p.OverlayPass(zEnabled); };
    const auto writesDepth = [&] { return zEnabled && p.z && p.zWrite && !overlayPass(); };
    // Several draws (segs), one by one: as each would have been drawn on its own.
    auto drawEach = [&] {
        std::vector<WORD> own;
        for (UINT k = 0; k < segCount; k++) {
            const DrawSeg& g = segs[k];
            if (g.indexed) {
                own.assign(indices + g.firstIndex, indices + g.firstIndex + g.indexCount);
                for (WORD& i : own) i = WORD(i - g.firstVertex);
            }
            Draw(primType, fvf, static_cast<const uint8_t*>(verts) + size_t(g.firstVertex) * stride, stride,
                 g.vertexCount, g.indexed ? own.data() : nullptr, g.indexed ? g.indexCount : 0, g.primCount, zEnabled);
        }
    };
    // antialias2d=off: a 2D draw (a HUD, a menu, text) skips antialiasing: drawn into the
    // resolved image after the 3D so far, pixel for pixel, its edges as the game drew them
    // (multisampled, a HUD's edges came out soft). 2D: transformed vertices at one depth
    // and one rhw (screen-aligned, no perspective: a sky dome has it), the depth test off,
    // or passing always (ALWAYS) without writing depth: `surf` has no Z buffer, and a 2D
    // draw that writes depth hides what is drawn behind it later (NFS Porsche Unleashed's
    // menu labels, written so, were covered by the translucent buttons drawn after: dim).
    // The next 3D draw copies the part drawn (msDirty) into the multisampled image first,
    // as for the CPU's drawing.
    RECT flatRect = {};
    p.flat2d = false;
    const bool tl = (fvf & 0x0E) == 0x04 && stride >= 16;
    const bool lines = primType == D3DPT_LINELIST || primType == D3DPT_LINESTRIP;
    if (tl && lines && p.gpu.drawScale > 1 && p.rt && !p.rt->buf->fmt.pal8) {
        if (segs) return drawEach();
        return p.ThickLines(*this, primType == D3DPT_LINESTRIP, fvf, static_cast<const uint8_t*>(verts), stride, vertexCount,
                            indices, indexCount, primCount, zEnabled);
    }
    // Emulated W buffering: untransformed vertices take their depth from the projection
    // matrix, and once the game has drawn some, so do its transformed ones (their w put
    // through the same projection: one order for both, as in a W buffer). A game that only
    // draws transformed vertices, asked for W buffering and set a perspective projection gets
    // depth 1 - near/w (wNearEnd): the projection's near plane is the W buffer's near end, as
    // Direct3D gave the driver (its W range came from that matrix), and what is nearer is the
    // nearest there is. Unreal Tournament draws its HUD at w 1 after its weapon, part of which
    // is nearer than that, and the HUD is in front. Otherwise the scale is found from the
    // vertices (GpuSurf::wScale, WScaleAfter).
    if (p.wEmulate && !tl) p.wMixed = true;
    const bool wRange = p.wEmulate && p.wMixed && p.wProj;
    // (One depth buffer can see more than one of these in a frame: wbuffer=force with Z
    // buffered draws among W buffered ones, or the game's first untransformed draw. Rare;
    // the projection changing mid-frame changes the range as Direct3D's did.)
    const bool wNearEnd = p.wEmulate && !wRange && p.wAsked && p.wProj;
    const bool wScaled = p.wEmulate && !wRange && !wNearEnd;
    if (wNearEnd) {
        static bool logged;
        if (!logged) {
            logged = true;
            DD2D9_LOG("Direct3D: emulated W buffering from the projection's near plane, w %g", p.wNear);
        }
    }
    // The vertices the draw uses, scanned. Their range first (several draws: each one's,
    // each vertex once; between their ranges may lie vertices none of them uses), which is
    // quick. With indices, the range may hold vertices they don't name, and those may hold
    // anything: NFS Porsche Unleashed draws its sky 2 and 30 triangles at a time from a
    // buffer of 100 vertices whose first, behind the eye, has a negative rhw. Taken for one
    // of the draw's own, it had the whole draw's rhw flattened to 1 (bad rhw, below): the
    // depth table fog is taken from was lost there, and the sky came out in wedges without
    // its haze. So where the range shows something that changes how the draw is made (a
    // bad rhw, a depth outside 0 to 1, rhw far apart or nearer than a W buffer reaches, or
    // emulated W buffering's scale to take), the vertices the indices name are scanned
    // instead, alone (those of a draw without indices with them). Everything else from the
    // range can only leave a 2D draw found 3D, as before. (1.11.6 scanned them alone always:
    // a copy for every index, which doubled the CPU's time in an indexed transformed draw.)
    static std::vector<std::pair<UINT, UINT>> spans;  // (every caller holds g_lock)
    static std::vector<float> usedTl;                 // the used vertices' x, y, z and rhw
    const auto* const base = static_cast<const uint8_t*>(verts);
    const auto gatherUsed = [&](std::vector<float>& to, UINT firstIndex, UINT n) {
        for (UINT i = firstIndex; i < firstIndex + n; i++) {
            if (indices[i] >= vertexCount) continue;  // (the callers made such indices 0)
            const size_t at = to.size();
            to.resize(at + 4);
            memcpy(&to[at], base + size_t(indices[i]) * stride, 16);
        }
    };
    const auto scanOf = [](const std::vector<float>& v) {
        return ScanTl(reinterpret_cast<const uint8_t*>(v.data()), 16, UINT(v.size() / 4));
    };
    bool gathered = false;  // the scan is of usedTl
    TlScan scan{};
    bool anyIndexed = !segs && indices;
    if (tl && !segs) {
        scan = ScanTl(base, stride, vertexCount);
    } else if (tl) {
        spans.clear();
        for (UINT k = 0; k < segCount; k++) {
            spans.emplace_back(segs[k].firstVertex, segs[k].firstVertex + segs[k].vertexCount);
            anyIndexed |= segs[k].indexed;
        }
        std::sort(spans.begin(), spans.end());
        bool firstSpan = true;
        for (size_t k = 0; k < spans.size();) {
            UINT a = spans[k].first, b = spans[k].second;
            for (k++; k < spans.size() && spans[k].first <= b; k++) b = std::max(b, spans[k].second);
            const TlScan t = ScanTl(base + size_t(a) * stride, stride, b - a);
            if (firstSpan) {
                scan = t;
            } else {
                scan.zOut |= t.zOut;
                scan.badRhw |= t.badRhw;
                scan.minRhw = scan.minRhw == 0.0f ? t.minRhw : t.minRhw == 0.0f ? scan.minRhw : std::min(scan.minRhw, t.minRhw);
                scan.maxRhw = std::max(scan.maxRhw, t.maxRhw);
            }
            firstSpan = false;
        }
        scan.flat = false;  // (2D: decided draw by draw below)
    }
    if (tl && anyIndexed &&
        (scan.badRhw || scan.zOut || scan.maxRhw > scan.minRhw * 10000.0f || scan.maxRhw > kWNearest || p.wEmulate)) {
        usedTl.clear();
        if (!segs) gatherUsed(usedTl, 0, indexCount);
        for (UINT k = 0; segs && k < segCount; k++) {
            if (segs[k].indexed) {
                gatherUsed(usedTl, segs[k].firstIndex, segs[k].indexCount);
                continue;
            }
            for (UINT v = segs[k].firstVertex; v < segs[k].firstVertex + segs[k].vertexCount && v < vertexCount; v++) {
                const size_t at = usedTl.size();
                usedTl.resize(at + 4);
                memcpy(&usedTl[at], base + size_t(v) * stride, 16);
            }
        }
        scan = scanOf(usedTl);
        if (segs) scan.flat = false;
        gathered = true;
    }
    const bool depthNeither = !zEnabled || !p.z || (p.rsMirror[D3DRS_ZFUNC] == D3DCMP_ALWAYS && !p.zWrite);
    const bool flatTest = !g_config.aa2d && tl && depthNeither && p.rsMirror[D3DRS_STENCILENABLE] != TRUE && p.rt &&
                          p.rt->buf->gpu && p.rt->buf->gpu->ms && p.rt->buf->gpu->k == 1;  // (no depth-stencil with `surf`)
    // Several draws: each one's own scan, for what's decided from it below.
    static std::vector<TlScan> segScan;  // (every caller holds g_lock)
    if (segs) {
        if (!tl || scan.badRhw) return drawEach();  // (DrawPVerts' are transformed; bad rhw: the draw's smallest valid one)
        if (zEnabled && scan.zOut && !p.wEmulate) return drawEach();  // (cut where their depth leaves 0 to 1: zsplit)
        if (flatTest || p.wEmulate) {  // (only what's decided from them below)
            static std::vector<float> own;
            segScan.resize(segCount);
            for (UINT k = 0; k < segCount; k++) {
                if (segs[k].indexed && p.wEmulate) {  // (its scale: from the vertices it uses, as above)
                    own.clear();
                    gatherUsed(own, segs[k].firstIndex, segs[k].indexCount);
                    segScan[k] = scanOf(own);
                } else {
                    segScan[k] = ScanTl(base + size_t(segs[k].firstVertex) * stride, stride, segs[k].vertexCount);
                }
                if (flatTest && segScan[k].flat) return drawEach();  // a 2D draw: drawn into `surf`
            }
        }
    }
    if (flatTest) {
        const float x0 = scan.x0, y0 = scan.y0, x1 = scan.x1, y1 = scan.y1;
        if (scan.flat && std::isfinite(x0) && std::isfinite(x1) && std::isfinite(y0) && std::isfinite(y1)) {
            const float w = float(p.rt->buf->w), h = float(p.rt->buf->h);
            flatRect = {LONG(std::clamp(std::floor(x0) - 1.0f, 0.0f, w)), LONG(std::clamp(std::floor(y0) - 1.0f, 0.0f, h)),
                        LONG(std::clamp(std::ceil(x1) + 1.0f, 0.0f, w)), LONG(std::clamp(std::ceil(y1) + 1.0f, 0.0f, h))};
            p.flat2d = true;
        }
    }
    const bool bound = p.BindTargets(false, false);
    const bool flat2d = p.flat2d;
    p.flat2d = false;
    if (!bound || p.vpEmpty) return;
    // Emulated W buffering's scale is the Z buffer's (GpuSurf::wScale): two Z buffers (a
    // second view, a render to a texture) each keep the one their depths were taken with.
    // Without a Z buffer nothing compares the depths: a scale for this draw alone.
    float ownScale = 1.0f;
    bool ownWritten = false;
    GpuSurf* const zs = p.z ? p.z->buf->gpu : nullptr;
    float& wScale = zs ? zs->wScale : ownScale;
    bool& wWritten = zs ? zs->wWritten : ownWritten;
    p.BindTextures();
    if (segs) {
        // Untextured rhw flattened (below): the whole draw's or none.
        bool apart = (scan.minRhw > 0.0f && scan.maxRhw > scan.minRhw * 10000.0f) && (!p.tex[0] || scan.minRhw == 0.0f);
        // (Vertices nearer than a W buffer reaches among them: each draw's scale on its own.)
        if (wScaled && scan.maxRhw > kWNearest) return drawEach();
        if (wScaled) {  // the W scale each would have been drawn with, the scale as one
            const bool writes = writesDepth();
            const float all = WScaleAfter(wScale, scan.maxRhw, wWritten);
            float s = wScale;
            bool written = wWritten;
            for (UINT k = 0; k < segCount && !apart; k++) {
                s = WScaleAfter(s, segScan[k].maxRhw, written);
                written = written || writes;
                apart = s != all;
            }
        }
        if (apart) return drawEach();
    }
    if (MsaaType(p.gpu, p.dev) != D3DMULTISAMPLE_NONE) {
        if (!segs) {
            p.ClampCutouts(fvf, verts, stride, vertexCount);
        } else {  // each draw's address modes for the cut-outs: the same, or one by one
            DWORD all[8][2], own[8][2];
            for (UINT k = 0; k < segCount; k++) {
                p.CutoutAddr(fvf, static_cast<const uint8_t*>(verts) + size_t(segs[k].firstVertex) * stride, stride,
                              segs[k].vertexCount, k ? own : all);
                if (k && memcmp(all, own, sizeof all) != 0) return drawEach();
            }
            p.SetAddr(all);
        }
    }
    IDirect3DVertexDeclaration9* decl = p.Decl(fvf);
    if (!decl) return;
    // The declaration this function set last (Gpu::lastDecl).
    if (decl != p.gpu.lastDecl || p.gpu.lastDeclEpoch != g_deviceStateEpoch) {
        p.dev->SetVertexDeclaration(decl);
        p.gpu.lastDecl = decl;
        p.gpu.lastDeclEpoch = g_deviceStateEpoch;
    }
    // Transformed vertices: with ZENABLE off their z can't matter, so a z outside [0, 1] is
    // clamped vertex by vertex (D3D9 may clip it); with it on, triangles and lines are cut at
    // depth 0 and 1 (zsplit) and points clamped. rhw 0 on every vertex
    // (2D drawn through Direct3D) is 1: the same picture, without DXVK's infinities.
    // alternatepixelcenter: everything half a pixel up and left, so that pixel centres fall
    // where the drivers that offered it put them (texel centres for 2D drawn 1:1, no lines at
    // texture edges): transformed vertices moved, the projection of the others too.
    // overlaybias: a pass laid on a surface already drawn is pulled forward by N 16-bit
    // depth steps (on: one) and a slope-scaled one pixel's depth change. Its depth equals
    // the surface's only to within rounding (the polygons are cut differently), which the
    // 16-bit depth buffers of the era rounded the same way, and the overlay won; with
    // today's 24 bits less-or-equal fails on half its pixels, in a fine hatch (NFS III's
    // headlights and light maps on the road). The games' depth maths was made for 16 bits,
    // whatever Z buffer they ask for now (NFS3+: 32 bits). An overlay is a pass that
    // doesn't write depth, or one that adds or multiplies (D3DRS_DESTBLEND ONE or a colour
    // factor, or SRCBLEND ZERO or DESTCOLOR): ordinary alpha blending doesn't count (NFS III
    // blends everything). Overlays that would write depth don't, meanwhile: the next light
    // laid on the same spot would fight the first's depth as the first fought the road's.
    p.DepthStates(zEnabled);
    // Transformed vertices aren't clipped: the hardware of the era clamped their depth to
    // the depth range per pixel. With clipping, D3D9 cuts triangles where their z leaves
    // [0, 1] (NFS Porsche Unleashed's sky haze, z up to 11, was cut in wedges on Intel's
    // driver); without it most drivers clamp, but not DXVK, nor Wine's own Direct3D in every
    // case: by now nothing past that range reaches it (zsplit). Their x and y stay within the
    // guard band: the game's or dd2d9's own clipper (Direct3D 3-6) sees to it.
    const DWORD clipping = (fvf & 0x0E) == 0x04 ? DWORD(FALSE) : p.gameClipping;
    if (clipping != p.clippingSet) {
        p.dev->SetRenderState(D3DRS_CLIPPING, clipping);
        p.clippingSet = clipping;
    }
    // (alternatepixelcenter, resolution=: see PixelShift.)
    const float shift = p.PixelShift() + (tl && p.k > 1 && primType == D3DPT_POINTLIST ? 0.5f : 0.0f);  // (a point's middle)
    if ((fvf & 0x0E) != 0x04 && p.projDirty) {
        D3DMATRIX m = p.proj;
        if (shift != 0.0f) {
            const float kx = float(2.0 * shift / std::max<DWORD>(p.vp.Width, 1)),
                        ky = float(-2.0 * shift / std::max<DWORD>(p.vp.Height, 1));
            for (int r = 0; r < 4; r++) {  // clip x += kx * w, clip y += ky * w
                m.m[r][0] += m.m[r][3] * kx;
                m.m[r][1] += m.m[r][3] * ky;
            }
        }
        const float* f = p.fold;
        if (f[0] != 1.0f || f[1] != 0.0f || f[2] != 1.0f || f[3] != 0.0f) {
            for (int r = 0; r < 4; r++) {  // the viewport D3D9 has (SendViewport)
                m.m[r][0] = m.m[r][0] * f[0] + m.m[r][3] * f[1];
                m.m[r][1] = m.m[r][1] * f[2] + m.m[r][3] * f[3];
            }
        }
        p.dev->SetTransform(D3DTS_PROJECTION, &m);
        p.projDirty = false;
        p.fogWSet = -1;  // (SetFogProjection's stand-in gone: table fog's depth by this one)
    }
    const void* const gameVerts = verts;  // (drawtrace: what the game gave)
    const UINT gameCount = vertexCount;
    bool cutAt01 = false;
    bool useTlVs = false;  // (gputl, below)
    float tlC[2][4] = {};
    BOOL tlB[16] = {};
    if (tl) {
        const auto* src = static_cast<const uint8_t*>(verts);
        // Bad rhw: hardware of the era interpolated colour across the screen without rhw and
        // used it for texture perspective only; Direct3D 9 weighs every attribute by it, and
        // a triangle whose rhw are all 0 comes out black (Moto Racer's menu letters:
        // untextured, rhw 0 or near it on part of the vertices). Bad: 0, negative, not a
        // number, or a denormal (the GPU takes it as 0). A draw with any bad rhw gets rhw 1 on
        // every vertex when untextured (colour linear on the screen, as then), else the bad
        // ones the draw's smallest valid rhw. An untextured draw whose rhw differ over 10000
        // times is flattened too: the smallest weigh nothing and flush to 0 as easily.
        // (Depth outside 0 to 1 with the depth test on: a point's is clamped here, a triangle
        // or a line is cut below, zsplit.)
        const bool clampZ = scan.zOut && (!zEnabled || primType == D3DPT_POINTLIST);  // (ScanTl)
        bool badRhw = scan.badRhw;
        const float minRhw = scan.minRhw, maxRhw = scan.maxRhw;
        const bool flatRhw = (badRhw || (minRhw > 0.0f && maxRhw > minRhw * 10000.0f)) && (!p.tex[0] || minRhw == 0.0f);
        badRhw = badRhw || flatRhw;
        const bool wz = p.wEmulate;
        // The scale for the whole draw at once, from its nearest valid w: shrunk vertex by
        // vertex, a triangle's corners before the nearest one got another scale than those
        // after (its depth warped); an infinite rhw (bad, above) made it 0 and every depth
        // after it 1 until the next whole clear. (Not from an rhw above kWNearest.)
        // (Not with the projection's range, wRange: that has no scale.)
        const float scaleRhw = !wScaled ? 0.0f
                               : gathered ? WScaleRhw(reinterpret_cast<const uint8_t*>(usedTl.data()), 16, UINT(usedTl.size() / 4), maxRhw)
                                          : WScaleRhw(src, stride, vertexCount, maxRhw);
        if (wScaled) {
            wScale = WScaleAfter(wScale, scaleRhw, wWritten);
            wWritten = wWritten || writesDepth();
        }
        // gputl=on: those fix-ups made by a vertex shader instead of in a copy
        // (not where the draw is cut at depth 0 and 1 below, nor with emulated W buffering's
        // depth from a bad rhw: the copy's; nor with table fog from z, whose w is not 1 here),
        // and table fog from w drawn by it even without them (TableFogDepth). With gpups, all
        // table fog: the vertex shader gives the pixel shader the depth (gpups.cpp), z too.
        const bool cutting = zEnabled && scan.zOut && !wz && primType != D3DPT_POINTLIST;
        // Fog in w's units through a projection that says z (FogPastZ, the game's own, Direct3D
        // 7): D3D9 given SetFogProjection's stand-in for w, as Direct3D 3-6's draws get it.
        if (p.rsMirror[D3DRS_FOGENABLE] == TRUE && p.FogPastZ() && (p.fogWSet < 0 || !p.ProjSaysW(&p.proj._11))) {
            static const float kIdentity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
            if (p.fogWSet < 0) SetFogProjection(kIdentity);  // (FogPastZ: w)
            p.NoteFogPastZ();  // (once for each fog mode)
        }
        const int fogDepth = p.TableFogDepth();
        const bool psFog = g_config.gpuPs && fogDepth >= 0;
        if ((clampZ || badRhw || shift != 0.0f || wz || fogDepth == 1 || psFog) && g_config.gpuTl && !cutting &&
            !(wz && scan.badRhw) && (fogDepth != 0 || psFog) && p.TlVs()) {
            useTlVs = true;
            const double sw = std::max<DWORD>(p.vpSent.Width, 1), sh = std::max<DWORD>(p.vpSent.Height, 1);
            tlC[0][0] = float(2.0 / sw);
            tlC[0][1] = float(-2.0 / sh);
            tlC[0][2] = float(-1.0 - 2.0 * p.vpSent.X / sw + 2.0 * shift / sw);
            tlC[0][3] = float(1.0 + 2.0 * p.vpSent.Y / sh - 2.0 * shift / sh);
            tlC[1][0] = minRhw;
            tlC[1][1] = wRange ? p.wDepthFar : 1.0f;
            tlC[1][2] = wRange ? p.wDepthPerRhw : wNearEnd ? -p.wNear : -wScale;
            tlC[1][3] = kWNearest;
            tlB[0] = clampZ, tlB[1] = flatRhw, tlB[2] = badRhw && !flatRhw, tlB[3] = wz, tlB[4] = wz && wScaled;
            tlB[5] = (fvf & 0x40) != 0, tlB[6] = (fvf & 0x80) != 0;
        } else if (clampZ || badRhw || shift != 0.0f || wz) {
            p.scratch.assign(src, src + size_t(vertexCount) * stride);
            for (UINT i = 0; i < vertexCount; i++) {
                float* v = reinterpret_cast<float*>(p.scratch.data() + size_t(i) * stride);
                if (clampZ) v[2] = std::clamp(v[2], 0.0f, 1.0f);
                // Emulated W buffering: depth from 1/w (rhw), which varies linearly across
                // the screen over any flat surface, as the Z buffer interpolates it: front to
                // back as a W buffer orders, and coplanar polygons agree however they are cut
                // up (the game's own z may not: NFS III's light maps fought with the road).
                // The scale keeps the nearest w seen within [0, 1], 24 bits for the rest
                // (nearer than it holds: 0, WScaleAfter).
                if (wz) {
                    const float rhw = v[3] >= FLT_MIN && std::isfinite(v[3]) ? v[3] : 0.0f;  // (bad: as far as can be)
                    // (wRange: nearer than the near plane is the nearest there can be, past
                    // the far plane the farthest, as a W buffer's range ends.)
                    if (wRange) v[2] = std::clamp(p.wDepthFar + p.wDepthPerRhw * rhw, 0.0f, 1.0f);
                    else if (wNearEnd) v[2] = std::max(0.0f, 1.0f - rhw * p.wNear);
                    else v[2] = rhw > kWNearest ? 0.0f : std::max(0.0f, 1.0f - rhw * wScale);
                }
                if (flatRhw) v[3] = 1.0f;
                else if (badRhw && (!(v[3] >= FLT_MIN) || !std::isfinite(v[3]))) v[3] = minRhw;
                if (shift != 0.0f) {
                    v[0] = (v[0] + shift) * float(p.k);
                    v[1] = (v[1] + shift) * float(p.k);
                }
            }
            verts = p.scratch.data();
        }
        if (zEnabled && scan.zOut && !wz && primType != D3DPT_POINTLIST) {
            static zsplit::Cutter cut;  // (every caller holds g_lock)
            static bool logged;
            if (!logged) {
                logged = true;
                DD2D9_LOG("Direct3D: transformed vertices past depth 0 to 1 with the depth test on: cut there, the parts "
                          "beyond drawn at depth 0 or 1 (not left to Direct3D 9, which DXVK makes clip them)");
            }
            cut.stride = stride;
            cut.Layout(fvf);
            cut.out.clear();
            const auto* from = static_cast<const uint8_t*>(verts);  // (the vertices as fixed above)
            const auto vtx = [&](UINT i) { return from + size_t(indices ? indices[i] : i) * stride; };
            const UINT count = indices ? indexCount : vertexCount;
            const bool lines = primType == D3DPT_LINELIST || primType == D3DPT_LINESTRIP;
            for (UINT k = 0; k < primCount; k++) {
                UINT a, b, c = 0;
                switch (primType) {
                case D3DPT_LINELIST: a = 2 * k, b = a + 1; break;
                case D3DPT_LINESTRIP: a = k, b = k + 1; break;
                case D3DPT_TRIANGLESTRIP: a = k + (k & 1), b = k + 1 - (k & 1), c = k + 2; break;  // (odd ones turned: same winding)
                case D3DPT_TRIANGLEFAN: a = 0, b = k + 1, c = k + 2; break;
                default: a = 3 * k, b = a + 1, c = a + 2; break;
                }
                if (std::max({a, b, c}) >= count) break;
                if (lines) cut.Line(vtx(a), vtx(b));
                else cut.Triangle(vtx(a), vtx(b), vtx(c));
            }
            verts = cut.out.data();
            vertexCount = UINT(cut.out.size() / stride);
            primType = lines ? D3DPT_LINELIST : D3DPT_TRIANGLELIST;
            primCount = vertexCount / (lines ? 2 : 3);
            indices = nullptr;
            indexCount = 0;
            cutAt01 = true;
            if (!primCount) return;
        }
    }
    if (TracingFrame()) {
        float zlo = 1e30f, zhi = -1e30f, wlo = 1e30f, whi = -1e30f;
        for (UINT i = 0; tl && i < vertexCount; i++) {
            const float* v = reinterpret_cast<const float*>(static_cast<const uint8_t*>(verts) + size_t(i) * stride);
            zlo = std::min(zlo, v[2]);
            zhi = std::max(zhi, v[2]);
            wlo = std::min(wlo, v[3]);
            whi = std::max(whi, v[3]);
        }
        // (What the game gave, in the vertices the draw uses: their depths before they were
        // clamped or cut, their x and y.)
        float gzlo = 1e30f, gzhi = -1e30f;
        const UINT used = gathered ? UINT(usedTl.size() / 4) : gameCount;
        for (UINT i = 0; tl && i < used; i++) {
            float z;
            if (gathered) z = usedTl[size_t(i) * 4 + 2];
            else memcpy(&z, static_cast<const uint8_t*>(gameVerts) + size_t(i) * stride + 8, 4);
            gzlo = std::min(gzlo, z);
            gzhi = std::max(gzhi, z);
        }
        const DWORD* rs = p.rsMirror;
        Surface* t0 = p.tex[0];
        float bias, slope;
        memcpy(&bias, &p.biasSet, 4);
        slope = p.slopeSet;
        DD2D9_LOG("drawtrace: prim %lu x%u v%u fvf 0x%lx z(en %lu wr %lu fn %lu) blend(%lu %lu>%lu) atest(%lu %lu ref %lu) "
                  "tex0 %p %dbpp%s%s bias %g slope %g fog(en %lu v %lu t %lu%s) clip %lu | z %.6f..%.6f rhw %g..%g%s | "
                  "game's z %g..%g x %g..%g y %g..%g%s",
                  primType, primCount, vertexCount, fvf, rs[7], rs[14], rs[23], rs[27], rs[19], rs[20], rs[15], rs[25], rs[24],
                  static_cast<void*>(t0), t0 ? int(t0->buf->fmt.bpp) : 0, t0 && TextureHasAlpha(t0) ? " alpha" : "",
                  t0 && t0->gpuTex && t0->gpuTex->shownKeyed ? " keyed" : "", bias, slope, rs[28], rs[140], rs[35],
                  p.FogTrace().s, rs[136],
                  tl ? zlo : 0.0f, tl ? zhi : 0.0f, tl ? wlo : 0.0f, tl ? whi : 0.0f, flat2d ? " FLAT2D" : "", tl ? gzlo : 0.0f,
                  tl ? gzhi : 0.0f, tl ? scan.x0 : 0.0f, tl ? scan.x1 : 0.0f, tl ? scan.y0 : 0.0f, tl ? scan.y1 : 0.0f,
                  cutAt01 ? " CUT" : "");
    }
    p.gpu.OpenScene();
    tlB[7] = p.UsePs(useTlVs, useTlVs);  // (gpups: its table fog's depth, in t7)
    if (useTlVs) {
        IDirect3DVertexDeclaration9* d4 = p.Decl(fvf, true);
        if (!d4) return;
        p.dev->SetVertexDeclaration(d4);
        p.gpu.lastDecl = d4;
        p.gpu.lastDeclEpoch = g_deviceStateEpoch;
        p.UseVs(p.tlVs);
        p.VsConstF(0, &tlC[0][0], 2);
        p.VsConstB(tlB);
        static bool logged;  // (g_lock held)
        if (!logged) {
            logged = true;
            DD2D9_LOG("Direct3D: transformed vertices' fix-ups made by a vertex shader (gputl)");
        }
    }
    if (p.planesSent) p.GamePlanes();
    if (!useTlVs) p.UseVs(nullptr);  // (the fixed pipeline: DrawLit's shader may be bound)
    p.IssueDraw(primType, verts, stride, vertexCount, indices, indexCount, primCount,
                (!segs && verts == gameVerts) ? vb : nullptr);
    p.Drawn(zEnabled, flat2d, flatRect);
}

void GpuContext::Impl::IssueDraw(DWORD primType, const void* verts, UINT stride, UINT vertexCount,
                                 const WORD* indices, UINT indexCount, UINT primCount, const VbRef* vb) {
    const bool canVb = vb && vb->vb && stride > 0 && vb->stride == stride && vb->totalVerts > 0;
    IDirect3DVertexBuffer9* d3dvb =
        canVb ? EnsureGpuVb(gpu, dev, vb->vb, vb->mem, vb->stride * vb->totalVerts) : nullptr;
    if (indices) {
        // Only the vertices the indices use are copied to the GPU (D3D9 takes them from the
        // lowest one): a few triangles from a big vertex buffer don't send all of it.
        WORD lo, hi;
        IndexRangeOf(indices, indexCount, &lo, &hi);
        // No indices, or one past the vertices: D3D9 would read past what it copied. (The
        // callers replace such indices with vertex 0 already, as XP's runtime tolerated them.)
        if (lo > hi || hi >= vertexCount) return;
        const UINT numVerts = UINT(hi - lo) + 1;
        UINT ibStart = 0;
        if (d3dvb && UploadDynIb(gpu, dev, &dynIb, &ibCap, &ibPos, indices, indexCount, &ibStart)) {
            BindStream0(gpu, dev, d3dvb, stride);
            BindIndices(gpu, dev, dynIb);
            dev->DrawIndexedPrimitive(D3DPRIMITIVETYPE(primType), INT(vb->start), lo, numVerts, ibStart, primCount);
        } else {
            dev->DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE(primType), lo, numVerts, primCount, indices, D3DFMT_INDEX16,
                                        verts, stride);
            gpu.lastVbEpoch = -1;
            gpu.lastIbEpoch = -1;
        }
    } else if (d3dvb) {
        BindStream0(gpu, dev, d3dvb, stride);
        dev->DrawPrimitive(D3DPRIMITIVETYPE(primType), vb->start, primCount);
    } else {
        dev->DrawPrimitiveUP(D3DPRIMITIVETYPE(primType), primCount, verts, stride);
        gpu.lastVbEpoch = -1;
    }
}

// overlaybias: whether this draw is an overlay (Draw), its depth pulled forward and not written.
bool GpuContext::Impl::OverlayPass(bool zEnabled) const {
    const DWORD src = rsMirror[D3DRS_SRCBLEND], dst = rsMirror[D3DRS_DESTBLEND];
    const bool combines = alphaBlend && (dst == D3DBLEND_ONE || dst == D3DBLEND_SRCCOLOR || dst == D3DBLEND_INVSRCCOLOR ||
                                         dst == D3DBLEND_DESTCOLOR || src == D3DBLEND_ZERO || src == D3DBLEND_DESTCOLOR);
    return g_config.overlayBias > 0 && zEnabled && (!zWrite || combines);
}

// The depth bias and depth writes a draw goes with (overlaybias: see Draw).
void GpuContext::Impl::DepthStates(bool zEnabled) {
    Impl& p = *this;
    {
        const bool overlay = p.OverlayPass(zEnabled);
        const float bias = p.gameBias - (overlay ? float(g_config.overlayBias) / 65535.0f : 0.0f);
        const float slope = overlay ? -1.0f : 0.0f;  // (slope-scaled: a pixel's depth change)
        const bool write = p.zWrite && !overlay;
        if (bias != p.biasSet) {
            DWORD b;
            memcpy(&b, &bias, 4);
            p.dev->SetRenderState(D3DRS_DEPTHBIAS, b);
            p.biasSet = bias;
        }
        if (slope != p.slopeSet) {
            DWORD b;
            memcpy(&b, &slope, 4);
            p.dev->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, b);
            p.slopeSet = slope;
        }
        if (write != p.zWriteSet) {
            p.dev->SetRenderState(D3DRS_ZWRITEENABLE, write);
            p.zWriteSet = write;
        }
    }
}

// After a draw into the bound target: what is stale where.
void GpuContext::Impl::Drawn(bool zEnabled, bool flat2d, const RECT& flatRect) {
    rt->buf->cpuStale = true;
    rt->buf->gpuStale = false;
    if (z && boundZ && zEnabled && zWriteSet && z->buf->gpu && z->buf->gpu->Readable())
        z->buf->cpuStale = true;  // a writable Z buffer: read back when DirectDraw reads it
    GpuSurf* g = rt->buf->gpu;
    if (flat2d && g->ms) {  // drawn into `surf`: the multisampled image lacks it there
        g->MsStale(flatRect);
        g->msNewer = false;
    } else {
        g->msNewer = g->ms != nullptr;
        g->drawn3d = k > 1;
    }
    g->serial = ++g_drawSerial;
    gpu.NoteDraw();
    if (rt->isPrimary) rt->MarkDirtyIfVisible();  // drawn into the front surface itself
}

}  // namespace dd2d9
