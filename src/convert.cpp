// See convert.h.
#include "convert.h"

#include <emmintrin.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <iterator>

namespace dd2d9 {

namespace {

// A channel mask as (shift, width), or false if it isn't one SSE2 path below handles.
bool ChannelOf(uint32_t mask, int* shift, int* bits) {
    if (!mask) {
        *shift = *bits = 0;
        return true;
    }
    *shift = __builtin_ctz(mask);
    const uint32_t m = mask >> *shift;
    if (m & (m + 1)) return false;  // not contiguous
    *bits = __builtin_popcount(m);
    return *bits == 1 || *bits == 4 || *bits == 5 || *bits == 6;
}

// c (width `bits`, in 16-bit lanes) scaled to 0..255 with Extract8's rounding: c*255/max,
// rounded to nearest. 5 bits: (c*527 + 23) >> 6; 6 bits: (c*259 + 33) >> 6; 4: c*17; 1: c*255
// (all exact, checked against Extract8 for every value).
inline __m128i Scale(__m128i c, int bits) {
    switch (bits) {
    case 5: return _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(c, _mm_set1_epi16(527)), _mm_set1_epi16(23)), 6);
    case 6: return _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(c, _mm_set1_epi16(259)), _mm_set1_epi16(33)), 6);
    case 4: return _mm_mullo_epi16(c, _mm_set1_epi16(17));
    case 1: return _mm_mullo_epi16(c, _mm_set1_epi16(255));
    default: return _mm_set1_epi16(255);  // absent alpha
    }
}

inline __m128i Field(__m128i v, int shift, int bits) {
    if (!bits) return _mm_setzero_si128();
    return _mm_and_si128(_mm_srl_epi16(v, _mm_cvtsi32_si128(shift)), _mm_set1_epi16(short((1 << bits) - 1)));
}

}  // namespace

RowConverter::RowConverter(const Format& f, const PALETTEENTRY* pal, bool keyed, DWORD key, bool palAlpha)
    : f_(f), pal_(pal), keyed_(keyed), palAlpha_(palAlpha && f.Palettized() && pal), key_(key), keyMask_(f.KeyMask()) {
    if (f.fourcc || f.zbuf) return;
    if (f.Palettized()) {
        kind_ = f.pal8 ? kPal8 : kPalLow;
        for (uint32_t i = 0; i <= f.ValueMask(); i++) lut_[i] = One(i);
        return;
    }
    if (f.bpp == 16) {
        const uint32_t masks[4] = {f.r, f.g, f.b, f.a};
        bool ok = true;
        for (int c = 0; c < 4 && ok; c++) ok = ChannelOf(masks[c], &ch_[c].shift, &ch_[c].bits);
        if (ok && ch_[0].bits && ch_[1].bits && ch_[2].bits) kind_ = k16;
        return;
    }
    if (f.bpp == 24 && f.r == 0xFF0000 && f.g == 0xFF00 && f.b == 0xFF && !f.a && !keyed) kind_ = k24;
    if (f.bpp == 32 && f.r == 0xFF0000 && f.g == 0xFF00 && f.b == 0xFF && (!f.a || f.a == 0xFF000000u)) kind_ = k32;
}

uint32_t RowConverter::One(uint32_t v) const {
    if (keyed_ && (v & keyMask_) == (key_ & keyMask_)) return 0;
    const uint32_t c = PixelToARGB(f_, v, pal_);
    return palAlpha_ ? (c & 0x00FFFFFFu) | uint32_t(pal_[v & 0xFF].peFlags) << 24 : c;
}

void RowConverter::Run(const uint8_t* src, uint32_t* dst, int n) const {
    switch (kind_) {
    case kPal8:
        for (int i = 0; i < n; i++) dst[i] = lut_[src[i]];
        return;
    case kPalLow: {  // the pixels of each byte from its high bits down
        const int bits = int(f_.bpp), top = 8 - bits, mask = (1 << bits) - 1;
        for (int i = 0, bit = 0; i < n; i++, bit += bits) dst[i] = lut_[(src[bit >> 3] >> (top - (bit & 7))) & mask];
        return;
    }
    case k16: Run16(src, dst, n); return;
    case k24: Run24(src, dst, n); return;
    case k32: Run32(src, dst, n); return;
    default: {
        const DWORD bytes = f_.Bytes();
        for (int i = 0; i < n; i++, src += bytes) dst[i] = One(ReadPixel(src, bytes));
        return;
    }
    }
}

void RowConverter::Run16(const uint8_t* src, uint32_t* dst, int n) const {
    int i = 0;
    const __m128i keyMask = _mm_set1_epi16(short(keyMask_)), key = _mm_set1_epi16(short(key_ & keyMask_));
    for (; i + 8 <= n; i += 8) {
        const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i * 2));
        const __m128i r = Scale(Field(v, ch_[0].shift, ch_[0].bits), ch_[0].bits);
        const __m128i g = Scale(Field(v, ch_[1].shift, ch_[1].bits), ch_[1].bits);
        const __m128i b = Scale(Field(v, ch_[2].shift, ch_[2].bits), ch_[2].bits);
        const __m128i a = Scale(Field(v, ch_[3].shift, ch_[3].bits), ch_[3].bits);
        const __m128i bg = _mm_or_si128(b, _mm_slli_epi16(g, 8));  // bytes b, g
        const __m128i ra = _mm_or_si128(r, _mm_slli_epi16(a, 8));  // bytes r, a
        __m128i lo = _mm_unpacklo_epi16(bg, ra);                    // 4 pixels: b, g, r, a = A8R8G8B8
        __m128i hi = _mm_unpackhi_epi16(bg, ra);
        if (keyed_) {
            const __m128i k = _mm_cmpeq_epi16(_mm_and_si128(v, keyMask), key);  // 0xFFFF where keyed
            lo = _mm_andnot_si128(_mm_unpacklo_epi16(k, k), lo);
            hi = _mm_andnot_si128(_mm_unpackhi_epi16(k, k), hi);
        }
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), lo);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i + 4), hi);
    }
    for (; i < n; i++) dst[i] = One(ReadPixel(src + i * 2, 2));
}

void RowConverter::Run24(const uint8_t* src, uint32_t* dst, int n) const {
    int i = 0;
    for (; i + 4 <= n; i += 4, src += 12) {
        uint32_t w[3];
        memcpy(w, src, 12);
        dst[i] = w[0] | 0xFF000000u;
        dst[i + 1] = (w[0] >> 24) | (w[1] << 8) | 0xFF000000u;
        dst[i + 2] = (w[1] >> 16) | (w[2] << 16) | 0xFF000000u;
        dst[i + 3] = (w[2] >> 8) | 0xFF000000u;
    }
    for (; i < n; i++, src += 3) dst[i] = 0xFF000000u | uint32_t(src[0]) | (uint32_t(src[1]) << 8) | (uint32_t(src[2]) << 16);
}

void RowConverter::Run32(const uint8_t* src, uint32_t* dst, int n) const {
    int i = 0;
    const __m128i alpha = _mm_set1_epi32(f_.a ? 0 : int(0xFF000000u));
    const __m128i keyMask = _mm_set1_epi32(int(keyMask_)), key = _mm_set1_epi32(int(key_ & keyMask_));
    for (; i + 4 <= n; i += 4) {
        __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i * 4));
        const __m128i k = _mm_cmpeq_epi32(_mm_and_si128(v, keyMask), key);
        v = _mm_or_si128(v, alpha);
        if (keyed_) v = _mm_andnot_si128(k, v);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), v);
    }
    for (; i < n; i++) dst[i] = One(ReadPixel(src + i * 4, 4));
}

// ---------------------------------------------------------------- RowPacker

void RowPacker::Prepare(const Format& f) {
    if (valid_ && f_ == f) return;
    valid_ = true;
    f_ = f;
    bytes_ = int(f.Bytes());
    kind_ = kTable;
    for (uint32_t i = 0; i < 256; i++) {
        t_[0][i] = ARGBToPixel(f, i) & f.b;
        t_[1][i] = ARGBToPixel(f, i << 8) & f.g;
        t_[2][i] = ARGBToPixel(f, i << 16) & f.r;
        t_[3][i] = ARGBToPixel(f, i << 24) & f.a;
    }
    const uint32_t masks[4] = {f.b, f.g, f.r, f.a};
    std::fill(std::begin(shift_), std::end(shift_), 0);
    std::fill(std::begin(bits_), std::end(bits_), 0);
    if (f.bpp == 16 && !f.pal8 && !f.fourcc && !f.zbuf) {
        bool ok = true;
        for (int c = 0; c < 4 && ok; c++) {
            if (!masks[c]) continue;
            shift_[c] = __builtin_ctz(masks[c]);
            const uint32_t m = masks[c] >> shift_[c];
            ok = !(m & (m + 1)) && m <= 255;  // contiguous, at most 8 bits
            bits_[c] = __builtin_popcount(m);
        }
        if (ok) {
            kind_ = k16;
            return;
        }
    }
    if (f.bpp == 32 && f.r == 0xFF0000 && f.g == 0xFF00 && f.b == 0xFF && (!f.a || f.a == 0xFF000000u)) {
        kind_ = k32;
        mask32_ = 0x00FFFFFFu | f.a;
    }
}

void RowPacker::Run(const uint32_t* src, uint8_t* dst, int n, uint32_t orMask) const {
    int i = 0;
    if (kind_ == k32) {
        const __m128i keep = _mm_set1_epi32(int(mask32_)), set = _mm_set1_epi32(int(orMask));
        for (; i + 4 <= n; i += 4) {
            const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i * 4), _mm_or_si128(_mm_and_si128(v, keep), set));
        }
        for (; i < n; i++) WritePixel(dst + i * 4, 4, (src[i] & mask32_) | orMask);
        return;
    }
    if (kind_ == k16) {
        // Each channel c (0-255) as Insert8 makes it: (c * max + 127) / 255, here
        // (x + (x >> 8)) >> 8 with x = c * max + 128 (exact for every c and width up to 8).
        const __m128i byte = _mm_set1_epi32(255), r128 = _mm_set1_epi16(128), set = _mm_set1_epi16(short(orMask));
        for (; i + 8 <= n; i += 8) {
            const __m128i lo = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i));
            const __m128i hi = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i + 4));
            __m128i out = set;
            for (int c = 0; c < 4; c++) {
                if (!bits_[c]) continue;
                const __m128i sh = _mm_cvtsi32_si128(8 * c);
                const __m128i v = _mm_packs_epi32(_mm_and_si128(_mm_srl_epi32(lo, sh), byte), _mm_and_si128(_mm_srl_epi32(hi, sh), byte));
                __m128i q;
                if (bits_[c] == 8) {
                    q = v;
                } else {
                    const __m128i x = _mm_add_epi16(_mm_mullo_epi16(v, _mm_set1_epi16(short((1 << bits_[c]) - 1))), r128);
                    q = _mm_srli_epi16(_mm_add_epi16(x, _mm_srli_epi16(x, 8)), 8);
                }
                out = _mm_or_si128(out, _mm_sll_epi16(q, _mm_cvtsi32_si128(shift_[c])));
            }
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i * 2), out);
        }
        for (; i < n; i++) WritePixel(dst + i * 2, 2, One(src[i]) | orMask);
        return;
    }
    for (; i < n; i++, dst += bytes_) {
        const uint32_t v = One(src[i]) | orMask;
        switch (bytes_) {
        case 1: dst[0] = uint8_t(v); break;
        case 2: memcpy(dst, &v, 2); break;
        case 3: dst[0] = uint8_t(v), dst[1] = uint8_t(v >> 8), dst[2] = uint8_t(v >> 16); break;
        default: memcpy(dst, &v, 4); break;
        }
    }
}

// ---------------------------------------------------------------- alpha, colour transform, weights

void AlphaRow(const Format& f, const uint8_t* src, uint32_t* dst, int n) {
    const DWORD bytes = f.Bytes();
    const uint32_t mask = f.Palettized() ? 0 : f.alphaOnly ? 0xFF : f.a;
    int i = 0, shift = 0, bits = 0;
    if (mask && !(mask & ~f.ValueMask())) {
        if (mask >> __builtin_ctz(mask) == 255) shift = __builtin_ctz(mask), bits = 8;
        else if (!ChannelOf(mask, &shift, &bits)) bits = 0;
    }
    if (bits && bytes <= 2) {
        for (; i + 8 <= n; i += 8) {
            const __m128i* const at = reinterpret_cast<const __m128i*>(src + size_t(i) * bytes);
            const __m128i v = bytes == 1 ? _mm_unpacklo_epi8(_mm_loadl_epi64(at), _mm_setzero_si128()) : _mm_loadu_si128(at);
            const __m128i c = Field(v, shift, bits);
            const __m128i a = _mm_slli_epi16(bits == 8 ? c : Scale(c, bits), 8);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), _mm_unpacklo_epi16(_mm_setzero_si128(), a));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i + 4), _mm_unpackhi_epi16(_mm_setzero_si128(), a));
        }
    } else if (bits == 8 && bytes == 4) {
        const __m128i down = _mm_cvtsi32_si128(shift);
        for (; i + 4 <= n; i += 4) {
            const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i * 4));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), _mm_slli_epi32(_mm_srl_epi32(v, down), 24));
        }
    }
    for (; i < n; i++) dst[i] = PixelToARGB(f, ReadPixel(src + size_t(i) * bytes, bytes), nullptr) & 0xFF000000u;
}

// In 16.16 fixed point: each output channel the sum of three table entries (an input channel's
// 0..255 times its factor) and its offset, rounded to the nearest and clamped to 0..255. An
// entry holds the input's part of all three output channels, in the bytes' order (blue, green,
// red, none in alpha): a pixel is three entries added, and the packs clamp it.
void ColorRows(uint32_t* p, int pitch, int w, int h, const float (&m)[3][4]) {
    __m128i table[3][256];  // by the input's byte: blue, green, red
    for (int k = 0; k < 3; k++)
        for (int v = 0; v < 256; v++) {
            const auto part = [&](int c) { return int32_t(std::lround(double(m[c][2 - k]) * v * 65536.0)); };
            table[k][v] = _mm_setr_epi32(part(2), part(1), part(0), 0);
        }
    const auto offsetOf = [&](int c) { return int32_t(std::lround(double(m[c][3]) * 255.0 * 65536.0)) + 32768; };
    const __m128i offset = _mm_setr_epi32(offsetOf(2), offsetOf(1), offsetOf(0), 0);
    const __m128i alpha = _mm_set1_epi32(int(0xFF000000u));
    const auto sum = [&](uint32_t v) {
        return _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(table[0][v & 0xFF], table[1][(v >> 8) & 0xFF]),
                                            _mm_add_epi32(table[2][(v >> 16) & 0xFF], offset)), 16);
    };
    for (int y = 0; y < h; y++, p += pitch) {
        int x = 0;
        for (; x + 4 <= w; x += 4) {
            const __m128i in = _mm_and_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + x)), alpha);
            const __m128i lo = _mm_packs_epi32(sum(p[x]), sum(p[x + 1])), hi = _mm_packs_epi32(sum(p[x + 2]), sum(p[x + 3]));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(p + x), _mm_or_si128(_mm_packus_epi16(lo, hi), in));
        }
        for (; x < w; x++) {
            const __m128i c = _mm_packs_epi32(sum(p[x]), _mm_setzero_si128());
            p[x] = (p[x] & 0xFF000000u) | uint32_t(_mm_cvtsi128_si32(_mm_packus_epi16(c, c)));
        }
    }
}

void WeightRow(uint32_t* argb, int n, const uint32_t* alpha, float scale, float bias, const uint8_t* const* keyed, float edge) {
    const __m128 full = _mm_set1_ps(255.0f), half = _mm_set1_ps(0.5f), one = _mm_set1_ps(1.0f);
    const __m128 vscale = _mm_set1_ps(scale), vbias = _mm_set1_ps(bias);
    // The weight, 0 to 1, as an alpha.
    const auto toAlpha = [&](__m128 w) {
        w = _mm_min_ps(_mm_max_ps(w, _mm_setzero_ps()), one);
        return _mm_slli_epi32(_mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(w, full), half)), 24);
    };
    const __m128i edgeAlpha = toAlpha(_mm_set1_ps(edge)), colour = _mm_set1_epi32(0xFFFFFF);
    if (!alpha) alpha = argb;
    // Four texels' (the last ones of a row by way of `last`, below).
    const auto four = [&](__m128i px, __m128i al, uint32_t beside) {
        const __m128 a = _mm_cvtepi32_ps(_mm_srli_epi32(al, 24));
        __m128i w = toAlpha(_mm_add_ps(_mm_mul_ps(_mm_div_ps(a, full), vscale), vbias));
        if (beside) {  // each byte to the 32 bits of its texel
            __m128i e = _mm_cvtsi32_si128(int(beside));
            e = _mm_unpacklo_epi8(e, e);
            e = _mm_unpacklo_epi16(e, e);
            w = _mm_or_si128(_mm_and_si128(e, edgeAlpha), _mm_andnot_si128(e, w));
        }
        return _mm_or_si128(_mm_and_si128(px, colour), w);
    };
    const auto besideKey = [&](int x, int count) {
        uint32_t bytes = 0;
        for (const uint8_t* k : {keyed[0] + x, keyed[1] + x - 1, keyed[1] + x + 1, keyed[2] + x}) {
            uint32_t v = 0;
            if (count == 4) memcpy(&v, k, 4);  // (a load, not a call)
            else memcpy(&v, k, size_t(count));
            bytes |= v;
        }
        return bytes;
    };
    int x = 0;
    for (; x + 4 <= n; x += 4) {
        const __m128i px = _mm_loadu_si128(reinterpret_cast<const __m128i*>(argb + x));
        const __m128i al = _mm_loadu_si128(reinterpret_cast<const __m128i*>(alpha + x));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(argb + x), four(px, al, keyed ? besideKey(x, 4) : 0));
    }
    if (x < n) {
        const int rest = n - x;
        alignas(16) uint32_t last[2][4] = {};
        memcpy(last[0], argb + x, size_t(rest) * 4);
        memcpy(last[1], alpha + x, size_t(rest) * 4);
        const __m128i out = four(_mm_load_si128(reinterpret_cast<const __m128i*>(last[0])),
                                 _mm_load_si128(reinterpret_cast<const __m128i*>(last[1])), keyed ? besideKey(x, rest) : 0);
        _mm_store_si128(reinterpret_cast<__m128i*>(last[0]), out);
        memcpy(argb + x, last[0], size_t(rest) * 4);
    }
}

void BuildPaletteSearch(const PALETTEENTRY pal[256], int16_t rg[512], int16_t bz[512]) {
    for (int i = 0; i < 256; i++) {
        rg[2 * i] = pal[i].peRed;
        rg[2 * i + 1] = pal[i].peGreen;
        bz[2 * i] = pal[i].peBlue;
        bz[2 * i + 1] = 0;
    }
}

// Four entries at a time: each one's red and green differences squared and summed by one
// _mm_madd_epi16, its blue's by another. A lane keeps the lowest of its entries (4n + lane)
// at its smallest distance; the lanes' smallest then decides, the lowest entry on a tie.
int16_t NearestPaletteEntry(const int16_t rg[512], const int16_t bz[512], int r, int g, int b) {
#ifdef __SSE2__
    const __m128i crg = _mm_set1_epi32(r | g << 16), cb = _mm_set1_epi32(b), four = _mm_set1_epi32(4);
    __m128i best = _mm_set1_epi32(INT_MAX), bestAt = _mm_setzero_si128(), at = _mm_setr_epi32(0, 1, 2, 3);
    for (int i = 0; i < 512; i += 8) {
        const __m128i drg = _mm_sub_epi16(crg, _mm_loadu_si128(reinterpret_cast<const __m128i*>(rg + i)));
        const __m128i db = _mm_sub_epi16(cb, _mm_loadu_si128(reinterpret_cast<const __m128i*>(bz + i)));
        const __m128i dist = _mm_add_epi32(_mm_madd_epi16(drg, drg), _mm_madd_epi16(db, db));
        const __m128i nearer = _mm_cmplt_epi32(dist, best);
        best = _mm_or_si128(_mm_and_si128(nearer, dist), _mm_andnot_si128(nearer, best));
        bestAt = _mm_or_si128(_mm_and_si128(nearer, at), _mm_andnot_si128(nearer, bestAt));
        at = _mm_add_epi32(at, four);
    }
    alignas(16) int32_t dists[4], entries[4];
    _mm_store_si128(reinterpret_cast<__m128i*>(dists), best);
    _mm_store_si128(reinterpret_cast<__m128i*>(entries), bestAt);
    int k = 0;
    for (int l = 1; l < 4; l++)
        if (dists[l] < dists[k] || (dists[l] == dists[k] && entries[l] < entries[k])) k = l;
    return int16_t(entries[k]);
#else
    int best = 0, bd = INT_MAX;
    for (int i = 0; i < 256; i++) {
        const int dr = r - rg[2 * i], dg = g - rg[2 * i + 1], db = b - bz[2 * i];
        const int dd = dr * dr + dg * dg + db * db;
        if (dd < bd) bd = dd, best = i;
    }
    return int16_t(best);
#endif
}

}  // namespace dd2d9
