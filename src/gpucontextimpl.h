// The Direct3D 7 drawing context (GpuContext::Impl): gpucontext.cpp its states, targets and
// textures, gpudraw.cpp its draws, gpupsctx.cpp its pixel shaders, gpulit.cpp its vertex shaders.
// Private to those files.
#pragma once
#include "gpures.h"

#include "gpu.h"
#include "gpups.h"
#include "gpushadercache.h"

#include <d3d9.h>

#include <cstring>
#include <unordered_map>
#include <vector>

namespace dd2d9 {

struct DrawFacts;  // gpudraw.cpp
struct TlFixes;

// Where each texture coordinate set of a vertex format sits in the vertex (as Decl lays it out).
struct TexSets {
    DWORD count;
    UINT offset[8] = {};
    uint8_t floats[8] = {};
    explicit TexSets(DWORD fvf);
};

struct GpuContext::Impl final : Gpu::Owner {
    Gpu& gpu;
    IDirect3DDevice9* dev = nullptr;  // valid between Begin and the end of the call
    unsigned generation = 0;
    Surface* rt = nullptr;
    Surface* z = nullptr;
    IDirect3DSurface9* boundRt = nullptr;  // what D3D9 has (compared only)
    IDirect3DSurface9* boundZ = nullptr;
    bool rebind = true;  // what D3D9 has bound is unknown (new device, or another context's)
    // antialias2d=off: this draw is 2D (Draw: screen-aligned, the depth test passing
    // always): drawn into the resolved, single-sampled image, not the multisampled one.
    bool flat2d = false;
    bool software = false;  // a software device's context (SetSoftware)
    Surface* tex[8] = {};
    bool colorKey = false;
    // Each stage's mip filter as the game set it, and as D3D9 has it: mipmaps=on turns it on
    // (linear) for textures whose levels the GPU made while the game asks for none.
    DWORD mipFilter[8] = {};
    DWORD mipFilterSet[8] = {};
    // anisotropy=N: each stage's minification filter and anisotropy as the game set them, and
    // as D3D9 has them (linear minification becomes anisotropic). D3D9's defaults: point, 1.
    DWORD minFilter[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    DWORD minFilterSet[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    DWORD magFilter[8] = {1, 1, 1, 1, 1, 1, 1, 1};  // texfilter=linear (D3D9's default: point)
    DWORD magFilterSet[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    DWORD maxAniso[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    // Each stage's MAXMIPLEVEL as the game set it, and as D3D9 has it (a hardware device: at
    // least the level SetLOD named, as Windows' drivers).
    DWORD maxLevel[8] = {};
    DWORD maxLevelSet[8] = {};
    // antialiasing: each stage's addressing as the game set it and as D3D9 has it, its
    // texture coordinate set, and whether its texture is a cut-out (see ClampCutouts).
    DWORD addr[8][2] = {{1, 1}, {1, 1}, {1, 1}, {1, 1}, {1, 1}, {1, 1}, {1, 1}, {1, 1}};
    DWORD addrSet[8][2] = {{1, 1}, {1, 1}, {1, 1}, {1, 1}, {1, 1}, {1, 1}, {1, 1}, {1, 1}};
    DWORD tci[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    // Texture stage states as last set through this context (gpups: the shader's key).
    DWORD tss[8][33] = {};
    uint8_t wraps = 0;      // the coordinate sets whose WRAPn has a direction on, a bit each
    uint8_t projected = 0;  // the stages whose TEXTURETRANSFORMFLAGS have PROJECTED, a bit each

    // gpups (gpups.cpp): the shaders made, by key; what D3D9 has bound and the constants sent
    // (for `dev` while g_deviceStateEpoch holds); FOGENABLE and ALPHATESTENABLE sent off for the
    // shader's own fog and alpha test.
    ShaderCache<PsKey, IDirect3DPixelShader9> psCache;
    IDirect3DPixelShader9* psBound = nullptr;
    LONG psEpoch = -1;
    float psConst[32][4] = {};
    bool psConstKnown = false;
    bool fogOffSent = false, testOffSent = false;
    bool psFailedLogged = false;
    // What UsePs last worked from: unchanged (no state it reads set since, psSerial; the same
    // textures, vertex shader and fog projection), its answer stands without a look at the
    // state. psSerial moves with each texture stage state and the render states it reads.
    unsigned psSerial = 1, psSerialSeen = 0;
    uint8_t psTexSeen[8] = {};  // each stage's texture's kind (PsKey::Stage::texType's, 2 for any bound)
    bool psOurVsSeen = false, psDepthSeen = false, psOwnSeen = false;
    DWORD psTlFvfSeen = 0;
    int psFogWSeen = -2;
    IDirect3DPixelShader9* psLast = nullptr;
    bool psLastFog = false, psLastTest = false;
    // Binds the shader for the state now (or none: gpups=off, past ps_2_0's limits), its
    // constants; `ourVs` dd2d9's vertex shader draws (texture coordinates as TCI names them,
    // t7 free for the depth where `depthT7`). Returns whether the shader does table fog (the
    // vertex shader is then to write t7).
    // ownCoords: stage s's coordinates in t#s; tlFvf: transformed vertices' format (0: untransformed).
    bool UsePs(bool ourVs, bool depthT7, bool ownCoords = false, DWORD tlFvf = 0);
    bool AlphaCompared() const;
    // UsePs's steps, in its order.
    bool PsStages(const uint8_t (&kinds)[8], bool ourVs, bool ownCoords, DWORD tlFvf, PsKey* key,
                  bool (&coordUsed)[8]) const;
    IDirect3DPixelShader9* PsFor(const PsKey& key);
    void SendPsConsts();
    void ReleasePs();
    // gpups' 8-bit textures (BindTextures): the stages drawn from indices and a palette,
    // their sizes; the palettes D3D9 has at samplers 8 + stage while palEpoch holds.
    bool texBound[8] = {};  // the stage has a texture (BindTextures)
    bool palStage[8] = {};
    UINT palW[8] = {}, palH[8] = {};
    bool palAllowed = true;  // (off: a converted copy, UsePs had no shader for it)
    IDirect3DTexture9* palBound[kMaxTexStages] = {};
    LONG palEpoch = -1;
    void BindPalette(DWORD stage, IDirect3DTexture9* palette);
    bool cutoutStage[8] = {};
    bool wEmulate = false;  // ZENABLE = D3DZB_USEW on a GPU without W buffering
    int nativeW = -1;       // the GPU's own W buffering: -1 not asked yet
    // Emulated W buffering where the game also draws untransformed vertices (wMixed, set by
    // the first such draw): a transformed vertex's depth is wDepthFar + wDepthPerRhw * rhw,
    // what the projection matrix gives an untransformed one at the same w (wProj: it is a
    // perspective projection; see SetTransform).
    bool wProj = false, wMixed = false;
    float wDepthFar = 1.0f, wDepthPerRhw = 0.0f;
    // The projection's near plane (wProj), and whether the game asked for W buffering itself
    // (D3DZB_USEW, not wbuffer=force): the near end of the W buffer for transformed vertices
    // (WDepthKind).
    float wNear = 0.0f;
    bool wAsked = false;
    DWORD rsMirror[256] = {};  // render states as last set through this context (drawtrace)
    bool zWrite = true;     // ZWRITEENABLE as the game set it; zWriteSet: as D3D9 has it
    bool zWriteSet = true;
    bool alphaBlend = false;  // ALPHABLENDENABLE
    float gameBias = 0.0f;  // the game's depth bias (ZBIAS); biasSet: as D3D9 has it
    float biasSet = 0.0f;
    float slopeSet = 0.0f;  // SLOPESCALEDEPTHBIAS as D3D9 has it (only the overlay slack sets it)
    // CLIPPING as the game set it, and as D3D9 has it (2: unknown): off for every draw of
    // transformed vertices (Draw).
    DWORD gameClipping = TRUE;
    DWORD clippingSet = 2;
    int fogWSet = -1;      // SetFogProjection's stand-in as D3D9 has it (1 w, 0 z, -1 unknown),
    LONG fogWEpoch = -1;   // while g_deviceStateEpoch holds this
    bool fogStandIn = false;  // it is there for Direct3D 7's transformed vertices (FixTransformed)
    DWORD maxAnisoSet[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    DWORD anisoLimit = 0;  // anisotropy= within what the GPU can (0: not known yet, or none)
    // The game's projection, sent changed at the next draw of untransformed vertices where
    // it has to be: alternatepixelcenter moves it half a pixel, and a viewport reaching past
    // the render target needs `fold` (both depend on the viewport).
    D3DMATRIX proj = {{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}};
    bool projDirty = g_config.pixelCenter;
    // The viewport as the game set it, kept as it is (Direct3D 7 keeps one larger than a
    // newer, smaller target, and doesn't check its Z range), and as D3D9 has it: within the
    // target and Z within [0, 1], which D3D9 demands (SendViewport).
    D3DVIEWPORT9 vp = {0, 0, 1, 1, 0.0f, 1.0f};
    D3DVIEWPORT9 vpSent = {0, 0, 1, 1, 0.0f, 1.0f};
    bool vpDirty = true;
    bool vpEmpty = false;  // the game's viewport wholly past the target: nothing drawn or cleared
    // What keeps the game's mapping with the viewport D3D9 has: clip x' = fold[0] x +
    // fold[1] w, clip y' = fold[2] y + fold[3] w. Identity unless the viewport was cut.
    float fold[4] = {1.0f, 0.0f, 1.0f, 0.0f};
    int k = 1;  // resolution=: the bound target's GpuSurf::k
    // What moves everything drawn, in pixels of the game's: alternatepixelcenter's half, up and
    // left; and drawn larger, half of a pixel of the larger image's. The edges of a rectangle on
    // whole pixels (a HUD, a menu) are then the larger pixels' edges, for multisampling too: it
    // covers the k x k of each pixel it covered, and samples a texture drawn 1:1 k times evenly
    // across each texel.
    float PixelShift() const { return (g_config.pixelCenter ? -0.5f : 0.0f) - (k > 1 ? 0.5f / float(k) : 0.0f); }
    std::unordered_map<DWORD, IDirect3DVertexDeclaration9*> decls;
    struct DeclSeen {
        DWORD fvf = 0xFFFFFFFF;
        IDirect3DVertexDeclaration9* decl = nullptr;
    } declSeen[2];  // Decl's last answers, without and with pos4 (most draws use the FVF of the one before)
    std::vector<uint8_t> scratch;
    std::vector<uint8_t> wrapped;  // WrapCoords' vertices
    IDirect3DIndexBuffer9* dynIb = nullptr;
    UINT ibCap = 0, ibPos = 0;

    explicit Impl(Gpu& g) : gpu(g) {
        for (DWORD s = 0; s < 8; s++) {  // D3D9's defaults
            tss[s][D3DTSS_COLOROP] = s ? D3DTOP_DISABLE : D3DTOP_MODULATE;
            tss[s][D3DTSS_ALPHAOP] = s ? D3DTOP_DISABLE : D3DTOP_SELECTARG1;
            tss[s][D3DTSS_COLORARG1] = tss[s][D3DTSS_ALPHAARG1] = D3DTA_TEXTURE;
            tss[s][D3DTSS_COLORARG2] = tss[s][D3DTSS_ALPHAARG2] = D3DTA_CURRENT;
            tss[s][D3DTSS_TEXCOORDINDEX] = s;
        }
        GpuGuard l(gpu);  // the presenter thread walks the owners with only the Gpu lock
        gpu.AddOwner(this);
    }
    ~Impl() {
        GpuGuard l(gpu);
        if (gpu.stateOwner == this) gpu.stateOwner = nullptr;
        ReleaseGpuResources();
        gpu.RemoveOwner(this);
    }
    void ReleaseGpuResources() override {
        for (auto& e : decls)
            if (e.second) e.second->Release();  // a failed one is cached as nullptr
        decls.clear();
        declSeen[0] = declSeen[1] = {};
        DeviceStateChanged();  // (a declaration Draw set may be gone)
        boundRt = boundZ = nullptr;
        if (litVs) litVs->Release();
        if (tlVs) tlVs->Release();
        litVs = tlVs = nullptr;
        litVsFailed = tlVsFailed = false;
        litVariants.Clear();
        planesSent = 0;
        if (dynIb) dynIb->Release();
        dynIb = nullptr;
        ibCap = ibPos = 0;
        ReleasePs();
    }

    // pos4: transformed vertices' position as POSITION (for tlVs).
    IDirect3DVertexDeclaration9* Decl(DWORD fvf, bool pos4 = false);
    bool BindTargets(bool overwriteColor, bool overwriteZ);
    void SetViewport9();  // vpSent, in the bound target's pixels (k)
    void SendViewport();  // vp as D3D9 takes it, for the bound target
    void SendFills(GpuSurf* zs);
    void BindTextures();
    // Its samplers' filters, for each stage.
    void PointFilters(DWORD i);
    void AskAnisoLimit();
    void SmoothFilters(DWORD i, bool hasTex);
    void StageFilters(DWORD i, const IDirect3DBaseTexture9* t);
    // WRAP0-7 (gpuwrap.cpp): the draw as a list whose texture coordinates go the shorter way across
    // the texture's edge. False: as it is (none on, or no primitive that does).
    bool WrapCoords(DrawCall* c);
    bool WrapCrosses(const DrawCall& c) const;
    bool WrapCrosses(const DrawCall& c, const DrawSeg* segs, UINT segCount) const;
    UINT WrappedAt(const DrawCall& c, UINT (&at)[16]) const;
    // The address modes ClampCutouts sets for these vertices (each stage's U and V).
    void CutoutAddr(DWORD fvf, const void* verts, UINT stride, UINT count, DWORD (&want)[8][2]) const;
    void ClampCutouts(DWORD fvf, const void* verts, UINT stride, UINT count);
    void SetAddr(const DWORD (&want)[8][2]);  // the sampler address modes, where they differ
    bool CoversTarget() const;
    // GpuContext::Draw's steps, in its order (gpudraw.cpp).
    void WDepthKind(DrawFacts& f);
    bool MayBeFlat2D(const DrawFacts& f) const;
    void WScaleOf(DrawFacts& f) const;
    bool SegsApartBound(const DrawFacts& f) const;
    bool CutoutsFor(const DrawFacts& f);
    void UseDecl(IDirect3DVertexDeclaration9* decl);  // set, unless it is the one set last (Gpu::lastDecl)
    bool OverlayPass(bool zEnabled) const;
    bool WritesDepth(bool zEnabled) const;
    void DepthStates(bool zEnabled);
    void SetClipping(DWORD clipping);  // D3DRS_CLIPPING, where it differs
    void SendProjection(float shift);
    void EndFogStandIn();  // the game's projection back where fogStandIn is no longer wanted
    bool FixTransformed(GpuContext& ctx, DrawFacts& f);
    void FixInShader(DrawFacts& f, const TlFixes& fix) const;
    void FixInCopy(DrawFacts& f, const TlFixes& fix);
    void TraceDraw(const DrawFacts& f) const;
    bool BindTlVs(const DrawFacts& f);
    void Drawn(bool zEnabled, bool flat, const RECT& flatRect);
    void ThickLines(GpuContext& ctx, const DrawCall& c);
    void IssueDraw(const DrawCall& c);
    // dd2d9's vertex shaders (gpulit.cpp), released with the device.
    IDirect3DVertexShader9* litVs = nullptr;
    IDirect3DVertexShader9* tlVs = nullptr;
    bool litVsFailed = false, tlVsFailed = false;  // (refused by this device: not asked for at every draw)
    ShaderCache<LitKey, IDirect3DVertexShader9> litVariants;  // (gpulitx.cpp)
    IDirect3DVertexShader9* LitVariant(const LitKey& key);  // null: can't be (kept so)
    // User clip planes: the game's (world space, for the fixed pipeline), and which of D3D9's
    // hold DrawLit's instead (clip space).
    float planes[6][4] = {};
    DWORD planesSent = 0;
    void GamePlanes();  // the game's again
    void SetVs(const DWORD* code, IDirect3DVertexShader9** vs, bool* refused = nullptr);
    // The vertex shader bound and its constants, set only where they differ from what this
    // device was last given (gpulit.cpp: only dd2d9's draws set them; QuadPass's passes put
    // the shader back; anything else that may change them moves g_deviceStateEpoch).
    void UseVs(IDirect3DVertexShader9* vs);
    void VsConstF(UINT start, const float* data, UINT count);
    void VsConstB(const BOOL* data);  // b0-b15
    void VsConstI0(const int* data);
    bool TlVs();  // tlVs made (false: it can't be)
    // Table fog's depth by D3D9's projection (SetFogProjection's stand-in, or the game's own
    // as SetTransform sent it): -1 no table fog, 0 z, 1 w (a perspective projection).
    // - z: some D3D9s take it from a vertex shader's output position before the division by
    //   w (Wine's, NVIDIA's), which is the screen's z only where w is 1;
    // - w: Wine's takes z for transformed vertices drawn without a shader, where Windows'
    //   and DXVK take w (Wine's d3d9 test_fog, todo there), so those go through tlVs.
    // - w also where the projection says z but the fog is past what z's 0 to 1 can give
    //   (FogPastZ): the game's fog is in w's units.
    int TableFogDepth() const {
        if (rsMirror[D3DRS_FOGENABLE] != TRUE || rsMirror[D3DRS_FOGTABLEMODE] == D3DFOG_NONE) return -1;
        if (fogWSet >= 0) return fogWSet;
        return ProjSaysW(&proj._11) || FogPastZ();
    }
    // A projection that's a perspective one (table fog from w by Direct3D's rule).
    static bool ProjSaysW(const float* m16) {
        return m16[3] != 0.0f || m16[7] != 0.0f || m16[11] != 0.0f || m16[15] != 1.0f;
    }
    // Logs, once for each fog mode, that fog's depth is w by FogPastZ where the projection
    // said z (gpucontext.cpp): the log shows when a game relies on it.
    void NoteFogPastZ();
    // drawtrace: the fog's values and table fog's depth, empty with fog off.
    struct FogText {
        char s[112];
    };
    FogText FogTrace() const;
    // Table fog that z, at most 1, can't give: linear fog whose start or end lies past 1, or
    // exponential fog so thin that z's farthest gives less than a tenth of it (density under
    // 0.1): fog in w's units, whatever the projection. Need for Speed: High Stakes draws
    // transformed vertices only, with an identity projection (z), and fogs the night's
    // distance with EXP table fog of density 0.005 (from w): from z (gpups, wined3d), the far
    // background was never fogged and shone at night (Need for Speed III the same), where
    // DXVK's fixed pipeline, which takes w for every draw, fogged it.
    bool FogPastZ() const {
        const DWORD mode = rsMirror[D3DRS_FOGTABLEMODE];
        float start, end, density;
        memcpy(&start, &rsMirror[D3DRS_FOGSTART], 4);
        memcpy(&end, &rsMirror[D3DRS_FOGEND], 4);
        memcpy(&density, &rsMirror[D3DRS_FOGDENSITY], 4);
        if (mode == D3DFOG_LINEAR) return start > 1.0f || end > 1.0f;
        return (mode == D3DFOG_EXP || mode == D3DFOG_EXP2) && density > 0.0f && density < 0.1f;
    }
};

}  // namespace dd2d9
