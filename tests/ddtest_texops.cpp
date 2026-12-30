// ddtest texops: Direct3D 7's texture stages, specular add and table fog, drawn by dd2d9's
// pixel shaders (gpups=on) and by D3D9's fixed pipeline (gpups=off) alike. Each case is a
// quad of constant colours (diffuse, specular, TFACTOR, two one-colour textures) in its own
// cell of an A8R8G8B8 target. The expected colours: what XP SP3's RGB device drew, for the
// operations and arguments it has (fmtprobe's section 40); for the others dd2d9's own, Direct3D's
// formulas worked through in floats, each stage clamped to 0..1.
#include "ddtest.h"

#include <algorithm>
#include <cmath>

namespace {

struct Rgba {
    float r, g, b, a;
};
Rgba FromArgb(DWORD c) {
    return {float((c >> 16) & 0xFF) / 255.0f, float((c >> 8) & 0xFF) / 255.0f, float(c & 0xFF) / 255.0f,
            float(c >> 24) / 255.0f};
}
float Sat(float v) { return std::min(1.0f, std::max(0.0f, v)); }

constexpr DWORD kDiffuse = 0x60A05030, kSpecular = 0x00304050, kFactor = 0x9020B070;
constexpr DWORD kTex0 = 0x8040C020, kTex1 = 0xC08020E0;

struct Stage {
    DWORD cop, ca1, ca2, aop, aa1, aa2;
    int tex;  // -1 none, 0 or 1
};
struct Case {
    const char* name;
    Stage st[2];
    bool specular;
};

// One channel's op: x, y the arguments; the alphas the blend ops read.
float Op(DWORD op, float x, float y, float xa, float diffA, float texA, float tfA, float curA) {
    switch (op) {
    case D3DTOP_SELECTARG1: return x;
    case D3DTOP_SELECTARG2: return y;
    case D3DTOP_MODULATE: return x * y;
    case D3DTOP_MODULATE2X: return x * y * 2;
    case D3DTOP_MODULATE4X: return x * y * 4;
    case D3DTOP_ADD: return x + y;
    case D3DTOP_ADDSIGNED: return x + y - 0.5f;
    case D3DTOP_ADDSIGNED2X: return (x + y - 0.5f) * 2;
    case D3DTOP_SUBTRACT: return x - y;
    case D3DTOP_ADDSMOOTH: return x + y - x * y;
    case D3DTOP_BLENDDIFFUSEALPHA: return x * diffA + y * (1 - diffA);
    case D3DTOP_BLENDTEXTUREALPHA: return x * texA + y * (1 - texA);
    case D3DTOP_BLENDFACTORALPHA: return x * tfA + y * (1 - tfA);
    case D3DTOP_BLENDCURRENTALPHA: return x * curA + y * (1 - curA);
    case D3DTOP_BLENDTEXTUREALPHAPM: return x + y * (1 - texA);
    case D3DTOP_MODULATEALPHA_ADDCOLOR: return x + xa * y;
    case D3DTOP_MODULATECOLOR_ADDALPHA: return x * y + xa;
    case D3DTOP_MODULATEINVALPHA_ADDCOLOR: return (1 - xa) * y + x;
    case D3DTOP_MODULATEINVCOLOR_ADDALPHA: return (1 - x) * y + xa;
    default: return x;
    }
}

Rgba Arg(DWORD a, const Rgba& cur, const Rgba& tex, bool forAlpha) {
    const Rgba d = FromArgb(kDiffuse), s = FromArgb(kSpecular), f = FromArgb(kFactor);
    Rgba v;
    switch (a & D3DTA_SELECTMASK) {
    case D3DTA_DIFFUSE: v = d; break;
    case D3DTA_TEXTURE: v = tex; break;
    case D3DTA_TFACTOR: v = f; break;
    case D3DTA_SPECULAR: v = s; break;
    default: v = cur; break;
    }
    if ((a & D3DTA_ALPHAREPLICATE) && !forAlpha) v.r = v.g = v.b = v.a;
    if (a & D3DTA_COMPLEMENT) v = {1 - v.r, 1 - v.g, 1 - v.b, 1 - v.a};
    return v;
}

Rgba Expected(const Case& c) {
    Rgba cur = FromArgb(kDiffuse);
    const Rgba d = FromArgb(kDiffuse), f = FromArgb(kFactor);
    const auto reads = [](DWORD op, DWORD a1, DWORD a2) {
        return op != D3DTOP_DISABLE && (((a1 & D3DTA_SELECTMASK) == D3DTA_TEXTURE && op != D3DTOP_SELECTARG2) ||
                                        ((a2 & D3DTA_SELECTMASK) == D3DTA_TEXTURE && op != D3DTOP_SELECTARG1));
    };
    for (Stage st : c.st) {
        if (st.cop == D3DTOP_DISABLE) break;
        // An op reading the texture of a stage without one: SELECTARG1 CURRENT.
        if (st.tex < 0 && reads(st.cop, st.ca1, st.ca2)) st.cop = D3DTOP_SELECTARG1, st.ca1 = D3DTA_CURRENT;
        if (st.tex < 0 && reads(st.aop, st.aa1, st.aa2)) st.aop = D3DTOP_SELECTARG1, st.aa1 = D3DTA_CURRENT;
        const Rgba tex = st.tex < 0 ? Rgba{0, 0, 0, 1} : FromArgb(st.tex ? kTex1 : kTex0);
        Rgba out = cur;
        if (st.cop == D3DTOP_DOTPRODUCT3) {
            const Rgba x = Arg(st.ca1, cur, tex, false), y = Arg(st.ca2, cur, tex, false);
            const float dot =
                Sat(4 * ((x.r - 0.5f) * (y.r - 0.5f) + (x.g - 0.5f) * (y.g - 0.5f) + (x.b - 0.5f) * (y.b - 0.5f)));
            cur = {dot, dot, dot, dot};
            continue;
        }
        const Rgba x = Arg(st.ca1, cur, tex, false), y = Arg(st.ca2, cur, tex, false);
        const float xa = Arg(st.ca1, cur, tex, true).a;
        out.r = Sat(Op(st.cop, x.r, y.r, xa, d.a, tex.a, f.a, cur.a));
        out.g = Sat(Op(st.cop, x.g, y.g, xa, d.a, tex.a, f.a, cur.a));
        out.b = Sat(Op(st.cop, x.b, y.b, xa, d.a, tex.a, f.a, cur.a));
        if (st.aop != D3DTOP_DISABLE) {
            const Rgba ax = Arg(st.aa1, cur, tex, true), ay = Arg(st.aa2, cur, tex, true);
            out.a = Sat(Op(st.aop, ax.a, ay.a, ax.a, d.a, tex.a, f.a, cur.a));
        }
        cur = out;
    }
    if (c.specular) {
        const Rgba s = FromArgb(kSpecular);
        cur.r = Sat(cur.r + s.r), cur.g = Sat(cur.g + s.g), cur.b = Sat(cur.b + s.b);
    }
    return cur;
}

IDirectDrawSurface7* OneColour(IDirectDraw7* dd, DWORD argb) {
    DDSURFACEDESC2 sd = {};
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    sd.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
    sd.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
    sd.dwWidth = sd.dwHeight = 4;
    SetFormat(&sd.ddpfPixelFormat, 32, true);
    IDirectDrawSurface7* t = nullptr;
    if (FAILED(dd->CreateSurface(&sd, &t, nullptr))) return nullptr;
    DDSURFACEDESC2 ld = {};
    ld.dwSize = sizeof(ld);
    if (SUCCEEDED(t->Lock(nullptr, &ld, DDLOCK_WAIT, nullptr))) {
        for (int y = 0; y < 4; y++)
            for (int x = 0; x < 4; x++) reinterpret_cast<DWORD*>(static_cast<BYTE*>(ld.lpSurface) + y * ld.lPitch)[x] = argb;
        t->Unlock(nullptr);
    }
    return t;
}

}  // namespace

int RunTexOps() {
    IDirectDraw7* dd = nullptr;
    if (FAILED(DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr))) return 1;
    HWND hwnd = MakeWindow(WS_OVERLAPPEDWINDOW, 320, 240);
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    DDSURFACEDESC2 sd = {};
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
    sd.dwWidth = sd.dwHeight = 128;
    SetFormat(&sd.ddpfPixelFormat, 32, true);
    IDirectDrawSurface7* rt = nullptr;
    IDirect3D7* d3d = nullptr;
    IDirect3DDevice7* dev = nullptr;
    HRESULT hr = dd->CreateSurface(&sd, &rt, nullptr);
    if (SUCCEEDED(hr)) hr = dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
    if (SUCCEEDED(hr)) hr = d3d->CreateDevice(IID_IDirect3DHALDevice, rt, &dev);
    IDirectDrawSurface7* tex[2] = {OneColour(dd, kTex0), OneColour(dd, kTex1)};
    CHECK(SUCCEEDED(hr) && tex[0] && tex[1], "texops: an A8R8G8B8 target, a Direct3D 7 device, two textures (0x%08lx)", hr);
    if (FAILED(hr) || !tex[0] || !tex[1]) {
        for (auto* t : tex)
            if (t) t->Release();
        if (dev) dev->Release();
        if (d3d) d3d->Release();
        if (rt) rt->Release();
        dd->Release();
        DestroyWindow(hwnd);
        return 1;
    }
    D3DVIEWPORT7 vp = {0, 0, 128, 128, 0.0f, 1.0f};
    dev->SetViewport(&vp);
    dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
    dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
    dev->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, kFactor);
    for (DWORD s = 0; s < 2; s++) {
        dev->SetTextureStageState(s, D3DTSS_MINFILTER, D3DTFN_POINT);
        dev->SetTextureStageState(s, D3DTSS_MAGFILTER, D3DTFG_POINT);
        dev->SetTextureStageState(s, D3DTSS_TEXCOORDINDEX, 0);
    }
    const DWORD T = D3DTA_TEXTURE, D = D3DTA_DIFFUSE, C = D3DTA_CURRENT, F = D3DTA_TFACTOR, S = D3DTA_SPECULAR;
    const DWORD CM = D3DTA_COMPLEMENT, AR = D3DTA_ALPHAREPLICATE;
    const Stage off = {D3DTOP_DISABLE, T, C, D3DTOP_DISABLE, T, C, -1};
    std::vector<Case> cases;
    const DWORD ops[] = {D3DTOP_SELECTARG1,       D3DTOP_SELECTARG2,         D3DTOP_MODULATE,
                         D3DTOP_MODULATE2X,       D3DTOP_MODULATE4X,         D3DTOP_ADD,
                         D3DTOP_ADDSIGNED,        D3DTOP_ADDSIGNED2X,        D3DTOP_SUBTRACT,
                         D3DTOP_ADDSMOOTH,        D3DTOP_BLENDDIFFUSEALPHA,  D3DTOP_BLENDTEXTUREALPHA,
                         D3DTOP_BLENDFACTORALPHA, D3DTOP_BLENDTEXTUREALPHAPM, D3DTOP_BLENDCURRENTALPHA,
                         D3DTOP_MODULATEALPHA_ADDCOLOR, D3DTOP_MODULATECOLOR_ADDALPHA,
                         D3DTOP_MODULATEINVALPHA_ADDCOLOR, D3DTOP_MODULATEINVCOLOR_ADDALPHA, D3DTOP_DOTPRODUCT3};
    static const char* const kOpNames[] = {"",         "",          "selectarg1", "selectarg2", "modulate", "modulate2x",
                                           "modulate4x", "add",     "addsigned",  "addsigned2x", "subtract", "addsmooth",
                                           "blenddiffusealpha", "blendtexturealpha", "blendfactoralpha",
                                           "blendtexturealphapm", "blendcurrentalpha", "premodulate", "modalpha_addcolor",
                                           "modcolor_addalpha", "modinvalpha_addcolor", "modinvcolor_addalpha", "", "",
                                           "dotproduct3"};
    // Each op: texture with diffuse, colour and alpha (the alpha op the same, where it has one).
    for (DWORD op : ops) {
        const DWORD aop = op >= D3DTOP_MODULATEALPHA_ADDCOLOR ? DWORD(D3DTOP_MODULATE) : op;
        cases.push_back({kOpNames[op], {{op, T, D, aop, T, D, 0}, off}, false});
    }
    // Arguments and their modifiers.
    cases.push_back({"tfactor - specular", {{D3DTOP_SUBTRACT, F, S, D3DTOP_SELECTARG1, F, S, -1}, off}, false});
    cases.push_back({"complement texture", {{D3DTOP_MODULATE, T | CM, D, D3DTOP_MODULATE, T | CM, D, 0}, off}, false});
    cases.push_back({"alphareplicate", {{D3DTOP_MODULATE, T | AR, D, D3DTOP_SELECTARG2, T, D, 0}, off}, false});
    cases.push_back({"both on tfactor", {{D3DTOP_ADD, F | CM | AR, D, D3DTOP_ADD, F | CM, D, -1}, off}, false});
    cases.push_back({"blend by texture alpha, no texture arg",
                     {{D3DTOP_BLENDTEXTUREALPHA, D, F, D3DTOP_BLENDTEXTUREALPHAPM, D, F, 0}, off}, false});
    // Those that read the first argument's alpha for the colour, from TFACTOR and a complement.
    for (DWORD op : {D3DTOP_MODULATEALPHA_ADDCOLOR, D3DTOP_MODULATECOLOR_ADDALPHA, D3DTOP_MODULATEINVALPHA_ADDCOLOR,
                     D3DTOP_MODULATEINVCOLOR_ADDALPHA}) {
        cases.push_back({kOpNames[op], {{op, F, D, D3DTOP_SELECTARG1, D, D, -1}, off}, false});
        cases.push_back({kOpNames[op], {{op, T | CM, D, D3DTOP_SELECTARG1, D, D, 0}, off}, false});
    }
    cases.push_back({"specular arg", {{D3DTOP_ADD, S, D, D3DTOP_SELECTARG1, D, S, -1}, off}, false});
    // Two stages, the second blending by the current alpha; alpha op off in stage 1.
    cases.push_back({"two stages",
                     {{D3DTOP_MODULATE, T, D, D3DTOP_MODULATE, T, D, 0}, {D3DTOP_BLENDCURRENTALPHA, T, C, D3DTOP_ADD, T, C, 1}},
                     false});
    cases.push_back({"alpha op disabled",
                     {{D3DTOP_MODULATE, T, D, D3DTOP_SELECTARG1, T, D, 0}, {D3DTOP_ADD, T, C, D3DTOP_DISABLE, T, C, 1}},
                     false});
    // The specular add.
    cases.push_back({"specular add", {{D3DTOP_MODULATE, T, D, D3DTOP_MODULATE, T, D, 0}, off}, true});
    // No texture on a stage whose op reads one: SELECTARG1 CURRENT (Wine's rule, Windows').
    cases.push_back({"no texture", {{D3DTOP_MODULATE, T, D, D3DTOP_MODULATE, T, D, -1}, off}, false});
    struct V {
        float x, y, z, rhw;
        DWORD diffuse, specular;
        float u, v;
    };
    dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
    dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
    dev->BeginScene();
    for (size_t i = 0; i < cases.size(); i++) {
        const Case& c = cases[i];
        for (DWORD s = 0; s < 2; s++) {
            const Stage& st = c.st[s];
            dev->SetTextureStageState(s, D3DTSS_COLOROP, st.cop);
            dev->SetTextureStageState(s, D3DTSS_COLORARG1, st.ca1);
            dev->SetTextureStageState(s, D3DTSS_COLORARG2, st.ca2);
            dev->SetTextureStageState(s, D3DTSS_ALPHAOP, st.aop);
            dev->SetTextureStageState(s, D3DTSS_ALPHAARG1, st.aa1);
            dev->SetTextureStageState(s, D3DTSS_ALPHAARG2, st.aa2);
            dev->SetTexture(s, st.tex < 0 ? nullptr : tex[st.tex]);
        }
        dev->SetRenderState(D3DRENDERSTATE_SPECULARENABLE, c.specular);
        const float x0 = float(i % 8) * 16.0f, y0 = float(i / 8) * 16.0f, x1 = x0 + 16.0f, y1 = y0 + 16.0f;
        const V q[4] = {{x0, y0, 0.5f, 1, kDiffuse, kSpecular, 0, 0}, {x1, y0, 0.5f, 1, kDiffuse, kSpecular, 1, 0},
                        {x0, y1, 0.5f, 1, kDiffuse, kSpecular, 0, 1}, {x1, y1, 0.5f, 1, kDiffuse, kSpecular, 1, 1}};
        dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1,
                           const_cast<V*>(q), 4, 0);
    }
    dev->EndScene();
    DDSURFACEDESC2 ld = {};
    ld.dwSize = sizeof(ld);
    if (SUCCEEDED(rt->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
        // What XP SP3's RGB device drew of them (fmtprobe's section 40), where it has the op: the
        // twenty ops in their order here, then the others by name. (Not its ADDSMOOTH, whose green
        // ran over, nor its MODULATEALPHA_ADDCOLOR and MODULATECOLOR_ADDALPHA, which left out a term.)
        static const DWORD kXpOps[20] = {0x8040C020, 0x60A05030, 0x30283C06, 0x6050780C, 0xC0A0F018, 0xE0E0FF50, 0x60609000,
                                         0xC0C0FF00, 0x20007000, 0,          0x6C7C7A2A, 0x70708828, 0x726A8F27, 0xAF8FE737};
        static const struct {
            const char* name;
            DWORD xp;
        } kXpOthers[] = {{"complement texture", 0x2F771329}, {"alphareplicate", 0x60502818}, {"specular add", 0x30587C56}, {"no texture", 0x60A05030}};
        for (size_t i = 0; i < cases.size(); i++) {
            const int x = int(i % 8) * 16 + 8, y = int(i / 8) * 16 + 8;
            DWORD xp = i < 20 ? kXpOps[i] : 0;
            for (const auto& o : kXpOthers)
                if (!strcmp(o.name, cases[i].name)) xp = o.xp;
            const DWORD got = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(ld.lpSurface) + y * ld.lPitch)[x];
            const Rgba e = Expected(cases[i]);
            const auto q = [](float v) { return DWORD(std::lround(Sat(v) * 255.0f)); };
            const DWORD want = xp ? xp : q(e.a) << 24 | q(e.r) << 16 | q(e.g) << 8 | q(e.b);
            int worst = 0;
            for (int sh = 0; sh < 32; sh += 8)
                worst = std::max(worst, std::abs(int((got >> sh) & 0xFF) - int((want >> sh) & 0xFF)));
            CHECK(worst <= 2, "texops: %s: 0x%08lx (%s: 0x%08lx, within 2)", cases[i].name, got, xp ? "XP" : "dd2d9's own", want);
        }
        rt->Unlock(nullptr);
    }
    // An 8-bit texture of two texels (palette entries 0x80FF2000 and 0x4000A0FF), across a
    // cell, point and linear: at the cell's middle pixel (its centre at 8, u 0.5: Direct3D's
    // pixel centres are whole coordinates) the second texel (point), and half way from the
    // first to the second (linear: u 2 - 0.5 = 0.5).
    {
        DDSURFACEDESC2 pd = {};
        pd.dwSize = sizeof(pd);
        pd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        pd.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
        pd.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
        pd.dwWidth = 2;
        pd.dwHeight = 1;
        SetFormat(&pd.ddpfPixelFormat, 8);
        IDirectDrawSurface7* p8 = nullptr;
        IDirectDrawPalette* pal = nullptr;
        PALETTEENTRY e[256] = {};
        e[0] = {0xFF, 0x20, 0x00, 0x80};
        e[1] = {0x00, 0xA0, 0xFF, 0x40};
        hr = dd->CreateSurface(&pd, &p8, nullptr);
        if (SUCCEEDED(hr)) hr = dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256 | DDPCAPS_ALPHA, e, &pal, nullptr);
        if (SUCCEEDED(hr)) hr = p8->SetPalette(pal);
        DDSURFACEDESC2 pl = {};
        pl.dwSize = sizeof(pl);
        if (SUCCEEDED(hr) && SUCCEEDED(p8->Lock(nullptr, &pl, DDLOCK_WAIT, nullptr))) {
            static_cast<BYTE*>(pl.lpSurface)[0] = 0;
            static_cast<BYTE*>(pl.lpSurface)[1] = 1;
            p8->Unlock(nullptr);
        }
        CHECK(SUCCEEDED(hr), "texops: an 8-bit texture with an alpha palette (0x%08lx)", hr);
        if (SUCCEEDED(hr)) {
            dev->SetTexture(0, p8);
            dev->SetTexture(1, nullptr);
            dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
            dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
            dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
            dev->SetRenderState(D3DRENDERSTATE_SPECULARENABLE, FALSE);
            dev->SetTextureStageState(0, D3DTSS_ADDRESS, D3DTADDRESS_CLAMP);
            for (int linear = 0; linear < 2; linear++) {
                dev->SetTextureStageState(0, D3DTSS_MAGFILTER, linear ? D3DTFG_LINEAR : D3DTFG_POINT);
                dev->SetTextureStageState(0, D3DTSS_MINFILTER, linear ? D3DTFN_LINEAR : D3DTFN_POINT);
                dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
                dev->BeginScene();
                const V q[4] = {{0, 0, 0.5f, 1, kDiffuse, kSpecular, 0, 0}, {16, 0, 0.5f, 1, kDiffuse, kSpecular, 1, 0},
                                {0, 16, 0.5f, 1, kDiffuse, kSpecular, 0, 1}, {16, 16, 0.5f, 1, kDiffuse, kSpecular, 1, 1}};
                dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1,
                                   const_cast<V*>(q), 4, 0);
                dev->EndScene();
                DWORD got = 0;
                if (SUCCEEDED(rt->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                    got = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(ld.lpSurface) + 8 * ld.lPitch)[8];
                    rt->Unlock(nullptr);
                }
                const Rgba a = FromArgb(0x80FF2000), b = FromArgb(0x4000A0FF);
                const float k = linear ? 0.5f : 1.0f;
                const auto mix = [&](float x, float y) { return DWORD(std::lround((x + (y - x) * k) * 255.0f)); };
                const DWORD want = mix(a.a, b.a) << 24 | mix(a.r, b.r) << 16 | mix(a.g, b.g) << 8 | mix(a.b, b.b);
                int worst = 0;
                for (int sh = 0; sh < 32; sh += 8)
                    worst = std::max(worst, std::abs(int((got >> sh) & 0xFF) - int((want >> sh) & 0xFF)));
                CHECK(worst <= 3, "texops: 8-bit texture, %s: 0x%08lx (dd2d9's own: 0x%08lx, within 3)",
                      linear ? "linear" : "point", got, want);
            }
            dev->SetTexture(0, nullptr);
            dev->SetTextureStageState(0, D3DTSS_ADDRESS, D3DTADDRESS_WRAP);
            dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTFG_POINT);
            dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTFN_POINT);
        }
        if (pal) pal->Release();
        if (p8) p8->Release();
    }
    // Bump mapping: stage 0 a V8U8 texture of du 64 (0.504), dv 0, the identity matrix; stage
    // 1 two texels (0xFF102030, 0xFFC0D0E0), point, at the stage's coordinates moved by it. At
    // u 0.25 the first texel, moved to 0.754 the second.
    {
        DDSURFACEDESC2 bd = {};
        bd.dwSize = sizeof(bd);
        bd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        bd.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
        bd.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
        bd.dwWidth = bd.dwHeight = 4;
        bd.ddpfPixelFormat.dwSize = sizeof(bd.ddpfPixelFormat);
        bd.ddpfPixelFormat.dwFlags = DDPF_BUMPDUDV;
        bd.ddpfPixelFormat.dwBumpBitCount = 16;
        bd.ddpfPixelFormat.dwBumpDuBitMask = 0x00FF;
        bd.ddpfPixelFormat.dwBumpDvBitMask = 0xFF00;
        IDirectDrawSurface7* bump = nullptr;
        IDirectDrawSurface7* two = nullptr;
        D3DDEVICEDESC7 caps = {};
        dev->GetCaps(&caps);
        const bool can = (caps.dwTextureOpCaps & D3DTEXOPCAPS_BUMPENVMAP) != 0;
        if (can) hr = dd->CreateSurface(&bd, &bump, nullptr);
        if (can && SUCCEEDED(hr)) {
            DDSURFACEDESC2 bl = {};
            bl.dwSize = sizeof(bl);
            if (SUCCEEDED(bump->Lock(nullptr, &bl, DDLOCK_WAIT, nullptr))) {
                for (int y = 0; y < 4; y++)
                    for (int x = 0; x < 4; x++) reinterpret_cast<WORD*>(static_cast<BYTE*>(bl.lpSurface) + y * bl.lPitch)[x] = 0x0040;
                bump->Unlock(nullptr);
            }
            DDSURFACEDESC2 td = bd;
            td.dwWidth = 2;
            td.dwHeight = 1;
            SetFormat(&td.ddpfPixelFormat, 32, true);
            if (SUCCEEDED(dd->CreateSurface(&td, &two, nullptr)) && SUCCEEDED(two->Lock(nullptr, &bl, DDLOCK_WAIT, nullptr))) {
                static_cast<DWORD*>(bl.lpSurface)[0] = 0xFF102030;
                static_cast<DWORD*>(bl.lpSurface)[1] = 0xFFC0D0E0;
                two->Unlock(nullptr);
            }
        }
        CHECK(!can || (bump && two), "texops: a V8U8 bump texture and a 2x1 texture (0x%08lx)", hr);
        if (bump && two) {
            const float one = 1.0f, zero = 0.0f;
            DWORD o, z;
            memcpy(&o, &one, 4);
            memcpy(&z, &zero, 4);
            dev->SetTexture(0, bump);
            dev->SetTexture(1, two);
            dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_BUMPENVMAP);
            dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
            dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_CURRENT);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
            dev->SetTextureStageState(0, D3DTSS_BUMPENVMAT00, o);
            dev->SetTextureStageState(0, D3DTSS_BUMPENVMAT01, z);
            dev->SetTextureStageState(0, D3DTSS_BUMPENVMAT10, z);
            dev->SetTextureStageState(0, D3DTSS_BUMPENVMAT11, o);
            dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
            dev->SetTextureStageState(1, D3DTSS_COLORARG1, D3DTA_TEXTURE);
            dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            dev->SetTextureStageState(1, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
            dev->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 0);
            for (DWORD st = 0; st < 2; st++) {
                dev->SetTextureStageState(st, D3DTSS_MAGFILTER, D3DTFG_POINT);
                dev->SetTextureStageState(st, D3DTSS_MINFILTER, D3DTFN_POINT);
                dev->SetTextureStageState(st, D3DTSS_ADDRESS, D3DTADDRESS_CLAMP);
            }
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
            dev->BeginScene();
            const V q[4] = {{0, 0, 0.5f, 1, kDiffuse, kSpecular, 0, 0}, {16, 0, 0.5f, 1, kDiffuse, kSpecular, 1, 0},
                            {0, 16, 0.5f, 1, kDiffuse, kSpecular, 0, 1}, {16, 16, 0.5f, 1, kDiffuse, kSpecular, 1, 1}};
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1,
                               const_cast<V*>(q), 4, 0);
            dev->EndScene();
            DWORD got = 0;
            if (SUCCEEDED(rt->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                got = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(ld.lpSurface) + 8 * ld.lPitch)[4];
                rt->Unlock(nullptr);
            }
            CHECK((got & 0xFFFFFF) == 0xC0D0E0, "texops: bump mapping moves stage 1's coordinates: 0x%06lx (dd2d9's own: 0xc0d0e0)",
                  got & 0xFFFFFF);
            dev->SetTexture(0, nullptr);
            dev->SetTexture(1, nullptr);
            for (DWORD st = 0; st < 2; st++) dev->SetTextureStageState(st, D3DTSS_ADDRESS, D3DTADDRESS_WRAP);
        }
        if (bump) bump->Release();
        if (two) two->Release();
    }
    // The alpha test around its reference (0x60 with alphas 0x5F, 0x60, 0x61), each function: what
    // XP SP3's RGB device and a Voodoo3 on Windows 98 draw. The alpha from the vertices, then from
    // a texture (0x80, against 0x7F, 0x80 and 0x81) times the vertices' 0xFF. (Without gpups the
    // test is Direct3D 9's own, and wined3d's takes 0x60 for more than 0x60.)
    {
        char ps[8];
        GetPrivateProfileStringA("dd2d9", "gpups", "on", ps, sizeof(ps), ".\\dd2d9.ini");
        const DWORD T7 = D3DTA_TEXTURE, D7 = D3DTA_DIFFUSE;
        dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
        dev->SetTextureStageState(0, D3DTSS_COLORARG2, D7);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, T7);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D7);
        dev->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, TRUE);
        for (int textured = 0; textured < 2; textured++) {
            dev->SetTexture(0, textured ? tex[0] : nullptr);
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
            dev->BeginScene();
            for (DWORD f = D3DCMP_NEVER; f <= D3DCMP_ALWAYS; f++)
                for (DWORD k = 0; k < 3; k++) {
                    dev->SetRenderState(D3DRENDERSTATE_ALPHAFUNC, f);
                    dev->SetRenderState(D3DRENDERSTATE_ALPHAREF, textured ? 0x81 - k : 0x60);
                    const DWORD c = (textured ? 0xFF000000 : (0x5F + k) << 24) | 0xFFFFFF;
                    const float x0 = float(f - 1) * 16, y0 = float(k) * 16;
                    const V q[4] = {{x0, y0, 0.5f, 1, c, 0, 0, 0}, {x0 + 16, y0, 0.5f, 1, c, 0, 1, 0},
                                    {x0, y0 + 16, 0.5f, 1, c, 0, 0, 1}, {x0 + 16, y0 + 16, 0.5f, 1, c, 0, 1, 1}};
                    dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1,
                                       const_cast<V*>(q), 4, 0);
                }
            dev->EndScene();
            char drawn[40] = "";
            if (SUCCEEDED(rt->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                char* o = drawn;
                for (int f = 0; f < 8; f++) {
                    for (int k = 0; k < 3; k++)
                        *o++ = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(ld.lpSurface) + (k * 16 + 8) * ld.lPitch)[f * 16 + 8]
                                   ? '1' : '0';
                    *o++ = f < 7 ? ' ' : 0;
                }
                rt->Unlock(nullptr);
            }
            static const char kXp[] = "000 100 010 110 001 101 011 111";
            if (!strcmp(ps, "off")) fprintf(g_out, "SKIP texops: the alpha test at its reference (gpups=off): %s\n", drawn);
            else CHECK(!strcmp(drawn, kXp), "texops: the alpha test, alphas one below, at and one above its reference%s: %s (XP: %s)",
                       textured ? ", a texture's" : "", drawn, kXp);
        }
        dev->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, FALSE);
        dev->SetTexture(0, nullptr);
    }
    // Table fog through Direct3D 7's own transform (white unlit vertices, red fog, linear
    // from 1 to 3): through a perspective projection (w = z) from w, through an orthographic
    // one from z (Direct3D's rule for a device with WFOG, as dd2d9's caps).
    for (int persp = 0; persp < 2; persp++) {
        for (DWORD s = 0; s < 2; s++) dev->SetTexture(s, nullptr);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
        dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        dev->SetRenderState(D3DRENDERSTATE_SPECULARENABLE, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_FOGENABLE, TRUE);
        dev->SetRenderState(D3DRENDERSTATE_FOGCOLOR, 0xFF0000);
        dev->SetRenderState(D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_LINEAR);
        const float st = persp ? 1.0f : 0.25f, en = persp ? 3.0f : 0.75f;
        DWORD sw, ew;
        memcpy(&sw, &st, 4);
        memcpy(&ew, &en, 4);
        dev->SetRenderState(D3DRENDERSTATE_FOGTABLESTART, sw);
        dev->SetRenderState(D3DRENDERSTATE_FOGTABLEEND, ew);
        D3DMATRIX id = {};
        id._11 = id._22 = id._33 = id._44 = 1.0f;
        D3DMATRIX pr = id;
        if (persp) pr._34 = 1.0f, pr._44 = 0.0f, pr._33 = 100.0f / 99, pr._43 = -100.0f / 99;  // (near 1, far 100; w = z)
        dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &id);
        dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &id);
        dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &pr);
        // Perspective: at z 2, depth 100 / 99 * (2 - 1) / 2 = 0.505, w 2: half fog (from z: none).
        // Orthographic: at z 0.5, depth 0.5: half fog.
        const float z = persp ? 2.0f : 0.5f, e = persp ? 2.0f : 1.0f;
        struct U {
            float x, y, z;
            DWORD diffuse;
        };
        const U q[4] = {{-e, e, z, 0xFFFFFFFF}, {e, e, z, 0xFFFFFFFF}, {-e, -e, z, 0xFFFFFFFF}, {e, -e, z, 0xFFFFFFFF}};
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
        dev->BeginScene();
        dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_DIFFUSE, const_cast<U*>(q), 4, 0);
        dev->EndScene();
        dev->SetRenderState(D3DRENDERSTATE_FOGENABLE, FALSE);
        DWORD got = 0;
        if (SUCCEEDED(rt->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
            got = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(ld.lpSurface) + 64 * ld.lPitch)[64] & 0xFFFFFF;
            rt->Unlock(nullptr);
        }
        const DWORD want = 0xFF8080;
        int worst = 0;
        for (int sh = 0; sh < 24; sh += 8) worst = std::max(worst, std::abs(int((got >> sh) & 0xFF) - int((want >> sh) & 0xFF)));
        CHECK(worst <= 2, "texops: Direct3D 7 table fog through %s projection: 0x%06lx (dd2d9's own: 0x%06lx, within 2)",
              persp ? "a perspective" : "an orthographic", got, want);
    }
    // Table fog of transformed vertices with no projection set (identity), past what z's 0 to 1
    // can give: from w. White fogged red at rhw 0.05 (w 20, z 0.5): linear from 10 to 30, half
    // fog; EXP of density 0.05 (Need for Speed III and High Stakes at night: 0.005), e^-1 of
    // white left. From z: none (the background shone at night).
    for (int exp = 0; exp < 2; exp++) {
        D3DMATRIX id = {};
        id._11 = id._22 = id._33 = id._44 = 1.0f;
        dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &id);
        for (DWORD s = 0; s < 2; s++) dev->SetTexture(s, nullptr);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
        dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        dev->SetRenderState(D3DRENDERSTATE_SPECULARENABLE, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_FOGENABLE, TRUE);
        dev->SetRenderState(D3DRENDERSTATE_FOGCOLOR, 0xFF0000);
        dev->SetRenderState(D3DRENDERSTATE_FOGTABLEMODE, exp ? D3DFOG_EXP : D3DFOG_LINEAR);
        const float st = exp ? 0.0f : 10.0f, en = exp ? 1.0f : 30.0f, density = 0.05f;
        DWORD sw, ew, dw;
        memcpy(&sw, &st, 4);
        memcpy(&ew, &en, 4);
        memcpy(&dw, &density, 4);
        dev->SetRenderState(D3DRENDERSTATE_FOGTABLESTART, sw);
        dev->SetRenderState(D3DRENDERSTATE_FOGTABLEEND, ew);
        dev->SetRenderState(D3DRENDERSTATE_FOGTABLEDENSITY, dw);
        const float rhw = 0.05f;
        const V q[4] = {{0, 0, 0.5f, rhw, 0xFFFFFFFF, 0, 0, 0}, {128, 0, 0.5f, rhw, 0xFFFFFFFF, 0, 1, 0},
                        {0, 128, 0.5f, rhw, 0xFFFFFFFF, 0, 0, 1}, {128, 128, 0.5f, rhw, 0xFFFFFFFF, 0, 1, 1}};
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
        dev->BeginScene();
        dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1,
                           const_cast<V*>(q), 4, 0);
        dev->EndScene();
        dev->SetRenderState(D3DRENDERSTATE_FOGENABLE, FALSE);
        DWORD got = 0;
        DDSURFACEDESC2 ld = {};
        ld.dwSize = sizeof(ld);
        if (SUCCEEDED(rt->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
            got = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(ld.lpSurface) + 64 * ld.lPitch)[64] & 0xFFFFFF;
            rt->Unlock(nullptr);
        }
        const DWORD gb = exp ? DWORD(std::lround(255.0 * std::exp(-1.0))) : 0x80;
        const DWORD want = 0xFF0000 | gb << 8 | gb;
        int worst = 0;
        for (int sh = 0; sh < 24; sh += 8) worst = std::max(worst, std::abs(int((got >> sh) & 0xFF) - int((want >> sh) & 0xFF)));
        // (EXP with gpups=off: D3D9's fixed pipeline fogs it, and wined3d's, through dd2d9's
        // vertex shader, takes the depth before the division by w: z * w, here 10.)
        char ps[8] = "";
        GetPrivateProfileStringA("dd2d9", "gpups", "on", ps, sizeof(ps), ".\\dd2d9.ini");
        const bool own = !_stricmp(ps, "off"), wine = GetProcAddress(GetModuleHandleA("ntdll.dll"), "wine_get_version") != nullptr;
        const bool wined3dExp = exp && own && wine;
        if (wined3dExp && worst > 3)
            fprintf(g_out, "SKIP texops: EXP table fog of transformed vertices with gpups=off under Wine: its D3D9's own (0x%06lx)\n",
                    got);
        else if (own && !wine && worst > 3)  // (Intel's Windows driver: from z)
            fprintf(g_out, "SKIP texops: %s table fog of transformed vertices with gpups=off: its D3D9's own (0x%06lx)\n",
                    exp ? "EXP" : "linear", got);
        else
            CHECK(worst <= 3, "texops: %s table fog of transformed vertices, no projection, past z's reach: from w, 0x%06lx "
                  "(0x%06lx, within 3)", exp ? "EXP" : "linear", got, want);
    }
    // The fixed pipeline's own vertex fog, EXP (density 1), at eye depth 0.5: white fogged red
    // by e^-0.5 (wined3d drew it linear with a pixel shader bound: Wine's
    // test_negative_fixedfunction_fog, case 4).
    {
        dev->SetRenderState(D3DRENDERSTATE_FOGENABLE, TRUE);
        dev->SetRenderState(D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_NONE);
        dev->SetRenderState(D3DRENDERSTATE_FOGVERTEXMODE, D3DFOG_EXP);
        const float one = 1.0f;
        DWORD ow;
        memcpy(&ow, &one, 4);
        dev->SetRenderState(D3DRENDERSTATE_FOGDENSITY, ow);
        D3DMATRIX id = {};
        id._11 = id._22 = id._33 = id._44 = 1.0f;
        dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &id);
        struct U {
            float x, y, z;
            DWORD diffuse;
        };
        const U q[4] = {{-1, 1, 0.5f, 0xFFFFFFFF}, {1, 1, 0.5f, 0xFFFFFFFF}, {-1, -1, 0.5f, 0xFFFFFFFF}, {1, -1, 0.5f, 0xFFFFFFFF}};
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
        dev->BeginScene();
        dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_DIFFUSE, const_cast<U*>(q), 4, 0);
        dev->EndScene();
        dev->SetRenderState(D3DRENDERSTATE_FOGENABLE, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_FOGVERTEXMODE, D3DFOG_NONE);
        DWORD got = 0;
        if (SUCCEEDED(rt->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
            got = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(ld.lpSurface) + 64 * ld.lPitch)[64] & 0xFFFFFF;
            rt->Unlock(nullptr);
        }
        const DWORD want = 0xFF9B9B;
        int worst = 0;
        for (int sh = 0; sh < 24; sh += 8) worst = std::max(worst, std::abs(int((got >> sh) & 0xFF) - int((want >> sh) & 0xFF)));
        CHECK(worst <= 2, "texops: the fixed pipeline's EXP vertex fog: 0x%06lx (dd2d9's own: 0x%06lx, within 2)", got, want);
    }
    for (auto* t : tex) t->Release();
    dev->Release();
    d3d->Release();
    rt->Release();
    dd->Release();
    DestroyWindow(hwnd);
    return 0;
}
