// What the test programs that use DirectDraw share, beside testutil.h.
#pragma once
#include "testutil.h"

#include <ddraw.h>

// A transformed vertex with a colour (D3DFVF_XYZRHW | D3DFVF_DIFFUSE).
struct Vertex {
    float x, y, z, rhw;
    DWORD color;
};

// The usual RGB format of so many bits: 8 palettized, 16 as 5-6-5, 32 without alpha or, with
// `alpha`, with 8 bits of it.
inline void SetFormat(DDPIXELFORMAT* pf, int bpp, bool alpha = false) {
    *pf = {};
    pf->dwSize = sizeof(*pf);
    pf->dwFlags = DDPF_RGB | (bpp == 8 ? DDPF_PALETTEINDEXED8 : 0) | (alpha ? DDPF_ALPHAPIXELS : 0);
    pf->dwRGBBitCount = DWORD(bpp);
    if (bpp == 8) return;
    pf->dwRBitMask = bpp == 16 ? 0xF800 : 0xFF0000;
    pf->dwGBitMask = bpp == 16 ? 0x07E0 : 0x00FF00;
    pf->dwBBitMask = bpp == 16 ? 0x001F : 0x0000FF;
    if (alpha) pf->dwRGBAlphaBitMask = 0xFF000000;
}
