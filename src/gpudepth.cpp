// Direct3D's Z buffers that DirectDraw reads and writes (GpuSurf::ztex), and its depth fills
// (see gpures.h, gpusurf.h).
#include "gpusurf.h"

#include "quadpass.h"

#include <emmintrin.h>
#include <algorithm>

namespace dd2d9 {

// texld r0, t0, s0; mov r1, r0.x; mov oC0, r1
static const DWORD kZReadPs[] = {0xffff0200, 0x0200001f, 0x80000000, 0xb0030000, 0x0200001f, 0x90000000,
                                 0xa00f0800, 0x03000042, 0x800f0000, 0xb0e40000, 0xa0e40800, 0x02000001,
                                 0x800f0001, 0x80000000, 0x02000001, 0x800f0800, 0x80e40001, 0x0000ffff};
// texld r0, t0, s0; mov oDepth, r0.x; mov r1, r0.x; mov oC0, r1
static const DWORD kZWritePs[] = {0xffff0200, 0x0200001f, 0x80000000, 0xb0030000, 0x0200001f, 0x90000000,
                                  0xa00f0800, 0x03000042, 0x800f0000, 0xb0e40000, 0xa0e40800, 0x02000001,
                                  0x900f0800, 0x80000000, 0x02000001, 0x800f0001, 0x80000000, 0x02000001,
                                  0x800f0800, 0x80e40001, 0x0000ffff};

// The R32F target the depth is drawn into (also the colour target, not written, of uploads)
// and the shaders. false: not available.
static bool ZTargets(IDirect3DDevice9* d, GpuSurf* g) {
    const Buffer* b = g->buf;
    if (!g->zrt && FAILED(d->CreateRenderTarget(b->w, b->h, D3DFMT_R32F, D3DMULTISAMPLE_NONE, 0, FALSE, &g->zrt, nullptr)))
        g->zrt = nullptr;
    if (!g->zreadPs && FAILED(d->CreatePixelShader(kZReadPs, &g->zreadPs))) g->zreadPs = nullptr;
    if (!g->zwritePs && FAILED(d->CreatePixelShader(kZWritePs, &g->zwritePs))) g->zwritePs = nullptr;
    return g->zrt && g->zreadPs && g->zwritePs;
}

// The largest lock read back alone (ReadBackDepth's `part`).
constexpr int kZTile = 64;

// The colour target bound with the Z buffer to fill or write it: `zrt`, or a multisampled
// (or larger, resolution=) Z buffer's own (D3D9 binds them together only with the same multisampling: X8R8G8B8, the
// format every GPU multisamples, as MsaaType checked). Gpu lock held.
static IDirect3DSurface9* DepthColorTarget(Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g) {
    if (!g->msDepth && g->k == 1) return g->zrt;
    const UINT w = UINT(g->buf->w * g->k), h = UINT(g->buf->h * g->k);
    if (!g->zrtMs && FAILED(d->CreateRenderTarget(w, h, D3DFMT_X8R8G8B8, g->msDepth ? MsaaType(gpu, d) : D3DMULTISAMPLE_NONE, 0,
                                                  FALSE, &g->zrtMs, nullptr)))
        g->zrtMs = nullptr;
    return g->zrtMs;
}

// antialiasing: the multisampled Z buffer resolved into `zres` (RESZ: with it bound, the INTZ
// texture at stage 0 and a draw made, the render state's value resolves it there). Within a
// pass, whose end puts the states back (the point size too, here). Gpu lock held.
static bool ResolveDepth(QuadPass& pass, Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g) {
    IDirect3DSurface9* const ct = DepthColorTarget(gpu, d, g);
    if (!ct) return false;
    pass.Target(ct, g->surf);
    pass.Texture(0, g->zres);
    pass.State(D3DRS_ZENABLE, FALSE);
    pass.State(D3DRS_ZWRITEENABLE, FALSE);
    pass.State(D3DRS_COLORWRITEENABLE, 0);
    const float point[6] = {0, 0, 0, 1, 0, 0};  // (x, y, z, rhw, u, v: the pass's vertices)
    if (!pass.DrawUP(D3DPT_POINTLIST, 1, point, sizeof(point))) return false;
    DWORD size = 0;
    d->GetRenderState(D3DRS_POINTSIZE, &size);
    d->SetRenderState(D3DRS_POINTSIZE, kReszCode);
    d->SetRenderState(D3DRS_POINTSIZE, size == kReszCode ? 0 : size);  // (a change again: the next resolve too)
    return true;
}

// The depth the GPU has, into the CPU copy (in its format, its stencil bits kept): the
// pending depth fills applied first. `part`: only that rectangle (at most kZTile square),
// the rest of the CPU copy left as it was (still behind). false: not read. Gpu lock held.
// Four depths (0 to 1 as floats) as a Z buffer's words, each as ReadBackDepth's `word` makes
// one where the largest value fits 31 bits: clamped (not a number: 0), times `scale` plus a
// half as doubles, truncated, shifted into place.
static inline __m128i Words4(const float* from, double scale, DWORD shift, DWORD mask) {
    // (_mm_max_ps gives its second operand for a NaN: 0.)
    const __m128 z = _mm_min_ps(_mm_max_ps(_mm_loadu_ps(from), _mm_setzero_ps()), _mm_set1_ps(1.0f));
    const __m128d s = _mm_set1_pd(scale), half = _mm_set1_pd(0.5);
    const __m128i lo = _mm_cvttpd_epi32(_mm_add_pd(_mm_mul_pd(_mm_cvtps_pd(z), s), half));
    const __m128i hi = _mm_cvttpd_epi32(_mm_add_pd(_mm_mul_pd(_mm_cvtps_pd(_mm_movehl_ps(z, z)), s), half));
    return _mm_and_si128(_mm_sll_epi32(_mm_unpacklo_epi64(lo, hi), _mm_cvtsi32_si128(int(shift))), _mm_set1_epi32(int(mask)));
}

bool ReadBackDepth(Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g, const RECT* part) {
    Buffer* b = g->buf;
    b->FlushClear();
    if (!g->Readable() || !ZTargets(d, g)) return false;
    const RECT all = {0, 0, b->w, b->h};
    RECT src = all;  // (a Blt's rectangle comes here before Blt checks it: kept inside)
    if (part && !IntersectRect(&src, part, &all)) return false;
    const int w = src.right - src.left, h = src.bottom - src.top;
    if (part && (w > kZTile || h > kZTile)) return false;
    IDirect3DSurface9*& rt = part ? g->ztile : g->zrt;
    IDirect3DSurface9*& sys = part ? g->ztileSys : g->zsys;
    if (part && !rt && FAILED(d->CreateRenderTarget(kZTile, kZTile, D3DFMT_R32F, D3DMULTISAMPLE_NONE, 0, FALSE, &rt, nullptr))) {
        rt = nullptr;
        return false;
    }
    if (!sys && FAILED(d->CreateOffscreenPlainSurface(part ? kZTile : b->w, part ? kZTile : b->h, D3DFMT_R32F,
                                                      D3DPOOL_SYSTEMMEM, &sys, nullptr))) {
        sys = nullptr;
        return false;
    }
    {
        QuadPass pass(gpu, d, g->zreadPs);
        if (!g->fills.empty()) {
            // (A target as large as the Z buffer, which D3D9 needs for the fills.)
            IDirect3DSurface9* const ct = DepthColorTarget(gpu, d, g);
            if (!ct) return false;
            pass.Target(ct, g->surf);
            for (const GpuSurf::Fill& f : g->fills) {
                const D3DRECT rect = {f.r.left * g->k, f.r.top * g->k, f.r.right * g->k, f.r.bottom * g->k};
                d->Clear(1, &rect, D3DCLEAR_ZBUFFER | (HasStencil(g->fmt) ? D3DCLEAR_STENCIL : 0), 0, f.z, 0);
            }
            g->fills.clear();
        }
        if (g->zres && !ResolveDepth(pass, gpu, d, g)) return false;
        pass.Target(rt);  // (the Z buffer sampled now: not bound as well)
        pass.Texture(0, g->ZRead());
        pass.State(D3DRS_ZENABLE, FALSE);  // (no Z buffer bound: as the pass has it, after a resolve too)
        pass.State(D3DRS_COLORWRITEENABLE, 0xF);
        if (!pass.Draw(part ? RECT{0, 0, w, h} : all, src, b->w, b->h)) return false;
    }
    gpu.CloseScene();
    if (FAILED(d->GetRenderTargetData(rt, sys))) return false;
    D3DLOCKED_RECT lr;
    if (FAILED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) return false;
    DWORD mask, shift, maxv;
    ZBits(b->fmt, &mask, &shift, &maxv);
    const DWORD bytes = b->fmt.Bytes(), keep = ~mask;
    const double scale = maxv;
    // (Up to 31 bits through a signed conversion, one instruction where the unsigned one is a
    // 64-bit store: every buffer but a 32-bit one without stencil.)
    const bool narrow = maxv <= 0x7FFFFFFF;
    auto word = [&](float f) -> DWORD {
        const float z = f > 0.0f ? std::min(f, 1.0f) : 0.0f;  // (not a number: 0)
        const double d = double(z) * scale + 0.5;
        return ((narrow ? DWORD(int32_t(d)) : DWORD(d)) << shift) & mask;
    };
    for (int y = 0; y < h; y++) {
        const float* from = reinterpret_cast<const float*>(static_cast<const uint8_t*>(lr.pBits) + size_t(y) * lr.Pitch);
        uint8_t* row = b->Row(src.top + y) + size_t(src.left) * bytes;
        if (bytes == 2) {  // (the usual sizes as their own words)
            auto* p = reinterpret_cast<uint16_t*>(row);
            int x = 0;
            for (; narrow && x + 4 <= w; x += 4) {
                // (The four as words: sign-extended from 16 bits, so the signed pack keeps them.)
                const __m128i z = _mm_srai_epi32(_mm_slli_epi32(Words4(from + x, scale, shift, mask), 16), 16);
                const __m128i old = _mm_and_si128(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(p + x)), _mm_set1_epi16(short(keep)));
                _mm_storel_epi64(reinterpret_cast<__m128i*>(p + x), _mm_or_si128(old, _mm_packs_epi32(z, z)));
            }
            for (; x < w; x++) p[x] = uint16_t((p[x] & keep) | word(from[x]));
        } else if (bytes == 4) {
            auto* p = reinterpret_cast<uint32_t*>(row);
            int x = 0;
            for (; narrow && x + 4 <= w; x += 4) {
                const __m128i old = _mm_and_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + x)), _mm_set1_epi32(int(keep)));
                _mm_storeu_si128(reinterpret_cast<__m128i*>(p + x), _mm_or_si128(old, Words4(from + x, scale, shift, mask)));
            }
            for (; x < w; x++) p[x] = (p[x] & keep) | word(from[x]);
        } else {
            for (int x = 0; x < w; x++) {
                uint8_t* p = row + size_t(x) * bytes;
                WritePixel(p, bytes, (ReadPixel(p, bytes) & keep) | word(from[x]));
            }
        }
    }
    sys->UnlockRect();
    return true;
}

// The CPU copy's depth (the part written since, Buffer::gpuDirty) into the GPU's: drawn
// with a shader writing depth. gpuStale stays set if it can't be. Gpu lock held.
void UploadDepth(Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g) {
    Buffer* b = g->buf;
    b->FlushClear();
    const RECT bounds = {0, 0, b->w, b->h};
    RECT rc;
    if (!IntersectRect(&rc, &b->gpuDirty, &bounds)) {
        b->gpuStale = false;
        return;
    }
    if (!ZTargets(d, g)) return;
    if (!g->zupSys && FAILED(d->CreateTexture(b->w, b->h, 1, 0, D3DFMT_R32F, D3DPOOL_SYSTEMMEM, &g->zupSys, nullptr)))
        g->zupSys = nullptr;
    if (!g->zup && FAILED(d->CreateTexture(b->w, b->h, 1, 0, D3DFMT_R32F, D3DPOOL_DEFAULT, &g->zup, nullptr)))
        g->zup = nullptr;
    if (!g->zupSys || !g->zup) return;
    D3DLOCKED_RECT lr;
    if (FAILED(g->zupSys->LockRect(0, &lr, &rc, 0))) return;
    DWORD mask, shift, maxv;
    ZBits(b->fmt, &mask, &shift, &maxv);
    const DWORD bytes = b->fmt.Bytes();
    const float inv = maxv ? 1.0f / float(maxv) : 0.0f;
    const bool narrow = maxv <= 0x7FFFFFFF;
#ifdef __SSE2__
    const __m128i zero = _mm_setzero_si128(), vmask = _mm_set1_epi32(int(mask));
    const __m128i vshift = _mm_cvtsi32_si128(int(shift));
    const __m128 vinv = _mm_set1_ps(inv);
#endif
    for (LONG y = rc.top; y < rc.bottom; y++) {
        float* dst = reinterpret_cast<float*>(static_cast<uint8_t*>(lr.pBits) + size_t(y - rc.top) * lr.Pitch);
        const uint8_t* row = b->Row(y);
        const LONG n = rc.right - rc.left;
        const uint8_t* px = row + size_t(rc.left) * bytes;
        if (bytes == 2) {  // (the usual sizes as their own words)
            LONG x = 0;
#ifdef __SSE2__
            for (; narrow && x + 4 <= n; x += 4) {
                const __m128i v = _mm_unpacklo_epi16(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(px + size_t(x) * 2)), zero);
                const __m128i u = _mm_srl_epi32(_mm_and_si128(v, vmask), vshift);
                _mm_storeu_ps(dst + x, _mm_mul_ps(_mm_cvtepi32_ps(u), vinv));
            }
#endif
            for (; x < n; x++) {
                uint16_t v;
                memcpy(&v, px + size_t(x) * 2, 2);
                dst[x] = float((v & mask) >> shift) * inv;
            }
        } else if (bytes == 4) {
            LONG x = 0;
#ifdef __SSE2__
            for (; narrow && x + 4 <= n; x += 4) {
                const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(px + size_t(x) * 4));
                const __m128i u = _mm_srl_epi32(_mm_and_si128(v, vmask), vshift);
                _mm_storeu_ps(dst + x, _mm_mul_ps(_mm_cvtepi32_ps(u), vinv));
            }
#endif
            for (; x < n; x++) {
                uint32_t v;
                memcpy(&v, px + size_t(x) * 4, 4);
                dst[x] = float((v & mask) >> shift) * inv;
            }
        } else {
            for (LONG x = 0; x < n; x++) dst[x] = float((ReadPixel(px + size_t(x) * bytes, bytes) & mask) >> shift) * inv;
        }
    }
    g->zupSys->UnlockRect(0);  // (its dirty rectangle: UpdateTexture copies that)
    gpu.CloseScene();
    if (FAILED(d->UpdateTexture(g->zupSys, g->zup))) return;
    IDirect3DSurface9* const ct = DepthColorTarget(gpu, d, g);
    if (!ct) return;
    bool drawn;
    {
        QuadPass pass(gpu, d, g->zwritePs);
        pass.Target(ct, g->surf);
        pass.Texture(0, g->zup);
        pass.State(D3DRS_ZENABLE, TRUE);  // (written whatever is there: ZFUNC ALWAYS)
        pass.State(D3DRS_ZWRITEENABLE, TRUE);
        pass.State(D3DRS_COLORWRITEENABLE, 0);
        const int k = g->k;
        drawn = pass.Draw(RECT{rc.left * k, rc.top * k, rc.right * k, rc.bottom * k}, rc, b->w, b->h);
    }
    if (drawn) b->gpuStale = false;
}

bool GpuDepthFillable(const Buffer* b) { return b->gpu && b->gpu->depth; }

bool GpuDepthFill(Surface* s, const RECT& r, DWORD value) {
    GpuSurf* g = s->buf->gpu;
    if (!g || !g->gpu || !g->depth) return false;
    GpuGuard l(*g->gpu);
    // A fill of the whole buffer starts emulated W buffering's scale again, as a whole Clear
    // does (here, not only where the fill reaches the GPU: BindTargets, but also a read back
    // or the CPU's upload).
    if (r.left <= 0 && r.top <= 0 && r.right >= s->buf->w && r.bottom >= s->buf->h) g->WStart();
    // A writable Z buffer with writes of the CPU's waiting to go up: the fill, drawn into the
    // CPU copy too, goes up with them, in order.
    if (g->Readable() && s->buf->gpuStale) return true;
    // A fill covering an earlier one replaces it: a game filling every frame without drawing
    // in between (a paused half of a split screen) keeps one per viewport, in order.
    auto covered = [&r](const GpuSurf::Fill& f) {
        return r.left <= f.r.left && r.top <= f.r.top && r.right >= f.r.right && r.bottom >= f.r.bottom;
    };
    g->fills.erase(std::remove_if(g->fills.begin(), g->fills.end(), covered), g->fills.end());
    // A safety net only: as many different rectangles, none covering another, never drawn.
    if (g->fills.size() >= 256) {
        static bool logged;  // Gpu lock
        if (!logged) {
            logged = true;
            DD2D9_LOG("Direct3D: 256 depth fills of different rectangles without a draw: the oldest dropped");
        }
        g->fills.erase(g->fills.begin());
    }
    g->fills.push_back({r, ZToFloat(s->buf->fmt, value)});
    return true;
}

}  // namespace dd2d9
