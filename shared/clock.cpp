// The performance counter, waits by it, fpslimit=, and the desktop compositor's clock.
#include "shared.h"

#include <dwmapi.h>

#include <atomic>

namespace shared {

int64_t QpcNow() {
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return c.QuadPart;
}

int64_t QpcFreq() {
    // (Not a static initialized by the call, whose guard may wait for another thread: the hooks ask
    // from inside the game's locks and timer callbacks. Two threads asking first store the same.)
    static std::atomic<int64_t> freq{0};
    int64_t f = freq.load(std::memory_order_relaxed);
    if (!f) {
        LARGE_INTEGER q;
        f = QueryPerformanceFrequency(&q) && q.QuadPart > 0 ? q.QuadPart : 1;
        freq.store(f, std::memory_order_relaxed);
    }
    return f;
}

// The system's timer at 1 ms, for the rest of the process. (winmm.dll loaded only then.)
static void FineTimer() {
    static LONG set;
    if (InterlockedExchange(&set, 1)) return;
    if (auto begin = Proc<UINT(WINAPI*)(UINT)>(LoadSystemDll(L"winmm.dll"), "timeBeginPeriod")) begin(1);
}

// Sleeps until QueryPerformanceCounter reaches `target`: a high-resolution waitable timer
// (Windows 10 1803 and later) for all but the last half millisecond, which is spun; without
// one, Sleep for all but the last ~1.5 ms, with the system's timer at 1 ms (asked once: at the
// default 15.6 ms a Sleep(15) took 31 ms, and fpslimit=60 gave an erratic 32-64 fps). (Spinning
// the last 2 ms on Sleep(0) cost the game its only core with cpus=1.)
void SleepUntilQpc(int64_t target) {
    // A timer for this wait only, made when there is a wait long enough for it. A timer kept
    // per thread (thread_local) was never closed: DllMain turns thread notifications off, and
    // with them the thread-exit callbacks that would have run its destructor.
    struct Timer {
        HANDLE h = nullptr;
        ~Timer() {
            if (h) CloseHandle(h);
        }
    } waitable;
    bool tried = false;
    for (;;) {
        const int64_t left = target - QpcNow();
        if (left <= 0) return;
        const double ms = double(left) * 1000.0 / double(QpcFreq());
        if (!tried && ms > 0.6) {
            tried = true;
            waitable.h = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
            if (!waitable.h) FineTimer();
        }
        if (waitable.h && ms > 0.6) {
            LARGE_INTEGER due;
            due.QuadPart = -int64_t((ms - 0.5) * 10000.0);  // relative, in 100 ns
            if (SetWaitableTimer(waitable.h, &due, 0, nullptr, nullptr, FALSE)) {
                WaitForSingleObject(waitable.h, INFINITE);
                continue;
            }
            // (Refused: Sleep from here on, not a busy wait for the rest.)
            CloseHandle(waitable.h);
            waitable.h = nullptr;
            FineTimer();
        }
        if (!waitable.h && ms > 2.0) Sleep(DWORD(ms - 1.5));
        // The last of it: the processor offered to the process's other threads meanwhile (with cpus=1
        // they share the game's one: its sound, a renderer's thread).
        else if (!SwitchToThread()) YieldProcessor();
    }
}

// Frames 1/perSecond s apart. A frame later than a whole period starts the count again (no burst
// of frames to catch up).
void LimitFrame(int perSecond) {
    if (perSecond <= 0) return;
    static SRWLOCK lock = SRWLOCK_INIT;
    static int64_t next;
    AcquireSRWLockExclusive(&lock);
    const int64_t period = QpcFreq() / perSecond;
    const int64_t now = QpcNow();
    if (!next || now > next + period) next = now;
    SleepUntilQpc(next);
    next += period;
    ReleaseSRWLockExclusive(&lock);
}

// ---------------------------------------------------------------- the desktop compositor

namespace {
using DwmTimingFn = HRESULT(WINAPI*)(HWND, DWM_TIMING_INFO*);
using DwmEnabledFn = HRESULT(WINAPI*)(BOOL*);
struct Dwm {
    DwmTimingFn timing = nullptr;
    DwmEnabledFn enabled = nullptr;
};
const Dwm& DwmFunctions() {
    static const Dwm dwm = [] {
        Dwm r;
        if (OnWine()) return r;
        const HMODULE m = LoadSystemDll(L"dwmapi.dll");
        r.enabled = Proc<DwmEnabledFn>(m, "DwmIsCompositionEnabled");
        r.timing = Proc<DwmTimingFn>(m, "DwmGetCompositionTimingInfo");
        if (!r.enabled || !r.timing) r = Dwm();
        return r;
    }();
    return dwm;
}
}  // namespace

// The compositor's clock: QueryPerformanceCounter's value at the last vblank, and the refresh
// period in its units. False under Wine, while composition is off, or when the compositor won't
// tell.
bool CompositorClock(int64_t* vblank, int64_t* period) {
    const Dwm& dwm = DwmFunctions();
    if (!dwm.timing) return false;
    DWM_TIMING_INFO t = {};
    t.cbSize = sizeof(t);
    // (nullptr: the whole desktop's timing, as Windows 8.1 and later require; fails while
    // composition is off)
    if (FAILED(dwm.timing(nullptr, &t)) || !t.qpcRefreshPeriod || !t.qpcVBlank) return false;
    *vblank = int64_t(t.qpcVBlank);
    *period = int64_t(t.qpcRefreshPeriod);
    return true;
}

// (What the log says of it: the frames are paced by the wrapper then, by Direct3D 9 otherwise.)
bool CompositorOn() {
    const Dwm& dwm = DwmFunctions();
    BOOL on = FALSE;
    const bool paced = dwm.enabled && SUCCEEDED(dwm.enabled(&on)) && on;
    static volatile LONG logged = -1;  // what the log said last (-1: nothing yet)
    if (InterlockedExchange(&logged, paced) != LONG(paced))
        SHARED_LOG("%s", paced ? "vsync: frames paced by " SHARED_NAME " to the desktop compositor's refresh"
                               : "vsync: Direct3D 9's (Wine, or no desktop compositor)");
    return paced;
}

}  // namespace shared
