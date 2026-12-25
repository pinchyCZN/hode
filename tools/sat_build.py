#!/usr/bin/env python3
"""
sat_build.py -- build hode_sat and its disc image, and run it in Kronos.

Compiles a target with the SH-2 cross compiler, links it at 06004000H
with src/saturn/hode_sat.ld, and writes to build/sat/<target>/:
hode_sat.elf, hode_sat.map, 0.BIN (the raw program), IP.BIN and,
through tools/mkiso.py, hode_sat.iso and hode_sat.cue.

    game       the engine on the Saturn layer (docs/saturn_engine.txt);
               the disc carries the game's files from src/ASSETS,
               HOD.PAF's 430 MB of cutscenes too unless --no-paf, and the
               samples converted on the PC, build/sat/pcm8/*.S8, made
               by hode_mon (Release|x86 must be built)
    skeleton   the hardware test with no engine (docs/saturn_boot.txt)

    py -3.10 tools/sat_build.py [game|skeleton]   build
        --run binary    and run: Kronos loads 0.BIN itself, skipping the
                        boot ROM, with the disc in the drive
        --run disc      and boot the disc through the real BIOS
        --gdb PORT      with Kronos's GDB stub (tools/kronos.py)
        --replay FILE   the game replays an hode_pc recording instead,
                        checking each frame against the PC's
        --cutscene N    the game plays cutscene N once at boot, before
                        the menu, each frame's work in the frame log
                        (kronos.py framelog); HOD.PAF even with --no-paf
        --no-paf        leave HOD.PAF off the disc: the game plays no
                        cutscene, and the image builds faster

The run's ELF is named in build/sat/run.txt, for tools/kronos.py.
"""

import argparse
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# Each outside path is its environment variable when that is set, else
# the path here (tools/prereq.py reports which).
TOOLCHAIN_ENV = "HODE_SH2_TOOLCHAIN"
KRONOS_ENV = "HODE_KRONOS"
BIOS_ENV = "HODE_BIOS"
TOOLCHAIN = os.environ.get(TOOLCHAIN_ENV) or \
    r"n:\DEV\GAMES\SATURN\sh2-gcc_16.2.0-win\toolchain"
KRONOS = os.environ.get(KRONOS_ENV) or \
    r"n:\DEV\GAMES\SATURN\Kronos\build-vs2017\Release\kronos.exe"
BIOS = os.environ.get(BIOS_ENV) or \
    r"n:\DEV\GAMES\SATURN\Kronos\bios\Sega Saturn BIOS (USA).bin"
SRC = os.path.join(ROOT, "src")
SAT = os.path.join(SRC, "saturn")
ASSETS = os.path.join(SRC, "ASSETS")
OUT = os.path.join(ROOT, "build", "sat")
LOAD_ADDR = "06004000"
HODE_MON = os.path.join(ROOT, "build", "mon", "Release", "hode_mon.exe")
PCM8_OUT = os.path.join(OUT, "pcm8")
LEVELS = ["rock", "fort", "pwr1", "isld", "lava", "pwr2", "lar1", "lar2",
          "dark"]

# The engine files a Saturn build compiles, as tools/sh2_size.py's list:
# everything but the other platforms' System and FileSystem, main.cpp
# and the SDL scaler.
ENGINE = [
    "andy", "arena", "benchmark", "fileio", "game", "level1_rock",
    "level2_fort", "level3_pwr1", "level4_isld", "level5_lava",
    "level6_pwr2", "level7_lar1", "level8_lar2", "level9_dark", "lzw",
    "mdec", "menu", "mixer", "monsters", "paf", "pcm8", "random",
    "resource", "screenshot", "sound", "staticres", "util", "video",
]

TARGETS = {
    "skeleton": ["crt0.s", "sat_start.cpp", "sat_hw.cpp", "sat_font.cpp",
                 "sat_skeleton.cpp"],
    "game": ["crt0.s", "sat_start.cpp", "sat_hw.cpp", "sat_font.cpp",
             "sat_cd.cpp", "sat_bup.cpp", "sat_fs.cpp", "sat_scsp.cpp",
             "sat_menu.cpp",
             "system_saturn.cpp", "sat_main.cpp"],
}

FLAGS = [
    "-m2", "-O2", "-fno-exceptions", "-fno-rtti",
    "-fno-threadsafe-statics", "-ffunction-sections", "-fdata-sections",
    # as sh2_size.py: newlib types int32_t as long on sh-elf
    "-U__INT32_TYPE__", "-D__INT32_TYPE__=int",
    "-U__UINT32_TYPE__", "-D__UINT32_TYPE__=unsigned",
    "-DSATURN",
    # asserts off, as the PC's Release builds: 391 checks, some in the
    # per-pixel loops (docs/saturn_engine.txt 8)
    "-DNDEBUG",
]
OUR_FLAGS = ["-Wall", "-Wextra", "-Wno-unused-parameter"]  # our files


def tool(args, name):
    return os.path.join(args.toolchain, "bin", "sh2eb-elf-" + name + ".exe")


def run(cmd):
    p = subprocess.run(cmd, capture_output=True, text=True)
    out = (p.stdout + p.stderr).strip()
    if p.returncode != 0:
        sys.exit("failed: %s\n%s" % (" ".join(cmd), out))
    return out


def compile_one(args, src, obj, ours):
    extra = []
    if ours and args.cutscene is not None:
        extra = ["-DSAT_CUTSCENE=%d" % args.cutscene]
    cmd = [tool(args, "g++")] + FLAGS + (OUR_FLAGS if ours else []) + \
        extra + ["-I" + SAT, "-I" + SRC, "-c", src, "-o", obj]
    out = run(cmd)
    if out:
        print(out)
    return out.count("warning:")


def export_pcm8():
    """The samples of SETUP.DAT and of every level converted on the PC,
    as .S8 files for the disc (docs/samples.txt 2): hode_mon --pcm8, the
    engine's own converter, so the Saturn reads what it would have
    made. Made again each build, as the converter or its rate table may
    have changed."""
    if not os.path.exists(HODE_MON):
        sys.exit("%s is missing: build hode_mon Release|x86" % HODE_MON)
    os.makedirs(PCM8_OUT, exist_ok=True)
    base = [HODE_MON, "--datapath=" + ASSETS, "--savepath=" + PCM8_OUT,
            "--pcm8=" + PCM8_OUT]
    jobs = [base] + [base + ["--level=" + lv] for lv in LEVELS]
    with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
        list(ex.map(run, jobs))
    names = ["SETUP.S8"] + ["%s_HOD.S8" % lv.upper() for lv in LEVELS]
    return [os.path.join(PCM8_OUT, n) for n in names]


def build(args):
    odir = os.path.join(OUT, args.target)
    os.makedirs(odir, exist_ok=True)
    jobs = [(os.path.join(SAT, s), os.path.join(odir, os.path.splitext(s)[0]
                                                + ".o"), True)
            for s in TARGETS[args.target]]
    if args.target == "game":
        jobs += [(os.path.join(SRC, n + ".cpp"),
                  os.path.join(odir, n + ".o"), False) for n in ENGINE]
    with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
        warnings = sum(ex.map(lambda j: compile_one(args, *j), jobs))
    elf = os.path.join(odir, "hode_sat.elf")
    mapfile = os.path.join(odir, "hode_sat.map")
    objs = [j[1] for j in jobs]
    if args.target == "game":
        libs = ["-specs=nosys.specs", "-lm"]   # newlib, libnosys
    else:
        libs = ["-nostdlib", "-lc", "-lgcc"]   # memcpy and memset only
    run([tool(args, "g++"), "-m2", "-O2", "-nostartfiles",
         "-T", os.path.join(SAT, "hode_sat.ld"), "-Wl,--gc-sections",
         "-Wl,-Map=" + mapfile, "-o", elf] + objs + libs)
    binary = os.path.join(odir, "0.BIN")
    run([tool(args, "objcopy"), "-O", "binary", elf, binary])
    print(run([tool(args, "size"), elf]).splitlines()[-1])
    iso = os.path.join(odir, "hode_sat.iso")
    cmd = [sys.executable, os.path.join(ROOT, "tools", "mkiso.py"),
           "--first", binary, "--out", iso,
           "--ip-out", os.path.join(odir, "IP.BIN"),
           "--first-addr", LOAD_ADDR]
    if args.target == "game":
        for name in sorted(os.listdir(ASSETS)):
            if name.upper() == "HOD.PAF" and args.no_paf:
                continue
            cmd += ["--file", "%s=%s" % (name, os.path.join(ASSETS, name))]
        for path in export_pcm8():
            cmd += ["--file", "%s=%s" % (os.path.basename(path), path)]
        if args.replay:
            # the game plays it for HOD.DEM and checks it frame by frame
            cmd += ["--file", "REPLAY.DEM=%s" % args.replay]
    print(run(cmd))
    print("%d warning(s)" % warnings)
    return elf, binary, iso


def launch(args, elf, binary, iso):
    # The real BIOS either way: Kronos's saved settings may name none. The
    # console region is the BIOS's: on Auto Kronos would take the disc's
    # first area symbol, J, which the USA BIOS refuses. The game's memory
    # box needs the 4 MB RAM cartridge (docs/arena.txt).
    cmd = [KRONOS, "-b", BIOS, "--region", "U",
           "-i", os.path.splitext(iso)[0] + ".cue"]
    if args.target == "game":
        cmd += ["--cartridge", "dram32"]
    if args.gdb:
        cmd += ["--gdb", str(args.gdb)]
    if args.run == "binary":
        cmd += ["--binary", "%s:%s" % (binary, LOAD_ADDR)]
    else:
        cmd += ["-a"]
    with open(os.path.join(OUT, "run.txt"), "w") as f:
        f.write(elf + "\n")
    print(" ".join('"%s"' % c if " " in c else c for c in cmd))
    subprocess.Popen(cmd, cwd=os.path.dirname(KRONOS))


def main():
    ap = argparse.ArgumentParser(description="Build hode_sat.")
    ap.add_argument("target", nargs="?", default="game",
                    choices=sorted(TARGETS))
    ap.add_argument("--toolchain", default=TOOLCHAIN)
    ap.add_argument("--run", choices=["binary", "disc"])
    ap.add_argument("--gdb", type=int, metavar="PORT")
    ap.add_argument("--no-paf", action="store_true",
                    help="leave HOD.PAF, the cutscenes, off the game's disc")
    ap.add_argument("--cutscene", type=int, metavar="N",
                    help="play cutscene N at boot and log its frames' "
                         "work; HOD.PAF even with --no-paf")
    ap.add_argument("--replay", metavar="FILE.dem",
                    help="an hode_pc recording, for the game to replay and "
                         "check (docs/saturn_engine.txt 9)")
    args = ap.parse_args()
    if args.cutscene is not None:
        args.no_paf = False
    elf, binary, iso = build(args)
    if args.run:
        launch(args, elf, binary, iso)
    return 0


if __name__ == "__main__":
    sys.exit(main())
