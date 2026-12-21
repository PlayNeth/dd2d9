// The presenter's GPU passes over a frame: the gamma ramp, the colour controls, sharp bilinear
// scaling, and the draw call for overlay tools (see presenter.h).
#include "objects.h"
#include "gpu.h"

#include <d3d9.h>
#include "quadpass.h"

#include <cmath>

namespace dd2d9 {

// ps_2_0: each channel of s0 looked up in s1, a 256x1 ramp (texel i = the ramp's red, green
// and blue for i). Assembled from:
//   def c0, 255/256, 0.5/256, 0.5, 1 / dcl t0.xy / dcl_2d s0 / dcl_2d s1 / texld r0, t0, s0
//   r1..r3 = (r0.x|y|z * c0.x + c0.y, 0.5) / texld r4..r6, r1..r3, s1
//   oC0 = (r4.x, r5.y, r6.z, 1)
static const DWORD kGammaPs[] = {0xffff0200, 0x0200001f, 0x80000000, 0xb0030000, 0x0200001f, 0x90000000, 0xa00f0800, 0x0200001f, 0x90000000, 0xa00f0801, 0x05000051, 0xa00f0000, 0x3f7f0000, 0x3b000000, 0x3f000000, 0x3f800000, 0x03000042, 0x800f0000, 0xb0e40000, 0xa0e40800, 0x02000001, 0x800f0001, 0xa0aa0000, 0x02000001, 0x800f0002, 0xa0aa0000, 0x02000001, 0x800f0003, 0xa0aa0000, 0x04000004, 0x80010001, 0x80000000, 0xa0000000, 0xa0550000, 0x04000004, 0x80010002, 0x80550000, 0xa0000000, 0xa0550000, 0x04000004, 0x80010003, 0x80aa0000, 0xa0000000, 0xa0550000, 0x03000042, 0x800f0004, 0x80e40001, 0xa0e40801, 0x03000042, 0x800f0005, 0x80e40002, 0xa0e40801, 0x03000042, 0x800f0006, 0x80e40003, 0xa0e40801, 0x02000001, 0x800f0007, 0xa0ff0000, 0x02000001, 0x80010007, 0x80000004, 0x02000001, 0x80020007, 0x80550005, 0x02000001, 0x80040007, 0x80aa0006, 0x02000001, 0x800f0800, 0x80e40007, 0x0000ffff};

// The frame (src's rectangle r) with the gamma ramp applied, or null (shown without it).
// Gpu lock held, outside a scene. The device's state is a GpuContext's: what this changes
// is put back after (SavedDeviceState).
IDirect3DSurface9* Presenter::ApplyGammaGpu(IDirect3DDevice9* d, IDirect3DSurface9* src, const RECT& r) {
    if (gammaFailed_ || gammaLutFailed_) return nullptr;
    const UINT w = UINT(r.right - r.left), h = UINT(r.bottom - r.top);
    if (!gammaPs_ && FAILED(d->CreatePixelShader(kGammaPs, &gammaPs_))) {
        gammaPs_ = nullptr;
        gammaFailed_ = true;
        DD2D9_LOG("gamma: no pixel shader (the CPU applies the ramp, Direct3D frames read back for it)");
        return nullptr;
    }
    if (!gammaLutTex_ && FAILED(d->CreateTexture(256, 1, 1, 0, D3DFMT_X8R8G8B8, D3DPOOL_MANAGED, &gammaLutTex_, nullptr))) {
        gammaLutTex_ = nullptr;
        gammaLutFailed_ = true;
        DD2D9_LOG("gamma: no ramp texture (the CPU applies the ramp, Direct3D frames read back for it)");
        return nullptr;
    }
    if (gammaW_ != w || gammaH_ != h || !gammaSrc_ || !gammaOut_) {
        if (gammaFail_.Is(w, h)) return nullptr;  // (not tried again every frame)
        if (gammaSrc_) gammaSrc_->Release();
        if (gammaOut_) gammaOut_->Release();
        gammaSrc_ = nullptr;
        gammaOut_ = nullptr;
        gammaW_ = gammaH_ = 0;
        if (FAILED(d->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &gammaSrc_, nullptr)) ||
            FAILED(d->CreateRenderTarget(w, h, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &gammaOut_, nullptr))) {
            if (gammaSrc_) gammaSrc_->Release();
            gammaSrc_ = nullptr;
            gammaOut_ = nullptr;
            gammaFail_.Set(w, h);
            return nullptr;
        }
        gammaW_ = w;
        gammaH_ = h;
    }
    EnterCriticalSection(&gammaLock_);
    if (gammaTexVersion_ != gammaVersion_) {
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(gammaLutTex_->LockRect(0, &lr, nullptr, 0))) {
            auto* t = static_cast<uint32_t*>(lr.pBits);
            for (int i = 0; i < 256; i++)
                t[i] = 0xFF000000u | (uint32_t(gammaLut_[0][i]) << 16) | (uint32_t(gammaLut_[1][i]) << 8) | gammaLut_[2][i];
            gammaLutTex_->UnlockRect(0);
            gammaTexVersion_ = gammaVersion_;
        }
    }
    LeaveCriticalSection(&gammaLock_);
    IDirect3DSurface9* level = nullptr;
    if (FAILED(gammaSrc_->GetSurfaceLevel(0, &level))) return nullptr;
    const bool copied = SUCCEEDED(d->StretchRect(src, &r, level, nullptr, D3DTEXF_POINT));
    level->Release();
    if (!copied) return nullptr;
    Gpu& gpu = dd_->GetGpu();
    QuadPass pass(gpu, d, gammaPs_);
    pass.Target(gammaOut_);
    pass.Texture(0, gammaSrc_);
    pass.Texture(1, gammaLutTex_);
    const bool drawn = pass.Draw(RECT{0, 0, LONG(w), LONG(h)}, 0, 0, 1, 1);
    gpu.CloseScene();
    return drawn ? gammaOut_ : nullptr;
}

// IDirectDrawColorControl's settings (the SDK's units) as a transform of RGB, through BT.601's
// luma and colour differences (Cb, Cr): contrast scales the picture (luma and colour alike),
// brightness lifts it (7.5 IRE, the default, by nothing; each IRE a hundredth of white),
// saturation scales the colour (none without DDCOLOR_COLORENABLE's 1), hue turns it. Sharpness
// and gamma (not reported in GetColorControls' flags) change nothing.
bool ColorTransformOf(const DDCOLORCONTROL& c, ColorTransform* out) {
    *out = ColorTransform();
    const double brightness = (c.lBrightness - 750) / 10000.0, contrast = c.lContrast / 10000.0;
    const double saturation = c.lColorEnable ? c.lSaturation / 10000.0 : 0.0, hue = c.lHue * 3.14159265358979323846 / 180.0;
    if (!brightness && contrast == 1.0 && saturation == 1.0 && !hue) return false;
    const double kr = 0.299, kg = 0.587, kb = 0.114, ku = 2 * (1 - kb), kv = 2 * (1 - kr);
    const double hc = std::cos(hue) * saturation, hs = std::sin(hue) * saturation;
    for (int in = 0; in < 3; in++) {  // each input channel's column
        const double rgb[3] = {in == 0 ? 1.0 : 0.0, in == 1 ? 1.0 : 0.0, in == 2 ? 1.0 : 0.0};
        const double y = kr * rgb[0] + kg * rgb[1] + kb * rgb[2];
        const double cb = (rgb[2] - y) / ku, cr = (rgb[0] - y) / kv;
        const double cb2 = (cb * hc - cr * hs) * contrast, cr2 = (cb * hs + cr * hc) * contrast, y2 = y * contrast;
        const double r = y2 + kv * cr2, b = y2 + ku * cb2, g = (y2 - kr * r - kb * b) / kg;
        out->m[0][in] = float(r);
        out->m[1][in] = float(g);
        out->m[2][in] = float(b);
    }
    for (int k = 0; k < 3; k++) out->m[k][3] = float(brightness);
    return true;
}

// The transform as kColorPs makes it, in 16.16 fixed point: each output channel the sum of
// three table entries (an input channel's 0..255 times its factor) and its offset, rounded to
// the nearest and clamped to 0..255, as the shader's result is stored in X8R8G8B8.
void Presenter::ApplyColorCpu(uint32_t* p, int pitch, int w, int h, const ColorTransform& t) {
    int32_t table[3][3][256], offset[3];
    for (int c = 0; c < 3; c++) {
        for (int k = 0; k < 3; k++)
            for (int v = 0; v < 256; v++) table[c][k][v] = int32_t(std::lround(double(t.m[c][k]) * v * 65536.0));
        offset[c] = int32_t(std::lround(double(t.m[c][3]) * 255.0 * 65536.0)) + 32768;
    }
    auto channel = [](int32_t sum) { return uint32_t(sum <= 0 ? 0 : sum >= (255 << 16) ? 255 : sum >> 16); };
    for (int y = 0; y < h; y++, p += pitch)
        for (int x = 0; x < w; x++) {
            const uint32_t v = p[x], r = (v >> 16) & 0xFF, g = (v >> 8) & 0xFF, b = v & 0xFF;
            uint32_t out = v & 0xFF000000u;
            for (int c = 0; c < 3; c++)
                out |= channel(table[c][0][r] + table[c][1][g] + table[c][2][b] + offset[c]) << (16 - 8 * c);
            p[x] = out;
        }
}

// ps_2_0: s0 through the colour transform, c0..c2 its rows (ColorTransform). Assembled from:
//   def c3, 0, 1, 0, 0 / dcl t0.xy / dcl_2d s0 / mov r1, c3.x / texld r0, t0, s0 / r0.w = 1
//   r1.x..z = dp4(r0, c0..c2) / r1.w = 1 / oC0 = r1
static const DWORD kColorPs[] = {0xffff0200, 0x0200001f, 0x80000000, 0xb0030000, 0x0200001f, 0x90000000, 0xa00f0800, 0x05000051, 0xa00f0003, 0x00000000, 0x3f800000, 0x00000000, 0x00000000, 0x02000001, 0x800f0001, 0xa0000003, 0x03000042, 0x800f0000, 0xb0e40000, 0xa0e40800, 0x02000001, 0x80080000, 0xa0550003, 0x03000009, 0x80010001, 0x80e40000, 0xa0e40000, 0x03000009, 0x80020001, 0x80e40000, 0xa0e40001, 0x03000009, 0x80040001, 0x80e40000, 0xa0e40002, 0x02000001, 0x80080001, 0xa0550003, 0x02000001, 0x800f0800, 0x80e40001, 0x0000ffff};

// The frame (src's rectangle r) through the colour transform, or null (shown without it). Gpu
// lock held, outside a scene; the device's state put back after, as ApplyGammaGpu.
IDirect3DSurface9* Presenter::ApplyColorGpu(IDirect3DDevice9* d, IDirect3DSurface9* src, const RECT& r, const ColorTransform& t) {
    if (colorFailed_) return nullptr;
    const UINT w = UINT(r.right - r.left), h = UINT(r.bottom - r.top);
    if (!colorPs_ && FAILED(d->CreatePixelShader(kColorPs, &colorPs_))) {
        colorPs_ = nullptr;
        colorFailed_ = true;
        DD2D9_LOG("colour controls: no pixel shader (the CPU applies the primary's, Direct3D frames read back for them)");
        return nullptr;
    }
    if (colorW_ != w || colorH_ != h || !colorSrc_ || !colorOut_) {
        if (colorFail_.Is(w, h)) return nullptr;  // (not tried again every frame)
        if (colorSrc_) colorSrc_->Release();
        if (colorOut_) colorOut_->Release();
        colorSrc_ = nullptr;
        colorOut_ = nullptr;
        colorW_ = colorH_ = 0;
        if (FAILED(d->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &colorSrc_, nullptr)) ||
            FAILED(d->CreateRenderTarget(w, h, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &colorOut_, nullptr))) {
            if (colorSrc_) colorSrc_->Release();
            colorSrc_ = nullptr;
            colorOut_ = nullptr;
            colorFail_.Set(w, h);
            return nullptr;
        }
        colorW_ = w;
        colorH_ = h;
    }
    IDirect3DSurface9* level = nullptr;
    if (FAILED(colorSrc_->GetSurfaceLevel(0, &level))) return nullptr;
    const bool copied = SUCCEEDED(d->StretchRect(src, &r, level, nullptr, D3DTEXF_POINT));
    level->Release();
    if (!copied) return nullptr;
    Gpu& gpu = dd_->GetGpu();
    QuadPass pass(gpu, d, colorPs_);
    pass.Target(colorOut_);
    pass.Texture(0, colorSrc_);
    d->SetPixelShaderConstantF(0, &t.m[0][0], 3);
    const bool drawn = pass.Draw(RECT{0, 0, LONG(w), LONG(h)}, 0, 0, 1, 1);
    gpu.CloseScene();
    return drawn ? colorOut_ : nullptr;
}

// filter=sharp without pixel shaders: the frame enlarged by a whole factor (a render
// target: StretchRect filters only into one).
bool Presenter::EnsurePrescaled(IDirect3DDevice9* d, UINT w, UINT h) {
    if (prescaled_ && preW_ == w && preH_ == h) return true;
    if (preFail_.Is(w, h)) return false;  // (not tried again every frame)
    if (prescaled_) prescaled_->Release();
    prescaled_ = nullptr;
    preW_ = preH_ = 0;
    if (FAILED(d->CreateRenderTarget(w, h, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &prescaled_, nullptr))) {
        prescaled_ = nullptr;
        preFail_.Set(w, h);
        return false;
    }
    preW_ = w;
    preH_ = h;
    return true;
}

// ps_2_0, sharp bilinear: within each source pixel, flat colour, blended with the neighbour
// only over the last output pixel at its edge (libretro's sharp-bilinear-simple). Any
// enlargement, whole or not. c0 = source size, c1 = 0.5 - 0.5/scale (the flat region's
// half-width), c5 = -c1, c2 = scale, c3 = 1/source size. Assembled from:
//   def c4, 0.5, 0, -0.5, 0 / dcl t0 / dcl_2d s0 / mov r0..r3, c4.y
//   r0.xy = t0 * c0 (the texel position) / r1.xy = frc(r0) / r0.xy -= r1 / r1.xy += c4.z
//   r2.xy = min(max(r1, c5), c1) / r1.xy = (r1 - r2) * c2 + c4.x / r3.xy = (r0 + r1) * c3
//   texld r0, r3, s0 / oC0 = r0
// Written to stay clear of everything Windows' ps_2_0 validator may refuse (Wine checks
// none of it): every register set whole before it is read, no negated constants, one
// constant per instruction, the texture coordinate declared whole.
static const DWORD kSharpPs[] = {0xffff0200,0x0200001f,0x80000000,0xb00f0000,0x0200001f,0x90000000,
0xa00f0800,0x05000051,0xa00f0004,0x3f000000,0x00000000,0xbf000000,
0x00000000,0x02000001,0x800f0000,0xa0550004,0x02000001,0x800f0001,
0xa0550004,0x02000001,0x800f0002,0xa0550004,0x02000001,0x800f0003,
0xa0550004,0x03000005,0x80030000,0xb0e40000,0xa0e40000,0x02000013,
0x80030001,0x80e40000,0x03000002,0x80030000,0x80e40000,0x81e40001,
0x03000002,0x80030001,0x80e40001,0xa0aa0004,0x0300000b,0x80030002,
0x80e40001,0xa0e40005,0x0300000a,0x80030002,0x80e40002,0xa0e40001,
0x03000002,0x80030001,0x80e40001,0x81e40002,0x03000005,0x80030001,
0x80e40001,0xa0e40002,0x03000002,0x80030001,0x80e40001,0xa0000004,
0x03000002,0x80030000,0x80e40000,0x80e40001,0x03000005,0x80030003,
0x80e40000,0xa0e40003,0x03000042,0x800f0000,0x80e40003,0xa0e40800,
0x02000001,0x800f0800,0x80e40000,0x0000ffff,
};

// The frame (src's rectangle r) drawn into bb's rectangle dst through kSharpPs; false when it
// can't be (no pixel shaders), for plain linear filtering. Gpu lock held, outside a scene.
bool Presenter::DrawSharp(IDirect3DDevice9* d, IDirect3DSurface9* src, const RECT& r, IDirect3DSurface9* bb, const RECT& dst) {
    if (sharpFailed_) return false;
    const UINT w = UINT(r.right - r.left), h = UINT(r.bottom - r.top);
    if (!sharpPs_) {
        const HRESULT hr = d->CreatePixelShader(kSharpPs, &sharpPs_);
        if (FAILED(hr)) {
            sharpPs_ = nullptr;
            sharpFailed_ = true;
            D3DCAPS9 caps = {};
            d->GetDeviceCaps(&caps);
            DD2D9_LOG("filter=sharp: no pixel shader (0x%08lx; the device: pixel shaders %lu.%lu), point scaling then "
                      "linear instead",
                      hr, static_cast<unsigned long>((caps.PixelShaderVersion >> 8) & 0xFF),
                      static_cast<unsigned long>(caps.PixelShaderVersion & 0xFF));
            return false;
        }
    }
    if (!sharpTex_ || sharpW_ != w || sharpH_ != h) {
        if (sharpFail_.Is(w, h)) return false;  // (not tried again every frame)
        if (sharpTex_) sharpTex_->Release();
        sharpTex_ = nullptr;
        sharpW_ = sharpH_ = 0;
        if (FAILED(d->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &sharpTex_, nullptr))) {
            sharpTex_ = nullptr;
            sharpFail_.Set(w, h);
            return false;
        }
        sharpW_ = w;
        sharpH_ = h;
    }
    IDirect3DSurface9* level = nullptr;
    if (FAILED(sharpTex_->GetSurfaceLevel(0, &level))) return false;
    d->StretchRect(src, &r, level, nullptr, D3DTEXF_POINT);
    level->Release();
    Gpu& gpu = dd_->GetGpu();
    QuadPass pass(gpu, d, sharpPs_);
    pass.Target(bb);
    pass.Texture(0, sharpTex_, D3DTEXF_LINEAR);
    const float dw = float(dst.right - dst.left), dh = float(dst.bottom - dst.top);
    const float sx = dw / float(w), sy = dh / float(h);
    const float rx = 0.5f - 0.5f / sx, ry = 0.5f - 0.5f / sy;
    const float c[6][4] = {{float(w), float(h), 0, 0}, {rx, ry, 0, 0}, {sx, sy, 0, 0},
                           {1.0f / float(w), 1.0f / float(h), 0, 0}, {0.5f, 0, -0.5f, 0}, {-rx, -ry, 0, 0}};
    d->SetPixelShaderConstantF(0, &c[0][0], 6);
    pass.Draw(dst, 0, 0, 1, 1);
    gpu.CloseScene();
    return true;
}

// ps_2_0: L8 palette index (s0) looked up in 256x1 X8R8G8B8 palette+gamma LUT (s1).
// Assembled from the same validated subset as kGammaPs:
//   dcl t0.xy / dcl_2d s0 / dcl_2d s1 / def c0, 255/256, 0.5/256, 0.5, 1
//   texld r0, t0, s0 / mov r1, c0.zzzz / mad r1.x, r0.x, c0.x, c0.y
//   texld r4, r1, s1 / mov oC0, r4
static const DWORD kPal8PresentPs[] = {
    0xffff0200,
    0x0200001f, 0x80000000, 0xb0030000,
    0x0200001f, 0x90000000, 0xa00f0800,
    0x0200001f, 0x90000000, 0xa00f0801,
    0x05000051, 0xa00f0000, 0x3f7f0000, 0x3b000000, 0x3f000000, 0x3f800000,
    0x03000042, 0x800f0000, 0xb0e40000, 0xa0e40800,
    0x02000001, 0x800f0001, 0xa0aa0000,
    0x04000004, 0x80010001, 0x80000000, 0xa0000000, 0xa0550000,
    0x03000042, 0x800f0004, 0x80e40001, 0xa0e40801,
    0x02000001, 0x800f0800, 0x80e40004,
    0x0000ffff};

int Presenter::Native16Index(const Format& f) {
    if (f.pal8 || f.bpp != 16 || f.a) return -1;
    if (f.r == 0xF800 && f.g == 0x07E0 && f.b == 0x001F) return 0;
    if (f.r == 0x7C00 && f.g == 0x03E0 && f.b == 0x001F) return 1;
    return -1;
}

bool Presenter::EnsureConvOut(IDirect3DDevice9* d, UINT w, UINT h) {
    if (convOut_ && convOutW_ == w && convOutH_ == h) return true;
    if (convOut_) convOut_->Release();
    convOut_ = nullptr;
    convOutW_ = convOutH_ = 0;
    if (FAILED(d->CreateRenderTarget(w, h, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &convOut_, nullptr))) {
        convOut_ = nullptr;
        return false;
    }
    convOutW_ = w;
    convOutH_ = h;
    return true;
}

IDirect3DSurface9* Presenter::PresentPal8Gpu(IDirect3DDevice9* d, const Buffer* bufId, unsigned serial,
                                             const PALETTEENTRY (&pal)[256], const uint8_t* raw, int rawPitch,
                                             const RECT& src, const RECT& area, bool fullUpload,
                                             const uint8_t (&gamma)[3][256], DWORD gammaVersion) {
    if (pal8Failed_) return nullptr;
    const UINT w = UINT(src.right - src.left), h = UINT(src.bottom - src.top);
    if (pal8Fail_.Is(w, h)) return nullptr;
    if (!pal8Ps_ && FAILED(d->CreatePixelShader(kPal8PresentPs, &pal8Ps_))) {
        pal8Ps_ = nullptr;
        pal8Failed_ = true;
        DD2D9_LOG("presenter: no pixel shader for 8-bit conversion (converting on the CPU instead)");
        return nullptr;
    }
    if (!palLutTex_ && FAILED(d->CreateTexture(256, 1, 1, 0, D3DFMT_X8R8G8B8, D3DPOOL_MANAGED, &palLutTex_, nullptr))) {
        palLutTex_ = nullptr;
        pal8Failed_ = true;
        return nullptr;
    }
    if (!palIdxTex_ || palIdxW_ != w || palIdxH_ != h) {
        if (palIdxTex_) palIdxTex_->Release();
        palIdxTex_ = nullptr;
        palIdxW_ = palIdxH_ = 0;
        palIdxBuf_ = nullptr;
        palIdxSerial_ = 0;
        if (FAILED(d->CreateTexture(w, h, 1, 0, D3DFMT_L8, D3DPOOL_MANAGED, &palIdxTex_, nullptr))) {
            palIdxTex_ = nullptr;
            pal8Fail_.Set(w, h);
            return nullptr;
        }
        palIdxW_ = w;
        palIdxH_ = h;
        fullUpload = true;
    }
    if (!EnsureConvOut(d, w, h)) {
        pal8Fail_.Set(w, h);
        return nullptr;
    }
    const bool newBuf = palIdxBuf_ != bufId;
    if (fullUpload || newBuf || palIdxSerial_ != serial) {
        const RECT up = (fullUpload || newBuf) ? src : area;
        const RECT dst = {up.left - src.left, up.top - src.top, up.right - src.left, up.bottom - src.top};
        if (!IsRectEmpty(&dst)) {
            D3DLOCKED_RECT lr;
            if (FAILED(palIdxTex_->LockRect(0, &lr, (fullUpload || newBuf) ? nullptr : &dst, 0))) return nullptr;
            const LONG cw = up.right - up.left, ch = up.bottom - up.top;
            const uint8_t* const from = raw + size_t(up.top - src.top) * rawPitch + size_t(up.left - src.left);
            for (LONG y = 0; y < ch; y++)
                memcpy(static_cast<uint8_t*>(lr.pBits) + size_t(y) * lr.Pitch, from + size_t(y) * rawPitch, size_t(cw));
            palIdxTex_->UnlockRect(0);
        }
        palIdxBuf_ = bufId;
        palIdxSerial_ = serial;
    }
    if (!palLutValid_ || palLutGammaVer_ != gammaVersion || memcmp(palLutShown_, pal, sizeof(pal)) != 0) {
        D3DLOCKED_RECT lr;
        if (FAILED(palLutTex_->LockRect(0, &lr, nullptr, 0))) return nullptr;
        auto* t = static_cast<uint32_t*>(lr.pBits);
        for (int i = 0; i < 256; i++)
            t[i] = 0xFF000000u | (uint32_t(gamma[0][pal[i].peRed]) << 16) |
                   (uint32_t(gamma[1][pal[i].peGreen]) << 8) | gamma[2][pal[i].peBlue];
        palLutTex_->UnlockRect(0);
        memcpy(palLutShown_, pal, sizeof(pal));
        palLutGammaVer_ = gammaVersion;
        palLutValid_ = true;
    }
    Gpu& gpu = dd_->GetGpu();
    const bool wasDrew = gpu.DrewSincePresent();
    QuadPass pass(gpu, d, pal8Ps_);
    pass.Target(convOut_);
    pass.Texture(0, palIdxTex_, D3DTEXF_POINT);
    pass.Texture(1, palLutTex_, D3DTEXF_POINT);
    const bool drawn = pass.Draw(RECT{0, 0, LONG(w), LONG(h)}, 0, 0, 1, 1);
    gpu.CloseScene();
    gpu.RestoreDrew(wasDrew);
    return drawn ? convOut_ : nullptr;
}

IDirect3DSurface9* Presenter::Present16Gpu(IDirect3DDevice9* d, const Format& sfmt, const uint8_t* raw, int rawPitch,
                                           const RECT& src, const RECT& area, bool fullUpload) {
    const int idx = Native16Index(sfmt);
    if (idx < 0 || conv16Support_[idx] == 0) return nullptr;
    const D3DFORMAT fmt = idx == 0 ? D3DFMT_R5G6B5 : D3DFMT_X1R5G5B5;
    if (conv16Support_[idx] < 0) {
        bool ok = false;
        IDirect3D9* d3d = nullptr;
        D3DDEVICE_CREATION_PARAMETERS cp = {};
        if (SUCCEEDED(d->GetCreationParameters(&cp)) && SUCCEEDED(d->GetDirect3D(&d3d))) {
            ok = SUCCEEDED(d3d->CheckDeviceFormatConversion(cp.AdapterOrdinal, cp.DeviceType, fmt, D3DFMT_X8R8G8B8));
            d3d->Release();
        }
        conv16Support_[idx] = ok ? 1 : 0;
        if (!ok) return nullptr;
    }
    const UINT w = UINT(src.right - src.left), h = UINT(src.bottom - src.top);
    if (!staging16_[0] || st16W_ != w || st16H_ != h || st16Fmt_ != int(fmt)) {
        for (int s = 0; s < kStaging16; s++) {
            if (staging16_[s]) staging16_[s]->Release();
            staging16_[s] = nullptr;
        }
        st16W_ = st16H_ = 0;
        st16Fmt_ = 0;
        st16Cur_ = 0;
        if (FAILED(d->CreateOffscreenPlainSurface(w, h, fmt, D3DPOOL_DEFAULT, &staging16_[0], nullptr))) {
            staging16_[0] = nullptr;
            conv16Support_[idx] = 0;
            return nullptr;
        }
        st16W_ = w;
        st16H_ = h;
        st16Fmt_ = int(fmt);
        fullUpload = true;
    }
    const RECT up = fullUpload ? src : area;
    const RECT dst = {up.left - src.left, up.top - src.top, up.right - src.left, up.bottom - src.top};
    if (IsRectEmpty(&dst)) return staging16_[st16Cur_];
    const bool whole = fullUpload || EqualRect(&up, &src);
    if (whole) {
        D3DLOCKED_RECT lr;
        int chosen = -1;
        // Pass 1: try any existing slot without blocking.
        for (int step = 1; step <= kStaging16; step++) {
            const int s = (st16Cur_ + step) % kStaging16;
            if (staging16_[s] && SUCCEEDED(staging16_[s]->LockRect(&lr, nullptr, D3DLOCK_DONOTWAIT))) {
                chosen = s;
                break;
            }
        }
        // Pass 2: lazily allocate another ring slot if all existing ones are busy.
        if (chosen < 0) {
            for (int s = 0; s < kStaging16; s++) {
                if (!staging16_[s]) {
                    if (SUCCEEDED(d->CreateOffscreenPlainSurface(w, h, fmt, D3DPOOL_DEFAULT, &staging16_[s], nullptr)) &&
                        SUCCEEDED(staging16_[s]->LockRect(&lr, nullptr, 0))) {
                        chosen = s;
                        break;
                    }
                    if (staging16_[s]) staging16_[s]->Release();
                    staging16_[s] = nullptr;
                    break;
                }
            }
        }
        // Pass 3: wait on the oldest slot (or current if it's the only one).
        if (chosen < 0) {
            const int next = (st16Cur_ + 1) % kStaging16;
            const int fallback = staging16_[next] ? next : st16Cur_;
            if (!staging16_[fallback] || FAILED(staging16_[fallback]->LockRect(&lr, nullptr, 0))) return nullptr;
            chosen = fallback;
        }
        const size_t rowBytes = size_t(w) * 2;
        for (UINT y = 0; y < h; y++)
            memcpy(static_cast<uint8_t*>(lr.pBits) + size_t(y) * lr.Pitch, raw + size_t(y) * rawPitch, rowBytes);
        staging16_[chosen]->UnlockRect();
        st16Cur_ = chosen;
        return staging16_[st16Cur_];
    }
    D3DLOCKED_RECT lr;
    if (FAILED(staging16_[st16Cur_]->LockRect(&lr, &dst, 0))) return nullptr;
    const LONG cw = up.right - up.left, ch = up.bottom - up.top;
    const size_t rowBytes = size_t(cw) * 2;
    const uint8_t* const from = raw + size_t(up.top - src.top) * rawPitch + size_t(up.left - src.left) * 2;
    for (LONG y = 0; y < ch; y++)
        memcpy(static_cast<uint8_t*>(lr.pBits) + size_t(y) * lr.Pitch, from + size_t(y) * rawPitch, rowBytes);
    staging16_[st16Cur_]->UnlockRect();
    return staging16_[st16Cur_];
}

// One draw call in a frame that had none, which draws nothing: RivaTuner (and other overlay
// tools) draws its overlay only into frames that had one, and a 2D game's are only copied into
// the back buffer (StretchRect): it showed in Direct3D games and with filter=sharp (a draw),
// not otherwise. A triangle of no area, colour writes off. Gpu lock held, outside a scene.
void DrawCall(Gpu& gpu, IDirect3DDevice9* d) {
    IDirect3DSurface9* bb = gpu.TargetBackBuffer();
    if (!bb) return;
    QuadPass pass(gpu, d, nullptr, D3DFVF_XYZRHW);
    pass.Target(bb);
    bb->Release();
    pass.State(D3DRS_COLORWRITEENABLE, 0);
    const float t[3][4] = {{0, 0, 0, 1}, {0, 0, 0, 1}, {0, 0, 0, 1}};
    pass.DrawUP(D3DPT_TRIANGLELIST, 1, t, sizeof(t[0]));
    gpu.CloseScene();
}

}  // namespace dd2d9
