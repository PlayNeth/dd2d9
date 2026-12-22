// d3d7test: textures (drawn into, colour keyed, filtered, their formats) and cube maps.
#include "d3d7test.h"

#include <initializer_list>

// Render to texture: a red clear and a green quad into a texture surface, then that
// texture drawn onto the back buffer (twice, the second time after drawing into it
// again: the GPU copy must follow).
void D3d7Test::RenderToTexture() {
    DDSURFACEDESC2 t = TargetDesc();
    IDirectDrawSurface7* tex = nullptr;
    HRESULT hr = dd->CreateSurface(&t, &tex, nullptr);
    CHECK(SUCCEEDED(hr) && tex, "render-target texture -> 0x%08lx", hr);
    for (int pass = 0; tex && pass < 2; pass++) {
        const DWORD col = pass ? 0x0000FF : 0x00FF00;
        dev->SetRenderTarget(tex, 0);
        D3DVIEWPORT7 tv = {0, 0, 64, 64, 0.0f, 1.0f};
        dev->SetViewport(&tv);
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFFFF0000, 1.0f, 0);
        dev->BeginScene();
        Vertex q[4] = {{0, 0, 0.5f, 1, col | 0xFF000000}, {32, 0, 0.5f, 1, col | 0xFF000000},
                       {0, 64, 0.5f, 1, col | 0xFF000000}, {32, 64, 0.5f, 1, col | 0xFF000000}};
        dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, q, 4, 0);
        dev->EndScene();
        dev->SetRenderTarget(back, 0);
        D3DVIEWPORT7 bv = {0, 0, DWORD(w), DWORD(h), 0.0f, 1.0f};
        dev->SetViewport(&bv);
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
        dev->SetTexture(0, tex);
        dev->BeginScene();
        TV quad[4] = {{0, 0, 0.5f, 1, 0xFFFFFFFF, 0, 0}, {128, 0, 0.5f, 1, 0xFFFFFFFF, 1, 0},
                      {0, 128, 0.5f, 1, 0xFFFFFFFF, 0, 1}, {128, 128, 0.5f, 1, 0xFFFFFFFF, 1, 1}};
        dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, quad, 4, 0);
        dev->EndScene();
        dev->SetTexture(0, nullptr);
        const DWORD l = Pixel(16, 64), r = Pixel(112, 64);
        CHECK(l == col && r == 0xFF0000, "render to texture, pass %d: left 0x%06lx, right 0x%06lx", pass + 1, l, r);
    }
    if (!tex) return;
    ColourKeyedTarget(tex);
    tex->Release();
}

// Drawn into, then used colour-keyed (its red the key): the red half transparent.
void D3d7Test::ColourKeyedTarget(IDirectDrawSurface7* tex) {
    DDPIXELFORMAT pf = {};
    pf.dwSize = sizeof(pf);
    tex->GetPixelFormat(&pf);
    DDCOLORKEY red = {pf.dwRBitMask, pf.dwRBitMask};
    tex->SetColorKey(DDCKEY_SRCBLT, &red);
    DrawInto(tex);
    dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, TRUE);
    DrawWith(tex);
    dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, FALSE);
    tex->SetColorKey(DDCKEY_SRCBLT, nullptr);
    const DWORD l = Pixel(16, 64), r = Pixel(112, 64);
    CHECK(l == 0x00FF00 && r == 0, "colour-keyed render-target texture: left 0x%06lx, right 0x%06lx (keyed out)", l, r);
    // The key works on the texel alone (Wine's test_colorkey_precision): with the
    // stage's alpha from a vertex alpha of 0 and no blending, the rest is still drawn.
    tex->SetColorKey(DDCKEY_SRCBLT, &red);
    dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, TRUE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
    dev->SetTexture(0, tex);
    dev->BeginScene();
    TV clear[4] = {{0, 0, 0.5f, 1, 0x00FFFFFF, 0, 0}, {128, 0, 0.5f, 1, 0x00FFFFFF, 1, 0},
                   {0, 128, 0.5f, 1, 0x00FFFFFF, 0, 1}, {128, 128, 0.5f, 1, 0x00FFFFFF, 1, 1}};
    dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, clear, 4, 0);
    dev->EndScene();
    dev->SetTexture(0, nullptr);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_CURRENT);
    dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, FALSE);
    tex->SetColorKey(DDCKEY_SRCBLT, nullptr);
    const DWORD l2 = Pixel(16, 64), r2 = Pixel(112, 64);
    CHECK(l2 == 0x00FF00 && r2 == 0, "colour key with a vertex alpha of 0: left 0x%06lx, right 0x%06lx (keyed out)", l2, r2);
    // Stage 0's alpha from the vertices read by stage 1 (BLENDCURRENTALPHA: a splat's
    // blend weight) stays the vertices' with the key on: a weight of 1/255 shows stage
    // 1's blue, not the texture's green.
    tex->SetColorKey(DDCKEY_SRCBLT, &red);
    dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, TRUE);
    dev->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFF0000FF);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_BLENDCURRENTALPHA);
    dev->SetTextureStageState(1, D3DTSS_COLORARG1, D3DTA_CURRENT);
    dev->SetTextureStageState(1, D3DTSS_COLORARG2, D3DTA_TFACTOR);
    dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
    dev->SetTexture(0, tex);
    dev->BeginScene();
    TV weight[4] = {{0, 0, 0.5f, 1, 0x01FFFFFF, 0, 0}, {128, 0, 0.5f, 1, 0x01FFFFFF, 1, 0},
                    {0, 128, 0.5f, 1, 0x01FFFFFF, 0, 1}, {128, 128, 0.5f, 1, 0x01FFFFFF, 1, 1}};
    dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, weight, 4, 0);
    dev->EndScene();
    dev->SetTexture(0, nullptr);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(1, D3DTSS_COLORARG2, D3DTA_CURRENT);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    dev->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFFFFFF);
    dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, FALSE);
    tex->SetColorKey(DDCKEY_SRCBLT, nullptr);
    const DWORD l3 = Pixel(16, 64);
    CHECK((l3 & 0xFF) >= 0xF0 && ((l3 >> 8) & 0xFF) < 0x10,
          "colour key with stage 0's vertex alpha read by stage 1: left 0x%06lx (stage 1's blue)", l3);
}

// A viewport larger than the render target (kept from the back buffer, S
// §SetRenderTarget): untransformed vertices mapped by it, the target cutting what is
// outside. A quad over the viewport's top-left quarter covers all of the 64x64 target.
void D3d7Test::LargerViewport() {
    IDirectDrawSurface7* small = nullptr;
    DDSURFACEDESC2 t = TargetDesc();
    if (SUCCEEDED(dd->CreateSurface(&t, &small, nullptr))) {
        struct V { float x, y, z; DWORD c; };
        const V q[4] = {{-1.0f, 1.0f, 0.5f, 0xFF00FF00}, {-0.5f, 1.0f, 0.5f, 0xFF00FF00},
                        {-1.0f, 0.5f, 0.5f, 0xFF00FF00}, {-0.5f, 0.5f, 0.5f, 0xFF00FF00}};
        dev->SetRenderTarget(small, 0);
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
        dev->BeginScene();
        dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_DIFFUSE, const_cast<V*>(q), 4, 0);
        dev->EndScene();
        dev->SetRenderTarget(back, 0);
        const DWORD a = PixelOf(small, 8, 8), b = PixelOf(small, 56, 56);
        CHECK(a == 0x00FF00 && b == 0x00FF00, "viewport larger than the render target: %06lx %06lx (all drawn)", a, b);
        small->Release();
    } else {
        CHECK(false, "a render target smaller than the viewport made");
    }
}

// A render target drawn into, blitted to the back buffer (copied on the GPU): as is, and
// stretched 2x.
void D3d7Test::TargetBlitted() {
    IDirectDrawSurface7* rt = nullptr;
    DDSURFACEDESC2 t = TargetDesc();
    if (SUCCEEDED(dd->CreateSurface(&t, &rt, nullptr))) {
        DrawInto(rt);
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
        RECT at = {100, 10, 164, 74}, big = {200, 10, 328, 138};
        const HRESULT h1 = back->Blt(&at, rt, nullptr, DDBLT_WAIT, nullptr);
        const HRESULT h2 = back->Blt(&big, rt, nullptr, DDBLT_WAIT, nullptr);
        const DWORD a = Pixel(110, 40), b = Pixel(160, 40), c = Pixel(220, 70), e = Pixel(320, 70), o = Pixel(90, 40);
        CHECK(SUCCEEDED(h1) && SUCCEEDED(h2) && a == 0x00FF00 && b == 0xFF0000 && c == 0x00FF00 && e == 0xFF0000 && o == 0,
              "render target blitted to the back buffer: %06lx %06lx, stretched %06lx %06lx, outside %06lx", a, b, c, e, o);
        rt->Release();
    } else {
        CHECK(false, "a render target to blit made");
    }
}

// A mipmapped render-target texture drawn into at its top level, then drawn with. (Copied on the GPU.)
void D3d7Test::MipmappedTarget() {
    DDSURFACEDESC2 m = TargetDesc();
    m.dwFlags |= DDSD_MIPMAPCOUNT;
    m.dwMipMapCount = 2;
    m.ddsCaps.dwCaps |= DDSCAPS_MIPMAP | DDSCAPS_COMPLEX;
    IDirectDrawSurface7* mip = nullptr;
    HRESULT hr = dd->CreateSurface(&m, &mip, nullptr);
    if (mip) {
        DrawInto(mip);
        DrawWith(mip);
        const DWORD l = Pixel(16, 64), r = Pixel(112, 64);
        CHECK(l == 0x00FF00 && r == 0xFF0000, "mipmapped render-target texture: left 0x%06lx, right 0x%06lx", l, r);
        mip->Release();
    } else {
        CHECK(false, "mipmapped render-target texture -> 0x%08lx", hr);
    }
}

// A 64x64 texture of one-pixel black and white squares drawn 8x8, point-filtered and
// with no mip filter: black or white without mipmaps; grey with mipmaps=on (the GPU's
// smaller levels average it).
void D3d7Test::CheckerTexture() {
    DDSURFACEDESC2 c = TextureDesc(64, 64, 32);
    IDirectDrawSurface7* checker = nullptr;
    HRESULT hr = dd->CreateSurface(&c, &checker, nullptr);
    CHECK(SUCCEEDED(hr) && checker, "checker texture -> 0x%08lx", hr);
    DDSURFACEDESC2 l = {};
    l.dwSize = sizeof(l);
    if (checker && SUCCEEDED(checker->Lock(nullptr, &l, DDLOCK_WAIT, nullptr))) {
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 64; x++)
                reinterpret_cast<DWORD*>(static_cast<BYTE*>(l.lpSurface) + y * l.lPitch)[x] = ((x + y) & 1) ? 0xFFFFFF : 0;
        checker->Unlock(nullptr);
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFFFF0000, 1.0f, 0);
        dev->SetTexture(0, checker);
        dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTFN_POINT);
        dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTFG_POINT);
        dev->SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTFP_NONE);
        dev->BeginScene();
        TV small[4] = {{0, 0, 0.5f, 1, 0xFFFFFFFF, 0, 0}, {8, 0, 0.5f, 1, 0xFFFFFFFF, 1, 0},
                       {0, 8, 0.5f, 1, 0xFFFFFFFF, 0, 1}, {8, 8, 0.5f, 1, 0xFFFFFFFF, 1, 1}};
        dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, small, 4, 0);
        dev->EndScene();
        dev->SetTexture(0, nullptr);
        const DWORD p = Pixel(4, 4), g = (p >> 8) & 0xFF;
        const char* what = p == 0 || p == 0xFFFFFF ? "no mipmaps" : (g > 0x40 && g < 0xC0) ? "mipmapped (mipmaps=on)" : "?";
        CHECK(what[0] != '?', "checker texture drawn 8x smaller: 0x%06lx, %s", p, what);
        // Drawn 1:1 at whole coordinates with bilinear filtering: Direct3D's pixel centres
        // fall on texel edges (each pixel blends two texels: grey); alternatepixelcenter=on
        // puts them on texel centres (exact black and white).
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFFFF0000, 1.0f, 0);
        dev->SetTexture(0, checker);
        dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTFN_LINEAR);
        dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTFG_LINEAR);
        dev->BeginScene();
        TV one[4] = {{0, 0, 0.5f, 1, 0xFFFFFFFF, 0, 0}, {64, 0, 0.5f, 1, 0xFFFFFFFF, 1, 0},
                     {0, 64, 0.5f, 1, 0xFFFFFFFF, 0, 1}, {64, 64, 0.5f, 1, 0xFFFFFFFF, 1, 1}};
        dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, one, 4, 0);
        dev->EndScene();
        dev->SetTexture(0, nullptr);
        dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTFN_POINT);
        dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTFG_POINT);
        const DWORD q = Pixel(10, 10), qg = (q >> 8) & 0xFF;
        const char* centre = q == 0 || q == 0xFFFFFF ? "texel centres (alternatepixelcenter=on)"
                             : (qg > 0x40 && qg < 0xC0) ? "texel edges (Direct3D's)" : "?";
        CHECK(centre[0] != '?', "checker texture drawn 1:1, bilinear: 0x%06lx, pixel centres on %s", q, centre);
    }
    if (checker) checker->Release();
}

// One-pixel vertical stripes drawn 64x8, squashed only vertically, with linear and mip
// filtering: mipmapped (the game's levels or mipmaps=on), an isotropic filter picks a
// level small enough for the vertical squash and blurs the stripes grey; anisotropy=8
// and up keeps them.
void D3d7Test::SquashedStripes() {
    DDSURFACEDESC2 c = TextureDesc(64, 64, 32);
    c.dwFlags |= DDSD_MIPMAPCOUNT;
    c.dwMipMapCount = 7;
    c.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_MIPMAP | DDSCAPS_COMPLEX;
    IDirectDrawSurface7* checker = nullptr;
    HRESULT hr = dd->CreateSurface(&c, &checker, nullptr);
    CHECK(SUCCEEDED(hr) && checker, "mipmapped stripes texture -> 0x%08lx", hr);
    IDirectDrawSurface7* level = checker;
    if (level) level->AddRef();
    for (int n = 64; level && n >= 1; n /= 2) {  // every level: stripes, the small ones grey
        DDSURFACEDESC2 m = {};
        m.dwSize = sizeof(m);
        if (SUCCEEDED(level->Lock(nullptr, &m, DDLOCK_WAIT, nullptr))) {
            for (int y = 0; y < n; y++)
                for (int x = 0; x < n; x++)
                    reinterpret_cast<DWORD*>(static_cast<BYTE*>(m.lpSurface) + y * m.lPitch)[x] =
                        n == 64 ? ((x & 1) ? 0xFFFFFF : 0) : 0x808080;
            level->Unlock(nullptr);
        }
        DDSCAPS2 mc = {DDSCAPS_TEXTURE | DDSCAPS_MIPMAP, 0, 0, {0}};
        IDirectDrawSurface7* next = nullptr;
        level->GetAttachedSurface(&mc, &next);
        level->Release();
        level = next;
    }
    if (level) level->Release();
    if (checker) {
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFFFF0000, 1.0f, 0);
        dev->SetTexture(0, checker);
        dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTFN_LINEAR);
        dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTFG_LINEAR);
        dev->SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTFP_LINEAR);
        dev->BeginScene();
        // Half a pixel left: 1:1 across, each pixel on a texel's centre (not between two).
        TV flat[4] = {{-0.5f, 0, 0.5f, 1, 0xFFFFFFFF, 0, 0}, {63.5f, 0, 0.5f, 1, 0xFFFFFFFF, 1, 0},
                      {-0.5f, 8, 0.5f, 1, 0xFFFFFFFF, 0, 1}, {63.5f, 8, 0.5f, 1, 0xFFFFFFFF, 1, 1}};
        dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, flat, 4, 0);
        dev->EndScene();
        dev->SetTexture(0, nullptr);
        dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTFN_POINT);
        dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTFG_POINT);
        dev->SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTFP_NONE);
        int lo = 255, hi = 0;
        for (int x = 20; x < 28; x++) {
            const int g = int((Pixel(x, 4) >> 8) & 0xFF);
            lo = std::min(lo, g);
            hi = std::max(hi, g);
        }
        CHECK(true, "stripes squashed 8x vertically: green %d..%d, %s", lo, hi,
              hi - lo > 0x60 ? "stripes kept (anisotropic)" : "blurred (isotropic)");
    }
    if (checker) checker->Release();
}

// An 8-bit palettized texture whose palette has DDPCAPS_ALPHA (each entry's peFlags is
// its alpha, as PopCap's SexyApp games use them: Bejeweled 2's menu). Drawn
// alpha-blended on black, its left half (alpha 0x40) must come out dark grey and its
// right half (alpha 0xFF) white.
void D3d7Test::AlphaPalette() {
    D3DDEVICEDESC7 caps3d = {};
    const bool alphaPalCaps = SUCCEEDED(dev->GetCaps(&caps3d)) &&
                              (caps3d.dpcTriCaps.dwTextureCaps & D3DPTEXTURECAPS_ALPHAPALETTE);
    DDSURFACEDESC2 pd = TextureDesc(64, 64, 8);
    IDirectDrawSurface7* ptex = nullptr;
    IDirectDrawPalette* apal = nullptr;
    PALETTEENTRY ents[256] = {};
    ents[1] = {0xFF, 0xFF, 0xFF, 0x40};
    ents[2] = {0xFF, 0xFF, 0xFF, 0xFF};
    HRESULT hr = dd->CreateSurface(&pd, &ptex, nullptr);
    const HRESULT hp = dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256 | DDPCAPS_ALPHA, ents, &apal, nullptr);
    CHECK(SUCCEEDED(hr) && ptex && SUCCEEDED(hp) && apal, "alpha-palette texture -> 0x%08lx, palette -> 0x%08lx", hr, hp);
    DDSURFACEDESC2 pl = {};
    pl.dwSize = sizeof(pl);
    HRESULT hs = E_FAIL, hl = E_FAIL;
    if (ptex && apal && SUCCEEDED(hs = ptex->SetPalette(apal))) hl = ptex->Lock(nullptr, &pl, DDLOCK_WAIT, nullptr);
    if (ptex && apal)
        CHECK(SUCCEEDED(hs) && SUCCEEDED(hl), "alpha-palette texture: SetPalette 0x%08lx, Lock 0x%08lx", hs, hl);
    if (SUCCEEDED(hl)) {
        for (int y = 0; y < 64; y++) {
            memset(static_cast<BYTE*>(pl.lpSurface) + y * pl.lPitch, 1, 32);
            memset(static_cast<BYTE*>(pl.lpSurface) + y * pl.lPitch + 32, 2, 32);
        }
        ptex->Unlock(nullptr);
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
        dev->SetTexture(0, ptex);
        dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
        dev->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
        dev->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
        dev->BeginScene();
        TV aq[4] = {{0, 0, 0.5f, 1, 0xFFFFFFFF, 0, 0}, {128, 0, 0.5f, 1, 0xFFFFFFFF, 1, 0},
                    {0, 128, 0.5f, 1, 0xFFFFFFFF, 0, 1}, {128, 128, 0.5f, 1, 0xFFFFFFFF, 1, 1}};
        dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, aq, 4, 0);
        dev->EndScene();
        dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
        dev->SetTexture(0, nullptr);
        const DWORD dark = Pixel(16, 64), light = Pixel(112, 64), dg = (dark >> 8) & 0xFF;
        CHECK(!alphaPalCaps || (dg > 0x30 && dg < 0x50 && light == 0xFFFFFF),
              "alpha-palette texture blended%s: alpha 0x40 half 0x%06lx (want about 0x404040), alpha 0xFF half 0x%06lx",
              alphaPalCaps ? "" : " (no D3DPTEXTURECAPS_ALPHAPALETTE: not checked)", dark, light);
    }
    if (ptex) ptex->Release();
    if (apal) apal->Release();
}

// A cut-out sprite (alpha tested) whose texture is transparent except a white column
// at its left edge, drawn with its right edge at a fractional position: nothing may
// show past that edge. (With antialiasing, the edge pixels' texture coordinate falls
// just past 1, and wrapping reads the white column there unless dd2d9 clamps.)
void D3d7Test::CutOutSprite() {
    DDSURFACEDESC2 a = TextureDesc(16, 16, 32, true);
    IDirectDrawSurface7* sprite = nullptr;
    HRESULT hr = dd->CreateSurface(&a, &sprite, nullptr);
    DDSURFACEDESC2 sl = {};
    sl.dwSize = sizeof(sl);
    if (SUCCEEDED(hr) && sprite && SUCCEEDED(sprite->Lock(nullptr, &sl, DDLOCK_WAIT, nullptr))) {
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 16; x++)
                reinterpret_cast<DWORD*>(static_cast<BYTE*>(sl.lpSurface) + y * sl.lPitch)[x] = x == 0 ? 0xFFFFFFFF : 0;
        sprite->Unlock(nullptr);
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
        dev->SetTexture(0, sprite);
        dev->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, TRUE);
        dev->SetRenderState(D3DRENDERSTATE_ALPHAREF, 0x80);
        dev->SetRenderState(D3DRENDERSTATE_ALPHAFUNC, D3DCMP_GREATER);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_ADDRESS, D3DTADDRESS_WRAP);
        dev->BeginScene();
        TV spr[4] = {{300.3f, 100, 0.5f, 1, 0xFFFFFFFF, 0, 0}, {364.3f, 100, 0.5f, 1, 0xFFFFFFFF, 1, 0},
                     {300.3f, 164, 0.5f, 1, 0xFFFFFFFF, 0, 1}, {364.3f, 164, 0.5f, 1, 0xFFFFFFFF, 1, 1}};
        dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, spr, 4, 0);
        dev->EndScene();
        dev->SetTexture(0, nullptr);
        dev->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, FALSE);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        int lit = 0;
        for (int y = 104; y < 160; y++)
            for (int x = 362; x < 368; x++)
                if (Pixel(x, y)) lit++;
        CHECK(lit == 0, "cut-out sprite's right edge: %d pixels lit past it (a line wrapped from the other side)", lit);
    } else {
        CHECK(false, "the cut-out sprite's texture made (0x%08lx) and locked", hr);
    }
    if (sprite) sprite->Release();
}

// The 8-bit palettized texture format: listed, with D3DPTEXTURECAPS_ALPHAPALETTE, unless
// palettizedtextures=off (N.I.C.E. 2 then loads its 16-bit textures).
void D3d7Test::PalettizedFormat() {
    const bool want = SettingOn("palettizedtextures");
    int pal8 = 0;
    struct Cb {
        static HRESULT WINAPI Fn(DDPIXELFORMAT* f, void* c) {
            if ((f->dwFlags & DDPF_PALETTEINDEXED8) && f->dwRGBBitCount == 8) ++*static_cast<int*>(c);
            return D3DENUMRET_OK;
        }
    };
    dev->EnumTextureFormats(Cb::Fn, &pal8);
    D3DDEVICEDESC7 dc = {};
    dev->GetCaps(&dc);
    const bool alphaPal = (dc.dpcTriCaps.dwTextureCaps & D3DPTEXTURECAPS_ALPHAPALETTE) != 0;
    CHECK(want ? pal8 == 1 : pal8 == 0 && !alphaPal,
          "palettized textures %s: 8-bit palettized formats listed %d (want %d), ALPHAPALETTE %d", want ? "on" : "off",
          pal8, want ? 1 : 0, alphaPal);
}

// Bump maps (environment-mapped bump mapping): listed with the bump-mapping operations,
// made as textures, their format kept.
void D3d7Test::BumpMaps() {
    D3DDEVICEDESC7 dc = {};
    dev->GetCaps(&dc);
    struct Found { bool u8v8 = false; } found;
    struct Cb {
        static HRESULT WINAPI Fn(DDPIXELFORMAT* f, void* c) {
            if ((f->dwFlags & DDPF_BUMPDUDV) && f->dwBumpBitCount == 16 && f->dwBumpDuBitMask == 0xFF &&
                f->dwBumpDvBitMask == 0xFF00)
                static_cast<Found*>(c)->u8v8 = true;
            return D3DENUMRET_OK;
        }
    };
    dev->EnumTextureFormats(Cb::Fn, &found);
    const bool ops = (dc.dwTextureOpCaps & D3DTEXOPCAPS_BUMPENVMAP) != 0;
    bool made = false;
    if (found.u8v8) {
        DDSURFACEDESC2 b = {};
        b.dwSize = sizeof(b);
        b.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        b.dwWidth = b.dwHeight = 16;
        b.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
        b.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
        b.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
        b.ddpfPixelFormat.dwFlags = DDPF_BUMPDUDV;
        b.ddpfPixelFormat.dwBumpBitCount = 16;
        b.ddpfPixelFormat.dwBumpDuBitMask = 0xFF;
        b.ddpfPixelFormat.dwBumpDvBitMask = 0xFF00;
        IDirectDrawSurface7* bm = nullptr;
        if (SUCCEEDED(dd->CreateSurface(&b, &bm, nullptr))) {
            DDPIXELFORMAT pf = {};
            pf.dwSize = sizeof(pf);
            bm->GetPixelFormat(&pf);
            made = (pf.dwFlags & DDPF_BUMPDUDV) && pf.dwBumpBitCount == 16 && pf.dwBumpDvBitMask == 0xFF00;
            dev->SetTexture(1, bm);  // (uploaded at the next draw: nothing drawn here)
            dev->SetTexture(1, nullptr);
            bm->Release();
        }
    }
    CHECK(found.u8v8 == ops && (!found.u8v8 || made), "bump maps: listed %d (bump-mapping caps %d), made %d", found.u8v8,
          ops, made);
}

// A texture of 8x8 pixels in the format given (its dwSize filled in here), or null.
IDirectDrawSurface7* D3d7Test::MakeTexture(const DDPIXELFORMAT& pf, DWORD caps, DWORD caps2) {
    DDSURFACEDESC2 t = {};
    t.dwSize = sizeof(t);
    t.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    t.dwWidth = t.dwHeight = 8;
    t.ddsCaps.dwCaps = DDSCAPS_TEXTURE | caps;
    t.ddsCaps.dwCaps2 = caps2;
    t.ddpfPixelFormat = pf;
    t.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
    IDirectDrawSurface7* tex = nullptr;
    dd->CreateSurface(&t, &tex, nullptr);
    return tex;
}

// Fills an 8x8 texture's rows, `rowBytes` each, with two bytes in turn.
static bool FillTexture(IDirectDrawSurface7* tex, int rowBytes, BYTE even, BYTE odd) {
    DDSURFACEDESC2 l = {};
    l.dwSize = sizeof(l);
    if (!tex || FAILED(tex->Lock(nullptr, &l, DDLOCK_WAIT, nullptr))) return false;
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < rowBytes; x++) (static_cast<BYTE*>(l.lpSurface) + y * l.lPitch)[x] = (x & 1) ? odd : even;
    tex->Unlock(nullptr);
    return true;
}

// The texture over black: its colour (or, colourOp SELECTARG2, white) through its alpha.
DWORD D3d7Test::ShowTexture(IDirectDrawSurface7* tex, bool blend, DWORD colourOp) {
    TV q[4] = {{200, 200, 0.5f, 1, 0xFFFFFFFF, 0, 0}, {232, 200, 0.5f, 1, 0xFFFFFFFF, 1, 0},
               {200, 232, 0.5f, 1, 0xFFFFFFFF, 0, 1}, {232, 232, 0.5f, 1, 0xFFFFFFFF, 1, 1}};
    dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, blend);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, colourOp);
    dev->SetTexture(0, tex);
    dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
    dev->BeginScene();
    dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, q, 4, 0);
    dev->EndScene();
    dev->SetTexture(0, nullptr);
    return Pixel(216, 216);
}

// Luminance and alpha-only textures (where the device lists them) and 1-, 2- and 4-bit
// palettized ones: made, filled through Lock and drawn. A texture Load between two
// palettized textures copies the pixels and the palette, also onto a texture drawn before.
// The states those draw with are set here for all of them, and put back.
void D3d7Test::TextureFormats() {
    struct Listed { bool l8 = false, a8l8 = false, a8 = false; } listed;
    struct Cb {
        static HRESULT WINAPI Fn(DDPIXELFORMAT* f, void* c) {
            auto* l = static_cast<Listed*>(c);
            if (f->dwFlags == DDPF_LUMINANCE && f->dwLuminanceBitCount == 8) l->l8 = true;
            if (f->dwFlags == (DDPF_LUMINANCE | DDPF_ALPHAPIXELS) && f->dwLuminanceBitCount == 16) l->a8l8 = true;
            if (f->dwFlags == DDPF_ALPHA && f->dwAlphaBitDepth == 8) l->a8 = true;
            return D3DENUMRET_OK;
        }
    };
    dev->EnumTextureFormats(Cb::Fn, &listed);
    DWORD oldStates[8] = {};
    const D3DRENDERSTATETYPE rsN[3] = {D3DRENDERSTATE_ALPHABLENDENABLE, D3DRENDERSTATE_SRCBLEND, D3DRENDERSTATE_DESTBLEND};
    const D3DTEXTURESTAGESTATETYPE tsN[5] = {D3DTSS_COLOROP, D3DTSS_ALPHAOP, D3DTSS_COLORARG1, D3DTSS_COLORARG2,
                                             D3DTSS_ALPHAARG1};
    for (int k = 0; k < 3; k++) dev->GetRenderState(rsN[k], &oldStates[k]);
    for (int k = 0; k < 5; k++) dev->GetTextureStageState(0, tsN[k], &oldStates[3 + k]);
    dev->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    if (listed.l8) LuminanceTexture();
    if (listed.a8l8) LuminanceAlphaTexture();
    LuminanceAlpha4Texture();
    if (listed.a8) AlphaTexture();
    ClearedTargets();
    PalettizedTextures();
    LoadPalettized();
    for (int k = 0; k < 3; k++) dev->SetRenderState(rsN[k], oldStates[k]);
    for (int k = 0; k < 5; k++) dev->SetTextureStageState(0, tsN[k], oldStates[3 + k]);
}

// An 8-bit luminance texture, colour keyed too, and as a render target.
void D3d7Test::LuminanceTexture() {
    DDPIXELFORMAT pf = {};
    pf.dwFlags = DDPF_LUMINANCE;
    pf.dwLuminanceBitCount = 8;
    pf.dwLuminanceBitMask = 0xFF;
    IDirectDrawSurface7* tex = MakeTexture(pf, 0, DDSCAPS2_TEXTUREMANAGE);
    const DWORD c = FillTexture(tex, 8, 0x80, 0x80) ? ShowTexture(tex, false, D3DTOP_SELECTARG1) : 0xBAD;
    CHECK(NearRgb(c, 0x808080, 10), "an 8-bit luminance texture of 0x80 shows 0x%06lx (grey 0x80)", c);
    // Colour keyed on a luminance: those texels are left out, the others drawn.
    DDCOLORKEY ck = {0x80, 0x80};
    DWORD keyedPx = 0xBAD, otherPx = 0xBAD;
    if (tex && SUCCEEDED(tex->SetColorKey(DDCKEY_SRCBLT, &ck))) {
        dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, TRUE);
        keyedPx = ShowTexture(tex, false, D3DTOP_SELECTARG1);
        FillTexture(tex, 8, 0x40, 0x40);
        otherPx = ShowTexture(tex, false, D3DTOP_SELECTARG1);
        dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, FALSE);
    }
    CHECK(NearRgb(keyedPx, 0, 10) && NearRgb(otherPx, 0x404040, 10),
          "colour keyed on luminance 0x80: its texels show 0x%06lx (nothing drawn), texels of 0x40 0x%06lx (grey 0x40)",
          keyedPx, otherPx);
    if (tex) tex->Release();
    // As a render target: a new device refuses an 8-bit one for having no palette
    // (the rule for every target below 16 bits), an existing hardware device
    // because it renders to no 8-bit surface.
    IDirectDrawSurface7* target = MakeTexture(pf, DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY, 0);
    IDirect3DDevice7* onIt = nullptr;
    const HRESULT dr = target ? d3d->CreateDevice(IID_IDirect3DHALDevice, target, &onIt) : E_FAIL;
    const HRESULT sr = target ? dev->SetRenderTarget(target, 0) : E_FAIL;
    if (SUCCEEDED(sr)) dev->SetRenderTarget(back, 0);
    CHECK(dr == DDERR_NOPALETTEATTACHED && !onIt && sr == DDERR_INVALIDCAPS,
          "an 8-bit luminance surface as a render target: CreateDevice 0x%08lx (DDERR_NOPALETTEATTACHED), "
          "SetRenderTarget 0x%08lx (DDERR_INVALIDCAPS)", dr, sr);
    if (onIt) onIt->Release();
    if (target) target->Release();
}

// A 16-bit luminance texture with alpha, colour keyed too, and as a render target.
void D3d7Test::LuminanceAlphaTexture() {
    DDPIXELFORMAT pf = {};
    pf.dwFlags = DDPF_LUMINANCE | DDPF_ALPHAPIXELS;
    pf.dwLuminanceBitCount = 16;
    pf.dwLuminanceBitMask = 0xFF;
    pf.dwLuminanceAlphaBitMask = 0xFF00;
    IDirectDrawSurface7* tex = MakeTexture(pf, 0, DDSCAPS2_TEXTUREMANAGE);
    const DWORD c = FillTexture(tex, 16, 0xFF, 0x80) ? ShowTexture(tex, true, D3DTOP_SELECTARG1) : 0xBAD;
    CHECK(NearRgb(c, 0x808080, 10), "a luminance texture with alpha (white, half opaque) shows 0x%06lx over black (grey 0x80)", c);
    // With a colour key no texel has (the texture goes to the GPU converted): the same.
    DDCOLORKEY ck = {0x1234, 0x1234};
    DWORD keyedPx = 0xBAD;
    if (tex && SUCCEEDED(tex->SetColorKey(DDCKEY_SRCBLT, &ck))) {
        dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, TRUE);
        keyedPx = ShowTexture(tex, true, D3DTOP_SELECTARG1);
        dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, FALSE);
    }
    CHECK(NearRgb(keyedPx, 0x808080, 10), "the same texture colour keyed on another value shows 0x%06lx (grey 0x80)", keyedPx);
    // As a render target: not a colour format, DDERR_INVALIDPIXELFORMAT from a new
    // device and from an existing one, which has switched to it all the same
    // (as to a Z buffer) and draws nothing until given another.
    IDirectDrawSurface7* target = MakeTexture(pf, DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY, 0);
    IDirect3DDevice7* onIt = nullptr;
    const HRESULT dr = target ? d3d->CreateDevice(IID_IDirect3DHALDevice, target, &onIt) : E_FAIL;
    const HRESULT sr = target ? dev->SetRenderTarget(target, 0) : E_FAIL;
    IDirectDrawSurface7* now = nullptr;
    dev->GetRenderTarget(&now);
    const HRESULT cr = dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0x40C02010, 1.0f, 0);
    const HRESULT br = dev->SetRenderTarget(back, 0);
    CHECK(dr == DDERR_INVALIDPIXELFORMAT && !onIt && sr == DDERR_INVALIDPIXELFORMAT && target && now == target &&
              SUCCEEDED(br),
          "a 16-bit luminance surface with alpha as a render target: CreateDevice 0x%08lx, SetRenderTarget 0x%08lx "
          "(both DDERR_INVALIDPIXELFORMAT), the device's target then is it %d, a clear 0x%08lx, the back buffer "
          "again 0x%08lx", dr, sr, now == target, cr, br);
    if (now) now->Release();
    if (onIt) onIt->Release();
    if (target) target->Release();
    if (tex) tex->Release();
}

// An 8-bit luminance texture with alpha, 4 bits each (listed by no device, made for a game that
// asks: Direct3D 9's own format or converted).
void D3d7Test::LuminanceAlpha4Texture() {
    DDPIXELFORMAT pf = {};
    pf.dwFlags = DDPF_LUMINANCE | DDPF_ALPHAPIXELS;
    pf.dwLuminanceBitCount = 8;
    pf.dwLuminanceBitMask = 0x0F;
    pf.dwLuminanceAlphaBitMask = 0xF0;
    IDirectDrawSurface7* tex = MakeTexture(pf, 0, DDSCAPS2_TEXTUREMANAGE);
    const DWORD c = FillTexture(tex, 8, 0x8F, 0x8F) ? ShowTexture(tex, true, D3DTOP_SELECTARG1) : 0xBAD;
    CHECK(NearRgb(c, 0x888888, 10), "an 8-bit luminance texture with alpha (white, 8/15 opaque) shows 0x%06lx over black (grey 0x88)", c);
    if (tex) tex->Release();
}

// An alpha-only texture.
void D3d7Test::AlphaTexture() {
    DDPIXELFORMAT pf = {};
    pf.dwFlags = DDPF_ALPHA;
    pf.dwAlphaBitDepth = 8;
    IDirectDrawSurface7* tex = MakeTexture(pf, 0, DDSCAPS2_TEXTUREMANAGE);
    const bool filled = FillTexture(tex, 8, 0x40, 0x40);
    const DWORD own = filled ? ShowTexture(tex, false, D3DTOP_SELECTARG1) : 0xBAD;
    const DWORD c = filled ? ShowTexture(tex, true, D3DTOP_SELECTARG2) : 0xBAD;
    CHECK(NearRgb(c, 0x404040, 10) && NearRgb(own, 0, 10),
          "an alpha-only texture of 0x40: white through it shows 0x%06lx over black (grey 0x40), its own colour 0x%06lx (black)",
          c, own);
    if (tex) tex->Release();
}

// A target cleared by the hardware device, as drivers on XP SP3 leave it: a 16-bit
// format without alpha keeps each channel's high bits (not rounded) and the bit no
// channel has clear; one with alpha is rounded; 32 bits without alpha has the byte
// no channel has set.
void D3d7Test::ClearedTargets() {
    struct Cleared {
        const char* name;
        DWORD bits, r, g, b, a, first, second;  // held after 0x40c02010 and 0xc0c0c0c0
    };
    static const Cleared kCleared[] = {
        {"5-6-5", 16, 0xF800, 0x07E0, 0x001F, 0, 0xC102, 0xC618},
        {"5-5-5", 16, 0x7C00, 0x03E0, 0x001F, 0, 0x6082, 0x6318},
        {"1-5-5-5", 16, 0x7C00, 0x03E0, 0x001F, 0x8000, 0x5C82, 0xDEF7},
        {"4-4-4-4", 16, 0x0F00, 0x00F0, 0x000F, 0xF000, 0x4B21, 0xBBBB},
        {"8-8-8 in 32 bits", 32, 0xFF0000, 0xFF00, 0xFF, 0, 0xFFC02010, 0xFFC0C0C0},
        {"8-8-8-8", 32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000, 0x40C02010, 0xC0C0C0C0},
    };
    for (const Cleared& k : kCleared) {
        DDPIXELFORMAT pf = {};
        pf.dwFlags = DDPF_RGB | (k.a ? DDPF_ALPHAPIXELS : 0);
        pf.dwRGBBitCount = k.bits;
        pf.dwRBitMask = k.r;
        pf.dwGBitMask = k.g;
        pf.dwBBitMask = k.b;
        pf.dwRGBAlphaBitMask = k.a;
        IDirectDrawSurface7* target = MakeTexture(pf, DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY, 0);
        const HRESULT sr = target ? dev->SetRenderTarget(target, 0) : E_FAIL;
        DWORD held[2] = {0xBAD, 0xBAD};
        if (SUCCEEDED(sr)) {
            D3DVIEWPORT7 small = {0, 0, 8, 8, 0.0f, 1.0f};
            dev->SetViewport(&small);
            for (int i = 0; i < 2; i++) {
                dev->Clear(0, nullptr, D3DCLEAR_TARGET, i ? 0xC0C0C0C0 : 0x40C02010, 1.0f, 0);
                DDSURFACEDESC2 tl = {};
                tl.dwSize = sizeof(tl);
                if (FAILED(target->Lock(nullptr, &tl, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) continue;
                held[i] = k.bits == 16 ? *static_cast<const WORD*>(tl.lpSurface) : *static_cast<const DWORD*>(tl.lpSurface);
                target->Unlock(nullptr);
            }
            dev->SetRenderTarget(back, 0);
            dev->SetViewport(&vp);
        }
        CHECK(held[0] == k.first && held[1] == k.second,
              "a %s render target (0x%08lx) cleared to 0x40c02010 holds 0x%lx (0x%lx), to 0xc0c0c0c0 0x%lx (0x%lx)", k.name,
              sr, held[0], k.first, held[1], k.second);
        if (target) target->Release();
    }
}

// Palettized, 4, 2 and 1 bits: index 3 of sixteen, 3 of four, 1 of two.
void D3d7Test::PalettizedTextures() {
    for (int bits : {4, 2, 1}) {
        DDPIXELFORMAT pf = {};
        pf.dwFlags = DDPF_RGB | (bits == 4 ? DDPF_PALETTEINDEXED4 : bits == 2 ? DDPF_PALETTEINDEXED2 : DDPF_PALETTEINDEXED1);
        pf.dwRGBBitCount = DWORD(bits);
        PALETTEENTRY pe[16] = {};
        pe[bits == 1 ? 1 : 3] = {200, 40, 90, 0};
        IDirectDrawPalette* pal = nullptr;
        dd->CreatePalette(bits == 4 ? DDPCAPS_4BIT : bits == 2 ? DDPCAPS_2BIT : DDPCAPS_1BIT, pe, &pal, nullptr);
        IDirectDrawSurface7* tex = MakeTexture(pf, 0, DDSCAPS2_TEXTUREMANAGE);
        const HRESULT sp = tex && pal ? tex->SetPalette(pal) : E_FAIL;
        const BYTE v = bits == 4 ? 0x33 : 0xFF;
        const DWORD c = SUCCEEDED(sp) && FillTexture(tex, bits, v, v) ? ShowTexture(tex, false, D3DTOP_SELECTARG1) : 0xBAD;
        CHECK(NearRgb(c, 0xC8285A, 10), "a %d-bit palettized texture shows 0x%06lx (its palette's 0xc8285a; SetPalette 0x%08lx)", bits, c, sp);
        if (tex) tex->Release();
        if (pal) pal->Release();
    }
}

// Load: pixels and palette, 8-bit (a blit) and 4-bit (rows copied, as ddraw.dll's
// blitter takes no 4-bit surface), onto a texture already drawn with its own palette.
void D3d7Test::LoadPalettized() {
    for (int bits : {8, 4}) {
        DDPIXELFORMAT pf = {};
        pf.dwFlags = DDPF_RGB | (bits == 8 ? DDPF_PALETTEINDEXED8 : DDPF_PALETTEINDEXED4);
        pf.dwRGBBitCount = DWORD(bits);
        PALETTEENTRY blue[256] = {}, red[256] = {};
        for (PALETTEENTRY& e : blue) e = {0, 0, 255, 0};
        red[2] = {255, 0, 0, 0};
        const DWORD pc = bits == 8 ? DDPCAPS_8BIT | DDPCAPS_ALLOW256 : DDPCAPS_4BIT;
        IDirectDrawPalette *dp = nullptr, *sp = nullptr;
        dd->CreatePalette(pc, blue, &dp, nullptr);
        dd->CreatePalette(pc, red, &sp, nullptr);
        IDirectDrawSurface7* dst = MakeTexture(pf, 0, 0);
        IDirectDrawSurface7* src = MakeTexture(pf, DDSCAPS_SYSTEMMEMORY, 0);
        DWORD before = 0xBAD, after = 0xBAD;
        HRESULT lr = E_FAIL;
        if (dst && src && dp && sp && SUCCEEDED(dst->SetPalette(dp)) && SUCCEEDED(src->SetPalette(sp)) &&
            FillTexture(dst, bits == 8 ? 8 : 4, 0x11, 0x11) &&
            FillTexture(src, bits == 8 ? 8 : 4, bits == 8 ? 2 : 0x22, bits == 8 ? 2 : 0x22)) {
            before = ShowTexture(dst, false, D3DTOP_SELECTARG1);
            lr = dev->Load(dst, nullptr, src, nullptr, 0);
            after = ShowTexture(dst, false, D3DTOP_SELECTARG1);
        }
        CHECK(NearRgb(before, 0x0000FF, 10) && SUCCEEDED(lr) && NearRgb(after, 0xFF0000, 10),
              "Load between %d-bit palettized textures (0x%08lx): 0x%06lx before (blue), 0x%06lx after (the source's red)",
              bits, lr, before, after);
        if (src) src->Release();
        if (dst) dst->Release();
        if (sp) sp->Release();
        if (dp) dp->Release();
    }
}

// A cube map: six faces in six colours, sampled with 3-component coordinates pointing
// at +X (red) and -Z (magenta). Where the caps offer cube maps.
void D3d7Test::CubeMap() {
    D3DDEVICEDESC7 dc = {};
    dev->GetCaps(&dc);
    if (dc.dpcTriCaps.dwTextureCaps & D3DPTEXTURECAPS_CUBEMAP) {
        DDSURFACEDESC2 cd = {};
        cd.dwSize = sizeof(cd);
        cd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        cd.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_COMPLEX;
        cd.ddsCaps.dwCaps2 = DDSCAPS2_CUBEMAP | DDSCAPS2_CUBEMAP_ALLFACES | DDSCAPS2_TEXTUREMANAGE;
        cd.dwWidth = cd.dwHeight = 8;
        SetFormat(&cd.ddpfPixelFormat, 32);
        IDirectDrawSurface7* cube = nullptr;
        HRESULT hr = dd->CreateSurface(&cd, &cube, nullptr);
        static const DWORD kCol[6] = {0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0x00FFFF, 0xFF00FF};
        bool filled = SUCCEEDED(hr) && cube;
        for (int f = 0; filled && f < 6; f++) {
            IDirectDrawSurface7* face = cube;
            if (f) {
                DDSCAPS2 fc = {0, DWORD(DDSCAPS2_CUBEMAP | (DDSCAPS2_CUBEMAP_POSITIVEX << f)), 0, {0}};
                filled = SUCCEEDED(cube->GetAttachedSurface(&fc, &face));
                if (!filled) break;
            }
            DDBLTFX ffx = {};
            ffx.dwSize = sizeof(ffx);
            ffx.dwFillColor = kCol[f];
            face->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &ffx);
            if (f) face->Release();
        }
        DWORD px = 0, nz = 0;
        if (filled) {
            dev->SetTexture(0, cube);
            dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
            dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
            dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
            dev->SetRenderState(D3DRENDERSTATE_ZENABLE, D3DZB_FALSE);
            struct TV { float x, y, z, rhw; float u, v, w; };
            const DWORD fvf = D3DFVF_XYZRHW | D3DFVF_TEX1 | D3DFVF_TEXCOORDSIZE3(0);
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
            dev->BeginScene();
            TV a[4] = {{20, 200, 0.5f, 1, 1, 0, 0}, {60, 200, 0.5f, 1, 1, 0, 0}, {20, 240, 0.5f, 1, 1, 0, 0},
                       {60, 240, 0.5f, 1, 1, 0, 0}};
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, fvf, a, 4, 0);
            TV b[4] = {{80, 200, 0.5f, 1, 0, 0, -1}, {120, 200, 0.5f, 1, 0, 0, -1}, {80, 240, 0.5f, 1, 0, 0, -1},
                       {120, 240, 0.5f, 1, 0, 0, -1}};
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, fvf, b, 4, 0);
            dev->EndScene();
            dev->SetTexture(0, nullptr);
            dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
            dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
            px = Pixel(40, 220);
            nz = Pixel(100, 220);
        }
        CHECK(filled && px == 0xFF0000 && nz == 0xFF00FF,
              "cube map sampled: +X 0x%06lx (red), -Z 0x%06lx (magenta) (0x%08lx)", px, nz, hr);
        if (cube) cube->Release();
    }
}
