// fmtprobe, second part: what Direct3D draws. The colours dd2d9's tests expect (ddtest texops
// and mesh, statetest) were worked out from Direct3D's formulas; these sections ask Windows'
// own devices (the software ones, which need no card, and the hardware one):
//   - Direct3D 7: every texture-stage op, argument modifiers, two stages, a stage without a
//     texture, the specular add; blend factors; alpha tests; filtering of a two-texel texture;
//     table and vertex fog; lights, materials and vertex colours;
//   - Direct3D 2: its two lighting models (D3DLIGHT, D3DLIGHT2) and table fog;
//   - which pixels a triangle, a line and a point cover, at fractions of a pixel;
//   - execute buffers: the descriptions a game sizes them by, and whether TRANSFORMLIGHT's
//     light flag outlives it (re/spec/d3d6-objects.md §6.4);
//   - the extents execute buffers, GetClipStatus and TransformVertices give.
// Values are printed as the target holds them.
#include "fmtprobe2.h"

static const Rgb kA8888 = {"8-8-8-8", 32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000};

// What a target is tried in, in this order (a Voodoo3 draws in 16 bits only).
static const Rgb* const kTargets[] = {&kX888, &k565, nullptr};
static const char* FormatName(const Rgb* f) { return f ? f->name : "the display's format"; }

struct DeviceKind {
    const char* name;
    const GUID* guid;
    bool hardware;
};

static DWORD Bits(float f) {
    DWORD d;
    memcpy(&d, &f, 4);
    return d;
}

static D3DMATRIX Identity() {
    D3DMATRIX m;
    memset(&m, 0, sizeof(m));
    m._11 = m._22 = m._33 = m._44 = 1.0f;
    return m;
}

// A square target's pixels, read at once (a lock for each pixel is slow on a card).
struct Picture {
    static constexpr int kMost = 128;
    int size, bytes;
    DWORD g;  // the green mask
    DWORD px[kMost * kMost];

    template <class Surface, class Desc> HRESULT Read(Surface* s, int n) {
        Desc d;
        memset(&d, 0, sizeof(d));
        d.dwSize = sizeof(d);
        size = n;
        memset(px, 0, sizeof(px));
        const HRESULT hr = s->Lock(nullptr, &d, DDLOCK_WAIT | DDLOCK_READONLY, nullptr);
        if (FAILED(hr)) return hr;
        bytes = int(d.ddpfPixelFormat.dwRGBBitCount / 8);
        g = d.ddpfPixelFormat.dwGBitMask;
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++)
                memcpy(&px[y * n + x], static_cast<const BYTE*>(d.lpSurface) + y * d.lPitch + x * bytes, size_t(bytes));
        s->Unlock(nullptr);
        return hr;
    }
    DWORD At(int x, int y) const { return px[y * size + x]; }
};
static Picture g_picture;

// ---------------------------------------------------------------- Direct3D 7

struct Stage {
    DWORD cop, ca1, ca2, aop, aa1, aa2;
    int tex;  // -1: none
};
struct StageCase {
    const char* name;
    Stage st[2];
    bool specular;
};

static const DWORD kDiffuse = 0x60A05030, kSpecular = 0x00304050, kFactor = 0x9020B070;
static const DWORD kTex[2] = {0x8040C020, 0xC08020E0};

struct Tl {
    float x, y, z, rhw;
    DWORD diffuse, specular;
    float u, v;
};
static const DWORD kTlFvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1;

// What the Direct3D 7 cases draw with.
struct Scene {
    IDirectDraw7* dd;
    IDirect3DDevice7* dev;
    IDirectDrawSurface7* rt;
    int size;

    void Rs(D3DRENDERSTATETYPE s, DWORD v) const { dev->SetRenderState(s, v); }
    void Ts(DWORD stage, D3DTEXTURESTAGESTATETYPE s, DWORD v) const { dev->SetTextureStageState(stage, s, v); }
    void SetStage(DWORD n, const Stage& s) const {
        Ts(n, D3DTSS_COLOROP, s.cop);
        Ts(n, D3DTSS_COLORARG1, s.ca1);
        Ts(n, D3DTSS_COLORARG2, s.ca2);
        Ts(n, D3DTSS_ALPHAOP, s.aop);
        Ts(n, D3DTSS_ALPHAARG1, s.aa1);
        Ts(n, D3DTSS_ALPHAARG2, s.aa2);
    }
    // Vertex colours alone.
    void Plain() const {
        const DWORD T = D3DTA_TEXTURE, D = D3DTA_DIFFUSE;
        SetStage(0, {D3DTOP_SELECTARG2, T, D, D3DTOP_SELECTARG2, T, D, -1});
        SetStage(1, {D3DTOP_DISABLE, T, D, D3DTOP_DISABLE, T, D, -1});
        dev->SetTexture(0, nullptr);
        dev->SetTexture(1, nullptr);
    }
    HRESULT Quad(float x, float y, float w, float h, DWORD diffuse, DWORD specular, float z = 0.5f, float rhw = 1.0f) const {
        Tl q[4] = {{x, y, z, rhw, diffuse, specular, 0, 0}, {x + w, y, z, rhw, diffuse, specular, 1, 0},
                   {x, y + h, z, rhw, diffuse, specular, 0, 1}, {x + w, y + h, z, rhw, diffuse, specular, 1, 1}};
        return dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, kTlFvf, q, 4, 0);
    }
    void Viewport(int x, int y, int w) const {
        D3DVIEWPORT7 vp = {DWORD(x), DWORD(y), DWORD(w), DWORD(w), 0.0f, 1.0f};
        dev->SetViewport(&vp);
    }
    void Clear(DWORD c = 0) const { dev->Clear(0, nullptr, D3DCLEAR_TARGET, c, 1.0f, 0); }
    bool Read() const {
        const HRESULT hr = g_picture.Read<IDirectDrawSurface7, DDSURFACEDESC2>(rt, size);
        if (FAILED(hr)) P("    (the target could not be read: 0x%08lx)\n", hr);
        return SUCCEEDED(hr);
    }
};

static HRESULT CALLBACK HasA8888(DDPIXELFORMAT* f, void* found) {
    if ((f->dwFlags & DDPF_RGB) && f->dwRGBBitCount == 32 && f->dwRGBAlphaBitMask) *static_cast<bool*>(found) = true;
    return D3DENUMRET_OK;
}

static IDirectDrawSurface7* Texture(IDirectDraw7* dd, IDirect3DDevice7* dev, bool hardware, int w, int h, const DWORD* argb, HRESULT* hr) {
    // (Managed for a card; the software devices take system memory only. A Voodoo3 has 16-bit
    // textures only: a managed one of 32 bits is made all the same, and drawn black.)
    static const Rgb k4444 = {"4-4-4-4", 16, 0x0F00, 0x00F0, 0x000F, 0xF000};
    bool full = false;
    dev->EnumTextureFormats(HasA8888, &full);
    const bool small = !full;
    IDirectDrawSurface7* const t = Make(dd, DDSCAPS_TEXTURE | (hardware ? 0 : DDSCAPS_SYSTEMMEMORY), w, h, small ? &k4444 : &kA8888, hr,
             hardware ? DDSCAPS2_TEXTUREMANAGE : 0);
    if (!t) return nullptr;
    if (small) P("    (a texture of 4-4-4-4: the device has none of 8-8-8-8)\n");
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    if (SUCCEEDED(t->Lock(nullptr, &d, DDLOCK_WAIT, nullptr))) {
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const DWORD c = argb[y * w + x];
                BYTE* row = static_cast<BYTE*>(d.lpSurface) + y * d.lPitch;
                if (small)
                    reinterpret_cast<WORD*>(row)[x] =
                        WORD((c >> 16 & 0xF000) | (c >> 12 & 0x0F00) | (c >> 8 & 0x00F0) | (c >> 4 & 0x000F));
                else reinterpret_cast<DWORD*>(row)[x] = c;
            }
        t->Unlock(nullptr);
    }
    return t;
}

static void StageOps(const Scene& s, IDirectDrawSurface7* const* tex) {
    const DWORD T = D3DTA_TEXTURE, D = D3DTA_DIFFUSE, C = D3DTA_CURRENT, F = D3DTA_TFACTOR, S = D3DTA_SPECULAR;
    const DWORD CM = D3DTA_COMPLEMENT, AR = D3DTA_ALPHAREPLICATE;
    const Stage off = {D3DTOP_DISABLE, T, C, D3DTOP_DISABLE, T, C, -1};
    static const char* const kOps[] = {"",
                                       "",
                                       "SELECTARG1",
                                       "SELECTARG2",
                                       "MODULATE",
                                       "MODULATE2X",
                                       "MODULATE4X",
                                       "ADD",
                                       "ADDSIGNED",
                                       "ADDSIGNED2X",
                                       "SUBTRACT",
                                       "ADDSMOOTH",
                                       "BLENDDIFFUSEALPHA",
                                       "BLENDTEXTUREALPHA",
                                       "BLENDFACTORALPHA",
                                       "BLENDTEXTUREALPHAPM",
                                       "BLENDCURRENTALPHA",
                                       "",
                                       "MODULATEALPHA_ADDCOLOR",
                                       "MODULATECOLOR_ADDALPHA",
                                       "MODULATEINVALPHA_ADDCOLOR",
                                       "MODULATEINVCOLOR_ADDALPHA",
                                       "",
                                       "",
                                       "DOTPRODUCT3"};
    static StageCase cases[64];
    int n = 0;
    for (DWORD op = D3DTOP_SELECTARG1; op <= D3DTOP_DOTPRODUCT3; op++) {
        if (!kOps[op][0]) continue;
        const DWORD aop = op >= D3DTOP_MODULATEALPHA_ADDCOLOR ? DWORD(D3DTOP_MODULATE) : op;
        cases[n++] = {kOps[op], {{op, T, D, aop, T, D, 0}, off}, false};
    }
    cases[n++] = {"tfactor SUBTRACT specular", {{D3DTOP_SUBTRACT, F, S, D3DTOP_SELECTARG1, F, S, -1}, off}, false};
    cases[n++] = {"texture complemented MODULATE diffuse", {{D3DTOP_MODULATE, T | CM, D, D3DTOP_MODULATE, T | CM, D, 0}, off}, false};
    cases[n++] = {"texture alpha replicated MODULATE diffuse", {{D3DTOP_MODULATE, T | AR, D, D3DTOP_SELECTARG2, T, D, 0}, off}, false};
    cases[n++] = {"tfactor complemented and replicated ADD diffuse", {{D3DTOP_ADD, F | CM | AR, D, D3DTOP_ADD, F | CM, D, -1}, off}, false};
    cases[n++] = {"BLENDTEXTUREALPHA of diffuse and tfactor",
                  {{D3DTOP_BLENDTEXTUREALPHA, D, F, D3DTOP_BLENDTEXTUREALPHAPM, D, F, 0}, off},
                  false};
    for (DWORD op = D3DTOP_MODULATEALPHA_ADDCOLOR; op <= D3DTOP_MODULATEINVCOLOR_ADDALPHA; op++) {
        cases[n++] = {kOps[op], {{op, F, D, D3DTOP_SELECTARG1, D, D, -1}, off}, false};
        cases[n++] = {kOps[op], {{op, T | CM, D, D3DTOP_SELECTARG1, D, D, 0}, off}, false};
    }
    cases[n++] = {"specular ADD diffuse", {{D3DTOP_ADD, S, D, D3DTOP_SELECTARG1, D, S, -1}, off}, false};
    cases[n++] = {"two stages, the second BLENDCURRENTALPHA",
                  {{D3DTOP_MODULATE, T, D, D3DTOP_MODULATE, T, D, 0}, {D3DTOP_BLENDCURRENTALPHA, T, C, D3DTOP_ADD, T, C, 1}},
                  false};
    cases[n++] = {"two stages, the second's alpha op DISABLE",
                  {{D3DTOP_MODULATE, T, D, D3DTOP_SELECTARG1, T, D, 0}, {D3DTOP_ADD, T, C, D3DTOP_DISABLE, T, C, 1}},
                  false};
    cases[n++] = {"MODULATE, then the specular add", {{D3DTOP_MODULATE, T, D, D3DTOP_MODULATE, T, D, 0}, off}, true};
    cases[n++] = {"MODULATE without a texture", {{D3DTOP_MODULATE, T, D, D3DTOP_MODULATE, T, D, -1}, off}, false};
    cases[n++] = {"SELECTARG1 texture without a texture", {{D3DTOP_SELECTARG1, T, D, D3DTOP_SELECTARG1, T, D, -1}, off}, false};
    cases[n++] = {"ADD without a texture", {{D3DTOP_ADD, T, D, D3DTOP_ADD, T, D, -1}, off}, false};
    cases[n++] = {"the first stage DISABLE", {off, off}, false};
    P("    Texture stages: diffuse %08lx, specular %08lx, tfactor %08lx, textures %08lx and %08lx; ARG1 texture, ARG2 diffuse "
      "where nothing else is said (ValidateDevice, the draw, the pixel):\n",
      kDiffuse, kSpecular, kFactor, kTex[0], kTex[1]);
    static HRESULT valid[64], drawn[64];
    s.Rs(D3DRENDERSTATE_TEXTUREFACTOR, kFactor);
    s.Clear();
    s.dev->BeginScene();
    for (int i = 0; i < n; i++) {
        const StageCase& c = cases[i];
        for (DWORD k = 0; k < 2; k++) {
            s.SetStage(k, c.st[k]);
            s.dev->SetTexture(k, c.st[k].tex < 0 ? nullptr : tex[c.st[k].tex]);
        }
        s.Rs(D3DRENDERSTATE_SPECULARENABLE, c.specular);
        DWORD passes = 0;
        valid[i] = s.dev->ValidateDevice(&passes);
        drawn[i] = s.Quad(float(i % 8) * 16, float(i / 8) * 16, 16, 16, kDiffuse, kSpecular);
    }
    s.dev->EndScene();
    s.Rs(D3DRENDERSTATE_SPECULARENABLE, FALSE);
    if (s.Read())
        for (int i = 0; i < n; i++)
            P("      %-48s 0x%08lx 0x%08lx  %08lx\n", cases[i].name, valid[i], drawn[i], g_picture.At(i % 8 * 16 + 8, i / 8 * 16 + 8));
}

static void Blending(const Scene& s) {
    static const char* const kNames[] = {"",         "ZERO",         "ONE",       "SRCCOLOR",    "INVSRCCOLOR", "SRCALPHA",  "INVSRCALPHA",
                                         "DESTALPHA", "INVDESTALPHA", "DESTCOLOR", "INVDESTCOLOR", "SRCALPHASAT", "BOTHSRCALPHA",
                                         "BOTHINVSRCALPHA"};
    s.Plain();
    P("    Blending %08lx onto 50406080 (a column for each destination factor, ZERO to SRCALPHASAT):\n", kDiffuse);
    s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
    s.Clear();
    s.dev->BeginScene();
    s.Quad(0, 0, float(s.size), float(s.size), 0x50406080, 0);
    s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
    for (DWORD src = 1; src <= 13; src++)
        for (DWORD dst = 1; dst <= 11; dst++) {
            s.Rs(D3DRENDERSTATE_SRCBLEND, src);
            s.Rs(D3DRENDERSTATE_DESTBLEND, dst);
            s.Quad(float(dst - 1) * 8, float(src - 1) * 8, 8, 8, kDiffuse, 0);
        }
    s.dev->EndScene();
    s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
    if (s.Read())
        for (int src = 1; src <= 13; src++) {
            P("      %-16s", kNames[src]);
            for (int dst = 1; dst <= 11; dst++) P(" %08lx", g_picture.At((dst - 1) * 8 + 4, (src - 1) * 8 + 4));
            P("\n");
        }
    // The alpha test: alphas around the reference, for each function (D3DCMP_NEVER to ALWAYS).
    P("    Alpha test, reference 0x60, alphas 5f, 60 and 61 (1: drawn), functions 1 to 8:");
    s.Clear();
    s.dev->BeginScene();
    s.Rs(D3DRENDERSTATE_ALPHATESTENABLE, TRUE);
    s.Rs(D3DRENDERSTATE_ALPHAREF, 0x60);
    for (DWORD f = 1; f <= 8; f++)
        for (DWORD a = 0; a < 3; a++) {
            s.Rs(D3DRENDERSTATE_ALPHAFUNC, f);
            s.Quad(float(f - 1) * 8, float(a) * 8, 8, 8, (0x5F + a) << 24 | 0xFFFFFF, 0);
        }
    s.dev->EndScene();
    s.Rs(D3DRENDERSTATE_ALPHATESTENABLE, FALSE);
    if (s.Read())
        for (int f = 0; f < 8; f++) {
            P(" ");
            for (int a = 0; a < 3; a++) P("%d", g_picture.At(f * 8 + 4, a * 8 + 4) ? 1 : 0);
        }
    P("\n");
}

static void Filtering(const Scene& s, bool hardware) {
    static const DWORD kTwo[4] = {0xFFFF2000, 0xFF00A0FF, 0xFFFF2000, 0xFF00A0FF};
    HRESULT hr = 0;
    IDirectDrawSurface7* t = Texture(s.dd, s.dev, hardware, 2, 2, kTwo, &hr);
    if (!t) {
        P("    (no 2x2 texture: 0x%08lx)\n", hr);
        return;
    }
    const DWORD T = D3DTA_TEXTURE, D = D3DTA_DIFFUSE;
    s.Plain();
    s.SetStage(0, {D3DTOP_SELECTARG1, T, D, D3DTOP_SELECTARG1, T, D, 0});
    s.dev->SetTexture(0, t);
    static const struct {
        const char* name;
        DWORD filter, address;
    } kWays[] = {{"point, wrap", D3DTFG_POINT, D3DTADDRESS_WRAP},
                 {"linear, wrap", D3DTFG_LINEAR, D3DTADDRESS_WRAP},
                 {"linear, clamp", D3DTFG_LINEAR, D3DTADDRESS_CLAMP},
                 {"linear, mirror", D3DTFG_LINEAR, D3DTADDRESS_MIRROR}};
    P("    Two texels (ffff2000, ff00a0ff) across 16 pixels:\n");
    for (const auto& w : kWays) {
        s.Ts(0, D3DTSS_MAGFILTER, w.filter);
        s.Ts(0, D3DTSS_MINFILTER, w.filter == D3DTFG_LINEAR ? DWORD(D3DTFN_LINEAR) : DWORD(D3DTFN_POINT));
        s.Ts(0, D3DTSS_ADDRESS, w.address);
        s.Clear();
        s.dev->BeginScene();
        s.Quad(0, 0, 16, 16, kDiffuse, 0);
        s.dev->EndScene();
        if (!s.Read()) break;
        P("      %-16s", w.name);
        for (int x = 0; x < 16; x++) P(" %lx", g_picture.At(x, 8) & 0xFFFFFF);
        P("\n");
    }
    s.Ts(0, D3DTSS_MAGFILTER, D3DTFG_POINT);
    s.Ts(0, D3DTSS_MINFILTER, D3DTFN_POINT);
    s.Ts(0, D3DTSS_ADDRESS, D3DTADDRESS_WRAP);
    s.dev->SetTexture(0, nullptr);
    t->Release();
}

struct Xyz {
    float x, y, z;
    DWORD diffuse;
};

static void Fog(const Scene& s) {
    static const char* const kModes[] = {"NONE", "EXP", "EXP2", "LINEAR"};
    const D3DMATRIX id = Identity();
    D3DMATRIX persp = id;  // (w = z; near 1, far 100)
    persp._34 = 1.0f, persp._44 = 0.0f, persp._33 = 100.0f / 99, persp._43 = -100.0f / 99;
    s.Plain();
    s.Rs(D3DRENDERSTATE_FOGENABLE, TRUE);
    s.Rs(D3DRENDERSTATE_FOGCOLOR, 0xFF0000);
    s.dev->SetTransform(D3DTRANSFORMSTATE_WORLD, const_cast<D3DMATRIX*>(&id));
    s.dev->SetTransform(D3DTRANSFORMSTATE_VIEW, const_cast<D3DMATRIX*>(&id));
    struct Way {
        const char* name;
        bool table, transformed, perspective, range;
        float z, rhw, start, end, density;
    };
    static const Way kWays[] = {
        {"table, transformed, z 0.5, rhw 1, from 0.25 to 0.75, density 1", true, true, false, false, 0.5f, 1.0f, 0.25f, 0.75f, 1.0f},
        {"table, transformed, z 0.5, rhw 0.05, from 10 to 30, density 0.05", true, true, false, false, 0.5f, 0.05f, 10, 30, 0.05f},
        {"the same, a perspective projection set", true, true, true, false, 0.5f, 0.05f, 10, 30, 0.05f},
        {"table, orthographic, z 0.5, from 0.25 to 0.75, density 1", true, false, false, false, 0.5f, 1, 0.25f, 0.75f, 1.0f},
        {"table, perspective, z 2, from 1 to 3, density 0.5", true, false, true, false, 2.0f, 1, 1, 3, 0.5f},
        {"vertex, orthographic, z 0.5, from 0.25 to 0.75, density 1", false, false, false, false, 0.5f, 1, 0.25f, 0.75f, 1.0f},
        {"vertex, perspective, z 2, from 1 to 3, density 0.5", false, false, true, false, 2.0f, 1, 1, 3, 0.5f},
        {"the same, RANGEFOGENABLE", false, false, true, true, 2.0f, 1, 1, 3, 0.5f}};
    P("    Fog of ff0000 over ffffff (EXP, EXP2, LINEAR):\n");
    for (const Way& w : kWays) {
        P("      %-68s", w.name);
        s.dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, const_cast<D3DMATRIX*>(w.perspective ? &persp : &id));
        s.Rs(D3DRENDERSTATE_FOGTABLESTART, Bits(w.start));
        s.Rs(D3DRENDERSTATE_FOGTABLEEND, Bits(w.end));
        s.Rs(D3DRENDERSTATE_FOGTABLEDENSITY, Bits(w.density));
        s.Rs(D3DRENDERSTATE_RANGEFOGENABLE, w.range);
        for (DWORD mode = D3DFOG_EXP; mode <= D3DFOG_LINEAR; mode++) {
            s.Rs(D3DRENDERSTATE_FOGTABLEMODE, w.table ? mode : DWORD(D3DFOG_NONE));
            s.Rs(D3DRENDERSTATE_FOGVERTEXMODE, w.table ? DWORD(D3DFOG_NONE) : mode);
            s.Clear();
            s.dev->BeginScene();
            if (w.transformed) {
                s.Quad(0, 0, float(s.size), float(s.size), 0xFFFFFFFF, 0, w.z, w.rhw);
            } else {
                const float e = w.perspective ? w.z : 1.0f;
                Xyz q[4] = {{-e, e, w.z, 0xFFFFFFFF}, {e, e, w.z, 0xFFFFFFFF}, {-e, -e, w.z, 0xFFFFFFFF}, {e, -e, w.z, 0xFFFFFFFF}};
                s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_DIFFUSE, q, 4, 0);
            }
            s.dev->EndScene();
            if (!s.Read()) break;
            P(" %s %lx", kModes[mode], g_picture.At(s.size / 2, s.size / 2));
        }
        P("\n");
    }
    // The fog factor a game gives itself: the specular's alpha, no mode set.
    s.Rs(D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_NONE);
    s.Rs(D3DRENDERSTATE_FOGVERTEXMODE, D3DFOG_NONE);
    s.Rs(D3DRENDERSTATE_RANGEFOGENABLE, FALSE);
    P("      no mode, the factor in the specular's alpha: 00, 40, 80, c0, ff:");
    s.Clear();
    s.dev->BeginScene();
    static const DWORD kAlphas[] = {0, 0x40, 0x80, 0xC0, 0xFF};
    for (int i = 0; i < 5; i++) s.Quad(float(i) * 8, 0, 8, 8, 0xFFFFFFFF, kAlphas[i] << 24);
    s.dev->EndScene();
    if (s.Read())
        for (int i = 0; i < 5; i++) P(" %lx", g_picture.At(i * 8 + 4, 4));
    P("\n");
    s.Rs(D3DRENDERSTATE_FOGENABLE, FALSE);
    s.dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, const_cast<D3DMATRIX*>(&id));
}

struct Normal {
    float x, y, z, nx, ny, nz;
    DWORD diffuse, specular;
};

static void Lighting(const Scene& s) {
    s.Plain();
    D3DMATRIX id = Identity();
    s.dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &id);
    s.dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &id);
    s.Rs(D3DRENDERSTATE_LIGHTING, TRUE);
    s.Rs(D3DRENDERSTATE_SPECULARENABLE, TRUE);
    D3DMATERIAL7 m = {};
    m.diffuse.r = 0.5f, m.diffuse.g = 0.75f, m.diffuse.b = 1.0f, m.diffuse.a = 0.5f;
    m.ambient.r = 1.0f, m.ambient.g = 0.5f, m.ambient.b = 0.25f, m.ambient.a = 1.0f;
    m.emissive.r = 0.0625f;
    D3DMATERIAL7 shiny = m;
    shiny.specular.r = shiny.specular.g = shiny.specular.b = 0.5f;
    shiny.power = 8.0f;
    // Each quad fills a viewport of its own; the light is on its axis, 2 before it at the
    // middle, so every corner has the same colour.
    struct Way {
        const char* name;
        D3DLIGHTTYPE type;
        float a0, a1, a2, range, falloff, theta, phi;
        DWORD ambient;
        bool shine, local, colour, twice, normalize;
        DWORD diffuseFrom;
    };
    const float deg60 = 1.04719755f, deg100 = 1.74532925f;
    static const DWORD M = D3DMCS_MATERIAL;
    const Way ways[] = {
        {"no light, ambient 404040", D3DLIGHTTYPE(0), 0, 0, 0, 0, 0, 0, 0, 0x404040, false, false, false, false, false, M},
        {"directional", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0, 0, 0, false, false, false, false, false, M},
        {"directional, ambient 404040", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0, 0, 0x404040, false, false, false, false, false, M},
        {"directional, world scaled by 2", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0, 0, 0, false, false, false, true, false, M},
        {"the same, NORMALIZENORMALS", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0, 0, 0, false, false, false, true, true, M},
        {"directional, specular (power 8)", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0, 0, 0, true, false, false, false, false, M},
        {"the same, LOCALVIEWER", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0, 0, 0, true, true, false, false, false, M},
        {"point, attenuation 1, 0, 0, range 10", D3DLIGHT_POINT, 1, 0, 0, 10, 0, 0, 0, 0, false, false, false, false, false, M},
        {"point, attenuation 0, 0.5, 0, range 10", D3DLIGHT_POINT, 0, 0.5f, 0, 10, 0, 0, 0, 0, false, false, false, false, false, M},
        {"point, attenuation 0, 0.25, 0 (over 1)", D3DLIGHT_POINT, 0, 0.25f, 0, 10, 0, 0, 0, 0, false, false, false, false, false, M},
        {"point, attenuation 0.5, 0, 0.25, range 10", D3DLIGHT_POINT, 0.5f, 0, 0.25f, 10, 0, 0, 0, 0, false, false, false, false, false, M},
        {"point, range 2 (short of the corners)", D3DLIGHT_POINT, 1, 0, 0, 2, 0, 0, 0, 0, false, false, false, false, false, M},
        {"spot, 60 to 100 degrees, falloff 1", D3DLIGHT_SPOT, 1, 0, 0, 10, 1, deg60, deg100, 0, false, false, false, false, false, M},
        {"spot, 60 to 100 degrees, falloff 2", D3DLIGHT_SPOT, 1, 0, 0, 10, 2, deg60, deg100, 0, false, false, false, false, false, M},
        {"directional, diffuse from the vertex", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0, 0, 0, false, false, true, false, false,
         D3DMCS_COLOR1},
        {"directional, COLORVERTEX off", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0, 0, 0, false, false, false, false, false, D3DMCS_COLOR1},
        {"directional, diffuse from the specular", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0, 0, 0, false, false, true, false, false,
         D3DMCS_COLOR2}};
    const int n = int(sizeof(ways) / sizeof(ways[0]));
    P("    Lighting: material diffuse 0.5 0.75 1 0.5, ambient 1 0.5 0.25, emissive 0.0625; a light of 1 0.5 0.25; vertex colours "
      "%08lx and %08lx:\n",
      kDiffuse, kSpecular);
    s.Viewport(0, 0, s.size);
    s.Clear();
    static HRESULT drawn[32];
    s.dev->BeginScene();
    for (int i = 0; i < n; i++) {
        const Way& w = ways[i];
        s.Viewport(i % 8 * 16, i / 8 * 16, 16);
        D3DMATRIX world = id;
        if (w.twice) world._11 = world._22 = world._33 = 2.0f;
        s.dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &world);
        s.dev->SetMaterial(w.shine ? &shiny : &m);
        s.Rs(D3DRENDERSTATE_AMBIENT, w.ambient);
        s.Rs(D3DRENDERSTATE_LOCALVIEWER, w.local);
        s.Rs(D3DRENDERSTATE_COLORVERTEX, w.colour);
        s.Rs(D3DRENDERSTATE_NORMALIZENORMALS, w.normalize);
        s.Rs(D3DRENDERSTATE_DIFFUSEMATERIALSOURCE, w.diffuseFrom);
        s.Rs(D3DRENDERSTATE_SPECULARMATERIALSOURCE, D3DMCS_MATERIAL);
        s.Rs(D3DRENDERSTATE_AMBIENTMATERIALSOURCE, D3DMCS_MATERIAL);
        s.Rs(D3DRENDERSTATE_EMISSIVEMATERIALSOURCE, D3DMCS_MATERIAL);
        D3DLIGHT7 l = {};
        l.dltType = w.type;
        l.dcvDiffuse.r = 1.0f, l.dcvDiffuse.g = 0.5f, l.dcvDiffuse.b = 0.25f;
        l.dcvSpecular = l.dcvDiffuse;
        l.dvPosition.z = -1.5f;
        l.dvDirection.x = w.type == D3DLIGHT_DIRECTIONAL ? 0.6f : 0.0f;
        l.dvDirection.z = w.type == D3DLIGHT_DIRECTIONAL ? 0.8f : 1.0f;
        l.dvRange = w.range, l.dvFalloff = w.falloff;
        l.dvAttenuation0 = w.a0, l.dvAttenuation1 = w.a1, l.dvAttenuation2 = w.a2;
        l.dvTheta = w.theta, l.dvPhi = w.phi;
        if (w.type) s.dev->SetLight(0, &l);
        s.dev->LightEnable(0, w.type != 0);
        const float e = w.twice ? 0.5f : 1.0f, z = w.twice ? 0.25f : 0.5f;
        Normal q[4] = {{-e, e, z, 0, 0, -1, kDiffuse, kSpecular}, {e, e, z, 0, 0, -1, kDiffuse, kSpecular},
                       {-e, -e, z, 0, 0, -1, kDiffuse, kSpecular}, {e, -e, z, 0, 0, -1, kDiffuse, kSpecular}};
        drawn[i] = s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_SPECULAR, q, 4, 0);
    }
    s.dev->EndScene();
    s.dev->LightEnable(0, FALSE);
    s.dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &id);
    s.Rs(D3DRENDERSTATE_LIGHTING, FALSE);
    s.Rs(D3DRENDERSTATE_SPECULARENABLE, FALSE);
    s.Viewport(0, 0, s.size);
    if (s.Read())
        for (int i = 0; i < n; i++)
            P("      %-44s 0x%08lx  %08lx\n", ways[i].name, drawn[i], g_picture.At(i % 8 * 16 + 8, i / 8 * 16 + 8));
}

// A Direct3D 7 device of `k` on a target of the first format it takes: 8-8-8-8 (`alpha`), then kTargets.
static bool Open(IDirectDraw7* dd, IDirect3D7* d3d, const DeviceKind& k, int size, bool alpha, Scene* s) {
    const DWORD caps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | (k.hardware ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
    HRESULT hr = E_FAIL;
    for (int i = alpha ? -1 : 0; i < 3; i++) {
        const Rgb* const f = i < 0 ? &kA8888 : kTargets[i];
        s->dd = dd;
        s->size = size;
        s->dev = nullptr;
        s->rt = Make(dd, caps, size, size, f, &hr);
        if (s->rt) hr = d3d->CreateDevice(*k.guid, s->rt, &s->dev);
        if (s->dev) {
            P("\n  %s device, a target of %s:\n", k.name, FormatName(f));
            s->Viewport(0, 0, size);
            s->Rs(D3DRENDERSTATE_ZENABLE, FALSE);
            s->Rs(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
            s->Rs(D3DRENDERSTATE_LIGHTING, FALSE);
            s->Rs(D3DRENDERSTATE_DITHERENABLE, FALSE);
            s->Plain();
            return true;
        }
        if (s->rt) s->rt->Release();
        s->rt = nullptr;
    }
    P("\n  %s device: none (0x%08lx)\n", k.name, hr);
    return false;
}
static void Close(Scene* s) {
    if (s->dev) s->dev->Release();
    if (s->rt) s->rt->Release();
}

static const DeviceKind kDevices7[] = {{"RGB", &IID_IDirect3DRGBDevice, false},
                                       {"Reference", &IID_IDirect3DRefDevice, false},
                                       {"HAL", &IID_IDirect3DHALDevice, true},
                                       {"T&L HAL", &IID_IDirect3DTnLHalDevice, true}};

void DrawnColours(IDirectDraw7* dd) {
    P("\nWhat Direct3D 7 draws:\n");
    IDirect3D7* d3d = nullptr;
    dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
    for (const DeviceKind& k : kDevices7) {
        Scene s = {};
        if (!d3d || !Open(dd, d3d, k, 128, true, &s)) continue;
        DWORD four[2][16];
        for (int t = 0; t < 2; t++)
            for (DWORD& c : four[t]) c = kTex[t];
        HRESULT hr[2] = {};
        IDirectDrawSurface7* tex[2] = {Texture(dd, s.dev, k.hardware, 4, 4, four[0], &hr[0]),
                                       Texture(dd, s.dev, k.hardware, 4, 4, four[1], &hr[1])};
        if (tex[0] && tex[1]) StageOps(s, tex);
        else P("    (no textures: 0x%08lx, 0x%08lx)\n", hr[0], hr[1]);
        Blending(s);
        Filtering(s, k.hardware);
        Fog(s);
        Lighting(s);
        s.dev->SetTexture(0, nullptr);
        s.dev->SetTexture(1, nullptr);
        for (auto* t : tex)
            if (t) t->Release();
        Close(&s);
    }
    if (d3d) d3d->Release();
}

// ---------------------------------------------------------------- which pixels

// The pixels drawn, each a digit: how many times (the colour adds 0x202020 each).
static void Coverage(const char* name) {
    P("    %s:", name);
    int shift = 0;
    while (shift < 31 && !(g_picture.g >> shift & 1)) shift++;
    const DWORD most = g_picture.g >> shift;
    bool any = false;
    for (int y = 0; y < g_picture.size; y++) {
        char row[Picture::kMost + 1];
        int last = -1;
        for (int x = 0; x < g_picture.size; x++) {
            const DWORD v = (g_picture.At(x, y) & g_picture.g) >> shift;
            const int times = int((v * 255 + most / 2) / most + 16) / 32;
            row[x] = times ? char('0' + times) : '.';
            if (times) last = x;
        }
        if (last < 0) continue;
        row[last + 1] = 0;
        P("\n      %2d %s", y, row);
        any = true;
    }
    P("%s\n", any ? "" : " nothing");
}

void DrawnPixels(IDirectDraw7* dd) {
    P("\nWhich pixels Direct3D 7 draws (a digit: how many times; rows with none left out):\n");
    IDirect3D7* d3d = nullptr;
    dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
    for (const DeviceKind& k : kDevices7) {
        Scene s = {};
        if (!d3d || !Open(dd, d3d, k, 24, false, &s)) continue;
        s.Rs(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
        s.Rs(D3DRENDERSTATE_SRCBLEND, D3DBLEND_ONE);
        s.Rs(D3DRENDERSTATE_DESTBLEND, D3DBLEND_ONE);
        const auto draw = [&](const char* name, D3DPRIMITIVETYPE type, const float* xy, int n, DWORD clip = 0) {
            Tl v[32];
            for (int i = 0; i < n; i++) v[i] = {xy[2 * i], xy[2 * i + 1], 0.5f, 1.0f, 0xFF202020, 0, 0, 0};
            s.Clear();
            s.dev->BeginScene();
            const HRESULT hr = s.dev->DrawPrimitive(type, kTlFvf, v, DWORD(n), clip);
            s.dev->EndScene();
            if (FAILED(hr)) P("    %s: 0x%08lx\n", name, hr);
            else if (s.Read()) Coverage(name);
        };
        static const float kParts[] = {0.0f, 0.05f, 0.25f, 0.4375f, 0.5f, 0.5625f, 0.75f, 0.85f, 0.95f};
        for (float f : kParts) {
            char name[96];
            snprintf(name, sizeof(name), "a rectangle from %.4f to %.4f, both ways", double(4 + f), double(10 + f));
            const float a = 4 + f, b = 10 + f, q[8] = {a, a, b, a, a, b, b, b};
            draw(name, D3DPT_TRIANGLESTRIP, q, 4);
        }
        static const struct {
            const char* name;
            D3DPRIMITIVETYPE type;
            int n;
            float xy[24];
        } kShapes[] = {
            {"a rectangle past the target's edges (-3.5 to 5.5)", D3DPT_TRIANGLESTRIP, 4, {-3.5f, -3.5f, 5.5f, -3.5f, -3.5f, 5.5f, 5.5f, 5.5f}},
            {"a triangle 2,2 14,2 2,14", D3DPT_TRIANGLELIST, 3, {2, 2, 14, 2, 2, 14}},
            {"a triangle 14,2 14,14 2,14", D3DPT_TRIANGLELIST, 3, {14, 2, 14, 14, 2, 14}},
            {"a triangle 2.5,2.5 14.5,2.5 2.5,14.5", D3DPT_TRIANGLELIST, 3, {2.5f, 2.5f, 14.5f, 2.5f, 2.5f, 14.5f}},
            {"a triangle 2,2 20,6 7,19", D3DPT_TRIANGLELIST, 3, {2, 2, 20, 6, 7, 19}},
            {"a sliver 2,2 21,7 2,2.75", D3DPT_TRIANGLELIST, 3, {2, 2, 21, 7, 2, 2.75f}},
            {"a triangle of half a pixel 5.75,5.75 6.25,5.75 5.75,6.25", D3DPT_TRIANGLELIST, 3, {5.75f, 5.75f, 6.25f, 5.75f, 5.75f, 6.25f}},
            {"four triangles around 10.3,9.6 (no pixel twice, none missed)",
             D3DPT_TRIANGLEFAN,
             6,
             {10.3f, 9.6f, 2.2f, 2.7f, 18.6f, 3.1f, 17.4f, 18.5f, 3.3f, 16.8f, 2.2f, 2.7f}},
            {"points at 2,2  5.25,2.25  8.5,2.5  11.75,2.75  15,2.5", D3DPT_POINTLIST, 5, {2, 2, 5.25f, 2.25f, 8.5f, 2.5f, 11.75f, 2.75f, 15, 2.5f}},
            {"a line 2,3 to 12,3", D3DPT_LINELIST, 2, {2, 3, 12, 3}},
            {"a line 12,3 to 2,3", D3DPT_LINELIST, 2, {12, 3, 2, 3}},
            {"a line 3,2 to 3,12", D3DPT_LINELIST, 2, {3, 2, 3, 12}},
            {"a line 2,2 to 12,12", D3DPT_LINELIST, 2, {2, 2, 12, 12}},
            {"a line 2,2 to 18,7", D3DPT_LINELIST, 2, {2, 2, 18, 7}},
            {"a line 18,7 to 2,2", D3DPT_LINELIST, 2, {18, 7, 2, 2}},
            {"a line 2.5,2.5 to 12.5,2.5", D3DPT_LINELIST, 2, {2.5f, 2.5f, 12.5f, 2.5f}},
            {"a line strip 2,2 12,2 12,12 2,12 2,2", D3DPT_LINESTRIP, 5, {2, 2, 12, 2, 12, 12, 2, 12, 2, 2}}};
        for (const auto& c : kShapes) draw(c.name, c.type, c.xy, c.n);
        const float tri[6] = {2, 2, 14, 2, 2, 14};
        s.Rs(D3DRENDERSTATE_FILLMODE, D3DFILL_WIREFRAME);
        draw("a triangle 2,2 14,2 2,14, D3DFILL_WIREFRAME", D3DPT_TRIANGLELIST, tri, 3);
        s.Rs(D3DRENDERSTATE_FILLMODE, D3DFILL_POINT);
        draw("a triangle 2,2 14,2 2,14, D3DFILL_POINT", D3DPT_TRIANGLELIST, tri, 3);
        s.Rs(D3DRENDERSTATE_FILLMODE, D3DFILL_SOLID);
        // Transformed vertices past the viewport: clipped to it, or not (MDK draws a row past its picture).
        s.Viewport(6, 6, 8);
        const float over[8] = {3, 3, 16.85f, 3, 3, 16.85f, 16.85f, 16.85f};
        draw("3 to 16.85 with a viewport of 6 to 14", D3DPT_TRIANGLESTRIP, over, 4);
        draw("the same, D3DDP_DONOTCLIP", D3DPT_TRIANGLESTRIP, over, 4, D3DDP_DONOTCLIP);
        Close(&s);
    }
    if (d3d) d3d->Release();
}

// ---------------------------------------------------------------- Direct3D 2's lights

// A 64x64 target for the older devices, in format `f` (the display's: null).
static HRESULT OldTarget(IDirectDraw* dd, bool hardware, const Rgb* f, IDirectDrawSurface** rt) {
    DDSURFACEDESC d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | (f ? DDSD_PIXELFORMAT : 0);
    d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | (hardware ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
    d.dwWidth = d.dwHeight = 64;
    if (f) SetFormat(&d.ddpfPixelFormat, *f);
    return dd->CreateSurface(&d, rt, nullptr);
}

struct Old {
    IDirect3D2* d3d;
    IDirect3DDevice2* dev;
    IDirect3DViewport2* vp;
    IDirect3DMaterial2* mat;
    IDirect3DLight* light;
    IDirectDrawSurface* rt;
};

static void OldLightsOn(IDirectDraw* dd, const DeviceKind& k) {
    Old o = {};
    HRESULT hr = dd->QueryInterface(IID_IDirect3D2, reinterpret_cast<void**>(&o.d3d));
    for (const Rgb* f : kTargets) {
        if (!o.d3d) break;
        hr = OldTarget(dd, k.hardware, f, &o.rt);
        if (SUCCEEDED(hr)) hr = o.d3d->CreateDevice(*k.guid, o.rt, &o.dev);
        if (o.dev) {
            P("\n  %s device, a target of %s:\n", k.name, FormatName(f));
            break;
        }
        if (o.rt) o.rt->Release();
        o.rt = nullptr;
    }
    if (!o.dev) {
        P("\n  %s device: none (0x%08lx)\n", k.name, hr);
        if (o.d3d) o.d3d->Release();
        return;
    }
    D3DVIEWPORT2 vd = {};
    vd.dwSize = sizeof(vd);
    vd.dwWidth = vd.dwHeight = 64;
    vd.dvClipX = -1.0f, vd.dvClipY = 1.0f, vd.dvClipWidth = vd.dvClipHeight = 2.0f;
    vd.dvMaxZ = 1.0f;
    D3DMATERIAL m = {};
    m.dwSize = sizeof(m);
    m.diffuse.r = 0.5f, m.diffuse.g = 0.75f, m.diffuse.b = m.diffuse.a = 1.0f;
    m.ambient.r = 1.0f, m.ambient.g = 0.5f, m.ambient.b = 0.25f;
    D3DMATERIALHANDLE hm = 0;
    hr = o.d3d->CreateViewport(&o.vp, nullptr);
    if (SUCCEEDED(hr)) hr = o.dev->AddViewport(o.vp);
    if (SUCCEEDED(hr)) hr = o.vp->SetViewport2(&vd);
    if (SUCCEEDED(hr)) hr = o.dev->SetCurrentViewport(o.vp);
    if (SUCCEEDED(hr)) hr = o.d3d->CreateMaterial(&o.mat, nullptr);
    if (SUCCEEDED(hr)) hr = o.mat->SetMaterial(&m);
    if (SUCCEEDED(hr)) hr = o.mat->GetHandle(o.dev, &hm);
    if (SUCCEEDED(hr)) hr = o.d3d->CreateLight(&o.light, nullptr);
    if (FAILED(hr)) P("    (no viewport, material or light: 0x%08lx)\n", hr);
    D3DMATRIX id = Identity(), persp = Identity();  // (w = z)
    persp._34 = 1.0f, persp._43 = -1.0f, persp._44 = 0.0f;
    if (SUCCEEDED(hr)) {
        o.dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &id);
        o.dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &id);
        o.dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &id);
        o.dev->SetLightState(D3DLIGHTSTATE_MATERIAL, hm);
        o.dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        o.dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
        o.dev->SetRenderState(D3DRENDERSTATE_DITHERENABLE, FALSE);
        o.dev->SetRenderState(D3DRENDERSTATE_SPECULARENABLE, FALSE);
        D3DRECT all;
        all.x1 = all.y1 = 0, all.x2 = all.y2 = 64;
        const auto pixel = [&](DWORD type, void* v) {
            o.vp->Clear(1, &all, D3DCLEAR_TARGET);
            HRESULT r = o.dev->BeginScene();
            if (SUCCEEDED(r)) r = o.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DVERTEXTYPE(type), v, 4, 0);
            o.dev->EndScene();
            const HRESULT r2 = g_picture.Read<IDirectDrawSurface, DDSURFACEDESC>(o.rt, 64);
            P(" 0x%08lx  %06lx\n", FAILED(r) ? r : r2, g_picture.At(32, 32) & 0xFFFFFF);
        };
        D3DVERTEX quad[4];
        memset(quad, 0, sizeof(quad));
        for (int i = 0; i < 4; i++) quad[i].x = i & 1 ? 1.0f : -1.0f, quad[i].y = i & 2 ? -1.0f : 1.0f, quad[i].z = 0.5f, quad[i].nz = -1.0f;
        const float deg60 = 1.04719755f, deg100 = 1.74532925f;
        const struct {
            const char* name;
            D3DLIGHTTYPE type;
            float a0, a1, a2, range, falloff, theta, phi;
            DWORD ambient;
        } kLights[] = {{"no light, ambient 404040", D3DLIGHTTYPE(0), 0, 0, 0, 0, 0, 0, 0, 0x404040},
                       {"directional, ambient 404040", D3DLIGHT_DIRECTIONAL, 0, 0, 0, 0, 0, 0, 0, 0x404040},
                       {"point, attenuation 1, 0, 0, range 10", D3DLIGHT_POINT, 1, 0, 0, 10, 0, 0, 0, 0},
                       {"point, attenuation 0, 0.5, 0, range 0", D3DLIGHT_POINT, 0, 0.5f, 0, 0, 0, 0, 0, 0},
                       {"point, attenuation 0, 0.5, 0, range 10", D3DLIGHT_POINT, 0, 0.5f, 0, 10, 0, 0, 0, 0},
                       {"point, attenuation 0, 1, 0, range 10", D3DLIGHT_POINT, 0, 1, 0, 10, 0, 0, 0, 0},
                       {"point, attenuation 0.25, 0.5, 0.5, range 10", D3DLIGHT_POINT, 0.25f, 0.5f, 0.5f, 10, 0, 0, 0, 0},
                       {"point, attenuation 1, 0, 0, range 2", D3DLIGHT_POINT, 1, 0, 0, 2, 0, 0, 0, 0},
                       {"parallel point, attenuation 1, 0, 0, range 10", D3DLIGHT_PARALLELPOINT, 1, 0, 0, 10, 0, 0, 0, 0},
                       {"spot, 60 to 100 degrees, falloff 1", D3DLIGHT_SPOT, 1, 0, 0, 10, 1, deg60, deg100, 0},
                       {"spot, 60 to 100 degrees, falloff 2", D3DLIGHT_SPOT, 1, 0, 0, 10, 2, deg60, deg100, 0}};
        for (int two = 0; two < 2; two++) {
            P("    A light of 1 0.5 0.25 given as D3DLIGHT%s (material diffuse 0.5 0.75 1, ambient 1 0.5 0.25):\n", two ? "2" : "");
            for (const auto& c : kLights) {
                D3DLIGHT2 l = {};
                l.dwSize = two ? sizeof(D3DLIGHT2) : sizeof(D3DLIGHT);
                l.dltType = c.type;
                l.dcvColor.r = 1.0f, l.dcvColor.g = 0.5f, l.dcvColor.b = 0.25f, l.dcvColor.a = 1.0f;
                l.dvPosition.z = -1.5f;
                l.dvDirection.x = c.type == D3DLIGHT_DIRECTIONAL ? 0.6f : 0.0f;
                l.dvDirection.z = c.type == D3DLIGHT_DIRECTIONAL ? 0.8f : 1.0f;
                l.dvRange = c.range, l.dvFalloff = c.falloff;
                l.dvAttenuation0 = c.a0, l.dvAttenuation1 = c.a1, l.dvAttenuation2 = c.a2;
                l.dvTheta = c.theta, l.dvPhi = c.phi;
                l.dwFlags = D3DLIGHT_ACTIVE;
                const HRESULT set = c.type ? o.light->SetLight(reinterpret_cast<D3DLIGHT*>(&l)) : 0;
                if (c.type) o.vp->AddLight(o.light);
                o.dev->SetLightState(D3DLIGHTSTATE_AMBIENT, c.ambient);
                P("      %-48s 0x%08lx", c.name, set);
                pixel(D3DVT_VERTEX, quad);
                if (c.type) o.vp->DeleteLight(o.light);
            }
        }
        o.dev->SetLightState(D3DLIGHTSTATE_MATERIAL, 0);
        P("    %-50s           ", "No material (D3DLIGHTSTATE_MATERIAL 0)");
        pixel(D3DVT_VERTEX, quad);
        // Table fog on unlit vertices, by depth and through a perspective projection.
        o.dev->SetRenderState(D3DRENDERSTATE_FOGENABLE, TRUE);
        o.dev->SetRenderState(D3DRENDERSTATE_FOGCOLOR, 0xFF0000);
        static const char* const kModes[] = {"", "EXP", "EXP2", "LINEAR"};
        for (int p = 0; p < 2; p++)
            for (DWORD mode = D3DFOG_EXP; mode <= D3DFOG_LINEAR; mode++) {
                o.dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, p ? &persp : &id);
                o.dev->SetRenderState(D3DRENDERSTATE_FOGTABLEMODE, mode);
                o.dev->SetRenderState(D3DRENDERSTATE_FOGTABLESTART, Bits(p ? 1.0f : 0.0f));
                o.dev->SetRenderState(D3DRENDERSTATE_FOGTABLEEND, Bits(p ? 3.0f : 1.0f));
                o.dev->SetRenderState(D3DRENDERSTATE_FOGTABLEDENSITY, Bits(p ? 0.5f : 1.0f));
                D3DLVERTEX q[4];
                memset(q, 0, sizeof(q));
                for (int i = 0; i < 4; i++) {
                    const float e = p ? 2.0f : 1.0f;
                    q[i].x = i & 1 ? e : -e, q[i].y = i & 2 ? -e : e, q[i].z = p ? 2.0f : 0.5f, q[i].color = 0xFFFFFFFF;
                }
                P("    Table fog %-7s %-34s                ", kModes[mode], p ? "perspective, z 2, from 1 to 3" : "z 0.5, from 0 to 1");
                pixel(D3DVT_LVERTEX, q);
            }
    }
    if (o.light) o.light->Release();
    if (o.mat) o.mat->Release();
    if (o.vp) o.vp->Release();
    o.dev->Release();
    o.rt->Release();
    o.d3d->Release();
}

static const DeviceKind kOldDevices[] = {{"RGB", &IID_IDirect3DRGBDevice, false},
                                         {"MMX", &IID_IDirect3DMMXDevice, false},
                                         {"Ramp", &IID_IDirect3DRampDevice, false},
                                         {"HAL", &IID_IDirect3DHALDevice, true}};

void OldLights() {
    P("\nDirect3D 2's lights and fog (SetLight, the draw, the pixel):\n");
    IDirectDraw* dd = nullptr;
    DirectDrawCreate(nullptr, &dd, nullptr);
    if (!dd) return;
    dd->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    for (const DeviceKind& k : kOldDevices) OldLightsOn(dd, k);
    dd->Release();
}

// ---------------------------------------------------------------- execute buffers

struct Buffer {
    BYTE* base;
    BYTE* p;
    void Put(const void* what, size_t n) {
        memcpy(p, what, n);
        p += n;
    }
    void Op(BYTE op, size_t size, WORD count) {
        const D3DINSTRUCTION i = {op, BYTE(size), count};
        Put(&i, sizeof(i));
    }
    void Vertices(DWORD flags, WORD start, DWORD count) {
        D3DPROCESSVERTICES v;
        memset(&v, 0, sizeof(v));
        v.dwFlags = flags, v.wStart = v.wDest = start, v.dwCount = count;
        Put(&v, sizeof(v));
    }
    void State(BYTE op, DWORD state, DWORD value) {
        const DWORD s[2] = {state, value};
        Op(op, sizeof(D3DSTATE), 1);
        Put(s, sizeof(s));
    }
    void Quad(WORD first) {
        Op(D3DOP_TRIANGLE, sizeof(D3DTRIANGLE), 2);
        for (WORD t = 0; t < 2; t++) {
            D3DTRIANGLE r;
            memset(&r, 0, sizeof(r));
            r.v1 = WORD(first + t), r.v2 = WORD(first + 1 + t), r.v3 = WORD(first + 2 + t);
            Put(&r, sizeof(r));
        }
    }
};

static void ExecuteOn(IDirectDraw* dd, IDirect3D* d3d, const DeviceKind& k) {
    IDirectDrawSurface* rt = nullptr;
    IDirect3DDevice* dev = nullptr;
    HRESULT hr = E_FAIL;
    for (const Rgb* f : kTargets) {
        hr = OldTarget(dd, k.hardware, f, &rt);
        if (SUCCEEDED(hr)) hr = rt->QueryInterface(*k.guid, reinterpret_cast<void**>(&dev));
        if (dev) {
            P("\n  %s device, a target of %s:\n", k.name, FormatName(f));
            break;
        }
        if (rt) rt->Release();
        rt = nullptr;
    }
    if (!dev) {
        P("\n  %s device: none (0x%08lx)\n", k.name, hr);
        return;
    }
    D3DDEVICEDESC hw = {}, sw = {};
    hw.dwSize = sw.dwSize = 172;  // (Direct3D 1's size)
    hr = dev->GetCaps(&hw, &sw);
    P("    GetCaps 0x%08lx: hardware flags 0x%lx, %lu bytes, %lu vertices; emulation flags 0x%lx, %lu bytes, %lu vertices\n", hr, hw.dwFlags,
      hw.dwMaxBufferSize, hw.dwMaxVertexCount, sw.dwFlags, sw.dwMaxBufferSize, sw.dwMaxVertexCount);
    static const DWORD kSizes[] = {0, 1024, 0x10000, 0x100000};
    for (DWORD size : kSizes) {
        D3DEXECUTEBUFFERDESC e = {};
        e.dwSize = sizeof(e);
        e.dwFlags = D3DDEB_BUFSIZE;
        e.dwBufferSize = size;
        IDirect3DExecuteBuffer* b = nullptr;
        hr = dev->CreateExecuteBuffer(&e, &b, nullptr);
        P("    CreateExecuteBuffer of %lu bytes: 0x%08lx (flags 0x%lx, caps 0x%lx, %lu bytes)", size, hr, e.dwFlags, e.dwCaps, e.dwBufferSize);
        if (b) {
            D3DEXECUTEBUFFERDESC l = {};
            l.dwSize = sizeof(l);
            hr = b->Lock(&l);
            // (MDK writes past its buffer where the emulation's dwMaxVertexCount is small: 40 KB on, still the process's?)
            P("; Lock 0x%08lx (flags 0x%lx, caps 0x%lx, %lu bytes)%s", hr, l.dwFlags, l.dwCaps, l.dwBufferSize,
              SUCCEEDED(hr) && l.lpData && IsBadWritePtr(static_cast<BYTE*>(l.lpData) + 0xA000, 4) ? ", 40 KB on not writable" : "");
            if (SUCCEEDED(hr)) b->Unlock();
            b->Release();
        }
        P("\n");
    }
    // The light flag: a quad of lit-looking D3DVERTEX (0 to 3) and one of D3DLVERTEX 0x4080C0 (4 to 7).
    IDirect3DViewport* vp = nullptr;
    IDirect3DMaterial* mat = nullptr;
    IDirect3DLight* light = nullptr;
    IDirect3DExecuteBuffer* eb = nullptr;
    D3DMATRIXHANDLE hx = 0;
    D3DMATERIALHANDLE hm = 0;
    D3DMATRIX id = Identity();
    D3DVIEWPORT vd = {};
    vd.dwSize = sizeof(vd);
    vd.dwWidth = vd.dwHeight = 64;
    vd.dvScaleX = vd.dvScaleY = 32.0f;
    vd.dvMaxX = vd.dvMaxY = vd.dvMaxZ = 1.0f;
    D3DMATERIAL m = {};
    m.dwSize = sizeof(m);
    m.diffuse.r = m.diffuse.g = m.diffuse.b = m.diffuse.a = 1.0f;
    m.dwRampSize = 16;
    D3DLIGHT l = {};
    l.dwSize = sizeof(l);
    l.dltType = D3DLIGHT_DIRECTIONAL;
    l.dcvColor.r = l.dcvColor.a = 1.0f;
    l.dvDirection.z = 1.0f;
    D3DEXECUTEBUFFERDESC e = {};
    e.dwSize = sizeof(e);
    e.dwFlags = D3DDEB_BUFSIZE;
    e.dwBufferSize = 4096;
    hr = d3d->CreateViewport(&vp, nullptr);
    if (SUCCEEDED(hr)) hr = dev->AddViewport(vp);
    if (SUCCEEDED(hr)) hr = vp->SetViewport(&vd);
    if (SUCCEEDED(hr)) hr = dev->CreateMatrix(&hx);
    if (SUCCEEDED(hr)) hr = dev->SetMatrix(hx, &id);
    if (SUCCEEDED(hr)) hr = d3d->CreateMaterial(&mat, nullptr);
    if (SUCCEEDED(hr)) hr = mat->SetMaterial(&m);
    if (SUCCEEDED(hr)) hr = mat->GetHandle(dev, &hm);
    if (SUCCEEDED(hr)) hr = d3d->CreateLight(&light, nullptr);
    if (SUCCEEDED(hr)) hr = light->SetLight(&l);
    if (SUCCEEDED(hr)) hr = vp->AddLight(light);
    if (SUCCEEDED(hr)) hr = dev->CreateExecuteBuffer(&e, &eb, nullptr);
    if (FAILED(hr)) P("    (no execute buffer to draw with: 0x%08lx)\n", hr);
    static const struct {
        const char* name;
        int first, second;  // what each PROCESSVERTICES is: 0 none, 1 TRANSFORMLIGHT of 0-3, 2 TRANSFORM of 4-7
        bool material, together;
    } kWays[] = {{"TRANSFORM alone", 2, 0, true, false},
                 {"TRANSFORMLIGHT, then TRANSFORM", 1, 2, true, false},
                 {"both in one PROCESSVERTICES", 1, 2, true, true},
                 {"TRANSFORM, then TRANSFORMLIGHT", 2, 1, true, false},
                 {"TRANSFORMLIGHT, then TRANSFORM, no material", 1, 2, false, false}};
    if (SUCCEEDED(hr)) P("    A red light; unlit vertices of 4080c0 on the right, lit ones on the left (Execute, left, right, status, extents):\n");
    for (const auto& w : kWays) {
        if (FAILED(hr)) break;
        D3DEXECUTEBUFFERDESC lock = {};
        lock.dwSize = sizeof(lock);
        if (FAILED(eb->Lock(&lock))) break;
        memset(lock.lpData, 0, 4096);
        Buffer b = {static_cast<BYTE*>(lock.lpData), static_cast<BYTE*>(lock.lpData)};
        for (int i = 0; i < 8; i++) {
            const bool lit = i < 4;
            const float x0 = lit ? -1.0f : 0.0f;
            const float x = i & 1 ? x0 + 1.0f : x0, y = i & 2 ? -1.0f : 1.0f;
            if (lit) {
                D3DVERTEX v;
                memset(&v, 0, sizeof(v));
                v.x = x, v.y = y, v.z = 0.5f, v.nz = -1.0f;
                b.Put(&v, sizeof(v));
            } else {
                D3DLVERTEX v;
                memset(&v, 0, sizeof(v));
                v.x = x, v.y = y, v.z = 0.5f, v.color = 0xFF4080C0;
                b.Put(&v, sizeof(v));
            }
        }
        const DWORD start = DWORD(b.p - b.base);
        b.State(D3DOP_STATETRANSFORM, D3DTRANSFORMSTATE_WORLD, hx);
        b.State(D3DOP_STATETRANSFORM, D3DTRANSFORMSTATE_VIEW, hx);
        b.State(D3DOP_STATETRANSFORM, D3DTRANSFORMSTATE_PROJECTION, hx);
        b.State(D3DOP_STATELIGHT, D3DLIGHTSTATE_MATERIAL, w.material ? hm : 0);
        b.State(D3DOP_STATELIGHT, D3DLIGHTSTATE_AMBIENT, 0);
        b.State(D3DOP_STATERENDER, D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        b.State(D3DOP_STATERENDER, D3DRENDERSTATE_ZENABLE, FALSE);
        b.State(D3DOP_STATERENDER, D3DRENDERSTATE_DITHERENABLE, FALSE);
        const auto vertices = [&](int what) {
            b.Vertices(what == 1 ? D3DPROCESSVERTICES_TRANSFORMLIGHT : D3DPROCESSVERTICES_TRANSFORM, what == 1 ? 0 : 4, 4);
        };
        b.Op(D3DOP_PROCESSVERTICES, sizeof(D3DPROCESSVERTICES), w.together ? 2 : 1);
        vertices(w.first);
        if (w.second) {
            if (!w.together) b.Op(D3DOP_PROCESSVERTICES, sizeof(D3DPROCESSVERTICES), 1);
            vertices(w.second);
        }
        if (w.first == 1 || w.second == 1) b.Quad(0);
        b.Quad(4);
        b.Op(D3DOP_EXIT, 0, 0);
        const DWORD end = DWORD(b.p - b.base);
        eb->Unlock();
        D3DEXECUTEDATA x = {};
        x.dwSize = sizeof(x);
        x.dwVertexCount = 8;
        x.dwInstructionOffset = start;
        x.dwInstructionLength = end - start;
        eb->SetExecuteData(&x);
        D3DRECT all;
        all.x1 = all.y1 = 0, all.x2 = all.y2 = 64;
        vp->Clear(1, &all, D3DCLEAR_TARGET);
        HRESULT r = dev->BeginScene();
        if (SUCCEEDED(r)) r = dev->Execute(eb, vp, D3DEXECUTE_CLIPPED);
        dev->EndScene();
        D3DEXECUTEDATA after = {};
        after.dwSize = sizeof(after);
        eb->GetExecuteData(&after);
        g_picture.Read<IDirectDrawSurface, DDSURFACEDESC>(rt, 64);
        P("      %-46s 0x%08lx  %06lx %06lx  0x%lx %ld,%ld-%ld,%ld\n", w.name, r, g_picture.At(16, 32) & 0xFFFFFF,
          g_picture.At(48, 32) & 0xFFFFFF, after.dsStatus.dwStatus, after.dsStatus.drExtent.x1, after.dsStatus.drExtent.y1,
          after.dsStatus.drExtent.x2, after.dsStatus.drExtent.y2);
    }
    if (eb) eb->Release();
    if (light) light->Release();
    if (mat) mat->Release();
    if (hx) dev->DeleteMatrix(hx);
    if (vp) vp->Release();
    dev->Release();
    rt->Release();
}

void ExecuteBuffers() {
    P("\nExecute buffers (Direct3D 1):\n");
    IDirectDraw* dd = nullptr;
    IDirect3D* d3d = nullptr;
    DirectDrawCreate(nullptr, &dd, nullptr);
    if (!dd) return;
    dd->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    dd->QueryInterface(IID_IDirect3D, reinterpret_cast<void**>(&d3d));
    for (const DeviceKind& k : kOldDevices)
        if (d3d) ExecuteOn(dd, d3d, k);
    if (d3d) d3d->Release();
    dd->Release();
}

// ---------------------------------------------------------------- extents

// A quad from (x0, x0) to (x1, x1) of the 64x64 viewport, for each kind of vertex.
static float Clip(float screen) { return (screen - 32.0f) / 32.0f; }
static void LitQuad(D3DLVERTEX* v, float x0, float x1) {
    memset(v, 0, 4 * sizeof(*v));
    for (int i = 0; i < 4; i++)
        v[i].x = Clip(i & 1 ? x1 : x0), v[i].y = -Clip(i & 2 ? x1 : x0), v[i].z = 0.5f, v[i].color = 0xFFFFFFFF;
}
static void TlQuad(D3DTLVERTEX* v, float x0, float x1) {
    memset(v, 0, 4 * sizeof(*v));
    for (int i = 0; i < 4; i++) v[i].sx = i & 1 ? x1 : x0, v[i].sy = i & 2 ? x1 : x0, v[i].sz = 0.5f, v[i].rhw = 1.0f, v[i].color = 0xFFFFFFFF;
}

static void ExecuteExtents(IDirect3DDevice* dev, IDirect3DViewport* vp) {
    D3DEXECUTEBUFFERDESC e = {};
    e.dwSize = sizeof(e);
    e.dwFlags = D3DDEB_BUFSIZE;
    e.dwBufferSize = 4096;
    IDirect3DExecuteBuffer* eb = nullptr;
    HRESULT hr = dev->CreateExecuteBuffer(&e, &eb, nullptr);
    if (!eb) {
        P("    (no execute buffer: 0x%08lx)\n", hr);
        return;
    }
    static const struct {
        const char* name;
        bool reset;  // SETSTATUS first: extents 2048, 2048, 0, 0, or 10, 10, 50, 50 with `given`
        bool given;
        int vertices;    // PROCESSVERTICES done so many times
        bool copy, draw;
        float x0, x1;
    } kWays[] = {{"SETSTATUS, a quad 20-40", true, false, 1, false, false, 20, 40},
                 {"no SETSTATUS, the same again", false, false, 1, false, false, 20, 40},
                 {"SETSTATUS, the quad processed twice", true, false, 2, false, false, 20, 40},
                 {"SETSTATUS, a quad 20.25-40.25", true, false, 1, false, false, 20.25f, 40.25f},
                 {"SETSTATUS, a quad 20.75-40.75", true, false, 1, false, false, 20.75f, 40.75f},
                 {"SETSTATUS of 10,10-50,50, no vertices", true, true, 0, false, false, 20, 40},
                 {"no SETSTATUS, no vertices", false, false, 0, false, false, 20, 40},
                 {"SETSTATUS, the quad 20-40 drawn", true, false, 1, false, true, 20, 40},
                 {"SETSTATUS, a quad 20-90 drawn", true, false, 1, false, true, 20, 90},
                 {"SETSTATUS, 20-40 copied (TLVERTEX)", true, false, 1, true, false, 20, 40},
                 {"SETSTATUS, 20.75-40.75 copied and drawn", true, false, 1, true, true, 20.75f, 40.75f}};
    P("    Execute buffers' extents (Execute, dsStatus):\n");
    for (const auto& w : kWays) {
        D3DEXECUTEBUFFERDESC lock = {};
        lock.dwSize = sizeof(lock);
        if (FAILED(eb->Lock(&lock))) break;
        memset(lock.lpData, 0, 4096);
        Buffer b = {static_cast<BYTE*>(lock.lpData), static_cast<BYTE*>(lock.lpData)};
        D3DLVERTEX lit[4];
        D3DTLVERTEX tl[4];
        LitQuad(lit, w.x0, w.x1);
        TlQuad(tl, w.x0, w.x1);
        b.Put(w.copy ? static_cast<const void*>(tl) : lit, sizeof(lit));
        const DWORD start = DWORD(b.p - b.base);
        if (w.reset) {
            D3DSTATUS st = {D3DSETSTATUS_ALL, 0, {}};
            st.drExtent.x1 = st.drExtent.y1 = w.given ? 10 : 2048;
            st.drExtent.x2 = st.drExtent.y2 = w.given ? 50 : 0;
            b.Op(D3DOP_SETSTATUS, sizeof(st), 1);
            b.Put(&st, sizeof(st));
        }
        b.State(D3DOP_STATERENDER, D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        b.State(D3DOP_STATERENDER, D3DRENDERSTATE_ZENABLE, FALSE);
        for (int i = 0; i < w.vertices; i++) {
            b.Op(D3DOP_PROCESSVERTICES, sizeof(D3DPROCESSVERTICES), 1);
            b.Vertices(w.copy ? D3DPROCESSVERTICES_COPY : D3DPROCESSVERTICES_TRANSFORM, 0, 4);
        }
        if (w.draw) b.Quad(0);
        b.Op(D3DOP_EXIT, 0, 0);
        D3DEXECUTEDATA x = {};
        x.dwSize = sizeof(x);
        x.dwVertexCount = 4;
        x.dwInstructionOffset = start;
        x.dwInstructionLength = DWORD(b.p - b.base) - start;
        eb->Unlock();
        eb->SetExecuteData(&x);
        hr = dev->BeginScene();
        if (SUCCEEDED(hr)) hr = dev->Execute(eb, vp, D3DEXECUTE_CLIPPED);
        dev->EndScene();
        D3DEXECUTEDATA after = {};
        after.dwSize = sizeof(after);
        eb->GetExecuteData(&after);
        const D3DRECT& r = after.dsStatus.drExtent;
        P("      %-44s 0x%08lx  0x%lx %ld,%ld-%ld,%ld\n", w.name, hr, after.dsStatus.dwStatus, r.x1, r.y1, r.x2, r.y2);
    }
    eb->Release();
}

static void PrintClip(const char* name, HRESULT hr, const D3DCLIPSTATUS& c) {
    P("      %-44s 0x%08lx  0x%lx %g,%g-%g,%g\n", name, hr, c.dwStatus, double(c.minx), double(c.miny), double(c.maxx), double(c.maxy));
}

static void DrawExtents2(IDirect3DDevice2* dev) {
    P("    Direct3D 2's GetClipStatus after SetClipStatus (0; 2048,2048-0,0) and draws:\n");
    D3DLVERTEX lit[4];
    D3DTLVERTEX tl[4];
    const auto set = [&] {
        D3DCLIPSTATUS c = {};
        c.dwFlags = D3DCLIPSTATUS_STATUS | D3DCLIPSTATUS_EXTENTS2;
        c.minx = c.miny = 2048.0f;
        dev->SetClipStatus(&c);
    };
    const auto draw = [&](const char* name, D3DVERTEXTYPE type, void* v, DWORD flags) {
        HRESULT hr = dev->BeginScene();
        if (SUCCEEDED(hr)) hr = dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, type, v, 4, flags);
        dev->EndScene();
        D3DCLIPSTATUS c = {};
        dev->GetClipStatus(&c);
        PrintClip(name, hr, c);
    };
    LitQuad(lit, 20, 40);
    TlQuad(tl, 20, 40);
    set(), draw("LVERTEX 20-40", D3DVT_LVERTEX, lit, 0);
    draw("the same again", D3DVT_LVERTEX, lit, 0);
    set(), draw("LVERTEX 20-40, D3DDP_DONOTCLIP", D3DVT_LVERTEX, lit, D3DDP_DONOTCLIP);
    set(), draw("LVERTEX 20-40, D3DDP_DONOTUPDATEEXTENTS", D3DVT_LVERTEX, lit, D3DDP_DONOTUPDATEEXTENTS);
    set(), draw("TLVERTEX 20-40", D3DVT_TLVERTEX, tl, 0);
    LitQuad(lit, 20, 90);
    TlQuad(tl, 20, 90);
    set(), draw("LVERTEX 20-90", D3DVT_LVERTEX, lit, 0);
    set(), draw("TLVERTEX 20-90", D3DVT_TLVERTEX, tl, 0);
}

static void TransformExtents(IDirect3DViewport* vp) {
    P("    TransformVertices of a quad 20-40 (drExtent 2048,2048-0,0 before):\n");
    for (DWORD flags : {D3DTRANSFORM_CLIPPED, D3DTRANSFORM_UNCLIPPED}) {
        D3DLVERTEX in[4];
        D3DTLVERTEX out[4] = {};
        D3DHVERTEX h[4] = {};
        LitQuad(in, 20, 40);
        D3DTRANSFORMDATA d = {};
        d.dwSize = sizeof(d);
        d.lpIn = in, d.dwInSize = sizeof(in[0]);
        d.lpOut = out, d.dwOutSize = sizeof(out[0]);
        d.lpHOut = h;
        d.drExtent.x1 = d.drExtent.y1 = 2048;
        DWORD off = 0;
        const HRESULT hr = vp->TransformVertices(4, &d, flags, &off);
        P("      %-44s 0x%08lx  %ld,%ld-%ld,%ld\n", flags == D3DTRANSFORM_CLIPPED ? "clipped" : "unclipped", hr, d.drExtent.x1,
          d.drExtent.y1, d.drExtent.x2, d.drExtent.y2);
    }
}

static void DrawExtents7(IDirectDraw7* dd) {
    IDirect3D7* d3d = nullptr;
    dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
    for (const DeviceKind& k : kDevices7) {
        Scene s = {};
        if (!d3d || !Open(dd, d3d, k, 64, false, &s)) continue;
        D3DMATRIX id = Identity();
        for (D3DTRANSFORMSTATETYPE t : {D3DTRANSFORMSTATE_WORLD, D3DTRANSFORMSTATE_VIEW, D3DTRANSFORMSTATE_PROJECTION}) s.dev->SetTransform(t, &id);
        s.Rs(D3DRENDERSTATE_EXTENTS, TRUE);
        P("    GetClipStatus with D3DRENDERSTATE_EXTENTS, after SetClipStatus (0; 2048,2048-0,0) and draws:\n");
        const auto draw = [&](const char* name, bool set, DWORD fvf, void* v) {
            D3DCLIPSTATUS c = {};
            c.dwFlags = D3DCLIPSTATUS_STATUS | D3DCLIPSTATUS_EXTENTS2;
            c.minx = c.miny = 2048.0f;
            if (set) s.dev->SetClipStatus(&c);
            s.dev->BeginScene();
            const HRESULT hr = s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, fvf, v, 4, 0);
            s.dev->EndScene();
            memset(&c, 0, sizeof(c));
            s.dev->GetClipStatus(&c);
            PrintClip(name, hr, c);
        };
        D3DLVERTEX lit[4];
        D3DTLVERTEX tl[4];
        LitQuad(lit, 20, 40);
        TlQuad(tl, 20, 40);
        draw("untransformed 20-40", true, D3DFVF_LVERTEX, lit);
        draw("the same again", false, D3DFVF_LVERTEX, lit);
        draw("transformed 20-40", true, D3DFVF_TLVERTEX, tl);
        LitQuad(lit, 20, 90);
        TlQuad(tl, 20, 90);
        draw("untransformed 20-90", true, D3DFVF_LVERTEX, lit);
        draw("transformed 20-90", true, D3DFVF_TLVERTEX, tl);
        Close(&s);
    }
    if (d3d) d3d->Release();
}

static void OldExtentsOn(IDirectDraw* dd, IDirect3D* d3d, IDirect3D2* d3d2, const DeviceKind& k) {
    IDirectDrawSurface* rt = nullptr;
    IDirect3DDevice2* dev2 = nullptr;
    HRESULT hr = E_FAIL;
    for (const Rgb* f : kTargets) {
        hr = OldTarget(dd, k.hardware, f, &rt);
        if (SUCCEEDED(hr)) hr = d3d2->CreateDevice(*k.guid, rt, &dev2);
        if (dev2) {
            P("\n  %s device, a target of %s:\n", k.name, FormatName(f));
            break;
        }
        if (rt) rt->Release();
        rt = nullptr;
    }
    if (!dev2) {
        P("\n  %s device: none (0x%08lx)\n", k.name, hr);
        return;
    }
    IDirect3DDevice* dev = nullptr;
    IDirect3DViewport2* vp2 = nullptr;
    IDirect3DViewport* vp = nullptr;
    D3DVIEWPORT vd = {};
    vd.dwSize = sizeof(vd);
    vd.dwWidth = vd.dwHeight = 64;
    vd.dvScaleX = vd.dvScaleY = 32.0f;
    vd.dvMaxX = vd.dvMaxY = vd.dvMaxZ = 1.0f;
    hr = d3d->CreateViewport(&vp, nullptr);
    if (SUCCEEDED(hr)) hr = vp->QueryInterface(IID_IDirect3DViewport2, reinterpret_cast<void**>(&vp2));
    if (SUCCEEDED(hr)) hr = dev2->AddViewport(vp2);
    if (SUCCEEDED(hr)) hr = vp->SetViewport(&vd);
    if (SUCCEEDED(hr)) hr = dev2->SetCurrentViewport(vp2);
    if (SUCCEEDED(hr)) hr = dev2->QueryInterface(IID_IDirect3DDevice, reinterpret_cast<void**>(&dev));
    if (SUCCEEDED(hr)) {
        dev2->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
        dev2->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        TransformExtents(vp);
        DrawExtents2(dev2);
        ExecuteExtents(dev, vp);
    } else {
        P("    (no viewport: 0x%08lx)\n", hr);
    }
    if (dev) dev->Release();
    if (vp2) vp2->Release();
    if (vp) vp->Release();
    dev2->Release();
    rt->Release();
}

void Extents() {
    P("\nExtents and clip status:\n");
    IDirectDraw* dd = nullptr;
    IDirect3D* d3d = nullptr;
    IDirect3D2* d3d2 = nullptr;
    DirectDrawCreate(nullptr, &dd, nullptr);
    if (dd) {
        dd->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
        dd->QueryInterface(IID_IDirect3D, reinterpret_cast<void**>(&d3d));
        dd->QueryInterface(IID_IDirect3D2, reinterpret_cast<void**>(&d3d2));
        for (const DeviceKind& k : kOldDevices)
            if (d3d && d3d2) OldExtentsOn(dd, d3d, d3d2, k);
        if (d3d2) d3d2->Release();
        if (d3d) d3d->Release();
        dd->Release();
    }
    if (IDirectDraw7* dd7 = NewDD7()) {
        dd7->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
        DrawExtents7(dd7);
        dd7->Release();
    }
}
