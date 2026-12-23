# RDR First Person

A first-person camera for Red Dead Redemption on PC (Steam). Press **V** to switch between first person and the normal camera.

Download: https://www.nexusmods.com/reddeadredemption/mods/940

This is the source code for v1.0.1. The whole mod is one file, `RDRFirstPerson.cpp`.

## Build it

You need LLVM (clang, lld and llvm-dlltool). The Visual Studio compiler won't work, because one function uses clang-style inline assembly.

**Linux or WSL (Ubuntu 24.04)**

```
sudo apt install clang lld llvm
./build.sh
```

**Windows:** install [LLVM](https://github.com/llvm/llvm-project/releases), add it to the PATH, then run `build.bat`.

Built with clang 18.1.3 on Ubuntu 24.04, the result is byte-for-byte the same as the released file:

```
RDRFirstPerson.asi  SHA-256
3bdaf557c7925ef473e7d9442447e4e343b4d8276c8dff18833927dd26cf6b3c
```

Other compiler versions may give a slightly different file.

## What it does, and why antivirus may flag it

The mod is a DLL with the extension `.asi`, loaded by [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader). It does a few things that scanners can find suspicious:

- **Changes game code in memory.** It hooks one function in `RDR.exe` (the camera frame copy, at `RDR.exe+0x394DE0`) so it can move the camera to John's head.
- **Checks for key presses.** It checks whether the toggle key is held. The live tuning keys are only checked if `TuningKeys = 1` is set. Nothing is recorded.
- **Reads memory.** It only reads the game's own process, to find the camera and John's head.
- **Has an exception handler.** It writes crash details to the debug output (DebugView) and then lets the game carry on as normal.

It has no network code, starts no other programs and writes no files. The only file it opens is `RDRFirstPerson.ini`, to read its settings.

If the game version doesn't match (SizeOfImage 1516160512), it doesn't hook anything.

## Install

1. Get [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases) (x64), put its DLL next to `RDR.exe` and name it `dxgi.dll`.
2. Put `RDRFirstPerson.asi` and `RDRFirstPerson.ini` next to `RDR.exe`.

## Notes

`MoveCamera`, `HeadScan`, `ScanObj`, `ScanBlock` and `DumpFrame` were used during development to find the camera data. The release never calls them.
