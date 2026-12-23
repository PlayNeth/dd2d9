// The settings files, <name>.ini (SHARED_NAME), and the environment variables <NAME>_INI and
// <NAME>_LOG: found and read here; what each key means is the project's.
#include "shared.h"

#include <cstdio>
#include <cwctype>

namespace shared {

std::wstring g_dllPath;
std::vector<std::wstring> g_iniLoaded;
std::vector<std::wstring> g_iniErrors;

std::string Lower(std::string s) {
    for (char& c : s) c = char(tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string Trim(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n"), e = s.find_last_not_of(" \t\r\n");
    return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
}

bool ParseBool(const std::string& v, int* out) {
    if (v == "1" || v == "true" || v == "yes" || v == "on") {
        *out = 1;
        return true;
    }
    if (v == "0" || v == "false" || v == "no" || v == "off") {
        *out = 0;
        return true;
    }
    return false;
}

void SettingIgnored(const std::wstring& where, const std::string& key, const std::string& value) {
    g_iniErrors.push_back(where + L": ignored " + FromUtf8(key + "=" + value));
}

// Reads one ini file. Keys outside any section, in [<name>] (SHARED_NAME) and in [default]
// apply to every game; a [<game>.exe] section applies to that executable only.
// gameSections: this pass reads the game's own sections only, else only the general ones
// (ReadSettings reads every file for the general ones first, so a game's section overrides
// them wherever they are).
static bool LoadIni(const std::wstring& path, const std::string& exeName, bool gameSections, ApplySetting apply) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;
    std::string data;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) data.append(buf, n);
    fclose(f);
    if (data.size() >= 3 && data.compare(0, 3, "\xEF\xBB\xBF") == 0) data.erase(0, 3);  // UTF-8 BOM

    bool active = !gameSections;  // keys before any section: general
    size_t pos = 0, lineNo = 0;
    while (pos < data.size()) {
        size_t eol = data.find('\n', pos);
        if (eol == std::string::npos) eol = data.size();
        std::string line = Trim(data.substr(pos, eol - pos));
        pos = eol + 1;
        lineNo++;
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line[0] == '[') {
            std::string name = Lower(Trim(line.substr(1, line.find(']') - 1)));
            active = gameSections ? name == exeName : name == SHARED_NAME || name == "default";
            continue;
        }
        if (!active) continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) {
            g_iniErrors.push_back(BaseName(path) + L":" + std::to_wstring(lineNo) + L": ignored " + FromUtf8(line));
            continue;
        }
        std::string val = Trim(line.substr(eq + 1));
        // "key=value ; comment" (a space or tab before the ;), "key= ; comment" (no value).
        for (size_t i = 0; i < val.size(); i++)
            if (val[i] == ';' && (i == 0 || val[i - 1] == ' ' || val[i - 1] == '\t')) {
                val = Trim(val.substr(0, i));
                break;
            }
        apply(Lower(Trim(line.substr(0, eq))), val, BaseName(path) + L":" + std::to_wstring(lineNo));
    }
    return true;
}

// An environment variable of the wrapper's: <NAME>_INI, <NAME>_LOG.
static std::wstring OwnEnv(const wchar_t* suffix) {
    std::wstring name = FromUtf8(SHARED_NAME) + suffix;
    for (wchar_t& c : name) c = towupper(c);
    return Env(name.c_str());
}

void ReadSettings(HMODULE self, ApplySetting apply) {
    g_dllPath = ModulePath(self);
    const std::wstring exe = ModulePath(nullptr);
    const std::string exeName = Lower(Utf8(BaseName(exe)));

    // Lowest to highest priority.
    std::vector<std::wstring> files;
    std::wstring win(MAX_PATH + 1, L'\0');
    UINT n = GetWindowsDirectoryW(&win[0], UINT(win.size()));
    if (n && n < win.size()) files.push_back(win.substr(0, n) + L"\\" SHARED_NAME L".ini");
    const std::wstring dllIni = DirOf(g_dllPath) + L"" SHARED_NAME L".ini",
                       exeIni = DirOf(exe) + L"" SHARED_NAME L".ini";
    if (_wcsicmp(dllIni.c_str(), exeIni.c_str()) != 0) files.push_back(dllIni);
    files.push_back(exeIni);
    std::wstring envIni = OwnEnv(L"_INI");
    if (!envIni.empty()) files.push_back(envIni);
    for (const auto& f : files)
        if (LoadIni(f, exeName, false, apply)) g_iniLoaded.push_back(f);
    for (const auto& f : g_iniLoaded) LoadIni(f, exeName, true, apply);
}

void LogSettingFromEnv(int* level, std::wstring* file) {
    // <NAME>_LOG=0/1/2 sets the level; any other value is a log file path (and enables logging).
    std::wstring envLog = OwnEnv(L"_LOG");
    if (!envLog.empty()) {
        if (envLog == L"0" || envLog == L"1" || envLog == L"2") {
            *level = envLog[0] - L'0';
        } else {
            *level = *level ? *level : 1;
            *file = envLog;
        }
    }
}

}  // namespace shared
