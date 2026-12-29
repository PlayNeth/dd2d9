// Direct3D's use of the shared Direct3D 9 device (gpu.h): the GPU copies of surfaces and
// the drawing context of a Direct3D 3-7 device. The Direct3D side (d3d7*.cpp, d3d6*.cpp)
// includes d3d.h, which conflicts with d3d9.h, so this interface uses dd2d9's own types and
// passes Direct3D 9 enumeration values as plain numbers (the device files and d3dxlate.cpp
// map the Direct3D 3-7 ones).
// Implemented by gpusurf.cpp (render targets), gpudepth.cpp (Z buffers), gputex.cpp (textures),
// gpuformat.cpp (formats and pixel conversion), gpu2d.cpp (2D blits), gpucontext.cpp, gpudraw.cpp,
// gpulit.cpp and gpupsctx.cpp (the drawing context); what they share is in gpusurf.h, gputex.h,
// gpuvb.h, gpuformat.h and gpucontextimpl.h, private to them. See re/d3d-design.md.
//
// Locking: g_lock first (surfaces are read), then the Gpu lock, for every call here.
#pragma once
#include "common.h"

struct IDirect3DSurface9;

namespace dd2d9 {

class Gpu;
class Surface;
struct Buffer;
struct GpuSurf;
struct GpuTex;
struct GpuVb;

// ---------------------------------------------------------------- surfaces' GPU copies
// A surface's pixels live in its Buffer. A render target or Z buffer Direct3D draws into
// gets a GPU copy there too (Buffer::gpu, travelling with the pixels when Flip swaps
// buffers); a texture gets one on its top-level surface (Surface::gpuTex), covering its
// mipmap levels. Buffer::gpuStale: the CPU copy changed since the GPU one was made;
// Buffer::cpuStale: the GPU copy changed since the CPU one was read back.

// The CPU copy is about to be read (and written, with `write`): read the GPU copy back if
// it is newer. Surfaces without a GPU copy cost nothing. g_lock held; takes the Gpu lock.
// area: the part a write covers (null: all), uploaded alone later.
void GpuCpuAccess(Surface* s, bool write, const RECT* area = nullptr);  // (never throws)
// A Blt DDBLT_DEPTHFILL into a Z buffer with a GPU copy: done there, or left to the CPU
// copy's pending upload (true); no GPU copy (false).
bool GpuDepthFill(Surface* s, const RECT& r, DWORD value);
// A Z buffer with a GPU copy: DDBLT_DEPTHFILL reaches it there (GpuDepthFill), with no read
// back first.
bool GpuDepthFillable(const Buffer* b);
// A plain Blt (no keys, effects or conversion) from a render target Direct3D drew into (its
// newest pixels on the GPU) into another render target or the primary, done there with
// StretchRect (`clips`: the destination's parts, of `d`; unclipped if stretched). false: not
// such a case, the CPU blits (reading the source back). g_lock held.
bool GpuBlt(Surface* dst, const RECT& d, Surface* src, const RECT& s, const std::vector<RECT>& clips);
// A Blt from a surface the CPU has the pixels of (plain, or `keyed` with the source's own key;
// stretched and mirrored too, each pixel the CPU's choice) onto a render target whose newest
// pixels are on the GPU, or a surface in video memory gpu2d keeps there: drawn there. false: not such
// a case, the CPU blits (reading the render target back). g_lock held.
bool GpuSprite(Surface* dst, const RECT& d, Surface* src, const RECT& s, const std::vector<RECT>& clips, bool keyed,
               bool mirrorX, bool mirrorY);
// A colour fill (`value` the destination's pixel) of a render target whose newest pixels are
// on the GPU: done there. false: the CPU fills (reading it back). g_lock held.
bool GpuColorFill(Surface* dst, const std::vector<RECT>& clips, DWORD value);
// A YUV/Planar FourCC Blt (`src` decoded and optionally colour-keyed/stretched/mirrored on the
// GPU onto a render target or gpu2d flip chain). false: fall back to CPU BltFourCC. g_lock held.
bool GpuFourCC(Surface* dst, const RECT& d, Surface* src, const RECT& s, const std::vector<RECT>& clips, bool keyed,
               DWORD keyLo, DWORD keyHi, bool mirrorX, bool mirrorY);
// The buffer's render target when its GPU copy is the newest (Direct3D drew there since
// the CPU copy was last read back), for presenting it as it is; null otherwise. Gpu lock held.
// *scale: how many times its size the surface given is (resolution=).
IDirect3DSurface9* GpuNewestSurface(Buffer* b, int* scale);
// resolution=: a Direct3D device's target is w x h: the scale its drawing gets from here on.
void GpuTargetSize(Gpu& gpu, int w, int h);
// resolution=: what the CPU wrote over a frame Direct3D drew larger sent up into it, the rest
// staying as it was drawn; true: the frame can be shown from there. g_lock held.
bool GpuSyncLarge(Surface* s);
// A palettized primary's frame from its render target (rt, Direct3D drew there), on the GPU:
// the part `r` through the palette pass (gputex.cpp), each colour made the palette entry
// ReadBack would make it and shown in that entry's colour, as the CPU copy read back would be
// shown. The result (r's size) lasts until the next call; null where it can't be done (no pixel
// shaders: read back then). The state is the presenter's (New/Delete; Release with the device's
// resources). Gpu lock held.
struct PaletteFrame;
PaletteFrame* NewPaletteFrame();  // (throws std::bad_alloc)
void DeletePaletteFrame(PaletteFrame* f);
void ReleasePaletteFrame(PaletteFrame* f);
bool PaletteFrameFailed(const PaletteFrame* f);
IDirect3DSurface9* PaletteFrameGpu(Gpu& gpu, PaletteFrame* f, IDirect3DSurface9* rt, const RECT& r, const PALETTEENTRY* entries);
// A texture's texels carry alpha: an alpha channel, or an 8-bit texture's palette made with
// DDPCAPS_ALPHA. g_lock held.
bool TextureHasAlpha(const Surface* s);
// Buffer::Release / the Surface destructor: their GPU copies go. g_lock held.
void GpuBufferGone(Buffer* b);
void GpuSurfaceGone(Surface* s);
// D3D9 backing for static / optimized vertex buffers (gpudraw.cpp). g_lock held.
GpuVb* NewGpuVb(Gpu& gpu);
void DropGpuVb(GpuVb* vb);

// ---------------------------------------------------------------- caps
// What Direct3D 7 reports for its hardware devices, from the Direct3D 9 adapter.
struct GpuCaps {
    bool valid = false;
    DWORD devCaps = 0, primMiscCaps = 0, rasterCaps = 0, zCmpCaps = 0, srcBlendCaps = 0, destBlendCaps = 0;
    DWORD alphaCmpCaps = 0, shadeCaps = 0, textureCaps = 0, textureFilterCaps = 0, textureAddressCaps = 0;
    DWORD maxTextureWidth = 0, maxTextureHeight = 0, maxTextureRepeat = 0, maxTextureAspectRatio = 0;
    DWORD maxAnisotropy = 0;
    float guardBandLeft = 0, guardBandTop = 0, guardBandRight = 0, guardBandBottom = 0, extentsAdjust = 0;
    float maxVertexW = 0;
    DWORD stencilCaps = 0, fvfCaps = 0, textureOpCaps = 0;
    DWORD maxTextureBlendStages = 0, maxSimultaneousTextures = 0, maxActiveLights = 0;
    DWORD maxUserClipPlanes = 0, maxVertexBlendMatrices = 0, vertexProcessingCaps = 0;
    bool hwTnL = false;
    bool depth16 = false, depth24x8 = false, depth24s8 = false, depth32 = false;
    bool dxt[5] = {};  // DXT1-5 textures
    bool bumpV8U8 = false, bumpL6V5U5 = false, bumpX8L8V8U8 = false;  // bump map textures (U8V8, U5V5L6, U8V8L8)
    bool lumL8 = false, lumA8L8 = false, alphaA8 = false;  // luminance and alpha-only textures
};
GpuCaps GpuGetCaps();  // cached after the first call; any thread

// ---------------------------------------------------------------- drawing
// The Direct3D 9 side of one Direct3D 7 device. Every call with g_lock and the Gpu lock
// held. Values are Direct3D 9's (render states, stage and sampler states, transform types).
constexpr UINT kLitMaxLights = 29;  // (vs_2_0's 256 constants: 24, then 8 a light)
// The shader's variants (LitKey, gpulitx.cpp) keep constants above fewer lights: each stage's
// texture matrix (4 rows), the world matrices blended (4) and their normals' (3).
constexpr UINT kLitVariantLights = 21, kLitTexture = 196, kLitWorlds = 228, kLitNormals = 244;
struct LitKey {
    enum { kNormal = 8, kPosition = 9, kReflection = 10 };  // (camera space)
    uint8_t blend;         // the weights the vertices have: that many world matrices and one more
    uint8_t normalize;     // NORMALIZENORMALS (what texture coordinates are made from)
    uint8_t stages;        // the texture stages given coordinates of their own
    uint8_t source[8];     // below 8: that set of the vertex's
    uint8_t size[8];       // ...how many coordinates it has
    uint8_t transform[8];  // through the stage's texture matrix
    uint16_t on;           // LitParams::b's first 14, a bit each (DrawLit's to fill in)
};
// The variant's code from lit.vsa's; false: more than vs_2_0 takes.
bool BuildLitVariant(const DWORD* lit, const LitKey& key, std::vector<DWORD>* out);
class GpuContext {
public:
    explicit GpuContext(Gpu& gpu);
    ~GpuContext();
    GpuContext(const GpuContext&) = delete;
    GpuContext& operator=(const GpuContext&) = delete;

    // The device, usable now. false while it is lost or can't be made: the call does
    // nothing (Direct3D 7 still reports success, as its surfaces will be lost anyway).
    // *fresh: the device is new or was reset, so every state must be sent again.
    bool Begin(bool* fresh);

    void SetRenderState(DWORD state, DWORD value);
    void SetTextureStageState(DWORD stage, DWORD type, DWORD value);
    void SetSamplerState(DWORD stage, DWORD type, DWORD value);
    void SetTransform(DWORD type, const float* m16);
    // Updates the emulated W-buffering projection parameters (wProj, wDepthFar, wDepthPerRhw,
    // wNear) without sending D3DTS_PROJECTION to D3D9. Used before Direct3D 3-6's DrawLit (d3d6xform.cpp, d3d6exec.cpp).
    void SetWProj(const float* m16);
    // Direct3D 3-6 (their transform is dd2d9's, D3D9's projection otherwise unused): the
    // depth table fog takes, from the game's projection as D3D9 decides it, w for a
    // perspective one (_14, _24, _34 not all 0 or _44 not 1), z for the rest. D3D9 is given
    // a stand-in projection of that kind; sent at once when changed.
    void SetFogProjection(const float* m16);
    void SetViewport(DWORD x, DWORD y, DWORD w, DWORD h, float minZ, float maxZ);
    void SetMaterial(const void* material);  // D3DMATERIAL7 = D3DMATERIAL9
    void SetLight(DWORD index, const void* light);  // D3DLIGHT7 = D3DLIGHT9
    void LightEnable(DWORD index, bool on);
    void SetClipPlane(DWORD index, const float* plane);
    void SetTexture(DWORD stage, Surface* top);  // bound (and uploaded) at the next draw
    void SetTargets(Surface* rt, Surface* z);
    // The device is a software one (RGB, MMX, ramp): its clears and what is read back from
    // its targets follow XP's software rasterizer where a hardware driver did otherwise.
    void SetSoftware(bool software);
    void SetColorKeyEnable(bool on);  // D3DRENDERSTATE_COLORKEYENABLE: textures' keys become alpha

    // flags: D3DCLEAR_TARGET 1, ZBUFFER 2, STENCIL 4. rects as RECT (= D3DRECT), clipped
    // to the viewport already; n = 0: the whole viewport.
    void Clear(DWORD n, const RECT* rects, DWORD flags, DWORD color, float z, DWORD stencil);
    // Vertices from a buffer the GPU may have a copy of (GpuVb): the whole buffer's memory, and
    // where the draw's begin.
    struct VbRef {
        GpuVb* vb = nullptr;
        const void* mem = nullptr;
        UINT stride = 0, totalVerts = 0, start = 0;
    };
    // What a draw is called with. fvf: Direct3D 7's (D3DFVF_RESERVED1 is skipped, not D3D9's
    // PSIZE).
    struct DrawCall {
        DWORD primType, fvf;
        const void* verts;
        UINT stride, vertexCount;
        const WORD* indices = nullptr;  // (null: the vertices in order)
        UINT indexCount = 0, primCount = 0;
        bool zEnabled = false;
        const VbRef* vb = nullptr;  // where `verts` are a buffer's

        const uint8_t* Vertex(UINT i) const { return static_cast<const uint8_t*>(verts) + size_t(i) * stride; }
        // Other vertices in place of those (a copy of them changed): no buffer's.
        void Replace(const void* v, UINT newStride) { verts = v, stride = newStride, vb = nullptr; }
    };
    // segs (more than one): the draws of several, their vertices one after the other and
    // the indices counting from the first of all; drawn as one draw where that decides nothing
    // otherwise than drawn one by one (a 2D draw, rhw, the W scale, cut-outs' clamping), else
    // one by one. indexed: drawn alone, with its indices (else its vertices in order).
    struct DrawSeg {
        UINT firstVertex, vertexCount, firstIndex, indexCount, primCount;
        bool indexed;
    };
    void Draw(const DrawCall& c, const DrawSeg* segs = nullptr, UINT segCount = 0);
    // gpulit.cpp: untransformed vertices through the lighting vertex shader.
    // toClip: the model to the game's clip space (x and y -w to w, z 0 to w) of the viewport
    // rectangle `rect` (screen x, y, width, height), or of the one SetViewport gave
    // (rectFromVp). c: the shader's c4 to c22, b its booleans (tools/gpulit/lit.vsa); lights:
    // 8 constants a light. False: not drawn, to be drawn the usual way (emulated W buffering,
    // table fog, too many lights, no shader).
    struct LitParams {
        float toClip[16];
        float rect[4];
        bool rectFromVp;
        float c[19][4];
        BOOL b[16];
        const float (*lights)[4];
        UINT nLights;
        // A variant of the shader (null: lit.vsa as it is), its texture matrices, 4 rows a stage, and
        // its world matrices (4 rows each) and normal matrices (3 each).
        LitKey* variant = nullptr;
        const float (*texture)[4] = nullptr;
        const float (*worlds)[4] = nullptr;
        const float (*normals)[4] = nullptr;
        // User clip planes, in the clip space toClip goes to: a bit each.
        DWORD planes = 0;
        float plane[6][4];
    };
    bool DrawLit(const LitParams& lp, const DrawCall& c);
    void EndScene();  // the game's EndScene: D3D9's scene closes (presentation may follow)

private:
    struct Impl;
    Impl* p_;
};

}  // namespace dd2d9
