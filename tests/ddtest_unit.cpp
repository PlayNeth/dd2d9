// ddtest: the unit checks (blits, keys, conversion, GDI, flipping, surface lifetimes).
#include "ddtest.h"

int RunUnit() {
    {  // The processors the program is told of are numbered from 0, as any machine's are
       // (cpus=1 gives it one, whichever real one that is: mask 1), and the affinity calls
       // agree with GetSystemInfo.
        SYSTEM_INFO si = {};
        GetSystemInfo(&si);
        const DWORD n = si.dwNumberOfProcessors;
        const DWORD_PTR all = n >= sizeof(DWORD_PTR) * 8 ? ~DWORD_PTR(0) : (DWORD_PTR(1) << n) - 1;
        DWORD_PTR process = 0, system = 0;
        const BOOL got = GetProcessAffinityMask(GetCurrentProcess(), &process, &system);
        CHECK(n >= 1 && si.dwActiveProcessorMask == all && got && system == all && process && !(process & ~all),
              "%lu processor(s): active mask 0x%lx, process 0x%lx, system 0x%lx", n, static_cast<unsigned long>(si.dwActiveProcessorMask),
              static_cast<unsigned long>(process), static_cast<unsigned long>(system));
        const DWORD_PTR lowest = process & (~process + 1);
        const DWORD_PTR before = SetThreadAffinityMask(GetCurrentThread(), lowest);
        const DWORD_PTR again = SetThreadAffinityMask(GetCurrentThread(), before ? before : process);
        CHECK(before && !(before & ~all) && again == lowest, "SetThreadAffinityMask(0x%lx): was 0x%lx, then 0x%lx",
              static_cast<unsigned long>(lowest), static_cast<unsigned long>(before), static_cast<unsigned long>(again));
        if (n < sizeof(DWORD_PTR) * 8) {
            SetLastError(0);
            const DWORD_PTR beyond = SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR(1) << n);
            CHECK(beyond == 0 && GetLastError() == ERROR_INVALID_PARAMETER,
                  "SetThreadAffinityMask with a processor the machine doesn't have: 0x%lx, error %lu", static_cast<unsigned long>(beyond),
                  GetLastError());
        }
    }
    {  // cpus=: the game's threads share its processors. Told of one processor, this thread
       // and one it starts are found on the same real one every time they look.
        using NumberFn = DWORD(WINAPI*)();
        const auto number =
            reinterpret_cast<NumberFn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("kernel32"), "GetCurrentProcessorNumber")));
        SYSTEM_INFO si = {};
        GetSystemInfo(&si);
        if (number && si.dwNumberOfProcessors == 1) {
            DWORD seen[2] = {0, 0};  // a bit for each processor this thread, and the other, ran on
            DWORD id;
            const HANDLE t = CreateThread(nullptr, 0, SeesProcessors, &seen[1], 0, &id);
            SeesProcessors(&seen[0]);
            const DWORD ended = WaitForSingleObject(t, 5000);
            CloseHandle(t);
            CHECK(ended == WAIT_OBJECT_0 && seen[0] && seen[0] == seen[1] && !(seen[0] & (seen[0] - 1)),
                  "told of 1 processor: this thread ran on processors 0x%lx, a thread it started on 0x%lx", seen[0], seen[1]);
        } else {
            fprintf(g_out, "SKIP the game's threads on one processor: %s\n", number ? "told of more than one" : "no GetCurrentProcessorNumber");
        }
    }
    {  // A thread terminated while it waits ends with the code given, and threads start after
       // it (safeterminate: the terminated one doesn't take the loader's lock with it).
        const HANDLE never = CreateEventA(nullptr, TRUE, FALSE, nullptr);
        DWORD id;
        const HANDLE t = CreateThread(nullptr, 0, WaitsForEver, never, 0, &id);
        Sleep(20);
        const BOOL killed = TerminateThread(t, 7);
        DWORD code = 0;
        const DWORD ended = WaitForSingleObject(t, 2000);
        GetExitCodeThread(t, &code);
        CHECK(killed && ended == WAIT_OBJECT_0 && code == 7, "TerminateThread of a waiting thread: %d, wait 0x%lx, exit code %lu", killed,
              ended, code);
        const HANDLE set = CreateEventA(nullptr, TRUE, TRUE, nullptr);  // (signalled: that thread ends at once)
        const HANDLE next = CreateThread(nullptr, 0, WaitsForEver, set, 0, &id);
        const DWORD ran = WaitForSingleObject(next, 2000);
        CHECK(ran == WAIT_OBJECT_0, "a thread started after it runs to its end (wait 0x%lx)", ran);
        CloseHandle(next);
        CloseHandle(set);
        CloseHandle(t);
        CloseHandle(never);
    }
    IDirectDraw7* dd = nullptr;
    HRESULT hr = DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    CHECK(SUCCEEDED(hr) && dd, "DirectDrawCreateEx -> 0x%08lx", hr);
    if (!dd) return 1;
    HWND hwnd = MakeWindow(WS_OVERLAPPEDWINDOW, 320, 240);
    CHECK(SUCCEEDED(dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL)), "SetCooperativeLevel(NORMAL)");

    {
        // DirectDrawEnumerateEx lists the primary display driver, then with
        // DDENUM_ATTACHEDSECONDARYDEVICES each display by GUID, \\.\DISPLAYn and monitor,
        // as ddraw.dll does (the Video Mixing Renderer 7 lists its monitors from them).
        std::vector<EnumEntry> plain, all;
        DirectDrawEnumerateExA(CollectDevice, &plain, 0);
        CHECK(plain.size() == 1 && !plain[0].hasGuid && !plain[0].monitor && !strcmp(plain[0].name, "display"),
              "DirectDrawEnumerateEx(0): the primary display driver alone (got %u)", unsigned(plain.size()));
        DirectDrawEnumerateExA(CollectDevice, &all, DDENUM_ATTACHEDSECONDARYDEVICES);
        const HMONITOR mine = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        bool named = all.size() >= 2 && !all[0].hasGuid, found = false;
        for (size_t i = 1; i < all.size(); i++) {
            named = named && all[i].hasGuid && all[i].monitor && !strncmp(all[i].name, "\\\\.\\DISPLAY", 11);
            found = found || all[i].monitor == mine;
        }
        CHECK(named && found, "DirectDrawEnumerateEx(ATTACHEDSECONDARYDEVICES): %u devices, each display named, "
              "the window's monitor among them", unsigned(all.size()));
        if (all.size() >= 2) {
            IDirectDraw7* other = nullptr;
            hr = DirectDrawCreateEx(&all[1].guid, reinterpret_cast<void**>(&other), IID_IDirectDraw7, nullptr);
            CHECK(SUCCEEDED(hr) && other, "DirectDrawCreateEx(a display's GUID) -> 0x%08lx", hr);
            if (other) other->Release();
        }
    }

    {
        // A multimedia timer's callback that keeps none of EBX, ESI, EDI and EBP, leaves the
        // direction flag set and returns as cdecl (Mega Man X's left ESI 0x10, and the timer
        // thread of Windows 10 and 11, Wine's too, crashed reading 0x20): periodic and
        // one-shot timers, dd2d9 putting back what it should have kept (safetimers=on).
        UINT id = timeSetEvent(10, 1, BadTimeProc, 0, TIME_PERIODIC | TIME_KILL_SYNCHRONOUS);
        Sleep(300);
        timeKillEvent(id);
        Sleep(50);
        const LONG periodic = g_badTicks;
        timeSetEvent(10, 1, BadTimeProc, 0, TIME_ONESHOT);
        Sleep(200);
        // (And timeSetEvent looked up by name, as a game that also ran without winmm would.)
        using TimeSetEventFn = MMRESULT(WINAPI*)(UINT, UINT, LPTIMECALLBACK, DWORD_PTR, UINT);
        const auto byName = reinterpret_cast<TimeSetEventFn>(
            reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("winmm.dll"), "timeSetEvent")));
        if (byName) byName(10, 1, BadTimeProc, 0, TIME_ONESHOT);
        Sleep(200);
        CHECK(id && byName && periodic >= 5 && g_badTicks - periodic == 2,
              "timeSetEvent: a callback that doesn't keep its registers (%ld periodic ticks, %ld one-shot, "
              "by name too)", periodic, g_badTicks - periodic);
    }

    {
        // Miles Sound System 3's timer, as Mega Man X has it: its callback suspends the thread
        // that started Miles (the game's main thread) while it runs the game's handler, which
        // reads the joystick, as that thread does too. A read takes locks (Windows 8 on, and
        // Wine): one held by the suspended thread stopped the callback, and the game, for good.
        // The game's reads come from dd2d9's own (joypoll=on).
        struct Miles {
            HANDLE main;
            volatile LONG ticks, reads, stop;
            static void CALLBACK Tick(UINT, UINT, DWORD_PTR user, DWORD_PTR, DWORD_PTR) {
                Miles& m = *reinterpret_cast<Miles*>(user);
                if (m.stop || SuspendThread(m.main) == static_cast<DWORD>(-1)) return;
                JOYINFOEX j = {};
                j.dwSize = sizeof(j);
                j.dwFlags = 0x83;
                joyGetPosEx(0, &j);
                InterlockedIncrement(&m.ticks);
                ResumeThread(m.main);
            }
            static DWORD WINAPI Game(void* p) {
                Miles& m = *static_cast<Miles*>(p);
                DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &m.main, 0, FALSE,
                                DUPLICATE_SAME_ACCESS);
                JOYINFOEX first = {};  // (as the game does before its timer starts: the joystick found)
                first.dwSize = sizeof(first);
                first.dwFlags = 0x83;
                joyGetPosEx(0, &first);
                const UINT id = timeSetEvent(5, 0, Tick, reinterpret_cast<DWORD_PTR>(&m), TIME_PERIODIC | TIME_KILL_SYNCHRONOUS);
                const DWORD end = GetTickCount() + 1000;
                while (GetTickCount() < end) {
                    JOYINFOEX j = {};
                    j.dwSize = sizeof(j);
                    j.dwFlags = 0x83;
                    joyGetPosEx(0, &j);
                    InterlockedIncrement(&m.reads);
                }
                timeKillEvent(id);
                return 0;
            }
        };
        static Miles m = {};
        HANDLE game = CreateThread(nullptr, 0, Miles::Game, &m, 0, nullptr);
        const bool done = game && WaitForSingleObject(game, 5000) == WAIT_OBJECT_0;
        if (game && !done) {  // (stalled: let it go, for the tests after this one)
            InterlockedExchange(&m.stop, 1);
            while (m.main && ResumeThread(m.main) > 1) {}
            WaitForSingleObject(game, 5000);
        }
        CHECK(done && m.ticks > 50,
              "a Miles-style timer that suspends the game's thread to read the joystick doesn't stall it (%ld ticks, "
              "%ld reads%s)", m.ticks, m.reads, done ? "" : ", stalled");
        if (game) CloseHandle(game);
        if (m.main) CloseHandle(m.main);
    }

    {
        // A sound callback that suspends its own thread carries on: Miles Sound System 3's
        // suspends "the main thread", and since Vista it is called on the thread inside
        // waveOutOpen, there itself (Mega Man X). A thread suspending itself elsewhere is
        // suspended, for another to resume it (selfsuspend=off).
        struct Self {
            HANDLE me;
            volatile LONG calls;
            static void CALLBACK Sound(HWAVEOUT, UINT msg, DWORD_PTR user, DWORD_PTR, DWORD_PTR) {
                Self& t = *reinterpret_cast<Self*>(user);
                if (msg != WOM_OPEN) return;
                SuspendThread(t.me);  // (Miles' first instruction)
                InterlockedIncrement(&t.calls);
                ResumeThread(t.me);
            }
            static DWORD WINAPI Open(void* p) {
                Self& t = *static_cast<Self*>(p);
                DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &t.me, 0, FALSE,
                                DUPLICATE_SAME_ACCESS);
                WAVEFORMATEX f = {};
                f.wFormatTag = WAVE_FORMAT_PCM;
                f.nChannels = 2;
                f.nSamplesPerSec = 22050;
                f.wBitsPerSample = 16;
                f.nBlockAlign = 4;
                f.nAvgBytesPerSec = 22050 * 4;
                HWAVEOUT w = nullptr;
                const MMRESULT r = waveOutOpen(&w, WAVE_MAPPER, &f, reinterpret_cast<DWORD_PTR>(Sound),
                                               reinterpret_cast<DWORD_PTR>(&t), CALLBACK_FUNCTION);
                if (r == MMSYSERR_NOERROR) waveOutClose(w);
                return r;
            }
            struct Waiting {
                HANDLE ready;  // (set just before the thread suspends itself)
                DWORD slept;
            };
            static DWORD WINAPI Wait(void* p) {
                Waiting& w = *static_cast<Waiting*>(p);
                HANDLE me = nullptr;
                DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &me, 0, FALSE,
                                DUPLICATE_SAME_ACCESS);
                const DWORD start = GetTickCount();
                SetEvent(w.ready);
                SuspendThread(me);  // (until the test resumes it)
                w.slept = GetTickCount() - start;
                CloseHandle(me);
                return 0;
            }
        };
        static Self t = {};
        HANDLE open = CreateThread(nullptr, 0, Self::Open, &t, 0, nullptr);
        const bool done = open && WaitForSingleObject(open, 3000) == WAIT_OBJECT_0;
        DWORD opened = MMSYSERR_ERROR;
        if (open && !done) ResumeThread(open);  // (rescued, to go on)
        else if (open) GetExitCodeThread(open, &opened);
        if (open) WaitForSingleObject(open, 2000);
        static Self::Waiting waiting = {};
        waiting.ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE wait = CreateThread(nullptr, 0, Self::Wait, &waiting, 0, nullptr);
        if (wait) {
            WaitForSingleObject(waiting.ready, 2000);
            Sleep(150);
            // (Resumed once it's suspended: it may be between the event and SuspendThread.)
            for (int i = 0; i < 200 && WaitForSingleObject(wait, 0) == WAIT_TIMEOUT; i++) {
                if (ResumeThread(wait) >= 1) break;
                Sleep(10);
            }
            WaitForSingleObject(wait, 2000);
        }
        if (waiting.ready) CloseHandle(waiting.ready);
        const DWORD slept = waiting.slept;
        if (opened == MMSYSERR_NOERROR || !done)
            CHECK(done && t.calls == 1, "waveOutOpen's callback suspending its own thread carries on (%d)", int(done));
        else
            fprintf(g_out, "SKIP waveOutOpen: no sound device (0x%lx)\n", opened);
        CHECK(slept >= 100, "a thread suspending itself outside a sound callback is suspended (%lu ms)", slept);
        if (open) CloseHandle(open);
        if (wait) CloseHandle(wait);
        if (t.me) CloseHandle(t.me);
    }

    {
        // A file opened with FILE_FLAG_NO_BUFFERING is opened without it (nobuffering=off), as
        // Windows 9x ignored the flag: Biko reads a 60-byte header into a stack buffer from a
        // file it opens so, which fails since NT. The file's mode, where ntdll tells it, has no
        // FILE_NO_INTERMEDIATE_BUFFERING; and the unaligned read works (Wine never enforced the
        // flag: there only the mode tells).
        char path[MAX_PATH], dir[MAX_PATH];
        GetTempPathA(sizeof(dir), dir);
        GetTempFileNameA(dir, "dd2", 0, path);
        if (HANDLE w = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr); w != INVALID_HANDLE_VALUE) {
            static BYTE data[4096];
            for (size_t i = 0; i < sizeof(data); i++) data[i] = BYTE(i * 7);
            DWORD wrote = 0;
            WriteFile(w, data, sizeof(data), &wrote, nullptr);
            CloseHandle(w);
        }
        HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                               FILE_FLAG_NO_BUFFERING | FILE_FLAG_RANDOM_ACCESS, nullptr);
        BYTE header[64 + 3];
        DWORD got = 0;
        const BOOL read = f != INVALID_HANDLE_VALUE && ReadFile(f, header + 3, 60, &got, nullptr);
        bool same = read && got == 60;
        for (DWORD i = 0; same && i < 60; i++) same = header[3 + i] == BYTE(i * 7);
        // (FileModeInformation: 16; FILE_NO_INTERMEDIATE_BUFFERING: 8.)
        using QueryFn = LONG(WINAPI*)(HANDLE, void*, void*, ULONG, int);
        const auto query = reinterpret_cast<QueryFn>(
            reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationFile")));
        ULONG_PTR iosb[2] = {};
        ULONG mode = 0;
        const bool told = f != INVALID_HANDLE_VALUE && query && query(f, iosb, &mode, sizeof(mode), 16) >= 0;
        CHECK(same && (!told || !(mode & 8)),
              "a file opened with FILE_FLAG_NO_BUFFERING reads 60 bytes into an unaligned buffer (read %d, %lu bytes, "
              "mode 0x%lx%s)",
              int(read), got, mode, told ? "" : ", not told");
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
        DeleteFileA(path);
    }

    {
        // Process heap memory comes zeroed, as fresh memory did on Windows 9x (Daytona USA
        // Deluxe released "textures" from a table it hadn't cleared yet): a block freed full of
        // data, allocated again without HEAP_ZERO_MEMORY.
        const SIZE_T n = 0x12800;
        bool zero = true;
        for (int round = 0; round < 4 && zero; round++) {
            BYTE* a = static_cast<BYTE*>(HeapAlloc(GetProcessHeap(), 0, n));
            if (!a) break;
            memset(a, 0xCD, n);
            HeapFree(GetProcessHeap(), 0, a);
            const BYTE* b = static_cast<const BYTE*>(HeapAlloc(GetProcessHeap(), 0, n));
            if (!b) break;
            for (SIZE_T i = 0; i < n && zero; i++) zero = b[i] == 0;
            HeapFree(GetProcessHeap(), 0, const_cast<BYTE*>(b));
        }
        CHECK(zero, "HeapAlloc: the game's memory comes zeroed");
    }

    {
        // A released critical section goes to the thread waiting for it, as up to Windows XP
        // (KOF 99 Evolution's intro: its main thread holds the movie's section and lets go of
        // it for an instant each frame, for the decoder's thread to hand a frame over; since
        // Vista, and under Wine, the releasing thread takes it straight back).
        struct Movie {
            CRITICAL_SECTION cs;
            volatile LONG frames, stop;
            static DWORD WINAPI Decoder(void* p) {
                Movie& m = *static_cast<Movie*>(p);
                while (!m.stop) {
                    EnterCriticalSection(&m.cs);
                    m.frames++;
                    LeaveCriticalSection(&m.cs);
                    Sleep(1);
                }
                return 0;
            }
        };
        static Movie movie;
        InitializeCriticalSection(&movie.cs);
        EnterCriticalSection(&movie.cs);
        HANDLE decoder = CreateThread(nullptr, 0, Movie::Decoder, &movie, 0, nullptr);
        Sleep(20);  // (the decoder is waiting)
        const int kFrames = 100;
        for (int i = 0; i < kFrames; i++) {
            LeaveCriticalSection(&movie.cs);
            EnterCriticalSection(&movie.cs);
            Sleep(3);
        }
        // Nested: only the last Leave releases. One that doesn't returns at once (waiting
        // for the hand-over, it would take the 4 ms and more until that is given up).
        const LONG before = movie.frames;
        EnterCriticalSection(&movie.cs);
        Sleep(5);  // (the decoder is waiting again)
        LARGE_INTEGER freq, t0, t1;
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&t0);
        LeaveCriticalSection(&movie.cs);
        QueryPerformanceCounter(&t1);
        const double nestedMs = double(t1.QuadPart - t0.QuadPart) * 1000 / double(freq.QuadPart);
        const LONG nested = movie.frames;
        movie.stop = 1;
        LeaveCriticalSection(&movie.cs);
        const bool ended = decoder && WaitForSingleObject(decoder, 2000) == WAIT_OBJECT_0;
        if (decoder) CloseHandle(decoder);
        CHECK(before >= kFrames * 9 / 10, "critical section: the waiting thread got it at %ld of %d releases", before, kFrames);
        CHECK(nested == before && nestedMs < 3 && ended, "critical section: a nested Leave hands nothing over (%ld, %ld) and doesn't wait (%.2f ms); the waiter ends", before, nested, nestedMs);
        if (ended) DeleteCriticalSection(&movie.cs);
    }

    {
        // A DirectDrawCreateEx object offers dd2d9's Direct3D 7: 3D is reported.
        DDCAPS caps = {};
        caps.dwSize = sizeof(caps);
        hr = dd->GetCaps(&caps, nullptr);
        CHECK(SUCCEEDED(hr) && (caps.dwCaps & DDCAPS_3D) && (caps.ddsCaps.dwCaps & DDSCAPS_3DDEVICE),
              "GetCaps reports 3D with Direct3D 7 (dwCaps 0x%08lx)", caps.dwCaps);
        IDirect3D7* d3d = nullptr;
        hr = dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
        CHECK(SUCCEEDED(hr) && d3d, "IDirect3D7 offered (0x%08lx)", hr);
        if (d3d) d3d->Release();
        // A DirectDrawCreate one reports 3D too and offers IDirect3D/2/3, not IDirect3D7.
        IDirectDraw* dd1 = nullptr;
        if (SUCCEEDED(DirectDrawCreate(nullptr, &dd1, nullptr))) {
            DDCAPS c1 = {};
            c1.dwSize = sizeof(c1);
            dd1->GetCaps(&c1, nullptr);
            CHECK(c1.dwCaps & DDCAPS_3D, "DirectDrawCreate's object reports 3D (dwCaps 0x%08lx)", c1.dwCaps);
            IDirect3D2* d2 = nullptr;
            hr = dd1->QueryInterface(IID_IDirect3D2, reinterpret_cast<void**>(&d2));
            CHECK(SUCCEEDED(hr) && d2, "IDirect3D2 offered by DirectDrawCreate's object (0x%08lx)", hr);
            if (d2) d2->Release();
            IDirect3D7* d7 = nullptr;
            hr = dd1->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d7));
            CHECK(hr == E_NOINTERFACE, "no IDirect3D7 there (0x%08lx)", hr);
            if (d7) d7->Release();
            dd1->Release();
        }
        // The class factory's object is a DirectDraw 7 one when initialized through
        // IDirectDraw7, whatever interface it was made with (as ddraw.dll's Initialize).
        using GetClassFn = HRESULT(WINAPI*)(REFCLSID, REFIID, void**);
        const auto getClass = reinterpret_cast<GetClassFn>(
            reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("ddraw.dll"), "DllGetClassObject")));
        IClassFactory* cf = nullptr;
        IUnknown* unk = nullptr;
        hr = getClass ? getClass(CLSID_DirectDraw7, IID_IClassFactory, reinterpret_cast<void**>(&cf)) : E_FAIL;
        if (SUCCEEDED(hr) && cf) hr = cf->CreateInstance(nullptr, IID_IUnknown, reinterpret_cast<void**>(&unk));
        CHECK(getClass && cf && unk, "the class factory makes a DirectDraw object (0x%08lx)", hr);
        if (unk) {
            IDirectDraw7* co = nullptr;
            IDirect3D7* d7 = nullptr;
            hr = unk->QueryInterface(IID_IDirectDraw7, reinterpret_cast<void**>(&co));
            if (SUCCEEDED(hr)) {
                co->Initialize(nullptr);
                hr = co->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d7));
                co->Release();
            }
            CHECK(d7, "class factory object initialized through IDirectDraw7 offers IDirect3D7 (0x%08lx)", hr);
            if (d7) d7->Release();
            unk->Release();
        }
        if (cf) cf->Release();
    }

    {
        // A surface in non-local (AGP) video memory says so, and not local video memory too.
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
        d.dwWidth = d.dwHeight = 16;
        d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY | DDSCAPS_NONLOCALVIDMEM;
        IDirectDrawSurface7* agp = nullptr;
        hr = dd->CreateSurface(&d, &agp, nullptr);
        DDSCAPS2 caps = {};
        if (agp) agp->GetCaps(&caps);
        CHECK(agp && (caps.dwCaps & DDSCAPS_NONLOCALVIDMEM) && !(caps.dwCaps & DDSCAPS_LOCALVIDMEM),
              "non-local video memory surface: caps 0x%08lx (0x%08lx)", caps.dwCaps, hr);
        if (agp) agp->Release();
    }

    const DWORD A = 0x00112233, B = 0x00445566, C = 0x00778899, D = 0x00AABBCC, K = 0x00FF00FF;

    // Color fill
    IDirectDrawSurface7* s = Make32(dd, 4, 1);
    DDBLTFX fx = {};
    fx.dwSize = sizeof(fx);
    fx.dwFillColor = A;
    s->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    DWORD e1[] = {A, A, A, A};
    Expect32(s, e1, 4, "color fill");

    // Source color key
    IDirectDrawSurface7* src = Make32(dd, 4, 1);
    DWORD sp[] = {K, B, K, C};
    Put32(src, sp, 4);
    DDCOLORKEY key = {K, K};
    src->SetColorKey(DDCKEY_SRCBLT, &key);
    fx.dwFillColor = D;
    s->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL, &fx);
    s->BltFast(0, 0, src, nullptr, DDBLTFAST_SRCCOLORKEY);
    DWORD e2[] = {D, B, D, C};
    Expect32(s, e2, 4, "BltFast with source color key");

    // Key ignores the X8 byte
    DWORD sp2[] = {0xAAFF00FF, B, 0x00FF00FF, C};
    Put32(src, sp2, 4);
    s->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL, &fx);
    s->Blt(nullptr, src, nullptr, DDBLT_KEYSRC, nullptr);
    Expect32(s, e2, 4, "color key ignores unused high byte");

    // Stretch 2 -> 4
    IDirectDrawSurface7* two = Make32(dd, 2, 1);
    DWORD tp[] = {A, B};
    Put32(two, tp, 2);
    s->Blt(nullptr, two, nullptr, DDBLT_WAIT, nullptr);
    DWORD e3[] = {A, A, B, B};
    Expect32(s, e3, 4, "stretch 2x");

    // Mirror left-right
    DWORD mp[] = {A, B, C, D};
    Put32(src, mp, 4);
    DDBLTFX mfx = {};
    mfx.dwSize = sizeof(mfx);
    mfx.dwDDFX = DDBLTFX_MIRRORLEFTRIGHT;
    s->Blt(nullptr, src, nullptr, DDBLT_DDFX, &mfx);
    DWORD e4[] = {D, C, B, A};
    Expect32(s, e4, 4, "mirror left-right");

    // Without a clipper, a destination rectangle past the surface is an error (ddraw.dll behaviour)
    fx.dwFillColor = 0;
    s->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL, &fx);
    RECT dr = {2, 0, 6, 1};
    hr = s->Blt(&dr, src, nullptr, 0, nullptr);
    CHECK(hr == DDERR_INVALIDRECT, "Blt past the surface without a clipper -> DDERR_INVALIDRECT (0x%08lx)", hr);
    DWORD e5[] = {0, 0, 0, 0};
    Expect32(s, e5, 4, "surface untouched by the rejected Blt");

    // With a clipper, the blit is clipped to its clip list
    IDirectDrawClipper* clip = nullptr;
    dd->CreateClipper(0, &clip, nullptr);
    struct {
        RGNDATAHEADER h;
        RECT r[1];
    } rgn = {{sizeof(RGNDATAHEADER), RDH_RECTANGLES, 1, sizeof(RECT), {0, 0, 3, 1}}, {{0, 0, 3, 1}}};
    clip->SetClipList(reinterpret_cast<RGNDATA*>(&rgn), 0);
    s->SetClipper(clip);
    RECT dr2 = {1, 0, 5, 1};
    hr = s->Blt(&dr2, src, nullptr, 0, nullptr);
    DWORD e5b[] = {0, A, B, 0};
    CHECK(hr == DD_OK, "Blt with a clip list -> 0x%08lx", hr);
    Expect32(s, e5b, 4, "Blt clipped to the clip list");
    s->SetClipper(nullptr);
    clip->Release();
    // A clipper released once too often (Wine's test_clipper_refcount): it leaves the surface
    // as it goes, which then blits as one without a clipper.
    {
        IDirectDrawClipper* gone = nullptr;
        dd->CreateClipper(0, &gone, nullptr);
        gone->SetClipList(reinterpret_cast<RGNDATA*>(&rgn), 0);
        s->SetClipper(gone);
        gone->Release();
        gone->Release();
        IDirectDrawClipper* left = nullptr;
        const HRESULT hg = s->GetClipper(&left);
        hr = s->Blt(&dr, src, nullptr, 0, nullptr);
        CHECK(hg == DDERR_NOCLIPPERATTACHED && !left && hr == DDERR_INVALIDRECT,
              "a clipper released too often leaves its surface (0x%08lx 0x%08lx)", hg, hr);
    }

    // BltFast never clips, and requires the color key it is asked to use
    hr = s->BltFast(2, 0, src, nullptr, DDBLTFAST_NOCOLORKEY);
    CHECK(hr == DDERR_INVALIDRECT, "BltFast past the surface -> DDERR_INVALIDRECT (0x%08lx)", hr);
    RECT srcBad = {0, 0, 5, 1};
    hr = s->BltFast(0, 0, src, &srcBad, DDBLTFAST_NOCOLORKEY);
    CHECK(hr == DDERR_INVALIDRECT, "BltFast with a source rect past the source -> DDERR_INVALIDRECT (0x%08lx)", hr);
    hr = s->BltFast(0, 0, two, nullptr, DDBLTFAST_SRCCOLORKEY);
    CHECK(hr == DDERR_INVALIDPARAMS, "BltFast SRCCOLORKEY without a key -> DDERR_INVALIDPARAMS (0x%08lx)", hr);

    // Overlapping copy within one surface
    IDirectDrawSurface7* ov = Make32(dd, 8, 1);
    DWORD op[] = {1, 2, 3, 4, 5, 0, 0, 0};
    Put32(ov, op, 8);
    RECT osr = {0, 0, 5, 1}, odr = {3, 0, 8, 1};
    ov->Blt(&odr, ov, &osr, 0, nullptr);
    DWORD e6[] = {1, 2, 3, 1, 2, 3, 4, 5};
    Expect32(ov, e6, 8, "overlapping blit");

    // 32-bit -> RGB565 conversion
    IDirectDrawSurface7* s16 = MakeSurface(dd, 2, 1, 16, 0xF800, 0x07E0, 0x001F);
    IDirectDrawSurface7* c32 = Make32(dd, 2, 1);
    DWORD cp[] = {0x00FF0000, 0x0000FF00};
    Put32(c32, cp, 2);
    s16->Blt(nullptr, c32, nullptr, 0, nullptr);
    {
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        s16->Lock(nullptr, &d, 0, nullptr);
        WORD* p = static_cast<WORD*>(d.lpSurface);
        CHECK(p[0] == 0xF800 && p[1] == 0x07E0, "32-bit to RGB565 conversion (got %04x %04x)", p[0], p[1]);
        CHECK(d.ddpfPixelFormat.dwRGBBitCount == 16 && d.lPitch >= 4, "Lock reports format and pitch");
        s16->Unlock(nullptr);
    }

    // GDI on a surface
    HDC dc = nullptr;
    hr = s->GetDC(&dc);
    CHECK(SUCCEEDED(hr) && dc, "GetDC -> 0x%08lx", hr);
    if (dc) {
        SetPixel(dc, 1, 0, RGB(255, 0, 0));
        s->ReleaseDC(dc);
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        s->Lock(nullptr, &d, 0, nullptr);
        DWORD v = static_cast<DWORD*>(d.lpSurface)[1] & 0xFFFFFF;
        s->Unlock(nullptr);
        CHECK(v == 0xFF0000, "GDI SetPixel visible through Lock (got %06lx)", v);
    }

    // Interface versions share one object
    IDirectDrawSurface* s1 = nullptr;
    hr = s->QueryInterface(IID_IDirectDrawSurface, reinterpret_cast<void**>(&s1));
    CHECK(SUCCEEDED(hr) && s1, "QueryInterface surface7 -> surface1");
    if (s1) {
        DDSURFACEDESC d1 = {};
        d1.dwSize = sizeof(d1);
        hr = s1->GetSurfaceDesc(&d1);
        CHECK(SUCCEEDED(hr) && d1.dwWidth == 4 && d1.ddpfPixelFormat.dwRGBBitCount == 32, "v1 GetSurfaceDesc");
        s1->Release();
    }
    IDirectDraw* dd1 = nullptr;
    hr = dd->QueryInterface(IID_IDirectDraw, reinterpret_cast<void**>(&dd1));
    CHECK(SUCCEEDED(hr) && dd1, "QueryInterface DirectDraw7 -> DirectDraw");
    if (dd1) dd1->Release();

    // Palette round trip
    PALETTEENTRY pe[256];
    for (int i = 0; i < 256; i++) pe[i] = {BYTE(i), BYTE(255 - i), BYTE(i / 2), 0};
    IDirectDrawPalette* pal = nullptr;
    hr = dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256, pe, &pal, nullptr);
    CHECK(SUCCEEDED(hr) && pal, "CreatePalette");
    if (pal) {
        PALETTEENTRY got[4];
        pal->GetEntries(0, 100, 4, got);
        CHECK(got[0].peRed == 100 && got[0].peGreen == 155 && got[3].peBlue == 51, "palette GetEntries");
        pal->Release();
    }

    // Display modes
    int modes = 0;
    dd->EnumDisplayModes(0, nullptr, &modes, CountModes);
    CHECK(modes >= 3, "EnumDisplayModes (%d modes)", modes);

    // Argument checks found in review
    hr = s->Unlock(nullptr);
    CHECK(hr == DDERR_NOTLOCKED, "Unlock without Lock -> DDERR_NOTLOCKED (0x%08lx)", hr);
    {
        IDirectDrawPalette* p2 = nullptr;
        dd->CreatePalette(DDPCAPS_8BIT, pe, &p2, nullptr);
        PALETTEENTRY tmp[16];
        HRESULT a = p2->GetEntries(0, 250, 10, tmp), b = p2->GetEntries(0, 0xFFFFFFFFu, 2, tmp);
        CHECK(a == DDERR_INVALIDPARAMS && b == DDERR_INVALIDPARAMS, "palette range checks (0x%08lx 0x%08lx)", a, b);
        p2->Release();
    }
    {
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY;  // (where ddraw.dll makes video surfaces)
        d.dwWidth = 64;
        d.dwHeight = 4;
        d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
        d.ddpfPixelFormat.dwFlags = DDPF_FOURCC;
        d.ddpfPixelFormat.dwFourCC = MAKEFOURCC('Y', 'U', 'Y', '2');
        IDirectDrawSurface7* yuy = nullptr;
        hr = dd->CreateSurface(&d, &yuy, nullptr);
        if (yuy) {
            DDSURFACEDESC2 l = {};
            l.dwSize = sizeof(l);
            yuy->Lock(nullptr, &l, 0, nullptr);
            CHECK((l.dwFlags & DDSD_PITCH) && l.lPitch >= 128, "YUY2 surface has 2 bytes per pixel (pitch %ld)", l.lPitch);
            // White, black, then two of BT.601 red (video levels), as Y0 U Y1 V.
            static const BYTE kYuy[8] = {235, 128, 16, 128, 81, 90, 81, 240};
            memcpy(l.lpSurface, kYuy, 8);
            yuy->Unlock(nullptr);
            // Blitted to RGB (as a video player shows a frame): converted; stretched too.
            auto nearRgb = [](DWORD a, DWORD b) {
                for (int sh = 0; sh < 24; sh += 8)
                    if (abs(int((a >> sh) & 255) - int((b >> sh) & 255)) > 2) return false;
                return true;
            };
            IDirectDrawSurface7* rgb = Make32(dd, 8, 1);
            RECT four = {0, 0, 4, 1}, eight = {0, 0, 8, 1};
            hr = rgb->Blt(&four, yuy, &four, DDBLT_WAIT, nullptr);
            DDSURFACEDESC2 r = {};
            r.dwSize = sizeof(r);
            rgb->Lock(nullptr, &r, DDLOCK_WAIT, nullptr);
            DWORD got[8];
            memcpy(got, r.lpSurface, 32);
            rgb->Unlock(nullptr);
            CHECK(SUCCEEDED(hr) && nearRgb(got[0], 0xFFFFFF) && nearRgb(got[1], 0) && nearRgb(got[2], 0xFF0000) && nearRgb(got[3], 0xFF0000),
                  "YUY2 blitted to RGB (0x%08lx): %06lx %06lx %06lx %06lx", hr, got[0] & 0xFFFFFF, got[1] & 0xFFFFFF,
                  got[2] & 0xFFFFFF, got[3] & 0xFFFFFF);
            hr = rgb->Blt(&eight, yuy, &four, DDBLT_WAIT, nullptr);
            rgb->Lock(nullptr, &r, DDLOCK_WAIT, nullptr);
            memcpy(got, r.lpSurface, 32);
            rgb->Unlock(nullptr);
            CHECK(SUCCEEDED(hr) && nearRgb(got[0], 0xFFFFFF) && nearRgb(got[1], 0xFFFFFF) && nearRgb(got[2], 0) && nearRgb(got[3], 0) &&
                      nearRgb(got[5], 0xFF0000),
                  "YUY2 stretched 2x into RGB (0x%08lx): %06lx %06lx %06lx", hr, got[0] & 0xFFFFFF, got[2] & 0xFFFFFF, got[5] & 0xFFFFFF);
            // RGB into UYVY (U Y0 V Y1): the pair's chroma averaged.
            d.ddpfPixelFormat.dwFourCC = MAKEFOURCC('U', 'Y', 'V', 'Y');
            IDirectDrawSurface7* uyvy = nullptr;
            hr = dd->CreateSurface(&d, &uyvy, nullptr);
            if (uyvy) {
                hr = uyvy->Blt(&four, rgb, &eight, DDBLT_WAIT, nullptr);  // (shrunk back: white, black, red, red)
                DDSURFACEDESC2 u = {};
                u.dwSize = sizeof(u);
                uyvy->Lock(nullptr, &u, DDLOCK_WAIT, nullptr);
                BYTE ub[8];
                memcpy(ub, u.lpSurface, 8);
                uyvy->Unlock(nullptr);
                auto close = [](int a, int b) { return abs(a - b) <= 2; };
                CHECK(SUCCEEDED(hr) && close(ub[1], 235) && close(ub[3], 16) && close(ub[0], 128) && close(ub[2], 128) &&
                          close(ub[5], 81) && close(ub[7], 81) && close(ub[4], 90) && close(ub[6], 240),
                      "RGB blitted into UYVY (0x%08lx): %u %u %u %u  %u %u %u %u", hr, ub[0], ub[1], ub[2], ub[3], ub[4], ub[5],
                      ub[6], ub[7]);
                uyvy->Release();
            } else {
                CHECK(false, "UYVY surface -> 0x%08lx", hr);
            }
            // YUY2 to YUY2 unstretched: copied as it is.
            d.ddpfPixelFormat.dwFourCC = MAKEFOURCC('Y', 'U', 'Y', '2');
            IDirectDrawSurface7* yuy2 = nullptr;
            hr = dd->CreateSurface(&d, &yuy2, nullptr);
            if (yuy2) {
                RECT at = {8, 2, 12, 3};
                hr = yuy2->Blt(&at, yuy, &four, DDBLT_WAIT, nullptr);
                DDSURFACEDESC2 u = {};
                u.dwSize = sizeof(u);
                yuy2->Lock(nullptr, &u, DDLOCK_WAIT, nullptr);
                const bool same = memcmp(static_cast<BYTE*>(u.lpSurface) + 2 * u.lPitch + 16, kYuy, 8) == 0;
                yuy2->Unlock(nullptr);
                CHECK(SUCCEEDED(hr) && same, "YUY2 to YUY2 copied as it is (0x%08lx)", hr);
                yuy2->Release();
            }
            // A colour key on the YUY2 source, in its own packing (the first pixel of the
            // pair: white): white pixels skipped, the others drawn.
            {
                DDCOLORKEY k = {0x8010'80EBu, 0x8010'80EBu};  // Y0 235, U 128, Y1 16, V 128
                hr = yuy->SetColorKey(DDCKEY_SRCBLT, &k);
                DDBLTFX bfx = {};
                bfx.dwSize = sizeof(bfx);
                bfx.dwFillColor = 0x0000FF;
                rgb->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &bfx);
                const HRESULT hk = rgb->Blt(&four, yuy, &four, DDBLT_KEYSRC | DDBLT_WAIT, nullptr);
                rgb->Lock(nullptr, &r, DDLOCK_WAIT, nullptr);
                memcpy(got, r.lpSurface, 32);
                rgb->Unlock(nullptr);
                CHECK(SUCCEEDED(hr) && SUCCEEDED(hk) && (got[0] & 0xFFFFFF) == 0x0000FF && nearRgb(got[1], 0) &&
                          nearRgb(got[2], 0xFF0000),
                      "YUY2 source colour key (0x%08lx 0x%08lx): %06lx %06lx %06lx", hr, hk, got[0] & 0xFFFFFF,
                      got[1] & 0xFFFFFF, got[2] & 0xFFFFFF);
            }
            // A YUY2 key is compared in Y, U and V, not as the RGB it decodes to: video black
            // (Y 16) keyed, a pixel below black (Y 10, the same RGB black once decoded) drawn.
            {
                static const BYTE kDark[8] = {16, 128, 10, 128, 81, 90, 81, 240};
                DDSURFACEDESC2 l = {};
                l.dwSize = sizeof(l);
                yuy->Lock(nullptr, &l, DDLOCK_WAIT, nullptr);
                memcpy(l.lpSurface, kDark, 8);
                yuy->Unlock(nullptr);
                DDCOLORKEY k = {0x8010'8010u, 0x8010'8010u};  // Y0 16, U 128, Y1 16, V 128
                hr = yuy->SetColorKey(DDCKEY_SRCBLT, &k);
                DDBLTFX bfx = {};
                bfx.dwSize = sizeof(bfx);
                bfx.dwFillColor = 0x0000FF;
                rgb->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &bfx);
                const HRESULT hk = rgb->Blt(&four, yuy, &four, DDBLT_KEYSRC | DDBLT_WAIT, nullptr);
                rgb->Lock(nullptr, &r, DDLOCK_WAIT, nullptr);
                memcpy(got, r.lpSurface, 32);
                rgb->Unlock(nullptr);
                CHECK(SUCCEEDED(hr) && SUCCEEDED(hk) && (got[0] & 0xFFFFFF) == 0x0000FF && nearRgb(got[1], 0) &&
                          nearRgb(got[2], 0xFF0000),
                      "YUY2 source key compared in YUV (0x%08lx 0x%08lx): %06lx %06lx %06lx", hr, hk, got[0] & 0xFFFFFF,
                      got[1] & 0xFFFFFF, got[2] & 0xFFFFFF);
                // The same key as the YUY2 destination's: white blitted onto black only, not
                // onto below black (re-encoded from RGB after the blit, which keeps it dark:
                // Y 16, not 10).
                hr = yuy->SetColorKey(DDCKEY_DESTBLT, &k);
                IDirectDrawSurface7* white = Make32(dd, 4, 1);
                bfx.dwFillColor = 0xFFFFFF;
                white->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &bfx);
                RECT two = {0, 0, 2, 1};
                const HRESULT hd = yuy->Blt(&two, white, &two, DDBLT_KEYDEST | DDBLT_WAIT, nullptr);
                DDSURFACEDESC2 l2 = {};
                l2.dwSize = sizeof(l2);
                yuy->Lock(nullptr, &l2, DDLOCK_WAIT, nullptr);
                BYTE yb[4];
                memcpy(yb, l2.lpSurface, 4);
                yuy->Unlock(nullptr);
                white->Release();
                CHECK(SUCCEEDED(hr) && SUCCEEDED(hd) && yb[0] >= 233 && yb[2] <= 20,
                      "YUY2 destination key compared in YUV (0x%08lx 0x%08lx): Y %u %u", hr, hd, yb[0], yb[2]);
            }
            rgb->Release();
            yuy->Release();
        } else {
            CHECK(false, "YUY2 surface -> 0x%08lx", hr);
        }
        // DXT to DXT of one format: the blocks copied as they are, Blt and BltFast. These
        // blocks use only the colours between their endpoints (as a good encoder's do), which
        // decoding and encoding again would change.
        {
            DDSURFACEDESC2 d = {};
            d.dwSize = sizeof(d);
            d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
            d.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY;
            d.dwWidth = 8;
            d.dwHeight = 8;
            d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
            d.ddpfPixelFormat.dwFlags = DDPF_FOURCC;
            d.ddpfPixelFormat.dwFourCC = MAKEFOURCC('D', 'X', 'T', '1');
            IDirectDrawSurface7 *a = nullptr, *b = nullptr;
            dd->CreateSurface(&d, &a, nullptr);
            dd->CreateSurface(&d, &b, nullptr);
            CHECK(a && b, "DXT1 surfaces");
            if (a && b) {
                static const BYTE kBlocks[4][8] = {{0x00, 0xF8, 0x1F, 0x00, 0xAA, 0xFF, 0xAA, 0xFF},
                                                   {0xE0, 0x07, 0x00, 0xF8, 0xFA, 0xAF, 0xFA, 0xAF},
                                                   {0x1F, 0x00, 0xE0, 0x07, 0xEE, 0xBB, 0xEE, 0xBB},
                                                   {0xFF, 0xFF, 0x00, 0x00, 0xAF, 0xFA, 0xAF, 0xFA}};
                DDSURFACEDESC2 l = {};
                l.dwSize = sizeof(l);
                a->Lock(nullptr, &l, DDLOCK_WAIT, nullptr);
                memcpy(l.lpSurface, kBlocks, sizeof(kBlocks));
                a->Unlock(nullptr);
                auto blocksOf = [&](IDirectDrawSurface7* s, BYTE (*out)[8]) {
                    DDSURFACEDESC2 k = {};
                    k.dwSize = sizeof(k);
                    s->Lock(nullptr, &k, DDLOCK_WAIT | DDLOCK_READONLY, nullptr);
                    memcpy(out, k.lpSurface, 32);
                    s->Unlock(nullptr);
                };
                BYTE got[4][8];
                hr = b->Blt(nullptr, a, nullptr, DDBLT_WAIT, nullptr);
                blocksOf(b, got);
                CHECK(SUCCEEDED(hr) && !memcmp(got, kBlocks, sizeof(kBlocks)), "DXT1 Blt copies the blocks (0x%08lx)", hr);
                RECT second = {4, 0, 8, 8};
                hr = b->BltFast(0, 0, a, &second, DDBLTFAST_WAIT);
                blocksOf(b, got);
                CHECK(SUCCEEDED(hr) && !memcmp(got[0], kBlocks[1], 8) && !memcmp(got[2], kBlocks[3], 8),
                      "DXT1 BltFast copies the blocks (0x%08lx)", hr);
            }
            if (a) a->Release();
            if (b) b->Release();
            // A system-memory surface made with an RGB format pointed at DXT1 memory
            // (SetSurfaceDesc): the blocks laid out for its own width, not the old pitch.
            IDirectDrawSurface7* rgbSurf = MakeSurface(dd, 16, 16, 32, 0xFF0000, 0xFF00, 0xFF);
            if (rgbSurf) {
                static BYTE mem[128 + 64];
                memset(mem, 0xCD, sizeof(mem));
                DDSURFACEDESC2 sd = {};
                sd.dwSize = sizeof(sd);
                sd.dwFlags = DDSD_LPSURFACE | DDSD_PIXELFORMAT;
                sd.lpSurface = mem;
                sd.ddpfPixelFormat = d.ddpfPixelFormat;
                hr = rgbSurf->SetSurfaceDesc(&sd, 0);
                DDSURFACEDESC2 l = {};
                l.dwSize = sizeof(l);
                rgbSurf->Lock(nullptr, &l, DDLOCK_WAIT, nullptr);
                rgbSurf->Unlock(nullptr);
                IDirectDrawSurface7* fillSrc = Make32(dd, 16, 16);
                DDBLTFX bfx = {};
                bfx.dwSize = sizeof(bfx);
                bfx.dwFillColor = 0x00FF00;
                fillSrc->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL, &bfx);
                const HRESULT hb = rgbSurf->Blt(nullptr, fillSrc, nullptr, DDBLT_WAIT, nullptr);
                bool guard = true;
                for (int i = 128; i < int(sizeof(mem)); i++) guard &= mem[i] == 0xCD;
                CHECK(SUCCEEDED(hr) && (l.dwFlags & DDSD_LINEARSIZE) && l.dwLinearSize == 128 && SUCCEEDED(hb) && guard,
                      "SetSurfaceDesc to DXT1: linear size %lu, Blt into it stays inside (0x%08lx 0x%08lx)", l.dwLinearSize,
                      hr, hb);
                fillSrc->Release();
                rgbSurf->Release();
            }
        }
        // Planar YV12 (4:2:0): a luma plane, then the chroma planes at half the pitch.
        {
            DDSURFACEDESC2 d = {};
            d.dwSize = sizeof(d);
            d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
            d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY;
            d.dwWidth = 4;
            d.dwHeight = 2;
            d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
            d.ddpfPixelFormat.dwFlags = DDPF_FOURCC;
            d.ddpfPixelFormat.dwFourCC = MAKEFOURCC('Y', 'V', '1', '2');
            IDirectDrawSurface7* yv = nullptr;
            hr = dd->CreateSurface(&d, &yv, nullptr);
            CHECK(SUCCEEDED(hr), "YV12 surface -> 0x%08lx", hr);
            if (yv) {
                DDSURFACEDESC2 l = {};
                l.dwSize = sizeof(l);
                yv->Lock(nullptr, &l, DDLOCK_WAIT, nullptr);
                const LONG pitch = l.lPitch;
                BYTE* b = static_cast<BYTE*>(l.lpSurface);
                // White, white, red, red on both rows: V plane first (128, 240), then U (128, 90).
                for (int y = 0; y < 2; y++) {
                    b[y * pitch + 0] = b[y * pitch + 1] = 235;
                    b[y * pitch + 2] = b[y * pitch + 3] = 81;
                }
                BYTE* v = b + 2 * pitch;
                BYTE* u = v + pitch / 2;
                v[0] = 128, v[1] = 240, u[0] = 128, u[1] = 90;
                yv->Unlock(nullptr);
                CHECK(!(pitch & 0xFF) && (l.dwFlags & DDSD_PITCH), "YV12: a byte of luma per pixel, pitch %ld", pitch);
                // Its bits per pixel described, as drivers do: VMR-7 sizes its frames by them
                // and showed none without (Romance of the Three Kingdoms VII's intro).
                DDSURFACEDESC2 g = {};
                g.dwSize = sizeof(g);
                yv->GetSurfaceDesc(&g);
                CHECK(l.ddpfPixelFormat.dwYUVBitCount == 12 && g.ddpfPixelFormat.dwYUVBitCount == 12,
                      "YV12: 12 bits per pixel described (Lock %lu, GetSurfaceDesc %lu)", l.ddpfPixelFormat.dwYUVBitCount,
                      g.ddpfPixelFormat.dwYUVBitCount);
                auto nearRgb = [](DWORD a, DWORD c) {
                    for (int sh = 0; sh < 24; sh += 8)
                        if (abs(int((a >> sh) & 255) - int((c >> sh) & 255)) > 2) return false;
                    return true;
                };
                IDirectDrawSurface7* rgb = Make32(dd, 4, 2);
                hr = rgb->Blt(nullptr, yv, nullptr, DDBLT_WAIT, nullptr);
                DDSURFACEDESC2 r = {};
                r.dwSize = sizeof(r);
                rgb->Lock(nullptr, &r, DDLOCK_WAIT, nullptr);
                DWORD got[4];
                for (int x = 0; x < 4; x++) got[x] = reinterpret_cast<DWORD*>(static_cast<BYTE*>(r.lpSurface) + r.lPitch)[x];
                rgb->Unlock(nullptr);
                CHECK(SUCCEEDED(hr) && nearRgb(got[0], 0xFFFFFF) && nearRgb(got[1], 0xFFFFFF) && nearRgb(got[2], 0xFF0000) &&
                          nearRgb(got[3], 0xFF0000),
                      "YV12 blitted to RGB (0x%08lx): %06lx %06lx %06lx %06lx", hr, got[0] & 0xFFFFFF, got[1] & 0xFFFFFF,
                      got[2] & 0xFFFFFF, got[3] & 0xFFFFFF);
                // YV12 to YV12: copied as it is, plane by plane.
                d.ddpfPixelFormat.dwFourCC = MAKEFOURCC('Y', 'V', '1', '2');
                IDirectDrawSurface7* yv2 = nullptr;
                if (SUCCEEDED(dd->CreateSurface(&d, &yv2, nullptr))) {
                    hr = yv2->Blt(nullptr, yv, nullptr, DDBLT_WAIT, nullptr);
                    DDSURFACEDESC2 a = {}, c = {};
                    a.dwSize = c.dwSize = sizeof(a);
                    yv->Lock(nullptr, &a, DDLOCK_WAIT, nullptr);
                    yv2->Lock(nullptr, &c, DDLOCK_WAIT, nullptr);
                    const bool same = memcmp(a.lpSurface, c.lpSurface, size_t(a.lPitch) * 3) == 0;
                    yv2->Unlock(nullptr);
                    yv->Unlock(nullptr);
                    CHECK(SUCCEEDED(hr) && same, "YV12 to YV12 copied as it is (0x%08lx)", hr);
                    yv2->Release();
                }
                // A YV12 source key, compared in Y, U and V. Four 2x2 blocks: (Y 235, U 110, V 150),
                // the same with U and V swapped, white (Y 235, grey) and above white (Y 245, grey:
                // the same RGB white once decoded). Keyed with the first: only it skipped (the
                // planes and the key's bytes read the right way round). Keyed with white: the
                // white block alone (the RGB comparison skipped the one above white too).
                {
                    DDSURFACEDESC2 kd = d;
                    kd.dwWidth = 8;
                    IDirectDrawSurface7* yk = nullptr;
                    hr = dd->CreateSurface(&kd, &yk, nullptr);
                    IDirectDrawSurface7* wide = Make32(dd, 8, 2);
                    DDSURFACEDESC2 l = {};
                    l.dwSize = sizeof(l);
                    if (SUCCEEDED(hr) && SUCCEEDED(yk->Lock(nullptr, &l, DDLOCK_WAIT, nullptr))) {
                        BYTE* yb = static_cast<BYTE*>(l.lpSurface);
                        static const BYTE kY[4] = {235, 235, 235, 245}, kU[4] = {110, 150, 128, 128}, kV[4] = {150, 110, 128, 128};
                        for (int y = 0; y < 2; y++)
                            for (int x = 0; x < 8; x++) yb[y * l.lPitch + x] = kY[x / 2];
                        BYTE* vp = yb + 2 * l.lPitch;  // (YV12: V plane first)
                        BYTE* up = vp + l.lPitch / 2;
                        for (int c = 0; c < 4; c++) vp[c] = kV[c], up[c] = kU[c];
                        yk->Unlock(nullptr);
                    }
                    const DWORD keys[2] = {0x0096'6EEBu, 0x0080'80EBu};  // Y 235, U 110, V 150; Y 235, U 128, V 128
                    const int skipped[2] = {0, 2};
                    for (int t = 0; t < 2 && yk; t++) {
                        DDCOLORKEY k = {keys[t], keys[t]};
                        const HRESULT hs = yk->SetColorKey(DDCKEY_SRCBLT, &k);
                        DDBLTFX bfx = {};
                        bfx.dwSize = sizeof(bfx);
                        bfx.dwFillColor = 0x0000FF;
                        wide->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &bfx);
                        const HRESULT hk = wide->Blt(nullptr, yk, nullptr, DDBLT_KEYSRC | DDBLT_WAIT, nullptr);
                        DWORD px[8] = {};
                        DDSURFACEDESC2 w = {};
                        w.dwSize = sizeof(w);
                        if (SUCCEEDED(wide->Lock(nullptr, &w, DDLOCK_WAIT, nullptr))) {
                            memcpy(px, static_cast<BYTE*>(w.lpSurface) + w.lPitch, sizeof(px));
                            wide->Unlock(nullptr);
                        }
                        bool ok = SUCCEEDED(hs) && SUCCEEDED(hk);
                        for (int blk = 0; blk < 4; blk++) {
                            const bool blue = (px[2 * blk] & 0xFFFFFF) == 0x0000FF && (px[2 * blk + 1] & 0xFFFFFF) == 0x0000FF;
                            ok = ok && blue == (blk == skipped[t]);
                        }
                        CHECK(ok, "YV12 source key %s compared in YUV (0x%08lx 0x%08lx): %06lx %06lx %06lx %06lx",
                              t ? "white" : "(235, 110, 150)", hs, hk, px[0] & 0xFFFFFF, px[2] & 0xFFFFFF, px[4] & 0xFFFFFF,
                              px[6] & 0xFFFFFF);
                    }
                    CHECK(yk != nullptr, "YV12 8x2 surface -> 0x%08lx", hr);
                    if (yk) yk->Release();
                    wide->Release();
                }
                rgb->Release();
                yv->Release();
            }
        }
        // RGB into an 8-bit surface: each pixel the nearest palette entry.
        {
            IDirectDrawSurface7* rgb8 = Make32(dd, 4, 1);
            IDirectDrawSurface7* p8 = MakeSurface(dd, 4, 1, 8, 0, 0, 0);
            PALETTEENTRY pe[256] = {};
            for (int i = 0; i < 256; i++) pe[i] = {BYTE(i & 0x40), BYTE(i & 0x20), BYTE(i & 0x10), 0};
            pe[5] = {255, 0, 0, 0};
            pe[9] = {0, 255, 0, 0};
            IDirectDrawPalette* pal8 = nullptr;
            dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256, pe, &pal8, nullptr);
            if (rgb8 && p8 && pal8) {
                p8->SetPalette(pal8);
                const DWORD px[4] = {0xFF0000, 0x00FF00, 0xF01010, 0x000000};
                Put32(rgb8, px, 4);
                hr = p8->Blt(nullptr, rgb8, nullptr, DDBLT_WAIT, nullptr);
                DDSURFACEDESC2 l8 = {};
                l8.dwSize = sizeof(l8);
                p8->Lock(nullptr, &l8, DDLOCK_WAIT, nullptr);
                BYTE ix[4];
                memcpy(ix, l8.lpSurface, 4);
                p8->Unlock(nullptr);
                CHECK(SUCCEEDED(hr) && ix[0] == 5 && ix[1] == 9 && ix[2] == 5 && ix[3] == 0,
                      "RGB blitted into an 8-bit surface: nearest palette entries (0x%08lx): %u %u %u %u", hr, ix[0], ix[1],
                      ix[2], ix[3]);
            }
            if (pal8) pal8->Release();
            if (p8) p8->Release();
            if (rgb8) rgb8->Release();
        }
        DWORD codes[16] = {}, n = 16, count = 0;
        dd->GetFourCCCodes(&count, nullptr);
        dd->GetFourCCCodes(&n, codes);
        CHECK(count == 8 && n == 8 && codes[7] == MAKEFOURCC('Y', 'V', '1', '2') && codes[0] == MAKEFOURCC('Y', 'U', 'Y', '2'), "GetFourCCCodes: %lu codes (%lu copied)", count, n);
        d.ddpfPixelFormat.dwFourCC = MAKEFOURCC('X', 'Y', 'Z', 'W');
        IDirectDrawSurface7* unk = nullptr;
        hr = dd->CreateSurface(&d, &unk, nullptr);
        CHECK(hr == DDERR_INVALIDPIXELFORMAT, "unknown FourCC refused (0x%08lx)", hr);
        if (unk) unk->Release();
    }

    // Flip rings put together with AddAttachedSurface, as ddraw.dll builds them: through
    // IDirectDrawSurface4 too, a surface attached to the front becomes the back buffer.
    {
        IDirectDrawSurface7* m7[3] = {Make32(dd, 8, 8), Make32(dd, 8, 8), Make32(dd, 8, 8)};
        IDirectDrawSurface4* m[3] = {};
        for (int i = 0; i < 3; i++) m7[i]->QueryInterface(IID_IDirectDrawSurface4, reinterpret_cast<void**>(&m[i]));
        auto caps = [](IDirectDrawSurface4* x) {
            DDSCAPS2 c = {};
            x->GetCaps(&c);
            return c.dwCaps & (DDSCAPS_FLIP | DDSCAPS_FRONTBUFFER | DDSCAPS_BACKBUFFER);
        };
        hr = m[0]->AddAttachedSurface(m[1]);
        CHECK(hr == DD_OK && caps(m[0]) == (DDSCAPS_FLIP | DDSCAPS_FRONTBUFFER) &&
                  caps(m[1]) == (DDSCAPS_FLIP | DDSCAPS_BACKBUFFER),
              "IDirectDrawSurface4 ring of two (0x%08lx)", hr);
        hr = m[0]->AddAttachedSurface(m[2]);
        CHECK(hr == DD_OK && caps(m[2]) == (DDSCAPS_FLIP | DDSCAPS_BACKBUFFER) && caps(m[1]) == DDSCAPS_FLIP,
              "attached to the front: the new back buffer (0x%08lx)", hr);
        DDSCAPS2 want = {DDSCAPS_BACKBUFFER};
        IDirectDrawSurface4* got = nullptr;
        hr = m[0]->GetAttachedSurface(&want, &got);
        CHECK(hr == DD_OK && got == m[2], "GetAttachedSurface(BACKBUFFER) finds it (0x%08lx)", hr);
        if (got) got->Release();
        // Rockman X5: dwCaps set, the other words left as they were on the stack.
        DDSCAPS2 junk = {DDSCAPS_BACKBUFFER, 0x0019F7B4, 0x00402A10, 0x7FFDF000};
        got = nullptr;
        hr = m[0]->GetAttachedSurface(&junk, &got);
        CHECK(hr == DD_OK && got == m[2], "GetAttachedSurface(BACKBUFFER) with leftovers in the other caps words (0x%08lx)", hr);
        if (got) got->Release();
        DDSCAPS2 face = {DDSCAPS_BACKBUFFER, DDSCAPS2_CUBEMAP_NEGATIVEZ};
        got = nullptr;
        hr = m[0]->GetAttachedSurface(&face, &got);
        CHECK(hr == DDERR_NOTFOUND, "... but a real dwCaps2 nothing has -> DDERR_NOTFOUND (0x%08lx)", hr);
        if (got) got->Release();
        DDSCAPS2 none = {};
        hr = m[0]->GetAttachedSurface(&none, &got);
        CHECK(hr == DDERR_NOTFOUND, "GetAttachedSurface without caps -> DDERR_NOTFOUND (0x%08lx)", hr);
        hr = m[0]->DeleteAttachedSurface(1, m[2]);
        CHECK(hr == DDERR_INVALIDPARAMS, "DeleteAttachedSurface flags -> DDERR_INVALIDPARAMS (0x%08lx)", hr);
        hr = m[1]->DeleteAttachedSurface(0, m[2]);
        CHECK(hr == DDERR_SURFACENOTATTACHED, "not attached there -> DDERR_SURFACENOTATTACHED (0x%08lx)", hr);
        hr = m[0]->DeleteAttachedSurface(0, nullptr);
        CHECK(hr == DD_OK && caps(m[1]) == (DDSCAPS_FLIP | DDSCAPS_BACKBUFFER),
              "DeleteAttachedSurface(NULL) detaches the newest (0x%08lx)", hr);
        hr = m[0]->DeleteAttachedSurface(0, nullptr);
        CHECK(hr == DD_OK && caps(m[0]) == 0 && caps(m[1]) == 0, "and the ring comes apart (0x%08lx)", hr);
        for (int i = 0; i < 3; i++) {
            if (m[i]) m[i]->Release();
            m7[i]->Release();
        }
    }

    // The old surface interfaces, as ddraw.dll (spec: re/spec/legacy-interfaces.md): an
    // attachment is the pointer passed (a v1 one through IDirectDrawSurface3 here), and
    // IDirectDrawSurface2/3 hand out IDirectDrawSurface (v1) pointers.
    {
        IDirectDrawSurface7* a7 = Make32(dd, 8, 8);
        IDirectDrawSurface7* b7 = Make32(dd, 8, 8);
        IDirectDrawSurface3* a3 = nullptr;
        IDirectDrawSurface* a1 = nullptr;
        IDirectDrawSurface* b1 = nullptr;
        a7->QueryInterface(IID_IDirectDrawSurface3, reinterpret_cast<void**>(&a3));
        a7->QueryInterface(IID_IDirectDrawSurface, reinterpret_cast<void**>(&a1));
        b7->QueryInterface(IID_IDirectDrawSurface, reinterpret_cast<void**>(&b1));
        auto* b1as3 = reinterpret_cast<IDirectDrawSurface3*>(b1);
        hr = a3->AddAttachedSurface(b1as3);
        CHECK(hr == DD_OK, "v1 pointer attached through IDirectDrawSurface3 (0x%08lx)", hr);
        DDSCAPS want = {DDSCAPS_BACKBUFFER};
        IDirectDrawSurface3* got = nullptr;
        hr = a3->GetAttachedSurface(&want, &got);
        CHECK(hr == DD_OK && static_cast<void*>(got) == static_cast<void*>(b1),
              "IDirectDrawSurface3::GetAttachedSurface hands out the v1 pointer (0x%08lx)", hr);
        if (got) got->Release();
        hr = a3->AddAttachedSurface(b1as3);
        CHECK(hr == DDERR_SURFACEALREADYATTACHED, "the same pointer again -> SURFACEALREADYATTACHED (0x%08lx)", hr);
        hr = a1->DeleteAttachedSurface(0, b1);
        CHECK(hr == DD_OK, "detached through IDirectDrawSurface with the same pointer (0x%08lx)", hr);
        b1->Release();
        a1->Release();
        a3->Release();
        b7->Release();
        a7->Release();
    }

    // Flip chain swaps memory
    IDirectDrawSurface7* prim = nullptr;
    {
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS;
        d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
        hr = dd->CreateSurface(&d, &prim, nullptr);
        CHECK(SUCCEEDED(hr), "windowed primary -> 0x%08lx", hr);
        if (prim) {
            DDSURFACEDESC2 l = {};
            l.dwSize = sizeof(l);
            prim->Lock(nullptr, &l, 0, nullptr);
            // As in ddraw.dll: no mode change while a video-memory surface is locked.
            hr = dd->SetDisplayMode(640, 480, 16, 0, 0);
            CHECK(hr == DDERR_SURFACEBUSY, "SetDisplayMode with the primary locked (0x%08lx)", hr);
            prim->Unlock(nullptr);
            hr = dd->SetDisplayMode(640, 480, 16, 0, 0);
            CHECK(hr == DD_OK, "SetDisplayMode once unlocked (0x%08lx)", hr);
            CHECK(prim->IsLost() == DDERR_SURFACELOST, "primary lost after SetDisplayMode");
            DDSURFACEDESC2 now = {};
            now.dwSize = sizeof(now);
            prim->GetSurfaceDesc(&now);
            CHECK(now.ddpfPixelFormat.dwRGBBitCount == 16, "the lost primary reports the display's format (%lu bpp)",
                  now.ddpfPixelFormat.dwRGBBitCount);
            hr = prim->Restore();
            CHECK(hr == DDERR_WRONGMODE, "primary not restorable in another mode (0x%08lx)", hr);
            dd->RestoreDisplayMode();
            hr = prim->Restore();
            CHECK(hr == DD_OK, "primary restorable in its own mode again (0x%08lx)", hr);
        }
        IDirectDrawSurface7* dup = nullptr;
        hr = dd->CreateSurface(&d, &dup, nullptr);
        CHECK(hr == DDERR_PRIMARYSURFACEALREADYEXISTS, "second primary refused");
        if (prim) prim->Release();
    }

    s->Release();
    src->Release();
    two->Release();
    ov->Release();
    s16->Release();
    c32->Release();
    ULONG left = dd->Release();
    CHECK(left == 0, "DirectDraw released (refcount %lu)", left);
    DestroyWindow(hwnd);
    return 0;
}
