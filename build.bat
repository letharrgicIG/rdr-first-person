@echo off
rem Builds RDRFirstPerson.asi on Windows. Needs LLVM (https://github.com/llvm/llvm-project/releases) on the PATH.
cd /d "%~dp0"
llvm-dlltool -m i386:x86-64 -d kernel32.def -l kernel32.lib || exit /b 1
llvm-dlltool -m i386:x86-64 -d user32.def -l user32.lib || exit /b 1
clang --target=x86_64-pc-windows-msvc -O2 -fno-builtin -ffreestanding -fno-exceptions -fno-rtti -mno-stack-arg-probe -c RDRFirstPerson.cpp -o fp.obj || exit /b 1
lld-link /DLL /NODEFAULTLIB /ENTRY:DllMain /TIMESTAMP:1795731993 /OUT:RDRFirstPerson.asi fp.obj kernel32.lib user32.lib || exit /b 1
echo Built RDRFirstPerson.asi
