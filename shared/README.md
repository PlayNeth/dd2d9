# shared/

Code that dd2d9 and gl2d9 both use: the settings files, the log and the crash log, `cpus=`,
`dpiaware=`, the clock and `fpslimit=`. `shared.h` says what is where.

**The folder is the same, byte for byte, in both repositories.** After a change in one, copy it to
the other, and run the tests of both. `tools/check-shared.sh <path to the other repository>` says
whether the two are the same. dd2d9's `logtest` tests the log and the crash log of either:
`logtest glide3x.dll gl2d9.log`, with gl2d9's DLL beside it.

What belongs here has nothing of DirectDraw or Glide in it, and no setting of either project's: a
function takes what it needs as arguments. The project's name comes from `meson.build`
(`SHARED_NAME`).
