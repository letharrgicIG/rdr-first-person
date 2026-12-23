#!/bin/sh
# Builds RDRFirstPerson.asi with LLVM/clang (Linux or WSL).
# /TIMESTAMP is the date of the released build, so the result can be compared byte for byte.
set -e
cd "$(dirname "$0")"
llvm-dlltool -m i386:x86-64 -d kernel32.def -l kernel32.lib
llvm-dlltool -m i386:x86-64 -d user32.def -l user32.lib
clang --target=x86_64-pc-windows-msvc -O2 -fno-builtin -ffreestanding -fno-exceptions -fno-rtti -mno-stack-arg-probe -c RDRFirstPerson.cpp -o fp.obj
lld-link /DLL /NODEFAULTLIB /ENTRY:DllMain /TIMESTAMP:1795731993 /OUT:RDRFirstPerson.asi fp.obj kernel32.lib user32.lib
