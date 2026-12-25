RNGSeed 2.0 GUI-only build (MinGW-w64 x64)
Run in the source directory:
  make -f Makefile.gui
or:
  mingw32-make -f Makefile.gui
Cross compiler override: make -f Makefile.gui CXX=x86_64-w64-mingw32-g++
Keep rngseed.exe alongside your existing rngenc.exe and rnggen.exe.
No compression libraries are needed for the GUI-only build.
Fixed WM_CREATE case scope in gui.cpp to avoid crossing initialization of labels.
Make recipe dry-run checked; Windows compiler unavailable for actual build.
