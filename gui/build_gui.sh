#!/bin/sh
# Builds F4U_HD_Setup.exe (32-bit, runs on Windows 7 / 8 / 10 / 11, x86 and x64) with the MinGW under C:\F4U-Lab\tools\mingw32-winlibs. Run from this folder.
# -mcrtdll=msvcrt-os links the old msvcrt.dll that every Windows has (the default UCRT needs an update on a fresh Windows 7); GDI+ is loaded at run time.
# The icon (f4uhd_ico01.ico) and the version information (company, description, version) come from setup_gui.rc; the symbols are NOT stripped: a stripped, resource-less exe looks more like malware to antivirus heuristics.
export PATH=/c/F4U-Lab/tools/mingw32-winlibs/mingw32/bin:$PATH
cd "$(dirname "$0")"
OUT=${OUT:-F4U_HD_Setup.exe}   # OUT=other.exe EXTRA="-DINSTALLER_BUILD=3" sh build_gui.sh builds a test copy
rm -f $OUT setup_gui_res.o
windres -F pe-i386 -O coff -i setup_gui.rc -o setup_gui_res.o || exit 1
gcc -m32 -O2 -Wall -mcrtdll=msvcrt-os -D_WIN32_WINNT=0x0601 -municode -mwindows -o $OUT $EXTRA setup_gui.c setup_gui_res.o -static-libgcc -lcomctl32 -lshell32 -lole32 -luser32 -lgdi32 -ladvapi32 -lwinhttp || exit 1
rm -f setup_gui_res.o
ls -la $OUT
