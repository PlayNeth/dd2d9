// cpus=: the processors the game's threads run on.
//
// A machine of the time had one processor, but the game had it to itself: the sound was mixed
// in the kernel and the picture drawn by the card. Today the sound mixer, Direct3D 9 (DXVK's
// or wined3d's threads, the display driver's) and a recorder's capture are threads of the
// game's process too, and pinned with the game they take its one processor from it and from
// each other (sound that crackles, frames that wait). So each thread is pinned, not the
// process: one that starts in one of those modules is left on any processor, every other
// (the game's own, and Windows' that call it back: winmm's timers and wave callbacks) runs on
// cpus= processors. A thread that starts somewhere not recognised is pinned.
#include "shared.h"

#include <tlhelp32.h>

#include <algorithm>
#include <cwchar>

namespace shared {

namespace {

// (ddraw.dll: a DirectDraw wrapper's own threads, dd2d9's presenter or DDrawCompat's; Windows'
// own ddraw.dll starts none.)
const wchar_t* const kHelperModules[] = {L"d3d9.dll",          L"wined3d.dll",   L"winevulkan.dll", L"dxgi.dll",
                                         L"vulkan-1.dll",      L"opengl32.dll",  L"dsound.dll",     L"mmdevapi.dll",
                                         L"audioses.dll",      L"winepulse.drv", L"winealsa.drv",   L"wineoss.drv",
                                         L"winecoreaudio.drv", L"ddraw.dll"};
// Display drivers' user-mode parts and recorders' capture hooks, by how their names begin.
const wchar_t* const kHelperPrefixes[] = {L"nvd3dum", L"nvwgf2um", L"nvoglv",       L"atiumd", L"aticfx",
                                          L"atidxx",  L"amdxx",    L"amdxc",        L"atio",   L"igdumd",
                                          L"igd10",   L"ig9icd",   L"graphics-hook"};

// A thread starting at `start` is one of the helpers' (see above). Asked of the module each
// time, not remembered: a thread starts seldom, and an address means another module once
// the first is unloaded.
bool HelperThread(const void* start) {
    HMODULE m = nullptr, self = nullptr;
    constexpr DWORD kFlags = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
    if (!GetModuleHandleExW(kFlags, static_cast<LPCWSTR>(start), &m) || !m)
        return false;  // not in a module: the game's
    GetModuleHandleExW(kFlags, reinterpret_cast<LPCWSTR>(&HelperThread), &self);
    if (m == self) return true;  // the wrapper's own (dd2d9's presenter, gl2d9's front buffer thread)
    wchar_t path[MAX_PATH];
    const DWORD n = GetModuleFileNameW(m, path, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;
    const wchar_t* name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    bool helper = false;
    for (const wchar_t* h : kHelperModules) helper |= !_wcsicmp(name, h);
    for (const wchar_t* h : kHelperPrefixes) helper |= !_wcsnicmp(name, h, wcslen(h));
    if (!helper) return false;
    // The log names each module once (by where it is loaded: twice at worst).
    static HMODULE logged[16];
    static SRWLOCK lock = SRWLOCK_INIT;
    bool first = true;
    AcquireSRWLockExclusive(&lock);
    for (HMODULE l : logged) first &= l != m;
    if (first) {
        static size_t next;
        logged[next++ % 16] = m;
    }
    ReleaseSRWLockExclusive(&lock);
    if (first) SHARED_LOG("cpus: %ls's threads run on any processor", name);
    return true;
}

// The thread on the game's processors, unless it is a helper's.
void PinThread(HANDLE thread, DWORD id, DWORD_PTR mask) {
    using NtQueryInformationThreadFn = LONG(NTAPI*)(HANDLE, int infoClass, void* info, ULONG size, ULONG* returned);
    static const auto query =
        Proc<NtQueryInformationThreadFn>(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread");
    void* start = nullptr;  // ThreadQuerySetWin32StartAddress (unknown: pinned)
    const bool known = query && query(thread, 9, &start, sizeof(start), nullptr) >= 0 && start;
    const bool helper = known && HelperThread(start);
    if (!helper) SetThreadAffinityMask(thread, mask);
    if (LogLevel() < 2) return;
    // log=2: every thread, where it starts and what was done with it.
    HMODULE m = nullptr;
    wchar_t path[MAX_PATH] = L"";
    if (known &&
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(start), &m) &&
        m) {
        const DWORD n = GetModuleFileNameW(m, path, MAX_PATH);
        if (!n || n >= MAX_PATH) path[0] = 0;
    }
    const wchar_t* name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    SHARED_TRACE("cpus: thread %04lx starts in %ls+0x%lx: %s", id,
                 *name   ? name
                 : known ? L"no module"
                         : L"an unknown place",
                 static_cast<unsigned long>(reinterpret_cast<uintptr_t>(start) - reinterpret_cast<uintptr_t>(m)),
                 helper ? "left on any processor" : "on the game's");
}

// Calls `each` for every thread of the process there is now but this one.
template <class Fn>
void EveryOtherThread(Fn each) {
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 te = {};
    te.dwSize = sizeof(te);
    for (BOOL more = Thread32First(snap, &te); more; more = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != GetCurrentProcessId() || te.th32ThreadID == GetCurrentThreadId()) continue;
        if (const HANDLE t = OpenThread(THREAD_QUERY_INFORMATION | THREAD_SET_INFORMATION, FALSE, te.th32ThreadID)) {
            each(t, te.th32ThreadID);
            CloseHandle(t);
        }
    }
    CloseHandle(snap);
}

}  // namespace

// One logical processor per physical core (two hyperthreads of one core would be about one core's
// worth), the first core last (it takes most of the system's interrupts) when there are cores to
// spare.
bool ChooseProcessors(int wanted, Processors* out) {
    DWORD_PTR process = 0, system = 0;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &process, &system)) return false;
    std::vector<DWORD_PTR> cores;  // each core's first logical processor the process may use
    DWORD len = 0;
    GetLogicalProcessorInformation(nullptr, &len);
    std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> info(len / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION) + 1);
    len = DWORD(info.size() * sizeof(info[0]));
    if (GetLogicalProcessorInformation(info.data(), &len)) {
        for (DWORD i = 0; i < len / sizeof(info[0]); i++) {
            if (info[i].Relationship != RelationProcessorCore) continue;
            const DWORD_PTR usable = info[i].ProcessorMask & process;
            if (usable) cores.push_back(usable & (~usable + 1));  // its lowest bit
        }
    }
    if (cores.empty())  // no topology: the logical processors themselves
        for (unsigned bit = 0; bit < sizeof(DWORD_PTR) * 8; bit++)
            if (process & (DWORD_PTR(1) << bit)) cores.push_back(DWORD_PTR(1) << bit);
    if (int(cores.size()) > wanted) std::rotate(cores.begin(), cores.begin() + 1, cores.end());  // core 0 last
    DWORD_PTR mask = 0;
    int count = 0;
    for (DWORD_PTR c : cores) {
        if (count >= wanted) break;
        mask |= c;
        count++;
    }
    if (!mask) return false;
    *out = {mask, process, count};
    return true;
}

// (This thread first: the game's, loading the DLL. The others are there when it is loaded late.)
void PinThreads(DWORD_PTR mask) {
    PinThread(GetCurrentThread(), GetCurrentThreadId(), mask);
    EveryOtherThread([mask](HANDLE t, DWORD id) { PinThread(t, id, mask); });
}

void PinThisThread(DWORD_PTR mask) { PinThread(GetCurrentThread(), GetCurrentThreadId(), mask); }

void UnpinThreads(DWORD_PTR mask) {
    SetThreadAffinityMask(GetCurrentThread(), mask);
    EveryOtherThread([mask](HANDLE t, DWORD) { SetThreadAffinityMask(t, mask); });
}

}  // namespace shared
