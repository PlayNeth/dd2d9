// Direct3D 9 presentation of the primary surface.
#include "convert.h"
#include "objects.h"
#include "gpu.h"
#include "gpures.h"

#include <d3d9.h>
#include "quadpass.h"

#include <cmath>
#include <utility>
#include <vector>

namespace dd2d9 {

namespace {

// Objects in normal mode each have a primary of their own, where on Windows they share the
// one screen: a video renderer's beside the game's (VMR-7 makes one for the video and one
// for each display). A window shows the presenter that last drew a changed frame into it:
// the others' unchanged frames aren't presented again over it (the refresh four times a
// second flashed the game's last screen over Romance of the Three Kingdoms VII's intro).
SRWLOCK g_windowOwnersLock = SRWLOCK_INIT;
std::vector<std::pair<HWND, const Presenter*>> g_windowOwners;

void ClaimWindow(HWND h, const Presenter* p) {
    AcquireSRWLockExclusive(&g_windowOwnersLock);
    bool found = false;
    for (auto it = g_windowOwners.begin(); it != g_windowOwners.end();) {
        if (it->first == h) {
            it->second = p;
            found = true;
        } else if (!IsWindow(it->first)) {
            it = g_windowOwners.erase(it);
            continue;
        }
        ++it;
    }
    if (!found) g_windowOwners.emplace_back(h, p);
    ReleaseSRWLockExclusive(&g_windowOwnersLock);
}

bool OtherShowsWindow(HWND h, const Presenter* p) {
    AcquireSRWLockShared(&g_windowOwnersLock);
    bool other = false;
    for (const auto& o : g_windowOwners)
        if (o.first == h) other = o.second != p;
    ReleaseSRWLockShared(&g_windowOwnersLock);
    return other;
}

void ReleaseWindows(const Presenter* p) {
    AcquireSRWLockExclusive(&g_windowOwnersLock);
    for (auto it = g_windowOwners.begin(); it != g_windowOwners.end();) {
        if (it->second == p) it = g_windowOwners.erase(it);
        else ++it;
    }
    ReleaseSRWLockExclusive(&g_windowOwnersLock);
}

}  // namespace

// The display adapter as Direct3D 9 describes it, for GetDeviceIdentifier (ddraw.dll
// reports the real one too). Looked up once.
bool AdapterIdentifier(DDDEVICEIDENTIFIER2* out) {
    static DDDEVICEIDENTIFIER2 cached;
    static int state;  // 0 not looked up, 1 found, 2 failed
    if (!state) {
        state = 2;
        if (IDirect3D9* d3d = CreateD3D9()) {
            D3DADAPTER_IDENTIFIER9 id = {};
            if (SUCCEEDED(d3d->GetAdapterIdentifier(D3DADAPTER_DEFAULT, 0, &id))) {
                DDDEVICEIDENTIFIER2 d = {};
                lstrcpynA(d.szDriver, id.Driver, sizeof(d.szDriver));
                lstrcpynA(d.szDescription, id.Description, sizeof(d.szDescription));
                d.liDriverVersion.QuadPart = id.DriverVersion.QuadPart;
                d.dwVendorId = id.VendorId;
                d.dwDeviceId = id.DeviceId;
                d.dwSubSysId = id.SubSysId;
                d.dwRevision = id.Revision;
                d.guidDeviceIdentifier = id.DeviceIdentifier;
                d.dwWHQLLevel = id.WHQLLevel;
                cached = d;
                state = 1;
            }
            d3d->Release();
        }
    }
    if (state != 1) return false;
    *out = cached;
    return true;
}

Presenter::Presenter(DDraw* dd) : ovGpu_(NewOverlayGpu()), dd_(dd) {
    InitializeCriticalSection(&gammaLock_);
    IdentityRamp(&gammaRamp_);
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < 256; i++) gammaLut_[c][i] = uint8_t(i);
}

Presenter::~Presenter() {
    Stop();
    ReleaseWindows(this);
    DeleteOverlayGpu(ovGpu_);
    DeletePaletteFrame(palFrame_);  // (its device resources gone with LeaveGpu)
    if (gdiDc_ && !gdiPending_) {
        SelectObject(gdiDc_, gdiOld_);
        DeleteObject(gdiBm_);
        DeleteDC(gdiDc_);
    }
    if (dirtyEvent_) CloseHandle(dirtyEvent_);
    if (doneEvent_) CloseHandle(doneEvent_);
    DeleteCriticalSection(&gammaLock_);
}

void Presenter::Start() {
    if (thread_) return;
    if (!dirtyEvent_) dirtyEvent_ = CreateEventA(nullptr, FALSE, TRUE, nullptr);
    // Stop waits for the thread to be done with the presenter (doneEvent_), not for its end:
    // a thread's exit needs the loader lock, which the stopping thread may hold (a game DLL
    // releasing DirectDraw as it is unloaded: 3 s of waiting it was, and the presenter left
    // behind). The thread keeps dd2d9 loaded until it is out of its code.
    if (!doneEvent_) doneEvent_ = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    if (doneEvent_) ResetEvent(doneEvent_);
    if (!doneEvent_ ||
        !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&Presenter::ThreadProc), &threadHold_))
        threadHold_ = nullptr;
    running_ = true;
    thread_ = CreateThread(nullptr, 0, ThreadProc, this, 0, nullptr);
    if (!thread_ && threadHold_) {
        FreeLibrary(threadHold_);
        threadHold_ = nullptr;
    }
    DD2D9_LOG("presenter thread started");
}

// The event stays open until the destructor: MarkDirty() may race with this.
bool Presenter::Stop() {
    if (!thread_) return true;
    running_ = false;
    SetEvent(dirtyEvent_);
    // The thread releases the device on its way out, and D3D9 may then send
    // messages to the game window, possibly owned by this thread.
    // (Or for its end: at the process's exit the thread is gone already, with nothing set.)
    // Under the loader lock (a game DLL releasing DirectDraw as it is unloaded) a Direct3D 9
    // that waits for threads of its own to end as its device is released can't finish until
    // this thread is out of the lock (DXVK: the whole 3 s went by at every such unload). One
    // that doesn't is done in well under the half second waited there.
    const bool stopped = WaitPumping(thread_, HoldsLoaderLock() ? 500 : 3000, threadHold_ ? doneEvent_ : nullptr);
    if (!stopped) DD2D9_LOG("presenter thread did not stop in time; keeping its objects alive");
    CloseHandle(thread_);
    thread_ = nullptr;
    // Wake anyone still waiting in Flip().
    AcquireSRWLockExclusive(&seqLock_);
    presentedSeq_ = ~0ull;
    ReleaseSRWLockExclusive(&seqLock_);
    WakeAllConditionVariable(&seqCv_);
    return stopped;
}

DWORD WINAPI Presenter::ThreadProc(void* self) {
    // Above the game's threads: it runs briefly when woken, and must then run at once. A
    // game drawing as fast as it can without waiting for a vertical blank (DDFLIP_NOVSYNC,
    // or blits to the primary in a loop) would otherwise share a processor with it at equal
    // priority (where they share one: a machine with one core, as cpus=1 keeps this thread
    // off the game's) and only be let run at the end of its time slices, about 30 times a
    // second: the picture moved at that rate whatever the game's, and a fade the game blits
    // in a few seconds showed few of its steps.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    auto* p = static_cast<Presenter*>(self);
    const HMODULE hold = p->threadHold_;
    const HANDLE done = p->doneEvent_;
    p->Loop();
    if (!hold) return 0;
    // Done with the presenter, which Stop may delete from here on: nothing of it is touched
    // after this. Then out, giving back the hold on dd2d9 (the last one unloads it from here).
    SetEvent(done);
    FreeLibraryAndExitThread(hold, 0);
}

bool Presenter::WaitPresented(uint64_t afterSeq, DWORD timeoutMs) {
    const DWORD start = GetTickCount();
    AcquireSRWLockExclusive(&seqLock_);
    bool ok = true;
    while (presentedSeq_ <= afterSeq) {
        DWORD elapsed = GetTickCount() - start;
        if (elapsed >= timeoutMs || !SleepConditionVariableSRW(&seqCv_, &seqLock_, timeoutMs - elapsed, 0)) {
            ok = presentedSeq_ > afterSeq;
            break;
        }
    }
    ReleaseSRWLockExclusive(&seqLock_);
    return ok;
}

// The frame of sequence number `seq` is done with (presented or not): Flip's WaitPresented
// returns.
void Presenter::PublishPresented(uint64_t seq) {
    AcquireSRWLockExclusive(&seqLock_);
    presentedSeq_ = seq;
    ReleaseSRWLockExclusive(&seqLock_);
    WakeAllConditionVariable(&seqCv_);
}

void Presenter::SetGamma(const DDGAMMARAMP& ramp) {
    EnterCriticalSection(&gammaLock_);
    gammaRamp_ = ramp;
    gammaActive_ = false;
    for (int c = 0; c < 3; c++) {
        const WORD* ch = c == 0 ? ramp.red : c == 1 ? ramp.green : ramp.blue;
        for (int i = 0; i < 256; i++) {
            gammaLut_[c][i] = uint8_t(ch[i] >> 8);
            if (gammaLut_[c][i] != i) gammaActive_ = true;
        }
    }
    gammaVersion_++;
    LeaveCriticalSection(&gammaLock_);
}

void Presenter::SetColor(const ColorTransform* t) {
    EnterCriticalSection(&gammaLock_);
    colorActive_ = t != nullptr;
    color_ = t ? *t : ColorTransform();
    LeaveCriticalSection(&gammaLock_);
}

// ---------------------------------------------------------------- device

// The staging surface and the shaders' resources (the shared device's).
void Presenter::ReleaseGpuResources() {
    if (ovGpu_) ReleaseOverlayGpu(ovGpu_);
    ReleasePaletteFrame(palFrame_);
    if (staging_) staging_->Release();
    staging_ = nullptr;
    palIdxTex_.Release();
    palLutTex_.Release();
    if (pal8Ps_) pal8Ps_->Release();
    if (convOut_) convOut_->Release();
    for (int s = 0; s < kStaging16; s++) {
        if (staging16_[s]) staging16_[s]->Release();
        staging16_[s] = nullptr;
    }
    pal8Ps_ = nullptr;
    convOut_ = nullptr;
    st16Cur_ = 0;
    palIdxW_ = palIdxH_ = convOutW_ = convOutH_ = st16W_ = st16H_ = 0;
    st16Fmt_ = 0;
    palIdxBuf_ = nullptr;
    palIdxSerial_ = 0;
    palLutValid_ = false;
    palLutGammaVer_ = 0;
    pacer_.Reset();  // (another device: found out again)
    shownKind_ = PresentKind::kNone;
    conv16Support_[0] = conv16Support_[1] = -1;
    pal8Failed_ = false;
    gammaCopy_.Release();
    gammaLutTex_.Release();
    if (gammaPs_) gammaPs_->Release();
    gammaPs_ = nullptr;
    gammaTexVersion_ = 0;
    colorCopy_.Release();
    if (colorPs_) colorPs_->Release();
    colorPs_ = nullptr;
    if (prescaled_) prescaled_->Release();
    prescaled_ = nullptr;
    preW_ = preH_ = 0;
    if (sharpTex_) sharpTex_->Release();
    if (sharpPs_) sharpPs_->Release();
    sharpTex_ = nullptr;
    sharpPs_ = nullptr;
    sharpW_ = sharpH_ = 0;
    stW_ = stH_ = 0;
    stagingStale_ = true;
    gpuShown_ = false;
    gammaCopy_.fail = colorCopy_.fail = preFail_ = sharpFail_ = pal8Fail_ = FailedSize();  // (a new device may make them)
    gammaLutFailed_ = false;
}

void Presenter::LeaveGpu() {
    if (!usingGpu_) return;
    Gpu& gpu = dd_->GetGpu();
    GpuGuard g(gpu);
    ReleaseGpuResources();
    gpu.DropSwapChain();  // another object's device may present into the window now
    gpu.RemoveOwner(this);
    usingGpu_ = false;
    // Nothing else uses the device (no Direct3D device, surface or texture of the game's on
    // it): it goes, with its window and its thread, rather than stay for nothing.
    if (gpu.Unused()) gpu.Release();
}

bool Presenter::EnsureStaging(IDirect3DDevice9* d, UINT w, UINT h) {
    if (staging_ && stW_ == w && stH_ == h) return true;
    if (staging_) staging_->Release();
    staging_ = nullptr;
    HRESULT hr = d->CreateOffscreenPlainSurface(w, h, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &staging_, nullptr);
    if (FAILED(hr)) {
        DD2D9_LOG("CreateOffscreenPlainSurface(%u, %u) failed: 0x%08lx", w, h, hr);
        staging_ = nullptr;
        return false;
    }
    stW_ = w;
    stH_ = h;
    stagingStale_ = true;
    return true;
}

RECT Presenter::FitRect(UINT sw, UINT sh, UINT bw, UINT bh, bool mode) {
    const bool shaped = mode && AspectDiffers(sw, sh);
    if (g_config.stretch == 1 || (sw == bw && sh == bh && !shaped)) return RECT{0, 0, LONG(bw), LONG(bh)};
    // (aspect=: the width the mode's height has in that shape; stretch=integer counts whole
    // rows, the columns as they come.)
    const double iw = shaped ? double(sh) * g_config.aspectW / g_config.aspectH : double(sw);
    double scale = std::fmin(double(bw) / iw, double(bh) / sh);
    if (g_config.stretch == 2 && scale >= 1.0) scale = std::floor(scale);
    LONG w = LONG(iw * scale + 0.5), h = LONG(sh * scale + 0.5);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    LONG x = (LONG(bw) - w) / 2, y = (LONG(bh) - h) / 2;
    return RECT{x, y, x + w, y + h};
}

// QueryPerformanceCounter's units, in seconds.
static double SecondsOf(int64_t ticks) { return double(ticks) / double(QpcFreq()); }

static double Seconds() { return SecondsOf(QpcNow()); }

// ---------------------------------------------------------------- render loop

bool Presenter::CaptureGdi(HWND hwnd, LONG w, LONG h) {
    const double now = Seconds();
    const bool have = hwnd == gdiWnd_ && w == gdiW_ && h == gdiH_;
    // At most every 0.1 s, answered or not (a window slow to answer costs up to 50 ms a try).
    if (now - gdiTime_ < 0.1) return have;
    gdiTime_ = now;
    if (w <= 0 || h <= 0) return false;
    if (!gdiDc_ || gdiDcW_ != w || gdiDcH_ != h) {
        // A new size. The old DC goes unless a timed-out WM_PRINT may still paint it (then it
        // is left: rare, and a crash in the game's painting would be worse).
        if (gdiDc_ && !gdiPending_) {
            SelectObject(gdiDc_, gdiOld_);
            DeleteObject(gdiBm_);
            DeleteDC(gdiDc_);
        }
        gdiDc_ = nullptr;
        gdiBm_ = nullptr;
        gdiPending_ = false;
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;  // top-down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        HDC dc = CreateCompatibleDC(nullptr);
        void* bits = nullptr;
        HBITMAP bm = dc ? CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
        if (!bm) {
            if (dc) DeleteDC(dc);
            return false;
        }
        gdiOld_ = SelectObject(dc, bm);
        gdiDc_ = dc;
        gdiBm_ = bm;
        gdiBits_ = bits;
        gdiDcW_ = w;
        gdiDcH_ = h;
    }
    // The window paints itself into the DC on its own thread (background, client, child
    // windows); one that doesn't answer in time keeps its last picture, if any.
    DWORD_PTR result = 0;
    const bool ok = SendMessageTimeoutW(hwnd, WM_PRINT, reinterpret_cast<WPARAM>(gdiDc_),
                                        PRF_CLIENT | PRF_ERASEBKGND | PRF_CHILDREN, SMTO_ABORTIFHUNG, 50, &result) != 0;
    gdiPending_ = !ok;
    if (!ok) return have;
    GdiFlush();
    const uint32_t* p = static_cast<const uint32_t*>(gdiBits_);
    gdi_.assign(p, p + size_t(w) * h);
    gdiSeq_++;
    gdiWnd_ = hwnd;
    gdiW_ = w;
    gdiH_ = h;
    return true;
}

// One turn of the loop: what is shown, from where, and what of it changed.
struct Presenter::Frame {
    HWND hwnd = nullptr;
    RECT src = {};
    RECT target = {};         // where the image goes in the back buffer (client coordinates)
    bool modeSource = false;  // the image is the game's display mode (exclusive mode): aspect='s shape
    UINT bw = 0, bh = 0, sw = 0, sh = 0;  // the window's client area; the image
    Snapshot snap;
    std::vector<OverlayLayer*> overlays;  // shown over the primary (overlay.cpp)
    Buffer* keyPrimary = nullptr;  // the primary's pixels, for windowed destination keys (GPU path)
    bool windowed = false;         // overlays' destination keys also see what GDI drew (CaptureGdi)
    bool cpuOverlays = false;      // overlays laid over the frame on the CPU (no pixel shaders)
    bool gpuFrame = false;         // snap.buf's render target is the newest copy: presented from it
    bool gpuSame = false;          // so was the last one, and nothing changed since
    // The primary's colour controls, and whether the CPU applies them (see TakeColors).
    bool colorOn = false, colorCpu = false;
    ColorTransform color;
    uint8_t gamma[3][256];
    bool gammaOn = false, gammaCpu = false, gammaChanged = false;
    DWORD gammaVersion = 0;
    bool inside = false;       // src lies within the primary
    bool needAll = false;      // converted whole
    RECT area = {0, 0, 0, 0};  // what to convert, in primary surface coordinates
    uint64_t seq = 0;
    double lockTime = 0;     // g_lock held (the game's Blt, Flip and Lock wait for it)
    double convertTime = 0;  // converting pixels
    double deviceTime = 0, heldTime = 0;  // waiting for the device; holding it
    double waitTime = -1;  // its present waited for the screen (-1: not timed)
    bool wantGpuPal8 = false, wantGpu16 = false;  // converted on the GPU
    OverlayGdi ovGdi = {};
    // ChooseSource's: the image to show, and what overlays' destination keys are compared with.
    IDirect3DSurface9* source = nullptr;
    RECT sourceRect = {};
    IDirect3DSurface9* heldRt = nullptr;  // (a reference to source, released after Present)
    IDirect3DSurface9* keySrc = nullptr;
    RECT keyRect = {};
    uint8_t keyGamma[3][256];
    bool keyGammaOn = false;

    Frame() = default;
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;
    ~Frame() {
        DropOverlays(&overlays);
        if (keyPrimary) keyPrimary->Release();
    }
};

// What the presenter's log line says every 10 s.
void Presenter::CountPresent(const Frame& f) {
    const double now = Seconds();
    if (statsPresents_ == 0) statsStart_ = now;
    statsPresents_++;
    const auto add = [](double* sum, double* most, double v) {
        *sum += v;
        *most = std::max(*most, v);
    };
    add(&statsLock_, &statsLockMax_, f.lockTime);
    add(&statsDevice_, &statsDeviceMax_, f.deviceTime);
    add(&statsHeld_, &statsHeldMax_, f.heldTime);
    if (f.waitTime >= 0) {
        add(&statsWait_, &statsWaitMax_, f.waitTime);
        statsWaits_++;
    }
    statsConvert_ += f.convertTime;
    statsFraction_ += double(f.area.right - f.area.left) * (f.area.bottom - f.area.top) / (double(f.sw) * f.sh);
    if (now - statsStart_ < 10.0) return;
    const double n = statsPresents_;
    DD2D9_LOG("presenter: %u presents in %.1f s; converted %.1f%% of the frame, in %.2f ms; game lock held "
              "%.2f ms on average, %.2f ms at most; device waited for %.2f ms, %.2f at most, held %.2f ms, %.2f at most",
              statsPresents_, now - statsStart_, statsFraction_ / n * 100.0, statsConvert_ / n * 1e3,
              statsLock_ / n * 1e3, statsLockMax_ * 1e3, statsDevice_ / n * 1e3, statsDeviceMax_ * 1e3,
              statsHeld_ / n * 1e3, statsHeldMax_ * 1e3);
    if (statsWaits_)
        DD2D9_LOG("presenter: %u of them timed: %.2f ms waiting for the screen on average, %.2f ms at most", statsWaits_,
                  statsWait_ / statsWaits_ * 1e3, statsWaitMax_ * 1e3);
    statsPresents_ = statsWaits_ = 0;
    statsLock_ = statsLockMax_ = statsConvert_ = statsFraction_ = 0;
    statsDevice_ = statsDeviceMax_ = statsHeld_ = statsHeldMax_ = statsWait_ = statsWaitMax_ = 0;
}

// How often a frame is shown again though nothing changed (a window exposed, moved...), in ms:
// sooner while the window is new or newly sized. Wine paints such a window's own blank image a few
// dozen ms later, over a frame that came before it, and that was all to be seen of a program that
// had drawn once (a menu, a still picture) until the next refresh.
constexpr DWORD kRefreshMs = 250, kRefreshNewMs = 30;

void Presenter::Loop() {
    while (running_) {
        // Also refresh periodically. D3D9 may create windows on the thread that owns a device, so
        // keep its messages flowing.
        const bool fresh = newWnd_ && GetTickCount() - newSince_ < kRefreshMs;
        MsgWaitForMultipleObjects(1, &dirtyEvent_, FALSE, fresh ? kRefreshNewMs : kRefreshMs, QS_ALLINPUT);
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        if (!running_) break;
        const int64_t pacedPeriod = WaitTurn();
        PaintOthers();
        Frame f;
        if (!LookAtWindow(f) || !DeviceReady(f) || !TakeFrame(f)) continue;
        // A video Windows' player draws into the window (video.cpp): an unchanged frame isn't
        // presented again over it (the refresh four times a second would blank it).
        // Nor is it over another object's newer frame in the same window (see ClaimWindow), or
        // over what a windowed game draws there with another graphics API (a Direct3D 9 game
        // that keeps a primary: its picture and dd2d9's took turns).
        const bool unchanged = f.gpuSame || (IsRectEmpty(&f.area) && !f.snap.buf);
        if (unchanged && f.overlays.empty() &&
            (VideoOnWindow(f.hwnd) || OtherShowsWindow(f.hwnd, this) || (f.windowed && GameUsesOtherApi()))) {
            if (f.snap.buf) f.snap.buf->Release();
            PublishPresented(f.seq);
            continue;
        }
        ConvertFrame(f);
        ShowFrame(f, pacedPeriod);
    }
    active_ = false;
    LeaveGpu();
}

// Waits until the next present is due. The refresh's period while no present is to wait long for
// the refresh (pacer_'s), else 0.
int64_t Presenter::WaitTurn() {
    // Under the compositor Present doesn't wait (see gpu.cpp), nor with vsync=off or for a
    // Direct3D game flipping without vsync (Gpu::PrepareTarget): presents at least half a
    // refresh apart, for a game that blits to its primary or flips as fast as it can (its
    // newest frame shown, not every one of thousands, which took the converting and the
    // upload from its own drawing: 2D tests at under half their rate with vsync=off).
    // (Half: a game that flips, a period apart, is never held back by it.)
    int64_t pacedPeriod = 0;
    if (lastPresent_) {
        int64_t vblank, period;
        if (Gpu::CompositorClock(&vblank, &period)) {
            SleepUntilQpc(lastPresent_ + period / 2);
        } else if (g_config.vsync == kVSyncOff || dd_->FlipsWithoutVsync()) {
            dd_->VBlankClock(&vblank, &period);  // (the refresh rate's period without the compositor)
            pacedPeriod = period;
            SleepUntilQpc(pacer_.Waits() ? pacer_.Next(QpcNow(), period) : lastPresent_ + period / 2);
        } else if (blitted_) {
            // A game that only blits to its primary (in a window, or fullscreen without a flip
            // chain) waits for no present, as with ddraw.dll. They still come at vblanks, but
            // on the pacer's schedule: waited for with the device held, each held up the
            // game's next drawing on the GPU, a frame a refresh for good.
            dd_->VBlankClock(&vblank, &period);
            pacedPeriod = period;
            if (pacer_.Waits()) SleepUntilQpc(pacer_.Next(QpcNow(), period));
        } else {
            pacer_.Reset();
        }
    }
    return pacedPeriod;
}

// The window the primary is shown in, and what of the primary where in it. False: nothing to show.
bool Presenter::LookAtWindow(Frame& f) {
    // When there is nothing to show (no primary, no window, minimized), mark the
    // presenter inactive so Flip() doesn't wait for presents that won't come.
    // Only those paths clear it: Flip() checks it right after waking us.
    bool havePrimary;
    bool superseded;
    {
        Guard l{Guard::Presenter{}};
        // In the background (focus lost) nothing is shown, and no device may be
        // created: the window is about to be minimized.
        // A game that made a new DirectDraw object without releasing this one
        // shows that one's primary: two presenters would fight over the window.
        // A lost primary (the display mode changed, or the game left exclusive mode
        // and went on with another DirectDraw object) holds nothing current until
        // the game restores it: showing it would cover what the game draws now.
        superseded = dd_->Superseded();
        havePrimary = dd_->primary != nullptr && !dd_->primary->IsLost() && !dd_->Suspended() && !superseded;
        if (havePrimary) dd_->FollowWindow();
        if (havePrimary) f.hwnd = dd_->PresentWindow();
        if (f.hwnd && !dd_->WindowDrawn(f.hwnd)) f.hwnd = nullptr;  // (windowed: nothing to show there yet)
        if (f.hwnd) f.src = dd_->PresentSource(f.hwnd);
        if (f.hwnd) f.target = dd_->PresentTarget(f.hwnd);
        f.modeSource = dd_->ShowsMode() && dd_->Exclusive();
        blitted_ = havePrimary && (!dd_->Exclusive() || !dd_->primary->chainNext);
    }
    if (!havePrimary || !f.hwnd || !IsWindow(f.hwnd) || IsIconic(f.hwnd)) {
        if (superseded) LeaveGpu();  // the window belongs to the other object's device
        ReleaseWindows(this);  // showing nothing: the others' frames refresh again
        active_ = false;
        stagingStale_ = true;  // the device may go meanwhile: start over with a full frame
        gpuShown_ = false;
        newWnd_ = nullptr;  // (shown again, it starts blank like a new one)
        return false;
    }
    RECT cr;
    GetClientRect(f.hwnd, &cr);
    f.bw = UINT(std::max<LONG>(cr.right, 1)), f.bh = UINT(std::max<LONG>(cr.bottom, 1));
    f.sw = UINT(f.src.right - f.src.left), f.sh = UINT(f.src.bottom - f.src.top);
    if (int(f.sw) <= 0 || int(f.sh) <= 0) {
        active_ = false;
        return false;
    }
    return true;
}

// The shared device made, and a back buffer for the window. False: not now.
bool Presenter::DeviceReady(Frame& f) {
    // The shared device, presenting into the window (see Gpu::PrepareTarget).
    bool ready;
    {
        Gpu& gpu = dd_->GetGpu();
        GpuGuard g(gpu, Guard::Presenter{});
        if (!usingGpu_) {
            gpu.AddOwner(this);
            usingGpu_ = true;
            stagingStale_ = true;
        }
        gpu.SetWindowHint(f.hwnd);
        gpu.PresenterThreadHere();
        IDirect3DDevice9* d = gpu.Ensure();
        ready = d && gpu.PrepareTarget(f.hwnd, f.bw, f.bh, dd_->FlipsWithoutVsync());
    }
    if (!ready) {
        active_ = false;
        Sleep(50);
        return false;
    }
    // Creating the device takes a while: if meanwhile another DirectDraw object took over
    // or the game lost focus, don't present.
    bool supersededNow;
    {
        Guard l{Guard::Presenter{}};
        supersededNow = dd_->Superseded();
    }
    if (dd_->Suspended() || supersededNow) {
        SetEvent(dirtyEvent_);  // handle it right away in the next iteration
        return false;
    }
    return true;
}

// The primary's gamma ramp and colour controls where the GPU can't apply them (no
// pixel shaders: GammaOnCpu, ColorOnCpu): applied to the frame as the CPU copy is
// converted (a frame Direct3D drew read back for them); the colour controls to
// the whole frame as that starts or stops.
void Presenter::TakeColors(Frame& f) {
    EnterCriticalSection(&gammaLock_);
    f.colorOn = colorActive_;
    f.color = color_;
    f.gammaOn = gammaActive_;
    f.gammaVersion = gammaVersion_;
    memcpy(f.gamma, gammaLut_, sizeof(f.gamma));
    f.gammaCpu = f.gammaOn && GammaOnCpu(f.sw, f.sh);
    LeaveCriticalSection(&gammaLock_);
    f.gammaChanged = f.gammaVersion != lastGammaVersion_;
    lastGammaVersion_ = f.gammaVersion;
    f.colorCpu = f.colorOn && ColorOnCpu(f.sw, f.sh);
}

// Direct3D drew into the primary since the CPU copy was made: shown straight from
// its render target, the whole frame (the staging surface no longer holds it),
// a palettized one through its palette (PaletteFrameGpu). One goes through its
// CPU copy (read back now) instead where that can't be done (no pixel shaders),
// for a source rectangle outside the surface (a window partly off the screen),
// which StretchRect would refuse, with overlays laid over it on the CPU, and with a
// gamma ramp or colour controls the CPU applies.
void Presenter::TakeFromGpu(Surface* p, Frame& f) {
    if (p->buf->fmt.pal8 && !palFrame_) {
        try {
            palFrame_ = NewPaletteFrame();
        } catch (const std::bad_alloc&) {
            // (read back, as without pixel shaders)
        }
    }
    const bool palCpu = p->buf->fmt.pal8 && (!palFrame_ || PaletteFrameFailed(palFrame_));
    if (!IsRectEmpty(&f.area) && p->buf->gpu && p->buf->cpuStale &&
        (palCpu || !f.inside || f.cpuOverlays || f.gammaCpu || f.colorCpu)) {
        GpuCpuAccess(p, false);
        f.area = f.src;
    }
    // (resolution=: also one Direct3D drew larger that the CPU wrote over since, its
    // writes sent up into it, for the pixels Direct3D drew there to be shown.)
    const bool larger = g_config.scale != 1 && f.inside && !f.cpuOverlays && !f.gammaCpu && !f.colorCpu;
    if (!IsRectEmpty(&f.area) && p->buf->gpu && (p->buf->cpuStale || (larger && GpuSyncLarge(p)))) {
        f.gpuFrame = true;
        f.area = f.src;
        stagingStale_ = true;
    }
}

// The reference to the primary's pixels, and what they are converted with (g_lock held).
void Presenter::TakePixels(Surface* p, Frame& f) {
    f.snap.buf = p->buf;
    f.snap.buf->AddRef();
    f.snap.fmt = f.snap.buf->fmt;
    f.snap.serial = (p->lockCount || p->dcOut) ? NextCpuSerial() : p->buf->cpuSerial;
    if (f.snap.fmt.pal8) {
        const Palette* sp = p->ShownPalette();
        memcpy(f.snap.pal, sp ? sp->entries : dd_->defaultPalette, sizeof(f.snap.pal));
    }
}

// What to show of the primary, and what of it changed. False: there is none any more.
bool Presenter::TakeFrame(Frame& f) {
    // Under g_lock, only find out what changed and take a reference to the
    // pixels: they are converted without it, so the game's Blt, Lock and Flip
    // never wait for the conversion.
    bool primaryExists = false;
    {
        Guard l{Guard::Presenter{}};
        const double t0 = Seconds();
        Surface* p = dd_->primary;
        if (p) {
            primaryExists = true;
            f.seq = ++convertSeq_;
            RECT changed;
            bool all = dd_->TakeDirty(&changed);
            TakeColors(f);
            // The very frame the window shows, straight from its render target: taken whole again
            // below (nothing else holds it), but not a new one (see Loop).
            f.gpuSame = gpuShown_ && !all && IsRectEmpty(&changed) && EqualRect(&f.src, &lastSrc_) && p == lastPrimary_ &&
                        p->buf == lastBuf_ && !p->dcOut && !p->lockCount && !f.gammaChanged;
            // The staging surface holds the last converted frame: a partial update
            // needs it to show this very surface and buffer, at the same position.
            all = all || stagingStale_ || !EqualRect(&f.src, &lastSrc_) || p != lastPrimary_ || p->buf != lastBuf_ ||
                  f.colorCpu != colorCpuShown_ || shownKind_ == PresentKind::kNone;
            colorCpuShown_ = f.colorCpu;
            // Overlays shown on it: drawn over the frame in the back buffer (DrawOverlaysGpu),
            // or without pixel shaders laid over the whole frame on the CPU, converted whole
            // (and the next frame too, see stagingStale_ below: what they covered comes back).
            TakeOverlays(p, &f.overlays);
            f.windowed = !dd_->Exclusive();
            f.cpuOverlays = !f.overlays.empty() && !OverlayGpuUsable(ovGpu_);
            if (f.cpuOverlays) all = true;
            if (!f.overlays.empty() && !f.cpuOverlays && f.windowed && OverlaysKeyedOnDest(f.overlays)) {
                f.keyPrimary = p->buf;
                f.keyPrimary->AddRef();
            }
            if (p->dcOut) all = true;  // GDI may be drawing anywhere
            else if (p->lockCount) UnionRect(&changed, &changed, &p->lockArea);  // being written right now
            f.needAll = all;
            f.inside = f.src.left >= 0 && f.src.top >= 0 && f.src.right <= p->buf->w && f.src.bottom <= p->buf->h;
            if (all || (f.gammaChanged && !p->buf->fmt.pal8)) f.area = f.src;
            else if (!IntersectRect(&f.area, &changed, &f.src)) SetRectEmpty(&f.area);
            TakeFromGpu(p, f);
            if (!IsRectEmpty(&f.area) || (f.gammaChanged && p->buf->fmt.pal8 && !f.gpuFrame)) {
                TakePixels(p, f);
            }
            lastSrc_ = f.src;
            lastPrimary_ = p;
            lastBuf_ = p->buf;
            if (!f.gpuFrame) stagingStale_ = f.cpuOverlays;
            DD2D9_TRACE("present #%llu: primary %p, area %ld,%ld-%ld,%ld, palette %p v%lu",
                       static_cast<unsigned long long>(f.seq), static_cast<void*>(p), f.area.left, f.area.top,
                       f.area.right, f.area.bottom, static_cast<const void*>(p->ShownPalette()),
                       p->ShownPalette() ? p->ShownPalette()->version : 0);
        }
        f.lockTime = Seconds() - t0;
    }
    return primaryExists;
}

// The frame's pixels converted, or copied for the GPU to convert, as far as that needs no device.
void Presenter::ConvertFrame(Frame& f) {
    // Decide whether this software frame can be converted directly on the GPU.
    const int n16Idx = (f.snap.buf && !f.gpuFrame) ? Native16Index(f.snap.fmt) : -1;
    f.wantGpuPal8 = f.snap.buf && !f.gpuFrame && f.inside && !f.cpuOverlays && !f.colorCpu && f.snap.fmt.pal8 &&
                    !pal8Failed_ && !pal8Fail_.Is(f.sw, f.sh);
    f.wantGpu16 = f.snap.buf && !f.gpuFrame && f.inside && !f.cpuOverlays && !f.colorCpu && n16Idx >= 0 &&
                  !f.gammaCpu && conv16Support_[n16Idx] != 0;
    // Converted on the CPU after frames converted on the GPU: frame_ and the staging surface
    // hold an older frame, so all of it, as when the gamma ramp changes.
    if (f.snap.buf && !f.gpuFrame && !f.wantGpuPal8 && !f.wantGpu16 &&
        (f.gammaChanged || shownKind_ != PresentKind::kStaging32)) {
        f.area = f.src;
        f.needAll = true;
    }
    // The CPU frame converted here, before the shared device is taken: the game's
    // Direct3D calls wait for that lock, and conversion is the slow part (the lock then
    // covers a row copy into the staging surface only). frame_ holds the last converted
    // frame, as staging_ does: a new size converts it whole.
    if (frameW_ != f.sw || frameH_ != f.sh) {
        frame_.assign(size_t(f.sw) * f.sh, 0);
        frameW_ = f.sw;
        frameH_ = f.sh;
        if (f.snap.buf) {
            f.area = f.src;  // (the reference to the pixels is held: all of them)
            f.needAll = true;
        }
    }
    if (f.snap.buf && !f.gpuFrame && !f.wantGpuPal8 && !f.wantGpu16) {
        const double t0 = Seconds();
        uint32_t* const at = frame_.data() + size_t(f.area.top - f.src.top) * f.sw + (f.area.left - f.src.left);
        Convert(f.snap, f.area, at, int(f.sw * 4));
        if (f.colorCpu) ApplyColorCpu(at, int(f.sw), f.area.right - f.area.left, f.area.bottom - f.area.top, f.color);
        if (f.cpuOverlays) {
            OverlayGdi g = {nullptr, 0, 0, f.src.left, f.src.top};
            if (f.windowed && OverlaysKeyedOnDest(f.overlays) && CaptureGdi(f.hwnd, LONG(f.sw), LONG(f.sh))) {
                g.px = gdi_.data();
                g.w = gdiW_;
                g.h = gdiH_;
            }
            DrawOverlays(f.overlays, f.snap.buf, f.src, frame_.data(), f.sw, f.windowed ? &g : nullptr);
        }
        f.convertTime = Seconds() - t0;
    } else if (f.snap.buf && !f.gpuFrame && (f.wantGpuPal8 || f.wantGpu16)) {
        // Snapshot raw 8/16-bit pixels before taking gpu.Lock() so fast software games
        // cannot flip and clear snap.buf while the presenter waits for the device lock.
        const double t0 = Seconds();
        const int wantBpp = f.wantGpuPal8 ? 1 : 2;
        const bool rawReset = rawW_ != f.sw || rawH_ != f.sh || rawBpp_ != wantBpp || f.needAll ||
                              (f.wantGpuPal8 ? shownKind_ != PresentKind::kPal8
                                             : shownKind_ != PresentKind::kNative16);
        if (rawW_ != f.sw || rawH_ != f.sh || rawBpp_ != wantBpp) {
            rawFrame_.assign(size_t(f.sw) * f.sh * size_t(wantBpp), 0);
            rawW_ = f.sw;
            rawH_ = f.sh;
            rawBpp_ = wantBpp;
        }
        const RECT rawCopy = rawReset ? f.src : f.area;
        if (!IsRectEmpty(&rawCopy)) {
            const int rawPitch = int(f.sw) * wantBpp;
            const size_t rowBytes = size_t(rawCopy.right - rawCopy.left) * size_t(wantBpp);
            const size_t srcXOff = size_t(rawCopy.left) * size_t(wantBpp);
            uint8_t* dstRow = rawFrame_.data() + size_t(rawCopy.top - f.src.top) * rawPitch +
                              size_t(rawCopy.left - f.src.left) * size_t(wantBpp);
            for (LONG y = rawCopy.top; y < rawCopy.bottom; y++, dstRow += rawPitch)
                memcpy(dstRow, f.snap.buf->Row(y) + srcXOff, rowBytes);
        }
        f.convertTime = Seconds() - t0;
    }
    // The GPU path: what changed in the overlays decoded now, without the device's lock.
    f.ovGdi = {nullptr, 0, 0, f.src.left, f.src.top};
    if (!f.overlays.empty() && !f.cpuOverlays) {
        if (f.keyPrimary && CaptureGdi(f.hwnd, LONG(f.sw), LONG(f.sh))) {
            f.ovGdi.px = gdi_.data();
            f.ovGdi.w = gdiW_;
            f.ovGdi.h = gdiH_;
        }
        PrepareOverlays(ovGpu_, f.overlays, f.keyPrimary, f.src, f.keyPrimary ? &f.ovGdi : nullptr);
    }
}

// The frame through the GPU into the window, and presented.
void Presenter::ShowFrame(Frame& f, int64_t pacedPeriod) {
    // The shared device again (taken after g_lock, never the other way round: the game's
    // Direct3D calls hold g_lock and then take it). It may have been lost meanwhile,
    // taking the staging surface with it.
    Gpu& gpu = dd_->GetGpu();
    const double asked = Seconds();
    gpu.LockAsPresenter();
    const double got = Seconds();
    f.deviceTime = got - asked;
    gpu.CloseScene();  // a game's Direct3D scene: D3D9 presents only outside one
    IDirect3DDevice9* const d = gpu.CurrentDevice();  // (reset only in the first section, before g_lock)
    if (!d || !gpu.PrepareTarget(f.hwnd, f.bw, f.bh, dd_->FlipsWithoutVsync())) {
        gpu.Unlock();
        if (f.snap.buf) f.snap.buf->Release();
        stagingStale_ = true;
        gpuShown_ = active_ = false;
        PublishPresented(f.seq);  // (a Flip waiting for this frame goes on: none is coming)
        return;
    }
    ChooseSource(gpu, d, f);
    // The primary's colour controls, over the frame as it is shown by now (overlays get
    // their own as they're drawn). Without pixel shaders, by the CPU from the next frame on.
    if (f.source && f.colorOn && !f.colorCpu) {
        if (IDirect3DSurface9* c = ApplyColorGpu(d, f.source, f.sourceRect, f.color)) {
            f.source = c;
            f.sourceRect = {0, 0, f.sourceRect.right - f.sourceRect.left, f.sourceRect.bottom - f.sourceRect.top};
        } else if (ColorOnCpu(f.sw, f.sh)) {
            MarkDirty();
        }
    }

    if (f.source) DrawIntoWindow(gpu, d, f);
    if (!gpu.DrewSincePresent()) DrawCall(gpu, d);
    const bool timed = pacedPeriod && pacer_.WantsWait();
    if (timed) gpu.MarkPresent(false);
    const int64_t presentAt = QpcNow();
    const HRESULT hr = gpu.PresentTarget();
    const int64_t now = QpcNow();
    if (timed && SUCCEEDED(hr)) gpu.MarkPresent(true);
    if (f.heldRt) f.heldRt->Release();
    f.heldTime = Seconds() - got;
    gpu.Unlock();
    active_ = SUCCEEDED(hr);
    gpuShown_ = active_ && f.gpuFrame && f.source;
    if (FAILED(hr)) DD2D9_LOG("Present failed: 0x%08lx", hr);
    else if (!IsRectEmpty(&f.area) && !f.gpuSame) ClaimWindow(f.hwnd, this);  // a changed frame: the window shows this one
    PublishPresented(f.seq);
    if (SUCCEEDED(hr)) {
        lastPresent_ = now;
        if (f.hwnd != newWnd_ || f.bw != newW_ || f.bh != newH_) {
            newWnd_ = f.hwnd, newW_ = f.bw, newH_ = f.bh;
            newSince_ = GetTickCount();
        }
        if (pacedPeriod) {
            int64_t from = presentAt, to = now;
            if (timed) gpu.PresentWaited(&from, &to, presentAt + pacedPeriod * 3 / 4);  // (not into the next one's turn)
            f.waitTime = SecondsOf(to - from);
            if (pacer_.Presented(now - presentAt, to - from, pacedPeriod) && !loggedWaits_) {
                loggedWaits_ = true;
                DD2D9_LOG("presenter: presents wait for the refresh: one a refresh from here on, paced not to hold the game up");
            }
        }
    }
    CountPresent(f);
}

void Presenter::GammaOnSource(IDirect3DDevice9* d, Frame& f) {
    if (!f.gammaOn) return;
    if (IDirect3DSurface9* g = ApplyGammaGpu(d, f.source, f.sourceRect)) {
        f.source = g;
        f.sourceRect = {0, 0, f.sourceRect.right - f.sourceRect.left, f.sourceRect.bottom - f.sourceRect.top};
    } else if (GammaOnCpu(f.sw, f.sh)) {
        MarkDirty();  // (the CPU applies it from the next frame on)
    }
}

// The render target Direct3D drew the frame into. False: it went meanwhile.
bool Presenter::DrawnSource(Gpu& gpu, IDirect3DDevice9* d, Frame& f) {
    bool handled = false;
    shownKind_ = PresentKind::kNone;
    int times = 1;  // (resolution=: the image so many times its surface's size)
    if (IDirect3DSurface9* rt = GpuNewestSurface(f.snap.buf, &times)) {
        rt->AddRef();  // snap.buf may hold the last reference to it: released after Present
        f.heldRt = rt;
        f.source = rt;
        f.sourceRect = {f.src.left * times, f.src.top * times, f.src.right * times, f.src.bottom * times};
        f.keySrc = rt;
        f.keyRect = f.sourceRect;
        f.keyGammaOn = false;  // (before ApplyGammaGpu)
        if (f.snap.fmt.pal8) {
            if (IDirect3DSurface9* q = PaletteFrameGpu(gpu, palFrame_, rt, f.src, f.snap.pal)) {
                f.source = f.keySrc = q;
                f.sourceRect = f.keyRect = {0, 0, f.src.right - f.src.left, f.src.bottom - f.src.top};
            } else {
                MarkDirty();  // (read back from the next frame on)
            }
        }
        GammaOnSource(d, f);
        f.snap.buf->Release();
        f.snap.buf = nullptr;
        handled = true;
    }
    return handled;
}

// An 8- or 16-bit frame converted on the GPU. False: not done there.
bool Presenter::GpuConvertedSource(IDirect3DDevice9* d, Frame& f) {
    bool handled = false;
    if (f.wantGpuPal8) {
        const bool full = f.needAll || shownKind_ != PresentKind::kPal8;
        if (IDirect3DSurface9* out = PresentPal8Gpu(d, f.snap.buf, f.snap.serial, f.snap.pal, rawFrame_.data(),
                                                    int(f.sw), f.src, f.area, full, f.gamma, f.gammaVersion)) {
            f.source = f.keySrc = out;
            shownKind_ = PresentKind::kPal8;
            f.snap.buf->Release();
            f.snap.buf = nullptr;
            handled = true;
            static bool loggedPal8;
            if (!loggedPal8) {
                loggedPal8 = true;
                DD2D9_LOG("presenter: 8-bit palettized frames converted on the GPU");
            }
        }
    } else if (f.wantGpu16) {
        const bool full = f.needAll || shownKind_ != PresentKind::kNative16;
        if (IDirect3DSurface9* out =
                Present16Gpu(d, f.snap.fmt, rawFrame_.data(), int(f.sw * 2), f.src, f.area, full)) {
            f.source = f.keySrc = out;
            f.keyGammaOn = false;
            shownKind_ = PresentKind::kNative16;
            GammaOnSource(d, f);
            f.snap.buf->Release();
            f.snap.buf = nullptr;
            handled = true;
            static bool logged16;
            if (!logged16) {
                logged16 = true;
                DD2D9_LOG("presenter: 16-bit frames converted on the GPU");
            }
        }
    }
    return handled;
}

// The staging surface, what changed of the CPU's frame copied into it.
void Presenter::StagingSource(IDirect3DDevice9* d, Frame& f) {
    // (A GPU frame whose render target went meanwhile, or a GPU conversion fallback: converted now.)
    if (f.gpuFrame || f.wantGpuPal8 || f.wantGpu16) {
        if (f.gammaChanged || shownKind_ != PresentKind::kStaging32) f.area = f.src;
        const double t0 = Seconds();
        uint32_t* const at = frame_.data() + size_t(f.area.top - f.src.top) * f.sw + (f.area.left - f.src.left);
        Convert(f.snap, f.area, at, int(f.sw * 4));
        f.convertTime = Seconds() - t0;
    }
    if (EnsureStaging(d, f.sw, f.sh)) {
        f.source = f.keySrc = staging_;
        RECT dst = {f.area.left - f.src.left, f.area.top - f.src.top, f.area.right - f.src.left, f.area.bottom - f.src.top};
        D3DLOCKED_RECT lr;
        if (!IsRectEmpty(&dst) && SUCCEEDED(staging_->LockRect(&lr, &dst, 0))) {
            const size_t rowBytes = size_t(dst.right - dst.left) * 4;
            for (LONG y = dst.top; y < dst.bottom; y++)
                memcpy(static_cast<uint8_t*>(lr.pBits) + size_t(y - dst.top) * lr.Pitch,
                       frame_.data() + size_t(y) * f.sw + dst.left, rowBytes);
            staging_->UnlockRect();
            shownKind_ = PresentKind::kStaging32;
        } else if (!IsRectEmpty(&dst)) {
            stagingStale_ = true;  // convert everything next time
            shownKind_ = PresentKind::kNone;
        }
    } else {
        f.source = f.keySrc = nullptr;
        stagingStale_ = true;
        shownKind_ = PresentKind::kNone;
    }
    f.snap.buf->Release();
}

// The primary's pixels unchanged: what the last frame was converted into.
void Presenter::ShownSource(IDirect3DDevice9* d, Frame& f) {
    IDirect3DSurface9* const cur16 = staging16_[st16Cur_];
    if (shownKind_ == PresentKind::kPal8 && convOut_) {
        f.source = f.keySrc = convOut_;
    } else if (shownKind_ == PresentKind::kNative16 && cur16) {
        f.source = f.keySrc = cur16;
        f.keyGammaOn = false;
        GammaOnSource(d, f);
    } else if (staging_) {
        f.source = f.keySrc = staging_;
    } else {
        f.source = f.keySrc = nullptr;
    }
}

// The surface shown: a render target, or what the frame was converted into, sent to the GPU now.
void Presenter::ChooseSource(Gpu& gpu, IDirect3DDevice9* d, Frame& f) {
    // The frame's source: the render target as it is, or the staging surface the CPU copy
    // is converted into (also when the render target went meanwhile: read back then).
    f.source = staging_;
    f.sourceRect = {0, 0, LONG(f.sw), LONG(f.sh)};
    // The frame as converted: what overlays' destination keys are compared with (the
    // staging surface has the gamma ramp in: the key gets it too).
    f.keySrc = staging_;
    f.keyRect = f.sourceRect;
    if (!f.overlays.empty()) {
        EnterCriticalSection(&gammaLock_);
        f.keyGammaOn = gammaActive_;
        if (f.keyGammaOn) memcpy(f.keyGamma, gammaLut_, sizeof(f.keyGamma));
        LeaveCriticalSection(&gammaLock_);
    }
    bool handled = false;
    if (f.gpuFrame && f.snap.buf) handled = DrawnSource(gpu, d, f);
    if (!f.gpuFrame && f.snap.buf) handled = GpuConvertedSource(d, f);
    if (f.snap.buf) {
        StagingSource(d, f);
    } else if (!handled && !f.gpuFrame) {
        ShownSource(d, f);
    }
}

// The frame in the window's back buffer, scaled, with the overlays over it.
void Presenter::DrawIntoWindow(Gpu& gpu, IDirect3DDevice9* d, Frame& f) {
    IDirect3DSurface9* const bb = gpu.TargetBackBuffer();
    if (!bb) return;
    // Fitted into the target area of the back buffer (the client area's part on the
    // screen, see DDraw::PresentTarget).
    RECT tg;
    const RECT whole = {0, 0, LONG(f.bw), LONG(f.bh)};
    if (!IntersectRect(&tg, &f.target, &whole)) tg = whole;
    RECT dst = FitRect(f.sw, f.sh, UINT(tg.right - tg.left), UINT(tg.bottom - tg.top), f.modeSource);
    OffsetRect(&dst, tg.left, tg.top);
    // ColorFill rather than Clear: Clear works on the device's render target, which the
    // back buffer needn't be. Only the frame's part (the device's back buffer is larger).
    if (dst.left > 0 || dst.top > 0 || dst.right < LONG(f.bw) || dst.bottom < LONG(f.bh))
        d->ColorFill(bb, &whole, D3DCOLOR_XRGB(0, 0, 0));
    const UINT dw = UINT(dst.right - dst.left), dh = UINT(dst.bottom - dst.top);
    const UINT iw = UINT(f.sourceRect.right - f.sourceRect.left), ih = UINT(f.sourceRect.bottom - f.sourceRect.top);
    const bool same = dw == iw && dh == ih;
    IDirect3DSurface9* const cur16 = staging16_[st16Cur_];
    if (same || g_config.filter == 0) {
        if (FAILED(d->StretchRect(f.source, &f.sourceRect, bb, &dst, D3DTEXF_POINT)) &&
            f.source == cur16 && cur16 && EnsureConvOut(d, f.sw, f.sh) &&
            SUCCEEDED(d->StretchRect(cur16, &f.sourceRect, convOut_, nullptr, D3DTEXF_POINT))) {
            const RECT cr16 = {0, 0, LONG(f.sw), LONG(f.sh)};
            d->StretchRect(convOut_, &cr16, bb, &dst, D3DTEXF_POINT);
        }
    } else if (g_config.filter == 2 && dw > iw && dh > ih && DrawSharp(d, f.source, f.sourceRect, bb, dst)) {
        // Sharp bilinear: drawn.
    } else if (g_config.filter == 2 && dw > iw && dh > ih &&
               EnsurePrescaled(d, iw * ((std::max(dw, dh * iw / ih) + iw - 1) / iw),
                               ih * ((std::max(dw, dh * iw / ih) + iw - 1) / iw))) {
        // Without pixel shaders: enlarged with point sampling by the whole factor at
        // or above the scale (sharp pixels), then linear down to the size: only the
        // pixel edges blend, as near as StretchRect gets to the shader.
        d->StretchRect(f.source, &f.sourceRect, prescaled_, nullptr, D3DTEXF_POINT);
        d->StretchRect(prescaled_, nullptr, bb, &dst, D3DTEXF_LINEAR);
    } else {
        if (FAILED(d->StretchRect(f.source, &f.sourceRect, bb, &dst, D3DTEXF_LINEAR)) &&
            f.source == cur16 && cur16 && EnsureConvOut(d, f.sw, f.sh) &&
            SUCCEEDED(d->StretchRect(cur16, &f.sourceRect, convOut_, nullptr, D3DTEXF_POINT))) {
            const RECT cr16 = {0, 0, LONG(f.sw), LONG(f.sh)};
            d->StretchRect(convOut_, &cr16, bb, &dst, D3DTEXF_LINEAR);
        }
    }
    if (!f.overlays.empty() && !f.cpuOverlays &&
        !DrawOverlaysGpu(ovGpu_, gpu, d, f.overlays, bb, f.src, dst, f.keySrc, f.keyRect, f.keyPrimary ? &f.ovGdi : nullptr,
                         gdiSeq_, f.keyGammaOn ? f.keyGamma : nullptr))
        MarkDirty();  // no pixel shaders after all: the CPU path in the next frame
    bb->Release();
}

}  // namespace dd2d9
