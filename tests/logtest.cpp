// What the log says of crashes (shared/crashlog.cpp), of the DLL and the settings files
// (logfile.cpp, settings.cpp), and which threads cpus= leaves free (threads.cpp): the program
// starts itself again for each, with the DLL loaded and the log on, and reads the log.
//   logtest [DLL [log]]     (ddraw.dll and dd2d9.log; glide3x.dll and gl2d9.log for gl2d9)
#include "testutil.h"

#include <string>

namespace {

// One crash each, in a process of its own.
__attribute__((noinline)) void WriteNull(volatile int* p) { *p = 1; }
__attribute__((noinline)) int Deeper(volatile int* n) {
    volatile char fill[4096];
    fill[0] = char(*n);
    return *n ? Deeper(n) + fill[0] : 0;
}
LONG CALLBACK SkipWrite(EXCEPTION_POINTERS* e) {  // (the game's own handler: the write left out)
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    e->ContextRecord->Eip = DWORD(e->ContextRecord->Ecx);
    return EXCEPTION_CONTINUE_EXECUTION;
}
__attribute__((noinline)) void HandledWrite() {
    asm volatile("movl $1f, %%ecx\n\tmovl $0, 0x10\n1:" : : : "ecx", "memory");
}

DWORD WINAPI Nothing(void*) { return 0; }

int Child(const char* dll, const std::string& what) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (!LoadLibraryA(dll)) return 3;
    volatile int zero = 0, one = 1;
    if (what == "null") WriteNull(reinterpret_cast<int*>(0x1234));
    if (what == "divide") one = one / zero;
    if (what == "overflow") Deeper(&one);
    if (what == "nowhere") reinterpret_cast<void (*)()>(0x00000008)();
    if (what == "badstack") {  // (as after a return through a broken stack: ESP in other memory)
        char* const other = static_cast<char*>(VirtualAlloc(nullptr, 1 << 16, MEM_COMMIT, PAGE_READWRITE));
        asm volatile("movl %0, %%esp\n\tmovl $0, 0x20" : : "r"(other + (1 << 15)) : "memory");
    }
    if (what == "handled") {
        AddVectoredExceptionHandler(0, SkipWrite);
        for (int i = 0; i < 20; i++) HandledWrite();
    }
    if (what == "threads") WaitForSingleObject(CreateThread(nullptr, 0, Nothing, nullptr, 0, nullptr), 5000);
    return 0;
}

std::string ReadAll(const char* name) {
    std::string s;
    if (FILE* f = fopen(name, "rb")) {
        char buf[4096];
        for (size_t n; (n = fread(buf, 1, sizeof(buf), f)) > 0;) s.append(buf, n);
        fclose(f);
    }
    return s;
}

int Count(const std::string& s, const char* what) {
    int n = 0;
    for (size_t at = 0; (at = s.find(what, at)) != std::string::npos; at++) n++;
    return n;
}

// The log of a copy of this program doing `what`.
std::string Run(const char* dll, const char* log, const char* what, const char* level = "1") {
    char exe[MAX_PATH], cmd[MAX_PATH * 2], variable[32];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    snprintf(cmd, sizeof(cmd), "\"%s\" %s %s child %s", exe, dll, log, what);
    snprintf(variable, sizeof(variable), "%.5s_LOG", log);
    CharUpperA(variable);
    SetEnvironmentVariableA(variable, level);
    DeleteFileA(log);
    STARTUPINFOA si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessA(nullptr, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return std::string();
    if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 99);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return ReadAll(log);
}

bool Has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

}  // namespace

int main(int argc, char** argv) {
    const char* const dll = argc > 1 ? argv[1] : "ddraw.dll";
    const char* const log = argc > 2 ? argv[2] : "dd2d9.log";
    if (argc > 4 && !strcmp(argv[3], "child")) return Child(dll, argv[4]);
    g_out = OpenResults("logtest.txt", "w");
    if (!g_out) return 1;

    std::string s = Run(dll, log, "nothing");
    CHECK(Has(s, "process: ") && Has(s, "module:  ") && Has(s, " bytes, crc ") && Has(s, "settings: ") && !Has(s, "exception"),
          "the log's first lines: the process, the DLL with its size and CRC, the settings");
    CHECK(Has(s, "the process exits"), "the process's end is logged");

    s = Run(dll, log, "null");
    CHECK(Has(s, "exception 0xc0000005 (access violation writing 0x00001234) at logtest.exe+0x"),
          "a write to 0x1234 is logged, with where");
    CHECK(Has(s, "registers: eip ") && Has(s, "stack (return addresses, innermost first): logtest.exe+0x") &&
              Has(s, "whole stack, the game's and ") && Has(s, "exception handlers, innermost first: "),
          "with its registers, stacks and exception handlers");
    CHECK(Count(s, "exception 0xc0000005") == 1, "once: %d", Count(s, "exception 0xc0000005"));

    s = Run(dll, log, "divide");
    CHECK(Has(s, "(integer division by zero) at logtest.exe+0x"), "a division by zero is logged");

    s = Run(dll, log, "nowhere");
    CHECK(Has(s, "(access violation executing 0x00000008) at 00000008") || Has(s, "(access violation reading 0x00000008) at 00000008"),
          "a jump to nowhere is logged");
    CHECK(Has(s, "innermost first): logtest.exe+0x"), "with the calls that led there");

    s = Run(dll, log, "overflow");
    CHECK(Count(s, "stack overflow - if the game crashed now") == 1, "a stack overflow is logged, in one line");

    s = Run(dll, log, "badstack");
    CHECK(Has(s, "exception 0xc0000005") && Has(s, "outermost first (1): logtest.exe+0x"),
          "a crash with the stack pointer off the stack: the thread's own stack is logged all the same");

    s = Run(dll, log, "handled");
    CHECK(Count(s, "exception 0xc0000005") == 1, "a fault the game handles, 20 times over at one place, is logged once: %d",
          Count(s, "exception 0xc0000005"));

    s = Run(dll, log, "threads", "2");
    if (Has(s, "sound and Direct3D threads on any"))
        CHECK(Has(s, "starts in logtest.exe+0x"), "cpus=: a thread of the game's is seen to start, and pinned");
    else fprintf(g_out, "SKIP cpus=: one processor here\n");
    CloseResults(g_out, g_fail);
    return g_fail ? 1 : 0;
}
