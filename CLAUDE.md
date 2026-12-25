# SATURN/HODE - Heart of Darkness engine on the Sega Saturn

This file is the rules for working here. What the project is, and what
is known about the target, is `docs/overview.txt` - read it first.

Rule numbers are fixed so they can be cited, and match the eryx
project's numbering where a rule was adopted from it. Where a number
has a gap, nothing is assigned to it.

## Project context

`src/` is hode 0.2.9g, Gregory Montoir's reimplementation of the Heart
of Darkness engine, plus the platform layers we add. The goal is a
Sega Saturn build (`hode_sat`) that runs the original PC CD data. The
PC build (`hode_pc`) is the reference: when the Saturn build disagrees
with it, the PC build is right until shown otherwise.

```
hode.sln              Visual Studio 2017 solution
hode_pc.vcxproj       PC build, SDL2, Win32 + x64
hode_mon.vcxproj      headless measurement build, Win32 (docs/hode_mon.txt)
src/                  the engine: upstream hode, changed for the port (rule 22)
src/win32/            MSVC shims, force-included msvc_compat.h
src/mon/              hode_mon: headless System, counting hooks, driver
src/saturn/           Saturn layer: hode_sat's start-up, hardware layer,
                      skeleton (docs/saturn_boot.txt); sh2probe.cpp
src/SDL/              SDL 2.32.6 MSVC dev package (third-party)
src/ASSETS/           the game's data files, not tracked (.gitignore)
build/                all build output, not tracked
docs/                 RFC-style documents (rule 9)
notes/                the journey, not tracked (rule 10.2)
recordings/           hode_pc input recordings, not tracked (docs/recording.txt)
tools/                asciify.py, journalcheck.py, rfcfmt.py
```

## Hard rules

### 1. Git is read-only

Enforced in `.claude/settings.json`. Read commands (`status`, `log`,
`diff`, `show`, `blame`, `ls-files`, `grep`, ...) are allowed.
Everything that mutates a repo, an index, a working tree, or a remote
is denied.

**Commits, branches, and pushes are the user's job, never the agent's.**
When a change is ready to commit, say so and stop. Do not route around
the guard - no `sh -c`, no aliases, no helper script that shells out to
git. To undo something, edit the working copy.

### 8. Plain ASCII in everything we write

Every byte in a document, script, or comment we author must be `<= 0x7F`.
No em dashes, curly quotes, arrows, box-drawing, or ellipsis glyphs.
Write `->`, `-`, `...`, `x`, and `+`/`-`/`|` for diagrams.

```
py -3.10 tools/asciify.py --check    ASCII, width, table alignment
py -3.10 tools/asciify.py --fix      transliterate and rewrap
```

The game's own strings and data are not covered, and neither is
upstream or third-party code (`src/SDL/`, `src/ASSETS/`).

### 9. Documents are RFC-style plain text, not markdown

Documents are `.txt`, all under `docs/`. A cross-reference is relative
to `docs/`. This file is the exception - Claude Code requires the name
`CLAUDE.md`.

- No markdown syntax in a `.txt` file: no `#` headings, `**bold**`,
  backticks, `[text](link)` or `|`-delimited markdown tables.
- Tables are drawn with `+---+` borders, `+===+` under the header row,
  every `|` row exactly as wide as its border.
- Numbered sections (`1.`, `1.1.`) with a Table of Contents.
- Body indented three spaces, wrapped at 72 columns. Tables and deep
  listings may run to 120.
- Blocks indented four or more spaces are preformatted and never
  rewrapped.
- Every document keeps an **Open questions** section.

`py -3.10 tools/rfcfmt.py --fix P` renders a markdown-ish draft as RFC
text. It is one-way and refuses a file already in RFC form. **Read the
output** - it strips inline markup.

### 10. Record facts, not the journey - and record each one once

Documentation says what the code does and why. It does not narrate the
search that found it. One fact, one home; everything else points at
it. Correct in place; never append. **An answered open question is
deleted**, its fact moved into the body - no `ANSWERED:` prefixes.

```
py -3.10 tools/journalcheck.py          every hit, with its category
py -3.10 tools/journalcheck.py --count  just the totals
```

#### 10.2. The journey has a home

`notes/` is the only place the search may be written down. It is
gitignored, no check reads it, and it may be deleted at any time. A
fact left only in `notes/` is a fact lost.

### 13. Python is `py -3.10`

Do not assume `python` is on PATH. Nothing in `tools/` needs more than
the standard library; ask before assuming a pip install.

### 14. Scratch files go to the temp directory

One-off scripts, test output and screenshots go to the session scratch
directory or `%TEMP%`, never into the repo.

### 21. Tabs for indentation, spaces for alignment

In code we write, leading indentation is tabs. Anything lined up after
the first non-blank character - trailing comments, column-aligned
initialisers, `#define` values - is spaces, so it stays aligned at any
tab width. Upstream hode already indents with tabs; match it.

Python in `tools/` is the exception: PEP 8, four spaces, as the
inherited tools already are.

### 22. The engine is the Saturn port's, changed in place

`src/*.cpp` and `src/*.h` began as upstream hode and are now this
port's engine. Change them to behave as the Saturn build must - its
memory, its loading, its sound - directly, with no define and no path
back to upstream's PC behaviour, and say why in a comment at the edit.
The PC build runs the same engine under the same rules; it is the
Saturn port's instrumentation, not a reference to upstream.

A define is kept only to measure upstream's way against the port's
(`HODE_MON`, hode_mon only), with the port's way the default.
What is truly per platform - System, FileSystem, hode.ini, MSVC shims -
lives in `src/win32/`, `src/mon/` and `src/saturn/`. Every change to
the engine is listed in `docs/changes.txt`.

### 23. Building and running the PC build

```
MSBuild hode.sln /m /p:Configuration=Debug /p:Platform=x86
  -> build\pc\Win32\Debug\hode.exe     (x64: build\pc\x64\...)
```

MSBuild is `C:\Program Files (x86)\Microsoft Visual Studio\2017\
Professional\MSBuild\15.0\Bin\MSBuild.exe`. F5 in Visual Studio runs
from the output directory with
`--datapath=<repo>\src\ASSETS --savepath=<outdir>`. Other switches:
`--level=N|name`, `--checkpoint=N`, `--debug=MASK`, `--cheats=MASK`.
`hode.ini` and `setup.cfg` live in the working directory.

Every project links with ASLR off (`RandomizedBaseAddress` false) and
writes a map file next to its .exe: code, statics and stack then sit
at the same addresses every run, so a crash address or the map stays
valid from run to run. New projects get the same two settings. The heap
still moves from run to run - Windows places it at random whatever the
link setting - so a bug that depends on heap addresses shows up as a
replay that differs between runs (`docs/measurements.txt` 8, Same).

Do not screenshot the desktop to see the game - the capture can land on
another window. Use `hode_mon --shot=FILE.bmp`, which writes the
engine's own last frame.

`py -3.10 tools/mon_sweep.py` measures the whole game with hode_mon
(Release|x86 must be built) and regenerates `docs/measurements.txt`.
That file is generated - change the script, never the document.
`py -3.10 tools/sh2_size.py` does the same for `docs/sh2_size.txt`: the
engine compiled and linked for the SH-2, code and static data by file.
`py -3.10 tools/wav_dump.py` writes every level's samples as WAV files
to `build/wav/`, for listening: one copy of each in
`build/wav/distinct/`, and the same as the Saturn plays them in
`build/wav/distinct_sat/`; `build/wav/pwr1_rates/` ranks pwr1's samples
at 11 and 5.5 kHz, with playlists (`docs/samples.txt` 3).

### 24. Building and running hode_sat

```
py -3.10 tools/sat_build.py [game|skeleton] [--run binary|disc] [--gdb 43434]
py -3.10 tools/sat_build.py --replay recordings/X.dem --run binary --gdb 43434
py -3.10 tools/kronos.py status|log|frames N|until N|input B+B|shot FILE|...
py -3.10 tools/kronos.py "input right" "frames 30" "shot a.png"
py -3.10 tools/kronos.py "until 450" "profile start" "frames 300" \
                         "profile stop" "profile dump p.txt"
```

`sat_build.py` builds the game (the default: the engine on the Saturn
layer, `docs/saturn_engine.txt`) or the skeleton, and its disc image,
into `build/sat/<target>/` with the SH-2 cross compiler, and with
`--run` starts Kronos on it with the real USA BIOS and, for the game,
the 4 MB RAM cartridge. The game's disc carries `src/ASSETS`, HOD.PAF
included (`--no-paf` leaves it out), and the samples converted on the PC
(`build/sat/pcm8/*.S8`, made by hode_mon, so Release|x86 must be
built). `--replay` has the game replay a recording and check each frame
against the PC's; `kronos.py framelog` and `profile` find and measure
its slow frames. `tools/mkiso.py` makes the image and reads Sega's
IP.BIN parts from Saturn Orbit, never from the repo.
`kronos.py` talks to Kronos's GDB stub - run frames, hold pad buttons,
reset, save and load states, screenshots: use it, not the desktop, to
see what the Saturn shows (`shot`). Those monitor commands are this
project's changes to Kronos (n:\DEV\GAMES\SATURN\Kronos, its own git);
rebuild it with MSBuild on `build-vs2017\src\port\qt\kronos-qt.vcxproj`,
Release x64. Paths of the toolchain, Saturn Orbit, Kronos and the BIOS
(`Kronos\bios\`) are at the top of each script, each overridden by its
environment variable (`HODE_SH2_TOOLCHAIN`, `HODE_ORBIT_IP`,
`HODE_KRONOS`, `HODE_BIOS`, and `HODE_MSBUILD` for prereq.py).
`tools\prereq.bat [--build]` checks every prerequisite of the game's
build and says what is missing. `docs/saturn_boot.txt` and
`docs/saturn_engine.txt` have it all.

## Closing a session

```
py -3.10 tools/asciify.py --check
py -3.10 tools/journalcheck.py --count
```

Both clean, the PC build still builds, then say what is ready to commit.
