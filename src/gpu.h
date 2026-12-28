// The Direct3D 9 device of a DirectDraw object, shared by presentation and Direct3D.
//
// Created once, windowed, its focus window a hidden one of its own and its device window
// the game's (overlay tools may take that one for the program's window), and never Reset for
// the game window's sake: its implicit back buffer is as large as the largest monitor, the
// frame is drawn into its top left and presented into the game's window with
// IDirect3DDevice9::Present (a source rectangle, the window as destination). So the game's
// GPU resources (render targets, textures) survive window changes, and overlay and capture
// tools that hook the device's Present (RivaTuner, Afterburner) see the frames. A window
// larger than that back buffer gets an additional swap chain. See re/d3d-design.md, section 2.
// d3d9.h is not included here: it conflicts with the Direct3D 7 headers (d3d.h), so only
// the Direct3D 9 side's own source files include it (gpu.cpp, presenter.cpp, ...).
#pragma once
#include "common.h"

#include <emmintrin.h>
#include <vector>

struct IDirect3D9;
struct IDirect3D9Ex;
struct IDirect3DDevice9;
struct IDirect3DQuery9;
struct IDirect3DSwapChain9;
struct IDirect3DBaseTexture9;
struct IDirect3DSurface9;
struct IDirect3DVertexDeclaration9;
struct IDirect3DVertexBuffer9;
struct IDirect3DIndexBuffer9;

namespace dd2d9 {

// Windows' d3d9.dll or the game's, as configured.
IDirect3D9* CreateD3D9();
IDirect3D9Ex* CreateD3D9Ex();  // null where that d3d9.dll has none

// The lowest and highest of n 16-bit indices (none: 0xFFFF and 0), sixteen at a time: a mesh
// draw's indices are gone through for their range by the front end and again by
// GpuContext::Draw, and one at a time that took as long as packing its vertices.
inline void IndexRange16(const WORD* idx, size_t n, WORD* lo, WORD* hi) {
    WORD l = 0xFFFF, h = 0;
    size_t i = 0;
    if (n >= 16) {
        // (SSE2 has only the signed 16-bit minimum and maximum: the indices with their top
        // bit flipped keep their order as signed numbers.)
        const __m128i flip = _mm_set1_epi16(short(0x8000));
        __m128i mn = _mm_set1_epi16(0x7FFF), mx = _mm_set1_epi16(short(0x8000));
        for (; i + 8 <= n; i += 8) {
            const __m128i v = _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(idx + i)), flip);
            mn = _mm_min_epi16(mn, v);
            mx = _mm_max_epi16(mx, v);
        }
        alignas(16) WORD a[8], b[8];
        _mm_store_si128(reinterpret_cast<__m128i*>(a), _mm_xor_si128(mn, flip));
        _mm_store_si128(reinterpret_cast<__m128i*>(b), _mm_xor_si128(mx, flip));
        for (int k = 0; k < 8; k++) {
            if (a[k] < l) l = a[k];
            if (b[k] > h) h = b[k];
        }
    }
    for (; i < n; i++) {
        if (idx[i] < l) l = idx[i];
        if (idx[i] > h) h = idx[i];
    }
    *lo = l, *hi = h;
}

// The range IndexRange16 found for one set of indices, kept while one Direct3D 7 draw call
// lasts (Device7::DrawCommon and DrawVB, IndexMemoScope): the checks after SafeIndices's (the zero
// normal's copy, LightOnCpu, GpuContext::Draw) take it instead of going through the indices
// again. Only the same pointer and count; nothing outlives the call (the game may rewrite its
// indices between calls). g_lock.
struct IndexMemo {
    const WORD* idx = nullptr;
    size_t n = 0;
    WORD lo = 0, hi = 0;
};
extern IndexMemo g_indexMemo;
inline void IndexRangeOf(const WORD* idx, size_t n, WORD* lo, WORD* hi) {
    if (idx && idx == g_indexMemo.idx && n == g_indexMemo.n) {
        *lo = g_indexMemo.lo, *hi = g_indexMemo.hi;
        return;
    }
    IndexRange16(idx, n, lo, hi);
}
struct IndexMemoScope {
    IndexMemoScope() = default;
    IndexMemoScope(const IndexMemoScope&) = delete;
    IndexMemoScope& operator=(const IndexMemoScope&) = delete;
    ~IndexMemoScope() { g_indexMemo = IndexMemo{}; }
};

// GpuContext::Draw sets a vertex declaration or a stage's texture only when it isn't the one
// it set last on that device (Gpu::lastDecl, Gpu::lastTex). Anything else that sets a
// device's vertex format or textures (GPU blits, the presenter, overlays) goes through
// SetFvf9 and SetTexture9, and a device made, reset, released or presented bumps the epoch
// too: Draw's record is then stale. Gpu lock held.
extern volatile LONG g_deviceStateEpoch;
inline void DeviceStateChanged() { InterlockedIncrement(&g_deviceStateEpoch); }
HRESULT SetFvf9(IDirect3DDevice9* d, DWORD fvf);
HRESULT SetTexture9(IDirect3DDevice9* d, DWORD stage, IDirect3DBaseTexture9* t);

class Gpu;
// gpu2d's sprites (gpu2d.cpp): the quads queued for one target and texture, drawn when
// anything else takes the Gpu lock (Gpu::Lock), so they keep their place among every other
// use of the device. Discard: their references dropped undrawn (the device going).
void FlushSpritesOnLock(Gpu& g);
void DiscardSprites(Gpu& g);

class Gpu {
public:
    // Something holding D3DPOOL_DEFAULT resources of this device: they must go before a
    // Reset (device lost) or when the device is released.
    struct Owner {
        virtual void ReleaseGpuResources() = 0;
        // The device itself goes (Release): its resources go, and the owner is no longer one.
        virtual void GpuReleased() { ReleaseGpuResources(); }
        // Antialiasing goes off on the device (MultisamplingOff): no multisampled resource
        // kept. Lock held.
        virtual void MultisamplingOff(IDirect3DDevice9*) {}
    };

    Gpu() { InitializeCriticalSection(&lock_); }
    ~Gpu();
    Gpu(const Gpu&) = delete;
    Gpu& operator=(const Gpu&) = delete;

    // Device use from any thread: in between these (D3D9's own MULTITHREADED lock covers
    // single calls, this one sequences of them).
    // (The outermost Lock draws gpu2d's queued sprites first: see FlushSpritesOnLock.)
    void Lock() {
        if (wanted_ && lock_.OwningThread != reinterpret_cast<HANDLE>(ULONG_PTR(GetCurrentThreadId()))) LetPresenterIn(&wanted_);
        EnterCriticalSection(&lock_);
        Locked();
    }
    void LockAsPresenter() {  // (see EnterAsPresenter; Unlock as after Lock)
        EnterAsPresenter(&lock_, &wanted_);
        Locked();
    }
    void Unlock() {
        --lockDepth_;
        LeaveCriticalSection(&lock_);
    }
    // After a frame given to the screen without waiting for it: the game held back while the GPU
    // is more than a few milliseconds of drawing behind it. A game that flips as fast as it can
    // (thousands of frames a second, few of them shown) otherwise fills the GPU's queue, and the
    // frame the presenter then puts on the screen waits behind them all (wrapbench's 2d-fill:
    // presents of 20 ms, about 20 a second). No lock held.
    void KeepUp();
    // PresentTarget, then how long that present waited for the screen: MarkPresent before and
    // after it (Lock held), then PresentWaited, no lock held, once the frame has gone through
    // (until `giveUp` at most): from when to when it waited (QueryPerformanceCounter). DXVK's
    // Present returns at once, and it is the next call to wait for the GPU, a game's read back,
    // that waits for the screen instead, with the device held. `from` starts as when the
    // present was asked for. False: not known (no queries on this device).
    void MarkPresent(bool after);
    bool PresentWaited(int64_t* from, int64_t* to, int64_t giveUp);
    // gpu2d's queued sprites (gpu2d.cpp's SpriteBatch). Lock held.
    void* sprites = nullptr;
    bool spritesPending = false;

    // The device, created if needed and usable now (Reset if it was lost and can be);
    // nullptr while it is lost or can't be created. Lock held.
    IDirect3DDevice9* Ensure();
    // The calling thread is the presenter's: one that comes back for the device as long as
    // it lives, even after a pause (a mode change), so a lost device made on it is left to
    // it to reset (Ensure). Lock held.
    void PresenterThreadHere() { presenterId_ = GetCurrentThreadId(); }
    // The calling thread drew primitives with the device (GpuContext::Draw): if it is the
    // one that made the device, it is a thread that comes back for it (Ensure). Lock held.
    void NoteDraw() {
        if (!creatorDrew_ && GetCurrentThreadId() == creatorId_) creatorDrew_ = true;
    }
    // The game's window: the device's window when it is made (see Ensure). Any thread.
    void SetWindowHint(HWND h) { InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&hint_), h); }
    // The device is a Direct3D 9Ex one (d3d9ex=on): it has no managed textures (gpukept.h) and is
    // never lost, only hung or removed (Ensure makes another then). Lock held.
    bool Ex() const { return ex_; }
    // The device as it is, not made, reset or checked (it may be lost): for calls that must
    // not reset it. Lock held.
    IDirect3DDevice9* CurrentDevice() const { return dev_; }

    // A frame for `hwnd`'s client area at w x h: whether it can be drawn (into
    // TargetBackBuffer's top left w x h) and presented (PresentTarget). Lock held, after Ensure().
    // immediate: presented at once, not at a vblank (the game flips without vsync), where
    // the device itself waits for one: through a swap chain of its own then.
    bool PrepareTarget(HWND hwnd, UINT w, UINT h, bool immediate);
    IDirect3DSurface9* TargetBackBuffer();  // referenced; nullptr if it can't be had
    HRESULT PresentTarget();
    // Vsync under the desktop compositor (see gpu.cpp): Present doesn't wait, dd2d9 paces
    // the frames itself. Asks the compositor each time (logs a change). Any thread; static:
    // no device needed.
    static bool CompositorPaced();
    // Its clock: QueryPerformanceCounter's value at the last vblank, and the refresh period
    // in its units. False with vsync=off, under Wine, while composition is off, or when the
    // compositor won't tell.
    static bool CompositorClock(int64_t* vblank, int64_t* period);
    void DropSwapChain();  // Lock held: no longer presenting into PrepareTarget's window

    // Counts device creations and resets: the device's states and D3DPOOL_DEFAULT resources
    // are new since a different value. Lock held.
    unsigned Generation() const { return generation_; }
    // The GpuContext (gpures.h) whose states the device holds now: another one taking over
    // sends all of its own again. Lock held.
    const void* stateOwner = nullptr;
    // What GpuContext::Draw set last on the device: the vertex declaration and each stage's
    // texture, each valid while g_deviceStateEpoch has the value recorded with it (-1: none
    // yet). Lock held.
    IDirect3DVertexDeclaration9* lastDecl = nullptr;
    LONG lastDeclEpoch = -1;
    // One past the highest light any context has turned on in the device: turned off when
    // another takes over (GpuContext::Begin), which knows its own lights only.
    DWORD lightsTop = 0;
    IDirect3DBaseTexture9* lastTex[8] = {};
    LONG lastTexEpoch = -1;
    IDirect3DVertexBuffer9* lastVb = nullptr;
    UINT lastVbStride = 0;
    LONG lastVbEpoch = -1;
    IDirect3DIndexBuffer9* lastIb = nullptr;
    LONG lastIbEpoch = -1;
    // Direct3D 9 draws only inside BeginScene/EndScene, and presents only outside: a scene
    // opens with the first draw and closes before anything presents or reads back. Lock held.
    void OpenScene();
    void CloseScene();
    // Something drew (opened a scene) since the last PresentTarget. Lock held.
    bool DrewSincePresent() const { return drew_; }
    void RestoreDrew(bool v) { drew_ = v; }
    // Antialiasing turned off on this device (MultisamplingOff): no multisampled surface made
    // from then on. Lock held.
    bool msaaOff = false;
    // resolution=: the times Direct3D's targets are drawn larger (GpuTargetSize). Lock held.
    int drawScale = 1;

    void AddOwner(Owner* o);     // Lock held (may throw std::bad_alloc: nothing is added)
    void RemoveOwner(Owner* o);  // Lock held
    bool Unused() const { return owners_.empty(); }  // Lock held
    // Each owner's MultisamplingOff (none removes itself there), msaaOff set first. Lock held.
    void MultisamplingOff(IDirect3DDevice9* d) {
        msaaOff = true;
        for (Owner* o : owners_) o->MultisamplingOff(d);
    }
    void Release();              // Lock held: everything goes (the DirectDraw object is going)

private:
    void ReleaseResources();  // owners' resources and the swap chain
    HWND MakeWindow();
    bool MakeDevice();  // dev_ (and d3d_), as Ensure needs it
    void DropDevice();  // dev_ gone, with everything made on it
    void NotePresented(HRESULT hr);

    CRITICAL_SECTION lock_;
    void Locked() {
        if (++lockDepth_ == 1 && spritesPending) FlushSpritesOnLock(*this);
    }
    LockWanted wanted_ = 0;  // the presenter waits for lock_
    int lockDepth_ = 0;  // (the owning thread's Lock calls in, Lock held)
    IDirect3D9* d3d_ = nullptr;
    IDirect3DDevice9* dev_ = nullptr;
    bool ex_ = false;  // both are 9Ex's
    HRESULT exPresents_ = S_OK;  // 9Ex: Present's last answer, of those it goes on with
    HRESULT exGone_ = S_OK;      // 9Ex: what Present said of a device that is of no more use
    HWND window_ = nullptr;  // the device's own (hidden) window, on a thread of its own
    HANDLE windowThread_ = nullptr;
    bool windowThreadHolds_ = false;  // that thread keeps dd2d9 loaded while it runs (MakeWindow)
    UINT devW_ = 0, devH_ = 0;  // its implicit back buffer (decided at creation)
    HWND hint_ = nullptr;       // SetWindowHint's
    HWND devWindow_ = nullptr;  // the implicit swap chain's window (the game's, or window_)
    HWND DeviceWindow();        // for a creation or Reset
    HWND targetWnd_ = nullptr;  // PrepareTarget's
    UINT targetW_ = 0, targetH_ = 0;
    IDirect3DSwapChain9* swap_ = nullptr;  // for a target larger than the implicit back buffer
    HWND swapWnd_ = nullptr;
    UINT swapW_ = 0, swapH_ = 0;
    UINT swapInterval_ = 0;
    bool immediateRefused_ = false;  // an immediate swap chain's Present failed: not tried again on this device
    HWND swapFailWnd_ = nullptr;  // the swap chain PrepareTarget couldn't make on this device
    UINT swapFailW_ = 0, swapFailH_ = 0, swapFailInterval_ = 0;
    DWORD swapFailAt_ = 0;  // when it last failed (tried again 2 s on)
    std::vector<Owner*> owners_;
    unsigned generation_ = 0;
    bool inScene_ = false;
    bool drew_ = false;
    bool failed_ = false;  // creation failed: not retried every frame
    DWORD failedAt_ = 0;
    // The thread that made the device (the only one Direct3D 9 lets reset it), and since when
    // another thread has been waiting for it to (Ensure).
    DWORD creatorId_ = 0;
    HANDLE creator_ = nullptr;
    DWORD creatorSeenAt_ = 0;  // when that thread last asked for the device
    bool creatorDrew_ = false;  // it has drawn with it (NoteDraw)
    DWORD presenterId_ = 0;    // (PresenterThreadHere)
    bool resetWaiting_ = false;
    DWORD resetWaitingSince_ = 0;
    // KeepUp's: queries the GPU answers once it has done what came before them, used in turn.
    static constexpr int kFences = 2;
    IDirect3DQuery9* fences_[kFences] = {};
    bool fenceSent_[kFences] = {};
    int fence_ = 0;
    volatile LONG64 fencedAt_ = 0;  // when the last one was sent (QueryPerformanceCounter)
    volatile LONG64 fenceEvery_ = 0;  // how long until the next
    IDirect3DQuery9* marks_[2] = {};  // MarkPresent's
    bool markSent_[2] = {};
    void ReleaseFences();
    static constexpr DWORD kResetWaitMs = 200;
};

// Holds a Gpu's lock for a scope.
class GpuGuard {
public:
    explicit GpuGuard(Gpu& g) : g_(g) { g_.Lock(); }
    GpuGuard(Gpu& g, Guard::Presenter) : g_(g) { g_.LockAsPresenter(); }
    ~GpuGuard() { g_.Unlock(); }
    GpuGuard(const GpuGuard&) = delete;
    GpuGuard& operator=(const GpuGuard&) = delete;

private:
    Gpu& g_;
};

}  // namespace dd2d9
