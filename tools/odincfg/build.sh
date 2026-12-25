#!/bin/sh
# ODINCFG.EXE unter Linux bauen (Debian/Ubuntu: gcc-mingw-w64-i686)
set -e
T=$(mktemp -d)
cp odincfg.c texts.h $T/
iconv -f UTF-8 -t WINDOWS-1252 odincfg.rc > $T/odincfg.rc
cp resource.h odincfg.ico $T/
O=$(pwd)
cd $T
i686-w64-mingw32-windres odincfg.rc res.o
i686-w64-mingw32-gcc -Os -march=i586 -Wall -Wno-unused-parameter -fno-builtin -ffreestanding -fno-asynchronous-unwind-tables \
    -nostdlib -s -mwindows -Wl,-e,_Start@0 -Wl,--major-subsystem-version,4 -Wl,--minor-subsystem-version,0 \
    -Wl,--major-os-version,4 -Wl,--minor-os-version,0 -Wl,--disable-dynamicbase -Wl,--disable-nxcompat -Wl,--enable-reloc-section \
    odincfg.c res.o -o $O/ODINCFG.EXE -lcomctl32 -lcomdlg32 -luser32 -lgdi32 -ladvapi32 -lkernel32 -lgcc
rm -rf $T
