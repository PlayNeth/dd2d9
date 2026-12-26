// The software blitter's pixels: copies with any formats, keys, stretching and mirroring
// (DrawBlit), and colour fills (Surface::FillCore).
#include "blitint.h"
#include "convert.h"

#include <emmintrin.h>

#include <algorithm>
#include <optional>
#include <vector>

namespace dd2d9 {

template <typename T>
static inline T LoadPx(const uint8_t* p) {
    T v;
    memcpy(&v, p, sizeof(T));
    return v;
}

template <typename T>
static inline void StorePx(uint8_t* p, T v) {
    memcpy(p, &v, sizeof(T));
}

void Surface::FillCore(RECT* r, DWORD value) {
    const int bytes = int(buf->fmt.Bytes());
    value &= buf->fmt.ValueMask();
    const int n = r->right - r->left;
    const __m128i v16 = _mm_set1_epi16(short(value));
    const __m128i v32 = _mm_set1_epi32(int(value));
    for (int y = r->top; y < r->bottom; y++) {
        uint8_t* row = buf->Row(y) + r->left * bytes;
        switch (bytes) {
        case 1: memset(row, int(value), size_t(n)); break;
        case 2: {
            int x = 0;
            for (; x + 8 <= n; x += 8) _mm_storeu_si128(reinterpret_cast<__m128i*>(row + x * 2), v16);
            for (; x < n; x++) StorePx<uint16_t>(row + x * 2, uint16_t(value));
            break;
        }
        case 4: {
            int x = 0;
            for (; x + 4 <= n; x += 4) _mm_storeu_si128(reinterpret_cast<__m128i*>(row + x * 4), v32);
            for (; x < n; x++) StorePx<uint32_t>(row + x * 4, value);
            break;
        }
        default: {  // 24-bit: four pixels (three words) at a time
            uint32_t w[3];
            for (int k = 0; k < 12; k++) reinterpret_cast<uint8_t*>(w)[k] = uint8_t(value >> (8 * (k % 3)));
            int x = 0;
            for (; x + 4 <= n; x += 4) memcpy(row + x * 3, w, 12);
            for (; x < n; x++) WritePixel(row + x * 3, 3, value);
            break;
        }
        }
    }
}

namespace {

struct BlitJob {
    uint8_t* dst;
    LONG dpitch;
    const uint8_t* src;
    LONG spitch;
    int dbytes, sbytes;
    RECT d0;  // full destination rectangle (may extend past the surface)
    RECT s0;  // source rectangle
    RECT dc;  // destination rectangle clipped to the surface
    bool mirrorX, mirrorY;
    bool overlapped = false;  // the source was copied aside: it overlapped the destination in the same memory
    BlitKey sk, dk;  // the source's and destination's keys
    bool convert;
    const Format* sf;
    const Format* df;
    const PALETTEENTRY* spal;
    const PALETTEENTRY* dpal;  // an 8-bit destination's palette (conversions pick from it)
    uint32_t orMask;           // set on every pixel written
};

// Colour to palette index for conversions into an 8-bit surface: the nearest entry (squared
// RGB distance, the first of equals), looked up by 15-bit colour and filled on demand; made
// again when the palette's colours change. g_lock held. Without a palette: index 0.
struct NearestIndex {
    PALETTEENTRY pal[256] = {};
    int16_t rg[512] = {}, bz[512] = {};
    uint16_t lut[32768];
    bool valid = false;
    // Once per blit: the palette the lookups pick from.
    void Prepare(const PALETTEENTRY* p) {
        if (p && (!valid || memcmp(pal, p, sizeof(pal)) != 0)) {
            memcpy(pal, p, sizeof(pal));
            BuildPaletteSearch(pal, rg, bz);
            memset(lut, 0xFF, sizeof(lut));
            valid = true;
        }
    }
    uint8_t operator()(const PALETTEENTRY* p, uint32_t argb) {
        if (!p) return 0;
        const uint32_t key = ((argb >> 9) & 0x7C00) | ((argb >> 6) & 0x03E0) | ((argb >> 3) & 0x001F);
        if (lut[key] == 0xFFFF) {
            const int r = int((key >> 10) << 3 | (key >> 12)), g = int(((key >> 5) & 31) << 3 | ((key >> 7) & 7)),
                      b = int((key & 31) << 3 | ((key >> 2) & 7));
            lut[key] = uint16_t(NearestPaletteEntry(rg, bz, r, g, b));
        }
        return uint8_t(lut[key]);
    }
};
NearestIndex g_nearest;

// Scratch buffers reused from blit to blit; every blit runs with g_lock held.
std::vector<int> g_xmap, g_ymap;
std::vector<uint8_t> g_temp;
std::vector<uint8_t> g_keyRow;  // a stretched / mirrored keyed row's source pixels, gathered

// Maps the clipped destination columns (or rows) lo..hi-1 of a destination d0..d0+dw-1 to
// source ones of s0..s0+sw-1, as ddraw.dll's emulation samples them (measured on XP SP3, the
// same on two display drivers; the clip rule read from FUN_73762b4c):
//   - Clipped (not the whole destination): the part of the source is found first, each edge
//     (edge - d0) * f + 0x8000 >> 16 with f = (sw << 16) / dw, and widened by one pixel if
//     that leaves none; that part is then mapped onto lo..hi-1 as a blit of its own.
//   - Shrunk: the first column is (sw / dw) / 2, and each next one sw / dw further, one more
//     whenever the remainders sum past the destination width (the sum started at half of
//     it). (With the source pixels numbered from 1, 8 to 3 take 2 5 7; 9 to 4: 2 4 7 9;
//     8 to 4: 2 4 6 8; 16 to 3: 3 8 14.)
//   - Stretched: the source column under the destination pixel's centre. Across, in 16.16
//     steps of (sw << 16) / dw from half a step; down, exactly: (2i + 1) * sh / (2 * dh).
//     (4 to 7 pixels: 1 1 2 2 3 4 4 across, 1 1 2 3 3 4 4 down.)
//   - Mirrored: the source column at the destination pixel's near edge, from the other end
//     (as measured too); a clipped part takes the columns it would in the whole blit.
//   - `edges`, a surface onto an overlapping part of itself: the column at the destination
//     pixel's near edge, i * sw / dw (the one such shrink measured: 8 to 4 take 1 3 5 7).
// Destination rectangles can be huge when a clipper is attached (only the clipped part is
// drawn), so the arithmetic is 64-bit; stepped, not divided for each (a 64-bit division a
// column, a call in 32-bit code, took as long as a small stretch's pixels).
static void BuildMap(std::vector<int>& map, int64_t d0, int64_t dw, int64_t s0, int64_t sw, bool mirror, bool edges, int lo,
                     int hi, bool vertical) {
    map.resize(size_t(hi - lo));
    if (hi <= lo || dw <= 0 || sw <= 0) return;
    int* out = map.data();
    if (mirror || edges) {
        // rx * sw / dw, rx counted from the far end when mirrored: quotient and remainder stepped.
        const int64_t rx = mirror ? dw - 1 - (int64_t(lo) - d0) : int64_t(lo) - d0;
        const int64_t q = sw / dw, r = sw % dw, dir = mirror ? -1 : 1;
        int64_t v = s0 + rx * sw / dw, rem = rx * sw % dw;
        for (int n = hi - lo; n > 0; n--) {
            *out++ = int(v);
            v += dir * q, rem += dir * r;
            if (rem < 0) v--, rem += dw;
            else if (rem >= dw) v++, rem -= dw;
        }
        return;
    }
    int64_t first = 0, w = sw;  // the source part, from s0
    const int64_t n = int64_t(hi) - lo;
    if (lo > d0 || n < dw) {
        const int64_t f = (sw << 16) / dw;
        first = ((int64_t(lo) - d0) * f + 0x8000) >> 16;
        int64_t end = ((int64_t(hi) - d0) * f + 0x8000) >> 16;
        if (first == end) {
            if (end == sw) first--;
            else end++;
        }
        first = std::max<int64_t>(0, std::min(first, sw - 1));
        w = std::max<int64_t>(1, std::min(end, sw) - first);
    }
    const int64_t base = s0 + first, last = w - 1;
    if (w == n) {
        for (int64_t i = 0; i < n; i++) *out++ = int(base + i);
    } else if (n < w) {
        const int64_t q = w / n, r = w % n;
        int64_t v = q / 2, sum = n / 2;
        for (int64_t i = 0; i < n; i++) {
            *out++ = int(base + std::min(v, last));
            v += q, sum += r;
            if (sum >= n) v++, sum -= n;
        }
    } else if (!vertical) {
        const int64_t step = (w << 16) / n;
        int64_t pos = step >> 1;
        for (int64_t i = 0; i < n; i++, pos += step) *out++ = int(base + std::min(pos >> 16, last));
    } else {
        // (2i + 1) * w / (2n): quotient and remainder stepped by 2w.
        const int64_t d = 2 * n, q = 2 * w / d, r = 2 * w % d;
        int64_t v = w / d, rem = w % d;
        for (int64_t i = 0; i < n; i++) {
            *out++ = int(base + std::min(v, last));
            v += q, rem += r;
            if (rem >= d) v++, rem -= d;
        }
    }
}

// Maps each clipped destination column to a source column.
static const int* BuildXMap(const BlitJob& j) {
    BuildMap(g_xmap, j.d0.left, int64_t(j.d0.right) - j.d0.left, j.s0.left, int64_t(j.s0.right) - j.s0.left, j.mirrorX,
             j.overlapped, j.dc.left, j.dc.right, false);
    return g_xmap.data();
}

// Maps each clipped destination row to a source row.
static const int* BuildYMap(const BlitJob& j) {
    BuildMap(g_ymap, j.d0.top, int64_t(j.d0.bottom) - j.d0.top, j.s0.top, int64_t(j.s0.bottom) - j.s0.top, j.mirrorY,
             j.overlapped, j.dc.top, j.dc.bottom, true);
    return g_ymap.data();
}

// SSE2 helpers per pixel size.
template <typename T> struct Simd;
template <> struct Simd<uint8_t> {
    static constexpr int kAll = 0xFFFF;
    static __m128i Set(uint32_t v) { return _mm_set1_epi8(char(v)); }
    static __m128i Eq(__m128i a, __m128i b) { return _mm_cmpeq_epi8(a, b); }
    static __m128i Low(__m128i v) { return _mm_unpacklo_epi8(v, v); }  // the first half, each twice
    static __m128i High(__m128i v) { return _mm_unpackhi_epi8(v, v); }
    static int Mask(__m128i m) { return _mm_movemask_epi8(m); }
};
template <> struct Simd<uint16_t> {
    static constexpr int kAll = 0xFFFF;
    static __m128i Set(uint32_t v) { return _mm_set1_epi16(short(v)); }
    static __m128i Eq(__m128i a, __m128i b) { return _mm_cmpeq_epi16(a, b); }
    static __m128i Low(__m128i v) { return _mm_unpacklo_epi16(v, v); }  // the first half, each twice
    static __m128i High(__m128i v) { return _mm_unpackhi_epi16(v, v); }
    static int Mask(__m128i m) { return _mm_movemask_epi8(m); }
};
template <> struct Simd<uint32_t> {
    static constexpr int kAll = 0xF;
    static __m128i Set(uint32_t v) { return _mm_set1_epi32(int(v)); }
    static __m128i Eq(__m128i a, __m128i b) { return _mm_cmpeq_epi32(a, b); }
    static __m128i Low(__m128i v) { return _mm_unpacklo_epi32(v, v); }  // the first half, each twice
    static __m128i High(__m128i v) { return _mm_unpackhi_epi32(v, v); }
    static int Mask(__m128i m) { return _mm_movemask_ps(_mm_castsi128_ps(m)); }
};

// One row of a 1:1 copy with a single-color source key (the usual sprite blit):
// pixels whose masked value equals `key` are left alone.
template <typename T>
// (Kept out of line: inlined, the loop came out up to a fifth slower, measured with ddbench.)
__attribute__((noinline)) static void KeyRow(uint8_t* __restrict d, const uint8_t* __restrict s, int n, uint32_t mask,
                                             uint32_t key) {
    constexpr int kSize = int(sizeof(T));
    constexpr int kPerVector = 16 / kSize;
    const __m128i vmask = Simd<T>::Set(mask), vkey = Simd<T>::Set(key);
    int i = 0;
    for (; i + kPerVector <= n; i += kPerVector) {
        const __m128i sv = _mm_loadu_si128(reinterpret_cast<const __m128i*>(s + i * kSize));
        const __m128i keyed = Simd<T>::Eq(_mm_and_si128(sv, vmask), vkey);
        const int bits = Simd<T>::Mask(keyed);
        if (bits == Simd<T>::kAll) continue;  // all transparent
        __m128i* dp = reinterpret_cast<__m128i*>(d + i * kSize);
        if (bits == 0) {  // all opaque
            _mm_storeu_si128(dp, sv);
            continue;
        }
        const __m128i dv = _mm_loadu_si128(dp);
        _mm_storeu_si128(dp, _mm_or_si128(_mm_and_si128(keyed, dv), _mm_andnot_si128(keyed, sv)));
    }
    for (; i < n; i++) {
        const uint32_t v = LoadPx<T>(s + i * kSize);
        if ((v & mask) != key) StorePx<T>(d + i * kSize, T(v));
    }
}

// lo <= (v & mask) <= hi for each pixel (all ones where so), as KeyHits.
template <typename T> struct InRange;
template <> struct InRange<uint8_t> {
    static __m128i Test(__m128i v, __m128i lo, __m128i range) {
        return _mm_cmpeq_epi8(_mm_subs_epu8(_mm_sub_epi8(v, lo), range), _mm_setzero_si128());
    }
    static __m128i Bias(uint32_t v) { return Simd<uint8_t>::Set(v); }
};
template <> struct InRange<uint16_t> {
    static __m128i Test(__m128i v, __m128i lo, __m128i range) {
        return _mm_cmpeq_epi16(_mm_subs_epu16(_mm_sub_epi16(v, lo), range), _mm_setzero_si128());
    }
    static __m128i Bias(uint32_t v) { return Simd<uint16_t>::Set(v); }
};
template <> struct InRange<uint32_t> {
    // (No unsigned compare: both sides with the top bit flipped, compared signed; `range` comes
    // flipped already, from Bias.)
    static __m128i Test(__m128i v, __m128i lo, __m128i range) {
        const __m128i d = _mm_xor_si128(_mm_sub_epi32(v, lo), _mm_set1_epi32(INT32_MIN));
        return _mm_xor_si128(_mm_cmpgt_epi32(d, range), _mm_set1_epi32(-1));
    }
    static __m128i Bias(uint32_t v) { return _mm_set1_epi32(int(v ^ 0x80000000u)); }
};

// A key's test on a vector of pixels (all ones where they match): the masked value in its
// range, or each channel's (KeyHits).
template <typename T> struct KeyTest {
    int parts = 1;
    __m128i mask[3], lo[3], range[3];
    explicit KeyTest(const BlitKey& k) {
        if (!k.chan[0]) {
            Set(0, k.mask, k.lo, k.hi);
            return;
        }
        parts = 3;
        for (int c = 0; c < 3; c++) Set(c, k.chan[c], k.lo & k.chan[c], k.hi & k.chan[c]);
    }
    void Set(int c, uint32_t m, uint32_t l, uint32_t h) {
        mask[c] = Simd<T>::Set(m);
        lo[c] = Simd<T>::Set(l);
        range[c] = InRange<T>::Bias(h - l);
    }
    __m128i Test(__m128i v) const {
        __m128i r = InRange<T>::Test(_mm_and_si128(v, mask[0]), lo[0], range[0]);
        for (int c = 1; c < parts; c++) r = _mm_and_si128(r, InRange<T>::Test(_mm_and_si128(v, mask[c]), lo[c], range[c]));
        return r;
    }
};

// KeyRow for pixels of type T: 16 at a time, their masks packed to bytes.
template <typename T> static void KeyRowOf(const BlitKey& k, const uint8_t* src, int n, uint8_t* keyed) {
    constexpr int kSize = int(sizeof(T));
    const KeyTest<T> key(k);
    const auto test = [&](const uint8_t* s) { return key.Test(_mm_loadu_si128(reinterpret_cast<const __m128i*>(s))); };
    int i = 0;
    for (; i + 16 <= n; i += 16) {
        const uint8_t* const s = src + i * kSize;
        __m128i m;
        if (kSize == 1) m = test(s);
        else if (kSize == 2) m = _mm_packs_epi16(test(s), test(s + 16));
        else m = _mm_packs_epi16(_mm_packs_epi32(test(s), test(s + 16)), _mm_packs_epi32(test(s + 32), test(s + 48)));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(keyed + i), m);
    }
    for (; i < n; i++) keyed[i] = KeyHits(k, uint32_t(LoadPx<T>(src + i * kSize))) ? 0xFF : 0;
}

// One row, 1:1, any combination of keys (ranges too) and the OR mask: a source pixel is
// written where its key doesn't match and the destination's key does.
template <typename T, bool SrcKey, bool DstKey>
__attribute__((noinline)) static void KeyRowAny(uint8_t* d, const uint8_t* s, int n, const BlitJob& j) {
    constexpr int kSize = int(sizeof(T));
    constexpr int kPerVector = 16 / kSize;
    const KeyTest<T> sk(j.sk), dk(j.dk);
    const __m128i orMask = Simd<T>::Set(j.orMask);
    int i = 0;
    for (; i + kPerVector <= n; i += kPerVector) {
        const __m128i sv = _mm_loadu_si128(reinterpret_cast<const __m128i*>(s + i * kSize));
        __m128i* dp = reinterpret_cast<__m128i*>(d + i * kSize);
        const __m128i dv = _mm_loadu_si128(dp);
        __m128i write = _mm_set1_epi32(-1);
        if (SrcKey) write = _mm_andnot_si128(sk.Test(sv), write);
        if (DstKey) write = _mm_and_si128(dk.Test(dv), write);
        const int bits = _mm_movemask_epi8(write);
        if (bits == 0) continue;
        const __m128i out = _mm_or_si128(sv, orMask);
        _mm_storeu_si128(dp, bits == 0xFFFF ? out : _mm_or_si128(_mm_and_si128(write, out), _mm_andnot_si128(write, dv)));
    }
    for (; i < n; i++) {
        const uint32_t v = LoadPx<T>(s + i * kSize);
        if (SrcKey && KeyHits(j.sk, v)) continue;
        if (DstKey && !KeyHits(j.dk, LoadPx<T>(d + i * kSize))) continue;
        StorePx<T>(d + i * kSize, T(v | j.orMask));
    }
}

// Any combination of keys, 1:1 (Direct) or stretched / mirrored columns (out of line, as KeyRow):
// the row's source pixels (gathered by column first when not Direct) through KeyRowAny.
template <typename T, bool Direct, bool SrcKey, bool DstKey>
__attribute__((noinline)) static void KeyRows(const BlitJob& j, const int* xmap) {
    constexpr int kSize = int(sizeof(T));
    const int n = j.dc.right - j.dc.left;
    const int sx = j.s0.left + (j.dc.left - j.d0.left);  // first source column when Direct
    const uint32_t orMask = j.orMask;
    uint8_t* gathered = nullptr;
    if (!Direct) {
        g_keyRow.resize(size_t(n) * kSize);
        gathered = g_keyRow.data();
    }
    int lastSy = -1;
    const int* const ymap = BuildYMap(j);
    for (int y = j.dc.top; y < j.dc.bottom; y++) {
        uint8_t* drow = j.dst + y * j.dpitch + j.dc.left * kSize;
        const int sy = ymap[y - j.dc.top];
        if (!SrcKey && !DstKey && sy == lastSy) {  // stretched taller: the row above again
            memcpy(drow, drow - j.dpitch, size_t(n) * kSize);
            continue;
        }
        lastSy = sy;
        const uint8_t* srow = j.src + sy * j.spitch;
        const uint8_t* from = srow + sx * kSize;
        if (!Direct) {
            for (int i = 0; i < n; i++) StorePx<T>(gathered + i * kSize, LoadPx<T>(srow + xmap[i] * kSize));
            from = gathered;
        }
        if (!SrcKey && !DstKey && !orMask) memcpy(drow, from, size_t(n) * kSize);
        else KeyRowAny<T, SrcKey, DstKey>(drow, from, n, j);
    }
}

// A run of destination columns that take the same source column (a row stretched wider).
struct StretchRun {
    int sx, at;  // the source column; the run's first destination column (from the clipped left)
};
std::vector<StretchRun> g_runs;

// A stretched or mirrored copy without keys or the OR mask: each row's source columns gathered
// straight into the destination row (out of line, as KeyRows; kept apart from it, which the
// keyed sprites' speed depends on), a row repeated where the stretch makes it taller.
// Stretched to three times the width or more, a row is runs of one pixel: each run is written
// with whole 16-byte stores of that pixel, as many as the longest run takes (the same number
// for every run, so nothing branches on a run's length; what a store writes past its run the
// next runs write over). The last runs, whose stores would pass the row's end, and narrower
// stretches go pixel by pixel. (A 64-pixel picture stretched across a 640x480 screen: half
// the time of its rows.)
template <typename T>
__attribute__((noinline)) static void StretchRows(const BlitJob& j, const int* __restrict xmap) {
    const int n = j.dc.right - j.dc.left;
    constexpr int kPer = 16 / int(sizeof(T));  // pixels a store
    size_t safe = 0;  // the runs written with stores (0: pixel by pixel)
    int stores = 0;
    if (int64_t(j.d0.right) - j.d0.left >= 3 * (int64_t(j.s0.right) - j.s0.left)) {
        g_runs.clear();
        int longest = 0;
        for (int i = 0; i < n;) {
            int e = i + 1;
            while (e < n && xmap[e] == xmap[i]) e++;
            g_runs.push_back({xmap[i], i});
            longest = std::max(longest, e - i);
            i = e;
        }
        stores = (longest + kPer - 1) / kPer;
        while (safe < g_runs.size() && g_runs[safe].at + stores * kPer <= n) safe++;
    }
    // Exactly twice the width, not mirrored: each source pixel twice in a row.
    bool twice = !safe && xmap[n - 1] - xmap[0] == (n - 1) / 2;
    for (int i = 0; i < n && twice; i++) twice = xmap[i] == xmap[0] + i / 2;
    const StretchRun* const runs = g_runs.data();
    const size_t runCount = safe ? g_runs.size() : 0;
    const int* const ymap = BuildYMap(j);
    int lastSy = -1;
    for (int y = j.dc.top; y < j.dc.bottom; y++) {
        constexpr int kSize = int(sizeof(T));
        uint8_t* __restrict drow = j.dst + y * j.dpitch + j.dc.left * kSize;
        const int sy = ymap[y - j.dc.top];
        if (sy == lastSy) {
            memcpy(drow, drow - j.dpitch, size_t(n) * kSize);
            continue;
        }
        lastSy = sy;
        // (drow never overlaps the source: an overlapping blit's source is copied aside first.)
        const uint8_t* __restrict srow = j.src + sy * j.spitch;
        if (!safe) {
            int i = 0;
            for (; twice && i + 2 * kPer <= n; i += 2 * kPer) {
                const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(srow + xmap[i] * kSize));
                _mm_storeu_si128(reinterpret_cast<__m128i*>(drow + i * kSize), Simd<T>::Low(v));
                _mm_storeu_si128(reinterpret_cast<__m128i*>(drow + i * kSize + 16), Simd<T>::High(v));
            }
            for (; i < n; i++) StorePx<T>(drow + i * kSize, LoadPx<T>(srow + xmap[i] * kSize));
            continue;
        }
        if (stores == 1) {
            for (size_t i = 0; i < safe; i++)
                _mm_storeu_si128(reinterpret_cast<__m128i*>(drow + runs[i].at * kSize),
                                 Simd<T>::Set(LoadPx<T>(srow + runs[i].sx * kSize)));
        } else {
            for (size_t i = 0; i < safe; i++) {
                const __m128i v = Simd<T>::Set(LoadPx<T>(srow + runs[i].sx * kSize));
                uint8_t* o = drow + runs[i].at * kSize;
                for (int k = 0; k < stores; k++) _mm_storeu_si128(reinterpret_cast<__m128i*>(o + k * 16), v);
            }
        }
        for (size_t i = safe; i < runCount; i++) {
            const T p = LoadPx<T>(srow + runs[i].sx * kSize);
            const int end = i + 1 < runCount ? runs[i + 1].at : n;
            for (int x = runs[i].at; x < end; x++) StorePx<T>(drow + x * kSize, p);
        }
    }
}

template <typename T, bool Direct>
static void KeyRowsDispatch(const BlitJob& j, const int* xmap) {
    if (j.sk.on && j.dk.on) KeyRows<T, Direct, true, true>(j, xmap);
    else if (j.sk.on) KeyRows<T, Direct, true, false>(j, xmap);
    else if (j.dk.on) KeyRows<T, Direct, false, true>(j, xmap);
    else KeyRows<T, Direct, false, false>(j, xmap);
}

template <typename T>
static void BlitSameFormat(const BlitJob& j) {
    const int dw = j.d0.right - j.d0.left, sw = j.s0.right - j.s0.left;
    const bool direct = !j.mirrorX && dw == sw;
    const int n = j.dc.right - j.dc.left;
    if (direct && !j.dk.on && (!j.sk.on || j.sk.lo == j.sk.hi) && !j.orMask) {
        constexpr int kSize = int(sizeof(T));
        const int sx = j.s0.left + (j.dc.left - j.d0.left);
        const int* const ymap = BuildYMap(j);
        for (int y = j.dc.top; y < j.dc.bottom; y++) {
            uint8_t* drow = j.dst + y * j.dpitch + j.dc.left * kSize;
            const uint8_t* srow = j.src + ymap[y - j.dc.top] * j.spitch + sx * kSize;
            if (j.sk.on) KeyRow<T>(drow, srow, n, j.sk.mask, j.sk.lo);
            else memcpy(drow, srow, size_t(n) * kSize);
        }
    } else if (direct) {
        KeyRowsDispatch<T, true>(j, nullptr);
    } else if (!j.sk.on && !j.dk.on && !j.orMask) {
        StretchRows<T>(j, BuildXMap(j));
    } else {
        KeyRowsDispatch<T, false>(j, BuildXMap(j));
    }
}

RowPacker g_packer;  // (g_lock held)
std::vector<uint32_t> g_row, g_gathered;

// A converting blit's source rows to A8R8G8B8, kept from blit to blit (g_lock held): made
// again only for another format or other colours. (A palettized format's table of 256
// conversions took longer than a small sprite's pixels when it was made for every blit.)
class ConverterCache {
public:
    const RowConverter& For(const Format& f, const PALETTEENTRY* pal) {
        const bool colours = f.pal8 && pal;
        if (!conv_ || !(f == fmt_) || colours != colours_ || (colours && memcmp(pal_, pal, sizeof(pal_)))) {
            fmt_ = f;
            colours_ = colours;
            if (colours) memcpy(pal_, pal, sizeof(pal_));
            conv_.emplace(f, colours ? pal_ : nullptr);
        }
        return *conv_;
    }

private:
    std::optional<RowConverter> conv_;
    Format fmt_;
    bool colours_ = false;
    PALETTEENTRY pal_[256];
};
ConverterCache g_converter;

// Any formats, keys, stretching and mirroring, a converting blit's source rows made
// A8R8G8B8 first (RowConverter: the part the columns read). Without keys into a format that
// isn't palettized, a row at a time (RowPacker, the columns gathered first when stretched or
// mirrored); otherwise a pixel at a time.
static void BlitGeneric(const BlitJob& j) {
    const int* xmap = BuildXMap(j);
    const int n = j.dc.right - j.dc.left;
    if (n <= 0) return;
    const int lo = std::min(xmap[0], xmap[n - 1]), span = std::max(xmap[0], xmap[n - 1]) + 1 - lo;
    const bool keys = j.sk.on || j.dk.on;
    const bool rows = j.convert && !keys && !j.df->pal8;
    const RowConverter* conv = nullptr;
    if (j.convert) {
        conv = &g_converter.For(*j.sf, j.spal);
        g_row.resize(size_t(span));
        if (!j.df->pal8) g_packer.Prepare(*j.df);
    }
    // 1:1 columns: the converted row is the destination's, in order.
    const bool direct = !j.mirrorX && j.d0.right - j.d0.left == j.s0.right - j.s0.left;
    if (rows && !direct) g_gathered.resize(size_t(n));
    int lastSy = -1;
    const int* const ymap = BuildYMap(j);
    for (int y = j.dc.top; y < j.dc.bottom; y++) {
        uint8_t* drow = j.dst + y * j.dpitch + j.dc.left * j.dbytes;
        const int sy = ymap[y - j.dc.top];
        if (!keys && sy == lastSy) {  // stretched taller: the row above again
            memcpy(drow, drow - j.dpitch, size_t(n) * j.dbytes);
            continue;
        }
        lastSy = sy;
        const uint8_t* srow = j.src + sy * j.spitch;
        if (j.convert) conv->Run(srow + lo * j.sbytes, g_row.data(), span);
        if (rows) {
            const uint32_t* from = g_row.data();
            if (!direct) {
                for (int i = 0; i < n; i++) g_gathered[size_t(i)] = g_row[size_t(xmap[i] - lo)];
                from = g_gathered.data();
            }
            g_packer.Run(from, drow, n, j.orMask);
            continue;
        }
        for (int i = 0; i < n; i++) {
            uint32_t v = 0;
            if (j.sk.on || !j.convert) {
                v = ReadPixel(srow + xmap[i] * j.sbytes, j.sbytes);
                if (j.sk.on && KeyHits(j.sk, v)) continue;
            }
            uint8_t* dp = drow + i * j.dbytes;
            if (j.dk.on && !KeyHits(j.dk, ReadPixel(dp, j.dbytes))) continue;
            if (j.convert) {
                const uint32_t argb = g_row[size_t(xmap[i] - lo)];
                v = j.df->pal8 ? g_nearest(j.dpal, argb) : g_packer.One(argb);
            }
            WritePixel(dp, j.dbytes, v | j.orMask);
        }
    }
}


}  // namespace

void KeyRow(const BlitKey& k, const uint8_t* src, DWORD bytes, int n, uint8_t* keyed) {
    switch (bytes) {
    case 1: KeyRowOf<uint8_t>(k, src, n, keyed); return;
    case 2: KeyRowOf<uint16_t>(k, src, n, keyed); return;
    case 4: KeyRowOf<uint32_t>(k, src, n, keyed); return;
    default:
        for (int i = 0; i < n; i++) keyed[i] = KeyHits(k, ReadPixel(src + size_t(i) * bytes, bytes)) ? 0xFF : 0;
    }
}

bool SameLayout(const Format& a, const Format& b) {
    if (a.bpp != b.bpp || a.pal8 != b.pal8 || a.zbuf != b.zbuf) return false;
    if (a.pal8 || a.zbuf) return true;
    return a.r == b.r && a.g == b.g && a.b == b.b;  // alpha vs. X bits copy unchanged
}

void DrawBlit(Buffer* db, const RECT& d, const Buffer* sb, const RECT& s, const BlitParams& p,
              const std::vector<RECT>& clips) {
    BlitJob j = {};
    j.dst = db->bits;
    j.dpitch = db->pitch;
    j.src = sb->bits;
    j.spitch = sb->pitch;
    j.dbytes = int(db->fmt.Bytes());
    j.sbytes = int(sb->fmt.Bytes());
    j.d0 = d;
    j.s0 = s;
    j.sf = &sb->fmt;
    j.df = &db->fmt;
    j.spal = p.spal;
    j.dpal = p.dpal;
    j.convert = !SameLayout(sb->fmt, db->fmt);
    j.orMask = p.orMask;
    j.mirrorX = p.mirrorX;
    j.mirrorY = p.mirrorY;
    j.sk = p.srcKey;
    j.dk = p.dstKey;
    if (j.convert && j.dpal) g_nearest.Prepare(j.dpal);

    // A plain copy (any pixel size): a row at a time; overlapping in the same memory (a
    // scroll), in the order that reads each row before it is written (one clip rectangle:
    // with more, one could overwrite what another reads).
    const bool plain = !j.convert && j.dbytes == j.sbytes && !j.sk.on && !j.dk.on && !j.mirrorX && !j.mirrorY &&
                       !j.orMask && d.right - d.left == s.right - s.left && d.bottom - d.top == s.bottom - s.top &&
                       (sb != db || clips.size() == 1);
    if (plain) {
        const bool up = sb == db && d.top > s.top;
        for (const RECT& c : clips) {
            const size_t bytes = size_t(c.right - c.left) * j.dbytes;
            for (LONG i = 0, h = c.bottom - c.top; i < h; i++) {
                const LONG y = up ? c.bottom - 1 - i : c.top + i;
                memmove(db->Row(y) + size_t(c.left) * j.dbytes,
                        sb->Row(s.top + (y - d.top)) + size_t(s.left + (c.left - d.left)) * j.sbytes, bytes);
            }
        }
        return;
    }
    // Copy the source rectangle first when it overlaps the destination in the same memory.
    if (sb == db) {
        RECT ov;
        if (IntersectRect(&ov, &s, &d)) {
            const LONG sw = s.right - s.left, sh = s.bottom - s.top;
            const size_t row = size_t(sw) * j.sbytes;
            std::vector<uint8_t>& temp = g_temp;
            temp.resize(row * size_t(sh));
            for (LONG y = 0; y < sh; y++) memcpy(temp.data() + row * y, sb->Row(s.top + y) + size_t(s.left) * j.sbytes, row);
            j.src = temp.data();
            j.spitch = LONG(row);
            j.s0 = {0, 0, sw, sh};
            j.overlapped = true;
        }
    }

    for (const RECT& c : clips) {
        j.dc = c;
        if (!j.convert && j.dbytes == j.sbytes) {
            switch (j.dbytes) {
            case 1: BlitSameFormat<uint8_t>(j); break;
            case 2: BlitSameFormat<uint16_t>(j); break;
            case 4: BlitSameFormat<uint32_t>(j); break;
            default: BlitGeneric(j); break;
            }
        } else {
            BlitGeneric(j);
        }
    }
}

// gpu2d: the source column of each column of `dc` (a clip rectangle of the destination d0)
// and the source row of each row, as DrawBlit's blit from s0 picks them (BuildMap).
void StretchMaps(const RECT& d0, const RECT& s0, const RECT& dc, bool mirrorX, bool mirrorY, std::vector<int>* xs,
                 std::vector<int>* ys) {
    BuildMap(*xs, d0.left, int64_t(d0.right) - d0.left, s0.left, int64_t(s0.right) - s0.left, mirrorX, false, dc.left,
             dc.right, false);
    BuildMap(*ys, d0.top, int64_t(d0.bottom) - d0.top, s0.top, int64_t(s0.bottom) - s0.top, mirrorY, false, dc.top,
             dc.bottom, true);
}

}  // namespace dd2d9
