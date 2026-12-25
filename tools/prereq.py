#!/usr/bin/env python3
"""
prereq.py -- what building hode_sat's disc needs, and what is missing.

Run through tools/prereq.bat, which first finds Python. Checks each
part tools/sat_build.py game needs, at the path the build itself would
use - its environment variable when that is set, else the path written
in the script - and for each part missing says what it is and what to
set:

    Python 3.10       py -3.10, which runs every tool
    SH-2 toolchain    HODE_SH2_TOOLCHAIN (sat_build.py, sh2_size.py,
                      kronos.py)
    Saturn Orbit      HODE_ORBIT_IP (mkiso.py): SYS_SEC.O, SYS_ARE?.O
    game data         src/ASSETS, by file name
    MSBuild           HODE_MSBUILD, else the path here, else vswhere
    C++ toolset, SDK  the ones hode_mon.vcxproj names
    hode_mon.exe      Release|Win32, built and not older than its
                      sources: it makes the .S8 samples for the disc
    Kronos, BIOS      HODE_KRONOS, HODE_BIOS: only for --run, optional

    py -3.10 tools/prereq.py            check
    py -3.10 tools/prereq.py --build    and build hode_mon first

Exits 1 when a required part is missing.
"""

import argparse
import glob
import os
import re
import subprocess
import sys
import types

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mkiso       # noqa: E402  SYS_DIR, AREAS, iso_name
import sat_build   # noqa: E402  TOOLCHAIN, ASSETS, LEVELS, HODE_MON, ...

ROOT = sat_build.ROOT
MSBUILD_ENV = "HODE_MSBUILD"
MSBUILD = (r"C:\Program Files (x86)\Microsoft Visual Studio\2017"
           r"\Professional\MSBuild\15.0\Bin\MSBuild.exe")
PROGRAM_FILES_X86 = os.environ.get("ProgramFiles(x86)",
                                   r"C:\Program Files (x86)")
VSWHERE = os.path.join(PROGRAM_FILES_X86, "Microsoft Visual Studio",
                       "Installer", "vswhere.exe")
MON_PROJECT = os.path.join(ROOT, "hode_mon.vcxproj")
MON_SOURCES = ["src/*.cpp", "src/*.h", "src/mon/*", "src/win32/*",
               "hode_mon.vcxproj"]
ASSET_EXTS = ["LVL", "MST", "SSS"]
ASSET_OTHERS = ["SETUP.DAT", "HOD.DEM"]
ASSET_OPTIONAL = "HOD.PAF"

FAIL = ("MISSING", "FAILED", "OLD", "BAD")


class Report:
    def __init__(self):
        self.failed = 0

    def item(self, status, what, path="", notes=()):
        print("  %-8s %-18s %s" % (status, what, path))
        for n in notes:
            print("  %-8s %-18s   %s" % ("", "", n))
        if status in FAIL:
            self.failed += 1


def origin(env):
    if os.environ.get(env):
        return "path from %s" % env
    return "built-in path; %s is not set" % env


def wrap(names, width=60):
    """names as comma-separated lines of at most width columns."""
    lines, line = [], ""
    for n in names:
        add = n if not line else line + ", " + n
        if len(add) > width and line:
            lines.append(line + ",")
            line = n
        else:
            line = add
    if line:
        lines.append(line)
    return lines


def check_python(r):
    r.item("OK", "Python %d.%d.%d" % sys.version_info[:3], sys.executable)


def check_toolchain(r):
    env = sat_build.TOOLCHAIN_ENV
    d = sat_build.TOOLCHAIN
    hint = "set %s to the folder holding bin\\sh2eb-elf-g++.exe" % env
    if not os.path.isdir(d):
        r.item("MISSING", "SH-2 toolchain", d, [origin(env), hint])
        return
    args = types.SimpleNamespace(toolchain=d)
    exes = [sat_build.tool(args, n) for n in ("g++", "objcopy", "size")]
    gone = [os.path.basename(e) for e in exes if not os.path.isfile(e)]
    if gone:
        r.item("MISSING", "SH-2 toolchain", d,
               [origin(env), "no " + ", ".join(gone) + " in bin", hint])
        return
    try:
        p = subprocess.run([exes[0], "--version"], capture_output=True,
                           text=True)
        ok = p.returncode == 0
        first = (p.stdout or p.stderr).strip().splitlines()[:1]
    except OSError as e:
        ok, first = False, [str(e)]
    if not ok:
        r.item("FAILED", "SH-2 toolchain", d,
               [origin(env), "sh2eb-elf-g++ --version does not run"] + first)
        return
    r.item("OK", "SH-2 toolchain", d, [origin(env)] + first)


def check_orbit(r):
    env = mkiso.SYS_DIR_ENV
    d = mkiso.SYS_DIR
    names = ["SYS_SEC.O"] + ["SYS_ARE%s.O" % a for a in mkiso.AREAS]
    hint = ("set %s to Saturn Orbit's COMMON\\IP_GASM\\LIB, the folder "
            "holding %s" % (env, ", ".join(names)))
    if not os.path.isdir(d):
        r.item("MISSING", "Saturn Orbit IP", d, [origin(env), hint])
        return
    gone = [n for n in names if not os.path.isfile(os.path.join(d, n))]
    if gone:
        r.item("MISSING", "Saturn Orbit IP", d,
               [origin(env), "no " + ", ".join(gone), hint])
        return
    r.item("OK", "Saturn Orbit IP", d, [origin(env), ", ".join(names)])


def check_assets(r):
    d = sat_build.ASSETS
    required = ["%s_HOD.%s" % (lv.upper(), e)
                for lv in sat_build.LEVELS for e in ASSET_EXTS] + ASSET_OTHERS
    hint = ("copy the PC CD's data files into src\\ASSETS "
            "(docs/overview.txt 2)")
    if not os.path.isdir(d):
        r.item("MISSING", "game data", d, ["no such folder", hint])
        return
    names = os.listdir(d)
    have = set(n.upper() for n in names)
    gone = [n for n in required if n not in have]
    counts = "%d of %d required files: %d levels x %s, %s" % (
        len(required) - len(gone), len(required), len(sat_build.LEVELS),
        "/".join(ASSET_EXTS), ", ".join(ASSET_OTHERS))
    if gone:
        what = ["none of them"] if len(gone) == len(required) else \
            ["missing:"] + wrap(gone)
        r.item("MISSING", "game data", d, [counts] + what + [hint])
    else:
        r.item("OK", "game data", d, [counts])
    if ASSET_OPTIONAL in have:
        r.item("OK", ASSET_OPTIONAL, os.path.join(d, ASSET_OPTIONAL))
    else:
        r.item("OPTIONAL", ASSET_OPTIONAL, os.path.join(d, ASSET_OPTIONAL),
               ["the cutscenes: without it the disc has none, as "
                "sat_build.py --no-paf"])
    # sat_build.py puts every file of the folder on the disc, and
    # mkiso.py refuses a name that is not ISO 9660 level 1 (8.3)
    known = set(required + [ASSET_OPTIONAL])
    bad, extra = [], []
    for n in sorted(names):
        if n.upper() in known:
            continue
        if os.path.isdir(os.path.join(d, n)):
            bad.append(n + "\\")
            continue
        try:
            mkiso.iso_name(n)
            extra.append(n)
        except SystemExit:
            bad.append(n)
    if bad:
        r.item("BAD", "game data", d,
               ["mkiso.py cannot put these on the disc (a folder, or not "
                "an 8.3 name):"] + wrap(bad) +
               ["move them out of src\\ASSETS"])
    if extra:
        r.item("NOTE", "game data", d,
               ["not game files, but sat_build.py puts them on the disc:"] +
               wrap(extra))


def find_msbuild():
    """MSBuild.exe and where the path came from: HODE_MSBUILD, else the
    path above, else vswhere's latest Visual Studio."""
    p = os.environ.get(MSBUILD_ENV)
    if p:
        return p, "path from %s" % MSBUILD_ENV
    if os.path.isfile(MSBUILD) or not os.path.isfile(VSWHERE):
        return MSBUILD, "built-in path; %s is not set" % MSBUILD_ENV
    try:
        p = subprocess.run([VSWHERE, "-latest", "-products", "*",
                            "-requires", "Microsoft.Component.MSBuild",
                            "-find", r"MSBuild\**\Bin\MSBuild.exe"],
                           capture_output=True, text=True)
        found = p.stdout.strip().splitlines()
    except OSError:
        found = []
    if found:
        return found[0], "found by vswhere; %s is not set" % MSBUILD_ENV
    return MSBUILD, "built-in path; %s is not set" % MSBUILD_ENV


def project_setting(name):
    with open(MON_PROJECT, encoding="utf-8-sig") as f:
        m = re.search(r"<%s>([^<]*)</%s>" % (name, name), f.read())
    return m.group(1) if m else None


def check_msbuild(r):
    """MSBuild, and the C++ toolset and Windows SDK hode_mon.vcxproj
    names. True when hode_mon can be built."""
    msbuild, how = find_msbuild()
    if not os.path.isfile(msbuild):
        r.item("MISSING", "MSBuild", msbuild,
               [how, "install Visual Studio 2017 (any edition) with C++, "
                "or set %s to its MSBuild.exe" % MSBUILD_ENV])
        return None
    r.item("OK", "MSBuild", msbuild, [how])
    ok = True
    # the Visual Studio instance MSBuild.exe belongs to: ...\MSBuild\...
    i = msbuild.lower().rfind("\\msbuild\\")
    vs = msbuild[:i] if i >= 0 else os.path.dirname(msbuild)
    ts = project_setting("PlatformToolset")
    if ts:
        rel = os.path.join("Platforms", "Win32", "PlatformToolsets", ts)
        tries = [os.path.join(vs, "Common7", "IDE", "VC", "VCTargets", rel)]
        tries += glob.glob(os.path.join(vs, "MSBuild", "Microsoft", "VC", "*",
                                        rel))
        hit = [t for t in tries if os.path.isdir(t)]
        if hit:
            r.item("OK", "C++ toolset " + ts, hit[0])
        else:
            ok = False
            r.item("MISSING", "C++ toolset " + ts, vs,
                   ["hode_mon.vcxproj builds with %s, the VS 2017 C++ "
                    "toolset: add it in the Visual Studio Installer" % ts])
    sdk = project_setting("WindowsTargetPlatformVersion")
    if sdk:
        d = os.path.join(PROGRAM_FILES_X86, "Windows Kits", "10", "Include",
                         sdk)
        if os.path.isdir(d):
            r.item("OK", "Windows SDK", d)
        else:
            ok = False
            r.item("MISSING", "Windows SDK", d,
                   ["hode_mon.vcxproj targets Windows 10 SDK %s: add it in "
                    "the Visual Studio Installer, Individual components" %
                    sdk])
    return msbuild if ok else None


def mon_command(msbuild):
    return [msbuild, MON_PROJECT, "/m", "/nologo", "/v:minimal",
            "/p:Configuration=Release", "/p:Platform=Win32"]


def build_mon(r, msbuild):
    print("  building hode_mon Release|Win32 ...")
    p = subprocess.run(mon_command(msbuild), capture_output=True, text=True)
    if p.returncode != 0:
        tail = (p.stdout + p.stderr).strip().splitlines()[-12:]
        r.item("FAILED", "hode_mon build", MON_PROJECT, tail)
    else:
        r.item("OK", "hode_mon build", MON_PROJECT)


def check_mon(r, msbuild):
    exe = sat_build.HODE_MON
    how = "run tools\\prereq.bat --build"
    if msbuild is None:
        how = "fix MSBuild above, then " + how
    if not os.path.isfile(exe):
        r.item("MISSING", "hode_mon.exe", exe,
               ["not built; it makes the disc's .S8 samples", how])
        return
    newest = max((p for pat in MON_SOURCES
                  for p in glob.glob(os.path.join(ROOT, pat))
                  if os.path.isfile(p)), key=os.path.getmtime)
    if os.path.getmtime(newest) > os.path.getmtime(exe):
        r.item("OLD", "hode_mon.exe", exe,
               ["older than %s: the .S8 samples would come from an old "
                "converter" % os.path.relpath(newest, ROOT), how])
        return
    r.item("OK", "hode_mon.exe", exe)


def check_optional(r, what, path, env):
    if os.path.isfile(path):
        r.item("OK", what, path, [origin(env)])
    else:
        r.item("OPTIONAL", what, path,
               [origin(env), "only for sat_build.py --run; set %s" % env])


def main():
    ap = argparse.ArgumentParser(description="Check hode_sat's build "
                                 "prerequisites.")
    ap.add_argument("--build", action="store_true",
                    help="build hode_mon Release|Win32 with MSBuild first")
    args = ap.parse_args()
    r = Report()
    print("hode_sat build prerequisites")
    print()
    check_python(r)
    check_toolchain(r)
    check_orbit(r)
    check_assets(r)
    msbuild = check_msbuild(r)
    if args.build and msbuild:
        build_mon(r, msbuild)
    check_mon(r, msbuild)
    check_optional(r, "Kronos", sat_build.KRONOS, sat_build.KRONOS_ENV)
    check_optional(r, "Saturn BIOS", sat_build.BIOS, sat_build.BIOS_ENV)
    print()
    if r.failed:
        print("%d required part(s) missing or broken, above: fix them and "
              "run this again." % r.failed)
        return 1
    print("Everything required is there: py -3.10 tools\\sat_build.py game "
          "builds build\\sat\\game\\hode_sat.iso")
    return 0


if __name__ == "__main__":
    sys.exit(main())
