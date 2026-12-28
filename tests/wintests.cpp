// Runs dd2d9's test programs on Windows itself, as tools/runtests.sh does under Wine: the same
// runs, read from that script. A folder with this program, `bin` (the build's .exe and .dll files)
// and runtests.sh; a second list, measure.txt, may hold runs whose whole output is wanted:
//   show <name> <dd2d9.ini line> <dd2d9 or system: whose ddraw.dll> <output file> <program and arguments>
//
//   wintests [name ...]        all of them, or only those (runtests.sh's names, or measure.txt's)
//
// Everything goes into results\results.txt, and each run's own files into results\<name>.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using Words = std::vector<std::string>;

static std::string g_dir;  // this program's folder, with its backslash
static FILE* g_out;

static void Say(const char* fmt, ...) {
    char line[2048];
    va_list a;
    va_start(a, fmt);
    vsnprintf(line, sizeof(line), fmt, a);
    va_end(a);
    fputs(line, stdout);
    fflush(stdout);
    if (g_out) fputs(line, g_out), fflush(g_out);
}

static Words Lines(const std::string& path) {
    Words out;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return out;
    std::string cur;
    for (int c; (c = fgetc(f)) != EOF;) {
        if (c == '\n') out.push_back(cur), cur.clear();
        else if (c != '\r') cur += char(c);
    }
    if (!cur.empty()) out.push_back(cur);
    fclose(f);
    return out;
}

// A line of the script's in words: '...' as it is, $'...' with its \n, a # that starts a word ends it.
static Words Split(const std::string& s) {
    Words out;
    size_t i = 0;
    while (true) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
        if (i >= s.size() || s[i] == '#') return out;
        std::string w;
        while (i < s.size() && s[i] != ' ' && s[i] != '\t') {
            const bool escapes = s[i] == '$' && i + 1 < s.size() && s[i + 1] == '\'';
            if (escapes) i++;
            if (s[i] != '\'') {
                w += s[i++];
                continue;
            }
            for (i++; i < s.size() && s[i] != '\''; i++) {
                if (escapes && s[i] == '\\' && i + 1 < s.size() && s[i + 1] == 'n') w += '\n', i++;
                else w += s[i];
            }
            i++;
        }
        out.push_back(w);
    }
}

struct Run {
    std::string name, ini, file, command, shim;
    bool winmm = false;      // dd2d9's winmm.dll beside the program too
    bool ownDdraw = true;    // dd2d9's ddraw.dll, not Windows'
    bool show = false;       // measure.txt's: its output wanted, not a count
};

static std::string Join(const Words& w, size_t from) {
    std::string s;
    for (size_t i = from; i < w.size(); i++) s += (i > from ? " " : "") + w[i];
    return s;
}

static void Replace(std::string* s, const std::string& what, const std::string& with) {
    for (size_t at = 0; (at = s->find(what, at)) != std::string::npos; at += with.size()) s->replace(at, what.size(), with);
}

// runtests.sh's `run` lines, with the SHIM set before each and its one `for SHIM in ...` loop.
static std::vector<Run> ScriptRuns(const std::string& path) {
    std::vector<Run> out, loop;
    Words shims;
    std::string shim;
    for (const std::string& line : Lines(path)) {
        const Words w = Split(line);
        if (w.empty()) continue;
        if (w[0].compare(0, 5, "SHIM=") == 0) shim = w[0].substr(5);
        else if (w[0] == "for" && w.size() > 3 && w[1] == "SHIM") {
            shims.clear();
            for (size_t i = 3; i < w.size() && w[i] != "do"; i++) {
                std::string s = w[i];
                if (!s.empty() && s.back() == ';') s.pop_back();
                shims.push_back(s);
            }
        } else if (w[0] == "done" && !shims.empty()) {
            for (const std::string& s : shims)
                for (Run r : loop) {
                    Replace(&r.name, "$SHIM", s);
                    r.shim = s;
                    out.push_back(r);
                }
            shims.clear(), loop.clear();
        } else if (w[0] == "run" && w.size() >= 6) {
            Run r;
            r.name = w[1], r.ini = w[2], r.winmm = w[3] != "b", r.file = w[4], r.command = Join(w, 5), r.shim = shim;
            (shims.empty() ? out : loop).push_back(r);
        }
    }
    return out;
}

static std::vector<Run> MeasureRuns(const std::string& path) {
    std::vector<Run> out;
    for (const std::string& line : Lines(path)) {
        const Words w = Split(line);
        if (w.size() < 6 || w[0] != "show") continue;
        Run r;
        r.name = w[1], r.ini = w[2], r.ownDdraw = w[3] != "system", r.file = w[4], r.command = Join(w, 5), r.show = true;
        out.push_back(r);
    }
    return out;
}

template <class F> static void EachFile(const std::string& dir, F f) {
    WIN32_FIND_DATAA d;
    const HANDLE h = FindFirstFileA((dir + "*").c_str(), &d);
    if (h == INVALID_HANDLE_VALUE) return;
    do
        if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) f(std::string(d.cFileName));
    while (FindNextFileA(h, &d));
    FindClose(h);
}

static bool EndsIn(const std::string& s, const char* end) {
    const size_t n = strlen(end);
    return s.size() >= n && !_stricmp(s.c_str() + s.size() - n, end);
}
static bool IsProgram(const std::string& name) { return EndsIn(name, ".exe") || EndsIn(name, ".dll"); }

// Runs it in `dir` and waits, its own children with it (a job, ended with it). The exit code;
// 124 when it took longer than `seconds`, as timeout's.
static DWORD Execute(const std::string& dir, const std::string& command, const std::string& shim, DWORD seconds) {
    SetEnvironmentVariableA("DFSHIM", shim.c_str());
    SECURITY_ATTRIBUTES sa = {sizeof(sa), nullptr, TRUE};
    const HANDLE out = CreateFileA((dir + "out.txt").c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, 0, nullptr);
    STARTUPINFOA si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = out;
    PROCESS_INFORMATION pi = {};
    std::string cmd = "\"" + dir + command.substr(0, command.find(' ')) + "\"";
    if (command.find(' ') != std::string::npos) cmd += command.substr(command.find(' '));
    const HANDLE job = CreateJobObjectA(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit = {};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof(limit));
    DWORD code = DWORD(-1);
    if (CreateProcessA(nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi)) {
        AssignProcessToJobObject(job, pi.hProcess);
        AllowSetForegroundWindow(pi.dwProcessId);
        ResumeThread(pi.hThread);
        if (WaitForSingleObject(pi.hProcess, seconds * 1000) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
        else code = 124;
        TerminateJobObject(job, 1);
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    CloseHandle(job);
    CloseHandle(out);
    ChangeDisplaySettingsA(nullptr, 0);  // (one stopped in a display mode of its own)
    return code;
}

// A log of many megabytes (losstest's threads make half a million surfaces) cut to its start and end.
static void Trim(const std::string& path) {
    constexpr long kKeep = 256 * 1024;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    std::string start(kKeep, 0), end(kKeep, 0);
    bool whole = size <= 4 * kKeep;
    if (!whole) {
        fseek(f, 0, SEEK_SET);
        whole = fread(&start[0], 1, kKeep, f) != kKeep || fseek(f, -kKeep, SEEK_END) || fread(&end[0], 1, kKeep, f) != kKeep;
    }
    fclose(f);
    if (whole) return;
    f = fopen(path.c_str(), "wb");
    if (!f) return;
    fwrite(start.data(), 1, start.size(), f);
    fprintf(f, "\r\n... (%ld bytes left out here by wintests)\r\n", size - 2 * kKeep);
    fwrite(end.data(), 1, end.size(), f);
    fclose(f);
}

static void Tail(const std::string& path, const char* name, size_t lines) {
    const Words l = Lines(path);
    if (l.empty()) return;
    Say("    %s:\n", name);
    for (size_t i = l.size() > lines ? l.size() - lines : 0; i < l.size(); i++) Say("      %.240s\n", l[i].c_str());
}

// True: as it should be.
static bool Do(const Run& r) {
    const std::string bin = g_dir + "bin\\", dir = g_dir + "results\\" + r.name + "\\";
    CreateDirectoryA(dir.c_str(), nullptr);
    EachFile(dir, [&](const std::string& n) { DeleteFileA((dir + n).c_str()); });  // (an earlier run's)
    EachFile(bin, [&](const std::string& n) {
        if (!_stricmp(n.c_str(), "winmm.dll") && !r.winmm) return;  // (Windows' own)
        if (!_stricmp(n.c_str(), "ddraw.dll") && !r.ownDdraw) return;
        CopyFileA((bin + n).c_str(), (dir + n).c_str(), FALSE);
    });
    if (!r.shim.empty()) CopyFileA((bin + "dfshim.dll").c_str(), (dir + "d3d9.dll").c_str(), FALSE);
    if (FILE* f = fopen((dir + "dd2d9.ini").c_str(), "wb")) {
        fprintf(f, "[dd2d9]\n%s\n%s%s", r.ini.c_str(), r.shim.empty() ? "" : "d3d9=game\n",
                r.ini.find("log=") == std::string::npos ? "log=1\n" : "");  // (sent back from elsewhere: always wanted)
        fclose(f);
    }
    printf("%s...\r", r.name.c_str());
    fflush(stdout);
    if (r.command.find(" scale") != std::string::npos) {  // (it reads a 1280x720 screen; Execute puts the display back)
        DEVMODEA m = {};
        m.dmSize = sizeof(m);
        m.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
        m.dmPelsWidth = 1280;
        m.dmPelsHeight = 720;
        ChangeDisplaySettingsA(&m, CDS_FULLSCREEN);
        Sleep(2000);
    }
    const DWORD start = GetTickCount();
    const DWORD code = Execute(dir, r.command, r.shim, 400);
    const unsigned took = unsigned((GetTickCount() - start + 500) / 1000);
    const Words got = Lines(dir + r.file);
    bool good;
    if (r.show) {
        Say("---- %s: %s (dd2d9.ini: %s; %s ddraw.dll), exit code 0x%lx, %u s\n", r.name.c_str(), r.command.c_str(), r.ini.c_str(),
            r.ownDdraw ? "dd2d9's" : "Windows'", code, took);
        for (const std::string& l : got) Say("    %s\n", l.c_str());
        good = !got.empty() && code != 124;
    } else {
        int pass = 0, fail = 0, skip = 0;
        for (const std::string& l : got) pass += !l.compare(0, 4, "PASS"), fail += !l.compare(0, 4, "FAIL"), skip += !l.compare(0, 4, "SKIP");
        int last = 0;
        const bool ended = !got.empty() && sscanf(got.back().c_str(), "== %d failure", &last) == 1;
        Say("%-21s %4d pass %3d fail %2d skip %4u s%s\n", r.name.c_str(), pass, fail, skip, took,
            code == 124     ? " (stopped after 400 seconds)"
            : got.empty()   ? " (no results)"
            : !ended        ? " (STOPPED EARLY)"
                            : "");
        bool inFail = false;  // (a failed check's own lines after it, desktop8's, are indented)
        for (const std::string& l : got) {
            inFail = !l.compare(0, 4, "FAIL") || (inFail && !l.empty() && l[0] == ' ');
            if (inFail || !l.compare(0, 4, "SKIP")) Say("    %.400s\n", l.c_str());
        }
        if (!ended || code == 124) {
            Say("    exit code 0x%lx\n", code);
            Tail(dir + r.file, r.file.c_str(), 2);
            Tail(dir + "out.txt", "out.txt", 6);
            Tail(dir + "dd2d9.log", "dd2d9.log", 25);
        }
        good = ended && !fail && pass && code != 124;
        for (const std::string& l : Lines(dir + "dfshim.txt"))
            if (!l.compare(0, 4, "FAIL") || !l.compare(0, 6, "access")) Say("    dfshim.txt: %.900s\n", l.c_str()), good = false;
    }
    EachFile(dir, [&](const std::string& n) {
        if (!IsProgram(n)) return Trim(dir + n);
        // (A program just ended may be held a moment longer, by a virus scanner.)
        for (int i = 0; i < 20 && !DeleteFileA((dir + n).c_str()); i++) Sleep(100);
    });
    return good;
}

static void Machine() {
    OSVERSIONINFOW v = {};
    v.dwOSVersionInfoSize = sizeof(v);
    const HMODULE nt = GetModuleHandleA("ntdll.dll");
    typedef LONG(WINAPI * VersionFn)(OSVERSIONINFOW*);
    if (const auto f = reinterpret_cast<VersionFn>(reinterpret_cast<void*>(GetProcAddress(nt, "RtlGetVersion")))) f(&v);
    Say("Windows %lu.%lu.%lu%s\n", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber,
        GetProcAddress(nt, "wine_get_version") ? " (Wine)" : "");
    DISPLAY_DEVICEA d = {};
    d.cb = sizeof(d);
    for (DWORD i = 0; EnumDisplayDevicesA(nullptr, i, &d, 0); i++) {
        if (!(d.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
        DEVMODEA m = {};
        m.dmSize = sizeof(m);
        EnumDisplaySettingsA(d.DeviceName, ENUM_CURRENT_SETTINGS, &m);
        Say("%s: %s, %lux%lu at %ld,%ld, %lu bits, %lu Hz\n", d.DeviceName, d.DeviceString, m.dmPelsWidth, m.dmPelsHeight,
            m.dmPosition.x, m.dmPosition.y, m.dmBitsPerPel, m.dmDisplayFrequency);
    }
    HDC dc = GetDC(nullptr);
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    Say("%d DPI, %lu processors\n\n", GetDeviceCaps(dc, LOGPIXELSX), si.dwNumberOfProcessors);
    ReleaseDC(nullptr, dc);
}

int main(int argc, char** argv) {
    // (The real DPI and pixels, for Machine.)
    if (const auto f = reinterpret_cast<BOOL(WINAPI*)()>(
            reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("user32.dll"), "SetProcessDPIAware"))))
        f();
    char path[MAX_PATH];
    GetModuleFileNameA(nullptr, path, MAX_PATH);
    *(strrchr(path, '\\') + 1) = 0;
    g_dir = path;
    std::vector<Run> runs = ScriptRuns(g_dir + "runtests.sh");
    for (const Run& r : MeasureRuns(g_dir + "measure.txt")) runs.push_back(r);
    if (runs.empty() || GetFileAttributesA((g_dir + "bin\\ddraw.dll").c_str()) == INVALID_FILE_ATTRIBUTES) {
        printf("runtests.sh and the bin folder belong beside this program.\n");
        return 2;
    }
    CreateDirectoryA((g_dir + "results").c_str(), nullptr);
    g_out = fopen((g_dir + "results\\results.txt").c_str(), "w");
    if (!g_out) {
        printf("%sresults can't be written to.\n", g_dir.c_str());
        return 2;
    }
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);  // (its children have it too)
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
    Machine();
    int done = 0, bad = 0;
    for (const Run& r : runs) {
        bool wanted = argc < 2;
        for (int i = 1; i < argc; i++) wanted |= r.name == argv[i];
        if (!wanted) continue;
        done++;
        bad += !Do(r);
    }
    Say("\n== %d runs, %d of them with something to look at\n", done, bad);
    fclose(g_out);
    return done && !bad ? 0 : 1;
}
