#!/bin/sh
# Builds F4U_HD_Setup.exe (32-bit, runs on Windows 7 / 8 / 10 / 11, x86 and x64) with the MinGW under C:\F4U-Lab\tools\mingw32-winlibs. Run from this folder.
# -mcrtdll=msvcrt-os links the old msvcrt.dll that every Windows has (the default UCRT needs an update on a fresh Windows 7); GDI+ is loaded at run time.
export PATH=/c/F4U-Lab/tools/mingw32-winlibs/mingw32/bin:$PATH
cd "$(dirname "$0")"
rm -f F4U_HD_Setup.exe
gcc -m32 -O2 -Wall -mcrtdll=msvcrt-os -D_WIN32_WINNT=0x0601 -municode -mwindows -o F4U_HD_Setup.exe setup_gui.c -static-libgcc -s -lcomctl32 -lshell32 -lole32 -luser32 -lgdi32 -ladvapi32 -lwinhttp || exit 1
ls -la F4U_HD_Setup.exe
