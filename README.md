# HODE for the Sega Saturn

This is hode, Gregory Montoir's reimplementation of the engine behind
*Heart of Darkness*, the cinematic platformer developed by Amazing
Studio and released for the PC and the PlayStation in 1998. hode is not
an emulator. It is a rewrite in C++ of the original game engine,
covering levels, monsters, sound and the cutscene player, and it runs
the data files from the original Windows release. This repository is
based on hode release 0.2.9g. The upstream readme is in
`src/README.txt`.

This fork ports that engine to the Sega Saturn. It started as a Win32
build of hode (Visual Studio 2017 and SDL2). We used that build to
measure what the engine allocates and reads, and to make it run on the
PC under the Saturn's rules before writing any Saturn code. The work
was then done in place on the engine, so the PC build and the Saturn
build run the same code: the PC build is the reference, and replays
recorded on the PC are checked frame for frame against the Saturn
build to debug it. The Saturn build (`hode_sat`) has its own hardware
layer (VDP2, SCSP, CD block, pad), so it does not need a Sega library.
It boots from a CD image that carries the original PC data, cutscenes
included. To fit in memory, it needs the 4 MB RAM cartridge, and the
game's 16-bit 22 kHz samples are converted to 8-bit: most of them at
11 kHz, and pwr1's 30 largest at 5.5 kHz, so that level fits.

The design is documented under `docs/`. Start with
`docs/overview.txt`.

## Building

All building is done on Windows. The Saturn build is tested in the
Kronos emulator so far. It has not been tested on real hardware.

### Prerequisites

`tools\prereq.bat` checks everything below. It looks at the same paths
the build will use and tells you what is missing and how to fix it:

    tools\prereq.bat            check
    tools\prereq.bat --build    build hode_mon first, then check

- **Python 3.10**, run through the `py` launcher (`py -3.10`). Every
  tool in `tools/` is standard library only.
- **An SH-2 cross compiler**: GCC for `sh2eb-elf` with C++ and newlib
  (we use GCC 16.2.0). Set `HODE_SH2_TOOLCHAIN` to the folder that
  holds `bin\sh2eb-elf-g++.exe`.
- **Sega's IP.BIN parts** for the disc's system area: `SYS_SEC.O` and
  the `SYS_ARE?.O` area files. These are not part of this repository.
  We got ours from the Saturn Orbit kit (`COMMON\IP_GASM\LIB`). Set
  `HODE_ORBIT_IP` to that folder.
- **Visual Studio 2017** with the C++ toolset (v141) and the Windows 10
  SDK that the projects name. This builds `hode_mon`, the headless PC
  build that makes the Saturn's samples (see below). Set
  `HODE_MSBUILD` if `MSBuild.exe` is not found.
- **SDL 2.32.6**, the MSVC development package, unpacked into `src/SDL/`
  (so you have `src/SDL/include` and `src/SDL/lib/x86`, `lib/x64`). Only
  the playable PC build, `hode_pc`, needs it.
- **The game's data files**, from the USA PC CD release, copied into
  `src/ASSETS/`: `SETUP.DAT`, `HOD.DEM`, and the `*_HOD.LVL`,
  `*_HOD.SSS` and `*_HOD.MST` files of all nine levels. `HOD.PAF`
  (430 MB of cutscenes) is optional. These files are copyrighted and
  are not included.
- **Optional, to run it**: Kronos and a Saturn BIOS image (`HODE_KRONOS`,
  `HODE_BIOS`).

The default paths are at the top of `tools/sat_build.py` and
`tools/mkiso.py`. Each one can be overridden with its environment
variable.

### The samples (.S8 files)

The Saturn does not convert the samples itself. They are converted on
the PC by the engine's own converter (`src/pcm8.cpp`) and put on the
disc as one `.S8` file per sound set. The disc then carries exactly the
bytes the Saturn would have made. This is fully scripted, but it needs
`hode_mon.exe`:

1. Build `hode_mon` as Release, Win32. Either run `tools\prereq.bat --build`,
   or run:

       MSBuild hode_mon.vcxproj /p:Configuration=Release /p:Platform=Win32

2. `tools/sat_build.py` runs `hode_mon --pcm8` on `SETUP.DAT` and on
   every level at each build. It writes `build/sat/pcm8/*.S8`.

The samples kept at 5.5 kHz are not chosen by hand at build time. They
are a table in `src/pcm8.cpp`, keyed by each sample's CRC. To change
the table, edit it and rebuild `hode_mon`. `tools/wav_dump.py` writes
every sample as WAV, as the PC plays it and as the Saturn does, if you
want to listen to them (`docs/samples.txt`).

### Building the Saturn disc

    py -3.10 tools\sat_build.py                  build build\sat\game\hode_sat.iso + .cue
    py -3.10 tools\sat_build.py --no-paf         same, without the cutscenes (faster)
    py -3.10 tools\sat_build.py --run disc       build, then boot it in Kronos through the BIOS
    py -3.10 tools\sat_build.py skeleton --run binary   the hardware test, no engine

On real hardware or in another emulator, the game needs the 4 MB RAM
cartridge. Without it, it says so at boot. `tools/kronos.py` drives a
running Kronos (frames, input, screenshots, profiling) through our
changes to its GDB stub. See `docs/saturn_boot.txt` and
`docs/saturn_engine.txt`.

### Building the PC build

    MSBuild hode.sln /m /p:Configuration=Debug /p:Platform=x86

This writes `build\pc\Win32\Debug\hode.exe`. Run it with
`--datapath=<repo>\src\ASSETS`. `docs/hode_mon.txt` and
`docs/recording.txt` cover the measurement build and input recordings.

## License and copyright

The hode engine is Copyright (C) 2009-2011 Gregory Montoir (see
`src/README.txt`). The Saturn port, the Win32
platform files, the measurement build and the tools in this repository
are by this project's contributors.

*Heart of Darkness* and its data are the property of their copyright
holders (Amazing Studio / Infogrames). No game data is distributed
here. You need your own copy of the original PC release.

SDL is (C) Sam Lantinga and is distributed under the zlib license. It
is not included here. Sega Saturn is a trademark of Sega. This project
is not affiliated with or endorsed by Sega or the game's rights
holders.

Thanks to Amazing Studio for the game, and to Gregory Montoir for hode.
