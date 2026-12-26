// Build with DJGPP GCC in C++ mode. The viewer and VGA/VBE controls are shared with PicView.
#ifndef __DJGPP__
#error Build picview32.cpp with DJGPP.
#endif

#include <crt0.h>
// Plain DOS file calls only (PicView's names are all 8.3). With long names on,
// DJGPP's rename() goes through a temporary long name ("9$$djren$$.$$temp")
// and DOSLFN's own folder writes; on the 486 that overwrote C:\'s root with
// the PICVIEW folder when the settings were saved (2026-12-16).
int _crt0_startup_flags = _CRT0_FLAG_NO_LFN;

#include "picview.cpp"