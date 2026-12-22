// Logging: the log file, the crash logger, names of interfaces.
#include "configint.h"

#include <winternl.h>

#include <share.h>

#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <string>

namespace dd2d9 {

static FILE* g_logFile = nullptr;
static CRITICAL_SECTION g_logLock;
int g_logLevel = 0;  // effective level (0 when no file could be opened)
static std::wstring g_logPath;   // log file actually opened
static PVOID g_crashHandler;     // CrashLogger registration
static LONG CALLBACK CrashLogger(EXCEPTION_POINTERS* ep);
namespace {
void FindLoaderLock();  // (the stacks' part, below)
}

static void DebugMsg(const std::wstring& msg) {
    // Shown by Wine with WINEDEBUG=warn+seh (Wine 9) or +debugstr, and by DebugView on Windows,
    // even when no log file can be written.
    OutputDebugStringW((L"dd2d9: " + msg + L"\n").c_str());
}

// The CRC-32 (zlib's, PKZIP's) of a file, and its size; 0 and no size when it can't be read.
static DWORD FileCrc(const std::wstring& path, DWORD* size) {
    *size = 0;
    const HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return 0;
    DWORD table[256];
    for (DWORD i = 0; i < 256; i++) {
        DWORD c = i;
        for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        table[i] = c;
    }
    DWORD crc = 0xFFFFFFFFu, total = 0, got = 0;
    static BYTE buf[1 << 16];  // (LogInit runs once)
    bool ok = true;
    while ((ok = ReadFile(f, buf, sizeof(buf), &got, nullptr) != 0) && got) {
        for (DWORD i = 0; i < got; i++) crc = table[(crc ^ buf[i]) & 0xFF] ^ (crc >> 8);
        total += got;
    }
    CloseHandle(f);
    if (!ok) return 0;
    *size = total;
    return ~crc;
}

// The logs of other copies (<stem>-<process id>.log) beside `stem`'s: the newest kKeep kept, the
// rest deleted, `own` aside. One that's open (a copy still running) isn't deleted: Windows
// refuses it. Without this, a game that starts copies of itself (Claw with CrazyHook) left one
// more beside it every time. In one pass: the newest seen so far kept, the one each newer file
// puts out of them deleted.
static void TrimCopyLogs(const std::wstring& stem, const std::wstring& own) {
    constexpr int kKeep = 4;
    struct Kept {
        FILETIME written;
        std::wstring path;
    } kept[kKeep];
    int count = 0;
    const size_t slash = stem.find_last_of(L"\\/");
    const std::wstring dir = slash == std::wstring::npos ? std::wstring() : stem.substr(0, slash + 1);
    const std::wstring name = stem.substr(dir.size()) + L"-";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((stem + L"-*.log").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        // Only <stem>-<digits>.log: not a file of the game's that happens to match.
        const wchar_t* f = fd.cFileName;
        const size_t len = wcslen(f);
        if (len <= name.size() + 4 || _wcsnicmp(f, name.c_str(), name.size()) != 0 ||
            _wcsicmp(f + len - 4, L".log") != 0 || (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            continue;
        size_t i = name.size();
        while (i < len - 4 && f[i] >= L'0' && f[i] <= L'9') i++;
        if (i != len - 4) continue;
        std::wstring path = dir + f;
        if (_wcsicmp(path.c_str(), own.c_str()) == 0) continue;
        if (count < kKeep) {
            kept[count++] = {fd.ftLastWriteTime, std::move(path)};
            continue;
        }
        int oldest = 0;
        for (int k = 1; k < kKeep; k++)
            if (CompareFileTime(&kept[k].written, &kept[oldest].written) < 0) oldest = k;
        if (CompareFileTime(&fd.ftLastWriteTime, &kept[oldest].written) <= 0) {
            DeleteFileW(path.c_str());  // older than all kept
        } else {
            DeleteFileW(kept[oldest].path.c_str());  // put out by a newer one
            kept[oldest] = {fd.ftLastWriteTime, std::move(path)};
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

void LogInit() {
    InitializeCriticalSection(&g_logLock);
    std::wstring found = g_iniLoaded.empty() ? L"no dd2d9.ini found" : L"config: " + g_iniLoaded.back();
    if (!g_config.log) {
        DebugMsg(L"loaded from " + g_dllPath + L" (log off; " + found + L")");
        return;
    }
    const std::wstring exeDir = DirOf(ModulePath(nullptr));
    std::vector<std::wstring> candidates;
    if (!g_config.logFile.empty()) {
        std::wstring lf = g_config.logFile;
        bool absolute = lf.size() > 1 && (lf[1] == L':' || lf[0] == L'\\' || lf[0] == L'/');
        candidates.push_back(absolute ? lf : exeDir + lf);
    }
    candidates.push_back(exeDir + L"dd2d9.log");
    std::wstring cwd(kPathMax, L'\0');
    DWORD n = GetCurrentDirectoryW(DWORD(cwd.size()), &cwd[0]);
    if (n && n < cwd.size()) {
        cwd.resize(n);
        if (cwd.back() != L'\\') cwd += L'\\';
        candidates.push_back(cwd + L"dd2d9.log");
    }
    std::wstring tmp(MAX_PATH + 1, L'\0');
    n = GetTempPathW(DWORD(tmp.size()), &tmp[0]);
    if (n && n < tmp.size()) candidates.push_back(tmp.substr(0, n) + L"dd2d9.log");

    // Others kept from writing it while it's open: a game that starts another copy of itself
    // (Claw's custom levels, through CrazyHook: the new one starts before the old one exits)
    // had both writing over each other's lines from the start of one file. The second gets
    // dd2d9-<process id>.log beside it.
    for (const auto& c : candidates) {
        g_logFile = _wfsopen(c.c_str(), L"w", _SH_DENYWR);
        if (g_logFile) {
            g_logPath = c;
            break;
        }
        if (c.size() > 4 && GetFileAttributesW(c.c_str()) != INVALID_FILE_ATTRIBUTES) {
            const std::wstring own = c.substr(0, c.size() - 4) + L"-" + std::to_wstring(GetCurrentProcessId()) + L".log";
            g_logFile = _wfsopen(own.c_str(), L"w", _SH_DENYWR);
            if (g_logFile) {
                g_logPath = own;
                TrimCopyLogs(c.substr(0, c.size() - 4), own);
                break;
            }
        }
        DebugMsg(L"cannot write log file " + c);
    }
    if (!g_logFile) {
        DebugMsg(L"loaded from " + g_dllPath + L", no writable log location");
        return;
    }
    // Buffered: trace logging writes thousands of lines a second (a syscall per
    // line is slow under Wine). Info lines are flushed immediately, trace lines
    // at most every 100 ms.
    setvbuf(g_logFile, nullptr, _IOFBF, 1 << 16);
    g_logLevel = g_config.log;
    DebugMsg(L"loaded from " + g_dllPath + L", logging to " + g_logPath);

    static const char* kDisplay[] = {"switch", "window", "borderless"};
    static const char* kStretch[] = {"aspect", "fill", "integer"};
    Log(1, "dd2d9 " DD2D9_VERSION);
    Log(1, "process: %s", Utf8(ModulePath(nullptr)).c_str());
    // (Its size and CRC-32, as `crc32` and zip tools print it: which build a log is of, two of
    // one version apart. With the log on only: the file is read for it.)
    DWORD size = 0;
    const DWORD crc = g_logLevel >= 1 ? FileCrc(g_dllPath, &size) : 0;
    if (size) Log(1, "module:  %s (%lu bytes, crc %08lx)", Utf8(g_dllPath).c_str(), size, crc);
    else Log(1, "module:  %s", Utf8(g_dllPath).c_str());
    if (g_iniLoaded.empty()) Log(1, "config:  none found");
    for (const auto& f : g_iniLoaded) Log(1, "config:  %s", Utf8(f).c_str());
    for (const auto& e : g_iniErrors) Log(1, "config:  %s", Utf8(e).c_str());
    static const char* kAutoOnOff[] = {"auto", "on", "off"};  // (minimize=, vsync=, d3d=, flipcopy=)
    static const char* kFilter[] = {"point", "linear", "sharp"};
    Log(1, "settings: display=%s minimize=%s stretch=%s filter=%s vsync=%s d3d=%s d3d9=%s dpiaware=%s mousemerge=%s log=%d",
        kDisplay[g_config.display], kAutoOnOff[g_config.minimize], kStretch[g_config.stretch], kFilter[g_config.filter],
        kAutoOnOff[g_config.vsync], kAutoOnOff[g_config.d3d], g_config.systemD3D9 ? "system" : "game",
        g_config.dpiAware ? "on" : "off", g_config.mouseMerge ? "on" : "off", g_config.log);
    if (g_config.minimize == kMinimizeAuto && g_tilingWm)
        Log(1, "minimize=auto: the fullscreen window isn't minimized under %s, which doesn't minimize windows",
            g_tilingWm);
    Log(1, "settings: fpslimit=%d ram=%d vram=%d cpu=%d cpus=%d desktopbpp=%d lockwhole=%s zaccess=%s mipmaps=%s anisotropy=%d alternatepixelcenter=%s render32=%s depth24=%s antialiasing=%d antialias2d=%s texfilter=%s wbuffer=%s overlaybias=%d videooverlay=%s palettizedtextures=%s heapzero=%s fairlocks=%s safetimers=%s joypoll=%s selfsuspend=%s nobuffering=%s safeterminate=%s flipcopy=%s gdifullscreen=%s", g_config.fpsLimit, g_config.ramMB,
        g_config.vramMB, g_config.cpuMHz, g_config.cpus, g_config.desktopBpp, g_config.lockWhole ? "on" : "off", g_config.zAccess ? "on" : "off", g_config.mipmaps ? "on" : "off", g_config.anisotropy, g_config.pixelCenter ? "on" : "off",
        g_config.render32 ? "on" : "off", g_config.depth24 ? "on" : "off", g_config.msaa, g_config.aa2d ? "on" : "off",
        g_config.texLinear ? "linear" : "game", g_config.wbuffer == 2 ? "force" : g_config.wbuffer ? "on" : "off",
        g_config.overlayBias, g_config.overlays ? "on" : "off", g_config.palTextures ? "on" : "off",
        g_config.heapZero ? "on" : "off", g_config.fairLocks ? "on" : "off", g_config.safeTimers ? "on" : "off", g_config.joyPoll ? "on" : "off", g_config.selfSuspend ? "on" : "off", g_config.noBuffering ? "on" : "off", g_config.safeTerminate ? "on" : "off",
        kAutoOnOff[g_config.flipCopy], kAutoOnOff[g_config.gdiFullscreen]);
    const auto oo = [](bool b) { return b ? "on" : "off"; };
    Log(1, "settings: gpumesh=%s gpuexec=%s gpulights=%s gputl=%s gpureadback=%s gpups=%s gpu2d=%s", oo(g_config.gpuMesh),
        oo(g_config.gpuExec), oo(g_config.gpuLights), oo(g_config.gpuTl), oo(g_config.gpuReadback), oo(g_config.gpuPs),
        oo(g_config.gpu2d));
    {
        std::string modes = g_config.modes == 0 ? "all" : g_config.modes == 1 ? "classic" : "";
        for (int i = 0; g_config.modes == 2 && i < g_config.modeCount; i++)
            modes += (i ? "," : "") + std::to_string(g_config.modeList[i][0]) + "x" + std::to_string(g_config.modeList[i][1]);
        static const char* const kInput[] = {"off", "all", "controllers", "keyboardmouse"};
        const std::string aspect =
            g_config.aspectW ? std::to_string(g_config.aspectW) + ":" + std::to_string(g_config.aspectH) : "game";
        const std::string res = g_config.scale > 0 ? (g_config.scale == 1 ? "game" : std::to_string(g_config.scale) + "x")
                                : g_config.scaleW ? std::to_string(g_config.scaleW) + "x" + std::to_string(g_config.scaleH)
                                                  : "desktop";
        Log(1, "settings: modes=%s inputdevices=%s aspect=%s resolution=%s", modes.c_str(), kInput[g_config.inputDevices + 1],
            aspect.c_str(), res.c_str());
    }
    if (g_config.drawTrace) Log(1, "settings: drawtrace=on (a frame's Direct3D draws logged every 600 scenes: a large log)");
    if (LoadedBehindWrapper()) Log(1, "loaded behind a wrapper (as %s)", Utf8(BaseName(g_dllPath)).c_str());
    FindLoaderLock();
    g_crashHandler = AddVectoredExceptionHandler(0, CrashLogger);  // 0: after the handlers registered first
}

void CrashLoggerRemove() {
    if (g_crashHandler) RemoveVectoredExceptionHandler(g_crashHandler);
    g_crashHandler = nullptr;
}

// The module whose image (past its headers) contains `addr`, or null.
static HMODULE ModuleAt(const void* addr) {
    if (reinterpret_cast<ULONG_PTR>(addr) < 0x10000) return nullptr;  // null and small values: no module
    HMODULE m = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(addr), &m) || !m)
        return nullptr;
    const auto* base = reinterpret_cast<const uint8_t*>(m);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const ULONG_PTR off = static_cast<const uint8_t*>(addr) - base;
    if (static_cast<const uint8_t*>(addr) < base || off < nt->OptionalHeader.SizeOfHeaders ||
        off >= nt->OptionalHeader.SizeOfImage)
        return nullptr;
    return m;
}

// "module.dll+0x1234" for a code address, or the bare address outside any module.
void DescribeAddress(const void* addr, char* out, size_t size) {
    // No allocation (it runs in the crash handler, perhaps with the heap damaged).
    if (HMODULE m = ModuleAt(addr)) {
        char path[MAX_PATH];
        const DWORD n = GetModuleFileNameA(m, path, MAX_PATH);
        path[n < MAX_PATH ? n : MAX_PATH - 1] = 0;
        const char* name = strrchr(path, '\\');
        snprintf(out, size, "%s+0x%lx", name ? name + 1 : path,
                 static_cast<unsigned long>(static_cast<const char*>(addr) - reinterpret_cast<const char*>(m)));
    } else {
        snprintf(out, size, "%p", addr);
    }
}

// ---- Stacks, for the crash logger and LogStack ----
//
// The modules are taken from the loader's own list once per stack logged (TakeModules) and
// looked up by address in it: a stack has up to a megabyte of values, and GetModuleHandleExW
// for each took the loader lock each time. In the crash handler the loader lock is only tried:
// a thread that crashed holding it (or another one holding it) would hang the handler; the
// list is then read without it, as it is at that moment.

namespace {

struct StackModule {
    ULONG_PTR base, headersEnd, end;
    ULONG_PTR code[8][2];  // its executable sections (start, end)
    int codeRanges;        // -1: more than 8, its headers read as needed (if they still can be)
    char name[48];
};

constexpr int kMaxModules = 512;
StackModule g_modules[kMaxModules];
int g_moduleCount;
SRWLOCK g_modulesLock = SRWLOCK_INIT;  // g_modules, for the whole of one stack's logging

using LdrLockFn = LONG(NTAPI*)(ULONG flags, ULONG* disposition, ULONG_PTR* cookie);
using LdrUnlockFn = LONG(NTAPI*)(ULONG flags, ULONG_PTR cookie);
LdrLockFn g_ldrLock;
LdrUnlockFn g_ldrUnlock;

void FindLoaderLock() {
    const HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    if (!nt) return;
    g_ldrLock = reinterpret_cast<LdrLockFn>(reinterpret_cast<void*>(GetProcAddress(nt, "LdrLockLoaderLock")));
    g_ldrUnlock = reinterpret_cast<LdrUnlockFn>(reinterpret_cast<void*>(GetProcAddress(nt, "LdrUnlockLoaderLock")));
    if (!g_ldrLock || !g_ldrUnlock) g_ldrLock = nullptr, g_ldrUnlock = nullptr;
}

// Whether `n` bytes at `p` can be read, asked of the memory manager: without the loader lock
// the list can change as it's read (another thread loading or unloading a DLL), and a fault
// here would be dd2d9's own crash in place of the game's.
bool Readable(const void* p, size_t n) {
    constexpr DWORD kRead = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                            PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    auto a = reinterpret_cast<ULONG_PTR>(p);
    while (n) {
        MEMORY_BASIC_INFORMATION mi;
        if (!VirtualQuery(reinterpret_cast<const void*>(a), &mi, sizeof mi) || mi.State != MEM_COMMIT ||
            (mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) || !(mi.Protect & kRead))
            return false;
        const ULONG_PTR end = reinterpret_cast<ULONG_PTR>(mi.BaseAddress) + mi.RegionSize;
        if (end <= a) return false;
        if (end - a >= n) return true;
        n -= end - a;
        a = end;
    }
    return true;
}

// `check`: the loader lock isn't held, each part read only if Readable.
void AddModule(const BYTE* base, const UNICODE_STRING& path, bool check) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (check && !Readable(dos, sizeof *dos)) return;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || dos->e_lfanew > 0x10000) return;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (check && !Readable(nt, sizeof *nt)) return;
    if (nt->Signature != IMAGE_NT_SIGNATURE) return;
    if (check && !Readable(IMAGE_FIRST_SECTION(nt), nt->FileHeader.NumberOfSections * sizeof(IMAGE_SECTION_HEADER)))
        return;
    StackModule& m = g_modules[g_moduleCount];
    m.base = reinterpret_cast<ULONG_PTR>(base);
    m.headersEnd = m.base + nt->OptionalHeader.SizeOfHeaders;
    m.end = m.base + nt->OptionalHeader.SizeOfImage;
    m.codeRanges = 0;
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        if (m.codeRanges == 8) {
            m.codeRanges = -1;
            break;
        }
        m.code[m.codeRanges][0] = m.base + sec->VirtualAddress;
        m.code[m.codeRanges][1] = m.base + sec->VirtualAddress + sec->Misc.VirtualSize;
        m.codeRanges++;
    }
    // Its file name, without the folder.
    const int chars = path.Buffer && (!check || Readable(path.Buffer, path.Length)) ? path.Length / 2 : 0;
    int start = chars;
    while (start > 0 && path.Buffer[start - 1] != L'\\' && path.Buffer[start - 1] != L'/') start--;
    const int n = chars > start ? WideCharToMultiByte(CP_ACP, 0, path.Buffer + start, chars - start, m.name,
                                                      sizeof(m.name) - 1, nullptr, nullptr)
                                : 0;
    int len = n > 0 ? n : 0;
    // (A name too long for it, or not in the code page: its first characters, plainly.)
    if (!len)
        for (int i = start; i < chars && len < int(sizeof(m.name)) - 1; i++)
            m.name[len++] = path.Buffer[i] < 0x80 ? char(path.Buffer[i]) : '?';
    m.name[len] = 0;
    if (!len) snprintf(m.name, sizeof(m.name), "%p", static_cast<const void*>(base));
    g_moduleCount++;
}

// The loaded modules, sorted by address. `tryLock`: in the crash handler (see above).
void TakeModules(bool tryLock) {
    ULONG disposition = 0;
    ULONG_PTR cookie = 0;
    bool locked = false;
    if (g_ldrLock) locked = g_ldrLock(tryLock ? 2 : 0, &disposition, &cookie) >= 0 && disposition == 1;
    g_moduleCount = 0;
    const PEB* peb = CurrentTeb()->ProcessEnvironmentBlock;
    const LIST_ENTRY* head = peb && peb->Ldr ? &peb->Ldr->InMemoryOrderModuleList : nullptr;
    // (Bounded: unlocked, a list changing meanwhile could loop. And unlocked, each entry is
    // read only if it can be: Readable.)
    const bool check = !locked;
    if (head && check && !Readable(head, sizeof *head)) head = nullptr;
    int steps = 0;
    for (const LIST_ENTRY* e = head ? head->Flink : nullptr; e && e != head && g_moduleCount < kMaxModules &&
                                                            steps < 4 * kMaxModules;
         e = e->Flink, steps++) {
        // (CONTAINING_RECORD without its member access through a null pointer.)
        const auto* d = reinterpret_cast<const LDR_DATA_TABLE_ENTRY*>(reinterpret_cast<const BYTE*>(e) -
                                                                      offsetof(LDR_DATA_TABLE_ENTRY, InMemoryOrderLinks));
        if (check && !Readable(d, sizeof *d)) break;
        if (d->DllBase) AddModule(static_cast<const BYTE*>(d->DllBase), d->FullDllName, check);
    }
    if (locked) g_ldrUnlock(0, cookie);
    for (int i = 1; i < g_moduleCount; i++)
        for (int j = i; j > 0 && g_modules[j - 1].base > g_modules[j].base; j--) {
            const StackModule t = g_modules[j];
            g_modules[j] = g_modules[j - 1];
            g_modules[j - 1] = t;
        }
}

// The module whose image (past its headers) holds `a`.
const StackModule* FindModule(ULONG_PTR a) {
    int lo = 0, hi = g_moduleCount - 1, at = -1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        if (g_modules[mid].base <= a) {
            at = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    if (at < 0) return nullptr;
    const StackModule& m = g_modules[at];
    return a >= m.headersEnd && a < m.end ? &m : nullptr;
}

// The module loaded at `base` (an HMODULE).
const StackModule* ModuleBased(const void* base) {
    for (int i = 0; i < g_moduleCount; i++)
        if (g_modules[i].base == reinterpret_cast<ULONG_PTR>(base)) return &g_modules[i];
    return nullptr;
}

// Whether `a`, in `m`, looks like a return address: in an executable section, right after a
// call instruction (E8 rel32, or FF /2 in its register, [reg], disp8, disp32 and SIB forms).
// Old values on a stack (text, offsets into data) fail it.
bool LooksReturned(const StackModule& m, ULONG_PTR a) {
    bool code = false;
    if (m.codeRanges >= 0) {
        for (int i = 0; i < m.codeRanges && !code; i++) code = a >= m.code[i][0] + 8 && a < m.code[i][1];
    } else {
        // (Read again, after the snapshot: the module may have been unloaded since.)
        const auto* base = reinterpret_cast<const BYTE*>(m.base);
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (!Readable(dos, sizeof *dos) || dos->e_lfanew <= 0 || dos->e_lfanew > 0x10000) return false;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
        if (!Readable(nt, sizeof *nt) || nt->Signature != IMAGE_NT_SIGNATURE ||
            !Readable(IMAGE_FIRST_SECTION(nt), nt->FileHeader.NumberOfSections * sizeof(IMAGE_SECTION_HEADER)))
            return false;
        const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections && !code; i++, sec++)
            code = (sec->Characteristics & IMAGE_SCN_MEM_EXECUTE) && a >= m.base + sec->VirtualAddress + 8 &&
                   a < m.base + sec->VirtualAddress + sec->Misc.VirtualSize;
    }
    if (!code) return false;
    const auto* p = reinterpret_cast<const BYTE*>(a);
    if (p[-5] == 0xE8) return true;
    for (int len = 2; len <= 7; len++)
        if (p[-len] == 0xFF && ((p[-len + 1] >> 3) & 7) == 2) return true;
    return false;
}

// The module `value` returns into, if it looks like a return address, else null. (A value read
// off the stack once: under a second read it may have changed.)
const StackModule* ReturnTo(ULONG_PTR value) {
    const StackModule* m = FindModule(value);
    return m && LooksReturned(*m, value) ? m : nullptr;
}

// Appends "module+0x1234" (`at` in `m`, or the bare address), with ", " before all but the
// first, and `suffix`. False when the line is full.
bool Append(char* line, size_t size, size_t& used, int& count, const StackModule* m, ULONG_PTR at,
            const char* suffix = "") {
    const int w = m ? snprintf(line + used, size - used, "%s%s+0x%lx%s", count ? ", " : "", m->name,
                               static_cast<unsigned long>(at - m->base), suffix)
                    : snprintf(line + used, size - used, "%s%p%s", count ? ", " : "", reinterpret_cast<void*>(at),
                               suffix);
    if (w < 0 || size_t(w) >= size - used) {
        line[used] = 0;
        return false;
    }
    used += size_t(w);
    count++;
    return true;
}

// " @esp+0x10" / " @esp-0x10": where `p` is from `esp`.
const char* FromEsp(char* out, size_t size, const ULONG_PTR* p, ULONG_PTR esp) {
    const ULONG_PTR a = reinterpret_cast<ULONG_PTR>(p);
    snprintf(out, size, " @esp%c0x%lx", a < esp ? '-' : '+', static_cast<unsigned long>(a < esp ? esp - a : a - esp));
    return out;
}

// The stack holding `sp`, [low, top): the thread's own by its limits when `sp` is in it, else
// the committed region around `sp`. False when `sp` is in neither.
bool StackAround(const ULONG_PTR* sp, const ULONG_PTR*& low, const ULONG_PTR*& top) {
    const NT_TIB* tib = reinterpret_cast<const NT_TIB*>(CurrentTeb());
    low = static_cast<const ULONG_PTR*>(tib->StackLimit);
    top = static_cast<const ULONG_PTR*>(tib->StackBase);
    if (sp >= low && sp < top) return true;
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(sp, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT) return false;
    low = static_cast<const ULONG_PTR*>(mbi.BaseAddress);
    top = reinterpret_cast<const ULONG_PTR*>(static_cast<const char*>(mbi.BaseAddress) + mbi.RegionSize);
    return true;
}

// Logs the return addresses from `sp` up, innermost first: up to 24, those of `skip` left out,
// and an address again right after itself (a loop's) only once. `amd`, when given, is set if
// AMD's hook DLL is among them. Returns whether one of the game's or dd2d9's is.
bool LogReturns(const ULONG_PTR* sp, const char* label, const StackModule* skip, bool* amd) {
    const ULONG_PTR* low;
    const ULONG_PTR* top;
    if (!StackAround(sp, low, top)) {
        Log(1, "  %s: none (the stack pointer is in no stack)", label);
        return false;
    }
    const StackModule* exe = ModuleBased(GetModuleHandleW(nullptr));
    const StackModule* self = FindModule(reinterpret_cast<ULONG_PTR>(&LogReturns));
    char line[24 * 64];
    size_t used = 0;
    int count = 0;
    bool own = false;
    ULONG_PTR last = 0;
    for (const ULONG_PTR* p = sp; p < top && count < 24; p++) {
        const ULONG_PTR value = *p;
        const StackModule* m = ReturnTo(value);
        if (!m || m == skip || value == last) continue;
        last = value;
        if (!Append(line, sizeof(line), used, count, m, value)) break;
        if (m == exe || m == self) own = true;
        if (amd && !_stricmp(m->name, "amdihk32.dll")) *amd = true;
    }
    Log(1, "  %s: %s", label, count ? line : "none");
    return own;
}

}  // namespace

// The return addresses on the stack from `from` up (LogReturns): the calls that led here.
void LogStack(const void* from) {
    if (!g_logFile) return;
    AcquireSRWLockExclusive(&g_modulesLock);
    TakeModules(false);
    LogReturns(static_cast<const ULONG_PTR*>(from), "stack (return addresses, innermost first)", nullptr, nullptr);
    ReleaseSRWLockExclusive(&g_modulesLock);
}

// The crash's stack (see CrashLogger), with the modules taken (g_modulesLock held). `frames`:
// the crash handler's own frames begin below it.
static void LogCrashStack(const EXCEPTION_RECORD* er, const CONTEXT* c, const ULONG_PTR* frames) {
    Log(1, "  registers: eip %08lx esp %08lx ebp %08lx eax %08lx ebx %08lx ecx %08lx edx %08lx esi %08lx edi %08lx",
        c->Eip, c->Esp, c->Ebp, c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi);
    const auto* sp = reinterpret_cast<const ULONG_PTR*>(c->Esp);
    const StackModule* faulted = FindModule(reinterpret_cast<ULONG_PTR>(er->ExceptionAddress));
    bool amd = faulted && !_stricmp(faulted->name, "amdihk32.dll");
    const bool own = LogReturns(sp, "stack (return addresses, innermost first)", nullptr, &amd);
    const StackModule* exe = ModuleBased(GetModuleHandleW(nullptr));
    const StackModule* self = FindModule(reinterpret_cast<ULONG_PTR>(&LogCrashStack));
    // A crash in another module (a driver's) whose own calls filled that line before any of
    // the game's or dd2d9's: what called into it, past them. The module is the faulting
    // address's, or for a jump to nowhere, the innermost one on the stack.
    const ULONG_PTR* low;
    const ULONG_PTR* top;
    const bool inStack = StackAround(sp, low, top);
    const StackModule* crashed = faulted;
    for (const ULONG_PTR* p = sp; !crashed && inStack && p < top && p < sp + 512; p++) crashed = ReturnTo(*p);
    if (!own && crashed && crashed != exe && crashed != self) {
        char label[96];
        snprintf(label, sizeof(label), "stack outside %s (return addresses, innermost first)", crashed->name);
        LogReturns(sp, label, crashed, &amd);
    }
    // The thread's whole stack by its own limits, not ESP's (after a return through a broken
    // stack, as in Mega Man X5 with AMD's hook DLL, ESP is anywhere): the calls into the game
    // and dd2d9 found on it, outermost first, each with its place from ESP. The live chain,
    // then older leftovers, down to this handler's own frames (below `frames`: they change as
    // they are read).
    const NT_TIB* tib = reinterpret_cast<const NT_TIB*>(CurrentTeb());
    const auto* base = static_cast<const ULONG_PTR*>(tib->StackBase);
    const auto* limit = static_cast<const ULONG_PTR*>(tib->StackLimit);
    Log(1, "  thread stack %p-%p", static_cast<const void*>(limit), static_cast<const void*>(base));
    // (A crash with ESP off the thread's stack runs this handler there too: then nothing on the
    // stack is the handler's, and none of it is left out.)
    if (frames < limit || frames >= base) frames = limit - 1;
    char line[16 * 80];
    char where[24];
    size_t used = 0;
    int count = 0, lines = 0;
    for (const ULONG_PTR* p = base - 1; p >= limit && p > frames && lines < 8; p--) {
        const ULONG_PTR value = *p;
        const StackModule* m = ReturnTo(value);
        if (!m || (m != exe && m != self)) continue;
        if (!Append(line, sizeof(line), used, count, m, value, FromEsp(where, sizeof(where), p, c->Esp))) break;
        if (count == 16) {
            Log(1, "  whole stack, the game's and dd2d9's, outermost first (%d): %s", ++lines, line);
            used = 0;
            count = 0;
        }
    }
    if (count) Log(1, "  whole stack, the game's and dd2d9's, outermost first (%d): %s", ++lines, line);
    // The exception handler chain (FS:[0]), from the crash's own (those of this handler's frames,
    // below `frames`, left out). A record below ESP would be stale, its handler putting ESP back
    // where nothing lives any more.
    used = 0;
    count = 0;
    const auto* rec = static_cast<const EXCEPTION_REGISTRATION_RECORD*>(tib->ExceptionList);
    for (int i = 0; i < 64 && rec && reinterpret_cast<const ULONG_PTR*>(rec) < frames &&
                    reinterpret_cast<const ULONG_PTR*>(rec) >= limit;
         i++)
        rec = rec->Next;
    for (int i = 0; i < 12 && rec && reinterpret_cast<ULONG_PTR>(rec) != ~ULONG_PTR(0); i++) {
        const auto* r = reinterpret_cast<const ULONG_PTR*>(rec);
        if (r < limit || r + 2 > base) {
            Append(line, sizeof(line), used, count, nullptr, reinterpret_cast<ULONG_PTR>(rec), " (off the stack)");
            break;
        }
        const ULONG_PTR handler = reinterpret_cast<ULONG_PTR>(rec->Handler);
        if (!Append(line, sizeof(line), used, count, FindModule(handler), handler, FromEsp(where, sizeof(where), r, c->Esp)))
            break;
        rec = rec->Next;
    }
    Log(1, "  exception handlers, innermost first: %s", count ? line : "none");
    if (amd)
        Log(1, "  AMD's hook DLL (amdihk32.dll, from Radeon Software) is in this crash: update the graphics "
               "driver (a newer one fixed Mega Man X5's)");
}

// Logs crashes: which module faulted, the registers and the stack (LogCrashStack). Exceptions
// are seen before any handler runs, so one that the program then handles is logged too; the
// number logged is limited.
static LONG CALLBACK CrashLogger(EXCEPTION_POINTERS* ep) {
    static LONG logged;
    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    const char* what = nullptr;
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: what = "access violation"; break;
    case EXCEPTION_IN_PAGE_ERROR: what = "in-page error"; break;
    case EXCEPTION_ILLEGAL_INSTRUCTION: what = "illegal instruction"; break;
    case EXCEPTION_PRIV_INSTRUCTION: what = "privileged instruction"; break;
    case EXCEPTION_INT_DIVIDE_BY_ZERO: what = "integer division by zero"; break;
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: what = "array bounds exceeded"; break;
    // Visual C++'s throw: a game's own error handling (Unreal engine games throw one for a
    // "critical error" and then show their error box), usually caught. Counted apart, so
    // a game that throws them routinely can't use up the crashes' log lines.
    case 0xE06D7363: what = "C++ exception"; break;
    default: return EXCEPTION_CONTINUE_SEARCH;  // not a crash (or, for stack overflows, no stack left to log with)
    }
    if (!g_logFile) return EXCEPTION_CONTINUE_SEARCH;
    static LONG loggedThrows;
    if (InterlockedIncrement(code == 0xE06D7363 ? &loggedThrows : &logged) > 5) return EXCEPTION_CONTINUE_SEARCH;
    // Only tried: a crash while this thread logs a stack (or another thread does) gets its
    // first line alone, rather than a hang.
    const bool modules = TryAcquireSRWLockExclusive(&g_modulesLock);
    if (modules) TakeModules(true);
    char at[96];
    const ULONG_PTR fault = reinterpret_cast<ULONG_PTR>(ep->ExceptionRecord->ExceptionAddress);
    const StackModule* m = modules ? FindModule(fault) : nullptr;
    if (m)
        snprintf(at, sizeof(at), "%s+0x%lx", m->name, static_cast<unsigned long>(fault - m->base));
    else
        snprintf(at, sizeof(at), "%p", reinterpret_cast<void*>(fault));
    char detail[64] = "";
    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2) {
        const ULONG_PTR kind = ep->ExceptionRecord->ExceptionInformation[0];
        snprintf(detail, sizeof(detail), " %s 0x%08lx", kind == 0 ? "reading" : kind == 8 ? "executing" : "writing",
                 static_cast<unsigned long>(ep->ExceptionRecord->ExceptionInformation[1]));
    }
    Log(1, "exception 0x%08lx (%s%s) at %s - if the game crashed now, this is where", code, what, detail, at);
#if defined(_M_IX86) || defined(__i386__)
    // (A C++ throw, a game's own error handling: the calls that led to it only.)
    if (modules && code == 0xE06D7363)
        LogReturns(reinterpret_cast<const ULONG_PTR*>(ep->ContextRecord->Esp), "stack (return addresses, innermost first)",
                   nullptr, nullptr);
    else if (modules)
        LogCrashStack(ep->ExceptionRecord, ep->ContextRecord, static_cast<const ULONG_PTR*>(__builtin_frame_address(0)));
#endif
    if (modules) ReleaseSRWLockExclusive(&g_modulesLock);
    return EXCEPTION_CONTINUE_SEARCH;
}

void Log(int level, const char* fmt, ...) {
    if (!g_logFile) return;
    EnterCriticalSection(&g_logLock);
    if (!g_logFile) {  // (closed meanwhile: LogFlush, as dd2d9 is unloaded)
        LeaveCriticalSection(&g_logLock);
        return;
    }
    fprintf(g_logFile, "[%8lu %04lx] ", GetTickCount(), GetCurrentThreadId());
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_logFile, fmt, ap);
    va_end(ap);
    fputc('\n', g_logFile);
    static DWORD last;
    DWORD now = GetTickCount();
    if (level <= 1 || now - last >= 100) {
        fflush(g_logFile);
        last = now;
    }
    LeaveCriticalSection(&g_logLock);
}

// At process exit the other threads are gone, and one may have died holding the
// log lock: only flush if it is free, so exit can't hang.
void LogFlush(bool processExit) {
    if (!g_logFile) return;
    if (processExit) {
        if (!TryEnterCriticalSection(&g_logLock)) return;
    } else {
        EnterCriticalSection(&g_logLock);
    }
    // (A crash, or TerminateProcess, ends the process without this line.)
    if (processExit) fprintf(g_logFile, "[%8lu %04lx] the process exits\n", GetTickCount(), GetCurrentThreadId());
    fflush(g_logFile);
    if (!processExit) {  // unloaded while the process goes on: a later load opens the file again
        fclose(g_logFile);
        g_logFile = nullptr;
    }
    LeaveCriticalSection(&g_logLock);
}

void NoteInterface(bool direct3d, int directx, const char* name) {
    static volatile LONG newest[2];
    volatile LONG* at = &newest[direct3d ? 1 : 0];
    for (LONG seen = *at;;) {
        if (directx <= seen) return;
        const LONG was = InterlockedCompareExchange(at, directx, seen);
        if (was == seen) break;
        seen = was;
    }
    if (LogLevel() < 1) return;
    const std::wstring path = ModulePath(nullptr);
    const size_t slash = path.find_last_of(L"\\/");
    Log(1, "%s is running %s %d (%s)", Utf8(slash == std::wstring::npos ? path : path.substr(slash + 1)).c_str(),
        direct3d ? "Direct3D" : "DirectDraw", directx, name);
}

const char* GuidName(REFIID r) {
    struct Entry { const GUID* g; const char* n; };
    static const Entry kNames[] = {
        {&IID_IUnknown, "IUnknown"},
        {&IID_IDirectDraw, "IDirectDraw"}, {&IID_IDirectDraw2, "IDirectDraw2"},
        {&IID_IDirectDraw4, "IDirectDraw4"}, {&IID_IDirectDraw7, "IDirectDraw7"},
        {&IID_IDirectDrawSurface, "IDirectDrawSurface"}, {&IID_IDirectDrawSurface2, "IDirectDrawSurface2"},
        {&IID_IDirectDrawSurface3, "IDirectDrawSurface3"}, {&IID_IDirectDrawSurface4, "IDirectDrawSurface4"},
        {&IID_IDirectDrawSurface7, "IDirectDrawSurface7"}, {&IID_IDirectDrawPalette, "IDirectDrawPalette"},
        {&IID_IDirectDrawClipper, "IDirectDrawClipper"}, {&IID_IDirectDrawColorControl, "IDirectDrawColorControl"},
        {&IID_IDirectDrawGammaControl, "IDirectDrawGammaControl"},
    };
    for (const auto& e : kNames)
        if (IsEqualGUID(r, *e.g)) return e.n;
    static thread_local char buf[40];
    snprintf(buf, sizeof(buf), "{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}", r.Data1, r.Data2, r.Data3,
             r.Data4[0], r.Data4[1], r.Data4[2], r.Data4[3], r.Data4[4], r.Data4[5], r.Data4[6], r.Data4[7]);
    return buf;
}

}  // namespace dd2d9
