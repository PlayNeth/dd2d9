// Direct3D's GPU copies of render targets and Z buffers: made, uploaded, read back, copied
// on the GPU (see gpures.h, gpusurf.h).
#include "gpuowner.h"
#include "gpusurf.h"

#include "blitint.h"
#include "quadpass.h"

#include <algorithm>
#include <emmintrin.h>

namespace dd2d9 {

// antialiasing=N: the multisample type every render target and Z buffer gets (they are made
// 32-bit and 24-bit then, the formats every GPU multisamples), the largest the GPU has up
// to N; D3DMULTISAMPLE_NONE without the option or support, or once turned off on the device
// (MultisamplingOff). Decided once.
D3DMULTISAMPLE_TYPE MsaaType(const Gpu& gpu, IDirect3DDevice9* d) {
    if (gpu.msaaOff) return D3DMULTISAMPLE_NONE;
    static int known = -1;  // Gpu lock
    if (known >= 0) return D3DMULTISAMPLE_TYPE(known);
    known = 0;
    if (g_config.msaa < 2) return D3DMULTISAMPLE_NONE;
    IDirect3D9* d3d = nullptr;
    D3DDEVICE_CREATION_PARAMETERS cp;
    if (FAILED(d->GetCreationParameters(&cp)) || FAILED(d->GetDirect3D(&d3d))) return D3DMULTISAMPLE_NONE;
    const D3DFORMAT fmts[] = {D3DFMT_X8R8G8B8, D3DFMT_A8R8G8B8, D3DFMT_D24X8, D3DFMT_D24S8};
    for (int n = std::min(g_config.msaa, 16); n >= 2 && !known; n--) {
        bool all = true;
        for (D3DFORMAT f : fmts)
            if (FAILED(d3d->CheckDeviceMultiSampleType(cp.AdapterOrdinal, cp.DeviceType, f, TRUE, D3DMULTISAMPLE_TYPE(n), nullptr)))
                all = false;
        if (all) known = n;
    }
    d3d->Release();
    DD2D9_LOG("antialiasing: %dx%s", known, known ? "" : " (none: the GPU has no multisampling for these formats)");
    return D3DMULTISAMPLE_TYPE(known);
}

// The depth textures the GPU samples, for Z buffers DirectDraw can read and write: INTZ, or
// where it lacks that, AMD's DF24 and DF16 (older Radeons, Intel's); RESZ, to read a
// multisampled one; with an R32F render target and ps_2_0 for any (most GPUs, DXVK too),
// and zaccess not off. Decided once. Gpu lock held.
namespace {
struct DepthTextures {
    bool intz = false, df24 = false, df16 = false, resz = false;
};
const DepthTextures& DepthTexturesOf(IDirect3DDevice9* d) {
    static DepthTextures known;
    static bool decided = false;
    if (decided) return known;
    decided = true;
    if (!g_config.zAccess) {  // zaccess=off
        DD2D9_LOG("Direct3D: Z buffers on the GPU only (zaccess=off)");
        return known;
    }
    IDirect3D9* d3d = nullptr;
    D3DDEVICE_CREATION_PARAMETERS cp;
    D3DCAPS9 caps;
    if (FAILED(d->GetCreationParameters(&cp)) || FAILED(d->GetDirect3D(&d3d)) || FAILED(d->GetDeviceCaps(&caps))) {
        if (d3d) d3d->Release();
        return known;
    }
    auto has = [&](DWORD usage, D3DRESOURCETYPE type, D3DFORMAT f) {
        return SUCCEEDED(d3d->CheckDeviceFormat(cp.AdapterOrdinal, cp.DeviceType, D3DFMT_X8R8G8B8, usage, type, f));
    };
    if (has(D3DUSAGE_RENDERTARGET, D3DRTYPE_SURFACE, D3DFMT_R32F) && has(0, D3DRTYPE_TEXTURE, D3DFMT_R32F) &&
        caps.PixelShaderVersion >= D3DPS_VERSION(2, 0)) {
        known.intz = has(D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE, kIntz);
        known.df24 = has(D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE, kDf24);
        known.df16 = has(D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE, kDf16);
        known.resz = known.intz && has(D3DUSAGE_RENDERTARGET, D3DRTYPE_SURFACE, kResz);
    }
    d3d->Release();
    if (known.intz)
        DD2D9_LOG("Direct3D: Z buffers readable and writable by DirectDraw (INTZ%s)",
                  known.resz ? "; antialiased ones resolved with RESZ" : "; antialiased ones not: no RESZ");
    else if (known.df24 || known.df16)
        DD2D9_LOG("Direct3D: Z buffers without stencil readable and writable by DirectDraw (%s%s%s; no INTZ)",
                  known.df24 ? "DF24" : "", known.df24 && known.df16 ? ", " : "", known.df16 ? "DF16" : "");
    else
        DD2D9_LOG("Direct3D: Z buffers on the GPU only (no depth textures)");
    return known;
}
}  // namespace

// The depth texture a Z buffer of format `z` is made as for DirectDraw to read and write it:
// INTZ (with its stencil), or one without stencil where the GPU lacks INTZ: DF16 where its
// depth is 16 bits on the GPU (DepthFormat), DF24 for more.
D3DFORMAT ReadableDepth(IDirect3DDevice9* d, const Format& z) {
    const DepthTextures& t = DepthTexturesOf(d);
    if (t.intz) return kIntz;
    if (z.a) return D3DFMT_UNKNOWN;  // (its stencil: Format keeps it in `a`)
    if (DepthFormat(z) == D3DFMT_D16) return t.df16 ? kDf16 : D3DFMT_UNKNOWN;
    return t.df24 ? kDf24 : D3DFMT_UNKNOWN;
}

// antialiasing: whether a multisampled Z buffer can be read and written (resolved with RESZ).
bool ResolvableDepth(IDirect3DDevice9* d) { return DepthTexturesOf(d).resz; }

// The buffer's render-target (or Z) surface, made if needed. Gpu lock held, device usable.
GpuSurf* EnsureSurf(Gpu& gpu, IDirect3DDevice9* d, Buffer* b, bool depth, int k) {
    if (b->gpu && b->gpu->gpu != &gpu) return nullptr;  // another object's device (not expected)
    if (!b->gpu) b->gpu = NewOwner<GpuSurf>(gpu, b, depth);
    GpuSurf* g = b->gpu;
    g->TakeLoss();
    if (g->surf && depth && g->k != k) {  // (resolution=: another target's scale now)
        if (g->Readable() && b->cpuStale) ReadBack(gpu, d, g);
        const std::vector<GpuSurf::Fill> fills = std::move(g->fills);
        g->ReleaseGpuResources();
        g->TakeLoss();
        g->fills = fills;
    }
    if (g->surf) return g;
    if (g->failedGen == gpu.Generation() + 1) return nullptr;  // failed on this device already
    HRESULT hr;
    const D3DMULTISAMPLE_TYPE msaa = MsaaType(gpu, d);
    if (depth) {
        const UINT w = UINT(b->w * k), h = UINT(b->h * k);
        g->k = k;
        g->fmt = DepthFormat(b->fmt);
        // Multisampled: 24 bits, with stencil where the Z buffer has it or will be resolved
        // into INTZ (RESZ resolves D24S8 into it; Wine's doesn't resolve D24X8).
        if (msaa) g->fmt = b->fmt.a || ResolvableDepth(d) ? D3DFMT_D24S8 : D3DFMT_D24X8;
        hr = E_FAIL;
        const D3DFORMAT readable = ReadableDepth(d, b->fmt);
        if (!msaa && readable != D3DFMT_UNKNOWN &&
            SUCCEEDED(d->CreateTexture(w, h, 1, D3DUSAGE_DEPTHSTENCIL, readable, D3DPOOL_DEFAULT, &g->ztex, nullptr))) {
            hr = g->ztex->GetSurfaceLevel(0, &g->surf);
            if (SUCCEEDED(hr)) g->fmt = readable;
            else g->ztex->Release(), g->ztex = nullptr;
        }
        if (FAILED(hr)) hr = d->CreateDepthStencilSurface(w, h, g->fmt, msaa, 0, FALSE, &g->surf, nullptr);
        if (FAILED(hr) && g->fmt != D3DFMT_D16 && !msaa) {
            g->fmt = D3DFMT_D16;
            hr = d->CreateDepthStencilSurface(w, h, g->fmt, D3DMULTISAMPLE_NONE, 0, FALSE, &g->surf, nullptr);
        }
        g->msDepth = SUCCEEDED(hr) && msaa;
        // Multisampled: read through an INTZ texture of its own it is resolved into (RESZ),
        // where the GPU can; else antialiasing goes off once DirectDraw reads or writes it
        // (GpuCpuAccess).
        if (g->msDepth && ResolvableDepth(d) &&
            FAILED(d->CreateTexture(w, h, 1, D3DUSAGE_DEPTHSTENCIL, kIntz, D3DPOOL_DEFAULT, &g->zres, nullptr)))
            g->zres = nullptr;
        b->gpuStale = false;  // nothing to upload: a Z buffer starts cleared by the game
        if (SUCCEEDED(hr) && g->Readable()) {
            // Writable: uploaded as the surface's memory has it (zero-filled by DirectDraw,
            // which Wine's test_multiple_devices relies on: nothing passes).
            b->gpuStale = true;
            b->gpuDirty = Buffer::kAllRect;
        } else if (SUCCEEDED(hr)) {
            // Starts as the surface's memory says (DirectDraw zero-fills a new one, which
            // Wine's test_multiple_devices relies on: nothing passes; or what a fill on the
            // CPU copy made it), not as the driver leaves it.
            b->FlushClear();
            g->fills.assign(1, GpuSurf::Fill{RECT{0, 0, b->w, b->h}, ZToFloat(b->fmt, ReadPixel(b->Row(0), b->fmt.Bytes()))});
        }
    } else {
        const D3DFORMAT native = NativeFormat(b->fmt);
        g->convert = !IsRenderTargetFormat(native);
        // render32=on: a 16-bit render target drawn in 32 bits (blending, fog and gradients
        // without 16-bit banding), converted when the CPU reads it.
        if ((g_config.render32 || msaa || g_config.scale != 1) && b->fmt.bpp == 16 && !b->fmt.pal8) g->convert = true;
        g->fmt = g->convert ? (b->fmt.a && !b->fmt.pal8 ? D3DFMT_A8R8G8B8 : D3DFMT_X8R8G8B8) : native;
        hr = d->CreateRenderTarget(b->w, b->h, g->fmt, D3DMULTISAMPLE_NONE, 0, FALSE, &g->surf, nullptr);
        if (FAILED(hr) && !g->convert) {
            // A format this GPU doesn't draw into after all (A1R5G5B5 under Wine): in 32 bits,
            // converted when the CPU reads it.
            g->convert = true;
            g->fmt = b->fmt.a ? D3DFMT_A8R8G8B8 : D3DFMT_X8R8G8B8;
            hr = d->CreateRenderTarget(b->w, b->h, g->fmt, D3DMULTISAMPLE_NONE, 0, FALSE, &g->surf, nullptr);
        }
        if (SUCCEEDED(hr) && msaa &&
            FAILED(d->CreateRenderTarget(b->w, b->h, g->fmt, msaa, 0, FALSE, &g->ms, nullptr))) {
            g->surf->Release();  // the Z buffers are multisampled: no target without it
            g->surf = g->ms = nullptr;
            hr = E_FAIL;
        }
        g->k = 1;
        DD2D9_TRACE("Direct3D: render target %dx%d, %d-bit, as D3D9 format %d", b->w, b->h, int(b->fmt.bpp), int(g->fmt));
    }
    if (FAILED(hr)) {
        DD2D9_LOG("Direct3D: %s %dx%d (format %d) failed: 0x%08lx", depth ? "CreateDepthStencilSurface" : "CreateRenderTarget",
                  b->w, b->h, int(g->fmt), hr);
        g->surf = nullptr;
        g->failedGen = gpu.Generation() + 1;  // not tried again (and logged) at every draw
        return nullptr;
    }
    return g;
}

// resolution=: the image a render target is drawn into made gpu.drawScale times its size, from
// `surf` as it is (whole: msDirty). A palettized one stays at its size (its colours come back
// through the palette: blended ones wouldn't). False: no image to draw into. Gpu lock held.
bool EnsureLarge(Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g) {
    const Buffer* b = g->buf;
    const int want = b->fmt.pal8 ? 1 : gpu.drawScale;
    if (g->k == want) return true;
    Resolve(gpu, d, g);
    const D3DMULTISAMPLE_TYPE msaa = MsaaType(gpu, d);
    IDirect3DSurface9 *ms = nullptr, *big = nullptr;
    const UINT w = UINT(b->w * want), h = UINT(b->h * want);
    HRESULT hr = D3D_OK;
    if (want > 1 || msaa) hr = d->CreateRenderTarget(w, h, g->fmt, msaa, 0, FALSE, &ms, nullptr);
    if (SUCCEEDED(hr) && want > 1 && msaa) hr = d->CreateRenderTarget(w, h, g->fmt, D3DMULTISAMPLE_NONE, 0, FALSE, &big, nullptr);
    if (FAILED(hr)) {
        if (ms && !big) ms->Release();
        DD2D9_LOG("resolution=: a %ux%u render target failed (0x%08lx): the game's own resolution from here on", w, h, hr);
        gpu.drawScale = 1;
        return g->k == 1 || EnsureLarge(gpu, d, g);
    }
    if (g->ms) g->ms->Release();
    if (g->big) g->big->Release();
    g->ms = ms;
    g->big = big;
    g->k = want;
    g->msNewer = g->msStale = g->drawn3d = false;
    g->bigStale = big != nullptr;
    if (ms) g->MsStale(RECT{0, 0, b->w, b->h});
    static bool logged;  // Gpu lock
    if (!logged && want > 1) {
        logged = true;
        DD2D9_LOG("resolution=: Direct3D's %dx%d drawn at %ux%u", b->w, b->h, w, h);
    }
    return true;
}

void GpuTargetSize(Gpu& gpu, int w, int h) {
    if (g_config.scale == 1 || w <= 0 || h <= 0) return;
    GpuGuard l(gpu);
    int k = DrawScaleOf(DWORD(w), DWORD(h));
    if (IDirect3DDevice9* d = gpu.Ensure()) {
        D3DCAPS9 caps = {};
        if (SUCCEEDED(d->GetDeviceCaps(&caps)) && caps.MaxTextureWidth && caps.MaxTextureHeight)
            k = std::min({k, int(caps.MaxTextureWidth) / w, int(caps.MaxTextureHeight) / h});
    }
    gpu.drawScale = std::max(k, 1);
}

// antialiasing, resolution=: the CPU's changes (in `surf`) into the image Direct3D draws into,
// drawn as quads from a texture copy of `surf` (StretchRect can't write a multisampled
// surface), over the parts changed (msDirty) only, each pixel made k x k of them. The device
// state it sets is put back after (SavedDeviceState): it happens in the middle of the game's
// drawing. Gpu lock held.
void CopyToMs(Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g) {
    const Buffer* b = g->buf;
    const RECT bounds = {0, 0, b->w, b->h};
    RECT all = {};
    std::vector<float> v;  // (x, y, z, rhw, u, v: two triangles a part)
    const float iw = 1.0f / float(b->w), ih = 1.0f / float(b->h), k = float(g->k);
    for (const RECT& part : g->msDirty) {
        RECT rc;
        if (!IntersectRect(&rc, &part, &bounds)) continue;
        UnionRect(&all, &all, &rc);
        const float x0 = float(rc.left) * k - 0.5f, y0 = float(rc.top) * k - 0.5f, x1 = float(rc.right) * k - 0.5f,
                    y1 = float(rc.bottom) * k - 0.5f;
        const float u0 = float(rc.left) * iw, v0 = float(rc.top) * ih, u1 = float(rc.right) * iw, v1 = float(rc.bottom) * ih;
        const float q[6][6] = {{x0, y0, 0, 1, u0, v0}, {x1, y0, 0, 1, u1, v0}, {x0, y1, 0, 1, u0, v1},
                               {x0, y1, 0, 1, u0, v1}, {x1, y0, 0, 1, u1, v0}, {x1, y1, 0, 1, u1, v1}};
        v.insert(v.end(), &q[0][0], &q[0][0] + 36);
    }
    if (v.empty()) {
        g->msStale = false;
        return;
    }
    if (TracingFrame()) DD2D9_LOG("drawtrace: copy to the image drawn into %ld,%ld-%ld,%ld", all.left, all.top, all.right, all.bottom);
    if (!g->msCopy && FAILED(d->CreateTexture(b->w, b->h, 1, D3DUSAGE_RENDERTARGET, g->fmt, D3DPOOL_DEFAULT, &g->msCopy, nullptr))) {
        g->msCopy = nullptr;
        return;
    }
    IDirect3DSurface9* level = nullptr;
    if (FAILED(g->msCopy->GetSurfaceLevel(0, &level))) return;
    gpu.CloseScene();
    const HRESULT hr = d->StretchRect(g->surf, &all, level, &all, D3DTEXF_NONE);
    level->Release();
    if (FAILED(hr)) return;
    QuadPass pass(gpu, d, nullptr);
    pass.Target(g->ms);
    pass.Texture(0, g->msCopy);
    if (pass.DrawUP(D3DPT_TRIANGLELIST, UINT(v.size() / 18), v.data(), 24)) g->msStale = false;  // (else tried again)
    g->bigStale = g->big != nullptr;
}

// `ms` as it is shown, at its own size (`big` resolved from it where it is multisampled).
static IDirect3DSurface9* LargeImage(IDirect3DDevice9* d, GpuSurf* g) {
    if (!g->big) return g->ms;
    if (g->bigStale || g->msNewer) d->StretchRect(g->ms, nullptr, g->big, nullptr, D3DTEXF_NONE);
    g->bigStale = false;
    return g->big;
}

// antialiasing, resolution=: what Direct3D drew, into the image at the game's size (before it
// is read).
void Resolve(Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g) {
    if (!g->ms || !g->msNewer || !g->surf) return;
    if (TracingFrame()) DD2D9_LOG("drawtrace: resolve%s", g->msStale ? " (the resolved image had newer parts: lost)" : "");
    gpu.CloseScene();
    if (g->k > 1) d->StretchRect(LargeImage(d, g), nullptr, g->surf, nullptr, D3DTEXF_LINEAR);
    else d->StretchRect(g->ms, nullptr, g->surf, nullptr, D3DTEXF_NONE);
    g->msNewer = false;
}

// An upload surface of g's, locked over `rc`: one the GPU no longer copies from if there is
// one (or can be one more), else the least recently used, waited for. Null if none can be.
static IDirect3DSurface9* LockUpload(IDirect3DDevice9* d, GpuSurf* g, const RECT& rc, D3DLOCKED_RECT* lr) {
    int n = 0;
    while (n < GpuSurf::kUploads && g->upload[n]) n++;
    for (int k = 0; k < n; k++) {
        const int i = (g->uploadNext + k) % n;
        const HRESULT hr = g->upload[i]->LockRect(lr, &rc, D3DLOCK_DONOTWAIT);
        if (SUCCEEDED(hr)) {
            g->uploadNext = (i + 1) % n;
            return g->upload[i];
        }
        if (hr != D3DERR_WASSTILLDRAWING) {
            // A driver refusing D3DLOCK_DONOTWAIT here (it is valid, but the one flag this path
            // added): the waiting lock, as before, else CPU writes never reach the target.
            static bool logged;  // (the Gpu lock)
            if (!logged) {
                logged = true;
                DD2D9_LOG("upload surface: LockRect with D3DLOCK_DONOTWAIT failed (0x%08lx): waited for instead", hr);
            }
            if (FAILED(g->upload[i]->LockRect(lr, &rc, 0))) return nullptr;
            g->uploadNext = (i + 1) % n;
            return g->upload[i];
        }
    }
    if (n < GpuSurf::kUploads) {
        IDirect3DSurface9*& u = g->upload[n];
        const Buffer* b = g->buf;
        if (SUCCEEDED(d->CreateOffscreenPlainSurface(b->w, b->h, g->fmt, D3DPOOL_DEFAULT, &u, nullptr)) &&
            SUCCEEDED(u->LockRect(lr, &rc, 0))) {
            g->uploadNext = 0;  // (the others, busy a moment ago, are the oldest now)
            return u;
        }
        if (u) u->Release();
        u = nullptr;
        if (!n) return nullptr;
    }
    const int i = g->uploadNext % n;
    if (FAILED(g->upload[i]->LockRect(lr, &rc, 0))) return nullptr;
    g->uploadNext = (i + 1) % n;
    return g->upload[i];
}

// A CPU copy's row from x0 to x1 as RowFromGpu made it from `sys` (unconverted: the bits no
// channel has as it sets them), unchanged since: true.
static bool RowAsReadBack(const Buffer* b, const uint8_t* sys, const uint8_t* cpu, LONG x0, LONG x1) {
    const DWORD bytes = b->fmt.Bytes();
    const DWORD used = b->fmt.r | b->fmt.g | b->fmt.b | b->fmt.a;
    uint32_t andMask = ~0u, orMask = 0;  // what RowFromGpu does to each 32 bits (two pixels of 16)
    if (bytes == 2 && used && used != 0xFFFF) andMask = used | (used << 16);
    else if (bytes == 4 && used && used != 0xFFFFFFFF) {
        if (b->softDrawn || b->gpu2d) andMask = used;
        else orMask = ~used;
    }
    size_t at = size_t(x0) * bytes;
    const size_t end = size_t(x1) * bytes;
    if (andMask == ~0u && orMask == 0) return memcmp(sys + at, cpu + at, end - at) == 0;
    const __m128i a = _mm_set1_epi32(int(andMask)), o = _mm_set1_epi32(int(orMask));
    for (; at + 16 <= end; at += 16) {
        const __m128i s = _mm_or_si128(_mm_and_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(sys + at)), a), o);
        const __m128i c = _mm_loadu_si128(reinterpret_cast<const __m128i*>(cpu + at));
        if (_mm_movemask_epi8(_mm_cmpeq_epi8(s, c)) != 0xFFFF) return false;
    }
    for (; at < end; at += bytes) {  // (2 or 4 bytes here: `at` stays on whole pixels)
        uint32_t s = 0, c = 0;
        memcpy(&s, sys + at, bytes);
        memcpy(&c, cpu + at, bytes);
        const uint32_t t = (s & andMask) | orMask;
        if (bytes == 2 ? uint16_t(t) != uint16_t(c) : t != c) return false;
    }
    return true;
}

// The first pixel from x0 (fromLeft) or the last before x1 that RowAsReadBack finds changed,
// a 16-byte block at a time until one differs; none: -1.
static LONG ChangedPixel(const Buffer* b, const uint8_t* sys, const uint8_t* cpu, LONG x0, LONG x1, bool fromLeft) {
    const LONG k = std::max<LONG>(1, LONG(16 / b->fmt.Bytes()));
    if (fromLeft) {
        for (LONG x = x0; x < x1; x += k) {
            const LONG e = std::min(x + k, x1);
            if (RowAsReadBack(b, sys, cpu, x, e)) continue;
            for (LONG p = x; p < e; p++)
                if (!RowAsReadBack(b, sys, cpu, p, p + 1)) return p;
        }
    } else {
        for (LONG x = x1; x > x0; x -= k) {
            const LONG s = std::max(x - k, x0);
            if (RowAsReadBack(b, sys, cpu, s, x)) continue;
            for (LONG p = x - 1; p >= s; p--)
                if (!RowAsReadBack(b, sys, cpu, p, p + 1)) return p;
        }
    }
    return -1;
}

// The CPU copy into a render target: the part written since (Buffer::gpuDirty). gpuStale
// stays set until the copy is made (tried again at the next use).
void UploadSurf(Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g) {
    Buffer* b = g->buf;
    if (g->depth) {  // only DDBLT_DEPTHFILL reaches one that can't be written (GpuSurf::fills)
        if (g->Readable()) UploadDepth(gpu, d, g);
        else b->gpuStale = false;
        return;
    }
    const RECT bounds = {0, 0, b->w, b->h};
    RECT rc;
    if (!IntersectRect(&rc, &b->gpuDirty, &bounds)) {
        b->gpuStale = false;
        return;
    }
    std::vector<RECT> parts;  // (what changed in it, where known: see below)
    // Read back since the GPU copy last changed: only the rows the CPU changed go up, the
    // first and last found from either end (a game's HUD written over its 3D through a Lock of
    // the whole back buffer: a band, not the frame). The rest of the GPU copy is as it was
    // read back, the 32-bit drawing of a 16-bit target among it.
    if (g->mirror && g->mirrorSerial == g->serial) {
        D3DLOCKED_RECT ml;
        if (SUCCEEDED(g->mirror->LockRect(&ml, nullptr, D3DLOCK_READONLY))) {
            const auto* m = static_cast<const uint8_t*>(ml.pBits);
            const auto same = [&](LONG y) { return RowAsReadBack(b, m + size_t(y) * ml.Pitch, b->Row(y), rc.left, rc.right); };
            while (rc.top < rc.bottom && same(rc.top)) rc.top++;
            while (rc.bottom > rc.top && same(rc.bottom - 1)) rc.bottom--;
            // Then the columns, over the band's rows: the first changed pixel from the left
            // short of the leftmost found so far, the last from the right past the rightmost
            // (a row the band holds unchanged finds none).
            LONG left = rc.right, right = rc.left;  // (the changed pixels: left to right - 1)
            for (LONG y = rc.top; y < rc.bottom; y++) {
                const uint8_t* sys = m + size_t(y) * ml.Pitch;
                const LONG l = left > rc.left ? ChangedPixel(b, sys, b->Row(y), rc.left, left, true) : -1;
                if (l >= 0) left = l;
                const LONG r = right < rc.right ? ChangedPixel(b, sys, b->Row(y), right, rc.right, false) : -1;
                if (r >= 0) right = r + 1;
            }
            // Drawn larger: the changed pixels in tiles, so that only those of the larger image
            // take the CPU's (a HUD in two corners leaves the frame between them as it is).
            if (g->ms && g->k > 1) {
                for (LONG y = rc.top; y < rc.bottom; y += 8) {
                    const LONG yEnd = std::min(y + 8, rc.bottom);
                    for (LONG x = left; x < right; x += 16) {
                        const LONG xEnd = std::min(x + 16, right);
                        bool kept = true;
                        for (LONG row = y; row < yEnd && kept; row++)
                            kept = RowAsReadBack(b, m + size_t(row) * ml.Pitch, b->Row(row), x, xEnd);
                        if (kept) continue;
                        if (!parts.empty() && parts.back().top == y && parts.back().right == x) parts.back().right = xEnd;
                        else parts.push_back(RECT{x, y, xEnd, yEnd});
                    }
                }
            }
            g->mirror->UnlockRect();
            if (rc.top == rc.bottom) {
                b->gpuStale = false;  // (the mirror still holds)
                return;
            }
            rc.left = left;
            rc.right = right;
        }
    }
    D3DLOCKED_RECT lr;
    IDirect3DSurface9* const up = LockUpload(d, g, rc, &lr);
    if (!up) return;
    const RowConverter conv(b->fmt, g->pal ? g->pal->pal : nullptr);
    const DWORD bytes = b->fmt.Bytes(), width = DWORD(rc.right - rc.left);
    for (LONG y = rc.top; y < rc.bottom; y++) {
        const uint8_t* from = b->Row(y) + size_t(rc.left) * bytes;
        uint8_t* to = static_cast<uint8_t*>(lr.pBits) + size_t(y - rc.top) * lr.Pitch;
        if (g->convert) conv.Run(from, reinterpret_cast<uint32_t*>(to), int(width));
        else memcpy(to, from, size_t(width) * bytes);
    }
    up->UnlockRect();
    gpu.CloseScene();
    g->mirror = nullptr;  // (the GPU copy differs from it now, where it was written)
    if (FAILED(d->StretchRect(up, &rc, g->surf, &rc, D3DTEXF_NONE))) return;
    b->gpuStale = false;
    g->serial = ++g_drawSerial;
    if (!g->ms) return;
    for (const RECT& r : parts) g->MsStale(r);  // copied on into the image drawn into, when it is next
    if (parts.empty()) {
        g->MsStale(rc);
        if (EqualRect(&rc, &bounds)) g->drawn3d = false;
    }
}

bool SyncGpuDirty(Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g, const std::vector<RECT>& clips, bool forceUpload) {
    Buffer* b = g->buf;
    if (!b->gpuStale) return true;
    RECT cover;
    const RECT bounds = {0, 0, b->w, b->h};
    if (IntersectRect(&cover, &b->gpuDirty, &bounds)) {
        bool covered = false;
        if (!forceUpload) {
            for (const RECT& c : clips) {
                RECT u;
                UnionRect(&u, &c, &cover);
                covered |= EqualRect(&u, &c) != 0;
            }
        }
        if (!covered) UploadSurf(gpu, d, g);
        else b->gpuStale = false;
    } else {
        b->gpuStale = false;
    }
    return !b->gpuStale;
}

bool CanPresentFromGpu(const Surface* dst) {
    if (!dst->isPrimary) return false;
    const RECT shown = dst->dd->PresentSource(dst->dd->PresentWindow());
    return shown.left >= 0 && shown.top >= 0 && shown.right <= dst->buf->w && shown.bottom <= dst->buf->h;
}

bool GpuBlt(Surface* dst, const RECT& d, Surface* src, const RECT& s, const std::vector<RECT>& clips) {
    Buffer* sb = src->buf;
    Buffer* db = dst->buf;
    GpuSurf* sg = sb->gpu;
    // The source: a render target whose newest pixels Direct3D drew (the CPU copy behind).
    if (!sg || !sg->gpu || sg->depth || !sg->surf) return false;
    // (Or drawn larger, the CPU's changes over it sent up: a HUD written through Lock.)
    const bool synced = !sb->cpuStale && GpuSyncLarge(src);
    if ((!sb->cpuStale && !synced) || sb->gpuStale) return false;
    if (sb->fmt.pal8 || db->fmt.pal8 || !(sb->fmt == db->fmt) || clips.empty()) return false;
    // The destination: a render target too, or the primary (given a GPU copy: the presenter
    // then shows it from there, as when Direct3D draws into it).
    if (db->gpu && (db->gpu->depth || db->gpu->gpu != sg->gpu)) return false;
    if (!db->gpu && !CanPresentFromGpu(dst)) return false;
    if (&dst->dd->GetGpu() != sg->gpu) return false;
    // Stretched: whole (StretchRect takes whole rectangles: a clipped part's source edge
    // would fall between pixels).
    const LONG dw = d.right - d.left, dh = d.bottom - d.top, sw = s.right - s.left, sh = s.bottom - s.top;
    const bool stretched = dw != sw || dh != sh;
    if (stretched && (clips.size() != 1 || !EqualRect(&clips[0], &d))) return false;
    Gpu& gpu = *sg->gpu;
    GpuGuard l(gpu);
    IDirect3DDevice9* dev = gpu.Ensure();
    if (!dev) return false;
    sg->TakeLoss();
    if (!sg->surf || (!sb->cpuStale && !synced)) return false;  // (the device was reset: the CPU copy is all there is)
    // A primary's GPU copy made here is never drawn into multisampled: none made (the
    // antialiasing setting would make one).
    if (!db->gpu && MsaaType(gpu, dev)) return false;
    GpuSurf* dg = EnsureSurf(gpu, dev, db, false);
    if (!dg || !dg->surf || dg->fmt != sg->fmt) return false;
    Resolve(gpu, dev, sg);
    Resolve(gpu, dev, dg);  // (what Direct3D drew there, in `surf` before it is written)
    if (!SyncGpuDirty(gpu, dev, dg, clips, false)) return false;
    // resolution=: the larger images too, so that what is shown keeps the source's drawing.
    IDirect3DSurface9* large = nullptr;
    if (sg->k > 1 && sg->drawn3d && !MsaaType(gpu, dev) && EnsureLarge(gpu, dev, dg) && dg->k == sg->k) {
        if (sg->msStale) CopyToMs(gpu, dev, sg);
        if (dg->msStale) CopyToMs(gpu, dev, dg);
        if (!sg->msStale && !dg->msStale) large = sg->ms;
    }
    gpu.CloseScene();
    for (const RECT& c : clips) {
        const RECT sr = stretched ? s : RECT{s.left + (c.left - d.left), s.top + (c.top - d.top),
                                             s.left + (c.right - d.left), s.top + (c.bottom - d.top)};
        if (FAILED(dev->StretchRect(sg->surf, &sr, dg->surf, &c, D3DTEXF_POINT))) {
            // (Nothing written, or a part: the CPU copy can't be trusted for the rest either way.)
            ReadBack(gpu, dev, dg);
            return false;
        }
        if (!large) {
            if (dg->ms) dg->MsStale(c);  // the image drawn into lacks it now
            continue;
        }
        const auto times = [n = sg->k](const RECT& r) { return RECT{r.left * n, r.top * n, r.right * n, r.bottom * n}; };
        const RECT ls = times(sr), ld = times(c);
        if (FAILED(dev->StretchRect(large, &ls, dg->ms, &ld, D3DTEXF_POINT))) dg->MsStale(c);
        else dg->drawn3d = true;
    }
    db->cpuStale = true;
    dg->serial = ++g_drawSerial;
    static bool logged;  // Gpu lock
    if (!logged) {
        logged = true;
        DD2D9_LOG("Blt from a render target copied on the GPU (%s)", dst->isPrimary ? "to the primary" : "between render targets");
    }
    return true;
}

// gpureadback=on: a 16-bit render target drawn in 32 bits (render32,
// antialiasing, a layout D3D9 can't draw into in 16 bits) made 16-bit by the GPU, StretchRect
// converting to a 16-bit render target of its layout, then read back as one drawn so. D3D9's
// conversion rounds to the nearest step as RowPacker does. False: not done (no such layout,
// or the GPU can't), the usual way then.
static bool ReadBack16(Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g) {
    Buffer* b = g->buf;
    if (!g->convert || b->fmt.pal8 || b->fmt.bpp != 16 || g->rb16Failed) return false;
    const D3DFORMAT f = NativeFormat(b->fmt);
    if (f != D3DFMT_R5G6B5 && f != D3DFMT_X1R5G5B5 && f != D3DFMT_A1R5G5B5 && f != D3DFMT_A4R4G4B4) return false;
    if (!g->rb16 && (FAILED(d->CreateRenderTarget(b->w, b->h, f, D3DMULTISAMPLE_NONE, 0, FALSE, &g->rb16, nullptr)) ||
                     FAILED(d->CreateOffscreenPlainSurface(b->w, b->h, f, D3DPOOL_SYSTEMMEM, &g->rb16Sys, nullptr)))) {
        if (g->rb16) g->rb16->Release();
        g->rb16 = g->rb16Sys = nullptr;
        g->rb16Failed = true;
        return false;
    }
    gpu.CloseScene();
    if (FAILED(d->StretchRect(g->surf, nullptr, g->rb16, nullptr, D3DTEXF_POINT))) {
        g->rb16Failed = true;
        static bool logged;
        if (!logged) {
            logged = true;
            DD2D9_LOG("Direct3D: StretchRect to a 16-bit render target (format %d) failed: read back converted on the CPU",
                      int(f));
        }
        return false;
    }
    if (FAILED(d->GetRenderTargetData(g->rb16, g->rb16Sys))) return false;
    D3DLOCKED_RECT lr;
    if (FAILED(g->rb16Sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) return false;
    for (int y = 0; y < b->h; y++) RowFromGpu(b, y, static_cast<const uint8_t*>(lr.pBits) + y * lr.Pitch, false, nullptr, nullptr);
    g->rb16Sys->UnlockRect();
    g->mirror = g->rb16Sys;
    g->mirrorSerial = g->serial;
    b->cpuSerial = NextCpuSerial();
    static bool logged;  // Gpu lock
    if (!logged) {
        logged = true;
        DD2D9_LOG("Direct3D: 16-bit render targets drawn in 32 bits are converted on the GPU for read-back (gpureadback)");
    }
    return true;
}

// A render target back into the CPU copy.
void ReadBack(Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g) {
    Buffer* b = g->buf;
    b->cpuStale = false;
    g->mirror = nullptr;  // (made again below where the read-back is one)
    if (g->depth) {
        if (g->surf) ReadBackDepth(gpu, d, g);
        return;
    }
    if (!g->surf) return;
    Resolve(gpu, d, g);
    if (g_config.gpuReadback && ReadBack16(gpu, d, g)) return;
    if (!g->sysmem &&
        FAILED(d->CreateOffscreenPlainSurface(b->w, b->h, g->fmt, D3DPOOL_SYSTEMMEM, &g->sysmem, nullptr))) {
        g->sysmem = nullptr;
        return;
    }
    // (Before the lock: without the memory for it nothing is left locked.)
    if (g->convert && !b->fmt.pal8 && !g->packer) {
        g->packer = new RowPacker;
        g->packer->Prepare(b->fmt);
    }
    gpu.CloseScene();
    if (FAILED(d->GetRenderTargetData(g->surf, g->sysmem))) return;
    D3DLOCKED_RECT lr;
    if (FAILED(g->sysmem->LockRect(&lr, nullptr, D3DLOCK_READONLY))) return;
    for (int y = 0; y < b->h; y++)
        RowFromGpu(b, y, static_cast<const uint8_t*>(lr.pBits) + y * lr.Pitch, g->convert, g->pal, g->packer);
    g->sysmem->UnlockRect();
    if (!g->convert) {
        g->mirror = g->sysmem;
        g->mirrorSerial = g->serial;
    }
    b->cpuSerial = NextCpuSerial();  // the CPU copy changed: a texture made from it is behind
}

void GpuCpuAccess(Surface* s, bool write, const RECT* area) {
    Buffer* b = s->buf;
    GpuSurf* g = b->gpu;
    b->FlushClear();
    // An antialiased Z buffer the GPU can't resolve (no RESZ), read or written by DirectDraw:
    // antialiasing goes off (MultisamplingOff), this one made again readable (its depth until
    // now lost: the CPU copy's, as after a device loss).
    if (g && g->gpu && g->msDepth && !g->zres) {
        Gpu& gpu = *g->gpu;
        GpuGuard l(gpu);
        if (IDirect3DDevice9* d = gpu.Ensure(); d && ReadableDepth(d, b->fmt) != D3DFMT_UNKNOWN) MultisamplingOff(gpu, d);
    }
    if (g && g->gpu && b->cpuStale) try {
        Gpu& gpu = *g->gpu;
        GpuGuard l(gpu);
        g->SetPalette(s);  // a palettized target maps back through the palette it has now
        bool partly = false;
        IDirect3DDevice9* d = gpu.Ensure();
        g->TakeLoss();  // (after Ensure, which may reset the device)
        if (d && g->surf) {
            // A writable Z buffer: what the CPU wrote into a part read back alone goes up
            // first (the GPU's copy is the newer one elsewhere); a small area is read back
            // alone, the rest staying behind (cpuStale).
            if (g->Readable() && b->gpuStale) UploadDepth(gpu, d, g);
            partly = g->Readable() && area && ReadBackDepth(gpu, d, g, area);
            if (!partly) ReadBack(gpu, d, g);
        }
        if (!partly) b->cpuStale = false;
        if (b->gpu2d && b->gpu2dReads < 255) b->gpu2dReads++;
    } catch (const std::bad_alloc&) {
        // Without the memory to read it back: the CPU copy as it was (every caller is a
        // DirectDraw method, with nothing to undo here and its own result to give).
        b->cpuStale = false;
    }
    // A writable Z buffer written with depth fills still pending: the CPU copy has them (the
    // fill drew there too), so the upload carries them, in order with the write.
    if (write && g && g->depth && g->Readable() && !g->fills.empty()) {
        for (const GpuSurf::Fill& f : g->fills) b->MarkGpuStale(&f.r);
        g->fills.clear();
    }
    if (write) b->MarkGpuStale(area);
}

// antialiasing where the GPU can't resolve a Z buffer, once DirectDraw reads or writes one
// (GpuCpuAccess): off on the device from then on (logged), every render target's multisampled
// image resolved into its own and let go, every multisampled Z buffer let go, made again as
// one DirectDraw can read (with the CPU copy's depth, as after a device loss). The contexts
// bind their targets again. g_lock and the Gpu lock held.
void MultisamplingOff(Gpu& gpu, IDirect3DDevice9* d) {
    if (gpu.msaaOff) return;
    DD2D9_LOG("antialiasing off: DirectDraw reads or writes a Z buffer, which this GPU can't resolve while multisampled "
              "(no RESZ)");
    gpu.MultisamplingOff(d);
    gpu.CloseScene();
    gpu.stateOwner = nullptr;  // every context binds its targets and sends its states again
    DeviceStateChanged();
}

void GpuSurf::MultisamplingOff(IDirect3DDevice9* d) {
    if (msDepth) {
        ReleaseGpuResources();
    } else if (ms) {
        Resolve(*gpu, d, this);
        ms->Release();
        ms = big;  // (resolution=: the larger image goes on without them)
        big = nullptr;
        if (msCopy) msCopy->Release();
        msCopy = nullptr;
        msNewer = bigStale = false;
        if (!ms) msStale = false;
    }
}

IDirect3DSurface9* GpuNewestSurface(Buffer* b, int* scale) {
    *scale = 1;
    GpuSurf* g = b->gpu;
    if (!g || !g->gpu || g->depth || !g->surf || g->lost) return nullptr;
    const bool large = g->ms && g->k > 1 && g->drawn3d;
    if (!b->cpuStale && !large) return nullptr;
    IDirect3DDevice9* d = g->gpu->CurrentDevice();
    if (large && d) {
        if (g->msStale) CopyToMs(*g->gpu, d, g);
        if (!g->msStale) {
            g->gpu->CloseScene();
            *scale = g->k;
            return LargeImage(d, g);
        }
    }
    if (d) Resolve(*g->gpu, d, g);
    g->gpu->CloseScene();
    return g->surf;
}

bool GpuSyncLarge(Surface* s) {
    Buffer* b = s->buf;
    GpuSurf* g = b->gpu;
    if (!g || !g->gpu || g->depth || g->k == 1 || !g->drawn3d || s->lockCount || s->dcOut) return false;
    Gpu& gpu = *g->gpu;
    GpuGuard l(gpu);
    IDirect3DDevice9* d = gpu.Ensure();
    g->TakeLoss();
    if (!d || !g->surf) return false;
    if (b->gpuStale) UploadSurf(gpu, d, g);
    return !b->gpuStale && g->drawn3d;
}

void GpuBufferGone(Buffer* b) {
    GpuSurf* g = b->gpu;
    b->gpu = nullptr;
    if (g->gpu) {
        GpuGuard l(*g->gpu);
        g->Drop();
        g->gpu->RemoveOwner(g);
    }
    delete g;
}

}  // namespace dd2d9
