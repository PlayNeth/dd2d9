// ddtest fuzz: random blits compared with a reference implementation.
#include "ddtest.h"

// A surface and a model of what it should contain.
struct FuzzSurface {
    IDirectDrawSurface7* s = nullptr;
    int w = 0, h = 0, bytes = 0;
    std::vector<uint32_t> px;  // expected pixels, row-major

    void Read(std::vector<uint32_t>& out) const {
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        out.assign(size_t(w) * h, 0);
        if (FAILED(s->Lock(nullptr, &d, DDLOCK_WAIT, nullptr))) return;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                memcpy(&out[size_t(y) * w + x], static_cast<uint8_t*>(d.lpSurface) + y * d.lPitch + x * bytes,
                       size_t(bytes));
        s->Unlock(nullptr);
    }
    void Write() {
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        if (FAILED(s->Lock(nullptr, &d, DDLOCK_WAIT, nullptr))) return;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                memcpy(static_cast<uint8_t*>(d.lpSurface) + y * d.lPitch + x * bytes, &px[size_t(y) * w + x],
                       size_t(bytes));
        s->Unlock(nullptr);
    }
};

// The source pixel each of a stretched blit's `n` destination pixels takes from `w` source
// ones, as measured on Windows XP: a shrink steps through the source in whole pixels with
// the remainder carried, a stretch samples at pixel centres (in 16.16 steps across, exactly
// down); mirrored, the far end's first; `edges` (a surface onto an overlapping part of
// itself), at the pixels' near edges.
static std::vector<int> StretchMap(int w, int n, bool mirror, bool edges, bool down) {
    std::vector<int> map(static_cast<size_t>(n));
    if (mirror || edges) {
        for (int i = 0; i < n; i++) map[size_t(i)] = int(int64_t(mirror ? n - 1 - i : i) * w / n);
    } else if (n < w) {
        int v = w / n / 2, sum = n / 2;
        for (int i = 0; i < n; i++) {
            map[size_t(i)] = v;
            v += w / n;
            sum += w % n;
            if (sum >= n) v++, sum -= n;
        }
    } else if (down) {
        for (int i = 0; i < n; i++) map[size_t(i)] = int((2 * int64_t(i) + 1) * w / (2 * int64_t(n)));
    } else {
        const uint32_t step = uint32_t((int64_t(w) << 16) / n);
        uint32_t pos = step >> 1;
        for (int i = 0; i < n; i++, pos += step) map[size_t(i)] = int(pos >> 16);
    }
    return map;
}

static uint32_t g_rng = 12345;
static uint32_t Rand() {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}
static int RandIn(int lo, int hi) { return lo + int(Rand() % uint32_t(hi - lo + 1)); }

// A colour key as a blit compares it: the masked value in lo..hi, or, a range of an RGB
// surface in video memory, each colour in its own (chan: the masks; as XP's driver compares one).
struct FuzzKey {
    uint32_t lo = 0, hi = 0;
    const uint32_t* chan = nullptr;
    bool Hit(uint32_t v, uint32_t keyMask) const {
        if (!chan) return (v & keyMask) >= lo && (v & keyMask) <= hi;
        for (int c = 0; c < 3; c++)
            if ((v & chan[c]) < (lo & chan[c]) || (v & chan[c]) > (hi & chan[c])) return false;
        return true;
    }
    // A value in it (with the bits outside the key mask as `v` has them).
    uint32_t In(uint32_t v, uint32_t keyMask) const {
        if (!chan) return (v & ~keyMask) | (lo + Rand() % (hi - lo + 1));
        v &= ~(chan[0] | chan[1] | chan[2]);
        for (int c = 0; c < 3; c++) {
            const uint32_t shift = uint32_t(__builtin_ctz(chan[c])), a = (lo & chan[c]) >> shift, b = (hi & chan[c]) >> shift;
            v |= (a + Rand() % (b - a + 1)) << shift;
        }
        return v;
    }
};

// Runs of key-range values and of random values, so that 16-byte chunks are
// sometimes all transparent, all opaque, or mixed.
// Bits outside the key mask (alpha, the top bit of 555) are random everywhere.
static void FuzzFill(FuzzSurface& f, uint32_t valueMask, uint32_t keyMask, const FuzzKey& key) {
    size_t i = 0;
    while (i < f.px.size()) {
        const int run = RandIn(1, 48);
        const bool keyed = Rand() % 2;
        for (int k = 0; k < run && i < f.px.size(); k++, i++) {
            uint32_t v = Rand() & valueMask;
            if (keyed) v = key.In(v, keyMask);
            f.px[i] = v & valueMask;
        }
    }
    f.Write();
}

int RunFuzz() {
    IDirectDraw7* dd = nullptr;
    HRESULT hr = DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    CHECK(SUCCEEDED(hr), "DirectDrawCreateEx -> 0x%08lx", hr);
    if (!dd) return 1;
    dd->SetCooperativeLevel(nullptr, DDSCL_NORMAL);

    struct Fmt {
        const char* name;
        DWORD bpp, flags, r, g, b;
        uint32_t keyMask;  // bits compared by color keys (no alpha / unused bits)
    };
    const Fmt fmts[] = {
        {"8-bit", 8, DDPF_RGB | DDPF_PALETTEINDEXED8, 0, 0, 0, 0xFF},
        {"16-bit 565", 16, DDPF_RGB, 0xF800, 0x07E0, 0x001F, 0xFFFF},
        {"16-bit 555", 16, DDPF_RGB, 0x7C00, 0x03E0, 0x001F, 0x7FFF},
        {"32-bit", 32, DDPF_RGB, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFFFF},
    };
    // Small surfaces; then surfaces as wide and as tall as they come; then small ones in video
    // memory, where key ranges are taken (ddraw.dll's software blitter, in system memory, has
    // none) and compared colour by colour.
    const struct {
        const char* name;
        int sizes[2][2];
        int iters, maxSw, maxSh, maxDw;
        DWORD memory;
    } passes[] = {
        {"", {{83, 41}, {97, 53}}, 3000, 70, 30, 90, DDSCAPS_SYSTEMMEMORY},
        {", 65535 wide", {{65535, 2}, {65535, 3}}, 150, 65535, 3, 65535, DDSCAPS_SYSTEMMEMORY},
        {", 65535 tall", {{2, 65535}, {3, 65535}}, 150, 3, 65535, 3, DDSCAPS_SYSTEMMEMORY},
        {", video memory", {{83, 41}, {97, 53}}, 3000, 70, 30, 90, DDSCAPS_VIDEOMEMORY},
    };
    for (const auto& pass : passes) {
        for (const Fmt& fm : fmts) {
            const uint32_t valueMask = fm.bpp == 32 ? 0xFFFFFFFFu : ((1u << fm.bpp) - 1);
            const bool video = pass.memory == DDSCAPS_VIDEOMEMORY;
            const uint32_t chan[3] = {fm.r, fm.g, fm.b};
            const bool channels = video && fm.r;  // (an RGB format's ranges there)
            // A key: one colour, or now and then a range: as a number, or (channels) each
            // colour's own, of up to `spread` steps of it.
            auto makeKey = [&](int oneIn, uint32_t spread) {
                FuzzKey k;
                k.lo = k.hi = Rand() & fm.keyMask;
                if (Rand() % uint32_t(oneIn)) return k;
                if (!channels) {
                    k.hi = std::min<uint32_t>(fm.keyMask, k.lo + Rand() % spread);
                    return k;
                }
                k.chan = chan;
                for (uint32_t m : chan) {
                    const uint32_t shift = uint32_t(__builtin_ctz(m)), most = m >> shift, a = (k.lo & m) >> shift;
                    k.hi = (k.hi & ~m) | (std::min<uint32_t>(most, a + Rand() % (spread / 64 + 2)) << shift);
                }
                return k;
            };
            FuzzSurface surf[2];
            const auto& sizes = pass.sizes;
            for (int k = 0; k < 2; k++) {
                DDSURFACEDESC2 d = {};
                d.dwSize = sizeof(d);
                d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
                d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | pass.memory;
                d.dwWidth = DWORD(sizes[k][0]);
                d.dwHeight = DWORD(sizes[k][1]);
                d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
                d.ddpfPixelFormat.dwFlags = fm.flags;
                d.ddpfPixelFormat.dwRGBBitCount = fm.bpp;
                d.ddpfPixelFormat.dwRBitMask = fm.r;
                d.ddpfPixelFormat.dwGBitMask = fm.g;
                d.ddpfPixelFormat.dwBBitMask = fm.b;
                hr = dd->CreateSurface(&d, &surf[k].s, nullptr);
                if (FAILED(hr)) {
                    CHECK(false, "%s: CreateSurface -> 0x%08lx", fm.name, hr);
                    return 1;
                }
                surf[k].w = sizes[k][0];
                surf[k].h = sizes[k][1];
                surf[k].bytes = int(fm.bpp / 8);
                surf[k].px.assign(size_t(surf[k].w) * surf[k].h, 0);
            }
            int mismatches = 0, blits = 0;
            char firstBad[200] = "";
            std::vector<uint32_t> got;
            for (int iter = 0; iter < pass.iters; iter++) {
                // Keys: a single color, or a range (DDCKEY_COLORSPACE).
                FuzzKey sk = makeKey(4, 300), dk = makeKey(3, 5000);
                if (iter % 40 == 0) {  // new contents now and then
                    FuzzFill(surf[0], valueMask, fm.keyMask, sk);
                    FuzzFill(surf[1], valueMask, fm.keyMask, dk);
                }
                const bool same = Rand() % 8 == 0;  // within one surface (overlapping copies)
                FuzzSurface& src = surf[same ? 1 : 0];
                FuzzSurface& dst = surf[1];
                // A range refused (DDERR_NOCOLORKEYHW in system memory: ddraw.dll's software
                // blitter has none): its low value alone, as a game falling back would set it.
                auto setKey = [&](IDirectDrawSurface7* s, DWORD which, FuzzKey& k) {
                    DDCOLORKEY c = {k.lo, k.hi};
                    if (FAILED(s->SetColorKey(which | (k.hi != k.lo ? DDCKEY_COLORSPACE : 0), &c))) {
                        c.dwColorSpaceHighValue = k.hi = k.lo;
                        k.chan = nullptr;
                        s->SetColorKey(which, &c);
                    }
                };
                setKey(src.s, DDCKEY_SRCBLT, sk);
                setKey(dst.s, DDCKEY_DESTBLT, dk);

                const int sw = RandIn(1, std::min(src.w, pass.maxSw)), sh = RandIn(1, std::min(src.h, pass.maxSh));
                const bool stretch = Rand() % 4 == 0;
                const int dw = stretch ? RandIn(1, std::min(dst.w, pass.maxDw)) : sw, dh = stretch ? RandIn(1, dst.h) : sh;
                RECT sr = {0, 0, sw, sh};
                OffsetRect(&sr, RandIn(0, src.w - sw), RandIn(0, src.h - sh));
                RECT dr = {0, 0, dw, dh};
                OffsetRect(&dr, RandIn(0, dst.w - dw), RandIn(0, dst.h - dh));

                const int keyMode = RandIn(0, 4);  // none, src, src override, dest, src + dest
                DWORD flags = DDBLT_WAIT;
                DDBLTFX fx = {};
                fx.dwSize = sizeof(fx);
                bool useSrc = false, useDst = false;
                FuzzKey used = sk;
                if (keyMode == 1 || keyMode == 4) {
                    flags |= DDBLT_KEYSRC;
                    useSrc = true;
                }
                if (keyMode == 2) {
                    // An override key is one colour: the high value is ignored.
                    flags |= DDBLT_KEYSRCOVERRIDE;
                    fx.ddckSrcColorkey.dwColorSpaceLowValue = Rand() % 2 ? sk.lo : (Rand() & valueMask);
                    fx.ddckSrcColorkey.dwColorSpaceHighValue = Rand();
                    used = FuzzKey();
                    used.lo = used.hi = fx.ddckSrcColorkey.dwColorSpaceLowValue & fm.keyMask;
                    useSrc = true;
                }
                if (keyMode == 3 || keyMode == 4) {
                    flags |= DDBLT_KEYDEST;
                    useDst = true;
                }
                const bool mirrorX = Rand() % 5 == 0, mirrorY = Rand() % 5 == 0;
                if (mirrorX || mirrorY) {
                    flags |= DDBLT_DDFX;
                    fx.dwDDFX = (mirrorX ? DDBLTFX_MIRRORLEFTRIGHT : 0) | (mirrorY ? DDBLTFX_MIRRORUPDOWN : 0);
                }

                // Reference, reading the source as it was before the blit.
                const std::vector<uint32_t> srcBefore = src.px;
                RECT both;
                const bool edges = same && IntersectRect(&both, &sr, &dr);
                const std::vector<int> xmap = StretchMap(sw, dw, mirrorX, edges, false), ymap = StretchMap(sh, dh, mirrorY, edges, true);
                for (int y = dr.top; y < dr.bottom; y++) {
                    const int sy = sr.top + ymap[size_t(y - dr.top)];
                    for (int x = dr.left; x < dr.right; x++) {
                        const int sx = sr.left + xmap[size_t(x - dr.left)];
                        const uint32_t v = srcBefore[size_t(sy) * src.w + sx];
                        if (useSrc && used.Hit(v, fm.keyMask)) continue;
                        if (useDst && !dk.Hit(dst.px[size_t(y) * dst.w + x], fm.keyMask)) continue;
                        dst.px[size_t(y) * dst.w + x] = v;
                    }
                }
                hr = dst.s->Blt(&dr, src.s, &sr, flags, &fx);
                blits++;
                dst.Read(got);
                if (FAILED(hr) || got != dst.px) {
                    if (!mismatches)
                        sprintf(firstBad, "hr 0x%08lx, %ldx%ld -> %ldx%ld, keys %d, mirror %d%d, same %d", hr,
                                sr.right - sr.left, sr.bottom - sr.top, dr.right - dr.left, dr.bottom - dr.top, keyMode,
                                mirrorX, mirrorY, same);
                    mismatches++;
                    dst.px = got;  // continue from what is there
                }
            }
            CHECK(mismatches == 0, "%s%s: %d random blits match the reference (%d mismatches%s%s)", fm.name, pass.name, blits,
                  mismatches, mismatches ? "; first: " : "", firstBad);
            surf[0].s->Release();
            surf[1].s->Release();
        }
    }
    dd->Release();
    return 0;
}
