// gpups: the pixel shader a draw goes with (see gpups.cpp), from the context's state.
#include "gpucontextimpl.h"
#include "gpups.h"
#include "gputex.h"

#include <cstring>
#include <vector>

namespace dd2d9 {

namespace {

float F(DWORD d) {
    float f;
    memcpy(&f, &d, 4);
    return f;
}

void Rgba(DWORD argb, float* out) {
    out[0] = float((argb >> 16) & 0xFF) / 255.0f;
    out[1] = float((argb >> 8) & 0xFF) / 255.0f;
    out[2] = float(argb & 0xFF) / 255.0f;
    out[3] = float(argb >> 24) / 255.0f;
}

// An op reading TEXTURE through an argument it uses.
bool ReadsTexture(DWORD op, DWORD a1, DWORD a2) {
    if (op == D3DTOP_DISABLE) return false;
    if (op == D3DTOP_BLENDTEXTUREALPHA || op == D3DTOP_BLENDTEXTUREALPHAPM) return true;  // (its alpha)
    return ((a1 & D3DTA_SELECTMASK) == D3DTA_TEXTURE && op != D3DTOP_SELECTARG2) ||
           ((a2 & D3DTA_SELECTMASK) == D3DTA_TEXTURE && op != D3DTOP_SELECTARG1);
}

}  // namespace

void GpuContext::Impl::ReleasePs() {
    psCache.Clear();
    psBound = nullptr;
    psEpoch = -1;
    psConstKnown = false;
    psSerialSeen = 0;
    psLast = nullptr;
}

// The key's stages from the texture stage states, and the coordinates' registers they read;
// false where a stage needs the fixed pipeline.
bool GpuContext::Impl::PsStages(const uint8_t (&kinds)[8], bool ourVs, bool ownCoords, DWORD tlFvf, PsKey* key,
                                bool (&coordUsed)[8]) const {
    static const uint8_t kLast[4] = {0, 2, 3, 0};  // (D3DFVF_TEXCOORDSIZEn: 2, 3, 4, 1)
    DWORD s = 0;
    for (; s < 8 && tss[s][D3DTSS_COLOROP] != D3DTOP_DISABLE; s++) {
        PsKey::Stage& st = key->st[s];
        const DWORD* t = tss[s];
        const bool hasTex = kinds[s] != 0;
        DWORD cop = t[D3DTSS_COLOROP], ca1 = t[D3DTSS_COLORARG1], ca2 = t[D3DTSS_COLORARG2];
        DWORD aop = t[D3DTSS_ALPHAOP], aa1 = t[D3DTSS_ALPHAARG1], aa2 = t[D3DTSS_ALPHAARG2];
        // An op that reads a texture the stage hasn't: SELECTARG1 CURRENT (Wine and
        // Windows' drivers, Wine's tests).
        if (!hasTex && ReadsTexture(cop, ca1, ca2)) cop = D3DTOP_SELECTARG1, ca1 = D3DTA_CURRENT;
        if (!hasTex && ReadsTexture(aop, aa1, aa2)) aop = D3DTOP_SELECTARG1, aa1 = D3DTA_CURRENT;
        if (cop > D3DTOP_DOTPRODUCT3 || aop > D3DTOP_DOTPRODUCT3) break;  // (Direct3D 8's own: the fixed pipeline)
        st.colorOp = uint8_t(cop), st.colorArg1 = uint8_t(ca1), st.colorArg2 = uint8_t(ca2);
        st.alphaOp = uint8_t(aop), st.alphaArg1 = uint8_t(aa1), st.alphaArg2 = uint8_t(aa2);
        const bool premodulated = s && key->st[s - 1].colorOp == D3DTOP_PREMODULATE;  // (the stage before reads it)
        if (hasTex && (st.UsesTexture() || premodulated)) {
            st.texType = kinds[s];  // (Direct3D 7 has no volume textures)
            // The coordinates: dd2d9's vertex shaders as TEXCOORDINDEX names them (a
            // variant of lit.vsa: each stage its own); the fixed pipeline's into the stage's own t#.
            st.coord = uint8_t(ourVs && !ownCoords ? (t[D3DTSS_TEXCOORDINDEX] & 7) : s);
            if (palStage[s]) {  // the game's filtering (texfilter=linear's too, as BindTextures would)
                const auto smooth = [](DWORD f) { return f == D3DTEXF_LINEAR || f == D3DTEXF_ANISOTROPIC; };
                const bool linear = smooth(minFilter[s]) || smooth(magFilter[s]) || (g_config.texLinear && !cutoutStage[s]);
                st.pal = linear ? 2 : 1;
            }
            // PROJECTED: by the coordinate the count names; transformed vertices' by the last of
            // three or four of their own, whatever the count (Windows 11's driver).
            const DWORD tt = t[D3DTSS_TEXTURETRANSFORMFLAGS], count = tt & 0xFF;
            if (tt & D3DTTFF_PROJECTED) {
                const DWORD set = t[D3DTSS_TEXCOORDINDEX] & 7;
                if (tlFvf) st.projected = set < ((tlFvf >> 8) & 0xF) ? kLast[(tlFvf >> (16 + 2 * set)) & 3] : uint8_t(0);
                else if (count >= 2 && count <= 4) st.projected = uint8_t(count - 1);
            }
            coordUsed[st.coord] = true;
        }
    }
    key->stages = uint8_t(s);
    // (Ops past Direct3D 7's: the fixed pipeline, s short of the first DISABLE.)
    return s == 8 || tss[s][D3DTSS_COLOROP] == D3DTOP_DISABLE;
}

// An alpha test whose answer hangs on alphas a step apart (against 0, or without a comparison,
// it doesn't: the colour key's is GREATER 0).
bool GpuContext::Impl::AlphaCompared() const {
    const DWORD func = rsMirror[D3DRS_ALPHAFUNC];
    return rsMirror[D3DRS_ALPHATESTENABLE] == TRUE && (rsMirror[D3DRS_ALPHAREF] & 0xFF) && func > D3DCMP_NEVER && func < D3DCMP_ALWAYS;
}

// The shader of a key: the one made before, or made now (null: it can't be, kept so).
IDirect3DPixelShader9* GpuContext::Impl::PsFor(const PsKey& key) {
    if (IDirect3DPixelShader9* const* const known = psCache.Find(key)) return *known;
    std::vector<DWORD> code;
    IDirect3DPixelShader9* made = nullptr;
    if (!BuildPs(key, &code) || FAILED(dev->CreatePixelShader(code.data(), &made))) made = nullptr;
    if (!made && !psFailedLogged) {
        psFailedLogged = true;
        DD2D9_LOG("Direct3D: a pixel shader for %u stages (gpups) %s: those draws by the fixed pipeline",
                  unsigned(key.stages), code.empty() ? "is past ps_2_0's limits" : "was refused");
    }
    if (psCache.Empty()) DD2D9_LOG("Direct3D: the texture stages drawn by pixel shaders dd2d9 makes (gpups)");
    return psCache.Add(key, made);
}

// The shaders' constants from the state now, sent where they differ from what D3D9 has.
void GpuContext::Impl::SendPsConsts() {
    // c0 TFACTOR, c1 fog colour, c2 fog, c6 + s and c14 + s the bump matrices, c22 + s
    // and c27 + s an 8-bit texture's size
    float c[32][4] = {};
    Rgba(rsMirror[D3DRS_TEXTUREFACTOR], c[0]);
    Rgba(rsMirror[D3DRS_FOGCOLOR], c[1]);
    const float start = F(rsMirror[D3DRS_FOGSTART]), end = F(rsMirror[D3DRS_FOGEND]);
    c[2][0] = start;
    c[2][1] = end;
    // (start = end: a step at it, no fog before, all fog past)
    c[2][2] = end != start ? 1.0f / (end - start) : 1e30f;
    c[2][3] = F(rsMirror[D3DRS_FOGDENSITY]);
    for (DWORD b = 0; b < 8; b++) {
        c[6 + b][0] = F(tss[b][D3DTSS_BUMPENVMAT00]);
        c[6 + b][1] = F(tss[b][D3DTSS_BUMPENVMAT01]);
        c[14 + b][0] = F(tss[b][D3DTSS_BUMPENVMAT10]);
        c[14 + b][1] = F(tss[b][D3DTSS_BUMPENVMAT11]);
        c[14 + b][2] = F(tss[b][D3DTSS_BUMPENVLSCALE]);
        c[14 + b][3] = F(tss[b][D3DTSS_BUMPENVLOFFSET]);
    }
    c[6][2] = 255.0f, c[6][3] = -float(rsMirror[D3DRS_ALPHAREF] & 0xFF);  // (the alpha test's)
    for (DWORD i = 0; i < kMaxTexStages; i++)
        if (palStage[i] && palW[i] && palH[i]) {
            c[22 + i][0] = float(palW[i]), c[22 + i][1] = float(palH[i]);
            c[27 + i][0] = 1.0f / float(palW[i]), c[27 + i][1] = 1.0f / float(palH[i]);
        }
    if (!psConstKnown || memcmp(c, psConst, sizeof c)) {
        dev->SetPixelShaderConstantF(0, &c[0][0], 32);
        memcpy(psConst, c, sizeof c);
        psConstKnown = true;
    }
}

bool GpuContext::Impl::UsePs(bool ourVs, bool depthT7, bool ownCoords, DWORD tlFvf) {
    if (!projected) tlFvf = 0;  // (read for PROJECTED alone)
    if (psEpoch != g_deviceStateEpoch) {
        psEpoch = g_deviceStateEpoch;
        psBound = reinterpret_cast<IDirect3DPixelShader9*>(~uintptr_t(0));  // (unknown)
        psConstKnown = false;
    }
    // The textures by kind (a cube map, any other, none): another texture of the same kind
    // changes nothing here.
    uint8_t kinds[8];
    bool anyPal = false;
    for (DWORD i = 0; i < 8; i++) {
        kinds[i] = !texBound[i] ? 0 : tex[i] && tex[i]->gpuTex && tex[i]->gpuTex->cube.tex ? 3 : 2;
        anyPal |= palStage[i] && kinds[i];
    }
    // Nothing it reads changed since the last draw: the same shader, constants, FOGENABLE
    // (most draws; d3d7-states' 3000 a frame change only textures and blend states).
    // (An 8-bit texture's filter and size: sampler states and the texture, not in psSerial.)
    const bool same = !anyPal && psSerialSeen == psSerial && psOurVsSeen == ourVs && psDepthSeen == depthT7 &&
                      psOwnSeen == ownCoords && psTlFvfSeen == tlFvf && psFogWSeen == fogWSet &&
                      !memcmp(psTexSeen, kinds, sizeof kinds) && psBound == psLast && fogOffSent == psLastFog &&
                      testOffSent == psLastTest;
    if (same) return psLastFog;
    const bool constsStale = psSerialSeen != psSerial || anyPal;
    psSerialSeen = psSerial;
    psOurVsSeen = ourVs, psDepthSeen = depthT7, psOwnSeen = ownCoords, psTlFvfSeen = tlFvf, psFogWSeen = fogWSet;
    memcpy(psTexSeen, kinds, sizeof kinds);
    IDirect3DPixelShader9* ps = nullptr;
    bool fogHere = false, testHere = false;
    // The fixed pipeline's own vertex fog (not dd2d9's vertex shaders, which write oFog
    // themselves): no shader. wined3d with a pixel shader bound draws it as linear whatever
    // its mode (Wine's test_negative_fixedfunction_fog, EXP vertex fog: case 4).
    const bool ffpVertexFog = !ourVs && rsMirror[D3DRS_FOGENABLE] == TRUE && rsMirror[D3DRS_FOGTABLEMODE] == D3DFOG_NONE &&
                              rsMirror[D3DRS_FOGVERTEXMODE] != D3DFOG_NONE;
    if (g_config.gpuPs && !ffpVertexFog) {
        PsKey key;
        memset(&key, 0, sizeof key);
        bool coordUsed[8] = {};
        if (PsStages(kinds, ourVs, ownCoords, tlFvf, &key, coordUsed)) {
            key.specular = rsMirror[D3DRS_SPECULARENABLE] == TRUE;
            const int depth = TableFogDepth();
            if (depth == 1 && fogWSet < 0 && !ProjSaysW(&proj._11)) NoteFogPastZ();  // (Direct3D 7's own projection)
            if (depthT7 && depth >= 0 && !coordUsed[7] && rsMirror[D3DRS_FOGTABLEMODE] <= D3DFOG_LINEAR) {
                key.fogTable = 1;
                key.fogMode = uint8_t(rsMirror[D3DRS_FOGTABLEMODE]);
                key.fogW = uint8_t(depth == 1);
            }
            key.alphaFunc = AlphaCompared() ? uint8_t(rsMirror[D3DRS_ALPHAFUNC]) : 0;
            // (Another texture of the same kind: the same shader, the last looked up.)
            ps = PsFor(key);
            fogHere = ps && key.fogTable;
            testHere = ps && key.alphaFunc;
            if (ps && (constsStale || !psConstKnown)) SendPsConsts();
        }
    }
    // No shader for a draw with an 8-bit texture as indices: its converted copy instead.
    if (!ps && anyPal) {
        palAllowed = false;
        BindTextures();
        palAllowed = true;
        for (bool& p : palStage) p = false;
    }
    if (!ps && constsStale) psConstKnown = false;  // (a change no shader has had yet)
    if (ps != psBound) {
        dev->SetPixelShader(ps);
        psBound = ps;
    }
    // FOGENABLE off while the shader fogs (D3D9 would fog again after it), the game's back
    // otherwise.
    if (fogHere != fogOffSent) {
        dev->SetRenderState(D3DRS_FOGENABLE, fogHere ? FALSE : rsMirror[D3DRS_FOGENABLE]);
        fogOffSent = fogHere;
    }
    if (testHere != testOffSent) {  // (ALPHATESTENABLE the same way)
        dev->SetRenderState(D3DRS_ALPHATESTENABLE, testHere ? FALSE : rsMirror[D3DRS_ALPHATESTENABLE]);
        testOffSent = testHere;
    }
    psLast = ps;
    psLastFog = fogHere;
    psLastTest = testHere;
    return fogHere;
}

}  // namespace dd2d9
