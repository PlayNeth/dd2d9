// Direct3D's GPU copies of render targets and Z buffers: made, uploaded, read back, copied
// on the GPU (see gpures.h, gpuint.h).
#include "gpuint.h"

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
GpuSurf* EnsureSurf(Gpu& gpu, IDirect3DDevice9* d, Buffer* b, bool depth) {
    if (b->gpu && b->gpu->gpu != &gpu) return nullptr;  // another object's device (not expected)
    if (!b->gpu) b->gpu = NewOwner<GpuSurf>(gpu, b, depth);
    GpuSurf* g = b->gpu;
    g->TakeLoss();
    if (g->surf) return g;
    if (g->failedGen == gpu.Generation() + 1) return nullptr;  // failed on this device already
    HRESULT hr;
    const D3DMULTISAMPLE_TYPE msaa = MsaaType(gpu, d);
    if (depth) {
        g->fmt = DepthFormat(b->fmt);
        // Multisampled: 24 bits, with stencil where the Z buffer has it or will be resolved
        // into INTZ (RESZ resolves D24S8 into it; Wine's doesn't resolve D24X8).
        if (msaa) g->fmt = b->fmt.a || ResolvableDepth(d) ? D3DFMT_D24S8 : D3DFMT_D24X8;
        hr = E_FAIL;
        const D3DFORMAT readable = ReadableDepth(d, b->fmt);
        if (!msaa && readable != D3DFMT_UNKNOWN &&
            SUCCEEDED(d->CreateTexture(b->w, b->h, 1, D3DUSAGE_DEPTHSTENCIL, readable, D3DPOOL_DEFAULT, &g->ztex, nullptr))) {
            hr = g->ztex->GetSurfaceLevel(0, &g->surf);
            if (SUCCEEDED(hr)) g->fmt = readable;
            else g->ztex->Release(), g->ztex = nullptr;
        }
        if (FAILED(hr)) hr = d->CreateDepthStencilSurface(b->w, b->h, g->fmt, msaa, 0, FALSE, &g->surf, nullptr);
        if (FAILED(hr) && g->fmt != D3DFMT_D16 && !msaa) {
            g->fmt = D3DFMT_D16;
            hr = d->CreateDepthStencilSurface(b->w, b->h, g->fmt, D3DMULTISAMPLE_NONE, 0, FALSE, &g->surf, nullptr);
        }
        g->msDepth = SUCCEEDED(hr) && msaa;
        // Multisampled: read through an INTZ texture of its own it is resolved into (RESZ),
        // where the GPU can; else antialiasing goes off once DirectDraw reads or writes it
        // (GpuCpuAccess).
        if (g->msDepth && ResolvableDepth(d) &&
            FAILED(d->CreateTexture(b->w, b->h, 1, D3DUSAGE_DEPTHSTENCIL, kIntz, D3DPOOL_DEFAULT, &g->zres, nullptr)))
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
        if ((g_config.render32 || msaa) && b->fmt.bpp == 16 && !b->fmt.pal8) g->convert = true;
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

// antialiasing: the CPU's changes (in `surf`) into the multisampled surface, drawn as a
// quad from a texture copy of `surf` (StretchRect can't write a multisampled surface), over
// the part changed (msDirty) only. The device state it sets is put back after
// (SavedDeviceState): it happens in the middle of the game's drawing. Gpu lock held.
void CopyToMs(Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g) {
    const Buffer* b = g->buf;
    const RECT bounds = {0, 0, b->w, b->h};
    RECT rc;
    if (!IntersectRect(&rc, &g->msDirty, &bounds)) {
        g->msStale = false;
        return;
    }
    if (TracingFrame()) DD2D9_LOG("drawtrace: copy to the multisampled image %ld,%ld-%ld,%ld", rc.left, rc.top, rc.right, rc.bottom);
    if (!g->msCopy && FAILED(d->CreateTexture(b->w, b->h, 1, D3DUSAGE_RENDERTARGET, g->fmt, D3DPOOL_DEFAULT, &g->msCopy, nullptr))) {
        g->msCopy = nullptr;
        return;
    }
    IDirect3DSurface9* level = nullptr;
    if (FAILED(g->msCopy->GetSurfaceLevel(0, &level))) return;
    gpu.CloseScene();
    const HRESULT hr = d->StretchRect(g->surf, &rc, level, &rc, D3DTEXF_NONE);
    level->Release();
    if (FAILED(hr)) return;
    QuadPass pass(gpu, d, nullptr);
    pass.Target(g->ms);
    pass.Texture(0, g->msCopy);
    // The dirty rectangle only, texel for pixel.
    if (pass.Draw(rc, rc, b->w, b->h)) g->msStale = false;  // (else tried again)
}

// antialiasing: what Direct3D drew, into the resolved image (before it is read).
void Resolve(Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g) {
    if (!g->ms || !g->msNewer || !g->surf) return;
    if (TracingFrame()) DD2D9_LOG("drawtrace: resolve%s", g->msStale ? " (the resolved image had newer parts: lost)" : "");
    gpu.CloseScene();
    d->StretchRect(g->ms, nullptr, g->surf, nullptr, D3DTEXF_NONE);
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

// The CPU copy into a render target: the part written since (Buffer::gpuDirty). gpuStale
// stays set until the copy is made (tried again at the next use).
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
    if (g->ms) g->MsStale(rc);  // copied on into the multisampled one when drawn into
}

bool GpuBlt(Surface* dst, const RECT& d, Surface* src, const RECT& s, const std::vector<RECT>& clips) {
    Buffer* sb = src->buf;
    Buffer* db = dst->buf;
    GpuSurf* sg = sb->gpu;
    // The source: a render target whose newest pixels Direct3D drew (the CPU copy behind).
    if (!sg || !sg->gpu || sg->depth || !sg->surf || !sb->cpuStale || sb->gpuStale) return false;
    if (sb->fmt.pal8 || db->fmt.pal8 || !(sb->fmt == db->fmt) || clips.empty()) return false;
    // The destination: a render target too, or the primary (given a GPU copy: the presenter
    // then shows it from there, as when Direct3D draws into it).
    if (db->gpu && (db->gpu->depth || db->gpu->gpu != sg->gpu)) return false;
    if (!db->gpu && !dst->isPrimary) return false;
    if (&dst->dd->GetGpu() != sg->gpu) return false;
    if (dst->isPrimary) {
        // Not when the presenter couldn't show it from there: the part of a windowed primary
        // shown (the window) partly off it would be read back every frame instead.
        const RECT shown = dst->dd->PresentSource(dst->dd->PresentWindow());
        if (shown.left < 0 || shown.top < 0 || shown.right > db->w || shown.bottom > db->h) return false;
    }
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
    if (!sg->surf || !sb->cpuStale) return false;  // (the device was reset: the CPU copy is all there is)
    // A primary's GPU copy made here is never drawn into multisampled: none made (the
    // antialiasing setting would make one).
    if (!db->gpu && MsaaType(gpu, dev)) return false;
    GpuSurf* dg = EnsureSurf(gpu, dev, db, false);
    if (!dg || !dg->surf || dg->fmt != sg->fmt) return false;
    Resolve(gpu, dev, sg);
    Resolve(gpu, dev, dg);  // (what Direct3D drew there, in `surf` before it is written)
    if (db->gpuStale) {
        // The CPU's newer parts first, unless the blit covers them all.
        RECT cover;
        const RECT bounds = {0, 0, db->w, db->h};
        if (IntersectRect(&cover, &db->gpuDirty, &bounds)) {
            bool covered = false;
            for (const RECT& c : clips) {
                RECT u;
                UnionRect(&u, &c, &cover);
                covered |= EqualRect(&u, &c) != 0;
            }
            if (!covered) UploadSurf(gpu, dev, dg);
            else db->gpuStale = false;
        } else {
            db->gpuStale = false;
        }
    }
    if (db->gpuStale) return false;
    gpu.CloseScene();
    for (const RECT& c : clips) {
        const RECT sr = stretched ? s : RECT{s.left + (c.left - d.left), s.top + (c.top - d.top),
                                             s.left + (c.right - d.left), s.top + (c.bottom - d.top)};
        if (FAILED(dev->StretchRect(sg->surf, &sr, dg->surf, &c, D3DTEXF_POINT))) {
            // (Nothing written, or a part: the CPU copy can't be trusted for the rest either way.)
            ReadBack(gpu, dev, dg);
            return false;
        }
        if (dg->ms) dg->MsStale(c);  // the multisampled image lacks it now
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

namespace {

// gpu2d: the sprites queued (GpuSprite), all of one source texture onto one render target,
// drawn in one call (FlushSprites): when the next sprite differs in either, the source's
// pixels changed, or anything else uses the device (the outermost Gpu::Lock: a Direct3D
// draw, a read back, the presenter, ...). The texture and target are referenced meanwhile.
struct SpriteBatch {
    IDirect3DSurface9* rt = nullptr;
    IDirect3DBaseTexture9* tex = nullptr;
    const Surface* src = nullptr;  // (compared only)
    unsigned srcSerial = 0;        // its Buffer's cpuSerial when queued
    bool keyed = false;
    bool fill = false;     // colour fills: XYZRHW + DIFFUSE (no texture), else XYZRHW + TEX1
    // Six vertices a quad, as the 32 bits of each float (a fill's colour among them: copied
    // as a float, a colour that reads as a signalling NaN could come out changed).
    std::vector<uint32_t> v;
    // Stretched blits (GpuStretch, drawn at once): the column and row maps (R32F, dynamic,
    // `mapW` wide), the shader; kept until the device's resources go (DiscardSprites).
    IDirect3DTexture9* map[2] = {};
    UINT mapW[2] = {};
    IDirect3DPixelShader9* ps = nullptr;
    bool psFailed = false;  // (or a map couldn't be made: not tried again on this device)
    std::vector<int> xs, ys;
};

uint32_t Bits(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

// GpuSprite on this thread: its own Gpu::Lock leaves the queue as it is.
thread_local bool t_spriteHold = false;

SpriteBatch& BatchOf(Gpu& g) {
    if (!g.sprites) g.sprites = new SpriteBatch;  // (std::bad_alloc: Blt's DDERR_OUTOFMEMORY)
    return *static_cast<SpriteBatch*>(g.sprites);
}

void DropBatch(Gpu& g) {
    SpriteBatch& b = BatchOf(g);
    if (b.rt) b.rt->Release();
    if (b.tex) b.tex->Release();
    b.rt = nullptr;
    b.tex = nullptr;
    b.src = nullptr;
    b.fill = false;
    b.v.clear();
    g.spritesPending = false;
}

// The queue drawn (an alpha test away the key's texels, alpha 0). Lock held.
void FlushSprites(Gpu& g) {
    if (!g.spritesPending) return;
    SpriteBatch& b = BatchOf(g);
    IDirect3DDevice9* dev = g.CurrentDevice();
    g.spritesPending = false;  // (QuadPass itself takes no lock; nothing queues meanwhile)
    if (dev && !b.v.empty()) {
        DWORD ref = 0, func = 0;
        dev->GetRenderState(D3DRS_ALPHAREF, &ref);
        dev->GetRenderState(D3DRS_ALPHAFUNC, &func);
        {
            const UINT floats = b.fill ? 5 : 6;  // a vertex's
            QuadPass pass(g, dev, nullptr, b.fill ? D3DFVF_XYZRHW | D3DFVF_DIFFUSE : D3DFVF_XYZRHW | D3DFVF_TEX1);
            pass.Target(b.rt);
            if (b.fill) {  // (stage 0's arguments: SavedDeviceState puts them back)
                dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
                dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
            } else {
                pass.Texture(0, b.tex);
            }
            if (b.keyed) {
                pass.State(D3DRS_ALPHATESTENABLE, TRUE);
                pass.State(D3DRS_ALPHAREF, 0);
                pass.State(D3DRS_ALPHAFUNC, D3DCMP_GREATER);
            }
            pass.DrawUP(D3DPT_TRIANGLELIST, UINT(b.v.size() / (3 * floats)), b.v.data(), floats * sizeof(uint32_t));
        }
        dev->SetRenderState(D3DRS_ALPHAREF, ref);
        dev->SetRenderState(D3DRS_ALPHAFUNC, func);
    }
    DropBatch(g);
}

}  // namespace

void FlushSpritesOnLock(Gpu& g) {
    if (!t_spriteHold) FlushSprites(g);
}

void DiscardSprites(Gpu& g) {
    if (!g.sprites) return;
    DropBatch(g);
    SpriteBatch& b = BatchOf(g);
    for (IDirect3DTexture9* t : b.map)
        if (t) t->Release();
    if (b.ps) b.ps->Release();
    delete static_cast<SpriteBatch*>(g.sprites);
    g.sprites = nullptr;
}

// gpu2d: whether `dst` can be drawn into on the GPU by DirectDraw: a render target whose
// newest pixels are there, or a flip chain's buffer in exclusive mode (video memory, not read
// back by the CPU kGpu2dReads times yet) that is given a GPU copy for it (Gpu2dTarget).
static bool Gpu2dCandidate(Surface* dst) {
    const Buffer* db = dst->buf;
    if (!g_config.gpu2d) return false;
    if (db->gpu && !db->gpu->depth && db->gpu->surf && db->cpuStale) return true;
    const DWORD caps = dst->desc.ddsCaps.dwCaps;
    if (!(caps & DDSCAPS_VIDEOMEMORY) || (caps & (DDSCAPS_TEXTURE | DDSCAPS_ZBUFFER | DDSCAPS_OVERLAY))) return false;
    // A flip chain's buffer in exclusive mode. (Not an offscreen surface: a windowed game's
    // frame composed there went to the primary on the GPU, presented from there, and the game
    // ran at a steady 85 fps instead of 2,940: wrapbench's 2d-window on the user's machine.)
    return (caps & DDSCAPS_FLIP) && dst->dd->Exclusive() && (!db->gpu || db->gpu2d) && db->gpu2dReads < Buffer::kGpu2dReads;
}

// The target's GPU copy, its newest pixels there or the CPU's sent up (a flip chain's buffer
// made one first); null where it can't be had. Gpu lock held, device usable.
static GpuSurf* Gpu2dTarget(Gpu& gpu, IDirect3DDevice9* dev, Surface* dst) {
    Buffer* db = dst->buf;
    GpuSurf* dg = db->gpu;
    if (dg) dg->TakeLoss();
    if (!dg || !dg->surf || !db->cpuStale) {
        if (dg && !db->gpu2d) return nullptr;  // (Direct3D's, read back: the CPU's now)
        if (!dg && MsaaType(gpu, dev)) return nullptr;  // (never drawn into multisampled: none made)
        dg = EnsureSurf(gpu, dev, db, false);
        if (!dg || !dg->surf || dg->depth) return nullptr;
        if (!db->gpu2d) {
            db->gpu2d = true;
            static bool logged;  // Gpu lock
            if (!logged) {
                logged = true;
                DD2D9_LOG("gpu2d: a flip chain drawn into on the GPU by Blt, presented from there");
            }
        }
        // The CPU's pixels up first: only then are the GPU's the newest (a false return after
        // this reads them back, which must find the CPU's).
        if (db->gpuStale) UploadSurf(gpu, dev, dg);
        if (db->gpuStale) return nullptr;
        db->cpuStale = true;
    }
    Resolve(gpu, dev, dg);
    return dg;
}

// A stretched or mirrored blit's clip rectangles drawn at once from texture `t` (the source,
// sw x sh): each pixel's source column and row as DrawBlit picks them (StretchMaps), given to
// the pixel shader as two maps of texture coordinates. False where the GPU can't (no R32F
// texture or pixel shader): nothing drawn. Lock held, nothing queued.
static bool DrawStretched(Gpu& gpu, IDirect3DDevice9* dev, GpuSurf* dg, IDirect3DBaseTexture9* t, bool keyed, int sw, int sh,
                          const RECT& d, const RECT& s, const std::vector<RECT>& clips, bool mirrorX, bool mirrorY) {
    SpriteBatch& b = BatchOf(gpu);
    if (!b.ps && !b.psFailed) {
        std::vector<DWORD> code;
        BuildStretchPs(&code);
        if (FAILED(dev->CreatePixelShader(code.data(), &b.ps))) b.ps = nullptr;
        b.psFailed = !b.ps;
    }
    if (!b.ps) return false;
    // (Every map made big enough first: a failure leaves nothing drawn.)
    UINT need[2] = {1, 1};
    for (const RECT& c : clips) {
        need[0] = std::max<UINT>(need[0], UINT(c.right - c.left));
        need[1] = std::max<UINT>(need[1], UINT(c.bottom - c.top));
    }
    for (int i = 0; i < 2; i++) {
        if (b.map[i] && b.mapW[i] >= need[i]) continue;
        if (b.map[i]) b.map[i]->Release();
        b.map[i] = nullptr;
        UINT w = 64;
        while (w < need[i]) w *= 2;
        if (FAILED(dev->CreateTexture(w, 1, 1, D3DUSAGE_DYNAMIC, D3DFMT_R32F, D3DPOOL_DEFAULT, &b.map[i], nullptr))) {
            b.map[i] = nullptr;
            b.mapW[i] = 0;
            b.ps->Release();  // (no R32F textures here: every such blit the CPU's from now)
            b.ps = nullptr;
            b.psFailed = true;
            return false;
        }
        b.mapW[i] = w;
    }
    DWORD ref = 0, func = 0;
    dev->GetRenderState(D3DRS_ALPHAREF, &ref);
    dev->GetRenderState(D3DRS_ALPHAFUNC, &func);
    bool ok = true;
    {
        QuadPass pass(gpu, dev, b.ps, D3DFVF_XYZRHW | D3DFVF_TEX2);
        pass.Target(dg->surf);
        pass.Texture(0, t);
        if (keyed) {
            pass.State(D3DRS_ALPHATESTENABLE, TRUE);
            pass.State(D3DRS_ALPHAREF, 0);
            pass.State(D3DRS_ALPHAFUNC, D3DCMP_GREATER);
        }
        for (const RECT& c : clips) {
            StretchMaps(d, s, c, mirrorX, mirrorY, &b.xs, &b.ys);
            const std::vector<int>* maps[2] = {&b.xs, &b.ys};
            const float size[2] = {float(sw), float(sh)};
            for (int i = 0; i < 2 && ok; i++) {
                D3DLOCKED_RECT lr;
                if (FAILED(b.map[i]->LockRect(0, &lr, nullptr, D3DLOCK_DISCARD))) {
                    ok = false;
                    break;
                }
                float* m = static_cast<float*>(lr.pBits);
                for (size_t k = 0; k < maps[i]->size(); k++) m[k] = (float((*maps[i])[k]) + 0.5f) / size[i];
                b.map[i]->UnlockRect(0);
            }
            if (!ok) break;
            pass.Texture(1, b.map[0]);  // (again each rectangle: Lock may not be bound)
            pass.Texture(2, b.map[1]);
            // Pixel centres on the maps' texel centres: column k of the rectangle at k + 0.5.
            const float x0 = float(c.left) - 0.5f, y0 = float(c.top) - 0.5f, x1 = float(c.right) - 0.5f,
                        y1 = float(c.bottom) - 0.5f;
            const float u1 = float(c.right - c.left) / float(b.mapW[0]), v1 = float(c.bottom - c.top) / float(b.mapW[1]);
            const float q[4][8] = {{x0, y0, 0, 1, 0, 0.5f, 0, 0.5f},
                                   {x1, y0, 0, 1, u1, 0.5f, 0, 0.5f},
                                   {x0, y1, 0, 1, 0, 0.5f, v1, 0.5f},
                                   {x1, y1, 0, 1, u1, 0.5f, v1, 0.5f}};
            ok = pass.DrawUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(q[0]));
            if (dg->ms) dg->MsStale(c);
            if (!ok) break;
        }
    }
    dev->SetRenderState(D3DRS_ALPHAREF, ref);
    dev->SetRenderState(D3DRS_ALPHAFUNC, func);
    return ok;
}

// A 1:1 Blt (plain or with the source's own colour key) from a surface the CPU has the
// pixels of onto a render target whose newest pixels are on the GPU (a HUD, a cursor, sprites
// over a 3D frame): drawn there as a textured quad, the source sent as a texture (EnsureTex:
// sent again only when it changed), the key made transparent (alpha 0, alpha-tested away).
// Before, the whole render target was read back, blitted on the CPU and sent up again.
bool GpuSprite(Surface* dst, const RECT& d, Surface* src, const RECT& s, const std::vector<RECT>& clips, bool keyed,
               bool mirrorX, bool mirrorY) {
    Buffer* sb = src->buf;
    Buffer* db = dst->buf;
    if (!Gpu2dCandidate(dst) || clips.empty()) return false;
    const bool mapped = mirrorX || mirrorY || d.right - d.left != s.right - s.left || d.bottom - d.top != s.bottom - s.top;
    // Stretched or mirrored: only onto a render target Direct3D drew into (the alternative, a
    // read back of it). A flip chain gpu2d keeps on the GPU stretches on the CPU (it is read
    // back, then drawn on the CPU from kGpu2dReads on): the lookups through the maps cost an
    // integrated GPU more than the CPU's blit (2d-stretch: 2,550 fps to 1,390 on the user's).
    if (mapped && !(db->gpu && db->cpuStale && !db->gpu2d)) return false;
    // The same layout, no alpha (the texture's alpha is the key's), not palettized or FourCC.
    const Format& f = sb->fmt;
    if (!(f == db->fmt) || f.Palettized() || f.fourcc || f.CopyOnly() || f.zbuf || f.a || f.bpp < 16) return false;
    if (sb->gpu && sb->cpuStale) return false;  // (its newest pixels on the GPU: GpuBlt's case, or the CPU's)
    if (src->gpuTex && src->gpuTex->rtTex) return false;
    if (src->NextMipLevel() || (src->desc.ddsCaps.dwCaps2 & DDSCAPS2_CUBEMAP)) return false;
    if (db->gpu && db->gpu->gpu != &dst->dd->GetGpu()) return false;
    // The key the blit takes is the one the texture is made with: the source's low value (a
    // range only into video memory, not taken here).
    if (keyed && (!src->hasCk[kCkSrcBlt] || ((dst->desc.ddsCaps.dwCaps & DDSCAPS_VIDEOMEMORY) &&
                                             src->ck[kCkSrcBlt].dwColorSpaceHighValue != src->ck[kCkSrcBlt].dwColorSpaceLowValue)))
        return false;
    Gpu& gpu = dst->dd->GetGpu();
    struct Hold {  // (this thread's own Gpu::Lock keeps the queue: it is added to below)
        Hold() { t_spriteHold = true; }
        ~Hold() { t_spriteHold = false; }
    } hold;
    GpuGuard l(gpu);
    IDirect3DDevice9* dev = gpu.Ensure();
    if (!dev) return false;
    SpriteBatch& bt = BatchOf(gpu);
    if (gpu.spritesPending && (!db->gpu || bt.rt != db->gpu->surf)) FlushSprites(gpu);  // (another target's first)
    GpuSurf* dg = Gpu2dTarget(gpu, dev, dst);
    if (!dg) return false;
    if (db->gpuStale) {  // the CPU's newer parts first, unless the blit covers them all (GpuBlt)
        RECT cover;
        const RECT bounds = {0, 0, db->w, db->h};
        if (IntersectRect(&cover, &db->gpuDirty, &bounds)) {
            bool covered = false;
            for (const RECT& c : clips) {
                RECT u;
                UnionRect(&u, &c, &cover);
                covered |= EqualRect(&u, &c) != 0;
            }
            if (!covered || keyed) UploadSurf(gpu, dev, dg);
            else db->gpuStale = false;
        } else {
            db->gpuStale = false;
        }
    }
    if (db->gpuStale) return false;
    // The source's texture sent again where its pixels changed: the quads queued from it
    // before are drawn first, from what they were.
    if (gpu.spritesPending && bt.src == src && (bt.srcSerial != sb->cpuSerial || bt.keyed != keyed)) FlushSprites(gpu);
    IDirect3DBaseTexture9* t = EnsureTex(gpu, dev, src, keyed);
    if (!t) return false;
    if (mapped) {  // drawn at once, after what is queued
        FlushSprites(gpu);
        if (!DrawStretched(gpu, dev, dg, t, keyed, sb->w, sb->h, d, s, clips, mirrorX, mirrorY)) return false;
        db->cpuStale = true;
        dg->serial = ++g_drawSerial;
        static bool logged;  // Gpu lock
        if (!logged) {
            logged = true;
            DD2D9_LOG("gpu2d: stretched and mirrored Blts drawn on the GPU (each pixel the CPU blitter's choice)");
        }
        return true;
    }
    if (gpu.spritesPending && (bt.fill || bt.rt != dg->surf || bt.tex != t || bt.keyed != keyed)) FlushSprites(gpu);
    if (!gpu.spritesPending) {
        bt.rt = dg->surf;
        bt.rt->AddRef();
        bt.tex = t;
        bt.tex->AddRef();
        bt.src = src;
        bt.srcSerial = sb->cpuSerial;
        bt.keyed = keyed;
        gpu.spritesPending = true;
    }
    // Pixel centres on texel centres (D3D9's half-pixel offset, as QuadPass::Draw).
    const float iw = 1.0f / float(sb->w), ih = 1.0f / float(sb->h);
    for (const RECT& c : clips) {
        const float x0 = float(c.left) - 0.5f, y0 = float(c.top) - 0.5f, x1 = float(c.right) - 0.5f,
                    y1 = float(c.bottom) - 0.5f;
        const float u0 = float(s.left + (c.left - d.left)) * iw, v0 = float(s.top + (c.top - d.top)) * ih;
        const float u1 = float(s.left + (c.right - d.left)) * iw, v1 = float(s.top + (c.bottom - d.top)) * ih;
        const uint32_t X0 = Bits(x0), Y0 = Bits(y0), X1 = Bits(x1), Y1 = Bits(y1), Z = Bits(0.0f), W = Bits(1.0f);
        const uint32_t U0 = Bits(u0), V0 = Bits(v0), U1 = Bits(u1), V1 = Bits(v1);
        const uint32_t q[6][6] = {{X0, Y0, Z, W, U0, V0}, {X1, Y0, Z, W, U1, V0}, {X0, Y1, Z, W, U0, V1},
                                  {X0, Y1, Z, W, U0, V1}, {X1, Y0, Z, W, U1, V0}, {X1, Y1, Z, W, U1, V1}};
        bt.v.insert(bt.v.end(), &q[0][0], &q[0][0] + 36);
        if (dg->ms) dg->MsStale(c);
    }
    db->cpuStale = true;
    dg->serial = ++g_drawSerial;
    static bool logged;  // Gpu lock
    if (!logged) {
        logged = true;
        DD2D9_LOG("gpu2d: Blts drawn on the GPU (copies and colour-keyed ones, queued and drawn together)");
    }
    return true;
}

// A colour fill of a render target whose newest pixels are on the GPU (a HUD's panel over a
// 3D frame): done there, a quad of the colour its pixel value shows, queued with the sprites. Before, the
// whole target was read back, filled on the CPU and sent up again.
bool GpuColorFill(Surface* dst, const std::vector<RECT>& clips, DWORD value) {
    Buffer* db = dst->buf;
    if (!Gpu2dCandidate(dst) || clips.empty()) return false;
    const Format& f = db->fmt;
    if (f.Palettized() || f.fourcc || f.CopyOnly() || f.zbuf || f.bpp < 16) return false;
    if (db->gpu && db->gpu->gpu != &dst->dd->GetGpu()) return false;
    Gpu& gpu = dst->dd->GetGpu();
    struct Hold {  // (queued with the sprites: see GpuSprite)
        Hold() { t_spriteHold = true; }
        ~Hold() { t_spriteHold = false; }
    } hold;
    GpuGuard l(gpu);
    IDirect3DDevice9* dev = gpu.Ensure();
    if (!dev) return false;
    SpriteBatch& bt = BatchOf(gpu);
    if (gpu.spritesPending && (!bt.fill || !db->gpu || bt.rt != db->gpu->surf)) FlushSprites(gpu);
    GpuSurf* dg = Gpu2dTarget(gpu, dev, dst);
    if (!dg) return false;
    if (db->gpuStale) {  // the CPU's newer parts first, unless the fill covers them all (GpuBlt)
        RECT cover;
        const RECT bounds = {0, 0, db->w, db->h};
        if (IntersectRect(&cover, &db->gpuDirty, &bounds)) {
            bool covered = false;
            for (const RECT& c : clips) {
                RECT u;
                UnionRect(&u, &c, &cover);
                covered |= EqualRect(&u, &c) != 0;
            }
            if (!covered) UploadSurf(gpu, dev, dg);
            else db->gpuStale = false;
        } else {
            db->gpuStale = false;
        }
    }
    if (db->gpuStale) return false;
    // Quads of the colour, queued as the sprites are (one draw for a run of them; ColorFill
    // would be a call each).
    const D3DCOLOR c = PixelToARGB(f, value & f.ValueMask(), nullptr);
    if (!gpu.spritesPending) {
        bt.rt = dg->surf;
        bt.rt->AddRef();
        bt.fill = true;
        gpu.spritesPending = true;
    }
    for (const RECT& r : clips) {
        const float x0 = float(r.left) - 0.5f, y0 = float(r.top) - 0.5f, x1 = float(r.right) - 0.5f,
                    y1 = float(r.bottom) - 0.5f;
        const uint32_t X0 = Bits(x0), Y0 = Bits(y0), X1 = Bits(x1), Y1 = Bits(y1), Z = Bits(0.0f), W = Bits(1.0f);
        const uint32_t q[6][5] = {{X0, Y0, Z, W, c}, {X1, Y0, Z, W, c}, {X0, Y1, Z, W, c},
                                  {X0, Y1, Z, W, c}, {X1, Y0, Z, W, c}, {X1, Y1, Z, W, c}};
        bt.v.insert(bt.v.end(), &q[0][0], &q[0][0] + 30);
        if (dg->ms) dg->MsStale(r);
    }
    db->cpuStale = true;
    dg->serial = ++g_drawSerial;
    static bool logged;  // Gpu lock
    if (!logged) {
        logged = true;
        DD2D9_LOG("gpu2d: colour fills drawn on the GPU");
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
        ms = nullptr;
        if (msCopy) msCopy->Release();
        msCopy = nullptr;
        msNewer = msStale = false;
    }
}

IDirect3DSurface9* GpuNewestSurface(Buffer* b) {
    GpuSurf* g = b->gpu;
    if (!g || !g->gpu || g->depth || !g->surf || !b->cpuStale) return nullptr;
    if (IDirect3DDevice9* d = g->gpu->CurrentDevice()) Resolve(*g->gpu, d, g);
    g->gpu->CloseScene();
    return g->surf;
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
