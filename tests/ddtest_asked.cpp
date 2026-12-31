// ddtest: what fmtprobe's sections 45 to 75 were answered with where dd2d9 did otherwise before 2.5.3:
// by XP SP3's RGB device, a Voodoo3 on Windows 98 (DirectX 8.1) and Windows 11's own ddraw.dll, which
// agree but where said.
#include "ddtest_scene.h"

#include <cmath>
#include <functional>
#include <string>

namespace {

DWORD Bits(float f) {
    DWORD d;
    memcpy(&d, &f, 4);
    return d;
}
bool Near(DWORD a, DWORD b, int within) {
    for (int s : {0, 8, 16})
        if (std::abs(int(a >> s & 0xFF) - int(b >> s & 0xFF)) > within) return false;
    return true;
}

struct Tl {
    float x, y, z, rhw;
    DWORD diffuse, specular;
    float u, v;
};

IDirectDrawSurface7* Texture(const Drawing& g, const DDPIXELFORMAT& f, int size, DWORD caps, DWORD caps2, DWORD levels = 0) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | (levels ? DDSD_MIPMAPCOUNT : 0);
    d.ddsCaps.dwCaps = DDSCAPS_TEXTURE | caps | (levels ? DDSCAPS_MIPMAP | DDSCAPS_COMPLEX : 0);
    d.ddsCaps.dwCaps2 = caps2;
    d.dwWidth = d.dwHeight = DWORD(size);
    d.dwMipMapCount = levels;
    d.ddpfPixelFormat = f;
    IDirectDrawSurface7* t = nullptr;
    g.dd->CreateSurface(&d, &t, nullptr);
    return t;
}
void Fill32(IDirectDrawSurface7* t, const std::function<DWORD(int, int)>& value) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    if (!t || FAILED(t->Lock(nullptr, &d, DDLOCK_WAIT, nullptr))) return;
    for (int y = 0; y < int(d.dwHeight); y++)
        for (int x = 0; x < int(d.dwWidth); x++) reinterpret_cast<DWORD*>(static_cast<BYTE*>(d.lpSurface) + y * d.lPitch)[x] = value(x, y);
    t->Unlock(nullptr);
}
void ShowTexture(const Drawing& g, IDirectDrawSurface7* t) {
    g.dev->SetTexture(0, t);
    g.dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    g.dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
}

// Texture coordinates through a matrix: the texel (its column red, its row green, 0f, 1f... ff) at three
// points of a quad of 0 to 1 both ways.
void Coordinates() {
    Drawing g;
    if (!g.Open("asked: texture coordinates")) return;
    DDPIXELFORMAT f = {};
    SetFormat(&f, 32);
    IDirectDrawSurface7* const t = Texture(g, f, 16, 0, DDSCAPS2_TEXTUREMANAGE);
    Fill32(t, [](int x, int y) { return DWORD((x * 16 + 15) << 16 | (y * 16 + 15) << 8); });
    ShowTexture(g, t);
    D3DMATRIX m = {};
    m._11 = 0.5f, m._22 = 0.25f, m._31 = 0.25f, m._32 = 0.5f, m._41 = 0.125f, m._42 = 0.0625f, m._33 = m._44 = 1.0f;
    g.dev->SetTransform(D3DTRANSFORMSTATE_TEXTURE0, &m);
    const DWORD P = D3DTTFF_PROJECTED;
    const struct {
        bool transformed;
        DWORD flags;
        int count;  // the vertices' coordinates
        DWORD want[3];
    } kWays[] = {{false, D3DTTFF_COUNT1, 2, {0x5F0F00, 0x8F0F00, 0xBF0F00}},      {false, D3DTTFF_COUNT1, 3, {0x5F0F00, 0x9F0F00, 0xCF0F00}},
                 {false, D3DTTFF_COUNT1, 4, {0x7F0F00, 0xBF0F00, 0xEF0F00}},      {false, D3DTTFF_COUNT2, 2, {0x5F8F00, 0x8FAF00, 0xBFBF00}},
                 {false, D3DTTFF_COUNT3 | P, 2, {0x5F8F00, 0x8FAF00, 0xBFBF00}},  {false, D3DTTFF_COUNT3 | P, 3, {0x9FAF00, 0xCFCF00, 0xDFCF00}},
                 {false, D3DTTFF_COUNT3 | P, 4, {0xCFCF00, 0xEFDF00, 0xFFDF00}},  {false, D3DTTFF_COUNT4 | P, 3, {0x5F6F00, 0x9F9F00, 0xCFCF00}},
                 {false, D3DTTFF_COUNT4 | P, 4, {0x3F3F00, 0x5F5F00, 0x7F6F00}},  {true, D3DTTFF_COUNT2, 2, {0x1F2F00, 0x5FAF00, 0xCFEF00}},
                 {true, D3DTTFF_COUNT3 | P, 2, {0x1F2F00, 0x5FAF00, 0xCFEF00}},   {true, D3DTTFF_COUNT3 | P, 3, {0x2F4F00, 0x8F0F00, 0xEF0F00}},
                 {true, D3DTTFF_COUNT3 | P, 4, {0x0F1F00, 0x2F5F00, 0x6F7F00}},   {true, D3DTTFF_COUNT4 | P, 2, {0x1F2F00, 0x5FAF00, 0xCFEF00}},
                 {true, D3DTTFF_COUNT4 | P, 3, {0x2F4F00, 0x8F0F00, 0xEF0F00}},   {true, D3DTTFF_COUNT4 | P, 4, {0x0F1F00, 0x2F5F00, 0x6F7F00}}};
    char ps[8] = "";
    GetPrivateProfileStringA("dd2d9", "gpups", "on", ps, sizeof(ps), ".\\dd2d9.ini");
    const bool ffp = !_stricmp(ps, "off");
    g.dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
    g.dev->BeginScene();
    int cell = 0;
    for (const auto& w : kWays) {
        const int cx = cell % 8 * 16, cy = cell / 8 * 16;
        cell++;
        float v[4 * 8];
        const int floats = (w.transformed ? 4 : 3) + w.count;
        for (int i = 0; i < 4; i++) {
            float* p = v + i * floats;
            const float a = float(i & 1), b = float(i >> 1);
            if (w.transformed) *p++ = float(cx) + a * 16, *p++ = float(cy) + b * 16, *p++ = 0.5f, *p++ = i & 1 ? 0.5f : 1.0f;
            else *p++ = a * 2 - 1, *p++ = 1 - b * 2, *p++ = 0.5f;
            const float all[4] = {a, b, 0.5f + 0.5f * a, 2.0f};
            for (int k = 0; k < w.count; k++) *p++ = all[k];
        }
        if (w.transformed) g.Viewport(0, 0, 128);
        else g.Viewport(cx, cy, 16);
        g.dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, w.flags);
        const DWORD fvf = (w.transformed ? D3DFVF_XYZRHW : D3DFVF_XYZ) | D3DFVF_TEX1 |
                          (w.count == 3 ? D3DFVF_TEXCOORDSIZE3(0) : w.count == 4 ? D3DFVF_TEXCOORDSIZE4(0) : 0);
        g.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, fvf, v, 4, 0);
    }
    g.dev->EndScene();
    cell = 0;
    for (const auto& w : kWays) {
        const int cx = cell % 8 * 16, cy = cell / 8 * 16;
        cell++;
        DWORD got[3];
        bool ok = true;
        for (int i = 0; i < 3; i++) got[i] = PixelOf(g.rt, cx + 2 + 6 * i, cy + 2 + 6 * i) & 0xFFFFFF, ok = ok && got[i] == w.want[i];
        // Which of transformed vertices' coordinates reach the pixels is Direct3D 9's to say: DXVK puts the one the
        // count names over the 4th, and without dd2d9's pixel shader the division is its own too.
        if (!ok && w.transformed && (w.flags & P) && (ffp || w.count > int(w.flags & 0xFF))) {
            fprintf(g_out, "SKIP asked: transformed vertices, COUNT%lu PROJECTED, %d coordinates, by this Direct3D 9: %06lx %06lx %06lx\n", w.flags & 0xFF,
                    w.count, got[0], got[1], got[2]);
            continue;
        }
        CHECK(ok, "asked: %s vertices, COUNT%lu%s, %d coordinates: texels %06lx %06lx %06lx (Windows 11: %06lx %06lx %06lx)",
              w.transformed ? "transformed" : "untransformed", w.flags & 0xFF, w.flags & P ? " PROJECTED" : "", w.count, got[0], got[1], got[2],
              w.want[0], w.want[1], w.want[2]);
    }
    // The reflection vector of an eye infinitely far is the normal.
    g.dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    g.dev->SetRenderState(D3DRENDERSTATE_LOCALVIEWER, FALSE);
    struct {
        float x, y, z, nx, ny, nz;
    } n[4];
    for (int i = 0; i < 4; i++) n[i] = {i & 1 ? 1.0f : -1.0f, i & 2 ? -1.0f : 1.0f, 0.5f, 0.55f, 0.7f, 0.45f};
    DWORD got[2];
    for (int i = 0; i < 2; i++) {
        g.dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, i ? D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR : D3DTSS_TCI_CAMERASPACENORMAL);
        g.Viewport(0, 64, 16);
        g.dev->BeginScene();
        g.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_NORMAL, n, 4, 0);
        g.dev->EndScene();
        got[i] = PixelOf(g.rt, 4, 68) & 0xFFFFFF;
    }
    CHECK(got[0] == got[1] && got[0] == 0x8FBF00, "asked: LOCALVIEWER off, texels by the normal %06lx and by the reflection vector %06lx (the same)", got[0], got[1]);
    g.dev->SetTexture(0, nullptr);
    if (t) t->Release();
}

// SetLOD: a hardware device's texture no larger than the level it names, minified or not.
void LargestLevel() {
    Drawing g;
    if (!g.Open("asked: SetLOD")) return;
    DDPIXELFORMAT f = {};
    SetFormat(&f, 32);
    IDirectDrawSurface7* const t = Texture(g, f, 64, 0, DDSCAPS2_TEXTUREMANAGE, 4);
    static const DWORD kLevels[4] = {0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00};
    IDirectDrawSurface7* level = t;
    for (int i = 0; i < 4 && level; i++) {
        Fill32(level, [&](int, int) { return kLevels[i]; });
        DDSCAPS2 c = {};
        c.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_MIPMAP;
        IDirectDrawSurface7* below = nullptr;
        level->GetAttachedSurface(&c, &below);
        if (level != t) level->Release();
        level = below;
    }
    if (level && level != t) level->Release();
    ShowTexture(g, t);
    for (const DWORD filter : {DWORD(D3DTFP_POINT), DWORD(D3DTFP_LINEAR)}) {
        g.dev->SetTextureStageState(0, D3DTSS_MIPFILTER, filter);
        DWORD got[3] = {};
        HRESULT hr = E_FAIL;
        for (DWORD lod = 0; lod < 3 && t; lod++) {
            hr = t->SetLOD(lod);
            g.dev->BeginScene();
            const Tl q[4] = {{0, 0, 0.5f, 1, 0, 0, 0, 0}, {64, 0, 0.5f, 1, 0, 0, 1, 0}, {0, 64, 0.5f, 1, 0, 0, 0, 1}, {64, 64, 0.5f, 1, 0, 0, 1, 1}};
            g.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_TLVERTEX, const_cast<Tl*>(q), 4, 0);
            g.dev->EndScene();
            got[lod] = PixelOf(g.rt, 32, 32) & 0xFFFFFF;
        }
        CHECK(got[0] == kLevels[0] && got[1] == kLevels[1] && got[2] == kLevels[2],
              "asked: SetLOD 0, 1 and 2 (0x%08lx), MIPFILTER %s, one texel a pixel: %06lx %06lx %06lx (levels 0, 1 and 2)", hr,
              filter == D3DTFP_POINT ? "POINT" : "LINEAR", got[0], got[1], got[2]);
        if (t) t->SetLOD(0);
    }
    g.dev->SetTexture(0, nullptr);
    if (t) t->Release();
}

// A 4-bit texture's texels: the low half of each byte is the left one.
void FourBits() {
    Drawing g;
    if (!g.Open("asked: a 4-bit texture")) return;
    DDPIXELFORMAT f = {};
    f.dwSize = sizeof(f);
    f.dwFlags = DDPF_RGB | DDPF_PALETTEINDEXED4;
    f.dwRGBBitCount = 4;
    IDirectDrawSurface7* const t = Texture(g, f, 4, 0, DDSCAPS2_TEXTUREMANAGE);
    PALETTEENTRY e[16] = {};
    for (int i = 0; i < 16; i++) e[i] = {BYTE(i * 16), BYTE(255 - i * 16), BYTE(i), 0};
    IDirectDrawPalette* pal = nullptr;
    g.dd->CreatePalette(DDPCAPS_4BIT, e, &pal, nullptr);
    if (t && pal) t->SetPalette(pal);
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    if (t && SUCCEEDED(t->Lock(nullptr, &d, DDLOCK_WAIT, nullptr))) {
        for (int y = 0; y < 4; y++) {
            BYTE* const row = static_cast<BYTE*>(d.lpSurface) + y * d.lPitch;
            row[0] = 0x21, row[1] = 0x43;
        }
        t->Unlock(nullptr);
    }
    ShowTexture(g, t);
    g.dev->BeginScene();
    const Tl q[4] = {{0, 0, 0.5f, 1, 0, 0, 0, 0}, {64, 0, 0.5f, 1, 0, 0, 1, 0}, {0, 64, 0.5f, 1, 0, 0, 0, 1}, {64, 64, 0.5f, 1, 0, 0, 1, 1}};
    g.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_TLVERTEX, const_cast<Tl*>(q), 4, 0);
    g.dev->EndScene();
    DWORD got[4];
    bool ok = true;
    for (int i = 0; i < 4; i++) {
        got[i] = PixelOf(g.rt, i * 16 + 8, 32) & 0xFFFFFF;
        ok = ok && Near(got[i], RGB(i + 1, 255 - (i + 1) * 16, (i + 1) * 16), 2);
    }
    CHECK(ok, "asked: a 4-bit texture of the bytes 21 43: %06lx %06lx %06lx %06lx (XP: entries 1, 2, 3 and 4)", got[0], got[1], got[2], got[3]);
    g.dev->SetTexture(0, nullptr);
    if (t) t->Release();
    if (pal) pal->Release();
}

// WRAP0: coordinates the shorter way across the texture's edge.
void Wrapping() {
    Drawing g;
    if (!g.Open("asked: WRAP0")) return;
    DDPIXELFORMAT f = {};
    SetFormat(&f, 32);
    IDirectDrawSurface7* const t = Texture(g, f, 16, 0, DDSCAPS2_TEXTUREMANAGE);
    Fill32(t, [](int x, int y) { return DWORD((x * 16 + 15) << 16 | (y * 16 + 15) << 8); });
    ShowTexture(g, t);
    const struct {
        DWORD wrap;
        float from, to;
        DWORD left, right;  // the texels a pixel from the edges
    } kWays[] = {{0, 0.1f, 0.9f, 0x2F, 0xCF},         {D3DWRAP_U, 0.1f, 0.9f, 0x1F, 0xEF}, {D3DWRAP_U, 0.9f, 0.1f, 0xEF, 0x1F},
                 {D3DWRAP_U, 0.25f, 0.75f, 0x4F, 0xBF}, {D3DWRAP_U, 0.9f, 1.1f, 0xEF, 0x1F}, {D3DWRAP_V, 0.1f, 0.9f, 0x1F, 0xEF}};
    for (const bool fan : {false, true})
        for (const auto& w : kWays) {
            const bool v = w.wrap == D3DWRAP_V;
            g.dev->SetRenderState(D3DRENDERSTATE_WRAP0, w.wrap);
            Tl q[4];
            for (int i = 0; i < 4; i++) {
                const int c = fan ? i ^ (i >> 1) : i;  // round the edge, or a strip
                const float at = c & 1 ? w.to : w.from;
                q[i] = {float(c & 1) * 16, float(c >> 1) * 16, 0.5f, 1, 0, 0, v ? 0 : at, v ? at : 0};
            }
            g.dev->BeginScene();
            WORD ix[4] = {0, 1, 2, 3};
            if (fan) g.dev->DrawIndexedPrimitive(D3DPT_TRIANGLEFAN, D3DFVF_TLVERTEX, q, 4, ix, 4, 0);
            else g.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_TLVERTEX, q, 4, 0);
            g.dev->EndScene();
            const DWORD left = PixelOf(g.rt, 1, 8) >> (v ? 8 : 16) & 0xFF, right = PixelOf(g.rt, 14, 8) >> (v ? 8 : 16) & 0xFF;
            const DWORD middle = PixelOf(g.rt, 7, 8) >> (v ? 8 : 16) & 0xFF;
            const bool across = w.wrap && std::fabs(w.from - w.to) > 0.5f;
            CHECK(left == w.left && right == w.right && (!across || middle == 0x0F || middle == 0xFF),
                  "asked: WRAP0 %lu, %s, %g to %g: %02lx, %02lx in the middle, %02lx (XP, the Voodoo3: %02lx to %02lx%s)", w.wrap, fan ? "a fan" : "a strip",
                  double(w.from), double(w.to), left, middle, right, w.left, w.right, across ? " across the edge" : "");
        }
    g.dev->SetRenderState(D3DRENDERSTATE_WRAP0, 0);
    g.dev->SetTexture(0, nullptr);
    if (t) t->Release();
}

// Lit cells, 16 pixels wide: a quad filling the viewport at z 0.5, its normal turned by an angle.
struct Lit {
    float x, y, z, nx, ny, nz;
};
void LitCell(const Drawing& g, int cell, float nx, float nz) {
    g.Viewport(cell % 8 * 16, cell / 8 * 16, 16);
    Lit q[4];
    for (int i = 0; i < 4; i++) q[i] = {i & 1 ? 1.0f : -1.0f, i & 2 ? -1.0f : 1.0f, 0.5f, nx, 0, nz};
    g.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_NORMAL, q, 4, 0);
}
DWORD CellPixel(const Drawing& g, int cell) { return PixelOf(g.rt, cell % 8 * 16 + 8, cell / 8 * 16 + 8) & 0xFFFFFF; }

// A material whose power is 0: the highlight of the last power above 0, none before there was one.
void PowerOfZero() {
    Drawing g;
    if (!g.Open("asked: a material's power of 0")) return;
    D3DLIGHT7 l = {};
    l.dltType = D3DLIGHT_DIRECTIONAL;
    l.dcvSpecular.r = l.dcvSpecular.g = l.dcvSpecular.b = 1;
    l.dvDirection.z = 1;
    g.dev->SetLight(0, &l);
    g.dev->LightEnable(0, TRUE);
    g.dev->SetRenderState(D3DRENDERSTATE_SPECULARENABLE, TRUE);
    g.dev->SetRenderState(D3DRENDERSTATE_SPECULARMATERIALSOURCE, D3DMCS_MATERIAL);
    D3DMATERIAL7 m = {};
    m.specular.r = m.specular.g = m.specular.b = 1;
    g.dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
    g.dev->BeginScene();
    int cell = 0;
    for (const float power : {0.0f, 10.0f, 0.0f}) {
        m.power = power;
        g.dev->SetMaterial(&m);
        LitCell(g, cell++, 0.3420201f, -0.9396926f);
    }
    g.dev->EndScene();
    const DWORD first = CellPixel(g, 0), ten = CellPixel(g, 1), after = CellPixel(g, 2);
    CHECK(first == 0 && Near(ten, 0x313131, 3) && Near(after, 0x313131, 3),
          "asked: the highlight of power 0, 10 and 0 again: %06lx %06lx %06lx (Windows 11: none, 313131, 313131)", first, ten, after);
}

// A spot light's falloff as its axis turns away: no brighter than the light between the axis and theta.
void SpotFalloff() {
    Drawing g;
    if (!g.Open("asked: a spot light's falloff")) return;
    D3DMATERIAL7 m = {};
    m.diffuse.r = m.diffuse.g = m.diffuse.b = 0.5f;
    m.emissive.r = 0.125f;
    g.dev->SetMaterial(&m);
    g.dev->LightEnable(0, TRUE);
    static const float kTurns[8][2] = {{0, 1}, {0.0871557f, 0.9961947f}, {0.1736482f, 0.9848078f}, {0.2588190f, 0.9659258f},
                                       {0.3420201f, 0.9396926f}, {0.5f, 0.8660254f}, {0.7071068f, 0.7071068f}, {0.8660254f, 0.5f}};
    const struct {
        float falloff;
        DWORD want[8];
    } kWays[] = {{1, {0x715151, 0x6F4F4F, 0x694949, 0x5D3D3D, 0x543434, 0x543434, 0x543434, 0x3B1C1C}},
                 {5, {0x3E1E1E, 0x472727, 0x543434, 0x543434, 0x543434, 0x543434, 0x543434, 0x220202}}};
    g.dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
    g.dev->BeginScene();
    int cell = 0;
    for (const auto& w : kWays)
        for (const auto& t : kTurns) {
            D3DLIGHT7 l = {};
            l.dltType = D3DLIGHT_SPOT;
            l.dcvDiffuse.r = l.dcvDiffuse.g = l.dcvDiffuse.b = 1;
            l.dvPosition.z = -1.5f;
            l.dvDirection.x = t[0], l.dvDirection.z = t[1];
            l.dvRange = 10, l.dvAttenuation0 = 1;
            l.dvTheta = 1.04719755f, l.dvPhi = 1.74532925f, l.dvFalloff = w.falloff;
            g.dev->SetLight(0, &l);
            LitCell(g, cell++, 0, -1);
        }
    g.dev->EndScene();
    cell = 0;
    for (const auto& w : kWays) {
        std::string got;
        bool ok = true;
        for (const DWORD want : w.want) {
            const DWORD c = CellPixel(g, cell++);
            char s[16];
            snprintf(s, sizeof(s), " %06lx", c);
            got += s, ok = ok && Near(c, want, 3);
        }
        CHECK(ok, "asked: a spot light of 60 and 100 degrees, falloff %g, its axis turned by 0, 5, 10, 15, 20, 30, 45, 60:%s (Windows 11: %06lx to %06lx)",
              double(w.falloff), got.c_str(), w.want[0], w.want[7]);
    }
}

// A second pass over what such a light lit, unlit and only where the depth is the same (a light map, a
// decal): it covers every pixel of the first, however dd2d9 draws the two.
void SecondPass() {
    Drawing g;
    if (!g.Open("asked: a second pass over a spot-lit surface")) return;
    DDSURFACEDESC2 zd = {};
    zd.dwSize = sizeof(zd);
    zd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    zd.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | DDSCAPS_VIDEOMEMORY;
    g.rt->GetSurfaceDesc(&zd);
    zd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    zd.ddsCaps = {};
    zd.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | DDSCAPS_VIDEOMEMORY;
    zd.ddpfPixelFormat = {};
    zd.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
    zd.ddpfPixelFormat.dwFlags = DDPF_ZBUFFER;
    zd.ddpfPixelFormat.dwZBufferBitDepth = 16;
    zd.ddpfPixelFormat.dwZBitMask = 0xFFFF;
    IDirectDrawSurface7* z = nullptr;
    HRESULT hr = g.dd->CreateSurface(&zd, &z, nullptr);
    if (SUCCEEDED(hr)) hr = g.rt->AddAttachedSurface(z);
    if (SUCCEEDED(hr)) hr = g.dev->SetRenderTarget(g.rt, 0);
    D3DMATRIX world = {}, proj = {};
    const float c = 0.8480481f, s = 0.5299192f;  // (32 degrees, about y and then x)
    world._11 = c, world._12 = s * s, world._13 = -s * c, world._22 = c, world._23 = s, world._31 = s, world._32 = -s * c, world._33 = c * c;
    world._41 = 0.1f, world._42 = -0.2f, world._43 = 3.3f, world._44 = 1;
    proj._11 = proj._22 = 1.7f, proj._33 = 1.0101f, proj._34 = 1, proj._43 = -1.0101f;
    g.dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &world);
    g.dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &proj);
    g.Viewport(0, 0, 128);
    D3DLIGHT7 l = {};
    l.dltType = D3DLIGHT_SPOT;
    l.dcvDiffuse.r = 1;
    l.dvDirection.z = 1, l.dvRange = 100, l.dvAttenuation0 = 1;
    l.dvTheta = 0.5f, l.dvPhi = 1.0f, l.dvFalloff = 1;
    g.dev->SetLight(0, &l);
    g.dev->LightEnable(0, TRUE);
    D3DMATERIAL7 m = {};
    m.diffuse.r = m.emissive.b = 1;
    g.dev->SetMaterial(&m);
    Lit v[17 * 17];
    WORD ix[16 * 16 * 6];
    for (int i = 0; i < 17 * 17; i++) {
        const float x = float(i % 17) / 8 - 1, y = float(i / 17) / 8 - 1;
        v[i] = {x * 1.3f, y * 1.3f, 0.4f * x * y, 0, 0, -1};
    }
    for (int i = 0; i < 16 * 16; i++) {
        const int a = i / 16 * 17 + i % 16;
        const int six[6] = {a, a + 1, a + 17, a + 17, a + 1, a + 18};
        for (int k = 0; k < 6; k++) ix[i * 6 + k] = WORD(six[k]);
    }
    g.dev->SetRenderState(D3DRENDERSTATE_ZENABLE, TRUE);
    g.dev->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
    g.dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
    g.dev->BeginScene();
    g.dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZ | D3DFVF_NORMAL, v, 17 * 17, ix, 16 * 16 * 6, 0);
    g.dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
    g.dev->SetRenderState(D3DRENDERSTATE_ZFUNC, D3DCMP_EQUAL);
    g.dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZ | D3DFVF_NORMAL, v, 17 * 17, ix, 16 * 16 * 6, 0);
    g.dev->EndScene();
    int white = 0, other = 0;
    for (int y = 0; y < 128; y += 3)
        for (int x = 0; x < 128; x += 3) {
            const DWORD p = PixelOf(g.rt, x, y) & 0xFFFFFF;
            white += p == 0xFFFFFF, other += p && p != 0xFFFFFF;
        }
    CHECK(SUCCEEDED(hr) && white > 200 && !other, "asked: a second pass, unlit, with ZFUNC EQUAL (0x%08lx): %d of %d pixels covered again", hr, white,
          white + other);
    if (z) g.rt->DeleteAttachedSurface(0, z), z->Release();
}

// ProcessVertices: the vertex's own specular where no highlight is made, and a vertex past the
// viewport's side but within the guard band projected as the ones inside.
void Processed() {
    Drawing g;
    if (!g.Open("asked: ProcessVertices")) return;
    g.Viewport(0, 0, 64);
    struct In {
        float x, y, z, nx, ny, nz;
        DWORD diffuse, specular;
    };
    struct Out {
        float x, y, z, rhw;
        DWORD diffuse, specular;
    };
    D3DVERTEXBUFFERDESC d = {};
    d.dwSize = sizeof(d);
    d.dwCaps = D3DVBCAPS_SYSTEMMEMORY;
    d.dwNumVertices = 3;
    IDirect3DVertexBuffer7 *from = nullptr, *to = nullptr;
    d.dwFVF = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_SPECULAR;
    g.d3d->CreateVertexBuffer(&d, &from, 0);
    d.dwFVF = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR;
    g.d3d->CreateVertexBuffer(&d, &to, 0);
    void* p = nullptr;
    if (from && SUCCEEDED(from->Lock(DDLOCK_WAIT, &p, nullptr))) {
        const In v[3] = {{0, 0, 0.5f, 0, 0, -1, 0x11223344, 0x55667788}, {3, 0, 0.5f, 0, 0, -1, 0x11223344, 0x55667788}, {0, 0, 1.5f, 0, 0, -1, 0x11223344, 0x55667788}};
        memcpy(p, v, sizeof(v));
        from->Unlock();
    }
    HRESULT hr = to && from ? to->ProcessVertices(D3DVOP_TRANSFORM | D3DVOP_CLIP | D3DVOP_LIGHT, 0, 3, from, 0, g.dev, 0) : E_FAIL;
    Out o[3] = {};
    if (to && SUCCEEDED(to->Lock(DDLOCK_WAIT | DDLOCK_READONLY, &p, nullptr))) memcpy(o, p, sizeof(o)), to->Unlock();
    CHECK(hr == D3D_OK && o[0].specular == 0x55667788, "asked: ProcessVertices lighting without a highlight (0x%08lx): specular %08lx (the vertex's own 55667788)", hr,
          o[0].specular);
    CHECK(o[1].x == 128 && o[1].y == 32 && o[2].x == 0.5f && o[2].z == 1.5f,
          "asked: ProcessVertices with CLIP: a vertex past the right edge %g,%g (projected, 128,32); one past the far plane %g,%g,%g (in clip space, 0.5,0.5,1.5)",
          double(o[1].x), double(o[1].y), double(o[2].x), double(o[2].y), double(o[2].z));
    if (from) from->Release();
    if (to) to->Release();
}

// The clip status with user clip planes: they are numbered as they are on, and cut the extents.
void PlaneStatus() {
    Drawing g;
    if (!g.Open("asked: the user clip planes' status")) return;
    g.Viewport(0, 0, 64);
    float right[4] = {1, 0, 0, 0}, above[4] = {0, 2, 0, 0.5f}, slant[4] = {1, 1, 0, 0};
    g.dev->SetClipPlane(0, right), g.dev->SetClipPlane(1, above), g.dev->SetClipPlane(5, slant);
    g.dev->SetRenderState(D3DRENDERSTATE_EXTENTS, TRUE);
    const struct {
        DWORD planes, status;
        float maxx, maxy;
    } kWays[] = {{0, 0, 57, 57}, {1, 0x40, 57, 57}, {2, 0x40, 57, 41}, {3, 0xC0, 57, 41}, {32, 0x40, 57, 57}};
    for (const auto& w : kWays) {
        g.dev->SetRenderState(D3DRENDERSTATE_CLIPPLANEENABLE, w.planes);
        D3DCLIPSTATUS cs = {};
        cs.dwFlags = D3DCLIPSTATUS_STATUS | D3DCLIPSTATUS_EXTENTS2;
        g.dev->SetClipStatus(&cs);
        float q[4][3];
        for (int i = 0; i < 4; i++) q[i][0] = i & 1 ? 0.75f : -0.75f, q[i][1] = i & 2 ? -0.75f : 0.75f, q[i][2] = 0.5f;
        g.dev->BeginScene();
        g.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ, q, 4, 0);
        g.dev->EndScene();
        g.dev->GetClipStatus(&cs);
        CHECK(cs.dwStatus == w.status && cs.maxx == w.maxx && cs.maxy == w.maxy,
              "asked: a square cut by the user clip planes 0x%lx: status 0x%lx, extents to %g,%g (98, Windows 11: 0x%lx, %g,%g)", w.planes, cs.dwStatus,
              double(cs.maxx), double(cs.maxy), w.status, double(w.maxx), double(w.maxy));
    }
}

// The light states' fog of Direct3D 2 and 3, and a background of depth.
struct Old {
    HWND hwnd = nullptr;
    IDirectDraw4* dd4 = nullptr;
    IDirectDraw* dd = nullptr;
    IDirectDrawSurface* rt = nullptr;
    IDirectDrawSurface4* rt4 = nullptr;
    IDirect3D2* d3d2 = nullptr;
    IDirect3D3* d3d3 = nullptr;
    IDirect3DDevice2* dev2 = nullptr;
    IDirect3DDevice3* dev3 = nullptr;
    IDirect3DViewport2* vp2 = nullptr;
    IDirect3DViewport3* vp3 = nullptr;
    IDirect3DMaterial2* mat2 = nullptr;
    IDirect3DMaterial3* mat3 = nullptr;
    D3DMATERIALHANDLE hmat = 0;

    bool Open(int version, const GUID& kind) {
        hwnd = MakeWindow(WS_OVERLAPPEDWINDOW, 320, 240);
        const bool soft = IsEqualGUID(kind, IID_IDirect3DRGBDevice);
        HRESULT hr = DirectDrawCreate(nullptr, &dd, nullptr);
        if (SUCCEEDED(hr)) hr = dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
        DDSURFACEDESC sd = {};
        sd.dwSize = sizeof(sd);
        sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | (soft ? DDSCAPS_SYSTEMMEMORY : DDSCAPS_VIDEOMEMORY);
        sd.dwWidth = sd.dwHeight = 64;
        SetFormat(&sd.ddpfPixelFormat, 32);
        if (SUCCEEDED(hr)) hr = dd->CreateSurface(&sd, &rt, nullptr);
        D3DVIEWPORT2 vd = {};
        vd.dwSize = sizeof(vd);
        vd.dwWidth = vd.dwHeight = 64;
        vd.dvClipX = -1.0f, vd.dvClipY = 1.0f, vd.dvClipWidth = vd.dvClipHeight = 2.0f, vd.dvMaxZ = 1.0f;
        D3DMATERIAL m = {};
        m.dwSize = sizeof(m);
        m.ambient.r = m.ambient.g = m.ambient.b = 1.0f, m.diffuse.a = 1.0f;
        if (version == 2) {
            if (SUCCEEDED(hr)) hr = dd->QueryInterface(IID_IDirect3D2, reinterpret_cast<void**>(&d3d2));
            if (SUCCEEDED(hr)) hr = d3d2->CreateDevice(kind, rt, &dev2);
            if (SUCCEEDED(hr)) hr = d3d2->CreateViewport(&vp2, nullptr);
            if (SUCCEEDED(hr)) hr = dev2->AddViewport(vp2);
            if (SUCCEEDED(hr)) hr = vp2->SetViewport2(&vd);
            if (SUCCEEDED(hr)) hr = dev2->SetCurrentViewport(vp2);
            if (SUCCEEDED(hr)) hr = d3d2->CreateMaterial(&mat2, nullptr);
            if (SUCCEEDED(hr)) hr = mat2->SetMaterial(&m);
            if (SUCCEEDED(hr)) hr = mat2->GetHandle(dev2, &hmat);
        } else {
            if (SUCCEEDED(hr)) hr = dd->QueryInterface(IID_IDirectDraw4, reinterpret_cast<void**>(&dd4));
            if (SUCCEEDED(hr)) hr = rt->QueryInterface(IID_IDirectDrawSurface4, reinterpret_cast<void**>(&rt4));
            if (SUCCEEDED(hr)) hr = dd4->QueryInterface(IID_IDirect3D3, reinterpret_cast<void**>(&d3d3));
            if (SUCCEEDED(hr)) hr = d3d3->CreateDevice(kind, rt4, &dev3, nullptr);
            if (SUCCEEDED(hr)) hr = d3d3->CreateViewport(&vp3, nullptr);
            if (SUCCEEDED(hr)) hr = dev3->AddViewport(vp3);
            if (SUCCEEDED(hr)) hr = vp3->SetViewport2(&vd);
            if (SUCCEEDED(hr)) hr = dev3->SetCurrentViewport(vp3);
            if (SUCCEEDED(hr)) hr = d3d3->CreateMaterial(&mat3, nullptr);
            if (SUCCEEDED(hr)) hr = mat3->SetMaterial(&m);
            if (SUCCEEDED(hr)) hr = mat3->GetHandle(dev3, &hmat);
        }
        CHECK(SUCCEEDED(hr), "asked: a Direct3D %d %s device, viewport and material (0x%08lx)", version, soft ? "software" : "hardware", hr);
        return SUCCEEDED(hr);
    }
    void Rs(D3DRENDERSTATETYPE s, DWORD v) const { dev2 ? dev2->SetRenderState(s, v) : dev3->SetRenderState(s, v); }
    void Ls(D3DLIGHTSTATETYPE s, DWORD v) const { dev2 ? dev2->SetLightState(s, v) : dev3->SetLightState(s, v); }
    DWORD Pixel(D3DVERTEXTYPE type, DWORD fvf, void* v) const {
        D3DRECT all;
        all.x1 = all.y1 = 0, all.x2 = all.y2 = 64;
        vp2 ? vp2->Clear(1, &all, D3DCLEAR_TARGET) : vp3->Clear(1, &all, D3DCLEAR_TARGET);
        dev2 ? dev2->BeginScene() : dev3->BeginScene();
        dev2 ? dev2->DrawPrimitive(D3DPT_TRIANGLESTRIP, type, v, 4, 0) : dev3->DrawPrimitive(D3DPT_TRIANGLESTRIP, fvf, v, 4, 0);
        dev2 ? dev2->EndScene() : dev3->EndScene();
        return At(32, 32);
    }
    DWORD At(int x, int y) const {
        DDSURFACEDESC l = {};
        l.dwSize = sizeof(l);
        DWORD c = 0xBAD00BAD;
        if (SUCCEEDED(rt->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
            c = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(l.lpSurface) + y * l.lPitch)[x] & 0xFFFFFF;
            rt->Unlock(nullptr);
        }
        return c;
    }
    ~Old() {
        IUnknown* const all[] = {mat2, mat3, vp2, vp3, dev2, dev3, d3d2, d3d3, rt4, rt, dd4, dd};
        for (IUnknown* one : all)
            if (one) one->Release();
        if (hwnd) DestroyWindow(hwnd);
    }
};

void OldFog(int version) {
    Old s;
    if (!s.Open(version, IID_IDirect3DHALDevice)) return;
    s.Rs(D3DRENDERSTATE_ZENABLE, FALSE), s.Rs(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE), s.Rs(D3DRENDERSTATE_DITHERENABLE, FALSE);
    s.Rs(D3DRENDERSTATE_FOGENABLE, TRUE), s.Rs(D3DRENDERSTATE_FOGCOLOR, 0xFF0000);
    s.Ls(D3DLIGHTSTATE_FOGDENSITY, Bits(1));
    D3DLVERTEX lit[4];
    memset(lit, 0, sizeof(lit));
    const auto at = [&](float z) {
        for (int i = 0; i < 4; i++) lit[i].x = i & 1 ? 1.0f : -1.0f, lit[i].y = i & 2 ? -1.0f : 1.0f, lit[i].z = z, lit[i].color = 0xFF4080C0;
        return s.Pixel(D3DVT_LVERTEX, D3DFVF_LVERTEX, lit);
    };
    const struct {
        float start, end;
        DWORD want[3];
    } kFogs[] = {{0, 0, {0xFF0000, 0xFF0000, 0xFF0000}}, {0.5f, 0.5f, {0x4080C0, 0xFF0000, 0xFF0000}}, {0.25f, 0.75f, {0x5373AD, 0x9F4060, 0xEC0D14}},
                 {0.75f, 0.25f, {0x4080C0, 0x4080C0, 0x4080C0}}};
    static const char* const kModes[] = {"NONE", "EXP", "EXP2", "LINEAR"};
    for (const auto& f : kFogs)
        for (DWORD mode = D3DFOG_EXP; mode <= D3DFOG_LINEAR; mode++) {
            s.Ls(D3DLIGHTSTATE_FOGMODE, mode), s.Ls(D3DLIGHTSTATE_FOGSTART, Bits(f.start)), s.Ls(D3DLIGHTSTATE_FOGEND, Bits(f.end));
            const DWORD got[3] = {at(0.3f), at(0.5f), at(0.7f)};
            CHECK(Near(got[0], f.want[0], 3) && Near(got[1], f.want[1], 3) && Near(got[2], f.want[2], 3),
                  "asked: Direct3D %d, light-state fog %s from %g to %g at z 0.3, 0.5, 0.7: %06lx %06lx %06lx (Windows: %06lx %06lx %06lx)", version, kModes[mode],
                  double(f.start), double(f.end), got[0], got[1], got[2], f.want[0], f.want[1], f.want[2]);
        }
    s.Ls(D3DLIGHTSTATE_FOGMODE, D3DFOG_NONE);
    s.Ls(D3DLIGHTSTATE_MATERIAL, s.hmat), s.Ls(D3DLIGHTSTATE_AMBIENT, 0x406080);
    D3DVERTEX v[4];
    memset(v, 0, sizeof(v));
    for (int i = 0; i < 4; i++) v[i].x = i & 1 ? 1.0f : -1.0f, v[i].y = i & 2 ? -1.0f : 1.0f, v[i].z = 0.5f, v[i].nz = -1.0f;
    const DWORD none = s.Pixel(D3DVT_VERTEX, D3DFVF_VERTEX, v), want = version == 2 ? 0x406080 : 0xFF0000;
    CHECK(Near(none, want, 2), "asked: Direct3D %d, a lit vertex with FOGENABLE and no fog mode: %06lx (Windows: %06lx, %s)", version, none, want,
          version == 2 ? "not fogged" : "fogged by its specular's alpha of 0");
}

// WRAPU across a quad the near plane cuts: the coordinates go the shorter way in what is left of it
// too (with gpumesh=off dd2d9 cuts it itself).
void WrappedAndCut() {
    Old s;
    if (!s.Open(2, IID_IDirect3DHALDevice)) return;
    DDSURFACEDESC d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY;
    d.dwWidth = d.dwHeight = 16;
    SetFormat(&d.ddpfPixelFormat, 32);
    IDirectDrawSurface* t = nullptr;
    IDirect3DTexture2* tex = nullptr;
    D3DTEXTUREHANDLE handle = 0;
    HRESULT hr = s.dd->CreateSurface(&d, &t, nullptr);
    if (SUCCEEDED(hr)) hr = t->QueryInterface(IID_IDirect3DTexture2, reinterpret_cast<void**>(&tex));
    if (SUCCEEDED(hr)) hr = tex->GetHandle(s.dev2, &handle);
    if (t && SUCCEEDED(t->Lock(nullptr, &d, DDLOCK_WAIT, nullptr))) {
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 16; x++) reinterpret_cast<DWORD*>(static_cast<BYTE*>(d.lpSurface) + y * d.lPitch)[x] = DWORD(x * 16 + 15) << 16;
        t->Unlock(nullptr);
    }
    s.Rs(D3DRENDERSTATE_ZENABLE, FALSE), s.Rs(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE), s.Rs(D3DRENDERSTATE_DITHERENABLE, FALSE);
    s.Rs(D3DRENDERSTATE_TEXTUREHANDLE, handle), s.Rs(D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_DECAL), s.Rs(D3DRENDERSTATE_WRAPU, TRUE);
    // The top edge is nearer than the near plane: the lower half is left.
    D3DLVERTEX v[4];
    memset(v, 0, sizeof(v));
    for (int i = 0; i < 4; i++)
        v[i].x = i & 1 ? 1.0f : -1.0f, v[i].y = i & 2 ? -1.0f : 1.0f, v[i].z = i & 2 ? 0.5f : -0.5f, v[i].color = 0xFFFFFFFF, v[i].tu = i & 1 ? 0.1f : 0.9f;
    s.Pixel(D3DVT_LVERTEX, 0, v);
    const int left = int(s.At(6, 58) >> 16), right = int(s.At(58, 58) >> 16), middle = int(s.At(32, 40) >> 16), cut = int(s.At(32, 12));
    CHECK(SUCCEEDED(hr) && left >= 0xDF && right <= 0x2F && (middle <= 0x1F || middle >= 0xEF) && !cut,
          "asked: WRAPU, u 0.9 to 0.1 on a quad the near plane cuts (0x%08lx): %02x, %02x in the middle, %02x; %06x where it is cut away", hr, left, middle,
          right, cut);
    s.Rs(D3DRENDERSTATE_TEXTUREHANDLE, 0);
    if (tex) tex->Release();
    if (t) t->Release();
}

void DepthBehind(const GUID& kind, WORD want) {
    Old s;
    if (!s.Open(2, kind)) return;
    const bool soft = IsEqualGUID(kind, IID_IDirect3DRGBDevice);
    DDSURFACEDESC zd = {};
    zd.dwSize = sizeof(zd);
    zd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_ZBUFFERBITDEPTH;
    zd.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | (soft ? DDSCAPS_SYSTEMMEMORY : DDSCAPS_VIDEOMEMORY);
    zd.dwWidth = zd.dwHeight = 64, zd.dwZBufferBitDepth = 16;
    IDirectDrawSurface* z[2] = {};
    for (auto*& one : z) s.dd->CreateSurface(&zd, &one, nullptr);
    if (z[0] && z[1]) {
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dwFillDepth = 0x4321;
        z[1]->Blt(nullptr, nullptr, nullptr, DDBLT_DEPTHFILL | DDBLT_WAIT, &fx);
        s.rt->AddAttachedSurface(z[0]);
        s.dev2->SetRenderTarget(s.rt, 0);
        z[1]->AddRef();  // (SetBackgroundDepth releases what it is given without keeping it)
        s.vp2->SetBackgroundDepth(z[1]);
        D3DRECT all;
        all.x1 = all.y1 = 0, all.x2 = all.y2 = 64;
        const HRESULT hr = s.vp2->Clear(1, &all, D3DCLEAR_ZBUFFER);
        DDSURFACEDESC l = {};
        l.dwSize = sizeof(l);
        WORD word = 0;
        if (SUCCEEDED(z[0]->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) word = *static_cast<const WORD*>(l.lpSurface), z[0]->Unlock(nullptr);
        CHECK(hr == D3D_OK && word == want, "asked: the Z buffer cleared with a background depth surface of 4321, a %s device (0x%08lx): %04x (Windows: %04x)",
              soft ? "software" : "hardware", hr, word, want);
        s.vp2->SetBackgroundDepth(nullptr);
        s.rt->DeleteAttachedSurface(0, z[0]);
        s.dev2->SetRenderTarget(s.rt, 0);
    }
    for (auto* one : z)
        if (one) one->Release();
}

// CreateSurface with capability bits games don't name, and GetInfo of a hardware device.
void CapsBits() {
    Drawing g;
    if (!g.Open("asked: capability bits")) return;
    const struct {
        DWORD caps, caps2;
        HRESULT want;
        DWORD has, hasNot, has2Not;
    } kWays[] = {{DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOPORT, 0, DD_OK, DDSCAPS_VIDEOPORT | DDSCAPS_VIDEOMEMORY, 0, 0},
                 {0x00800000, 0, DD_OK, DDSCAPS_SYSTEMMEMORY, DDSCAPS_VIDEOMEMORY, 0},
                 {DDSCAPS_OFFSCREENPLAIN, DDSCAPS2_MIPMAPSUBLEVEL, DD_OK, 0, 0, DDSCAPS2_MIPMAPSUBLEVEL},
                 {DDSCAPS_OFFSCREENPLAIN, 0x08000000, DDERR_INVALIDPARAMS, 0, 0, 0}};
    for (const auto& w : kWays) {
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
        d.ddsCaps.dwCaps = w.caps, d.ddsCaps.dwCaps2 = w.caps2;
        d.dwWidth = d.dwHeight = 16;
        IDirectDrawSurface7* s = nullptr;
        const HRESULT hr = g.dd->CreateSurface(&d, &s, nullptr);
        DDSCAPS2 c = {};
        if (s) s->GetCaps(&c), s->Release();
        CHECK(hr == w.want && (c.dwCaps & w.has) == w.has && !(c.dwCaps & w.hasNot) && !(c.dwCaps2 & w.has2Not),
              "asked: CreateSurface of the caps %08lx %08lx: 0x%08lx (0x%08lx), then %08lx %08lx", w.caps, w.caps2, hr, w.want, c.dwCaps, c.dwCaps2);
    }
    BYTE info[16];
    const HRESULT i0 = g.dev->GetInfo(0, info, sizeof(info)), i5 = g.dev->GetInfo(5, info, sizeof(info));
    CHECK(i0 == S_FALSE && i5 == S_FALSE, "asked: a hardware device's GetInfo of 0 and 5: 0x%08lx 0x%08lx (Windows 11: S_FALSE)", i0, i5);
}

}  // namespace

int RunAskedTextures() {
    Coordinates();
    LargestLevel();
    FourBits();
    Wrapping();
    CapsBits();
    return 0;
}

int RunAskedLights() {
    PowerOfZero();
    SpotFalloff();
    SecondPass();
    Processed();
    PlaneStatus();
    OldFog(2);
    OldFog(3);
    WrappedAndCut();
    DepthBehind(IID_IDirect3DRGBDevice, 0x4321);
    DepthBehind(IID_IDirect3DHALDevice, 0xFFFF);
    return 0;
}
