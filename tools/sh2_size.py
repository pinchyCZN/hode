#!/usr/bin/env python3
"""
sh2_size.py -- code and static data size of the engine on the SH-2.

Compiles the engine with sh2eb-elf-g++ at -Os and at -O2, links each
with src/saturn/sh2probe.cpp and --gc-sections, and attributes every
byte of the linked image to an engine file or a library from the
linker map. Writes docs/sh2_size.txt, which is generated: change this
script, not the document. Objects and maps go to build/sh2size/.

Usage:
    py -3.10 tools/sh2_size.py [--toolchain DIR] [--doc PATH]
"""

import argparse
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# HODE_SH2_TOOLCHAIN when set, as tools/sat_build.py
TOOLCHAIN = os.environ.get("HODE_SH2_TOOLCHAIN") or \
    r"n:\DEV\GAMES\SATURN\sh2-gcc_16.2.0-win\toolchain"
OUT = os.path.join(ROOT, "build", "sh2size")
DOC = os.path.join(ROOT, "docs", "sh2_size.txt")
SATURN_RAM = 2 * 1024 * 1024

# Upstream sources a Saturn build compiles: everything but the other
# platforms' System and FileSystem layers, main.cpp and the SDL scaler.
ENGINE = [
    "andy", "arena", "benchmark", "fileio", "game", "level1_rock",
    "level2_fort",
    "level3_pwr1", "level4_isld", "level5_lava", "level6_pwr2",
    "level7_lar1", "level8_lar2", "level9_dark", "lzw", "mdec", "menu",
    "mixer", "monsters", "paf", "pcm8", "random", "resource", "screenshot",
    "sound", "staticres", "util", "video",
]

FLAGS = [
    "-m2", "-fno-exceptions", "-fno-rtti", "-fno-threadsafe-statics",
    "-ffunction-sections", "-fdata-sections",
    # newlib types int32_t as long on sh-elf; upstream assumes int. Both
    # are 32 bits here, so this changes no size, only overload choice.
    "-U__INT32_TYPE__", "-D__INT32_TYPE__=int",
    "-U__UINT32_TYPE__", "-D__UINT32_TYPE__=unsigned",
    "-DSATURN",
    "-DNDEBUG",    # as tools/sat_build.py
]

OPTS = ["-Os", "-O2"]


def tool(args, name):
    return os.path.join(args.toolchain, "bin", "sh2eb-elf-" + name + ".exe")


def compile_one(args, opt, src, obj):
    cmd = [tool(args, "g++")] + FLAGS + [opt,
           "-I" + os.path.join(ROOT, "src", "saturn"),
           "-I" + os.path.join(ROOT, "src"), "-c", src, "-o", obj]
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode != 0:
        sys.exit("compile failed: %s\n%s" % (src, p.stderr[-2000:]))
    return p.stderr.count("warning:")


def build(args, opt):
    odir = os.path.join(OUT, opt.lstrip("-"))
    os.makedirs(odir, exist_ok=True)
    jobs = [(os.path.join(ROOT, "src", n + ".cpp"),
             os.path.join(odir, n + ".o")) for n in ENGINE]
    jobs.append((os.path.join(ROOT, "src", "saturn", "sh2probe.cpp"),
                 os.path.join(odir, "sh2probe.o")))
    with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
        warnings = sum(ex.map(lambda j: compile_one(args, opt, *j), jobs))
    elf = os.path.join(odir, "probe.elf")
    mapfile = os.path.join(odir, "probe.map")
    cmd = [tool(args, "g++"), "-m2", opt, "-specs=nosys.specs",
           "-nostartfiles", "-Wl,-e,_start",  # SH ELF prefixes C names with _
           "-Wl,--gc-sections", "-Wl,-Map=" + mapfile, "-o", elf] \
        + [j[1] for j in jobs] + ["-lm"]
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode != 0:
        sys.exit("link failed (%s):\n%s" % (opt, p.stderr[-3000:]))
    return elf, mapfile, warnings


# The map -----------------------------------------------------------------

SEC_RE = re.compile(r"^ (\.\S+|COMMON)\s+0x([0-9a-fA-F]+)"
                    r"\s+0x([0-9a-fA-F]+)\s+(\S.*)$")
SEC_NAME_RE = re.compile(r"^ (\.\S+|COMMON)\s*$")
CONT_RE = re.compile(r"^\s+0x([0-9a-fA-F]+)\s+0x([0-9a-fA-F]+)\s+(\S.*)$")


def kind_of(section):
    if section.startswith((".text", ".init", ".fini")):
        return "code"
    if section.startswith(".rodata"):
        return "rodata"
    if section.startswith((".data", ".sdata", ".ctors", ".dtors",
                           ".init_array", ".fini_array", ".got")):
        return "data"
    if section.startswith((".bss", ".sbss")) or section == "COMMON":
        return "bss"
    if section.startswith((".eh_frame", ".gcc_except_table")):
        return "eh"
    return None     # debug, comment, notes: not loaded


def owner_of(path):
    path = path.replace("\\", "/")
    m = re.search(r"([^/]+\.a)\(([^)]+)\)", path)
    if m:
        lib = m.group(1)
        names = {"libc.a": "newlib libc", "libm.a": "newlib libm",
                 "libgcc.a": "libgcc", "libnosys.a": "libnosys",
                 "libstdc++.a": "libstdc++", "libsupc++.a": "libsupc++"}
        return names.get(lib, lib), True
    base = os.path.basename(path)
    if base in ("crt0.o", "crti.o", "crtn.o", "crtbegin.o", "crtend.o"):
        return "crt startup", True
    return base.replace(".o", ".cpp"), base == "sh2probe.o"


def parse_map(mapfile):
    """{owner: {kind: bytes}}, and the set of owners that are not engine."""
    sizes, external = {}, set()
    in_map = False
    pending = None
    for line in open(mapfile, encoding="utf-8", errors="replace"):
        line = line.rstrip("\n")
        if line.startswith("Linker script and memory map"):
            in_map = True
            continue
        if not in_map:
            continue
        m = SEC_RE.match(line)
        if m:
            section, size, path = m.group(1), int(m.group(3), 16), m.group(4)
        else:
            m = SEC_NAME_RE.match(line)
            if m:
                pending = m.group(1)
                continue
            m = CONT_RE.match(line)
            if not (m and pending):
                pending = None
                continue
            section, size, path = pending, int(m.group(2), 16), m.group(3)
        pending = None
        kind = kind_of(section)
        if kind is None or size == 0 or path.startswith("*"):
            continue
        owner, ext = owner_of(path)
        if ext:
            external.add(owner)
        sizes.setdefault(owner, {}).setdefault(kind, 0)
        sizes[owner][kind] += size
    return sizes, external


def largest_symbols(args, elf, count):
    p = subprocess.run([tool(args, "nm"), "-C", "--size-sort", "-S", elf],
                       capture_output=True, text=True)
    rows = []
    for line in p.stdout.splitlines():
        parts = line.split(None, 3)
        if len(parts) == 4:
            rows.append((int(parts[1], 16), parts[2], parts[3]))
    rows.sort(reverse=True)
    return rows[:count]


# The document ------------------------------------------------------------

KINDS = ["code", "rodata", "data", "bss"]


def kb(n):
    return "%.1f" % (n / 1024.0)


def table(headers, rows, indent=3):
    cells = [[str(c) for c in r] for r in rows]
    widths = [len(h) for h in headers]
    for r in cells:
        for i, c in enumerate(r):
            widths[i] = max(widths[i], len(c))
    pad = " " * indent
    border = pad + "+" + "+".join("-" * (w + 2) for w in widths) + "+"

    def line(r, numeric):
        out = []
        for i, c in enumerate(r):
            right = numeric and re.match(r"^-?[0-9.]+$", c) is not None
            cell = c.rjust(widths[i]) if right else c.ljust(widths[i])
            out.append(" " + cell + " ")
        return pad + "|" + "|".join(out) + "|"

    return "\n".join([border, line(headers, False), border.replace("-", "=")]
                     + [line(r, True) for r in cells] + [border])


def para(text, indent=3, width=72):
    lines, cur = [], ""
    for w in text.split():
        if cur and len(" " * indent + cur + " " + w) > width:
            lines.append(" " * indent + cur)
            cur = w
        else:
            cur = (cur + " " + w) if cur else w
    if cur:
        lines.append(" " * indent + cur)
    return "\n".join(lines)


def total(sizes, owners, kinds=KINDS):
    return sum(sizes.get(o, {}).get(k, 0) for o in owners for k in kinds)


def render(results, args):
    out = ["SATURN HODE" + " " * 52 + "Port Note", "", "",
           "SH-2 CODE AND STATIC DATA".center(72).rstrip(), "", "",
           "Abstract", ""]
    out.append(para(
        "What the engine's code and static data occupy on the SH-2, from "
        "a real link. Generated by tools/sh2_size.py; regenerate it "
        "rather than editing it. Sizes are KB of 1024 bytes. Heap use is "
        "measurements.txt; this is what sits in work RAM before the heap "
        "starts."))
    out += ["", "Table of Contents", ""]
    for t in ("1. Method", "2. Totals", "3. Engine Files",
              "4. Libraries", "5. Largest Symbols", "6. Open Questions"):
        out.append("   " + t)
    out += ["", "1.  Method", ""]
    out.append(para(
        "GCC %s, sh2eb-elf, compiled with: %s. Linked with "
        "-specs=nosys.specs -nostartfiles -Wl,--gc-sections against "
        "newlib and "
        "src/saturn/sh2probe.cpp, whose main() makes the calls upstream "
        "main.cpp makes, so the link keeps the engine code the game "
        "reaches and drops the rest. The probe's empty System and "
        "FileSystem are not counted as engine. Code is .text; rodata is "
        "constant tables and strings; data is initialised variables; bss "
        "is zeroed variables. All four occupy work RAM on the Saturn, "
        "which runs everything from RAM." % (args.gcc_version,
                                            " ".join(FLAGS))))
    out += ["", "2.  Totals", ""]
    rows = []
    for opt, r in results.items():
        sizes, ext = r["sizes"], r["external"]
        engine = [o for o in sizes if o not in ext]
        libs = [o for o in sizes if o in ext]
        e = total(sizes, engine)
        l = total(sizes, libs)
        eh = total(sizes, list(sizes), ["eh"])
        rows.append([opt, kb(total(sizes, engine, ["code"])),
                     kb(total(sizes, engine, ["rodata"])),
                     kb(total(sizes, engine, ["data", "bss"])),
                     kb(e), kb(l), kb(eh), kb(e + l + eh),
                     "%.1f%%" % (100.0 * (e + l + eh) / SATURN_RAM)])
    out.append(table(["Opt", "Code", "Rodata", "Data+bss", "Engine",
                      "Libs", "EH", "Image", "Of 2 MB"], rows))
    out.append("")
    out.append(para(
        "Engine is upstream's files; Libs is newlib, libgcc and the C++ "
        "runtime as linked; EH is unwind tables kept despite "
        "-fno-exceptions. Image is everything loaded."))
    out += ["", "3.  Engine Files", ""]
    sizes = results["-Os"]["sizes"]
    ext = results["-Os"]["external"]
    o2 = results["-O2"]["sizes"]
    engine = sorted((o for o in sizes if o not in ext),
                    key=lambda o: -total(sizes, [o]))
    rows = [[o] + [kb(sizes[o].get(k, 0)) for k in KINDS]
            + [kb(total(sizes, [o])), kb(total(o2, [o]))] for o in engine]
    out.append(table(["File", "Code", "Rodata", "Data", "Bss",
                      "Total -Os", "Total -O2"], rows))
    out += ["", "4.  Libraries", ""]
    libs = sorted((o for o in sizes if o in ext),
                  key=lambda o: -total(sizes, [o]))
    rows = [[o] + [kb(sizes[o].get(k, 0)) for k in KINDS + ["eh"]]
            + [kb(total(sizes, [o], KINDS + ["eh"]))] for o in libs]
    out.append(table(["Library", "Code", "Rodata", "Data", "Bss", "EH",
                      "Total"], rows))
    out += ["", "5.  Largest Symbols", ""]
    out.append(para("The largest symbols of the -Os image. Type is nm's: "
                    "T code, R rodata, D data, B bss."))
    out.append("")
    rows = []
    for size, typ, name in results["-Os"]["symbols"]:
        name = name if len(name) <= 60 else name[:57] + "..."
        rows.append([name, typ, kb(size)])
    out.append(table(["Symbol", "Type", "KB"], rows))
    out += ["", "6.  Open Questions", ""]
    for q in (
        "The probe's System, FileSystem and stdio use stand in for the "
        "Saturn's own; the real layers, and any SGL or libyaul runtime, "
        "add to the libraries total.",
        "Upstream marks some data structs PACKED, which makes GCC access "
        "their members a byte at a time on the SH-2; dropping it, as the "
        "MSVC build does, would shrink and speed that code by an amount "
        "not measured here.",
    ):
        out.append(para(q, indent=6).replace("      ", "   o  ", 1))
    out.append("")
    return "\n".join(out)


def main():
    ap = argparse.ArgumentParser(description="Measure SH-2 code size.")
    ap.add_argument("--toolchain", default=TOOLCHAIN)
    ap.add_argument("--doc", default=DOC)
    args = ap.parse_args()
    if not os.path.exists(tool(args, "g++")):
        sys.exit("no sh2eb-elf-g++ under %s" % args.toolchain)
    v = subprocess.run([tool(args, "g++"), "-dumpversion"],
                       capture_output=True, text=True).stdout.strip()
    args.gcc_version = v
    results = {}
    for opt in OPTS:
        elf, mapfile, warnings = build(args, opt)
        sizes, external = parse_map(mapfile)
        results[opt] = {"sizes": sizes, "external": external,
                        "symbols": largest_symbols(args, elf, 20),
                        "warnings": warnings}
        print("%s: built, %d warnings" % (opt, warnings))
    with open(args.doc, "w", encoding="ascii", newline="\n") as fp:
        fp.write(render(results, args))
    print("wrote", args.doc)


if __name__ == "__main__":
    main()
