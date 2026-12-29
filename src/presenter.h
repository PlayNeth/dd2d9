// The presenter: a DirectDraw object's thread showing its primary surface (presenter.cpp; its
// GPU passes in presentpass.cpp, its conversion in presentconv.cpp).
#pragma once
#include "presentpacer.h"
#include "common.h"
#include "gpu.h"
#include "gpukept.h"

#include <vector>

// Direct3D 9 types, defined in d3d9.h (only the presenter's and overlays' files include it).
struct IDirect3D9;
struct IDirect3DDevice9;
struct IDirect3DSurface9;
struct IDirect3DTexture9;
struct IDirect3DPixelShader9;

namespace dd2d9 {

class DDraw;
class Surface;
struct Buffer;
class OverlayGpu;
struct PaletteFrame;

bool AdapterIdentifier(DDDEVICEIDENTIFIER2* out);  // presenter.cpp

// IDirectDrawColorControl's settings as a colour transform (presentpass.cpp): each channel of
// the result m · (r, g, b, 1), in 0..1. ColorTransformOf: false for settings that change
// nothing (the defaults), the identity then.
struct ColorTransform {
    float m[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
};
bool ColorTransformOf(const DDCOLORCONTROL& c, ColorTransform* out);

// ---------------------------------------------------------------- Presenter
// A dedicated thread copies the primary surface into a D3D9 surface (converting
// 8/16/24/32-bit to X8R8G8B8), scales it into the game window and presents: through the
// DirectDraw object's shared device (gpu.h) and its swap chain on the window.
class Presenter final : public Gpu::Owner {
public:
    explicit Presenter(DDraw* dd);
    ~Presenter();
    void Start();
    bool Stop();  // false if the thread did not exit in time (it then still uses this object)
    void MarkDirty() { if (dirtyEvent_) SetEvent(dirtyEvent_); }
    uint64_t ConvertSeq() const { return convertSeq_; }  // read under g_lock
    bool WaitPresented(uint64_t afterSeq, DWORD timeoutMs);
    bool Active() const { return active_; }
    void SetGamma(const DDGAMMARAMP& ramp);
    void SetColor(const ColorTransform* t);  // the primary's colour controls (null: none)
    // Where an sw x sh image goes in a bw x bh area, as the stretch setting says.
    // `mode`: sw x sh is an exclusive-mode game's display mode, shown in aspect='s shape.
    static RECT FitRect(UINT sw, UINT sh, UINT bw, UINT bh, bool mode);

private:
    static DWORD WINAPI ThreadProc(void* self);
    void Loop();
    struct Frame;  // (presenter.cpp) one turn of the loop, and its steps in order:
    void PaintOthers();  // (ddwindowed.cpp)
    int64_t WaitTurn();
    bool LookAtWindow(Frame& f);
    bool DeviceReady(Frame& f);
    bool TakeFrame(Frame& f);
    void TakeColors(Frame& f);  // TakeFrame's parts, g_lock held
    void TakeFromGpu(Surface* p, Frame& f);
    void TakePixels(Surface* p, Frame& f);
    void ConvertFrame(Frame& f);
    void ShowFrame(Frame& f, int64_t pacedPeriod);
    void ChooseSource(Gpu& gpu, IDirect3DDevice9* d, Frame& f);
    bool DrawnSource(Gpu& gpu, IDirect3DDevice9* d, Frame& f);  // ChooseSource's kinds of source
    bool GpuConvertedSource(IDirect3DDevice9* d, Frame& f);
    void StagingSource(IDirect3DDevice9* d, Frame& f);
    void ShownSource(IDirect3DDevice9* d, Frame& f);
    void DrawIntoWindow(Gpu& gpu, IDirect3DDevice9* d, Frame& f);
    void PublishPresented(uint64_t seq);
    bool EnsureStaging(IDirect3DDevice9* d, UINT w, UINT h);
    void ReleaseGpuResources() override;     // staging surface and shader resources (Gpu lock held)
    void LeaveGpu();                         // stop presenting through the shared device
    // What the presenter copies from the primary surface under g_lock; the
    // pixels themselves are converted afterwards, without it.
    struct Snapshot {
        Buffer* buf = nullptr;  // referenced: the game may flip or release it meanwhile
        Format fmt;
        PALETTEENTRY pal[256];  // 8-bit formats
        unsigned serial = 0;    // buf->cpuSerial when taken (or a fresh serial if locked/DC out)
    };
    void Convert(const Snapshot& s, const RECT& area, void* bits, int pitch);
    // A windowed program's window as GDI draws it (WM_PRINT, refreshed every 0.1 s at most),
    // for overlays' destination keys (overlay.cpp). Presenter thread, no lock held.
    bool CaptureGdi(HWND hwnd, LONG w, LONG h);
    std::vector<uint32_t> gdi_;
    HWND gdiWnd_ = nullptr;
    LONG gdiW_ = 0, gdiH_ = 0;
    double gdiTime_ = -1;
    // The DC the window paints into, kept: a WM_PRINT that timed out is still handled later.
    HDC gdiDc_ = nullptr;
    HBITMAP gdiBm_ = nullptr;
    HGDIOBJ gdiOld_ = nullptr;
    void* gdiBits_ = nullptr;
    LONG gdiDcW_ = 0, gdiDcH_ = 0;
    bool gdiPending_ = false;  // the last WM_PRINT timed out (its DC may still be painted)
    unsigned gdiSeq_ = 0;      // counts captures (the GPU path uploads a new one)
    OverlayGpu* ovGpu_ = nullptr;
    void BuildLut16(const Format& f, const uint8_t (&gamma)[3][256], DWORD gammaVersion);
    void CountPresent(const Frame& f);

    DDraw* dd_;
    HANDLE thread_ = nullptr;
    HMODULE threadHold_ = nullptr;  // dd2d9, held loaded for the thread (null: not held; Start)
    HANDLE doneEvent_ = nullptr;    // set by the thread when it is done with the presenter (Stop)
    HANDLE dirtyEvent_ = nullptr;
    volatile bool running_ = false;
    volatile bool active_ = false;
    PresentPacer pacer_;       // presents without vsync that wait for the refresh all the same
    bool loggedWaits_ = false;
    bool blitted_ = false;     // the primary is blitted to, not flipped (as of the last look)
    int64_t lastPresent_ = 0;  // QueryPerformanceCounter at the last present (the presenter's thread)
    HWND newWnd_ = nullptr;    // the window last presented into, its size, and since when (GetTickCount)
    UINT newW_ = 0, newH_ = 0;
    DWORD newSince_ = 0;

    bool usingGpu_ = false;            // presenting through the shared device (an owner of it)
    enum class PresentKind { kNone, kStaging32, kPal8, kNative16 };
    PresentKind shownKind_ = PresentKind::kNone;
    IDirect3DSurface9* staging_ = nullptr;
    std::vector<uint32_t> frame_;  // the CPU frame converted outside the Gpu lock (X8R8G8B8, frameW_ wide)
    UINT frameW_ = 0, frameH_ = 0;
    std::vector<uint8_t> rawFrame_;  // raw 8/16-bit frame copied outside the Gpu lock (presenter thread only)
    UINT rawW_ = 0, rawH_ = 0;
    int rawBpp_ = 0;
    // GPU 8-bit palettized present: L8 indices + 256x1 X8R8G8B8 palette+gamma LUT drawn into convOut_.
    KeptTexture2D palIdxTex_, palLutTex_;
    IDirect3DPixelShader9* pal8Ps_ = nullptr;
    IDirect3DSurface9* convOut_ = nullptr;
    UINT palIdxW_ = 0, palIdxH_ = 0, convOutW_ = 0, convOutH_ = 0;
    const Buffer* palIdxBuf_ = nullptr;
    unsigned palIdxSerial_ = 0;
    bool pal8Failed_ = false;
    bool palLutValid_ = false;
    PALETTEENTRY palLutShown_[256] = {};
    DWORD palLutGammaVer_ = 0;
    // GPU 16-bit present: native R5G6B5 / X1R5G5B5 offscreen surfaces converted by StretchRect.
    static constexpr int kStaging16 = 3;
    IDirect3DSurface9* staging16_[kStaging16] = {};
    int st16Cur_ = 0;
    UINT st16W_ = 0, st16H_ = 0;
    int st16Fmt_ = 0;
    int conv16Support_[2] = {-1, -1};  // [0]: R5G6B5, [1]: X1R5G5B5 (-1 untested, 0 no, 1 yes)
    DWORD lastGammaVersion_ = 0;
    bool EnsureConvOut(IDirect3DDevice9* d, UINT w, UINT h);
    IDirect3DSurface9* PresentPal8Gpu(IDirect3DDevice9* d, const Buffer* bufId, unsigned serial,
                                      const PALETTEENTRY (&pal)[256], const uint8_t* raw, int rawPitch,
                                      const RECT& src, const RECT& area, bool fullUpload,
                                      const uint8_t (&gamma)[3][256], DWORD gammaVersion);
    IDirect3DSurface9* Present16Gpu(IDirect3DDevice9* d, const Format& fmt, const uint8_t* raw, int rawPitch,
                                    const RECT& src, const RECT& area, bool fullUpload);
    static int Native16Index(const Format& f);
    // filter=sharp: the frame copied into a texture, drawn through a sharp-bilinear shader.
    IDirect3DTexture9* sharpTex_ = nullptr;
    IDirect3DPixelShader9* sharpPs_ = nullptr;
    UINT sharpW_ = 0, sharpH_ = 0;
    bool sharpFailed_ = false;  // no pixel shaders: prescaled_ instead
    IDirect3DSurface9* prescaled_ = nullptr;  // without shaders: the frame enlarged by a whole factor
    UINT preW_ = 0, preH_ = 0;
    bool EnsurePrescaled(IDirect3DDevice9* d, UINT w, UINT h);
    bool DrawSharp(IDirect3DDevice9* d, IDirect3DSurface9* src, const RECT& r, IDirect3DSurface9* bb, const RECT& dst);
    // The gamma ramp on frames presented from a render target: the frame copied into a
    // texture, drawn through a pixel shader that looks each channel up in a 256x1 ramp.
    KeptTexture2D gammaLutTex_;
    IDirect3DPixelShader9* gammaPs_ = nullptr;
    DWORD gammaTexVersion_ = 0;
    bool gammaFailed_ = false;     // no pixel shaders: GPU frames read back, the CPU applies it
    bool gammaLutFailed_ = false;  // no ramp texture on this device: the same until another
    IDirect3DSurface9* ApplyGammaGpu(IDirect3DDevice9* d, IDirect3DSurface9* src, const RECT& r);
    // A palettized primary Direct3D drew into, shown from its render target through its
    // palette on the GPU (PaletteFrameGpu, gpures.h) rather than read back every frame.
    PaletteFrame* palFrame_ = nullptr;
    // The primary's colour controls on the frame as shown (after the gamma ramp, whichever
    // frame it is): copied into a texture, drawn through a pixel shader that transforms it.
    IDirect3DPixelShader9* colorPs_ = nullptr;
    bool colorFailed_ = false;  // no pixel shaders: the CPU applies them (ApplyColorCpu)
    bool colorCpuShown_ = false;  // the frame converted last had them applied by the CPU
    IDirect3DSurface9* ApplyColorGpu(IDirect3DDevice9* d, IDirect3DSurface9* src, const RECT& r, const ColorTransform& t);
    // The same on the CPU, over the w x h pixels at p (rows `pitch` pixels apart).
    static void ApplyColorCpu(uint32_t* p, int pitch, int w, int h, const ColorTransform& t);
    // The size a render target or texture couldn't be made at (on this device): not tried
    // again every frame, only at another size.
    struct FailedSize {
        UINT w = 0, h = 0;
        bool Is(UINT ww, UINT hh) const { return w == ww && h == hh; }
        void Set(UINT ww, UINT hh) { w = ww, h = hh; }
    };
    FailedSize preFail_, sharpFail_, pal8Fail_;
    // What those two passes read and draw into: a copy of the frame as a texture, and a render
    // target of its size, made again when the size changes.
    struct FrameCopy {
        IDirect3DTexture9* src = nullptr;
        IDirect3DSurface9* out = nullptr;
        UINT w = 0, h = 0;
        FailedSize fail;
        bool Take(IDirect3DDevice9* d, IDirect3DSurface9* frame, const RECT& r);  // copies r of `frame` into src
        void Release();
    };
    FrameCopy gammaCopy_, colorCopy_;
    // The ramp on f.source (a frame on the GPU) where the game has one: f.source is the result.
    void GammaOnSource(IDirect3DDevice9* d, Frame& f);
    // The gamma ramp's and colour controls' GPU passes over a w x h frame can't be done (no
    // pixel shaders, nothing made at that size): the CPU applies them instead.
    bool GammaOnCpu(UINT w, UINT h) const { return gammaFailed_ || gammaLutFailed_ || gammaCopy_.fail.Is(w, h); }
    bool ColorOnCpu(UINT w, UINT h) const { return colorFailed_ || colorCopy_.fail.Is(w, h); }
    UINT stW_ = 0, stH_ = 0;

    // What the staging surface holds (presenter thread only): a partial update
    // is only possible while these match the primary surface.
    bool stagingStale_ = true;  // new staging surface, failed update, or content not shown for a while
    RECT lastSrc_ = {0, 0, 0, 0};
    const Surface* lastPrimary_ = nullptr;
    const Buffer* lastBuf_ = nullptr;
    bool gpuShown_ = false;  // the window shows that buffer, straight from its render target

    uint64_t convertSeq_ = 0;
    uint64_t presentedSeq_ = 0;
    SRWLOCK seqLock_ = SRWLOCK_INIT;
    CONDITION_VARIABLE seqCv_ = CONDITION_VARIABLE_INIT;

    // Statistics, logged every 10 s while presenting (presenter thread only).
    double statsStart_ = 0, statsLock_ = 0, statsLockMax_ = 0, statsConvert_ = 0, statsFraction_ = 0;
    double statsDevice_ = 0, statsDeviceMax_ = 0, statsHeld_ = 0, statsHeldMax_ = 0, statsWait_ = 0, statsWaitMax_ = 0;
    unsigned statsWaits_ = 0;  // presents statsWait_ is of
    unsigned statsPresents_ = 0;

    std::vector<uint32_t> lut16_;
    Format lut16Fmt_;
    DWORD lut16GammaVersion_ = 0;

    CRITICAL_SECTION gammaLock_;
    DDGAMMARAMP gammaRamp_;
    uint8_t gammaLut_[3][256];
    bool gammaActive_ = false;
    DWORD gammaVersion_ = 1;
    ColorTransform color_;  // gammaLock_
    bool colorActive_ = false;
};

// presentpass.cpp: the draw call RivaTuner needs in a frame (see there).
void DrawCall(Gpu& gpu, IDirect3DDevice9* d);

}  // namespace dd2d9
