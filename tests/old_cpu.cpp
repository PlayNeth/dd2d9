// Linked into the programs for machines of the time (fmtprobe, fmtcal.dll): mingw-w64's start-up
// code resets SSE's control register for the old msvcrt.dll, which doesn't, through this
// pointer when it isn't null. A Pentium II has no such register: the program stopped there
// ("illegal operation"). Ours is null, and the library's isn't linked.
extern "C" {
extern void (*const __i386_pre_msvcr80_sse_mxcsr_reset)();
void (*const __i386_pre_msvcr80_sse_mxcsr_reset)() = nullptr;
}
