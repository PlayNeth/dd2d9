// Internal overlay structures and helpers shared by overlay.cpp and overlaygpu.cpp.
#pragma once
#include "overlay.h"

#include "objects.h"

namespace dd2d9 {

struct OverlayLayer {
    Buffer* buf;
    unsigned serial;  // buf->cpuSerial when taken: the GPU path's copy is current while equal
    PALETTEENTRY pal[256];
    RECT src, dst;
    DWORD flags, ddfx;
    DDCOLORKEY destKey, srcKey;
    // The GPU path's keys, as the colours they show (the destination's through the primary's
    // format and palette, a FourCC source key as it decodes): the ends of a range (of an RGB
    // format: an index range or a YUV one compares its low end alone there), and its tolerance.
    uint32_t destKeyArgb, srcKeyArgb, destKeyHiArgb, srcKeyHiArgb;
    float destEps;
    bool unkeyed = false;  // (PrepareOverlays) a windowed key shown nowhere under it: drawn whole
    // Bob (DDOVER_BOB, a field named by the last flip): the field shown (0 even, 1 odd; -1 the
    // whole surface), its own lines alone when the surface interleaves both (src then in rows of
    // the field), as the odd lines of a frame half a line of the field lower.
    int field = -1;
    bool interleaved = false;
    ColorTransform color;  // its colour controls (IDirectDrawColorControl)
    bool colored = false;  // ...not the defaults
    // Alpha (DDOVER_ALPHA*, as the DirectX 7 SDK has it; the Voodoo3 has none): where it's shown,
    // the overlay over the frame by the weight w = (alpha * alphaScale + alphaBias) * alphaDest
    // (SourceWeight, DestWeight).
    float alphaScale = 0, alphaBias = 1, alphaDest = 1;
    Buffer* alphaSrcBuf = nullptr;   // the source alpha surface's pixels (referenced)
    Buffer* alphaDestBuf = nullptr;  // ...the destination's
    unsigned alphaSrcSerial = 0, alphaDestSerial = 0;  // (as serial)
    bool alphaDestNeg = false;
    LONG destW = 0, destH = 0;  // the primary's size, which the destination's covers
    float edgeAlpha = -1;       // edge blending's weight (-1: none)
    bool Opaque() const { return alphaScale == 0 && alphaBias == 1 && alphaDest == 1 && !alphaDestBuf && edgeAlpha < 0; }
    // The weight varies from pixel to pixel beyond the pixels' own alpha: the GPU path puts it in
    // the texels' alpha (PrepareOverlays).
    bool TexelWeights() const { return alphaSrcBuf || edgeAlpha >= 0; }
    // The source row (of the field) at t rows down the source rectangle (FieldRow: the surface's).
    float BobShift() const { return field > 0 ? 0.5f : 0.0f; }
    LONG FieldRow(LONG row) const { return interleaved && field >= 0 ? 2 * row + field : row; }
};

bool OverlayKeyShows(const OverlayLayer* l, const Buffer* primaryBits, const RECT& area, const OverlayGdi* gdi);
float SourceWeight(const OverlayLayer* l, const uint32_t* decoded, LONG x, LONG y, uint32_t argb);

}  // namespace dd2d9
