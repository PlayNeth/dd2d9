// Native Linux AddressSanitizer + UndefinedBehaviorSanitizer harness for dd2d9's pixel conversion,
// software blitter (blitcore.cpp), FourCC codecs (fourcc.cpp), colour transform and overlay weights
// (convert.cpp). Exercises tight/odd widths, unaligned pitches, overlapping self-blits, colour keys/ranges,
// stretching, mirroring, 1/2/4/8/16/24/32-bit formats, and all DXT1-5 / YUY2 / UYVY / YV12 / I420 paths so ASan catches any byte-offset overrun.
#include "presentpacer.h"
#include "blitint.h"
#include "convert.h"
#include "fourcc.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace dd2d9 {

static Format MakeRgb(DWORD bpp, DWORD r, DWORD g, DWORD b, DWORD a = 0) {
    Format f;
    f.bpp = bpp; f.r = r; f.g = g; f.b = b; f.a = a;
    return f;
}

static Format MakePal(DWORD bpp) {
    Format f;
    f.bpp = bpp;
    if (bpp == 8) f.pal8 = true;
    else f.palLow = true;
    return f;
}

static Format MakeFourCC(DWORD cc, DWORD bpp) {
    Format f;
    f.fourcc = true;
    f.fourCC = cc;
    f.bpp = bpp;
    return f;
}

static uint32_t Rng(uint32_t& s) {
    s = s * 1664525u + 1013904223u;
    return s;
}

struct OwnedBuf {
    std::vector<uint8_t> mem;
    Buffer b;
    OwnedBuf(int w, int h, const Format& f, int extraPitch = 0, bool negPitch = false) {
        b.w = w; b.h = h; b.fmt = f;
        LONG row = 0;
        if (f.BlockCompressed()) {
            LONG bw = LONG((w + 3) & ~3);
            row = f.fourCC == MAKEFOURCC('D', 'X', 'T', '1') ? bw / 2 : bw;
            int bh = (h + 3) / 4;
            b.pitch = row;
            mem.resize(size_t(bh) * size_t(row * 4));
            b.bits = mem.data();
        } else if (f.Planar()) {
            row = LONG(((w + 1) & ~1) + extraPitch);
            b.pitch = row;
            int hh = (h + 1) / 2;
            mem.resize(size_t(row) * size_t(h) + 2 * size_t(row / 2) * size_t(hh));
            b.bits = mem.data();
        } else {
            row = LONG(f.RowBytes(DWORD(w))) + extraPitch;
            b.pitch = negPitch ? -row : row;
            mem.resize(size_t(row) * size_t(h));
            b.bits = negPitch ? (mem.data() + size_t(row) * size_t(h - 1)) : mem.data();
        }
    }
    void FillRand(uint32_t& seed) {
        for (auto& v : mem) v = uint8_t(Rng(seed) >> 24);
    }
};

static int g_checks = 0;

static void Expect(bool ok, const char* what, DWORD bpp, int a, int b) {
    if (!ok) {
        fprintf(stderr, "FAIL %s bpp=%u (%d, %d)\n", what, bpp, a, b);
        std::abort();
    }
    g_checks++;
}

static void TestRowConverters(uint32_t& seed) {
    PALETTEENTRY pal[256];
    for (int i = 0; i < 256; i++) {
        pal[i].peRed = uint8_t(i);
        pal[i].peGreen = uint8_t(255 - i);
        pal[i].peBlue = uint8_t((i * 7) & 255);
        pal[i].peFlags = uint8_t((i * 13) & 255);
    }
    const Format fmts[] = {
        MakePal(1), MakePal(2), MakePal(4), MakePal(8),
        MakeRgb(16, 0xF800, 0x07E0, 0x001F),
        MakeRgb(16, 0x7C00, 0x03E0, 0x001F),
        MakeRgb(16, 0x7C00, 0x03E0, 0x001F, 0x8000),
        MakeRgb(16, 0x0F00, 0x00F0, 0x000F, 0xF000),
        MakeRgb(16, 0x001F, 0x07E0, 0xF800),
        MakeRgb(24, 0xFF0000, 0x00FF00, 0x0000FF),
        MakeRgb(24, 0x0000FF, 0x00FF00, 0xFF0000),
        MakeRgb(32, 0xFF0000, 0x00FF00, 0x0000FF),
        MakeRgb(32, 0xFF0000, 0x00FF00, 0x0000FF, 0xFF000000u),
        MakeRgb(32, 0x0000FF, 0x00FF00, 0xFF0000, 0xFF000000u),
        MakeRgb(8, 0xE0, 0x1C, 0x03),
    };
    const int widths[] = {1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65};
    for (const Format& f : fmts) {
        for (int w : widths) {
            std::vector<uint8_t> src(f.RowBytes(DWORD(w)));
            for (auto& b : src) b = uint8_t(Rng(seed) >> 24);
            std::vector<uint32_t> dst(static_cast<size_t>(w));
            for (int keyed = 0; keyed < 2; keyed++) {
                RowConverter rc(f, pal, keyed != 0, Rng(seed) & f.KeyMask(), f.Palettized() && keyed);
                rc.Run(src.data(), dst.data(), w);
                g_checks++;
            }
            if (!f.Palettized()) {
                RowPacker rp;
                rp.Prepare(f);
                std::vector<uint8_t> packed(f.RowBytes(DWORD(w)));
                rp.Run(dst.data(), packed.data(), w, 0);
                // Verify RowPacker matches scalar One() pixel-for-pixel
                for (int x = 0; x < w; x++) {
                    uint32_t got = ReadPixel(packed.data() + x * f.Bytes(), f.Bytes());
                    uint32_t want = rp.One(dst[size_t(x)]);
                    if (got != want) {
                        fprintf(stderr, "FAIL RowPacker mismatch bpp=%u w=%d x=%d got=%08x want=%08x\n",
                                f.bpp, w, x, got, want);
                        std::abort();
                    }
                }
                g_checks++;
            }
        }
    }
}

static void TestBlitCore(uint32_t& seed) {
    PALETTEENTRY pal[256];
    for (int i = 0; i < 256; i++) {
        pal[i].peRed = uint8_t(i);
        pal[i].peGreen = uint8_t((i * 3) & 255);
        pal[i].peBlue = uint8_t((i * 5) & 255);
        pal[i].peFlags = 0;
    }
    const Format fmts[] = {
        MakePal(8),
        MakeRgb(16, 0xF800, 0x07E0, 0x001F),
        MakeRgb(16, 0x7C00, 0x03E0, 0x001F),
        MakeRgb(24, 0xFF0000, 0x00FF00, 0x0000FF),
        MakeRgb(32, 0xFF0000, 0x00FF00, 0x0000FF),
        MakeRgb(32, 0xFF0000, 0x00FF00, 0x0000FF, 0xFF000000u),
    };
    const int sizes[][2] = {{1, 1}, {3, 5}, {17, 13}, {33, 19}, {65, 31}};
    for (const Format& sf : fmts) {
        for (const Format& df : fmts) {
            for (const auto& sz : sizes) {
                int w = sz[0], h = sz[1];
                OwnedBuf sb(w, h, sf, int(Rng(seed) % 5));
                OwnedBuf db(w + 4, h + 4, df, int(Rng(seed) % 5));
                sb.FillRand(seed);
                db.FillRand(seed);

                // FillCore across odd rects
                Surface surf;
                surf.buf = &db.b;
                RECT fr = {1, 1, w + 3, h + 3};
                surf.FillCore(&fr, Rng(seed));

                // Same-size, stretched, mirrored, keyed, and clipped blits
                BlitParams bp;
                bp.spal = pal;
                bp.dpal = pal;
                bp.mirrorX = (Rng(seed) & 1) != 0;
                bp.mirrorY = (Rng(seed) & 1) != 0;
                if (Rng(seed) & 1) {
                    KeyRange kr{true, Rng(seed) & sf.KeyMask(), Rng(seed) & sf.KeyMask()};
                    bp.srcKey = Masked(kr, sf);
                }
                if (Rng(seed) & 1) {
                    KeyRange kr{true, Rng(seed) & df.KeyMask(), Rng(seed) & df.KeyMask()};
                    bp.dstKey = Masked(kr, df);
                }
                RECT sr = {0, 0, w, h};
                RECT dr = {0, 0, w + 4, h + 4};
                std::vector<RECT> clips = {{0, 0, (w + 4) / 2 + 1, h + 4}, {(w + 4) / 2, 1, w + 4, h + 3}};
                DrawBlit(&db.b, dr, &sb.b, sr, bp, clips);
                g_checks++;
            }
        }
        // Overlapping self-blit (same memory, all directions + mirror), checked against the
        // same blit from a copy of the surface taken before it
        BlitParams bp;
        bp.spal = pal; bp.dpal = pal;
        for (int dy = -3; dy <= 3; dy += 3) {
            for (int dx = -3; dx <= 3; dx += 3) {
                OwnedBuf self(37, 29, sf, 3);
                self.FillRand(seed);
                OwnedBuf before(37, 29, sf, 3), want(37, 29, sf, 3);
                before.mem = self.mem;
                want.mem = self.mem;
                RECT sr = {4, 4, 30, 22};
                RECT dr = {4 + dx, 4 + dy, 30 + dx, 22 + dy};
                std::vector<RECT> clips = {dr};
                bp.mirrorX = dx < 0;
                bp.mirrorY = dy < 0;
                DrawBlit(&self.b, dr, &self.b, sr, bp, clips);
                DrawBlit(&want.b, dr, &before.b, sr, bp, clips);
                Expect(self.mem == want.mem, "overlapping self-blit", sf.bpp, dx, dy);
            }
        }
    }
}

static void TestFourCC(uint32_t& seed) {
    const Format fmts[] = {
        MakeFourCC(MAKEFOURCC('D', 'X', 'T', '1'), 8),
        MakeFourCC(MAKEFOURCC('D', 'X', 'T', '2'), 8),
        MakeFourCC(MAKEFOURCC('D', 'X', 'T', '3'), 8),
        MakeFourCC(MAKEFOURCC('D', 'X', 'T', '4'), 8),
        MakeFourCC(MAKEFOURCC('D', 'X', 'T', '5'), 8),
        MakeFourCC(MAKEFOURCC('Y', 'U', 'Y', '2'), 16),
        MakeFourCC(MAKEFOURCC('U', 'Y', 'V', 'Y'), 16),
        MakeFourCC(MAKEFOURCC('Y', 'V', '1', '2'), 12),
        MakeFourCC(MAKEFOURCC('I', '4', '2', '0'), 12),
    };
    const int sizes[][2] = {{4, 4}, {6, 6}, {12, 8}, {17, 13}, {20, 16}, {36, 28}};
    for (const Format& f : fmts) {
        for (const auto& sz : sizes) {
            int w = sz[0], h = sz[1];
            if (f.Planar() && ((w & 1) || (h & 1))) continue;
            if (f.Yuv() && (w & 1)) continue;
            OwnedBuf b(w, h, f);
            b.FillRand(seed);
            std::vector<uint8_t> argb(size_t(w) * size_t(h) * 4);
            DecodeFourCC(&b.b, argb.data(), LONG(w * 4));
            ArgbWindow win{argb.data(), LONG(w * 4), 0, 0};
            if (f.Yuv() || f.Planar()) {
                MarkYuvKey(&b.b, win, Rng(seed), Rng(seed), 0, h, 0, w);
                FourCCKeyToArgb(f.fourCC, Rng(seed));
            } else {
                FourCCKeyToArgb(f.fourCC, Rng(seed) & 0xFFFFu);
            }
            RECT all = {0, 0, w, h};
            EncodeFourCC(win, &b.b, all);
            if (f.Yuv() || f.Planar()) {
                // Reference scalar YUV encoding (matching BT.601 video levels in fourcc.cpp).
                OwnedBuf scalar(w, h, f);
                scalar.mem = b.mem;
                auto clamp8 = [](int v) -> uint8_t { return uint8_t(v < 0 ? 0 : v > 255 ? 255 : v); };
                auto px = [&](int pxX, int pxY) {
                    uint32_t c;
                    memcpy(&c, argb.data() + (size_t(pxY) * w + pxX) * 4, 4);
                    return c;
                };
                if (f.Yuv()) {
                    const bool uyvy = f.fourCC == MAKEFOURCC('U', 'Y', 'V', 'Y');
                    const int y0o = uyvy ? 1 : 0, uo = uyvy ? 0 : 1, y1o = uyvy ? 3 : 2, vo = uyvy ? 2 : 3;
                    for (int sy = 0; sy < h; sy++) {
                        uint8_t* row = scalar.b.bits + size_t(sy) * scalar.b.pitch;
                        for (int sx = 0; sx < w; sx += 2) {
                            auto luma = [&](int x, int* yv, int* uv, int* vv) {
                                uint32_t c = px(x, sy);
                                int R = int((c >> 16) & 255), G = int((c >> 8) & 255), B = int(c & 255);
                                *yv = ((66 * R + 129 * G + 25 * B + 128) >> 8) + 16;
                                *uv = ((-38 * R - 74 * G + 112 * B + 128) >> 8) + 128;
                                *vv = ((112 * R - 94 * G - 18 * B + 128) >> 8) + 128;
                            };
                            int ya, ua, va, yb, ub, vb;
                            luma(sx, &ya, &ua, &va);
                            luma(sx + 1, &yb, &ub, &vb);
                            row[sx * 2 + y0o] = clamp8(ya);
                            row[sx * 2 + y1o] = clamp8(yb);
                            row[sx * 2 + uo] = clamp8((ua + ub + 1) / 2);
                            row[sx * 2 + vo] = clamp8((va + vb + 1) / 2);
                        }
                    }
                } else {
                    const LONG cp = scalar.b.pitch / 2;
                    uint8_t* yp = scalar.b.bits;
                    uint8_t* first = scalar.b.bits + size_t(scalar.b.pitch) * h;
                    uint8_t* second = first + size_t(cp) * ((h + 1) / 2);
                    const bool yv12 = f.fourCC == MAKEFOURCC('Y', 'V', '1', '2');
                    uint8_t* vp = yv12 ? first : second;
                    uint8_t* up = yv12 ? second : first;
                    for (int sy = 0; sy < h; sy += 2)
                        for (int sx = 0; sx < w; sx += 2) {
                            int us = 0, vs = 0;
                            for (int dy = 0; dy < 2; dy++)
                                for (int dx = 0; dx < 2; dx++) {
                                    uint32_t c = px(sx + dx, sy + dy);
                                    int R = int((c >> 16) & 255), G = int((c >> 8) & 255), B = int(c & 255);
                                    yp[size_t(sy + dy) * scalar.b.pitch + sx + dx] = clamp8(((66 * R + 129 * G + 25 * B + 128) >> 8) + 16);
                                    us += ((-38 * R - 74 * G + 112 * B + 128) >> 8) + 128;
                                    vs += ((112 * R - 94 * G - 18 * B + 128) >> 8) + 128;
                                }
                            up[size_t(sy / 2) * cp + sx / 2] = clamp8((us + 2) / 4);
                            vp[size_t(sy / 2) * cp + sx / 2] = clamp8((vs + 2) / 4);
                        }
                }
                Expect(b.mem == scalar.mem, "SSE2 YUV encode vs scalar", f.bpp, w, h);
            }
            // Block and plane copies, from another surface and overlapping within one (each
            // direction, checked against the same copy from a copy of the surface)
            if (w >= 16 && h >= 16 && (f.BlockCompressed() || f.Planar())) {
                const int step = f.BlockCompressed() ? 4 : 2;
                for (int dy = -step; dy <= step; dy += step) {
                    for (int dx = -step; dx <= step; dx += step) {
                        OwnedBuf self(w, h, f), before(w, h, f), want(w, h, f);
                        self.FillRand(seed);
                        before.mem = self.mem;
                        want.mem = self.mem;
                        const RECT s = {4, 4, 12, 12}, d = {4 + dx, 4 + dy, 12 + dx, 12 + dy};
                        if (f.BlockCompressed()) {
                            CopyBlocks(&self.b, d, &self.b, s);
                            CopyBlocks(&want.b, d, &before.b, s);
                        } else {
                            CopyPlanar(&self.b, d, &self.b, s);
                            CopyPlanar(&want.b, d, &before.b, s);
                        }
                        Expect(self.mem == want.mem, "overlapping block or plane copy", f.bpp, dx, dy);
                    }
                }
            }
            g_checks++;
        }
    }
}

static void TestPaletteSearch(uint32_t& seed) {
    PALETTEENTRY pal[256];
    for (int i = 0; i < 256; i++) {
        // Include deliberate duplicates to verify lowest-index tie breaking.
        if (i > 0 && (i & 31) == 0) pal[i] = pal[i - 16];
        else {
            pal[i].peRed = uint8_t(Rng(seed) >> 24);
            pal[i].peGreen = uint8_t(Rng(seed) >> 24);
            pal[i].peBlue = uint8_t(Rng(seed) >> 24);
            pal[i].peFlags = 0;
        }
    }
    int16_t rg[512], bz[512];
    BuildPaletteSearch(pal, rg, bz);
    for (int t = 0; t < 4096; t++) {
        const int r = int(Rng(seed) & 255), g = int(Rng(seed) & 255), b = int(Rng(seed) & 255);
        int best = 0, bd = INT_MAX;
        for (int i = 0; i < 256; i++) {
            const int dr = r - pal[i].peRed, dg = g - pal[i].peGreen, db = b - pal[i].peBlue;
            const int dd = dr * dr + dg * dg + db * db;
            if (dd < bd) bd = dd, best = i;
        }
        const int got = NearestPaletteEntry(rg, bz, r, g, b);
        Expect(got == best, "NearestPaletteEntry vs scalar", 8, got, best);
    }
}

static void TestFourCCParity(uint32_t& seed) {
    // 1. MarkYuvKey parity across planar and packed formats, odd widths, sub-rects, and lo > hi.
    const Format yuvFmts[] = {
        MakeFourCC(MAKEFOURCC('Y', 'U', 'Y', '2'), 16),
        MakeFourCC(MAKEFOURCC('U', 'Y', 'V', 'Y'), 16),
        MakeFourCC(MAKEFOURCC('Y', 'V', '1', '2'), 12),
        MakeFourCC(MAKEFOURCC('I', '4', '2', '0'), 12),
    };
    const int yuvSizes[][2] = {{1, 1}, {5, 3}, {11, 7}, {17, 5}, {25, 9}, {36, 10}};
    for (const Format& f : yuvFmts) {
        for (const auto& sz : yuvSizes) {
            int w = sz[0], h = sz[1];
            if (f.Planar() && ((w & 1) || (h & 1))) continue;
            OwnedBuf b(w, h, f);
            b.FillRand(seed);
            const bool uyvy = f.fourCC == MAKEFOURCC('U', 'Y', 'V', 'Y');
            const int y0o = uyvy ? 1 : 0, uo = uyvy ? 0 : 1, y1o = uyvy ? 3 : 2, vo = uyvy ? 2 : 3;
            const bool lastAlone = f.Yuv() && (w & 1) && b.b.pitch < LONG(w + 1) * 2;
            const int x0 = std::min(1, w - 1), x1 = w;
            const int y0 = 0, y1 = h;
            for (int mode = 0; mode < 3; mode++) {
                DWORD lo = Rng(seed), hi = Rng(seed);
                if (mode == 1) hi = lo;  // exact single key
                if (mode == 2) lo = 0xFFFFFFu, hi = 0x000000u;  // lo > hi clamped to lo
                std::vector<uint8_t> gotMem(size_t(w) * size_t(h) * 4, 0x5A);
                std::vector<uint8_t> refMem = gotMem;
                ArgbWindow gotW{gotMem.data(), LONG(w * 4), 0, 0};
                MarkYuvKey(&b.b, gotW, lo, hi, y0, y1, x0, x1);

                auto keyYuv = [&](DWORD key, int* ky, int* ku, int* kv) {
                    if (f.Yuv()) {
                        const uint8_t p[4] = {uint8_t(key), uint8_t(key >> 8), uint8_t(key >> 16), uint8_t(key >> 24)};
                        *ky = p[y0o], *ku = p[uo], *kv = p[vo];
                    } else {
                        *ky = int(key & 255), *ku = int((key >> 8) & 255), *kv = int((key >> 16) & 255);
                    }
                };
                int ly, lu, lv, hy, hu, hv;
                keyYuv(lo, &ly, &lu, &lv);
                keyYuv(hi, &hy, &hu, &hv);
                hy = std::max(hy, ly), hu = std::max(hu, lu), hv = std::max(hv, lv);
                auto in = [&](int yy, int uu, int vv) { return yy >= ly && yy <= hy && uu >= lu && uu <= hu && vv >= lv && vv <= hv; };
                for (int y = y0; y < y1; y++) {
                    for (int x = x0; x < x1; x++) {
                        bool k = false;
                        if (f.Planar()) {
                            const LONG cp = b.b.pitch / 2;
                            const uint8_t* yp = b.b.bits;
                            const uint8_t* first = b.b.bits + size_t(b.b.pitch) * h;
                            const uint8_t* second = first + size_t(cp) * ((h + 1) / 2);
                            const bool yv12 = f.fourCC == MAKEFOURCC('Y', 'V', '1', '2');
                            const uint8_t* up = yv12 ? second : first;
                            const uint8_t* vp = yv12 ? first : second;
                            k = in(yp[size_t(y) * b.b.pitch + x], up[size_t(y / 2) * cp + x / 2], vp[size_t(y / 2) * cp + x / 2]);
                        } else {
                            const uint8_t* p = b.b.bits + size_t(y) * b.b.pitch + size_t(x & ~1) * 2;
                            const int yy = (x & 1) ? p[y1o] : p[y0o];
                            const bool alone = (x | 1) >= w && lastAlone;
                            k = alone ? in(p[y0o], 128, 128) : in(yy, p[uo], p[vo]);
                        }
                        uint32_t px;
                        memcpy(&px, refMem.data() + (size_t(y) * w + x) * 4, 4);
                        px = (px & 0x00FFFFFFu) | (k ? 0u : 0xFF000000u);
                        memcpy(refMem.data() + (size_t(y) * w + x) * 4, &px, 4);
                    }
                }
                Expect(gotMem == refMem, "SSE2 MarkYuvKey vs scalar", f.bpp, w, mode);
            }
        }
    }

    // 2. DXT1-5 EncodeColour parity vs scalar reference.
    auto from565 = [](uint16_t c, int* r, int* g, int* b) {
        int r5 = c >> 11, g6 = (c >> 5) & 63, b5 = c & 31;
        *r = (r5 << 3) | (r5 >> 2); *g = (g6 << 2) | (g6 >> 4); *b = (b5 << 3) | (b5 >> 2);
    };
    auto to565 = [](int r, int g, int b) {
        return uint16_t((((r * 31 + 127) / 255) << 11) | (((g * 63 + 127) / 255) << 5) | ((b * 31 + 127) / 255));
    };
    auto dist = [](uint32_t x, uint32_t y) {
        int dr = int((x >> 16) & 255) - int((y >> 16) & 255);
        int dg = int((x >> 8) & 255) - int((y >> 8) & 255);
        int db = int(x & 255) - int(y & 255);
        return dr * dr + dg * dg + db * db;
    };
    const DWORD dxtCcs[] = {MAKEFOURCC('D', 'X', 'T', '1'), MAKEFOURCC('D', 'X', 'T', '2'), MAKEFOURCC('D', 'X', 'T', '3'),
                            MAKEFOURCC('D', 'X', 'T', '4'), MAKEFOURCC('D', 'X', 'T', '5')};
    for (DWORD cc : dxtCcs) {
        const Format f = MakeFourCC(cc, 8);
        const bool dxt1 = cc == MAKEFOURCC('D', 'X', 'T', '1');
        OwnedBuf b(16, 16, f);
        std::vector<uint8_t> argb(16 * 16 * 4);
        for (int i = 0; i < 256; i++) {
            uint32_t c = Rng(seed);
            if (dxt1 && (i & 7) == 0) c &= 0x00FFFFFFu;  // exercise 3-colour transparent mode
            memcpy(argb.data() + i * 4, &c, 4);
        }
        ArgbWindow win{argb.data(), 16 * 4, 0, 0};
        RECT all = {0, 0, 16, 16};
        EncodeFourCC(win, &b.b, all);
        const int bs = dxt1 ? 8 : 16;
        for (int by = 0; by < 4; by++) {
            for (int bx = 0; bx < 4; bx++) {
                uint32_t px[16];
                for (int y = 0; y < 4; y++)
                    for (int x = 0; x < 4; x++)
                        memcpy(&px[y * 4 + x], argb.data() + ((by * 4 + y) * 16 + bx * 4 + x) * 4, 4);
                const uint8_t* blk = b.b.bits + size_t(by) * 4 * size_t(b.b.pitch) + size_t(bx) * bs + (dxt1 ? 0 : 8);
                bool transparent = false;
                int ia = -1, ib = -1, farthest = -1;
                for (int i = 0; i < 16; i++) {
                    if (dxt1 && (px[i] >> 24) < 128) { transparent = true; continue; }
                    if (ia < 0) ia = ib = i, farthest = 0;
                    for (int j = 0; j < i; j++) {
                        if (dxt1 && (px[j] >> 24) < 128) continue;
                        if (int dd = dist(px[i], px[j]); dd > farthest) farthest = dd, ia = i, ib = j;
                    }
                }
                int hi[3] = {0, 0, 0}, lo[3] = {0, 0, 0};
                if (ia >= 0) {
                    for (int k = 0; k < 3; k++) {
                        hi[k] = int((px[ia] >> (16 - 8 * k)) & 255);
                        lo[k] = int((px[ib] >> (16 - 8 * k)) & 255);
                    }
                }
                uint16_t c0 = to565(hi[0], hi[1], hi[2]), c1 = to565(lo[0], lo[1], lo[2]);
                if (transparent ? c0 > c1 : c0 < c1) std::swap(c0, c1);
                int r[4], g[4], bl[4];
                from565(c0, &r[0], &g[0], &bl[0]);
                from565(c1, &r[1], &g[1], &bl[1]);
                uint32_t pal[4];
                if (!dxt1 || c0 > c1) {
                    r[2] = (2 * r[0] + r[1] + 1) / 3; r[3] = (r[0] + 2 * r[1] + 1) / 3;
                    g[2] = (2 * g[0] + g[1] + 1) / 3; g[3] = (g[0] + 2 * g[1] + 1) / 3;
                    bl[2] = (2 * bl[0] + bl[1] + 1) / 3; bl[3] = (bl[0] + 2 * bl[1] + 1) / 3;
                } else {
                    r[2] = (r[0] + r[1]) / 2; g[2] = (g[0] + g[1]) / 2; bl[2] = (bl[0] + bl[1]) / 2;
                    r[3] = g[3] = bl[3] = 0;
                }
                for (int i = 0; i < 4; i++) pal[i] = 0xFF000000u | (uint32_t(r[i]) << 16) | (uint32_t(g[i]) << 8) | uint32_t(bl[i]);
                const int colours = (dxt1 && c0 <= c1) ? 3 : 4;
                uint32_t wantIdx = 0;
                for (int i = 0; i < 16; i++) {
                    int best = 0;
                    if (dxt1 && transparent && (px[i] >> 24) < 128) best = 3;
                    else {
                        int bd = dist(px[i], pal[0]);
                        for (int k = 1; k < colours; k++)
                            if (int dd = dist(px[i], pal[k]); dd < bd) bd = dd, best = k;
                    }
                    wantIdx |= uint32_t(best) << (2 * i);
                }
                uint32_t gotIdx = uint32_t(blk[4]) | (uint32_t(blk[5]) << 8) | (uint32_t(blk[6]) << 16) | (uint32_t(blk[7]) << 24);
                Expect(gotIdx == wantIdx, "SSE2 DXT EncodeColour vs scalar", f.bpp, int(bx), int(by));
            }
        }
    }
}

// ColorRows against the transform worked out a channel at a time: transforms as the colour
// controls make them and beyond (all of it clamped), odd widths, a pitch and an odd start.
static void TestColorRows(uint32_t& seed) {
    const auto unit = [&seed] { return float(Rng(seed) >> 8) / float(1 << 24); };
    for (int t = 0; t < 40; t++) {
        float m[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
        const float reach = t < 20 ? 2.0f : 8.0f;
        if (t)
            for (auto& row : m) {
                for (int k = 0; k < 3; k++) row[k] = (unit() * 2 - 1) * reach;
                row[3] = unit() * 2 - 1;
            }
        int32_t table[3][3][256], offset[3];
        for (int c = 0; c < 3; c++) {
            for (int k = 0; k < 3; k++)
                for (int v = 0; v < 256; v++) table[c][k][v] = int32_t(std::lround(double(m[c][k]) * v * 65536.0));
            offset[c] = int32_t(std::lround(double(m[c][3]) * 255.0 * 65536.0)) + 32768;
        }
        for (int w : {1, 2, 3, 4, 5, 7, 8, 15, 33, 257}) {
            const int pitch = w + int(Rng(seed) >> 24) % 4, h = 3, at = int(Rng(seed) >> 24) % 4;
            std::vector<uint32_t> got(size_t(at + pitch * (h - 1) + w), 0);
            for (auto& v : got) v = Rng(seed) ^ (Rng(seed) >> 16);
            std::vector<uint32_t> want = got;
            ColorRows(got.data() + at, pitch, w, h, m);
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    uint32_t& p = want[size_t(at + y * pitch + x)];
                    const uint32_t v = p, in[3] = {(v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF};
                    p = v & 0xFF000000u;
                    for (int c = 0; c < 3; c++) {
                        const int32_t sum = table[c][0][in[0]] + table[c][1][in[1]] + table[c][2][in[2]] + offset[c];
                        p |= uint32_t(sum <= 0 ? 0 : sum >= (255 << 16) ? 255 : sum >> 16) << (16 - 8 * c);
                    }
                }
            Expect(got == want, "ColorRows vs scalar", 32, w, t);
        }
    }
}

// AlphaRow against PixelToARGB, KeyRow against KeyHits: every kind of format, odd widths, odd
// addresses, nothing written past the row.
static void TestAlphaAndKeyRows(uint32_t& seed) {
    Format a8, a8l8, a4l4, l8;
    a8.alphaOnly = true, a8.bpp = 8, a8.a = 0xFF;
    a8l8.lum = true, a8l8.bpp = 16, a8l8.r = 0xFF, a8l8.a = 0xFF00;
    a4l4.lum = true, a4l4.bpp = 8, a4l4.r = 0x0F, a4l4.a = 0xF0;
    l8.lum = true, l8.bpp = 8, l8.r = 0xFF;
    const Format fmts[] = {
        a8, a8l8, a4l4, l8, MakePal(8), MakeRgb(8, 0xE0, 0x1C, 0x03),
        MakeRgb(16, 0xF800, 0x07E0, 0x001F),
        MakeRgb(16, 0x7C00, 0x03E0, 0x001F, 0x8000),
        MakeRgb(16, 0x0F00, 0x00F0, 0x000F, 0xF000),
        MakeRgb(16, 0x00E0, 0x001C, 0x0003, 0xFF00),
        MakeRgb(16, 0x001F, 0x03E0, 0, 0xFC00),
        MakeRgb(16, 0xF800, 0x07C0, 0x0001, 0x003E),
        MakeRgb(16, 0x001F, 0x03E0, 0, 0x5400),  // (bits apart, and more of them than the format has)
        MakeRgb(16, 0x001F, 0x03E0, 0, 0xFF000),
        MakeRgb(24, 0x3F000, 0x00FC0, 0x0003F, 0xFC0000),
        MakeRgb(32, 0xFF0000, 0x00FF00, 0x0000FF),
        MakeRgb(32, 0xFF0000, 0x00FF00, 0x0000FF, 0xFF000000u),
        MakeRgb(32, 0xFF000000u, 0xFF0000, 0x00FF00, 0x0000FF),
        MakeRgb(32, 0x3FF, 0xFFC00, 0x3FF00000, 0xC0000000u),
    };
    for (const Format& f : fmts) {
        const DWORD bytes = f.Bytes();
        for (int w : {1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 33, 67, 130})
            for (int at = 0; at < 4; at++) {
                std::vector<uint8_t> src(size_t(at) + size_t(w) * bytes);
                for (auto& b : src) b = uint8_t(Rng(seed) >> 24);
                const uint8_t* const row = src.data() + at;
                std::vector<uint32_t> alpha(size_t(at + w), 0x5A5A5A5Au), wantAlpha = alpha;
                AlphaRow(f, row, alpha.data() + at, w);
                for (int x = 0; x < w; x++)
                    wantAlpha[size_t(at + x)] = PixelToARGB(f, ReadPixel(row + size_t(x) * bytes, bytes), nullptr) & 0xFF000000u;
                Expect(alpha == wantAlpha, "AlphaRow vs PixelToARGB", f.bpp, w, at);
                // One of the row's own pixels, a range up from it, any range.
                const uint32_t one = ReadPixel(row + size_t(w / 2) * bytes, bytes);
                const KeyRange ranges[] = {{true, one, one}, {true, one, one | Rng(seed)}, {true, Rng(seed), Rng(seed)}};
                for (const KeyRange& r : ranges) {
                    const BlitKey key = Masked(r, f);
                    std::vector<uint8_t> keyed(size_t(at + w), 0x5A), wantKeyed = keyed;
                    KeyRow(key, row, bytes, w, keyed.data() + at);
                    for (int x = 0; x < w; x++)
                        wantKeyed[size_t(at + x)] = KeyHits(key, ReadPixel(row + size_t(x) * bytes, bytes)) ? 0xFF : 0;
                    Expect(keyed == wantKeyed, "KeyRow vs KeyHits", f.bpp, w, at);
                }
            }
    }
}

// WeightRow against an overlay's weight worked out a texel at a time.
static void TestWeightRow(uint32_t& seed) {
    const float scales[][2] = {{1, 0}, {-1, 1}, {0, 1}, {0, 0.37f}, {1.7f, -0.3f}, {-2.5f, 2.1f}};
    for (const auto& s : scales)
        for (float edge : {-1.0f, 0.0f, 0.5f, 128.0f / 255.0f, 1.0f})
            for (int w : {1, 2, 3, 4, 5, 6, 7, 8, 9, 31, 64, 259})
                for (int own = 0; own < 2; own++) {
                    const int at = int(Rng(seed) >> 24) % 4;
                    std::vector<uint32_t> got(size_t(at + w), 0), alpha(size_t(w), 0);
                    for (auto& v : got) v = Rng(seed) ^ (Rng(seed) >> 16);
                    for (auto& v : alpha) v = Rng(seed) & 0xFF000000u;
                    std::vector<uint8_t> keys[3];
                    const uint8_t* keyed[3];
                    for (int k = 0; k < 3; k++) {
                        keys[k].assign(size_t(w + 2), 0);  // (none before the first and after the last)
                        for (int x = 1; x <= w; x++) keys[k][size_t(x)] = (Rng(seed) >> 24) < 40 ? 0xFF : 0;
                        keyed[k] = keys[k].data() + 1;
                    }
                    std::vector<uint32_t> want = got;
                    WeightRow(got.data() + at, w, own ? nullptr : alpha.data(), s[0], s[1], edge >= 0 ? keyed : nullptr, edge);
                    for (int x = 0; x < w; x++) {
                        uint32_t& p = want[size_t(at + x)];
                        float weight = float((own ? p : alpha[size_t(x)]) >> 24) / 255.0f * s[0] + s[1];
                        if (edge >= 0 && (keyed[0][x] || keyed[1][x - 1] || keyed[1][x + 1] || keyed[2][x])) weight = edge;
                        weight = std::min(std::max(weight, 0.0f), 1.0f);
                        p = (p & 0xFFFFFFu) | uint32_t(weight * 255.0f + 0.5f) << 24;
                    }
                    Expect(got == want, "WeightRow vs scalar", 32, w, own);
                }
}

// PresentPacer against a queue that takes one frame a refresh and makes a present wait while
// `depth` are in it: how many refreshes had no new frame, and how long the presents waited.
// With the clock's idea of the refresh a little off, work of uneven length before each present
// and now and then a long one, and a GPU that takes `gpu` microseconds of each in any case.
static void TestPresentPacer(uint32_t& seed) {
    const auto between = [&seed](int64_t lo, int64_t hi) {
        seed = seed * 1664525u + 1013904223u;
        return lo + int64_t((uint64_t(seed) * uint64_t(hi - lo)) >> 32);
    };
    // The game's drawing a present waits behind, in microseconds; whether that is told from the
    // wait for the screen (Gpu::PresentWaited: 0), never (a game that holds the device: 1), or
    // every other time or so (2).
    static constexpr struct { int64_t least, most; int hidden; } kDrawing[] = {
        {20, 60, 0}, {20, 60, 1}, {1000, 1200, 1}, {100, 3000, 0}, {1000, 1200, 2}, {100, 3000, 2},
    };
    for (const int64_t period : {16667, 11765, 6944})  // (60, 85 and 144 Hz, in microseconds)
        for (const int offBy : {-2, 0, 2})             // thousandths
            for (const int depth : {1, 2, 3})
                for (const auto& g : kDrawing) {
                    const bool calls = depth == 2;  // (the wait is Present's own, not after it)
                    const int64_t told = period + period * offBy / 1000;
                    PresentPacer pacer;
                    int64_t t = 0, shown = 0, last = 0, waited = 0, missed = 0, from = 0;
                    int noticed = -1;
                    for (int i = 0; i < 20000; i++) {
                        t = std::max(t, pacer.Waits() ? pacer.Next(t, told) : last + told / 2);
                        t += between(200, 900) + (i % 200 == 199 ? between(5000, 20000) : 0);
                        const int64_t asked = t;
                        t += between(g.least, g.most);
                        const bool hidden = g.hidden == 1 || (g.hidden == 2 && between(0, 2));
                        const int64_t start = hidden ? asked : t;
                        const int64_t late = t > shown + period ? (t - shown - 1) / period : 0;
                        shown += period * (late + 1);
                        const int64_t wait = std::max<int64_t>(shown - depth * period - t, 0);
                        t += wait;
                        const bool found = pacer.Presented(calls ? wait : 0, std::min(t + between(0, 250) - start, told * 3 / 4), told);
                        if (noticed >= 0) {
                            missed += late;
                            waited += wait;
                        } else if (found) {
                            noticed = i, from = t;
                        }
                        last = t;
                    }
                    const int64_t refreshes = (t - from) / period;
                    if (noticed < 0 || noticed > 200 || missed * 100 > refreshes * 2 || waited * 100 > (t - from) * 12) {
                        fprintf(stderr, "PresentPacer: period %d, %d thousandths off, depth %d, drawing %d to %d (%d): noticed at "
                                "%d, %d of %d refreshes without a new frame, waited %d%% of the time\n",
                                int(period), offBy, depth, int(g.least), int(g.most), g.hidden, noticed, int(missed),
                                int(refreshes), int(waited * 100 / (t - from)));
                        abort();
                    }
                    g_checks++;
                }
    // Presents that take a while now and then, or a little each time, don't wait for the refresh.
    PresentPacer pacer;
    for (int i = 0; i < 20000; i++) {
        if (pacer.Presented(0, i % 50 ? between(0, 1200) : 30000, 11765)) abort();
    }
    g_checks++;
    // A GPU that takes most of a refresh over every frame: taken for the refresh's wait for a
    // moment, once in a while.
    int paced = 0;
    for (int i = 0; i < 20000; i++) {
        pacer.Presented(0, between(5000, 11000), 11765);
        paced += pacer.Waits();
    }
    if (paced > 20000 / 20) abort();
    g_checks++;
}

}  // namespace dd2d9

int main() {
    uint32_t seed = 0x12345678u;
    dd2d9::TestRowConverters(seed);
    dd2d9::TestBlitCore(seed);
    dd2d9::TestFourCC(seed);
    dd2d9::TestPaletteSearch(seed);
    dd2d9::TestFourCCParity(seed);
    dd2d9::TestColorRows(seed);
    dd2d9::TestAlphaAndKeyRows(seed);
    dd2d9::TestWeightRow(seed);
    dd2d9::TestPresentPacer(seed);
    printf("dd2d9 native ASan + UBSan pixel/blit/FourCC suite: %d checks passed\n", dd2d9::g_checks);
    return 0;
}
