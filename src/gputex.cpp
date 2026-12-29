// Direct3D's GPU copies of textures (see gpures.h, gputex.h).
#include "gpuowner.h"
#include "gpusurf.h"
#include "gputex.h"

#include "fourcc.h"
#include "quadpass.h"

#include <algorithm>
#include <unordered_map>

namespace dd2d9 {

// The palette a P8 texture is shown with: its own, or the primary's (as DX7 drivers did).
static const Palette* TexturePalette(const Surface* s) {
    if (s->palette) return s->palette;
    if (s->dd->primary && s->dd->primary->palette) return s->dd->primary->palette;
    return nullptr;
}

// An 8-bit texture's palette made with DDPCAPS_ALPHA: each entry's peFlags is its alpha
// (D3DPTEXTURECAPS_ALPHAPALETTE, which dd2d9 reports). PopCap's SexyApp games (Bejeweled 2)
// keep their translucent images this way.
static bool PaletteHasAlpha(const Palette* pal) { return pal && (pal->caps & DDPCAPS_ALPHA); }

bool TextureHasAlpha(const Surface* s) {
    return s->buf->fmt.a || (s->buf->fmt.Palettized() && PaletteHasAlpha(TexturePalette(s)));
}

// What a texture's texels are shown with: an 8-bit one's palette, and its colour key, made
// alpha only while D3DRENDERSTATE_COLORKEYENABLE is on.
struct TexLook {
    const Palette* pal;
    bool keyed;
    DWORD key;
    TexLook(const Surface* s, bool colorKey)
        : pal(s->buf->fmt.Palettized() ? TexturePalette(s) : nullptr),
          keyed(colorKey && s->hasCk[kCkSrcBlt] && !s->buf->fmt.fourcc && !s->buf->fmt.bump),
          key(keyed ? s->ck[kCkSrcBlt].dwColorSpaceLowValue : 0) {}
    // Not what the copy was made with: every level uploaded again.
    bool Differs(const GpuTexCopy& t) const { return pal != t.pal || (pal && pal->version != t.palVersion) || key != t.key; }
    void Record(GpuTex* t) const {
        t->pal = pal;
        t->palVersion = pal ? pal->version : 0;
        t->keyed = keyed;
        t->key = key;
        t->shownKeyed = keyed;
    }
};

// mipmaps=on: whether the GPU can make a texture of this format's smaller levels itself.
static bool CanAutogen(IDirect3DDevice9* d, D3DFORMAT fmt) {
    static std::unordered_map<int, bool> known;  // Gpu lock
    auto it = known.find(int(fmt));
    if (it != known.end()) return it->second;
    bool ok = false;
    IDirect3D9* d3d = nullptr;
    if (SUCCEEDED(d->GetDirect3D(&d3d))) {
        D3DDEVICE_CREATION_PARAMETERS cp;
        D3DDISPLAYMODE dm;
        if (SUCCEEDED(d->GetCreationParameters(&cp)) && SUCCEEDED(d3d->GetAdapterDisplayMode(cp.AdapterOrdinal, &dm)))
            ok = d3d->CheckDeviceFormat(cp.AdapterOrdinal, cp.DeviceType, dm.Format, D3DUSAGE_AUTOGENMIPMAP,
                                        D3DRTYPE_TEXTURE, fmt) == D3D_OK;  // D3DOK_NOAUTOGEN: no
        d3d->Release();
    }
    known[int(fmt)] = ok;
    return ok;
}

// A cube map's GPU copy: a D3D9 cube texture, each face's levels uploaded where their CPU
// copies changed (faces Direct3D drew into read back first). Gpu lock held.
static IDirect3DCubeTexture9* EnsureCube(Gpu& gpu, IDirect3DDevice9* d, Surface* s, bool colorKey) {
    GpuTex* t = s->gpuTex;
    static const DWORD kFaces[6] = {DDSCAPS2_CUBEMAP_POSITIVEX, DDSCAPS2_CUBEMAP_NEGATIVEX, DDSCAPS2_CUBEMAP_POSITIVEY,
                                    DDSCAPS2_CUBEMAP_NEGATIVEY, DDSCAPS2_CUBEMAP_POSITIVEZ, DDSCAPS2_CUBEMAP_NEGATIVEZ};
    // The faces under the cube map's root (a face bound: its own cube map). A face the game
    // didn't make (DirectX 7 allows that) stays unwritten.
    Surface* const root = s->root ? s->root : s;
    Surface* chains[6][16] = {};
    UINT levels = 0;
    for (int f = 0; f < 6; f++) {
        Surface* face = CubeFace(root, kFaces[f]);
        if (!face) continue;
        UINT n = 0;
        for (Surface* l = face; l && n < 16; l = l->NextMipLevel()) chains[f][n++] = l;
        if (!levels) levels = n;
        else if (n != levels) return nullptr;
    }
    if (!levels) return nullptr;
    const TexLook look(s, colorKey);
    const bool keyed = look.keyed;
    const DWORD key = look.key;
    bool all = false;
    if (!t->cube.tex || t->levels != levels || keyed != t->keyed || t->w != s->buf->w || !(t->made == s->buf->fmt)) {
        t->Drop();
        t->PickFormat(s->buf->fmt, keyed);
        HRESULT hr = MakeKept(gpu, d, s->buf->w, levels, t->fmt, &t->cube);
        if (FAILED(hr) && t->FallBack(s->buf->fmt))
            hr = MakeKept(gpu, d, s->buf->w, levels, t->fmt, &t->cube);
        if (FAILED(hr)) {
            DD2D9_LOG("Direct3D: cube texture %d, %u levels (format %d) failed: 0x%08lx", s->buf->w, levels, int(t->fmt), hr);
            return nullptr;
        }
        static bool logged;  // Gpu lock
        if (!logged) {
            logged = true;
            DD2D9_LOG("Direct3D: the game uses cube maps");
        }
        t->levels = levels;
        t->w = t->h = s->buf->w;
        t->made = s->buf->fmt;
        t->autogen = false;
        all = true;
    }
    if (look.Differs(*t)) all = true;
    t->levelBufs.resize(size_t(6) * levels, nullptr);
    t->levelSerials.resize(size_t(6) * levels, 0);
    const PALETTEENTRY* entries = look.pal ? look.pal->entries : s->dd->defaultPalette;
    IDirect3DCubeTexture9* const to = t->cube.Written();
    bool wrote = false;
    for (int f = 0; f < 6; f++)
        for (UINT i = 0; i < levels && chains[f][0]; i++) {
            Buffer* b = chains[f][i]->buf;
            if (b->gpu && b->cpuStale && b->gpu->surf) ReadBack(gpu, d, b->gpu);  // a face drawn into
            const size_t k = size_t(f) * levels + i;
            if (!all && t->levelBufs[k] == b && t->levelSerials[k] == b->cpuSerial) continue;
            D3DSURFACE_DESC ld;
            if (FAILED(to->GetLevelDesc(i, &ld)) || UINT(b->w) > ld.Width || UINT(b->h) > ld.Height ||
                !(b->fmt == s->buf->fmt))
                continue;
            D3DLOCKED_RECT lr;
            if (FAILED(to->LockRect(D3DCUBEMAP_FACES(f), i, &lr, nullptr, 0))) continue;
            WriteLevel(b, lr, entries, t->convert, keyed, key, PaletteHasAlpha(look.pal));
            to->UnlockRect(D3DCUBEMAP_FACES(f), i);
            if (i) to->AddDirtyRect(D3DCUBEMAP_FACES(f), nullptr);  // (a smaller level's writing isn't noticed)
            wrote = true;
            t->levelBufs[k] = b;
            t->levelSerials[k] = b->cpuSerial;
        }
    if (wrote && !t->cube.Send(d)) t->levelBufs.assign(t->levelBufs.size(), nullptr);  // (sent again next time)
    look.Record(t);
    return t->cube.tex;
}

// ps_2_0: the texel transparent black where its colour, in the texture's own format, is the
// key (as the CPU path's RowConverter makes it). c0 = each channel's largest value (r, g, b), c3 = minus
// the key's channels. Each channel quantized as ARGBToPixel rounds: floor(c * max + 0.498).
// Assembled (psasm) from:
//   def c2, 0.498, -0.5, 0, 0 / dcl t0 / dcl_2d s0 / mov r1..r3, c2.z / texld r0, t0, s0
//   r1.xyz = r0 * c0 + c2.x / r2.xy = frc(r1) / r3.x = r1.z, r3.xy = frc(r3), r2.z = r3.x
//   r1.xyz = abs(r1 - r2 + c3) / r1.x = max(r1.x, r1.y, r1.z) + c2.y
//   r0 = r1.x >= 0 ? r0 : 0 / oC0 = r0
// Written to Windows' ps_2_0 rules as the presenter's shaders are (registers set whole
// first, no negated constants, one constant per instruction, frc on .xy).
static const DWORD kKeyPs[] = {
    0xffff0200, 0x0200001f, 0x80000000, 0xb00f0000, 0x0200001f, 0x90000000, 0xa00f0800, 0x05000051, 0xa00f0002,
    0x3efef9db, 0xbf000000, 0x00000000, 0x00000000, 0x02000001, 0x800f0001, 0xa0aa0002, 0x02000001, 0x800f0002,
    0xa0aa0002, 0x02000001, 0x800f0003, 0xa0aa0002, 0x03000042, 0x800f0000, 0xb0e40000, 0xa0e40800, 0x03000005,
    0x80070001, 0x80e40000, 0xa0e40000, 0x03000002, 0x80070001, 0x80e40001, 0xa0000002, 0x02000013, 0x80030002,
    0x80e40001, 0x02000001, 0x80010003, 0x80aa0001, 0x02000013, 0x80030003, 0x80e40003, 0x02000001, 0x80040002,
    0x80000003, 0x03000002, 0x80070001, 0x80e40001, 0x81e40002, 0x03000002, 0x80070001, 0x80e40001, 0xa0e40003,
    0x02000023, 0x80070001, 0x80e40001, 0x0300000b, 0x80010001, 0x80000001, 0x80550001, 0x0300000b, 0x80010001,
    0x80000001, 0x80aa0001, 0x03000002, 0x80010001, 0x80000001, 0xa0550002, 0x04000058, 0x800f0000, 0x80000001,
    0x80e40000, 0xa0aa0002, 0x02000001, 0x800f0800, 0x80e40000, 0x0000ffff};

// ps_2_0, the palette pass: the texel of the palette entry ReadBack makes the render target's
// colour (PaletteMap::Index). s0: the render target; s1: `palColors` (1024x32, a texel per
// 15-bit colour, r + 32 g across, b down: red its nearest entry, green its row of s2, blue 1
// where it has one); s2: `palExact` (512x256: a row per 15-bit colour the palette has colours
// in, its 512 colours across by their low three bits, 64 r + 8 g + b); s3: `palTexels` (each
// entry's texel). Each lookup at its texel's centre. Assembled (psasm) from:
//   def c0, 31.875, 0.0625, 0, 0.5 / def c1, 1/1024, 1/32, 0, 1/1024 / def c2, 1/32, 1/64, 0, 0
//   def c3, 1, 1/8, 1/64, -72/512 / def c4, 255/256, 1/512, -0.5, 0
//   mov r1, r4..r7, c0.z / mov r2, r3, c0.w / texld r0, t0, s0
//   r1.xyz = r0 * c0.x + c0.y (the 15-bit colour plus (low bits + 0.5) / 8)
//   r2.xy = frc(r1) / r3.x = r1.z, r3.xy = frc(r3), r2.z = r3.x / r3.xyz = r1 - r2
//   r4.x = dp4(r3, c1) / r4.y = r3.z * c2.x + c2.y / texld r5, r4, s1  (r3.w, r2.w: 0.5)
//   r6.x = dp4(r2, c3) / r6.y = r5.y * c4.x + c4.y / texld r7, r6, s2
//   r3.x = r5.z + c4.z / r6.x = r3.x >= 0 ? r7.x : r5.x
//   r4.x = r6.x * c4.x + c4.y / r4.y = c0.w / texld r0, r4, s3 / oC0 = r0
// Written to Windows' ps_2_0 rules as kKeyPs is.
static const DWORD kPalPs[] = {
    0xffff0200, 0x0200001f, 0x80000000, 0xb0030000, 0x0200001f, 0x90000000, 0xa00f0800, 0x0200001f, 0x90000000,
    0xa00f0801, 0x0200001f, 0x90000000, 0xa00f0802, 0x0200001f, 0x90000000, 0xa00f0803, 0x05000051, 0xa00f0000,
    0x41ff0000, 0x3d800000, 0x00000000, 0x3f000000, 0x05000051, 0xa00f0001, 0x3a800000, 0x3d000000, 0x00000000,
    0x3a800000, 0x05000051, 0xa00f0002, 0x3d000000, 0x3c800000, 0x00000000, 0x00000000, 0x05000051, 0xa00f0003,
    0x3f800000, 0x3e000000, 0x3c800000, 0xbe100000, 0x05000051, 0xa00f0004, 0x3f7f0000, 0x3b000000, 0xbf000000,
    0x00000000, 0x02000001, 0x800f0001, 0xa0aa0000, 0x02000001, 0x800f0002, 0xa0ff0000, 0x02000001, 0x800f0003,
    0xa0ff0000, 0x02000001, 0x800f0004, 0xa0aa0000, 0x02000001, 0x800f0005, 0xa0aa0000, 0x02000001, 0x800f0006,
    0xa0aa0000, 0x02000001, 0x800f0007, 0xa0aa0000, 0x03000042, 0x800f0000, 0xb0e40000, 0xa0e40800, 0x04000004,
    0x80070001, 0x80e40000, 0xa0000000, 0xa0550000, 0x02000013, 0x80030002, 0x80e40001, 0x02000001, 0x80010003,
    0x80aa0001, 0x02000013, 0x80030003, 0x80e40003, 0x02000001, 0x80040002, 0x80000003, 0x03000002, 0x80070003,
    0x80e40001, 0x81e40002, 0x03000009, 0x80010004, 0x80e40003, 0xa0e40001, 0x04000004, 0x80020004, 0x80aa0003,
    0xa0000002, 0xa0550002, 0x03000042, 0x800f0005, 0x80e40004, 0xa0e40801, 0x03000009, 0x80010006, 0x80e40002,
    0xa0e40003, 0x04000004, 0x80020006, 0x80550005, 0xa0000004, 0xa0550004, 0x03000042, 0x800f0007, 0x80e40006,
    0xa0e40802, 0x03000002, 0x80010003, 0x80aa0005, 0xa0aa0004, 0x04000058, 0x80010006, 0x80000003, 0x80000007,
    0x80000005, 0x04000004, 0x80010004, 0x80000006, 0xa0000004, 0xa0550004, 0x02000001, 0x80020004, 0xa0ff0000,
    0x03000042, 0x800f0000, 0x80e40004, 0xa0e40803, 0x02000001, 0x800f0800, 0x80e40000, 0x0000ffff};

bool PalettePass::Shader(IDirect3DDevice9* d) {
    if (!ps && FAILED(d->CreatePixelShader(kPalPs, &ps))) ps = nullptr;
    return ps != nullptr;
}

// The colour lookups for palette `m`: made again when it changed.
bool PalettePass::Tables(const Gpu& gpu, IDirect3DDevice9* d, PaletteMap& m) {
    if (madeOk && !memcmp(made, m.pal, sizeof(made))) return true;
    madeOk = false;
    if (!colors.tex) MakeKept(gpu, d, 1024, 32, 1, false, D3DFMT_A8R8G8B8, &colors);
    if (!exact.tex) MakeKept(gpu, d, 512, 256, 1, false, D3DFMT_L8, &exact);
    D3DLOCKED_RECT ex, co;
    if (!colors.tex || !exact.tex || FAILED(exact.Written()->LockRect(0, &ex, nullptr, 0))) return false;
    m.FillNearest();
    // The 15-bit colours the palette has colours in, a row each (at most 256): their nearest
    // entry, the palette's colours their entry, from the top (the lowest of a colour last).
    uint16_t rowColor[256];
    int rows = 0;
    for (int i = 255; i >= 0; i--) {
        const PALETTEENTRY& e = m.pal[i];
        const uint32_t c = PaletteMap::Bucket(uint32_t(e.peRed) << 16 | uint32_t(e.peGreen) << 8 | e.peBlue);
        int row = 0;
        while (row < rows && rowColor[row] != c) row++;
        uint8_t* line = static_cast<uint8_t*>(ex.pBits) + row * ex.Pitch;
        if (row == rows) {
            rowColor[rows++] = uint16_t(c);
            memset(line, m.nearest[c], 512);
        }
        line[(e.peRed & 7) << 6 | (e.peGreen & 7) << 3 | (e.peBlue & 7)] = uint8_t(i);
    }
    exact.Written()->UnlockRect(0);
    if (FAILED(colors.Written()->LockRect(0, &co, nullptr, 0))) return false;
    for (uint32_t b = 0; b < 32; b++) {
        uint32_t* line = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(co.pBits) + b * co.Pitch);
        for (uint32_t x = 0; x < 1024; x++) line[x] = 0xFF000000u | uint32_t(m.nearest[(x & 31) << 10 | (x >> 5) << 5 | b]) << 16;
    }
    for (int row = 0; row < rows; row++) {
        const uint32_t c = rowColor[row];
        reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(co.pBits) + (c & 31) * co.Pitch)[c >> 10 | ((c >> 5) & 31) << 5] |=
            uint32_t(row) << 8 | 0xFF;
    }
    colors.Written()->UnlockRect(0);
    if (!exact.Send(d) || !colors.Send(d)) return false;
    memcpy(made, m.pal, sizeof(made));
    madeOk = true;
    return true;
}

// The texels: each entry's as WriteLevel makes it in `fmt`.
bool PalettePass::Texels(const Gpu& gpu, IDirect3DDevice9* d, const Format& fmt, const PALETTEENTRY* entries, bool keyed,
                         DWORD key, bool palAlpha) {
    if (!texels.tex && FAILED(MakeKept(gpu, d, 256, 1, 1, false, D3DFMT_A8R8G8B8, &texels))) return false;
    D3DLOCKED_RECT lr;
    if (FAILED(texels.Written()->LockRect(0, &lr, nullptr, 0))) return false;
    uint8_t all[256];
    for (int i = 0; i < 256; i++) all[i] = uint8_t(i);
    RowConverter(fmt, entries, keyed, key, palAlpha).Run(all, static_cast<uint32_t*>(lr.pBits), 256);
    texels.Written()->UnlockRect(0);
    return texels.Send(d);
}

bool PalettePass::Draw(Gpu& gpu, IDirect3DDevice9* d, IDirect3DTexture9* src, IDirect3DSurface9* target, UINT w, UINT h) {
    QuadPass pass(gpu, d, ps);
    pass.Target(target);
    pass.Texture(0, src);
    pass.Texture(1, colors.tex);
    pass.Texture(2, exact.tex);
    pass.Texture(3, texels.tex);
    const RECT all = {0, 0, LONG(w), LONG(h)};
    const bool ok = pass.Draw(all, all, w, h);
    gpu.CloseScene();
    return ok;
}

// The presenter's palettized frame (see gpures.h): the render target's part copied into `src`,
// drawn through the pass into `out`, with the shown palette's map and its entries' colours.
struct PaletteFrame {
    PalettePass pass;
    PaletteMap map;
    unsigned texelsVersion = 0;  // the map's version the texels were made for
    IDirect3DTexture9* src = nullptr;
    IDirect3DSurface9* out = nullptr;
    UINT w = 0, h = 0;
    D3DFORMAT fmt = D3DFMT_UNKNOWN;
    bool failed = false;  // no pixel shaders
    void Release() {
        pass.Release();
        texelsVersion = 0;
        if (src) src->Release();
        if (out) out->Release();
        src = nullptr;
        out = nullptr;
        w = h = 0;
    }
};

PaletteFrame* NewPaletteFrame() { return new PaletteFrame; }
void DeletePaletteFrame(PaletteFrame* f) {
    if (f) f->Release();
    delete f;
}
void ReleasePaletteFrame(PaletteFrame* f) {
    if (f) f->Release();
}
bool PaletteFrameFailed(const PaletteFrame* f) { return f && f->failed; }

// `r` of the render target `rt` through the palette `entries` (PalettePass) into f's own target,
// which it returns; null where that can't be done (no pixel shaders): PaletteFrameGpu then
// gives the GPU up, and the frame is read back from then on.
static IDirect3DSurface9* MakePaletteFrame(Gpu& gpu, IDirect3DDevice9* d, PaletteFrame* f, IDirect3DSurface9* rt, const RECT& r,
                                           const PALETTEENTRY* entries) {
    if (!f->pass.Shader(d)) return nullptr;
    D3DSURFACE_DESC rd;
    if (FAILED(rt->GetDesc(&rd))) return nullptr;
    const UINT w = UINT(r.right - r.left), h = UINT(r.bottom - r.top);
    if (!f->src || f->w != w || f->h != h || f->fmt != rd.Format) {
        if (f->src) f->src->Release();
        if (f->out) f->out->Release();
        f->src = nullptr;
        f->out = nullptr;
        f->w = f->h = 0;
        if (FAILED(d->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, rd.Format, D3DPOOL_DEFAULT, &f->src, nullptr)) ||
            FAILED(d->CreateRenderTarget(w, h, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &f->out, nullptr))) {
            if (f->src) f->src->Release();
            f->src = nullptr;
            f->out = nullptr;
            return nullptr;
        }
        f->w = w;
        f->h = h;
        f->fmt = rd.Format;
    }
    f->map.Set(entries);  // (nothing done for the same palette)
    if (!f->pass.Tables(gpu, d, f->map)) return nullptr;
    if (f->texelsVersion != f->map.version) {
        if (!f->pass.Texels(gpu, d, Format::ForDisplayBpp(8), entries, false, 0, false)) return nullptr;
        f->texelsVersion = f->map.version;
    }
    IDirect3DSurface9* level = nullptr;
    if (FAILED(f->src->GetSurfaceLevel(0, &level))) return nullptr;
    gpu.CloseScene();  // StretchRect: outside a scene
    const bool copied = SUCCEEDED(d->StretchRect(rt, &r, level, nullptr, D3DTEXF_NONE));
    level->Release();
    return copied && f->pass.Draw(gpu, d, f->src, f->out, w, h) ? f->out : nullptr;
}

IDirect3DSurface9* PaletteFrameGpu(Gpu& gpu, PaletteFrame* f, IDirect3DSurface9* rt, const RECT& r, const PALETTEENTRY* entries) {
    IDirect3DDevice9* d = gpu.CurrentDevice();
    if (!f || f->failed || !d) return nullptr;
    IDirect3DSurface9* out = MakePaletteFrame(gpu, d, f, rt, r, entries);
    static bool logged;  // Gpu lock
    if (!out) {
        f->failed = true;
        DD2D9_LOG("Direct3D: a palettized primary's frame can't go through its palette on the GPU (no pixel shaders?): read "
                  "back instead");
    } else if (!logged) {
        logged = true;
        DD2D9_LOG("Direct3D: a palettized primary's frame shown through its palette on the GPU");
    }
    return out;
}

// Whether Direct3D drew into a level since its CPU copy was last read back or written.
static bool NewestOnGpu(const Buffer* b) { return b->gpu && b->gpu->surf && b->cpuStale && !b->gpuStale; }

// RtTexture's work on a texture's levels. Its steps return false where it can't be done here.
struct RtLevels {
    Gpu& gpu;
    IDirect3DDevice9* const d;
    GpuTex* const t;
    const Format& fmt;
    const TexLook& look;
    const PALETTEENTRY* const entries;
    const bool cpuConvert;  // the CPU's levels go up as 32-bit colour, not as they are

    bool Texture(const Buffer* top, UINT levels, D3DFORMAT format);
    bool Looks(size_t levels);
    bool FromGpu(size_t i, const Buffer* b);
    bool ThroughPass(const Buffer* b, IDirect3DSurface9* level);
    bool FromCpu(size_t i, Buffer* b);
};

// The texture itself.
bool RtLevels::Texture(const Buffer* top, UINT levels, D3DFORMAT format) {
    if (t->rtTex && t->rtW == UINT(top->w) && t->rtH == UINT(top->h) && t->rtFmt == format && t->rtLevels == levels) return true;
    t->DropRt();
    if (FAILED(d->CreateTexture(top->w, top->h, levels, D3DUSAGE_RENDERTARGET, format, D3DPOOL_DEFAULT, &t->rtTex, nullptr))) {
        t->rtTex = nullptr;
        return false;
    }
    t->rtW = top->w;
    t->rtH = top->h;
    t->rtFmt = format;
    t->rtLevels = levels;
    return true;
}

// Another look since: every level made again. Palettized, its texels first.
bool RtLevels::Looks(size_t levels) {
    if (t->rtLevelSrc.size() == levels && look.keyed == t->rtKeyed && look.key == t->rtKey && look.pal == t->rtPal &&
        (!look.pal || look.pal->version == t->rtPalVersion))
        return true;
    t->rtLevelSrc.assign(levels, nullptr);
    t->rtLevelSerial.assign(levels, 0);
    t->rtLevelMap.assign(levels, 0);
    t->rtKeyed = look.keyed;
    t->rtKey = look.key;
    t->rtPal = look.pal;
    t->rtPalVersion = look.pal ? look.pal->version : 0;
    if (fmt.pal8 && !t->palPass.Texels(gpu, d, fmt, entries, look.keyed, look.key, PaletteHasAlpha(look.pal))) {
        t->rtLevelSrc.clear();  // (tried again next time)
        return false;
    }
    return true;
}

// A level Direct3D drew into last: from its render target.
bool RtLevels::FromGpu(size_t i, const Buffer* b) {
    GpuSurf* g = b->gpu;
    // (A palettized one maps back through the palette it has: its copy goes with it.)
    PaletteMap* m = fmt.pal8 ? g->pal : nullptr;
    if (fmt.pal8 && !m) return false;
    if (t->rtLevelSrc[i] == g && t->rtLevelSerial[i] == g->serial && (!m || t->rtLevelMap[i] == m->version)) return true;
    if (m && !t->palPass.Tables(gpu, d, *m)) return false;
    Resolve(gpu, d, g);
    IDirect3DSurface9* level = nullptr;
    if (FAILED(t->rtTex->GetSurfaceLevel(UINT(i), &level))) return false;
    gpu.CloseScene();  // StretchRect: outside a scene
    const bool ok = look.keyed || fmt.pal8 ? ThroughPass(b, level)
                                           : SUCCEEDED(d->StretchRect(g->surf, nullptr, level, nullptr, D3DTEXF_NONE));
    level->Release();
    if (!ok) return false;
    t->rtLevelSrc[i] = g;
    t->rtLevelSerial[i] = g->serial;
    t->rtLevelMap[i] = m ? m->version : 0;
    return true;
}

// The render target copied into a texture, drawn through the key or palette shader.
bool RtLevels::ThroughPass(const Buffer* b, IDirect3DSurface9* level) {
    const GpuSurf* g = b->gpu;
    if (!t->rtTmp || t->tmpW != UINT(b->w) || t->tmpH != UINT(b->h) || t->tmpFmt != g->fmt) {
        if (t->rtTmp) t->rtTmp->Release();
        if (FAILED(d->CreateTexture(b->w, b->h, 1, D3DUSAGE_RENDERTARGET, g->fmt, D3DPOOL_DEFAULT, &t->rtTmp, nullptr)))
            t->rtTmp = nullptr;
        t->tmpW = b->w;
        t->tmpH = b->h;
        t->tmpFmt = g->fmt;
    }
    IDirect3DSurface9* tmp = nullptr;
    const bool copied = t->rtTmp && SUCCEEDED(t->rtTmp->GetSurfaceLevel(0, &tmp)) &&
                        SUCCEEDED(d->StretchRect(g->surf, nullptr, tmp, nullptr, D3DTEXF_NONE));
    if (tmp) tmp->Release();
    if (!copied) return false;
    if (fmt.pal8) return t->palPass.Draw(gpu, d, t->rtTmp, level, b->w, b->h);
    QuadPass pass(gpu, d, t->keyPs);
    pass.Target(level);
    pass.Texture(0, t->rtTmp);
    auto bits = [](DWORD mask) { return mask ? float(mask >> __builtin_ctz(mask)) : 0.0f; };
    auto chan = [](DWORD v, DWORD mask) { return mask ? -float((v & mask) >> __builtin_ctz(mask)) : 0.0f; };
    const float maxes[4] = {bits(fmt.r), bits(fmt.g), bits(fmt.b), 0};
    const float minusKey[4] = {chan(look.key, fmt.r), chan(look.key, fmt.g), chan(look.key, fmt.b), 0};
    d->SetPixelShaderConstantF(0, maxes, 1);
    d->SetPixelShaderConstantF(3, minusKey, 1);
    const RECT all = {0, 0, b->w, b->h};
    const bool drawn = pass.Draw(all, all, b->w, b->h);
    gpu.CloseScene();
    return drawn;
}

// A level the CPU has newer (or that nothing drew into): its CPU copy, through a
// system-memory texture (what Direct3D drew there merged in first, if both changed).
bool RtLevels::FromCpu(size_t i, Buffer* b) {
    if (b->gpu && b->cpuStale && b->gpu->surf) ReadBack(gpu, d, b->gpu);
    if (t->rtLevelSrc[i] == b && t->rtLevelSerial[i] == b->cpuSerial) return true;
    if (!t->rtSys &&
        FAILED(d->CreateTexture(t->rtW, t->rtH, t->rtLevels, 0, t->rtFmt, D3DPOOL_SYSTEMMEM, &t->rtSys, nullptr))) {
        t->rtSys = nullptr;
        return false;
    }
    D3DLOCKED_RECT lr;
    if (FAILED(t->rtSys->LockRect(UINT(i), &lr, nullptr, 0))) return false;
    WriteLevel(b, lr, entries, cpuConvert, look.keyed, look.key, PaletteHasAlpha(look.pal));
    t->rtSys->UnlockRect(UINT(i));
    IDirect3DSurface9 *sys = nullptr, *level = nullptr;
    bool ok = SUCCEEDED(t->rtSys->GetSurfaceLevel(UINT(i), &sys)) && SUCCEEDED(t->rtTex->GetSurfaceLevel(UINT(i), &level));
    gpu.CloseScene();
    ok = ok && SUCCEEDED(d->UpdateSurface(sys, nullptr, level, nullptr));
    if (sys) sys->Release();
    if (level) level->Release();
    if (!ok) return false;
    t->rtLevelSrc[i] = b;
    t->rtLevelSerial[i] = b->cpuSerial;
    return true;
}

// A texture with levels Direct3D drew into, made on the GPU (see GpuTex::rtTex); null when
// none of its levels is newer on the GPU, or this can't be done here (the CPU copy is used:
// read back, then uploaded). Gpu lock held.
static IDirect3DTexture9* RtTexture(Gpu& gpu, IDirect3DDevice9* d, GpuTex* t, Surface* const* chain, size_t n,
                                    const Format& fmt, const TexLook& look) {
    D3DFORMAT gfmt = D3DFMT_UNKNOWN;
    for (size_t i = 0; i < n; i++) {
        const Buffer* b = chain[i]->buf;
        if (!NewestOnGpu(b)) continue;
        if (gfmt == D3DFMT_UNKNOWN) gfmt = b->gpu->fmt;
        else if (b->gpu->fmt != gfmt) return nullptr;  // (levels drawn in different formats)
    }
    if (gfmt == D3DFMT_UNKNOWN || (fmt.Palettized() && !fmt.pal8) || fmt.fourcc || fmt.CopyOnly()) return nullptr;
    const bool keyed = look.keyed, pal8 = fmt.pal8;
    // The texture's format: the render targets', or keyed or palettized A8R8G8B8 (alpha for
    // the key, the palette's colours). The levels the CPU has newer go up as they are (the
    // render targets' layout is the texture's) or converted to 32-bit colour.
    const D3DFORMAT T = keyed || pal8 ? D3DFMT_A8R8G8B8 : gfmt;
    const bool cpuConvert = keyed || T != NativeFormat(fmt);
    if (cpuConvert && T != D3DFMT_A8R8G8B8 && T != D3DFMT_X8R8G8B8) return nullptr;
    if (pal8 && !t->palPass.Shader(d)) return nullptr;
    if (keyed && !pal8 && !t->keyPs && FAILED(d->CreatePixelShader(kKeyPs, &t->keyPs))) {
        t->keyPs = nullptr;
        return nullptr;
    }
    RtLevels levels = {gpu, d, t, fmt, look, look.pal ? look.pal->entries : chain[0]->dd->defaultPalette, cpuConvert};
    if (!levels.Texture(chain[0]->buf, UINT(n), T) || !levels.Looks(n)) return nullptr;
    for (size_t i = 0; i < n; i++) {
        Buffer* b = chain[i]->buf;
        D3DSURFACE_DESC ld;
        if (FAILED(t->rtTex->GetLevelDesc(UINT(i), &ld)) || UINT(b->w) != ld.Width || UINT(b->h) != ld.Height ||
            !(b->fmt == fmt))
            return nullptr;  // (a level given another size or format since: the CPU path copes)
        if (!(NewestOnGpu(b) ? levels.FromGpu(i, b) : levels.FromCpu(i, b))) return nullptr;
    }
    static bool loggedKeyed, loggedPal, loggedMip;  // Gpu lock
    if (keyed && !loggedKeyed) {
        loggedKeyed = true;
        DD2D9_LOG("Direct3D: a colour-keyed render-target texture copied on the GPU");
    }
    if (pal8 && !loggedPal) {
        loggedPal = true;
        DD2D9_LOG("Direct3D: a palettized render-target texture copied on the GPU (its colours through its palette)");
    }
    if (n > 1 && !loggedMip) {
        loggedMip = true;
        DD2D9_LOG("Direct3D: a mipmapped render-target texture copied on the GPU");
    }
    return t->rtTex;
}

// The texture's GPU copy, uploaded where the CPU copy changed. Gpu lock held.
IDirect3DBaseTexture9* EnsureTex(Gpu& gpu, IDirect3DDevice9* d, Surface* s, bool colorKey) {
    if (s->gpuTex && s->gpuTex->gpu != &gpu) return nullptr;
    if (!s->gpuTex) s->gpuTex = NewOwner<GpuTex>(gpu, s);
    GpuTex* t = s->gpuTex;
    if (s->desc.ddsCaps.dwCaps2 & DDSCAPS2_CUBEMAP) return EnsureCube(gpu, d, s, colorKey);
    struct Chain {  // the mip levels, at most 16 (no allocation per bound texture per draw)
        Surface* l[16];
        size_t n = 0;
        size_t size() const { return n; }
        Surface* operator[](size_t i) const { return l[i]; }
    } chain;
    for (Surface* l = s; l && chain.n < 16; l = l->NextMipLevel()) chain.l[chain.n++] = l;
    const TexLook look(s, colorKey);
    const bool keyed = look.keyed;
    const DWORD key = look.key;
    // Levels rendered into by Direct3D and not touched by the CPU since: copied on the GPU.
    if (IDirect3DTexture9* rt = RtTexture(gpu, d, t, chain.l, chain.n, s->buf->fmt, look)) {
        t->levelBufs.assign(chain.size(), nullptr);  // the copies from the CPU are behind now
        t->alt.levelBufs.assign(t->alt.levelBufs.size(), nullptr);
        t->shownKeyed = keyed;
        return rt;
    }
    bool all = false;
    // The colour key turned on or off since: the other copy, made now if there is none (or
    // none for this state); the one in use kept for the next change back.
    if (t->tex.tex && keyed != t->keyed) {
        if (t->alt.tex.tex && t->alt.keyed != keyed) t->DropAlt();
        t->SwapAlt();
    }
    // (Made with GPU mipmaps and given alpha since, by a palette with alpha: made again without.)
    if (!t->tex.tex || t->levels != chain.size() || keyed != t->keyed || t->w != s->buf->w || t->h != s->buf->h ||
        !(t->made == s->buf->fmt) || (t->autogen && TextureHasAlpha(s))) {
        t->Drop();
        t->PickFormat(s->buf->fmt, keyed);
        // mipmaps=on: a texture the game gave one level, made with the rest by the GPU. Not
        // cut-outs, colour-keyed or with an alpha channel (the transparent texels blur into
        // the smaller levels: dark fringes and lines in the distance, NFS III's corn), not
        // block-compressed ones (D3D9 can't), not 1x1.
        HRESULT hr = E_FAIL;
        t->autogen = false;
        if (g_config.mipmaps && chain.size() == 1 && !keyed && !TextureHasAlpha(s) && !s->buf->fmt.fourcc && !s->buf->fmt.bump &&
            (s->buf->w > 1 || s->buf->h > 1) &&
            CanAutogen(d, t->fmt)) {
            hr = MakeKept(gpu, d, s->buf->w, s->buf->h, 1, true, t->fmt, &t->tex);
            t->autogen = SUCCEEDED(hr);
            static bool logged;  // Gpu lock
            if (t->autogen && !logged) {
                logged = true;
                DD2D9_LOG("mipmaps: the GPU makes the smaller levels of textures that have none");
            }
        }
        if (!t->autogen)
            hr = MakeKept(gpu, d, s->buf->w, s->buf->h, UINT(chain.size()), false, t->fmt, &t->tex);
        if (FAILED(hr) && t->FallBack(s->buf->fmt)) {
            t->autogen = false;
            hr = MakeKept(gpu, d, s->buf->w, s->buf->h, UINT(chain.size()), false, t->fmt, &t->tex);
        }
        if (FAILED(hr)) {
            DD2D9_LOG("Direct3D: texture %dx%d, %u levels (format %d) failed: 0x%08lx", s->buf->w, s->buf->h,
                      unsigned(chain.size()), int(t->fmt), hr);
            return nullptr;
        }
        t->levels = UINT(chain.size());
        t->w = s->buf->w;
        t->h = s->buf->h;
        t->made = s->buf->fmt;
        all = true;
    }
    if (look.Differs(*t)) all = true;
    t->levelBufs.resize(chain.size(), nullptr);
    t->levelSerials.resize(chain.size(), 0);
    const PALETTEENTRY* entries = look.pal ? look.pal->entries : s->dd->defaultPalette;
    IDirect3DTexture9* const to = t->tex.Written();
    bool wrote = false;
    for (UINT i = 0; i < chain.size(); i++) {
        Buffer* b = chain[i]->buf;
        // Rendered into by Direct3D (a render target used as a texture): read back first.
        if (b->gpu && b->cpuStale && b->gpu->surf) ReadBack(gpu, d, b->gpu);
        if (!all && t->levelBufs[i] == b && t->levelSerials[i] == b->cpuSerial) continue;
        D3DSURFACE_DESC ld;
        // A level given another size since (SetSurfaceDesc on a lower level): not written
        // past the GPU level's rows.
        if (FAILED(to->GetLevelDesc(i, &ld)) || UINT(b->w) > ld.Width || UINT(b->h) > ld.Height ||
            !(b->fmt == s->buf->fmt))
            continue;
        D3DLOCKED_RECT lr;
        if (FAILED(to->LockRect(i, &lr, nullptr, 0))) continue;
        WriteLevel(b, lr, entries, t->convert, keyed, key, PaletteHasAlpha(look.pal));
        to->UnlockRect(i);
        if (i) to->AddDirtyRect(nullptr);  // (Direct3D 9 notices the first level's writing only)
        wrote = true;
        t->levelBufs[i] = b;
        t->levelSerials[i] = b->cpuSerial;
    }
    if (wrote) {
        if (!t->tex.Send(d)) t->levelBufs.assign(t->levelBufs.size(), nullptr);  // (sent again next time)
        if (t->autogen) t->tex.tex->GenerateMipSubLevels();
    }
    look.Record(t);
    return t->tex.tex;
}

IDirect3DTexture9* EnsurePalIndex(Gpu& gpu, IDirect3DDevice9* d, Surface* s, bool colorKey, IDirect3DTexture9** palette) {
    const Format& f = s->buf->fmt;
    if (!f.pal8 || s->NextMipLevel() || (s->desc.ddsCaps.dwCaps2 & DDSCAPS2_CUBEMAP)) return nullptr;
    if (s->gpuTex && s->gpuTex->gpu != &gpu) return nullptr;
    Buffer* b = s->buf;
    if (b->gpu && b->cpuStale && b->gpu->surf) return nullptr;  // (drawn into by Direct3D: EnsureTex's copy, on the GPU)
    if (!s->gpuTex) s->gpuTex = NewOwner<GpuTex>(gpu, s);
    GpuTex* t = s->gpuTex;
    D3DSURFACE_DESC ld;
    if (t->idx.tex && (FAILED(t->idx.tex->GetLevelDesc(0, &ld)) || ld.Width != UINT(b->w) || ld.Height != UINT(b->h))) t->DropIdx();
    if (!t->idx.tex) {
        if (FAILED(MakeKept(gpu, d, b->w, b->h, 1, false, D3DFMT_L8, &t->idx)) ||
            FAILED(MakeKept(gpu, d, 256, 1, 1, false, D3DFMT_A8R8G8B8, &t->idxPal))) {
            t->DropIdx();
            return nullptr;
        }
        t->idxBuf = nullptr;
        static bool logged;  // (Gpu lock)
        if (!logged) {
            logged = true;
            DD2D9_LOG("Direct3D: 8-bit textures as their indices and palette, looked up by the pixel shader (gpups)");
        }
    }
    if (t->idxBuf != b || t->idxSerial != b->cpuSerial) {
        D3DLOCKED_RECT lr;
        if (FAILED(t->idx.Written()->LockRect(0, &lr, nullptr, 0))) return nullptr;
        for (int y = 0; y < b->h; y++) memcpy(static_cast<uint8_t*>(lr.pBits) + size_t(y) * lr.Pitch, b->Row(y), size_t(b->w));
        t->idx.Written()->UnlockRect(0);
        if (!t->idx.Send(d)) return nullptr;
        t->idxBuf = b;
        t->idxSerial = b->cpuSerial;
    }
    const TexLook look(s, colorKey);
    if (!t->idxPalMade || look.pal != t->idxPalOf || (look.pal && look.pal->version != t->idxPalVersion) ||
        look.keyed != t->idxKeyed || look.key != t->idxKey) {
        D3DLOCKED_RECT lr;
        if (FAILED(t->idxPal.Written()->LockRect(0, &lr, nullptr, 0))) return nullptr;
        uint8_t all[256];
        for (int i = 0; i < 256; i++) all[i] = uint8_t(i);
        const PALETTEENTRY* entries = look.pal ? look.pal->entries : s->dd->defaultPalette;
        RowConverter(f, entries, look.keyed, look.key, PaletteHasAlpha(look.pal)).Run(all, static_cast<uint32_t*>(lr.pBits), 256);
        t->idxPal.Written()->UnlockRect(0);
        if (!t->idxPal.Send(d)) return nullptr;
        t->idxPalOf = look.pal;
        t->idxPalVersion = look.pal ? look.pal->version : 0;
        t->idxKeyed = look.keyed;
        t->idxKey = look.key;
        t->idxPalMade = true;
    }
    t->shownKeyed = look.keyed;
    *palette = t->idxPal.tex;
    return t->idx.tex;
}

bool EnsureYuvTex(Gpu& gpu, IDirect3DDevice9* d, Surface* s, IDirect3DTexture9* out[3]) {
    Buffer* b = s->buf;
    if (!b->fmt.Yuv() && !b->fmt.Planar()) return false;
    if (s->gpuTex && s->gpuTex->gpu != &gpu) return false;
    if (!s->gpuTex) s->gpuTex = NewOwner<GpuTex>(gpu, s);
    GpuTex* t = s->gpuTex;
    const int w = b->w, h = b->h, cw = (w + 1) / 2, ch = b->fmt.Planar() ? (h + 1) / 2 : h;
    if (!t->yuv[0] || !t->yuv[1] || !t->yuv[2] || t->yuvW != w || t->yuvH != h || t->yuvCw != cw || t->yuvCh != ch) {
        t->DropYuv();
        const int ws[3] = {w, cw, cw}, hs[3] = {h, ch, ch};
        for (int i = 0; i < 3; i++) {
            if (FAILED(d->CreateTexture(ws[i], hs[i], 1, D3DUSAGE_DYNAMIC, D3DFMT_L8, D3DPOOL_DEFAULT, &t->yuv[i], nullptr)) &&
                FAILED(d->CreateTexture(ws[i], hs[i], 1, 0, D3DFMT_L8, D3DPOOL_MANAGED, &t->yuv[i], nullptr))) {
                t->DropYuv();
                return false;
            }
        }
        t->yuvW = w;
        t->yuvH = h;
        t->yuvCw = cw;
        t->yuvCh = ch;
    }
    if (t->yuvBuf != b || t->yuvSerial != b->cpuSerial) {
        D3DLOCKED_RECT lr[3];
        D3DSURFACE_DESC sd;
        const DWORD lockFlag = (SUCCEEDED(t->yuv[0]->GetLevelDesc(0, &sd)) && sd.Pool == D3DPOOL_DEFAULT) ? D3DLOCK_DISCARD : 0;
        for (int i = 0; i < 3; i++) {
            if (FAILED(t->yuv[i]->LockRect(0, &lr[i], nullptr, lockFlag))) {
                for (int k = 0; k < i; k++) t->yuv[k]->UnlockRect(0);
                return false;
            }
        }
        ExtractYuvPlanes(b, -1, static_cast<uint8_t*>(lr[0].pBits), lr[0].Pitch, static_cast<uint8_t*>(lr[1].pBits), lr[1].Pitch,
                         static_cast<uint8_t*>(lr[2].pBits), lr[2].Pitch);
        for (int i = 0; i < 3; i++) t->yuv[i]->UnlockRect(0);
        t->yuvBuf = b;
        t->yuvSerial = b->cpuSerial;
    }
    for (int i = 0; i < 3; i++) out[i] = t->yuv[i];
    return true;
}

void GpuSurfaceGone(Surface* s) {
    GpuTex* t = s->gpuTex;
    s->gpuTex = nullptr;
    if (t->gpu) {
        GpuGuard l(*t->gpu);
        t->DropAll();
        t->gpu->RemoveOwner(t);
    }
    delete t;
}

}  // namespace dd2d9
