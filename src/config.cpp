// Configuration: dd2d9.ini files and the DD2D9_INI / DD2D9_LOG environment variables.
#include "common.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace dd2d9 {

Config g_config;
const char* g_tilingWm = nullptr;

// A variable of the Unix environment: Wine hands the XDG_ ones on renamed, as WINE_HOST_XDG_...
// (XDG_RUNTIME_DIR, XDG_CURRENT_DESKTOP, ...: measured under Wine 11.22); others as they are.
static std::wstring HostEnv(const wchar_t* name) {
    const std::wstring renamed = Env((std::wstring(L"WINE_HOST_") + name).c_str());
    return renamed.empty() ? Env(name) : renamed;
}

// Under Wine, a Unix path as Windows sees it (kernel32's wine_get_dos_file_name; empty elsewhere).
static std::wstring DosPath(const std::string& unix) {
    using Fn = WCHAR*(CDECL*)(LPCSTR);
    static const auto fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "wine_get_dos_file_name")));
    if (!fn) return std::wstring();
    WCHAR* p = fn(unix.c_str());
    if (!p) return std::wstring();
    std::wstring r = p;
    HeapFree(GetProcessHeap(), 0, p);
    if (!unix.empty() && unix.back() == '/' && (r.empty() || r.back() != L'\\')) r += L'\\';  // (a directory: ends in one)
    return r;
}

// Under Wine, i3 or sway running, found by its IPC socket, for a game started where neither's
// variables reach (a file manager D-Bus started, a launcher systemd started). i3 makes its socket
// as $XDG_RUNTIME_DIR/i3/ipc-socket.<pid> (or /tmp/i3-<user>.XXXXXX/ipc-socket.<pid> without
// that variable: i3's get_process_filename), sway as $XDG_RUNTIME_DIR/sway-ipc.<uid>.<pid>.sock;
// a socket counts while its process lives (/proc/<pid>: one left behind by a crash doesn't).
static const char* TilingWmBySocket() {
    const std::wstring proc = DosPath("/proc/");
    if (proc.empty()) return nullptr;  // (not Wine)
    auto alive = [&](const std::wstring& pid) {
        if (pid.empty() || pid.find_first_not_of(L"0123456789") != std::wstring::npos) return false;
        return GetFileAttributesW((proc + pid).c_str()) != INVALID_FILE_ATTRIBUTES;
    };
    // Each name matching `pattern` in `dir`, its process id between `prefix` and `suffix`.
    auto found = [&](const std::wstring& dir, const wchar_t* pattern, size_t prefix, size_t suffix) {
        WIN32_FIND_DATAW fd;
        const HANDLE h = FindFirstFileW((dir + pattern).c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return false;
        bool any = false;
        do {
            const std::wstring n = fd.cFileName;
            if (n.size() <= suffix || (prefix != size_t(-1) && n.size() <= prefix + suffix)) continue;
            std::wstring pid = n.substr(0, n.size() - suffix);
            if (prefix == size_t(-1)) pid = pid.substr(pid.find_last_of(L'.') + 1);  // (sway: after its uid)
            else pid = pid.substr(prefix);
            any = alive(pid);
        } while (!any && FindNextFileW(h, &fd));
        FindClose(h);
        return any;
    };
    std::vector<std::wstring> runtime;
    if (const std::wstring x = HostEnv(L"XDG_RUNTIME_DIR"); !x.empty()) runtime.push_back(DosPath(Utf8(x) + "/"));
    else if (const std::wstring users = DosPath("/run/user/"); !users.empty()) {
        WIN32_FIND_DATAW fd;
        const HANDLE h = FindFirstFileW((users + L"*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != L'.')
                    runtime.push_back(users + fd.cFileName + L"\\");
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    for (const std::wstring& dir : runtime) {
        if (dir.empty()) continue;
        if (found(dir, L"sway-ipc.*.sock", size_t(-1), 5)) return "sway";
        if (found(dir + L"i3\\", L"ipc-socket.*", 11, 0)) return "i3";
    }
    if (const std::wstring tmp = DosPath("/tmp/"); !tmp.empty()) {
        WIN32_FIND_DATAW fd;
        const HANDLE h = FindFirstFileW((tmp + L"i3-*").c_str(), &fd);
        bool i3 = false;
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                    i3 = found(tmp + fd.cFileName + L"\\", L"ipc-socket.*", 11, 0);
            } while (!i3 && FindNextFileW(h, &fd));
            FindClose(h);
        }
        if (i3) return "i3";
    }
    return nullptr;
}

// ---------------------------------------------------------------- config parsing

// The settings that are on or off. False: not one of them.
static bool ApplyOnOff(const std::string& key, const std::string& v, const std::string& rawVal,
                       const std::wstring& where) {
    static const struct { const char* key; bool* field; } kBools[] = {
        {"d3d9ex", &g_config.d3d9Ex},
        {"antialias2d", &g_config.aa2d},
        {"aa2d", &g_config.aa2d},
        {"palettizedtextures", &g_config.palTextures},
        {"videooverlay", &g_config.overlays},
        {"videooverlays", &g_config.overlays},
        {"lockwhole", &g_config.lockWhole},
        {"zaccess", &g_config.zAccess},
        {"mipmaps", &g_config.mipmaps},
        {"alternatepixelcenter", &g_config.pixelCenter},
        {"render32", &g_config.render32},
        {"depth24", &g_config.depth24},
        {"drawtrace", &g_config.drawTrace},
        {"heapzero", &g_config.heapZero},
        {"fairlocks", &g_config.fairLocks},
        {"safetimers", &g_config.safeTimers},
        {"joypoll", &g_config.joyPoll},
        {"selfsuspend", &g_config.selfSuspend},
        {"nobuffering", &g_config.noBuffering},
        {"safeterminate", &g_config.safeTerminate},
        {"dpiaware", &g_config.dpiAware},
        {"mousemerge", &g_config.mouseMerge},
        {"gpumesh", &g_config.gpuMesh},
        {"gpuexec", &g_config.gpuExec},
        {"gpulights", &g_config.gpuLights},
        {"gputl", &g_config.gpuTl},
        {"gpureadback", &g_config.gpuReadback},
        {"gpups", &g_config.gpuPs},
        {"gpu2d", &g_config.gpu2d},
    };
    for (const auto& b : kBools) {
        if (key != b.key) continue;
        int on;
        if (ParseBool(v, &on)) *b.field = on != 0;
        else SettingIgnored(where, key, rawVal);
        return true;
    }
    return false;
}

// aspect=: game (square pixels), or a shape as 4:3 (or 4/3), from 1:4 to 4:1.
static bool ApplyAspect(const std::string& v) {
    bool ok = true;
    if (int off; v == "game" || v == "auto" || (ParseBool(v, &off) && !off)) {
        g_config.aspectW = g_config.aspectH = 0;
    } else {
        char* end = nullptr;
        const long w = strtol(v.c_str(), &end, 10);
        long h = 0;
        if (end != v.c_str() && (*end == ':' || *end == '/')) {
            const char* const hs = end + 1;
            h = strtol(hs, &end, 10);
            if (end == hs || *end) h = 0;
        }
        if (w < 1 || h < 1 || w > 10000 || h > 10000 || w > 4 * h || h > 4 * w) ok = false;
        else g_config.aspectW = int(w), g_config.aspectH = int(h);
    }
    return ok;
}

// resolution=, scale=: game, desktop, a factor (2, 2x) or a size to reach (1920x1080).
static bool ApplyResolution(const std::string& key, const std::string& v) {
    bool ok = true;
    char* end = nullptr;
    const long n = strtol(v.c_str(), &end, 10);
    if (int off; v == "game" || (key == "resolution" && ParseBool(v, &off) && !off)) {
        g_config.scale = 1;
    } else if (v == "desktop") {
        g_config.scale = -1, g_config.scaleW = g_config.scaleH = 0;
    } else if (end == v.c_str()) {
        ok = false;
    } else if (!*end || !strcmp(end, "x")) {
        if (n >= 1 && n <= kMaxScale) g_config.scale = int(n);
        else ok = false;
    } else {
        const char* const hs = end + 1;
        const long h = *end == 'x' || *end == '*' ? strtol(hs, &end, 10) : 0;
        if (h < 1 || *end || n < 1 || n > 16384 || h > 16384) ok = false;
        else g_config.scale = -1, g_config.scaleW = int(n), g_config.scaleH = int(h);
    }
    return ok;
}

// Whole numbers; ram, cpu and cpus take 0 or off for the real values. Capped below
// 2 GB: values from 2048 MB up overflow the signed arithmetic of games of the era.
static bool ApplyNumber(const std::string& key, const std::string& v) {
    bool ok = true;
    static const struct { const char* key; int* field; int lo, hi; } kNums[] = {
        {"ram", &g_config.ramMB, 0, 2047},
        {"vram", &g_config.vramMB, 1, 2047},
        {"cpu", &g_config.cpuMHz, 0, 100000},
        {"cpus", &g_config.cpus, 0, 64},
    };
    for (const auto& n : kNums) {
        if (key != n.key) continue;
        char* end = nullptr;
        const long x = v == "off" || v == "real" ? 0 : strtol(v.c_str(), &end, 10);
        if (end && (end == v.c_str() || *end)) ok = false;
        else if (x < n.lo || x > n.hi) ok = false;
        else *n.field = int(x);
    }
    return ok;
}

// modes=: all, classic, or sizes as 640x480,800x600 (commas or spaces between; at most 24).
static bool ApplyModes(const std::string& v) {
    bool ok = true;
    if (v == "all" || v == "auto") g_config.modes = 0;
    else if (v == "classic") g_config.modes = 1;
    else {
        int n = 0, sizes[24][2];  // (the list replaced only by a whole good one)
        const char* c = v.c_str();
        while (ok) {
            while (*c == ',' || *c == ' ' || *c == ';') c++;
            if (!*c) break;
            char* end = nullptr;
            const long w = strtol(c, &end, 10);
            if (end == c || (*end != 'x' && *end != '*')) ok = false;
            const char* hs = end + 1;
            const long h = ok ? strtol(hs, &end, 10) : 0;
            if (ok && (end == hs || w < 1 || h < 1 || w > 16384 || h > 16384 || n == 24)) ok = false;
            if (!ok) break;
            sizes[n][0] = int(w), sizes[n][1] = int(h);
            n++;
            c = end;
        }
        if (ok && !n) ok = false;
        if (ok) {
            g_config.modes = 2, g_config.modeCount = n;
            memcpy(g_config.modeList, sizes, sizeof(sizes[0]) * size_t(n));
        }
    }
    return ok;
}

static void Apply(const std::string& key, const std::string& rawVal, const std::wstring& where) {
    const std::string v = Lower(rawVal);
    bool ok = true;
    if (ApplyOnOff(key, v, rawVal, where)) return;
    if (key == "display") {
        if (v == "switch") g_config.display = kDisplaySwitch;
        else if (v == "window" || v == "windowed") g_config.display = kDisplayWindow;
        else if (v == "borderless") g_config.display = kDisplayBorderless;
        else ok = false;
    } else if (key == "stretch") {
        if (v == "aspect" || v == "0") g_config.stretch = 0;
        else if (v == "fill" || v == "1") g_config.stretch = 1;
        else if (v == "integer" || v == "2") g_config.stretch = 2;
        else ok = false;
    } else if (key == "aspect") {
        ok = ApplyAspect(v);
    } else if (key == "resolution" || key == "scale") {
        ok = ApplyResolution(key, v);
    } else if (key == "filter") {
        if (v == "point" || v == "nearest" || v == "0") g_config.filter = 0;
        else if (v == "linear" || v == "bilinear" || v == "1") g_config.filter = 1;
        else if (v == "sharp" || v == "bilinear-sharp" || v == "sharp-bilinear" || v == "2") g_config.filter = 2;
        else ok = false;
    } else if (key == "present") {
        // Gone in 0.7.17 (the shared Direct3D 9 device presents through a window's swap
        // chain): accepted and ignored, so old ini files don't log an error.
    } else if (key == "d3d") {
        int b;
        if (v == "auto") g_config.d3d = kD3DAuto;
        else if (ParseBool(v, &b)) g_config.d3d = b ? kD3DOn : kD3DOff;
        else ok = false;
    } else if (key == "flipcopy") {
        int b;
        if (v == "auto") g_config.flipCopy = kFlipCopyAuto;
        else if (ParseBool(v, &b)) g_config.flipCopy = b ? kFlipCopyOn : kFlipCopyOff;
        else ok = false;
    } else if (key == "gdifullscreen") {
        int b;
        if (v == "auto") g_config.gdiFullscreen = kMinimizeAuto;
        else if (ParseBool(v, &b)) g_config.gdiFullscreen = b ? kMinimizeOn : kMinimizeOff;
        else ok = false;
    } else if (key == "minimize") {
        int b;
        if (v == "auto") g_config.minimize = kMinimizeAuto;
        else if (ParseBool(v, &b)) g_config.minimize = b ? kMinimizeOn : kMinimizeOff;
        else ok = false;
    } else if (key == "mouse") {
        // Gone in 1.3.0: the game always sees its mode's coordinates when it is shown scaled or
        // in a window (mouse=raw put clicks in the wrong place, and its screen size at odds
        // with what it was told). Noted, not an error.
        g_iniErrors.push_back(where + L": mouse= no longer exists (always scaled): ignored");
    } else if (key == "d3d9") {
        if (v == "system") g_config.systemD3D9 = true;
        else if (v == "game" || v == "local") g_config.systemD3D9 = false;
        else ok = false;
    } else if (key == "vsync") {
        int b;
        if (v == "auto" || v == "game") g_config.vsync = kVSyncAuto;
        else if (ParseBool(v, &b)) g_config.vsync = b ? kVSyncOn : kVSyncOff;
        else ok = false;
    } else if (key == "ram" || key == "vram" || key == "cpu" || key == "cpus") {
        ok = ApplyNumber(key, v);
    } else if (key == "inputdevices") {
        int on;
        if (v == "all") g_config.inputDevices = 0;
        else if (v == "controllers") g_config.inputDevices = 1;
        else if (v == "keyboardmouse" || v == "nocontrollers") g_config.inputDevices = 2;
        else if (ParseBool(v, &on) && !on) g_config.inputDevices = -1;
        else ok = false;
    } else if (key == "modes") {
        ok = ApplyModes(v);
    } else if (key == "desktopbpp" || key == "desktopdepth") {
        // Games that check the desktop is 16-bit before switching to their own mode (Moto
        // Racer: GetDisplayMode before SetCooperativeLevel, "16 bit screen mode required"), or
        // that it has 256 colours.
        const long x = strtol(v.c_str(), nullptr, 10);
        if (v == "8" || v == "16" || v == "24" || v == "32") g_config.desktopBpp = int(x);
        else ok = false;
    } else if (key == "fpslimit" || key == "fps") {
        char* end = nullptr;
        const long x = v == "off" ? 0 : strtol(v.c_str(), &end, 10);
        if (end && (end == v.c_str() || *end)) ok = false;
        else if (x < 0 || x > 1000) ok = false;
        else g_config.fpsLimit = int(x);
    } else if (key == "overlaybias") {
        int b;
        char* end = nullptr;
        const long x = ParseBool(v, &b) ? b : strtol(v.c_str(), &end, 10);
        if (end && (end == v.c_str() || *end)) ok = false;
        else if (x < 0 || x > 4096) ok = false;
        else g_config.overlayBias = int(x);
    } else if (key == "wbuffer") {
        int b;
        if (v == "force") g_config.wbuffer = 2;
        else if (v == "on" || v == "emulate") g_config.wbuffer = 1;
        else if (ParseBool(v, &b)) g_config.wbuffer = b;
        else ok = false;
    } else if (key == "texfilter") {
        if (v == "game" || v == "off" || v == "0") g_config.texLinear = false;
        else if (v == "linear" || v == "bilinear" || v == "on" || v == "1") g_config.texLinear = true;
        else ok = false;
    } else if (key == "antialiasing" || key == "msaa" || key == "aa") {
        int b;
        char* end = nullptr;
        const long x = ParseBool(v, &b) && !b ? 0 : strtol(v.c_str(), &end, 10);
        if (end && (end == v.c_str() || *end)) ok = false;
        else if (x < 0 || x > 16) ok = false;
        else g_config.msaa = int(x);
    } else if (key == "anisotropy" || key == "af") {
        int b;
        char* end = nullptr;
        const long x = ParseBool(v, &b) && !b ? 0 : strtol(v.c_str(), &end, 10);
        if (end && (end == v.c_str() || *end)) ok = false;
        else if (x < 0 || x > 16) ok = false;
        else g_config.anisotropy = int(x);
    } else if (key == "log") {
        int b;
        if (v == "2" || v == "trace") g_config.log = 2;
        else if (ParseBool(v, &b)) g_config.log = b;
        else ok = false;
    } else if (key == "logfile") {
        g_config.logFile = FromUtf8(Trim(rawVal));
    } else {
        ok = false;
    }
    if (!ok) SettingIgnored(where, key, rawVal);
}

void LoadConfig(HMODULE self) {
    ReadSettings(self, Apply);

    // i3 gives the programs it starts its IPC socket's path in I3SOCK; sway in SWAYSOCK, and in
    // I3SOCK too, for i3's tools (Wine passes both on to the game).
    if (!Env(L"SWAYSOCK").empty()) g_tilingWm = "sway";
    else if (!Env(L"I3SOCK").empty()) g_tilingWm = "i3";
    // A game started from elsewhere than i3 (a launcher started by systemd or D-Bus) has neither:
    // the session's desktop then, as display managers name it (XDG_CURRENT_DESKTOP, a list
    // separated by colons; XDG_SESSION_DESKTOP; DESKTOP_SESSION), "i3", "sway", or one of their
    // variants ("i3-with-shmlog").
    if (!g_tilingWm) {
        for (const wchar_t* name : {L"XDG_CURRENT_DESKTOP", L"XDG_SESSION_DESKTOP", L"DESKTOP_SESSION"}) {
            const std::string v = Lower(Utf8(HostEnv(name)));
            for (size_t at = 0; at <= v.size() && !g_tilingWm;) {
                const size_t end = std::min(v.find(':', at), v.size());
                const std::string d = v.substr(at, end - at);
                if (d == "i3" || d.rfind("i3-", 0) == 0) g_tilingWm = "i3";
                else if (d == "sway" || d.rfind("sway-", 0) == 0) g_tilingWm = "sway";
                at = end + 1;
            }
            if (g_tilingWm) break;
        }
    }
    if (!g_tilingWm && g_config.minimize == kMinimizeAuto) g_tilingWm = TilingWmBySocket();  // (only auto reads it)

    LogSettingFromEnv(&g_config.log, &g_config.logFile);
}

bool LoadedBehindWrapper() {
    return _wcsicmp(BaseName(g_dllPath).c_str(), L"ddraw.dll") != 0;
}

}  // namespace dd2d9
