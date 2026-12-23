// The log file: opened with its first lines (OpenLog), written (Log) and closed (LogFlush).
#include "shared.h"

#include <io.h>
#include <share.h>

#include <cstdarg>
#include <cstdio>

namespace shared {

static FILE* g_logFile = nullptr;
static HANDLE g_logHandle = nullptr;  // g_logFile's, for LogRaw
static CRITICAL_SECTION g_logLock;
int g_logLevel = 0;             // effective level (0 when no file could be opened)
static std::wstring g_logPath;  // log file actually opened

bool LogIsOpen() { return g_logFile != nullptr; }

static void DebugMsg(const std::wstring& msg) {
    // Shown by Wine with WINEDEBUG=warn+seh (Wine 9) or +debugstr, and by DebugView on Windows,
    // even when no log file can be written.
    OutputDebugStringW((L"" SHARED_NAME L": " + msg + L"\n").c_str());
}

// The CRC-32 (zlib's, PKZIP's) of a file, and its size; 0 and no size when it can't be read.
static DWORD FileCrc(const std::wstring& path, DWORD* size) {
    *size = 0;
    const HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                 OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return 0;
    DWORD table[256];
    for (DWORD i = 0; i < 256; i++) {
        DWORD c = i;
        for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        table[i] = c;
    }
    DWORD crc = 0xFFFFFFFFu, total = 0, got = 0;
    static BYTE buf[1 << 16];  // (OpenLog runs once)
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
// refuses it. Without this, a game that starts copies of itself (Claw with CrazyHook) left
// one more beside it every time. In one pass: the newest seen so far kept, the one each newer file puts out of them
// deleted.
static void TrimCopyLogs(const std::wstring& stem, const std::wstring& own) {
    constexpr int kKeep = 4;
    struct Kept {
        FILETIME written;
        std::wstring path;
    } kept[kKeep];
    int count = 0;
    const std::wstring dir = DirOf(stem);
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

bool OpenLog(int level, const std::wstring& file, const char* title) {
    InitializeCriticalSection(&g_logLock);
    std::wstring found = g_iniLoaded.empty() ? L"no " SHARED_NAME L".ini found" : L"config: " + g_iniLoaded.back();
    if (!level) {
        DebugMsg(L"loaded from " + g_dllPath + L" (log off; " + found + L")");
        return false;
    }
    const std::wstring exeDir = DirOf(ModulePath(nullptr));
    std::vector<std::wstring> candidates;
    if (!file.empty()) {
        std::wstring lf = file;
        bool absolute = lf.size() > 1 && (lf[1] == L':' || lf[0] == L'\\' || lf[0] == L'/');
        candidates.push_back(absolute ? lf : exeDir + lf);
    }
    candidates.push_back(exeDir + L"" SHARED_NAME L".log");
    std::wstring cwd(kPathMax, L'\0');
    DWORD n = GetCurrentDirectoryW(DWORD(cwd.size()), &cwd[0]);
    if (n && n < cwd.size()) {
        cwd.resize(n);
        if (cwd.back() != L'\\') cwd += L'\\';
        candidates.push_back(cwd + L"" SHARED_NAME L".log");
    }
    std::wstring tmp(MAX_PATH + 1, L'\0');
    n = GetTempPathW(DWORD(tmp.size()), &tmp[0]);
    if (n && n < tmp.size()) candidates.push_back(tmp.substr(0, n) + L"" SHARED_NAME L".log");

    // Others kept from writing it while it's open: a game that starts another copy of itself
    // (Claw's custom levels, through CrazyHook: the new one starts before the old one exits)
    // had both writing over each other's lines from the start of one file, and a game that
    // loads two of gl2d9's DLLs the same. The second gets <name>-<process id>.log beside it.
    for (const auto& c : candidates) {
        g_logFile = _wfsopen(c.c_str(), L"w", _SH_DENYWR);
        if (g_logFile) {
            g_logPath = c;
            break;
        }
        if (c.size() > 4 && GetFileAttributesW(c.c_str()) != INVALID_FILE_ATTRIBUTES) {
            const std::wstring own =
                c.substr(0, c.size() - 4) + L"-" + std::to_wstring(GetCurrentProcessId()) + L".log";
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
        return false;
    }
    // Buffered: trace logging writes thousands of lines a second (a syscall per
    // line is slow under Wine). Info lines are flushed immediately, trace lines
    // at most every 100 ms.
    setvbuf(g_logFile, nullptr, _IOFBF, 1 << 16);
    g_logHandle = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(g_logFile)));
    g_logLevel = level;
    DebugMsg(L"loaded from " + g_dllPath + L", logging to " + g_logPath);

    Log(1, "%s", title);
    Log(1, "process: %s", Utf8(ModulePath(nullptr)).c_str());
    // (Its size and CRC-32, as `crc32` and zip tools print it: which build a log is of, two of
    // one version apart. With the log on only: the file is read for it.)
    DWORD size = 0;
    const DWORD crc = FileCrc(g_dllPath, &size);
    if (size) Log(1, "module:  %s (%lu bytes, crc %08lx)", Utf8(g_dllPath).c_str(), size, crc);
    else Log(1, "module:  %s", Utf8(g_dllPath).c_str());
    if (g_iniLoaded.empty()) Log(1, "config:  none found");
    for (const auto& f : g_iniLoaded) Log(1, "config:  %s", Utf8(f).c_str());
    for (const auto& e : g_iniErrors) Log(1, "config:  %s", Utf8(e).c_str());
    return true;
}

void Log(int level, const char* fmt, ...) {
    if (!g_logFile) return;
    EnterCriticalSection(&g_logLock);
    if (!g_logFile) {  // (closed meanwhile: LogFlush, as the DLL is unloaded)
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

void LogRaw(const char* line) {
    // (Past the C library, whose calls take more stack than is left. Trace lines it hasn't
    // written yet, at most 100 ms of them, come after this one, or are lost with the process.)
    if (DWORD n; g_logHandle) WriteFile(g_logHandle, line, DWORD(strlen(line)), &n, nullptr);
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
        g_logHandle = nullptr;
    }
    LeaveCriticalSection(&g_logLock);
}

}  // namespace shared
