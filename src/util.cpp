// The global locks, work deferred until g_lock is released, writable interface tables.
#include "common.h"

#include <winternl.h>

#include <vector>

namespace dd2d9 {

CRITICAL_SECTION g_lock;
Turns g_lockTurns;

namespace {
// Wraps after 71 minutes: for differences.
LONG Microseconds() {
    const int64_t now = QpcNow(), freq = QpcFreq();
    return LONG(uint32_t(now / freq * 1000000 + now % freq * 1000000 / freq));
}
}  // namespace

void Turns::EnterAsPresenter(CRITICAL_SECTION* cs) {
    if (TryEnterCriticalSection(cs)) return;
    InterlockedExchange(&presenter_, 1);
    InterlockedIncrement(&waiting_);
    EnterCriticalSection(cs);
    InterlockedDecrement(&waiting_);
    InterlockedExchange(&presenter_, 0);
}

void Turns::Wait(CRITICAL_SECTION* cs) {
    const LONG start = Microseconds();
    if (InterlockedIncrement(&waiting_) == 1) InterlockedExchange(&since_, start);
    EnterCriticalSection(cs);
    InterlockedDecrement(&waiting_);
    misses_ = 0;
    // The one who waited longest is in: for those who still wait the time starts now. (Another,
    // who came later, leaves it as it is.)
    if (LONG(uint32_t(start) - uint32_t(since_)) <= 0) InterlockedExchange(&since_, Microseconds());
}

void Turns::GiveWay() {
    const LONG start = Microseconds(), since = since_;
    const bool presenter = presenter_ != 0;
    if (!presenter && LONG(uint32_t(start) - uint32_t(since)) < 1000) return;
    // For a millisecond at most, whatever became of the one who waits.
    while (presenter ? presenter_ != 0 : waiting_ && since_ == since) {
        if (LONG(uint32_t(Microseconds()) - uint32_t(start)) >= 1000) {
            // Nobody came: no processor free for it yet, or a third thread has the lock. Tried again
            // in 10 ms; time after time, a thread ended as it waited (TerminateThread): once a second.
            if (presenter) return;
            const LONG misses = InterlockedIncrement(&misses_);
            InterlockedCompareExchange(&since_, LONG(uint32_t(start) + (misses < 10 ? 10000u : 1000000u)), since);
            return;
        }
        if (!SwitchToThread()) YieldProcessor();
    }
}
CRITICAL_SECTION g_displayLock;

void EnterDisplayLock() {
    while (!TryEnterCriticalSection(&g_displayLock)) {
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 1, QS_SENDMESSAGE);
        MSG m;
        PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);  // runs the sent ones
    }
}

bool WaitPumping(HANDLE h, DWORD timeoutMs, HANDLE other) {
    const HANDLE hs[2] = {h, other};
    const DWORD n = other ? 2 : 1;
    const DWORD start = GetTickCount();
    for (;;) {
        const DWORD elapsed = GetTickCount() - start;
        if (elapsed >= timeoutMs) return WaitForMultipleObjects(n, hs, FALSE, 0) < WAIT_OBJECT_0 + n;
        DWORD r = MsgWaitForMultipleObjects(n, hs, FALSE, timeoutMs - elapsed, QS_SENDMESSAGE);
        if (r < WAIT_OBJECT_0 + n) return true;
        if (r != WAIT_OBJECT_0 + n) return false;
        MSG msg;
        PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);  // dispatches the sent messages
    }
}

// Whether this thread holds the loader lock (it is in some DLL's DllMain): the PEB's
// LoaderLock, a critical section, names its owner. No thread can start or end meanwhile.
bool HoldsLoaderLock() {
    const auto* peb = reinterpret_cast<const BYTE*>(CurrentTeb()->ProcessEnvironmentBlock);
    const RTL_CRITICAL_SECTION* lock = *reinterpret_cast<RTL_CRITICAL_SECTION* const*>(peb + (sizeof(void*) == 4 ? 0xA0 : 0x110));
    return lock && lock->OwningThread == reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(GetCurrentThreadId()));
}

volatile LONG g_deferredCount = 0;

namespace {
struct Deferred {
    void (*fn)(void*);
    void* arg;
};
thread_local std::vector<Deferred>* t_deferred;
}  // namespace

void RunWhenUnlocked(void (*fn)(void*), void* arg) {
    if (!LockHeldByMe()) {
        fn(arg);
        return;
    }
    if (!t_deferred) t_deferred = new std::vector<Deferred>();
    t_deferred->push_back({fn, arg});
    InterlockedIncrement(&g_deferredCount);
}

void RunDeferred() {
    while (t_deferred && !t_deferred->empty() && !LockHeldByMe()) {
        Deferred d = t_deferred->front();
        t_deferred->erase(t_deferred->begin());
        InterlockedDecrement(&g_deferredCount);
        d.fn(d.arg);
    }
    if (t_deferred && t_deferred->empty()) {  // (a thread's list goes when it has nothing left: none leaks with the thread)
        delete t_deferred;
        t_deferred = nullptr;
    }
}

void MakeVtblWritable(const void* obj) {
    void* const vtbl = *static_cast<void* const*>(obj);
    MEMORY_BASIC_INFORMATION mi;
    if (!VirtualQuery(vtbl, &mi, sizeof(mi))) return;
    const DWORD writable = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if (mi.Protect & writable) return;
    DWORD old;
    // Up to 64 methods: the largest interface here (IDirectDrawSurface7) has 49.
    if (!VirtualProtect(vtbl, 64 * sizeof(void*), PAGE_READWRITE, &old))
        DD2D9_LOG("could not make an interface table writable (%lu)", GetLastError());
}

}  // namespace dd2d9
