// The turns threads take at dd2d9's locks (common.h, Turns): one thread that holds the lock and
// leaves it without a pause, beside another that wants it now and then, or the presenter. How long
// the other waits, with a plain critical section and with the turns.
//
//   locktest.exe                                        (writes locktest.txt)
#include <algorithm>
#include <cstdio>
#include <vector>

#include "common.h"

using namespace dd2d9;

namespace {

enum Way { kPlain, kGame, kPresenter };

CRITICAL_SECTION g_cs;
Turns g_turns;
Way g_way;
volatile LONG g_stop, g_hotTurns;
int g_holdUs;
std::vector<int> g_waits;  // of the other thread, in microseconds

int64_t Now() { return QpcNow() * 1000 / (QpcFreq() / 1000); }

void Spin(int us) {
    const int64_t end = Now() + us;
    while (Now() < end) YieldProcessor();
}

DWORD WINAPI Hot(void*) {
    while (!g_stop) {
        if (g_way == kPlain) EnterCriticalSection(&g_cs);
        else g_turns.Enter(&g_cs, false);
        Spin(g_holdUs);
        g_hotTurns = g_hotTurns + 1;
        LeaveCriticalSection(&g_cs);
    }
    return 0;
}

DWORD WINAPI Other(void*) {
    while (!g_stop) {
        const int64_t start = Now();
        if (g_way == kPlain) EnterCriticalSection(&g_cs);
        else if (g_way == kPresenter) g_turns.EnterAsPresenter(&g_cs);
        else g_turns.Enter(&g_cs, false);
        g_waits.push_back(int(Now() - start));
        Spin(5);
        LeaveCriticalSection(&g_cs);
        Spin(20);
    }
    return 0;
}

}  // namespace

int main() {
    FILE* out = fopen("locktest.txt", "w");
    if (!out) return 1;
    int bad = 0;
    InitializeCriticalSection(&g_cs);
    static const char* const kNames[] = {"a critical section", "turns, a game's thread", "turns, the presenter"};
    for (int hold : {20, 200, 1000}) {
        for (Way way : {kPlain, kGame, kPresenter}) {
            g_way = way;
            g_holdUs = hold;
            g_stop = g_hotTurns = 0;
            g_waits.clear();
            const HANDLE threads[2] = {CreateThread(nullptr, 0, Hot, nullptr, 0, nullptr),
                                       CreateThread(nullptr, 0, Other, nullptr, 0, nullptr)};
            Sleep(1000);
            g_stop = 1;
            WaitForMultipleObjects(2, threads, TRUE, 20000);
            for (HANDLE t : threads) CloseHandle(t);
            std::sort(g_waits.begin(), g_waits.end());
            const size_t n = g_waits.size();
            // (The time it waits is a few milliseconds at most; how often it comes, on a busy
            // machine too, is the steadier measure.)
            const bool ok = way == kPlain || n >= 100;
            bad += !ok;
            fprintf(out, "%s held for %4d us, %-22s: %6ld times a second, the other %6u, waiting %d us (99%%: %d, at most %d)\n",
                    way == kPlain ? "    " : ok ? "PASS" : "FAIL", hold, kNames[way], long(g_hotTurns), unsigned(n),
                    n ? g_waits[n / 2] : -1, n ? g_waits[n * 99 / 100] : -1, n ? g_waits[n - 1] : -1);
            fflush(out);
        }
    }
    fprintf(out, "== %d failure(s)\n", bad);
    fclose(out);
    return bad != 0;
}
